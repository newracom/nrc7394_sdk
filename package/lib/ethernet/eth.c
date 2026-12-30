// Copyright 2019 Espressif Systems (Shanghai) PTE LTD
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <stdatomic.h>
#include "eth.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "util_trace.h"

#if (configUSE_RECURSIVE_MUTEXES != 1) || (configUSE_TASK_NOTIFICATIONS != 1)
#error "esp_eth needs recursive mutexes and task notifications"
#endif
/* Uninstall must delete the link task and reject calls made from it. */
#if defined(ETH_DRIVER_ENC28J60)
/* Its vendor deinit leaves the RX task alive. Do not free its mediator. */
#define ETH_CAN_UNINSTALL 0
#else
#define ETH_CAN_UNINSTALL ((INCLUDE_vTaskDelete == 1) && (INCLUDE_xTaskGetCurrentTaskHandle == 1))
#endif

#ifndef ETH_LINK_TASK_STACK_SIZE
#define ETH_LINK_TASK_STACK_SIZE 1024
#endif
#ifndef ETH_LINK_TASK_PRIORITY
#ifdef LWIP_TASK_PRIORITY
#define ETH_LINK_TASK_PRIORITY LWIP_TASK_PRIORITY
#else
#define ETH_LINK_TASK_PRIORITY (tskIDLE_PRIORITY + 1)
#endif
#endif

