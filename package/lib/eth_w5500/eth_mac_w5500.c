// Copyright 2020 Espressif Systems (Shanghai) PTE LTD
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

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "eth_mac.h"
#include "w5500.h"
#include "nrc_sdk.h"
#include "util_trace.h"

#include "api_dma.h"
#include "api_spi_dma.h"

#define W5500_SPI_LOCK_TIMEOUT_MS (50)
#define W5500_TX_MEM_SIZE (0x4000)
#define W5500_RX_MEM_SIZE (0x4000)

#define W5500_ADDRESS_PHASE_SIZE_BYTES (W5500_ADDR_OFFSET/8)
#define W5500_CONTROL_PHASE_SIZE_BYTES (1)
#define W5500_DATA_OFFSET_BYTES (W5500_ADDRESS_PHASE_SIZE_BYTES + W5500_CONTROL_PHASE_SIZE_BYTES)

static int interrupt_pin = -1;
static spi_device_t w5500_spi_pio;

static void *isr_arg;
#ifdef ENABLE_ETHERNET_INTERRUPT
static int interrupt_vector = -1;
#endif

//#define ETH_LED_TRX_BLINK
#ifdef ETH_LED_TRX_BLINK
#define GPIO_RX_LED GPIO_16
#define GPIO_TX_LED GPIO_17
#define GPIO_LED_ON 0
#define GPIO_LED_OFF 1
#endif /* ETH_LED_TRX_BLINK */

#define MAX_RETRY_COUNT 10
#define W5500_RX_SIZE_READ_MAX_RETRY 10
#define W5500_RX_DIAG_INITIAL_LOG_COUNT 4
#define W5500_SHORT_PIO_READ_LEN 2
#define W5500_SOCK_RETRY_MS 1000

typedef struct {
    esp_eth_mac_t parent;
    esp_eth_mediator_t *eth;
    SemaphoreHandle_t spi_lock;
    SemaphoreHandle_t io_lock; /* one complete socket transaction, including TX_WR/SEND */
    TaskHandle_t rx_task_hdl;
    SemaphoreHandle_t rx_exit;
    atomic_bool rx_running;
    uint32_t sw_reset_timeout_ms;
    uint32_t rx_stack_size;
    int int_gpio_num;
    uint8_t addr[6];
    bool packets_remain;
    eth_link_t link;  /* PHY-reported link: set_link/start/stop only */
    bool sock_open;   /* SOCK0 open in MACRAW mode, SIMR enabled */
    TickType_t sock_retry_tick;
    uint32_t rx_diag_event_count;
} emac_w5500_t;


#define MAC_CHECK(x, goto_tag, format, ...) do {                                                           \
        nrc_err_t err_rc_ = (x);                                                                           \
        if (err_rc_ != NRC_SUCCESS) {                                                                      \
            E(TT_NET, "%s(%d): " format, __FUNCTION__, __LINE__, ##__VA_ARGS__);                           \
            ret = err_rc_;                                                                                 \
            goto goto_tag;                                                                                 \
        }                                                                                                  \
    } while(0)

#define MAC_CHECK_ON_FALSE(a, err_code, goto_tag, format, ...) do {                                        \
        if (!(a)) {                                                                                        \
            E(TT_NET, "%s(%d): " format, __FUNCTION__, __LINE__,  ##__VA_ARGS__);	                       \
            ret = err_code;                                                                                \
            goto goto_tag;                                                                                 \
        }                                                                                                  \
    } while (0)

ATTR_NC __attribute__((optimize("O3"))) static inline bool w5500_lock(emac_w5500_t *emac)
{
    return xSemaphoreTake(emac->spi_lock, portMAX_DELAY) == pdTRUE;
}

