/*
 * MIT License
 *
 * Copyright (c) 2022 Newracom, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 */

#ifndef __NRC_API_PS_H__
#define __NRC_API_PS_H__

#ifdef __cplusplus
extern "C" {
#endif

#define WAKEUP_SOURCE_RTC (0x00000001L << 0)
#define WAKEUP_SOURCE_GPIO (0x00000001L << 1)

/* List of Wake up reasons, use nrc_ps_wakeup_reason() to retrieve wakeup reason */
enum nrc_ps_wakeup_reason {
	NRC_WAKEUP_REASON_COLDBOOT,
	NRC_WAKEUP_REASON_RTC,
	NRC_WAKEUP_REASON_GPIO,
	NRC_WAKEUP_REASON_TIM,
	NRC_WAKEUP_REASON_TIM_TIMER,
	NRC_WAKEUP_REASON_NDP_PAGING,
	NRC_WAKEUP_REASON_NOT_SUPPORTED
};

enum nrc_ps_gpio_ext {
	NRC_WAKEUP_GPIO_EXT0, /* GPIO 8, 10, 12, 14, 16, 18, 20, 22 */
	NRC_WAKEUP_GPIO_EXT1, /* GPIO 9, 11, 13, 15, 17, 19, 21, 23 */
	NRC_WAKEUP_GPIO_EXT2, /* GPIO 0 - 7 */
	NRC_WAKEUP_GPIO_EXT3, /* GPIO 24 - 31 */
};

/**********************************************
 * @fn nrc_err_t nrc_ps_deep_sleep(uint64_t sleep_ms)
 *
 * @brief Command the device to go to NONTIM mode deep sleep.
 * If used after a previous WiFi pairing has been completed, the device will utilize
 * the saved WiFi connection information in retention memory for faster pairing recovery.
 * Note that the sleep_ms parameter may be overridden by the BSS MAX IDLE set to AP,
 * with the default value being 3 minutes. The value of bss_max_idle parameter may be set
 * to override this default value when the nrc host driver is loaded in AP.
 *
 * @param sleep_ms: duration for deep sleep. The unit is ms. (>= 1000ms)
 *
 * @note Fast connect: after a power-on restore of the link the SDK holds
 *       the first such request made while connected (it blocks; not
 *       connected, the call sleeps alone and is not held) until the AP
 *       has answered the restore's probe: normally 2.5 s after the
 *       restore (4.5 s with PMF), up to 5.3 s (7.3 s) on the 210-station
 *       base; never more than 5.5 s (11.5 s), 9.2 s (15.2 s) on the
 *       210-station base. It fails if the link went; from an interrupt,
 *       the timer, tcpip or supplicant task or before the scheduler it
 *       fails at once; do not call it from the SYSTEM Task (console;
 *       the task the watchdog watches) (see
 *       nrc_wifi_get_recovered_by_fast_connect()).
 * @note Call it once the device has its IP. A packet still waiting for
 *       its ARP reply would be lost in deep sleep: connected, the call first
 *       waits for that reply, up to 1 s (with TWT: the agreed wake interval
 *       + 1 s up to a 10 s interval, else 3 s), before the PM1. Without a
 *       reply (server off, wrong address) that packet is dropped and the
 *       device sleeps: check the server's answer and send it again. Not
 *       from the tcpip thread (an lwIP callback): there it cannot wait.
 * @note Connected without TWT, the PM1 goes once there has been no TX or RX
 *       for the idle time set by nrc_ps_set_nontim_idle_ms() (default 30 ms),
 *       so a frame still in its retries is sent first; the call returns that
 *       much later. RX delays the PM1 only while frames keep coming closer
 *       than the idle time. If the PM1 gets no ACK within 20 s or the link is
 *       lost, it returns NRC_FAIL and the device stays awake.
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 *         On NRC_FAIL the device stays awake. Check nrc_wifi_get_state():
 *         - WIFI_STATE_CONNECTED: call it again to sleep.
 *         - WIFI_STATE_DISCONNECTED (link lost): connect again first. Called
 *           without a link, it sleeps alone and the wake has no link either.
 *         NRC_ERR_TWT_NO_AGREEMENT: TWT is started but the AP has not agreed
 *         yet; the device stays awake. Check nrc_ps_twt_get_status() and
 *         call again, or call nrc_ps_twt_stop() to sleep without TWT.
 *         Test for failure with != NRC_SUCCESS.
 ***********************************************/
nrc_err_t nrc_ps_deep_sleep(uint64_t sleep_ms);

/**********************************************
 * @fn nrc_err_t nrc_ps_set_nontim_idle_ms(uint32_t ms)
 *
 * @brief Set the idle time a connected nonTIM sleep (nrc_ps_deep_sleep()
 *        without TWT) waits with no TX or RX before it sends its PM1.
 *
 * @param ms: 0 sleeps at once (the earlier behavior), 1 ~ 10000 ms.
 *
 * @note The value is not kept over a deep sleep: after each wake it is 30 ms
 *       again, so call it in the app start code to keep another value.
 *
 * @return NRC_SUCCESS, or NRC_FAIL if ms is over 10000. Default 30 ms.
 ***********************************************/
nrc_err_t nrc_ps_set_nontim_idle_ms(uint32_t ms);

/**********************************************
 * @fn nrc_err_t nrc_ps_sleep_alone(uint64_t sleep_ms)
 *
 * @brief Command the device to go to NONTIM deep sleep.
 * Unlike nrc_ps_deep_sleep, it will not save pairing information,
 * potentially leading to longer WiFi reconnection time.
 * Additionally, this API will not override the sleep duration specified by the sleep_ms parameter.
 *
 * @param sleep_ms: duration for deep sleep. The unit is ms. (>= 1000ms)
 *                  Listen interval should be greater than sleep duration
 *
 * @note Fast connect: not held after a power-on restore of the link (a
 *       sleep that leaves the link: nothing to keep). The sleeps that keep
 *       it are held until the AP has answered the restore's probe
 *       (nrc_ps_wifi_tim_deep_sleep(), nrc_ps_deep_sleep();
 *       nrc_wifi_get_recovered_by_fast_connect() has the details).
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_sleep_alone(uint64_t sleep_ms);

/**********************************************
 * @fn nrc_err_t nrc_ps_sleep_forever()
 *
 * @brief Command the device to go to NONTIM deep sleep without timeout.
 * Unlike nrc_ps_deep_sleep, it will not save pairing information,
 * potentially leading to longer WiFi reconnection time.
 * Caution, user should supply other mechamism (such as GPIO) to wake the device up.
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_sleep_forever();

/**********************************************
 * @fn nrc_ps_wifi_tim_deep_sleep(uint32_t idle_timout_ms, uint32_t sleep_ms)
 *
 * @brief The function commands device to WiFi TIM sleep.
 *        The WiFi wakes up if Traffic Indication Map signal received or sleep duration expired.
 *        If sleep_ms is set to 0, the device will wakeup only for TIM traffic.
 *
 * @param idle_timout_ms: wait time before entering the modem sleep. The unit is ms.  (0 <= time <= 10000ms;
 *                        a larger value is replaced by 100ms)
 *
 * @param sleep_ms: duration for deep sleep. The unit is ms. (0(not use) or time >= 1000ms)
 *                  Listen interval should be greater than sleep duration
 *                  With TWT on, the wake comes at the first SP after sleep_ms
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 *         On NRC_FAIL the device stays awake. Check nrc_wifi_get_state():
 *         - WIFI_STATE_CONNECTED: call it again to sleep.
 *         - WIFI_STATE_DISCONNECTED (link lost): connect again first. Called
 *           without a link, it always fails.
 *         NRC_ERR_TWT_NO_AGREEMENT: TWT is started but the AP has not agreed
 *         yet; the device stays awake. Check nrc_ps_twt_get_status() and
 *         call again, or call nrc_ps_twt_stop() to sleep without TWT.
 *         Test for failure with != NRC_SUCCESS.
 *
 * @note Fast connect: after a power-on restore of the link the SDK holds
 *       the first such request (it blocks) until the AP has answered the
 *       restore's probe: normally 2.5 s after the restore (4.5 s with
 *       PMF), up to 5.3 s (7.3 s) on the 210-station base; never more
 *       than 5.5 s (11.5 s), 9.2 s (15.2 s) on the 210-station base. It
 *       fails if the link went; from an interrupt, the timer, tcpip or
 *       supplicant task or before the scheduler it fails at once (see
 *       nrc_wifi_get_recovered_by_fast_connect()).
 * @note Call it once the device has its IP. A packet still waiting for
 *       its ARP reply would be lost in deep sleep: the call first waits for
 *       that reply, up to 1 s (with TWT: the agreed wake interval + 1 s up
 *       to a 10 s interval, else 3 s), before the PM1. Without a reply
 *       (server off, wrong address) that packet is dropped and the device
 *       sleeps: check the server's answer and send it again. Not from the
 *       tcpip thread (an lwIP callback): there it cannot wait.
 * @NOTE tim-mode deep sleep consumpts more power than nontim by checking beacons periodically during deep sleep
 ***********************************************/
nrc_err_t nrc_ps_wifi_tim_deep_sleep(uint32_t idle_timout_ms, uint32_t sleep_ms);

/**********************************************
 * @fn nrc_err_t nrc_ps_clear_sleep_mode(void)
 *
 * @brief Clear sleep mode in retention.
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_clear_sleep_mode(void);

/**********************************************
 * @fn nrc_err_t nrc_ps_set_gpio_wakeup_pin(bool check_debounce, int pin_number, bool active_high)
 *
 * @brief   Configure a wakeup-gpio-pin when system state is uCode or deepsleep.
 *			Call this function before deepsleep if user want to config
 * 			the wakeup-gpio-pin.
 *
 * @param check_debounce: Eliminates mechanical vibration of a switch.
 *
 * @param pin_number: Select wakeup GPIO Pin number(0~31)
 *
 * @param active_high: true - wakeup polarity is active high, false - active low
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_set_gpio_wakeup_pin(bool check_debounce, int pin_number, bool active_high);

/**********************************************
 * @fn nrc_err_t nrc_ps_set_gpio_wakeup_pin2(bool check_debounce, int pin_number, bool active_high)
 *
 * @brief   Configure a 2nd wakeup-gpio-pin when system state is uCode or deepsleep.
 *			Call this function before deepsleep if user want to config
 * 			the 2nd wakeup-gpio-pin.
 *
 * @param check_debounce: Eliminates mechanical vibration of a switch.
 *
 * @param pin_number: Select wakeup GPIO Pin number(0~31)
 *
 * @param active_high: true - wakeup polarity is active high, false - active low
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_set_gpio_wakeup_pin2(bool check_debounce, int pin_number, bool active_high);

/**********************************************
 * @fn nrc_err_t nrc_ps_set_wakeup_source(uint8_t wakeup_source)
 *
 * @brief   Configure wakeup sources when system state is deepsleep.
 *			Call this function before deepsleep if user want to config
 * 			the wakeup sources.
 *
 * @param wakeup_source: WAKEUP_SOURCE_RTC or WAKEUP_SOURCE_GPIO
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_set_wakeup_source(uint8_t wakeup_source);

/**********************************************
 * @fn nrc_err_t nrc_ps_wakeup_reason(uint8_t *reason);
 *
 * @brief   Get the wakeup reason
 *        After an abnormal wakeup (beacon loss in TIM deep sleep, invalid retention) it reports
 *        NRC_WAKEUP_REASON_COLDBOOT, but the user data is kept: load it on every boot.
 *
 * @param reason: NRC_WAKEUP_REASON_COLDBOOT : Device boot without sleep
 *                  (also a power-on / reset that fast connect restored the
 *                  link from flash on: the retention was cleared).
 *                NRC_WAKEUP_REASON_RTC : NONTIM sleep wakeup after time expired.
 *                NRC_WAKEUP_REASON_GPIO : Wakeup after GPIO asserted.
 *                NRC_WAKEUP_REASON_TIM : TIM mode sleep wakeup.
 *                NRC_WAKEUP_REASON_TIM_TIMER : TIM mode sleep wakeup after time expiration.
 *                NRC_WAKEUP_REASON_NOT_SUPPORTED : error.
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_wakeup_reason(uint8_t *reason);

/**********************************************
 * @fn nrc_err_t nrc_ps_wakeup_gpio_ext(uint8_t *reason);
 *
 * @brief   Retrieve GPIO interrupt group if multiple GPIO wakeup sources are used.
 *
 * @param reason: NRC_WAKEUP_GPIO_EXT0 (GPIO 8, 10, 12, 14, 16, 18, 20, 22)
 *	              NRC_WAKEUP_GPIO_EXT1, (GPIO 9, 11, 13, 15, 17, 19, 21, 23)
 *	              NRC_WAKEUP_GPIO_EXT2, (GPIO 0 - 7)
 *	              NRC_WAKEUP_GPIO_EXT3, (GPIO 24 - 31)
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_wakeup_gpio_ext(uint8_t *reason);

/**********************************************
 * @fn void nrc_ps_set_gpio_direction(uint32_t bitmask)
 *
 * @brief   Set the gpio direction mask in deep sleep
 *
 * @param bitmask: set bitmask of GPIO direction, as bits 0-31 (input:0, output:1)
 *
 * @return N/A
 ***********************************************/
void nrc_ps_set_gpio_direction(uint32_t bitmask);

/**********************************************
 * @fn void nrc_ps_set_gpio_out(uint32_t mask)
 *
 * @brief   Set the gpio out mask in deep sleep
 *
 * @param bitmask: set bitmask of GPIO out value, as bits 0-31 (low:0, high:1)
 *
 * @return N/A
 ***********************************************/
void nrc_ps_set_gpio_out(uint32_t bitmask);

/**********************************************
 * @fn void nrc_ps_set_gpio_pullup(uint32_t mask)
 *
 * @brief   Set the gpio pullup mask in deep sleep
 *
 * @param bitmask: set bitmask of GPIO pullup value, as bits 0-31 (floating:0, pullup:1)
 *
 * @return N/A
 ***********************************************/
void nrc_ps_set_gpio_pullup(uint32_t bitmask);

/**********************************************
 * @fn void nrc_ps_set_gpio_preserve(uint32_t bitmask)
 *
 * @brief	Set the gpio preserve mask in deep sleep
 *
 * @param bitmask: set bitmask of GPIOs to preserve their current state during deep sleep,
 *		   as bits 0-31 (apply configured mask:0, preserve current state:1)
 *
 * @return	N/A
 ***********************************************/
void nrc_ps_set_gpio_preserve(uint32_t bitmask);

/***********************************************
 * @fn nrc_err_t nrc_ps_add_schedule(uint32_t timeout, bool net_init, scheduled_callback func);
 *
 * @brief    Add schedules to the deep sleep scheduler (NON TIM mode)
 *           timeout, whether to enable wifi, and callback funtion to execute when
 *           the scheduled time is reached.
 *           Current implementation can accept up to 4 individual schedules.
 *           Each individual schedule should have at least one minute apart in timeout.
 *           When adding schedule the callback should be able to finish in the time window.
 *
 * @param timeout: value in msec for this schedule.
 * @param net_init: whether callback will require wifi connection
 * @param func: scheduled_callback function pointer defined as
 *              void (*scheduled_callback)()
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_add_schedule(uint32_t timeout, bool net_init, scheduled_callback func);

/**********************************************
 * @fn  nrc_err_t  nrc_ps_add_gpio_callback(bool net_init, schedule_callback func)
 *
 * @brief Add gpio exception callback to handle gpio interrupted wake up.
 *        This information will be added into retention memory and
 *        processed if gpio interrupt occurs.
 *        If net_init is set to true, then wifi and network will be initialized.
 *
 * @param net_init: whether callback will require wifi connection
 * @param func: scheduled_callback funtion pointer defined as
 *              void (*scheduled_callback)()
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t  nrc_ps_add_gpio_callback(bool net_init, scheduled_callback func);

/**********************************************
 * @fn nrc_err_t nrc_ps_start_schedule();
 *
 * @brief    Start the scheduled deep sleep configured using nrc_ps_add_schedule.
 *
 * @note Fast connect: not held after a power-on restore of the link (a
 *       sleep that leaves the link: nothing to keep). The sleeps that keep
 *       it are held until the AP has answered the restore's probe
 *       (nrc_ps_wifi_tim_deep_sleep(), nrc_ps_deep_sleep();
 *       nrc_wifi_get_recovered_by_fast_connect() has the details).
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_start_schedule();

/**********************************************
 * @fn nrc_err_t nrc_ps_resume_deep_sleep()
 *
 * @brief Command the device to go to deep sleep for remaining scheduled time.
 *        This function is used to sleep after none-scheduled wakeup such as GPIO interrupt.
 *
 *
 * @note Fast connect: not held after a power-on restore of the link (a
 *       sleep that leaves the link: nothing to keep). The sleeps that keep
 *       it are held until the AP has answered the restore's probe
 *       (nrc_ps_wifi_tim_deep_sleep(), nrc_ps_deep_sleep();
 *       nrc_wifi_get_recovered_by_fast_connect() has the details).
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_resume_deep_sleep();

/**********************************************
 * @fn nrc_err_t nrc_ps_save_user_data(void* data, uint16_t size)
 *
 * @brief Saves user-specific data into the retention memory for later retrieval.
 *        This function allows applications to store data that persists across
 *        deep sleep or other power-saving states.
 *
 *        The data is stored from the start of the area. nrc_wifi_set_config()
 *        of wifi_common keeps its copy of WIFI_CONFIG at the end of the same
 *        area, so an application using it must stay in front of that copy.
 *
 * @param data Pointer to the data to be saved.
 * @param size Size of the data to be saved in bytes. It must not exceed the
 *             available retention memory size for user data.
 *
 * @return If successful, returns NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_save_user_data(void* data, uint16_t size);

/**********************************************
 * @fn nrc_err_t nrc_ps_load_user_data(void* data, uint16_t size)
 *
 * @brief Loads previously saved user-specific data from the retention memory.
 *        This function retrieves data stored by `nrc_ps_save_user_data` and
 *        copies it into the provided buffer.
 *        Call it on every boot: an abnormal wakeup reports a cold boot but keeps the data.
 *
 * @param data Pointer to the buffer where the loaded data will be stored.
 * @param size Size of the buffer in bytes. It must not exceed the size of the
 *             available retention memory size for user data.
 *
 * @return If successful, returns NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_ps_load_user_data(void* data, uint16_t size);

/**********************************************
 * @fn uint16_t nrc_ps_get_available_user_data_size(void)
 *
 * @brief Retrieves the maximum size of user data that can be saved in the
 *        retention memory.
 *
 *        This function provides the size of the retention memory available
 *        for storing user-specific data.
 *
 * @return The maximum size of user data in bytes.
 ***********************************************/
uint16_t nrc_ps_get_available_user_data_size(void);

/**********************************************
 * @fn bool nrc_wifi_ps_send_null_data(bool pm, int mcs)
 *
 * @brief Send a null data frame with the specified power management (PM) bit and MCS value.
 *
 * This API allows manual transmission of a null data frame with a chosen PM bit (0 or 1)
 * and MCS index.
 *
 * @param pm Power management bit to include in the null data frame (true: PM=1, false: PM=0).
 * @param mcs MCS value to use for transmission.
 *
 * @return If successful, returns NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_wifi_ps_send_null_data(bool pm, int mcs);


/**********************************************
 * @fn bool nrc_wifi_ps_disable_null_data_pm0(bool disable)
 *
 * @brief Enable or disable sending a null data frame with PM=0 when STA wakes from deep sleep.
 *
 * By default, the STA sends a null data frame with PM=0 upon waking to notify the AP.
 * This behavior can be disabled using this API.
 *
 * @param disable Set to true to disable sending null data with PM=0 on wake-up.
 *
 * @return If successful, returns NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_wifi_ps_disable_null_data_pm0(bool disable);

/** TWT setup command a STA sends (802.11 TWT Setup Command) */
typedef enum {
	NRC_TWT_SETUP_REQUEST = 0,	/* AP chooses the parameters */
	NRC_TWT_SETUP_SUGGEST = 1,	/* AP may change the parameters */
	NRC_TWT_SETUP_DEMAND = 2,	/* AP accepts these or rejects */
} nrc_twt_setup_t;

/** STA TWT settings (nrc_ps_twt_set_config()) */
typedef struct {
	uint64_t wake_interval_us;	/* TWT wake interval in us (e.g. 524288) */
	uint32_t service_period_us;	/* SP (nominal minimum wake duration) in us, 256 us unit, up to 65280; 0: 65280 */
	nrc_twt_setup_t setup;		/* setup command */
	bool unannounced;		/* not supported: must be false (set_config fails) */
	bool sp_only;			/* with deep sleep: TX only in the SP, sleep at its end */
	bool dtim_wake;			/* TIM sleep: also check each DTIM beacon for group traffic (more power) */
} nrc_twt_config_t;		/* zero-initialize it (memset or = {0}) before setting fields */

/** STA TWT status (nrc_ps_twt_get_status()) */
typedef struct {
	bool active;			/* a TWT agreement with the AP is in use */
	bool ap_support;		/* the AP answers TWT */
	bool in_service;		/* now inside a service period */
	uint64_t wake_interval_us;	/* agreed wake interval; 0: no agreement */
	uint32_t service_period_us;	/* agreed SP */
	uint64_t remaining_us;		/* time left in the current SP; 0 outside */
	bool enabled;			/* nrc_ps_twt_start() called, also before the AP agrees */
	uint64_t req_interval_us;	/* wake interval to request; 0 after nrc_ps_twt_stop() */
} nrc_twt_status_t;		/* zero-initialize it; rebuild the app (the size changed) */

/**********************************************
 * @fn nrc_err_t nrc_ps_twt_set_config(const nrc_twt_config_t *config)
 *
 * @brief Set the STA TWT parameters (vif 0, station mode only).
 *        Call before nrc_ps_twt_start(), before or after association.
 *        With an agreement in use, the STA tears it down and sets it up
 *        again with the new parameters.
 *
 * @param config: TWT settings. See nrc_twt_config_t.
 *
 * @note The STA sleeps between SPs only in a deep sleep: nrc_ps_deep_sleep()
 *       wakes it every SP, nrc_ps_wifi_tim_deep_sleep() for DL or at the
 *       first SP after sleep_ms. Inside an SP it sleeps after the dynamic
 *       PS idle timeout or at the SP end, whichever comes first.
 * @note TIM sleep checks only the beacon before each SP, so group
 *       traffic (e.g. a broadcast ARP request) can wait a whole wake
 *       interval. dtim_wake = true also checks each DTIM beacon and wakes
 *       for group traffic, at the cost of a wake per DTIM period.
 * @return NRC_SUCCESS, or NRC_FAIL on a bad value, unannounced = true
 *         (not supported), a non-STA vif or a build without TWT.
 *         The AP decides the interval it agrees: check
 *         nrc_ps_twt_get_status() for the agreement and its interval.
 ***********************************************/
nrc_err_t nrc_ps_twt_set_config(const nrc_twt_config_t *config);

/**********************************************
 * @fn nrc_err_t nrc_ps_twt_start(void)
 *
 * @brief Enable TWT. The STA requests TWT at association, or right away
 *        when already associated.
 *
 *        TX without deep sleep (no sleep API, used for certification):
 *        frames are sent only inside the SP; ones sent outside it wait for
 *        the next SP.
 *        TX with deep sleep (nrc_ps_wifi_tim_deep_sleep / nrc_ps_deep_sleep):
 *        frames go out at once, also outside the SP. The STA sleeps once
 *        every frame is sent and, for TIM, it has been idle for idle_ms, so
 *        the app may call the sleep API right after sending. A frame still
 *        queued at the SP end can keep the STA awake up to the next SP.
 *        The call returns when the AP has acked PM1; the sleep can come later.
 *        nrc_twt_config_t.sp_only = true keeps deep sleep SP-only: the STA
 *        sleeps at each SP end and frames still queued then are dropped.
 *
 *        Called again while TWT is on but no agreement runs (the AP rejected
 *        it or did not answer), it sends the TWT Setup again. Space out such
 *        calls when the AP keeps rejecting TWT.
 *
 * @return NRC_SUCCESS, or NRC_FAIL if no TWT config was set or the interval
 *         is too short for the SP (TWT stays off), a non-STA vif or a build
 *         without TWT.
 ***********************************************/
nrc_err_t nrc_ps_twt_start(void);

/**********************************************
 * @fn nrc_err_t nrc_ps_twt_stop(void)
 *
 * @brief Tear down the TWT agreement and disable TWT.
 *        TWT stays off after a deep sleep wake. nrc_ps_twt_start() in the
 *        same boot uses the wake interval set before; after a wake, call
 *        nrc_ps_twt_set_config() first. Calling it again does nothing.
 *
 * @return NRC_SUCCESS, or NRC_FAIL on a non-STA vif or a build without TWT.
 ***********************************************/
nrc_err_t nrc_ps_twt_stop(void);

/**********************************************
 * @fn nrc_err_t nrc_ps_twt_get_status(nrc_twt_status_t *status)
 *
 * @brief Read the STA TWT state.
 *
 * @param status: filled on success. See nrc_twt_status_t.
 *
 * @return NRC_SUCCESS, or NRC_FAIL on a NULL pointer or a build without TWT.
 ***********************************************/
nrc_err_t nrc_ps_twt_get_status(nrc_twt_status_t *status);


#ifdef __cplusplus
}
#endif

#endif // __NRC_API_PS_H__