static const char *TAG = "esp_eth";
#define ETH_CHECK(a, str, goto_tag, ret_value, ...)                               \
    do                                                                            \
    {                                                                             \
        if (!(a))                                                                 \
        {                                                                         \
            E(TT_NET, "%s(%d): " str, __FUNCTION__, __LINE__, ##__VA_ARGS__);     \
            ret = ret_value;                                                      \
            goto goto_tag;                                                        \
        }                                                                         \
    } while (0)

#define ESP_ETH_FSM_STOP 0
#define ESP_ETH_FSM_START 1

/**
 * @brief The Ethernet driver mainly consists of PHY, MAC and
 * the mediator who will handle the request/response from/to MAC, PHY and Users.
 * A per-driver link task checks the link status periodically while started.
 * It polls with lock held, and start/stop/uninstall take the same lock, so a
 * poll (and the on_linkup/on_linkdown callbacks it may run) never overlaps a
 * state change or teardown. Callbacks run on the link task: they may call
 * esp_eth_start/esp_eth_stop but not esp_eth_driver_uninstall.
 * This structure preserves some important Ethernet attributes (e.g. speed, duplex, link).
 * Function stack_input is the channel which set by user, it will deliver all received packets.
 * If stack_input is set to NULL, then all received packets will be passed to tcp/ip stack.
 * on_lowlevel_init_done and on_lowlevel_deinit_done are callbacks set by user.
 * In the callback, user can do any low level operations (e.g. enable/disable crystal clock).
 */
typedef struct {
    esp_eth_mediator_t mediator;
    esp_eth_phy_t *phy;
    esp_eth_mac_t *mac;
    TaskHandle_t link_task;
    SemaphoreHandle_t lock; /* recursive: callbacks may call start/stop */
    TickType_t check_link_period;
    eth_speed_t speed;
    eth_duplex_t duplex;
    eth_link_t link;
    atomic_int ref_count;
    void *priv;
    int fsm;
    nrc_err_t (*stack_input)(esp_eth_handle_t eth_handle, uint8_t *buffer, uint32_t length, void *priv);
    nrc_err_t (*on_lowlevel_init_done)(esp_eth_handle_t eth_handle);
    nrc_err_t (*on_lowlevel_deinit_done)(esp_eth_handle_t eth_handle);
    nrc_err_t (*on_linkup)(esp_eth_handle_t eth_handle);
    nrc_err_t (*on_linkdown)(esp_eth_handle_t eth_handle);
} esp_eth_driver_t;

////////////////////////////////Mediator Functions////////////////////////////////////////////
// Following functions are owned by mediator, which will get invoked by MAC or PHY.
// Mediator functions need to find the right actor (MAC, PHY or user) to perform the operation.
// So in the head of mediator function, we have to get the esp_eth_driver_t pointer.
// With this pointer, we could deliver the task to the real actor (MAC, PHY or user).
// This might sound excessive, but is helpful to separate the PHY with MAC (they can not contact with each other directly).
// For more details, please refer to WiKi. https://en.wikipedia.org/wiki/Mediator_pattern
//////////////////////////////////////////////////////////////////////////////////////////////

static nrc_err_t eth_phy_reg_read(esp_eth_mediator_t *eth, uint32_t phy_addr, uint32_t phy_reg, uint32_t *reg_value)
{
    esp_eth_driver_t *eth_driver = __containerof(eth, esp_eth_driver_t, mediator);
    esp_eth_mac_t *mac = eth_driver->mac;
    return mac->read_phy_reg(mac, phy_addr, phy_reg, reg_value);
}

static nrc_err_t eth_phy_reg_write(esp_eth_mediator_t *eth, uint32_t phy_addr, uint32_t phy_reg, uint32_t reg_value)
{
    esp_eth_driver_t *eth_driver = __containerof(eth, esp_eth_driver_t, mediator);
    esp_eth_mac_t *mac = eth_driver->mac;
    return mac->write_phy_reg(mac, phy_addr, phy_reg, reg_value);
}

static nrc_err_t eth_stack_input(esp_eth_mediator_t *eth, uint8_t *buffer, uint32_t length)
{
    esp_eth_driver_t *eth_driver = __containerof(eth, esp_eth_driver_t, mediator);
    if (eth_driver->stack_input) {
        return eth_driver->stack_input((esp_eth_handle_t)eth_driver, buffer, length, eth_driver->priv);
    } else {
        free(buffer);
        return NRC_SUCCESS;
    }
}

static nrc_err_t eth_on_state_changed(esp_eth_mediator_t *eth, esp_eth_state_t state, void *args)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = __containerof(eth, esp_eth_driver_t, mediator);
    esp_eth_mac_t *mac = eth_driver->mac;
    switch (state) {
    case ETH_STATE_LLINIT: {
        V(TT_NET, "ETH_STATE_LLINT\n");
        if (eth_driver->on_lowlevel_init_done) {
            ETH_CHECK(eth_driver->on_lowlevel_init_done(eth_driver) == NRC_SUCCESS, "extra lowlevel init failed", err, NRC_FAIL);
        }
        break;
    }
    case ETH_STATE_DEINIT: {
        V(TT_NET, "ETH_STATE_DEINIT\n");
        if (eth_driver->on_lowlevel_deinit_done) {
            ETH_CHECK(eth_driver->on_lowlevel_deinit_done(eth_driver) == NRC_SUCCESS, "extra lowlevel deinit failed", err, NRC_FAIL);
        }
        break;
    }
    case ETH_STATE_LINK: {
        eth_link_t link = (eth_link_t)args;
        ETH_CHECK(mac->set_link(mac, link) == NRC_SUCCESS, "ethernet mac set link failed", err, NRC_FAIL);
        eth_driver->link = link;
        if (link == ETH_LINK_UP) {
            V(TT_NET, "ETH_STATE_LINK: UP\n");
            if (eth_driver->on_linkup) {
                ETH_CHECK(eth_driver->on_linkup(eth_driver) == NRC_SUCCESS, "link up handler failed", err, NRC_FAIL);
            }
//            ETH_CHECK(esp_event_post(ETH_EVENT, ETHERNET_EVENT_CONNECTED, &eth_driver, sizeof(eth_driver), 0) == NRC_SUCCESS,
//                      "send ETHERNET_EVENT_CONNECTED event failed", err, NRC_FAIL);
        } else if (link == ETH_LINK_DOWN) {
            V(TT_NET, "ETH_STATE_LINK: DOWN\n");
            if (eth_driver->on_linkdown) {
                ETH_CHECK(eth_driver->on_linkdown(eth_driver) == NRC_SUCCESS, "link down handler failed", err, NRC_FAIL);
            }
//            ETH_CHECK(esp_event_post(ETH_EVENT, ETHERNET_EVENT_DISCONNECTED, &eth_driver, sizeof(eth_driver), 0) == NRC_SUCCESS,
//                      "send ETHERNET_EVENT_DISCONNECTED event failed", err, NRC_FAIL);
        }
        break;
    }
    case ETH_STATE_SPEED: {
        eth_speed_t speed = (eth_speed_t)args;
        V(TT_NET, "ETH_STATE_SPEED: %d\n", speed);
        ETH_CHECK(mac->set_speed(mac, speed) == NRC_SUCCESS, "ethernet mac set speed failed", err, NRC_FAIL);
        eth_driver->speed = speed;
        break;
    }
    case ETH_STATE_DUPLEX: {
        eth_duplex_t duplex = (eth_duplex_t)args;
        V(TT_NET, "ETH_STATE_DUPLEX\n");
        ETH_CHECK(mac->set_duplex(mac, duplex) == NRC_SUCCESS, "ethernet mac set duplex failed", err, NRC_FAIL);
        eth_driver->duplex = duplex;
        break;
    }
    default:
        ETH_CHECK(false, "unknown ethernet state: %d", err, NRC_FAIL, state);
        break;
    }
    return NRC_SUCCESS;
err:
    return ret;
}