ATTR_NC __attribute__((optimize("O3"))) static inline bool w5500_unlock(emac_w5500_t *emac)
{
    return xSemaphoreGive(emac->spi_lock) == pdTRUE;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_write(emac_w5500_t *emac, uint32_t address, const void *value, uint32_t len)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint8_t *buffer = NULL;
    uint8_t addr[4];
    int retry_cnt = 0;

    do {
        if (retry_cnt > MAX_RETRY_COUNT) {
            nrc_usr_print("[%s] failed to allocate size %d\n", __func__, len + W5500_DATA_OFFSET_BYTES);
            return NRC_FAIL;
        }
        buffer = pvPortMalloc(len + W5500_DATA_OFFSET_BYTES);
        if (!buffer) {
            // Memory allocation failed, wait for a short period before retrying
            _delay_ms(1);
        }
        retry_cnt++;
    } while (!buffer);

    buffer[0] = (address >> W5500_ADDR_OFFSET) >> 8;
    buffer[1] = address >> W5500_ADDR_OFFSET;
    buffer[2] = ((address & 0xFFFF) | (W5500_ACCESS_MODE_WRITE << W5500_RWB_OFFSET) | W5500_SPI_OP_MODE_VDM);

    memcpy(buffer + W5500_DATA_OFFSET_BYTES, value, len);
    V(TT_NET, "[%s] addr[0] = 0x%02x; addr[1] = 0x%02x; addr[2] = 0x%02x; addr[3] = 0x%02x; len = %d\n",
      __func__, buffer[0], buffer[1], buffer[2], buffer[3], len);
    if (w5500_lock(emac)) {
        ret = nrc_spi_dma_write_checked(buffer, len + W5500_DATA_OFFSET_BYTES) == 0 ? NRC_SUCCESS : NRC_FAIL;
        w5500_unlock(emac);
    } else {
        ret = NRC_FAIL;
    }

    vPortFree(buffer);
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_read_short_pio(
    const uint8_t addr[W5500_DATA_OFFSET_BYTES], void *value, uint32_t len)
{
    uint8_t tx[W5500_DATA_OFFSET_BYTES + W5500_SHORT_PIO_READ_LEN] = {0};
    uint8_t rx[W5500_DATA_OFFSET_BYTES + W5500_SHORT_PIO_READ_LEN] = {0};
    nrc_err_t ret;
    nrc_err_t stop_ret;

    if (len != W5500_SHORT_PIO_READ_LEN) {
        return NRC_FAIL;
    }

    memcpy(tx, addr, W5500_DATA_OFFSET_BYTES);
    memset(tx + W5500_DATA_OFFSET_BYTES, 0xFF, len);

    ret = nrc_spi_start_xfer(&w5500_spi_pio);
    if (ret != NRC_SUCCESS) {
        E(TT_NET, "[%s] failed to start PIO transfer\n", __func__);
        return ret;
    }

    ret = nrc_spi_xfer(&w5500_spi_pio, tx, rx, sizeof(tx));
    stop_ret = nrc_spi_stop_xfer(&w5500_spi_pio);
    if (ret != NRC_SUCCESS || stop_ret != NRC_SUCCESS) {
        E(TT_NET, "[%s] PIO transfer failed: xfer=%d stop=%d\n",
          __func__, ret, stop_ret);
        return NRC_FAIL;
    }

    memcpy(value, rx + W5500_DATA_OFFSET_BYTES, len);
    return NRC_SUCCESS;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_read(emac_w5500_t *emac, uint32_t address, void *value, uint32_t len)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint8_t addr[W5500_DATA_OFFSET_BYTES];
    int retry_cnt = 0;
    uint8_t *buffer = NULL;

    addr[0] = (address >> W5500_ADDR_OFFSET) >> 8;
    addr[1] = address >> W5500_ADDR_OFFSET;
    addr[2] = ((address & 0xFFFF) | (W5500_ACCESS_MODE_READ << W5500_RWB_OFFSET) | W5500_SPI_OP_MODE_VDM);

    V(TT_NET, "[%s] addr[0] = 0x%02x addr[1] = 0x%02x addr[2] = 0x%02x, len = %d\n",
      __func__, addr[0], addr[1], addr[2], len);

    if (w5500_lock(emac)) {
        if (len == W5500_SHORT_PIO_READ_LEN) {
            ret = w5500_read_short_pio(addr, value, len);
            w5500_unlock(emac);
            return ret;
        }

        do {
            if (retry_cnt > MAX_RETRY_COUNT) {
                nrc_usr_print("[%s] failed to allocate size %d\n", __func__, len + W5500_DATA_OFFSET_BYTES);
                w5500_unlock(emac);
                return NRC_FAIL;
            }
            buffer = pvPortMalloc(len + W5500_DATA_OFFSET_BYTES);
            if (!buffer) {
                // Memory allocation failed, wait for a short period before retrying
                _delay_ms(1);
            }
            retry_cnt++;
        } while (!buffer);

        /* read 3 more bytes for addr length */
        ret = nrc_spi_dma_read_command_checked(addr, sizeof(addr), buffer,
                                            len + W5500_DATA_OFFSET_BYTES) == 0 ? NRC_SUCCESS : NRC_FAIL;
        if (ret == NRC_SUCCESS)
            memcpy(value, &buffer[W5500_DATA_OFFSET_BYTES], len);
        V(TT_NET, "[%s] rx[0] = 0x%02x, rx[1] = 0x%02x, rx[2] = 0x%02x, rx[3] = 0x%02x\n\n",
          __func__, buffer[0], buffer[1], buffer[2], buffer[3]);

        vPortFree(buffer);
        w5500_unlock(emac);
    } else {
        ret = NRC_FAIL;
    }
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_send_command(emac_w5500_t *emac, uint8_t command, uint32_t timeout_ms)
{
    nrc_err_t ret = NRC_SUCCESS;
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_CR(0), &command, sizeof(command)), err, "write SCR failed\n");
    // after W5500 accepts the command, the command register will be cleared automatically
    uint32_t to = 0;
    for (to = 0; to < timeout_ms / 10; to++) {
        MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_CR(0), &command, sizeof(command)), err, "read SCR failed\n");
        if (!command) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    MAC_CHECK_ON_FALSE(to < timeout_ms / 10, NRC_FAIL, err, "send command timeout\n");

err:
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_get_tx_free_size(emac_w5500_t *emac, uint16_t *size)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint16_t free0, free1 = 0;
    int retry_count = 0;
    // read TX_FSR register more than once, until we get the same value
    // this is a trick because we might be interrupted between reading the high/low part of the TX_FSR register (16 bits in length)
    do {
        MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_TX_FSR(0), &free0, sizeof(free0)), err, "read TX FSR failed\n");
        MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_TX_FSR(0), &free1, sizeof(free1)), err, "read TX FSR failed\n");
        if (++retry_count == W5500_RX_SIZE_READ_MAX_RETRY && free0 != free1) {
            ret = NRC_FAIL;
            goto err;
        }
    } while (free0 != free1);

    *size = __builtin_bswap16(free0);

err:
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_get_rx_received_size(emac_w5500_t *emac, uint16_t *size)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint16_t received0 = 0;
    uint16_t received1 = 0;

    for (int retry_count = 0; retry_count < W5500_RX_SIZE_READ_MAX_RETRY; retry_count++) {
        MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_RX_RSR(0), &received0, sizeof(received0)), err, "read RX RSR failed\n");
        MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_RX_RSR(0), &received1, sizeof(received1)), err, "read RX RSR failed\n");
        if (received0 == received1) {
            *size = __builtin_bswap16(received0);
            return NRC_SUCCESS;
        }
    }

    ret = NRC_FAIL;

err:
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_drain_rx_buffer(emac_w5500_t *emac)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint16_t rx_write_offset = 0;

    MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_RX_WR(0), &rx_write_offset, sizeof(rx_write_offset)),
              err, "read RX WR failed\n");
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_RX_RD(0), &rx_write_offset, sizeof(rx_write_offset)),
              err, "write RX RD failed\n");
    MAC_CHECK(w5500_send_command(emac, W5500_SCR_RECV, 100),
              err, "issue RECV command failed\n");

err:
    emac->packets_remain = false;
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_write_buffer(emac_w5500_t *emac, const void *buffer, uint32_t len, uint16_t offset)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint32_t remain = len;
    const uint8_t *buf = buffer;
    offset %= W5500_TX_MEM_SIZE;
    if (offset + len > W5500_TX_MEM_SIZE) {
        remain = (offset + len) % W5500_TX_MEM_SIZE;
        len = W5500_TX_MEM_SIZE - offset;
        MAC_CHECK(w5500_write(emac, W5500_MEM_SOCK_TX(0, offset), buf, len), err, "write TX buffer failed\n");
        offset += len;
        buf += len;
    }
    MAC_CHECK(w5500_write(emac, W5500_MEM_SOCK_TX(0, offset), buf, remain), err, "write TX buffer failed\n");

err:
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_read_buffer(emac_w5500_t *emac, void *buffer, uint32_t len, uint16_t offset)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint32_t remain = len;
    uint8_t *buf = buffer;
    offset %= W5500_RX_MEM_SIZE;
    if (offset + len > W5500_RX_MEM_SIZE) {
        remain = (offset + len) % W5500_RX_MEM_SIZE;
        len = W5500_RX_MEM_SIZE - offset;
        MAC_CHECK(w5500_read(emac, W5500_MEM_SOCK_RX(0, offset), buf, len), err, "read RX buffer failed\n");
        offset += len;
        buf += len;
    }
    MAC_CHECK(w5500_read(emac, W5500_MEM_SOCK_RX(0, offset), buf, remain), err, "read RX buffer failed\n");

err:
    return ret;
}