/* Runs until uninstall deletes it while holding lock, i.e. never mid-poll.
 * A notification (from start/stop) restarts the period without polling. */
static void eth_link_task(void *arg)
{
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)arg;
    TickType_t wait = portMAX_DELAY;
    for (;;) {
        uint32_t notified = ulTaskNotifyTake(pdTRUE, wait);
        xSemaphoreTakeRecursive(eth_driver->lock, portMAX_DELAY);
        if (eth_driver->fsm == ESP_ETH_FSM_START) {
            if (!notified) {
                eth_driver->phy->get_link(eth_driver->phy);
            }
            wait = eth_driver->check_link_period;
        } else {
            wait = portMAX_DELAY;
        }
        xSemaphoreGiveRecursive(eth_driver->lock);
    }
}

////////////////////////////////User face APIs////////////////////////////////////////////////
// User has to pass the handle of Ethernet driver to each API.
// Different Ethernet driver instance is identified with a unique handle.
// It's helpful for us to support multiple Ethernet port on ESP32.
//////////////////////////////////////////////////////////////////////////////////////////////

nrc_err_t esp_eth_driver_install(const esp_eth_config_t *config, esp_eth_handle_t *out_hdl)
{
    nrc_err_t ret = NRC_SUCCESS;
    ETH_CHECK(config, "eth config can't be null", err, NRC_FAIL);
    ETH_CHECK(out_hdl, "eth handle can't be null", err, NRC_FAIL);
    esp_eth_mac_t *mac = config->mac;
    esp_eth_phy_t *phy = config->phy;
    ETH_CHECK(mac && phy, "can't set eth->mac or eth->phy to null", err, NRC_FAIL);
    TickType_t period = pdMS_TO_TICKS(config->check_link_period_ms);
    ETH_CHECK(period > 0, "check_link_period_ms too short", err, NRC_FAIL);
    // eth_driver contains an atomic variable, which should not be put in PSRAM
    esp_eth_driver_t *eth_driver = calloc(1, sizeof(esp_eth_driver_t));
    ETH_CHECK(eth_driver, "request memory for eth_driver failed", err, NRC_FAIL);
    atomic_init(&eth_driver->ref_count, 1);
    eth_driver->check_link_period = period;
    eth_driver->fsm = ESP_ETH_FSM_STOP;
    eth_driver->mac = mac;
    eth_driver->phy = phy;
    eth_driver->link = ETH_LINK_DOWN;
    eth_driver->duplex = ETH_DUPLEX_HALF;
    eth_driver->speed = ETH_SPEED_10M;
    eth_driver->stack_input = config->stack_input;
    eth_driver->on_lowlevel_init_done = config->on_lowlevel_init_done;
    eth_driver->on_lowlevel_deinit_done = config->on_lowlevel_deinit_done;
    eth_driver->on_linkup = config->on_linkup;
    eth_driver->on_linkdown = config->on_linkdown;
    eth_driver->mediator.phy_reg_read = eth_phy_reg_read;
    eth_driver->mediator.phy_reg_write = eth_phy_reg_write;
    eth_driver->mediator.stack_input = eth_stack_input;
    eth_driver->mediator.on_state_changed = eth_on_state_changed;
    eth_driver->lock = xSemaphoreCreateRecursiveMutex();
    ETH_CHECK(eth_driver->lock, "create eth lock failed", err_lock, NRC_FAIL);
    /* some PHY can't output RMII clock if in reset state, so hardware reset PHY chip firstly */
    phy->reset_hw(phy);
    ETH_CHECK(mac->set_mediator(mac, &eth_driver->mediator) == NRC_SUCCESS, "set mediator for mac failed", err_mediator, NRC_FAIL);
    ETH_CHECK(phy->set_mediator(phy, &eth_driver->mediator) == NRC_SUCCESS, "set mediator for phy failed", err_mediator, NRC_FAIL);
    ETH_CHECK(mac->init(mac) == NRC_SUCCESS, "init mac failed", err_init_mac, NRC_FAIL);
    ETH_CHECK(phy->init(phy) == NRC_SUCCESS, "init phy failed", err_init_phy, NRC_FAIL);
    /* Created last so no failure path has to delete it. */
    ETH_CHECK(xTaskCreate(eth_link_task, "eth_link", ETH_LINK_TASK_STACK_SIZE, eth_driver,
                          ETH_LINK_TASK_PRIORITY, &eth_driver->link_task) == pdPASS,
              "create eth link task failed", err_create_task, NRC_FAIL);
    *out_hdl = (esp_eth_handle_t)eth_driver;

    return NRC_SUCCESS;
err_create_task:
    phy->deinit(phy);
err_init_phy:
    if (mac->deinit(mac) != NRC_SUCCESS) {
        /* The MAC may still reach the mediator; leak rather than free it. */
        E(TT_NET, "deinit mac failed, eth_driver leaked\n");
        return ret;
    }
err_init_mac:
err_mediator:
    vSemaphoreDelete(eth_driver->lock);
err_lock:
    free(eth_driver);
err:
    return ret;
}