static bool w5500_should_log_rx_diag(emac_w5500_t *emac, uint32_t *event_id)
{
    uint32_t count = ++emac->rx_diag_event_count;

    *event_id = count;
    return count <= W5500_RX_DIAG_INITIAL_LOG_COUNT ||
           (count & (count - 1)) == 0;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t w5500_read_reg16(
    emac_w5500_t *emac, uint32_t address, uint16_t *value)
{
    uint16_t raw = 0;
    nrc_err_t ret = w5500_read(emac, address, &raw, sizeof(raw));

    if (ret == NRC_SUCCESS) {
        *value = __builtin_bswap16(raw);
    }
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static void w5500_log_rx_diag(
    emac_w5500_t *emac, const char *reason, uint16_t observed_rsr,
    bool initial_rd_valid, uint16_t initial_rd, uint16_t initial_frame_len,
    uint32_t buffer_size)
{
    uint32_t event_id = 0;
    uint16_t current_rsr = 0;
    uint16_t current_rd = 0;
    uint16_t current_wr = 0;
    uint16_t current_frame_len = 0;
    uint8_t sock_ir = 0;
    uint8_t sock_sr = 0;
    uint8_t sock_cr = 0;
    uint8_t sir = 0;
    uint8_t phycfg = 0;
    uint8_t valid_mask = 0;

    if (!w5500_should_log_rx_diag(emac, &event_id)) {
        return;
    }

    if (w5500_read_reg16(emac, W5500_REG_SOCK_RX_RSR(0), &current_rsr) == NRC_SUCCESS) {
        valid_mask |= 1U << 0;
    }
    if (w5500_read_reg16(emac, W5500_REG_SOCK_RX_RD(0), &current_rd) == NRC_SUCCESS) {
        uint16_t raw_frame_len = 0;

        valid_mask |= 1U << 1;
        if (w5500_read_buffer(emac, &raw_frame_len, sizeof(raw_frame_len), current_rd) == NRC_SUCCESS) {
            current_frame_len = __builtin_bswap16(raw_frame_len);
            valid_mask |= 1U << 2;
        }
    }
    if (w5500_read_reg16(emac, W5500_REG_SOCK_RX_WR(0), &current_wr) == NRC_SUCCESS) {
        valid_mask |= 1U << 3;
    }
    if (w5500_read(emac, W5500_REG_SOCK_IR(0), &sock_ir, sizeof(sock_ir)) == NRC_SUCCESS) {
        valid_mask |= 1U << 4;
    }
    if (w5500_read(emac, W5500_REG_SOCK_SR(0), &sock_sr, sizeof(sock_sr)) == NRC_SUCCESS) {
        valid_mask |= 1U << 5;
    }
    if (w5500_read(emac, W5500_REG_SOCK_CR(0), &sock_cr, sizeof(sock_cr)) == NRC_SUCCESS) {
        valid_mask |= 1U << 6;
    }
    if (w5500_read(emac, W5500_REG_SIR, &sir, sizeof(sir)) == NRC_SUCCESS &&
        w5500_read(emac, W5500_REG_PHYCFGR, &phycfg, sizeof(phycfg)) == NRC_SUCCESS) {
        valid_mask |= 1U << 7;
    }

    nrc_usr_print("[W5500_RX_GUARD] event=%lu reason=%s tick=%lu rsr=%u frame=%u "
                  "capacity=%lu rd_valid=%u rd=0x%04x\n",
                  (unsigned long)event_id, reason, (unsigned long)xTaskGetTickCount(),
                  observed_rsr, initial_frame_len, (unsigned long)buffer_size,
                  initial_rd_valid ? 1U : 0U, initial_rd);
    nrc_usr_print("[W5500_RX_GUARD] event=%lu valid=0x%02x current_rsr=%u "
                  "rd=0x%04x wr=0x%04x delta=%u frame=%u ir=0x%02x "
                  "sr=0x%02x cr=0x%02x sir=0x%02x phy=0x%02x\n",
                  (unsigned long)event_id, valid_mask, current_rsr, current_rd,
                  current_wr, (uint16_t)(current_wr - current_rd), current_frame_len,
                  sock_ir, sock_sr, sock_cr, sir, phycfg);
}

static nrc_err_t w5500_set_mac_addr(emac_w5500_t *emac)
{
    nrc_err_t ret = NRC_SUCCESS;
    MAC_CHECK(w5500_write(emac, W5500_REG_MAC, emac->addr, 6), err, "write MAC address register failed\n");

err:
    return ret;
}

static nrc_err_t w5500_reset(emac_w5500_t *emac)
{
    nrc_err_t ret = NRC_SUCCESS;
    /* software reset */
    uint8_t mr = W5500_MR_RST; // Set RST bit (auto clear)
    MAC_CHECK(w5500_write(emac, W5500_REG_MR, &mr, sizeof(mr)), err, "write MR failed\n");
    uint32_t to = 0;
    for (to = 0; to < emac->sw_reset_timeout_ms / 10; to++) {
        MAC_CHECK(w5500_read(emac, W5500_REG_MR, &mr, sizeof(mr)), err, "read MR failed\n");
        if (!(mr & W5500_MR_RST)) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    MAC_CHECK_ON_FALSE(to < emac->sw_reset_timeout_ms / 10, NRC_FAIL, err, "reset timeout\n");

err:
    return ret;
}

static nrc_err_t w5500_verify_id(emac_w5500_t *emac)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint8_t version = 0;
    MAC_CHECK(w5500_read(emac, W5500_REG_VERSIONR, &version, sizeof(version)), err, "read VERSIONR failed\n");
    // W5500 doesn't have chip ID, we just print the version number instead
    I(TT_NET, "version=%x\n", version);

err:
    return ret;
}

static nrc_err_t w5500_setup_default(emac_w5500_t *emac)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint8_t reg_value = 16;

    // Only SOCK0 can be used as MAC RAW mode, so we give the whole buffer (16KB TX and 16KB RX) to SOCK0
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_RXBUF_SIZE(0), &reg_value, sizeof(reg_value)), err, "set rx buffer size failed\n");
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_TXBUF_SIZE(0), &reg_value, sizeof(reg_value)), err, "set tx buffer size failed\n");
    reg_value = 0;
    for (int i = 1; i < 8; i++) {
        MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_RXBUF_SIZE(i), &reg_value, sizeof(reg_value)), err, "set rx buffer size failed\n");
        MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_TXBUF_SIZE(i), &reg_value, sizeof(reg_value)), err, "set tx buffer size failed\n");
    }

    /* Enable ping block, disable PPPoE, WOL */
    reg_value = W5500_MR_PB;
    MAC_CHECK(w5500_write(emac, W5500_REG_MR, &reg_value, sizeof(reg_value)), err, "write MR failed\n");
    /* Disable interrupt for all sockets by default */
    reg_value = 0;
    MAC_CHECK(w5500_write(emac, W5500_REG_SIMR, &reg_value, sizeof(reg_value)), err, "write SIMR failed\n");
    /* Enable MAC RAW mode for SOCK0, enable MAC filter, no blocking broadcast and multicast */
    reg_value = W5500_SMR_MAC_RAW | W5500_SMR_MAC_FILTER;
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_MR(0), &reg_value, sizeof(reg_value)), err, "write SMR failed\n");
    /* Enable receive event for SOCK0 */
    reg_value = W5500_SIR_RECV;
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_IMR(0), &reg_value, sizeof(reg_value)), err, "write SOCK0 IMR failed\n");
    /* Set the interrupt re-assert level to maximum (~1.5ms) to lower the chances of missing it */
    uint16_t int_level = __builtin_bswap16(0xFFFF);
    MAC_CHECK(w5500_write(emac, W5500_REG_INTLEVEL, &int_level, sizeof(int_level)), err, "write INTLEVEL failed\n");