/* Only a stopped driver with no extra reference can be uninstalled. Not
 * callable from a link callback (rejected) or from inside stack_input
 * (unsupported: MAC deinit joins the RX task). If phy/mac deinit fails the
 * driver stays installed and stopped, and the call may be retried. */
nrc_err_t esp_eth_driver_uninstall(esp_eth_handle_t hdl)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
#if !ETH_CAN_UNINSTALL
    ETH_CHECK(false, "uninstall needs a quiescent MAC RX task and task deletion support", err, NRC_FAIL);
#else
    ETH_CHECK(xTaskGetCurrentTaskHandle() != eth_driver->link_task,
              "can't uninstall from a link callback", err, NRC_FAIL);
    esp_eth_mac_t *mac = eth_driver->mac;
    esp_eth_phy_t *phy = eth_driver->phy;
    xSemaphoreTakeRecursive(eth_driver->lock, portMAX_DELAY);
    ETH_CHECK(eth_driver->fsm == ESP_ETH_FSM_STOP, "driver not stopped yet", err_unlock, NRC_FAIL);
    // don't uninstall driver unless there's only one reference
    int expected_ref_count = 1;
    ETH_CHECK(atomic_compare_exchange_strong(&eth_driver->ref_count, &expected_ref_count, 0),
              "%d ethernet reference in use", err_unlock, NRC_FAIL, expected_ref_count);
    ETH_CHECK(phy->deinit(phy) == NRC_SUCCESS, "deinit phy failed", err_ref, NRC_FAIL);
    ETH_CHECK(mac->deinit(mac) == NRC_SUCCESS, "deinit mac failed", err_ref, NRC_FAIL);
    /* We hold lock, so the link task is blocked outside its poll. */
    vTaskDelete(eth_driver->link_task);
    xSemaphoreGiveRecursive(eth_driver->lock);
    vSemaphoreDelete(eth_driver->lock);
    free(eth_driver);
    return NRC_SUCCESS;
err_ref:
    atomic_store(&eth_driver->ref_count, 1);
err_unlock:
    xSemaphoreGiveRecursive(eth_driver->lock);
#endif
err:
    return ret;
}

/* On failure the driver stays stopped and start may be retried. */
nrc_err_t esp_eth_start(esp_eth_handle_t hdl)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
    xSemaphoreTakeRecursive(eth_driver->lock, portMAX_DELAY);
    ETH_CHECK(eth_driver->fsm == ESP_ETH_FSM_STOP, "driver started already", err_unlock, NRC_FAIL);
    ETH_CHECK(eth_driver->phy->reset(eth_driver->phy) == NRC_SUCCESS, "reset phy failed", err_unlock, NRC_FAIL);
    eth_driver->fsm = ESP_ETH_FSM_START;
    xTaskNotifyGive(eth_driver->link_task);
err_unlock:
    xSemaphoreGiveRecursive(eth_driver->lock);
err:
    return ret;
}

/* On failure the driver stays started (and polled); stop may be retried.
 * On success a link that was up is reported down via on_linkdown. */
nrc_err_t esp_eth_stop(esp_eth_handle_t hdl)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
    esp_eth_mac_t *mac = eth_driver->mac;
    xSemaphoreTakeRecursive(eth_driver->lock, portMAX_DELAY);
    ETH_CHECK(eth_driver->fsm == ESP_ETH_FSM_START, "driver not started yet", err_unlock, NRC_FAIL);
    ETH_CHECK(mac->stop(mac) == NRC_SUCCESS, "stop mac failed", err_unlock, NRC_FAIL);
    eth_driver->fsm = ESP_ETH_FSM_STOP;
    xTaskNotifyGive(eth_driver->link_task);
    if (eth_driver->link == ETH_LINK_UP) {
        eth_driver->link = ETH_LINK_DOWN;
        if (eth_driver->on_linkdown && eth_driver->on_linkdown(eth_driver) != NRC_SUCCESS) {
            E(TT_NET, "link down handler failed\n");
        }
    }