err:
    return ret;
}

/* Socket helpers: caller holds io_lock. They never change emac->link. */
static nrc_err_t w5500_socket_close(emac_w5500_t *emac);

static nrc_err_t w5500_socket_open(emac_w5500_t *emac)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint8_t reg_value = W5500_SIMR_SOCK0;

    /* A failed SPI transaction may have left SEND running. Require a
     * completed CLOSE before OPEN resets the socket's packet pointers. */
    MAC_CHECK(w5500_socket_close(emac), err, "close SOCK0 before OPEN failed\n");
    /* open SOCK0 */
    MAC_CHECK(w5500_send_command(emac, W5500_SCR_OPEN, 100), err, "issue OPEN command failed\n");
    /* enable interrupt for SOCK0 */
    MAC_CHECK(w5500_write(emac, W5500_REG_SIMR, &reg_value, sizeof(reg_value)), err, "write SIMR failed\n");
    emac->sock_open = true;
err:
    return ret;
}

static nrc_err_t w5500_socket_close(emac_w5500_t *emac)
{
    nrc_err_t ret = NRC_SUCCESS;
    uint8_t reg_value = 0;

    /* Even a failed close leaves SOCK0 in an unknown state: reopen it. */
    emac->sock_open = false;
    /* disable interrupt */
    MAC_CHECK(w5500_write(emac, W5500_REG_SIMR, &reg_value, sizeof(reg_value)), err, "write SIMR failed\n");
    /* close SOCK0 */
    MAC_CHECK(w5500_send_command(emac, W5500_SCR_CLOSE, 100), err, "issue CLOSE command failed\n");
err:
    return ret;
}

static inline bool is_w5500_sane_for_rxtx(emac_w5500_t *emac);

/* Reopen SOCK0 while the MAC is up but the socket is not, e.g. after a
 * recovery whose OPEN failed on a transient SPI error. A PHY without link
 * is left to set_link(); retrying OPEN there would only churn the socket. */
static nrc_err_t w5500_socket_retry_open(emac_w5500_t *emac)
{
    if (emac->link != ETH_LINK_UP)
        return NRC_FAIL;
    if (emac->sock_open)
        return NRC_SUCCESS;
    if (!is_w5500_sane_for_rxtx(emac))
        return NRC_FAIL;
    return w5500_socket_open(emac);
}

static nrc_err_t emac_w5500_start(esp_eth_mac_t *mac)
{
    nrc_err_t ret = NRC_SUCCESS;
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    if (xSemaphoreTakeRecursive(emac->io_lock, portMAX_DELAY) != pdTRUE)
        return NRC_FAIL;
    MAC_CHECK(w5500_socket_open(emac), err, "open SOCK0 failed\n");

    emac->link = ETH_LINK_UP;
err:
    xSemaphoreGiveRecursive(emac->io_lock);
    return ret;
}

static nrc_err_t emac_w5500_stop(esp_eth_mac_t *mac)
{
    nrc_err_t ret = NRC_SUCCESS;
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    if (xSemaphoreTakeRecursive(emac->io_lock, portMAX_DELAY) != pdTRUE)
        return NRC_FAIL;
    MAC_CHECK(w5500_socket_close(emac), err, "close SOCK0 failed\n");

    emac->link = ETH_LINK_DOWN;
err:
    xSemaphoreGiveRecursive(emac->io_lock);
    return ret;
}