err_unlock:
    xSemaphoreGiveRecursive(eth_driver->lock);
err:
    return ret;
}

nrc_err_t esp_eth_update_input_path(
    esp_eth_handle_t hdl,
    nrc_err_t (*stack_input)(esp_eth_handle_t hdl, uint8_t *buffer, uint32_t length, void *priv),
    void *priv)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
    eth_driver->priv = priv;
    eth_driver->stack_input = stack_input;
    return NRC_SUCCESS;
err:
    return ret;
}

nrc_err_t esp_eth_transmit(esp_eth_handle_t hdl, void *buf, uint32_t length)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(buf, "can't set buf to null", err, NRC_FAIL);
    ETH_CHECK(length, "buf length can't be zero", err, NRC_FAIL);
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
    esp_eth_mac_t *mac = eth_driver->mac;
    return mac->transmit(mac, buf, length);
err:
    return ret;
}

nrc_err_t esp_eth_receive(esp_eth_handle_t hdl, uint8_t *buf, uint32_t *length)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(buf && length, "can't set buf and length to null", err, NRC_FAIL);
    ETH_CHECK(*length > 60, "length can't be less than 60", err, NRC_FAIL);
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
    esp_eth_mac_t *mac = eth_driver->mac;
    return mac->receive(mac, buf, length);
err:
    return ret;
}

nrc_err_t esp_eth_ioctl(esp_eth_handle_t hdl, esp_eth_io_cmd_t cmd, void *data)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
    esp_eth_mac_t *mac = eth_driver->mac;
    esp_eth_phy_t *phy = eth_driver->phy;
    switch (cmd) {
    case ETH_CMD_S_MAC_ADDR:
        ETH_CHECK(data, "can't set mac addr to null", err, NRC_FAIL);
        ETH_CHECK(mac->set_addr(mac, (uint8_t *)data) == NRC_SUCCESS, "set mac address failed", err, NRC_FAIL);
        break;
    case ETH_CMD_G_MAC_ADDR:
        ETH_CHECK(data, "no mem to store mac addr", err, NRC_FAIL);
        ETH_CHECK(mac->get_addr(mac, (uint8_t *)data) == NRC_SUCCESS, "get mac address failed", err, NRC_FAIL);
        break;
    case ETH_CMD_S_PHY_ADDR:
        ETH_CHECK(data, "can't set phy addr to null", err, NRC_FAIL);
        ETH_CHECK(phy->set_addr(phy, (uint32_t)data) == NRC_SUCCESS, "set phy address failed", err, NRC_FAIL);
        break;
    case ETH_CMD_G_PHY_ADDR:
        ETH_CHECK(data, "no mem to store phy addr", err, NRC_FAIL);
        ETH_CHECK(phy->get_addr(phy, (uint32_t *)data) == NRC_SUCCESS, "get phy address failed", err, NRC_FAIL);
        break;
    case ETH_CMD_G_SPEED:
        ETH_CHECK(data, "no mem to store speed value", err, NRC_FAIL);
        *(eth_speed_t *)data = eth_driver->speed;
        break;
    case ETH_CMD_S_PROMISCUOUS:
        ETH_CHECK(mac->set_promiscuous(mac, (bool)data) == NRC_SUCCESS, "set promiscuous mode failed", err, NRC_FAIL);
        break;
    case ETH_CMD_G_DUPLEX_MODE:
        ETH_CHECK(data, "no mem to store duplex value", err, NRC_FAIL);
        *(eth_duplex_t *)data = eth_driver->duplex;
        break;
    default:
        ETH_CHECK(false, "unknown io command: %d", err, NRC_FAIL, cmd);
        break;
    }
    return NRC_SUCCESS;
err:
    return ret;
}

nrc_err_t esp_eth_increase_reference(esp_eth_handle_t hdl)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
    atomic_fetch_add(&eth_driver->ref_count, 1);
    return NRC_SUCCESS;
err:
    return ret;
}

nrc_err_t esp_eth_decrease_reference(esp_eth_handle_t hdl)
{
    nrc_err_t ret = NRC_SUCCESS;
    esp_eth_driver_t *eth_driver = (esp_eth_driver_t *)hdl;
    ETH_CHECK(eth_driver, "ethernet driver handle can't be null", err, NRC_FAIL);
    atomic_fetch_sub(&eth_driver->ref_count, 1);
    return NRC_SUCCESS;
err:
    return ret;
}