#ifdef ENABLE_ETHERNET_INTERRUPT
ATTR_NC __attribute__((optimize("O3"))) static void w5500_intr_handler(int vector)
{
    int input_high;

    if (nrc_gpio_inputb(interrupt_pin, &input_high) < 0) {
        return;
    }

#ifdef NRC7292
    if (input_high) {
        V(TT_NET, "[%s] input high\n", __func__);
#else
    if (!input_high) {
        V(TT_NET, "[%s] input low\n", __func__);
#endif
        interrupt_vector = vector;
        system_irq_mask(interrupt_vector);

        emac_w5500_t *emac = (emac_w5500_t *)isr_arg;
        if (!emac || !emac->rx_running || !emac->rx_task_hdl)
            return;
        BaseType_t high_task_wakeup = pdFALSE;
        /* notify w5500 task */
        vTaskNotifyGiveFromISR(emac->rx_task_hdl, &high_task_wakeup);
        if (high_task_wakeup != pdFALSE) {
            V(TT_NET, "[%s] calling portYIELD_FROM_ISR\n", __func__);
            portYIELD_FROM_ISR(high_task_wakeup);
        }

    } else {
#ifdef NRC7292
        V(TT_NET, "[%s] input low\n", __func__);
#else
        V(TT_NET, "[%s] input high\n", __func__);
#endif
    }
}
#endif

/* Without TX traffic nothing else reopens SOCK0 after a failed recovery. */
static void w5500_rx_retry_socket(emac_w5500_t *emac)
{
    if (xSemaphoreTakeRecursive(emac->io_lock, portMAX_DELAY) != pdTRUE)
        return;
    TickType_t now = xTaskGetTickCount();
    TickType_t since = now - emac->sock_retry_tick;
    if (emac->link == ETH_LINK_UP && !emac->sock_open &&
        since >= pdMS_TO_TICKS(W5500_SOCK_RETRY_MS)) {
        emac->sock_retry_tick = now;
        if (w5500_socket_retry_open(emac) == NRC_SUCCESS)
            I(TT_NET, "SOCK0 reopened\n");
    }
    xSemaphoreGiveRecursive(emac->io_lock);
}

ATTR_NC __attribute__((optimize("O3"))) static void emac_w5500_task(void *arg)
{
    emac_w5500_t *emac = (emac_w5500_t *)arg;
    uint8_t status = 0;
    uint8_t *buffer = NULL;
    uint32_t length = 0;
    int int_bit = 0;

    while (emac->rx_running) {
#ifdef ENABLE_ETHERNET_INTERRUPT
        // check if the task receives any notification
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) == 0) {    // if no notification for 1 sec...
            nrc_gpio_inputb(interrupt_pin, &int_bit);
#ifdef NRC7292
            if (int_bit == 0)
#else
            if (int_bit == 1)
#endif
            {
                // ...and no interrupt asserted
                V(TT_NET, "[%s] continue int_bit = %d\n", __func__, int_bit);
                /* Inspect RX_RSR below in case an earlier read/alloc failed. */
            }
        }
#else
        /* Polling Interrupt GPIO.*/
        vTaskDelay(pdMS_TO_TICKS(1000) / 20);
        nrc_gpio_inputb(interrupt_pin, &int_bit);
        /* A pending frame may no longer assert INTn after acknowledgement. */
#endif
        if (!emac->rx_running)
            break;
        if (emac->link == ETH_LINK_UP && !emac->sock_open)
            w5500_rx_retry_socket(emac);
        V(TT_NET, "[%s] interrupt asserted bit = %d\n", __func__, int_bit);
        /* RECV may already have been acknowledged before a transient failure.
         * Check the unread bytes as well, rather than requiring a new edge. */
        uint16_t pending = 0;
        bool retry_rx = false;
        status = 0;
        if (w5500_read(emac, W5500_REG_SOCK_IR(0), &status, sizeof(status)) != NRC_SUCCESS) {
            retry_rx = true;
            goto rearm;
        }
        if (status & W5500_SIR_RECV) {
            uint8_t ack = W5500_SIR_RECV;
            if (w5500_write(emac, W5500_REG_SOCK_IR(0), &ack, sizeof(ack)) != NRC_SUCCESS) {
                retry_rx = true;
                goto rearm;
            }
        } else if (w5500_get_rx_received_size(emac, &pending) != NRC_SUCCESS) {
            retry_rx = true;
            goto rearm;
        }
        if ((status & W5500_SIR_RECV) || pending) {
            do {
                length = ETH_MAX_PACKET_SIZE;
                buffer = pvPortMalloc(length);
                if (!buffer) {
                    retry_rx = true;
                    break;
                }
                if (emac->parent.receive(&emac->parent, buffer, &length) != NRC_SUCCESS) {
                    vPortFree(buffer);
                    retry_rx = true;
                    break;
                }
                if (length)
                    emac->eth->stack_input(emac->eth, buffer, length);
                else
                    vPortFree(buffer);
            } while (emac->packets_remain);
        }
rearm:
        (void)retry_rx; /* polling mode simply retries on the next period */
#ifdef ENABLE_ETHERNET_INTERRUPT
        if (interrupt_vector != -1) {
            system_irq_unmask(interrupt_vector);
        }
        if (retry_rx) {
            vTaskDelay(pdMS_TO_TICKS(10));
            xTaskNotifyGive(xTaskGetCurrentTaskHandle());
        }
#endif

    }
    /* Park here: the stopper owns rx_task_hdl and deletes this task. Never
     * clear the handle or self-delete, so the stopper cannot see it vanish. */
    xSemaphoreGive(emac->rx_exit);
    for (;;)
        vTaskSuspend(NULL);
}

static nrc_err_t emac_w5500_set_mediator(esp_eth_mac_t *mac, esp_eth_mediator_t *eth)
{
    nrc_err_t ret = NRC_SUCCESS;
    MAC_CHECK_ON_FALSE(eth, NRC_FAIL, err, "can't set mac's mediator to null\n");
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    emac->eth = eth;
    return NRC_SUCCESS;
err:
    return ret;
}

static nrc_err_t emac_w5500_write_phy_reg(esp_eth_mac_t *mac, uint32_t phy_addr, uint32_t phy_reg, uint32_t reg_value)
{
    nrc_err_t ret = NRC_SUCCESS;
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    // PHY register and MAC registers are mixed together in W5500
    // The only PHY register is PHYCFGR
    MAC_CHECK_ON_FALSE(phy_reg == W5500_REG_PHYCFGR, NRC_FAIL, err, "wrong PHY register\n");
    MAC_CHECK(w5500_write(emac, W5500_REG_PHYCFGR, &reg_value, sizeof(uint8_t)), err, "write PHY register failed\n");

err:
    return ret;
}

static nrc_err_t emac_w5500_read_phy_reg(esp_eth_mac_t *mac, uint32_t phy_addr, uint32_t phy_reg, uint32_t *reg_value)
{
    nrc_err_t ret = NRC_SUCCESS;
    MAC_CHECK_ON_FALSE(reg_value, NRC_FAIL, err, "can't set reg_value to null\n");
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    // PHY register and MAC registers are mixed together in W5500
    // The only PHY register is PHYCFGR
    MAC_CHECK_ON_FALSE(phy_reg == W5500_REG_PHYCFGR, NRC_FAIL, err, "wrong PHY register\n");
    MAC_CHECK(w5500_read(emac, W5500_REG_PHYCFGR, reg_value, sizeof(uint8_t)), err, "read PHY register failed\n");

err:
    return ret;
}

static nrc_err_t emac_w5500_set_addr(esp_eth_mac_t *mac, uint8_t *addr)
{
    nrc_err_t ret = NRC_SUCCESS;
    MAC_CHECK_ON_FALSE(addr, NRC_FAIL, err, "invalid argument\n");
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    memcpy(emac->addr, addr, 6);
    MAC_CHECK(w5500_set_mac_addr(emac), err, "set mac address failed\n");

err:
    return ret;
}

static nrc_err_t emac_w5500_get_addr(esp_eth_mac_t *mac, uint8_t *addr)
{
    nrc_err_t ret = NRC_SUCCESS;
    MAC_CHECK_ON_FALSE(addr, NRC_FAIL, err, "invalid argument\n");
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    memcpy(addr, emac->addr, 6);

err:
    return ret;
}

static nrc_err_t emac_w5500_set_link(esp_eth_mac_t *mac, eth_link_t link)
{
    nrc_err_t ret = NRC_SUCCESS;
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    if (xSemaphoreTakeRecursive(emac->io_lock, portMAX_DELAY) != pdTRUE)
        return NRC_FAIL;


    switch (link) {
    case ETH_LINK_UP:
        I(TT_NET, "link is up\n");
        MAC_CHECK(mac->start(mac), err, "w5500 start failed\n");
        break;
    case ETH_LINK_DOWN:
        I(TT_NET, "link is down\n");
        MAC_CHECK(mac->stop(mac), err, "w5500 stop failed\n");
        break;
    default:
        MAC_CHECK_ON_FALSE(false, NRC_FAIL, err, "unknown link status\n");
        break;
    }

err:
    xSemaphoreGiveRecursive(emac->io_lock);
    return ret;
}

static nrc_err_t emac_w5500_set_speed(esp_eth_mac_t *mac, eth_speed_t speed)
{
    nrc_err_t ret = NRC_SUCCESS;
    switch (speed) {
    case ETH_SPEED_10M:
        I(TT_NET, "working in 10Mbps\n");
        break;
    case ETH_SPEED_100M:
        I(TT_NET, "working in 100Mbps\n");
        break;
    default:
        MAC_CHECK_ON_FALSE(false, NRC_FAIL, err, "unknown speed\n");
        break;
    }

err:
    return ret;
}

static nrc_err_t emac_w5500_set_duplex(esp_eth_mac_t *mac, eth_duplex_t duplex)
{
    nrc_err_t ret = NRC_SUCCESS;
    switch (duplex) {
    case ETH_DUPLEX_HALF:
        I(TT_NET, "working in half duplex\n");
        break;
    case ETH_DUPLEX_FULL:
        I(TT_NET, "working in full duplex\n");
        break;
    default:
        MAC_CHECK_ON_FALSE(false, NRC_FAIL, err, "unknown duplex\n");
        break;
    }

err:
    return ret;
}

static nrc_err_t emac_w5500_set_promiscuous(esp_eth_mac_t *mac, bool enable)
{
    nrc_err_t ret = NRC_SUCCESS;
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    uint8_t smr = 0;
    MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_MR(0), &smr, sizeof(smr)), err, "read SMR failed\n");
    if (enable) {
        smr &= ~W5500_SMR_MAC_FILTER;
    } else {
        smr |= W5500_SMR_MAC_FILTER;
    }
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_MR(0), &smr, sizeof(smr)), err, "write SMR failed\n");

err:
    return ret;
}

static nrc_err_t emac_w5500_enable_flow_ctrl(esp_eth_mac_t *mac, bool enable)
{
    /* w5500 doesn't support flow control function, so accept any value */
    return NRC_FAIL;
}

static nrc_err_t emac_w5500_set_peer_pause_ability(esp_eth_mac_t *mac, uint32_t ability)
{
    /* w5500 doesn't suppport PAUSE function, so accept any value */
    return NRC_FAIL;
}

ATTR_NC __attribute__((optimize("O3"))) static inline bool is_w5500_sane_for_rxtx(emac_w5500_t *emac)
{
    uint8_t phycfg;
    /* phy is ok for rx and tx operations if bits RST and LNK are set (no link down, no reset) */
    if (w5500_read(emac, W5500_REG_PHYCFGR, &phycfg, 1) == NRC_SUCCESS && ((phycfg & 0x81) == 0x81)) {
        return true;
    }
    return false;
}

ATTR_NC  __attribute__((optimize("O3"))) static nrc_err_t emac_w5500_transmit(esp_eth_mac_t *mac, uint8_t *buf, uint32_t length)
{
    nrc_err_t ret = NRC_SUCCESS;
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    if (xSemaphoreTakeRecursive(emac->io_lock, portMAX_DELAY) != pdTRUE)
        return NRC_FAIL;
    uint16_t offset = 0;
    bool tx_committed = false;

    if (emac->link == ETH_LINK_DOWN) {
        ret = NRC_FAIL;
        goto err;
    }
    /* A failed recovery left SOCK0 closed: reopen it while the PHY has link. */
    if (w5500_socket_retry_open(emac) != NRC_SUCCESS) {
        ret = NRC_FAIL;
        goto err;
    }
#ifdef ETH_LED_TRX_BLINK
    nrc_gpio_outputb(GPIO_TX_LED, GPIO_LED_ON);
#endif /* ETH_LED_TRX_BLINK */
    // check if there're free memory to store this packet
    uint16_t free_size = 0;
    MAC_CHECK(w5500_get_tx_free_size(emac, &free_size), err, "get free size failed\n");
    MAC_CHECK_ON_FALSE(length <= free_size, NRC_FAIL, err, "free size (%d) < send length (%d)\n", length, free_size);
    // get current write pointer
    MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_TX_WR(0), &offset, sizeof(offset)), err, "read TX WR failed\n");
    offset = __builtin_bswap16(offset);
    // copy data to tx memory
    MAC_CHECK(w5500_write_buffer(emac, buf, length, offset), err, "write frame failed\n");
    /* Clear stale completion before committing TX_WR: a failed clear must
     * not leave an unsent frame queued for the next SEND. */
    uint8_t clear_send = W5500_SIR_SEND;
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_IR(0), &clear_send, sizeof(clear_send)), err, "clear stale SEND failed\n");
    // update write pointer
    offset += length;
    offset = __builtin_bswap16(offset);
    /* Even an error return cannot prove that the pointer write or a later
     * SEND did not reach the chip. Recover rather than rolling TX_WR back. */
    tx_committed = true;
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_TX_WR(0), &offset, sizeof(offset)), err, "write TX WR failed\n");
    // issue SEND command
    MAC_CHECK(w5500_send_command(emac, W5500_SCR_SEND, 100), err, "issue SEND command failed\n");

    // pooling the TX done event
    TickType_t started = xTaskGetTickCount();
    uint8_t status = 0;
    while (!(status & W5500_SIR_SEND)) {
        MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_IR(0), &status, sizeof(status)), err, "read SOCK0 IR failed\n");
        if (status & W5500_SIR_SEND)
            break;
        if (!is_w5500_sane_for_rxtx(emac) ||
            (TickType_t)(xTaskGetTickCount() - started) >= pdMS_TO_TICKS(100)) {
            ret = NRC_FAIL;
            goto err;
        }
        vTaskDelay(1);
    }
    /* SEND_OK confirms that TX_RD consumed this frame. A failed event
     * acknowledgement can be retried before the next commit; it must not
     * reset the socket and discard unrelated pending RX frames. */
    tx_committed = false;
    // clear the event bit
    status  = W5500_SIR_SEND;
    MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_IR(0), &status, sizeof(status)), err, "write SOCK0 IR failed\n");
#ifdef ETH_LED_TRX_BLINK
    nrc_gpio_outputb(GPIO_TX_LED, GPIO_LED_OFF);
#endif /* ETH_LED_TRX_BLINK */
err:
    if (ret != NRC_SUCCESS && tx_committed) {
        /* Drop uncertain TX state on every post-commit failure. A failed
         * CLOSE/OPEN leaves sock_open false for the next TX or RX retry. */
        (void)w5500_socket_close(emac);
        (void)w5500_socket_retry_open(emac);
        emac->packets_remain = false;
    }
    xSemaphoreGiveRecursive(emac->io_lock);
    return ret;
}

ATTR_NC __attribute__((optimize("O3"))) static nrc_err_t emac_w5500_receive(esp_eth_mac_t *mac, uint8_t *buf, uint32_t *length)
{
    nrc_err_t ret = NRC_SUCCESS;
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    if (xSemaphoreTakeRecursive(emac->io_lock, portMAX_DELAY) != pdTRUE)
        return NRC_FAIL;
    uint32_t buffer_size = *length;
    uint16_t offset = 0;
    uint16_t frame_len = 0;
    uint16_t rx_len = 0;
    uint16_t remain_bytes = 0;

    *length = 0;
    emac->packets_remain = false;

#ifdef ETH_LED_TRX_BLINK
    nrc_gpio_outputb(GPIO_RX_LED, GPIO_LED_ON);
#endif /*ETH_LED_TRX_BLINK */
    if (w5500_get_rx_received_size(emac, &remain_bytes) != NRC_SUCCESS) {
        w5500_log_rx_diag(emac, "unstable-rsr", 0, false, 0, 0, buffer_size);
        ret = NRC_FAIL;
        goto err;
    }
    if (remain_bytes > W5500_RX_MEM_SIZE || (remain_bytes > 0 && remain_bytes < 2)) {
        w5500_log_rx_diag(emac, "invalid-rsr", remain_bytes, false, 0, 0, buffer_size);
        MAC_CHECK(w5500_drain_rx_buffer(emac), err, "drain RX buffer failed\n");
        ret = NRC_FAIL;
        goto err;
    }
    if (remain_bytes) {
        // get current read pointer
        MAC_CHECK(w5500_read(emac, W5500_REG_SOCK_RX_RD(0), &offset, sizeof(offset)), err, "read RX RD failed\n");
        offset = __builtin_bswap16(offset);
        // read head first
        MAC_CHECK(w5500_read_buffer(emac, &frame_len, sizeof(frame_len), offset), err, "read frame header failed\n");
        frame_len = __builtin_bswap16(frame_len);
        if (frame_len < 2 || frame_len > remain_bytes ||
            (uint32_t)(frame_len - 2) > buffer_size || frame_len - 2 > ETH_MAX_PACKET_SIZE) {
            w5500_log_rx_diag(emac, "invalid-frame", remain_bytes, true, offset,
                              frame_len, buffer_size);
            MAC_CHECK(w5500_drain_rx_buffer(emac), err, "drain RX buffer failed\n");
            ret = NRC_FAIL;
            goto err;
        }
        rx_len = frame_len - 2; // data size includes 2 bytes of header
        offset += 2;
        // read the payload
        MAC_CHECK(w5500_read_buffer(emac, buf, rx_len, offset), err, "read payload failed, len=%d, offset=%d\n", rx_len, offset);
        offset += rx_len;
        // update read pointer
        offset = __builtin_bswap16(offset);
        MAC_CHECK(w5500_write(emac, W5500_REG_SOCK_RX_RD(0), &offset, sizeof(offset)), err, "write RX RD failed\n");
        /* issue RECV command */
        MAC_CHECK(w5500_send_command(emac, W5500_SCR_RECV, 100), err, "issue RECV command failed\n");
        // check if there're more data need to process
        remain_bytes -= frame_len;
        emac->packets_remain = remain_bytes > 0;
    }

    *length = rx_len;
err:
    xSemaphoreGiveRecursive(emac->io_lock);
#ifdef ETH_LED_TRX_BLINK
    nrc_gpio_outputb(GPIO_RX_LED, GPIO_LED_OFF);
#endif /* ETH_LED_TRX_BLINK */
    return ret;
}

static nrc_err_t emac_gpio_interrupt_init(void)
{
    NRC_GPIO_CONFIG gpio_config = {0};

    V(TT_NET, "[%s] init ...\n", __func__);
#ifdef ENABLE_ETHERNET_INTERRUPT
    gpio_config.gpio_pin = interrupt_pin;
    gpio_config.gpio_dir = GPIO_INPUT;
    gpio_config.gpio_alt = GPIO_FUNC;
    if (nrc_gpio_config(&gpio_config) != NRC_SUCCESS)
        return NRC_FAIL;

#ifdef NRC7394
    nrc_gpio_trigger_config(INT_VECTOR0, TRIGGER_LEVEL, TRIGGER_LOW, true);
#endif

    if (nrc_gpio_register_interrupt_handler(INT_VECTOR0, interrupt_pin, w5500_intr_handler) == NRC_SUCCESS) {
        V(TT_NET, "[%s] Interrupt handler installed...\n", __func__);
    } else {
        V(TT_NET, "[%s] Interrupt handler install failed...\n", __func__);
        return NRC_FAIL;
    }
#else // ENABLE_ETHERNET_INTERRUPT
    gpio_config.gpio_pin = interrupt_pin;
    gpio_config.gpio_dir = GPIO_INPUT;
    gpio_config.gpio_mode = GPIO_PULL_UP;
    gpio_config.gpio_alt = GPIO_FUNC;
    if (nrc_gpio_config(&gpio_config) != NRC_SUCCESS)
        return NRC_FAIL;
#endif
    V(TT_NET, "[%s] return ...\n", __func__);
    return NRC_SUCCESS;
}

#ifdef ETH_LED_TRX_BLINK
static void emac_led_init(void)
{
    NRC_GPIO_CONFIG gpio_config = {0};
    gpio_config.gpio_pin = GPIO_TX_LED;
    gpio_config.gpio_dir = GPIO_OUTPUT;
    gpio_config.gpio_mode = GPIO_FLOATING;
    gpio_config.gpio_alt = GPIO_FUNC;
    nrc_gpio_config(&gpio_config);

    gpio_config.gpio_pin = GPIO_RX_LED;
    gpio_config.gpio_dir = GPIO_OUTPUT;
    gpio_config.gpio_mode = GPIO_FLOATING;
    gpio_config.gpio_alt = GPIO_FUNC;
    nrc_gpio_config(&gpio_config);
}
#endif /* ETH_LED_TRX_BLINK */

/* Join the RX task at its loop boundary; never delete it while DMA or
 * stack_input still owns memory. The ISR must not outlive its argument. */
static nrc_err_t w5500_stop_rx_task(emac_w5500_t *emac)
{
    /* Only init/deinit/del write rx_task_hdl after creation, so the task
     * cannot be deleted or the handle cleared between these steps. */
    TaskHandle_t task = emac->rx_task_hdl;

    if (task && task == xTaskGetCurrentTaskHandle())
        return NRC_FAIL;
    if (task) {
        emac->rx_running = false;
        xTaskNotifyGive(task);
        if (xSemaphoreTake(emac->rx_exit, portMAX_DELAY) != pdTRUE)
            return NRC_FAIL;
    }
#ifdef ENABLE_ETHERNET_INTERRUPT
    /* The task is parked, so it cannot unmask the IRQ again. */
    if (isr_arg == emac) {
        system_irq_mask(INT_VECTOR0);
        isr_arg = NULL;
        interrupt_vector = -1;
    }
#endif
    if (task) {
        emac->rx_task_hdl = NULL;
        vTaskDelete(task);
    }
    return NRC_SUCCESS;
}

static nrc_err_t emac_w5500_init(esp_eth_mac_t *mac)
{
    nrc_err_t ret = NRC_SUCCESS;
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    esp_eth_mediator_t *eth = emac->eth;

    if (emac->rx_task_hdl)
        return NRC_FAIL; /* already initialized */

#ifdef ETH_LED_TRX_BLINK
    emac_led_init();
#endif /* ETH_LED_TRX_BLINK */

    V(TT_NET, "[%s] call on_state_changed\n", __func__);
    MAC_CHECK(eth->on_state_changed(eth, ETH_STATE_LLINIT, NULL), err, "lowlevel init failed\n");
    /* reset w5500 */
    V(TT_NET, "[%s] call reset\n", __func__);
    MAC_CHECK(w5500_reset(emac), err, "reset w5500 failed\n");
    /* verify chip id */
    V(TT_NET, "[%s] call verify ID\n", __func__);
    MAC_CHECK(w5500_verify_id(emac), err, "verify chip ID failed\n");
    /* default setup of internal registers */
    V(TT_NET, "[%s] call w5500_setup_default\n", __func__);
    MAC_CHECK(w5500_setup_default(emac), err, "w5500 default setup failed\n");
    /* Only a fully initialized chip and mediator may receive interrupts. */
    emac->rx_running = true;
    MAC_CHECK_ON_FALSE(xTaskCreate(emac_w5500_task, "w5500_tsk", emac->rx_stack_size, emac,
                                  LWIP_TASK_PRIORITY, &emac->rx_task_hdl) == pdPASS,
                       NRC_FAIL, err, "create RX task failed\n");
    isr_arg = emac;
    MAC_CHECK(emac_gpio_interrupt_init(), err, "GPIO interrupt init failed\n");
    return NRC_SUCCESS;
err:
    w5500_stop_rx_task(emac);
//    gpio_isr_handler_remove(emac->int_gpio_num);
//    gpio_reset_pin(emac->int_gpio_num);
    eth->on_state_changed(eth, ETH_STATE_DEINIT, NULL);
    return ret;
}

static nrc_err_t emac_w5500_deinit(esp_eth_mac_t *mac)
{
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    if (w5500_stop_rx_task(emac) != NRC_SUCCESS)
        return NRC_FAIL;
    nrc_err_t ret = mac->stop(mac);
    emac->link = ETH_LINK_DOWN;
    if (emac->eth->on_state_changed(emac->eth, ETH_STATE_DEINIT, NULL) != NRC_SUCCESS)
        ret = NRC_FAIL;
    return ret;
}

static nrc_err_t emac_w5500_del(esp_eth_mac_t *mac)
{
    emac_w5500_t *emac = __containerof(mac, emac_w5500_t, parent);
    if (w5500_stop_rx_task(emac) != NRC_SUCCESS)
        return NRC_FAIL;
    vSemaphoreDelete(emac->rx_exit);
    vSemaphoreDelete(emac->io_lock);
    vSemaphoreDelete(emac->spi_lock);
    vPortFree(emac);
    return NRC_SUCCESS;
}

esp_eth_mac_t *esp_eth_mac_new_w5500(spi_device_t *w5500_spi, const eth_mac_config_t *mac_config, int gpio_int_pin)
{
    esp_eth_mac_t *ret = NULL;
    emac_w5500_t *emac = NULL;

    if (!w5500_spi || !mac_config)
        return NULL;
    interrupt_pin = gpio_int_pin;

    I(TT_NET, "[%s] spi_dma_init ....\n", __func__);
    memcpy(&w5500_spi_pio, w5500_spi, sizeof(w5500_spi_pio));
    MAC_CHECK_ON_FALSE(spi_dma_init(w5500_spi) == 0, NULL, err, "SPI DMA init failed\n");
    _delay_ms(100);

    MAC_CHECK_ON_FALSE(mac_config, NULL, err, "invalid argument\n");
    emac = pvPortCalloc(1, sizeof(emac_w5500_t));
    MAC_CHECK_ON_FALSE(emac, NULL, err, "no mem for MAC instance\n");

    atomic_init(&emac->rx_running, false);

    /* bind methods and attributes */
    emac->sw_reset_timeout_ms = mac_config->sw_reset_timeout_ms;
    emac->rx_stack_size = mac_config->rx_task_stack_size;
    emac->parent.set_mediator = emac_w5500_set_mediator;
    emac->parent.init = emac_w5500_init;
    emac->parent.deinit = emac_w5500_deinit;
    emac->parent.start = emac_w5500_start;
    emac->parent.stop = emac_w5500_stop;
    emac->parent.del = emac_w5500_del;
    emac->parent.write_phy_reg = emac_w5500_write_phy_reg;
    emac->parent.read_phy_reg = emac_w5500_read_phy_reg;
    emac->parent.set_addr = emac_w5500_set_addr;
    emac->parent.get_addr = emac_w5500_get_addr;
    emac->parent.set_speed = emac_w5500_set_speed;
    emac->parent.set_duplex = emac_w5500_set_duplex;
    emac->parent.set_link = emac_w5500_set_link;
    emac->parent.set_promiscuous = emac_w5500_set_promiscuous;
    emac->parent.set_peer_pause_ability = emac_w5500_set_peer_pause_ability;
    emac->parent.enable_flow_ctrl = emac_w5500_enable_flow_ctrl;
    emac->parent.transmit = emac_w5500_transmit;
    emac->parent.receive = emac_w5500_receive;
    /* create mutex */
    emac->io_lock = xSemaphoreCreateRecursiveMutex();
    MAC_CHECK_ON_FALSE(emac->io_lock, NULL, err, "create socket lock failed\n");
    emac->spi_lock = xSemaphoreCreateMutex();
    MAC_CHECK_ON_FALSE(emac->spi_lock, NULL, err, "create lock failed\n");
    emac->link = ETH_LINK_DOWN;

    emac->rx_exit = xSemaphoreCreateBinary();
    MAC_CHECK_ON_FALSE(emac->rx_exit, NULL, err, "create RX exit semaphore failed\n");
    return &(emac->parent);

err:
    if (emac) {
        if (emac->rx_exit) {
            vSemaphoreDelete(emac->rx_exit);
        }
        if (emac->io_lock) {
            vSemaphoreDelete(emac->io_lock);
        }
        if (emac->spi_lock) {
            vSemaphoreDelete(emac->spi_lock);
        }
        vPortFree(emac);
    }
    return ret;
}
