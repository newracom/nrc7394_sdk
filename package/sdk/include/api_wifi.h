/*
 * MIT License
 *
 * Copyright (c) 2025 Newracom, Inc.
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

#ifndef __NRC_API_WIFI_H__
#define __NRC_API_WIFI_H__

#ifdef __cplusplus
extern "C" {
#endif

#include "nrc_types.h"
#include "nrc_sdk.h"

/**********************************************
 * The functions below that hook Smart Connection / WSIO into the driver
 * (INCLUDE_WIFI_API_EXT, INCLUDE_WIFI_MGMT_EVT and what comes with them)
 * are not in a library with v1.3's feature set: the AP-only library
 * (CONFIG_ONLY_AP, libModemAP.a) and the 2 MB library (libModem2M.a, a 2 MB
 * build on the 65-station base). Their declarations are here in every build;
 * an application that calls one there fails at the link on its name:
 * nrc_wifi_scan_ex2(), nrc_wifi_scan_discover(), nrc_wifi_set_vendor_action_rx(),
 * nrc_wifi_set_ap_auth_events(), nrc_wifi_set_join_probe_bssid(),
 * nrc_wifi_join_pin(), nrc_wifi_join_unpin(), nrc_wifi_softap_chan_switch_freq(),
 * nrc_wifi_get_last_deauth_rx(), nrc_wifi_get_csa_hint(),
 * nrc_wifi_set_ch_switch_events(), nrc_wifi_sta_set_boot_listen(),
 * nrc_wifi_sta_set_csa_hint(), nrc_wifi_set_auth_control_defer(),
 * nrc_wifi_csa_pending(). (nrc_wifi_set_sae_retransmit() is in every library
 * and does nothing there.)
 ***********************************************/

#define WIFI_TX_POWER_MIN            1		/* minimum value of tx power input range */
#define WIFI_TX_POWER_MAX            30		/* maximum value of tx power input range */

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_device_mode (int vif_id, tWIFI_DEVICE_MODE *mode)
 *
 * @brief Get the current device mode
 *
 * @param vif_id: Network interface index
 *
 * @param mode: device mode (WIFI_MODE_STATION:0, WIFI_MODE_AP:1)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_device_mode (int vif_id, tWIFI_DEVICE_MODE *mode);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_mac_address (int vif_id, char *addr)
 *
 * @brief Get MAC address
 *
 * @param vif_id: Network interface index
 *
 * @param addr: MAC address output
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_mac_address (int vif_id, char *addr);


/**********************************************
 * @fn int nrc_wifi_get_tx_power (int vif_id, uint8_t *txpower)
 *
 * @brief Get the transmit power level (in dBm) after a successful connection.
 *
 * @param vif_id: Network interface index
 *
 * @param txpower: TX Power (in dBm)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_tx_power (int vif_id, uint8_t *txpower);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_tx_power (uint8_t txpower, uint8_t type)
 *
 * @brief Set the transmit power level (in dBm) and type
 *        It should be invoked following the configuration of the country code.
 *
 * @param vif_id: Network interface index
 *
 * @param txpower: TX Power (in dBm) (1~30)
 *
 * @param type: Auto(0), Limit(1), Fixed(2)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_tx_power (int vif_id, uint8_t txpower, uint8_t type);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_rssi(int vif_id, int8_t *rssi)
 *
 * @brief Get the RSSI (Received Signal Strength Indication) from the latest packet
 *
 * @param vif_id: Network interface index
 *
 * @param rssi: Pointer to a variable where the RSSI value will be stored.(in dBm)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_rssi(int vif_id, int8_t *rssi);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_average_rssi(int vif_id, int8_t *average_rssi)
 *
 * @brief Get the average RSSI (moving average, 25% weight for the latest beacon / auth / assoc response from the AP)
 *
 * @param vif_id: Network interface index
 *
 * @param average_rssi: Pointer to a variable where the average RSSI value will be stored.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_average_rssi(int vif_id, int8_t *average_rssi);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_snr(int vif_id, uint8_t* snr)
 *
 * @brief Get SNR
 *
 * @param vif_id: Network interface index
 *
 * @param snr: SNR value (in dB)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_snr(int vif_id, uint8_t *snr);


/**********************************************
 * @fn bool nrc_wifi_get_rate_control (int vif_id)
 *
 * @brief Get the MCS rate control option
 *
 * @param vif_id: Network interface index
 *
 * @return status - enable: 1(enable) or 0(disable)
 ***********************************************/
bool nrc_wifi_get_rate_control(int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_rate_control (int vif_id, bool enable)
 *
 * @brief Configure the MCS rate control option
 *
 * @param vif_id: Network interface index
 *
 * @param enable: 1(enable) or 0(disable)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_rate_control (int vif_id, bool enable);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_mcs_info(int vif_id, uint8_t *tx_mcs, uint8_t *rx_mcs)
 *
 * @brief Retrieve the Modulation and Coding Scheme(MCS) information
 *
 * @param vif_id: Network interface index.
 *
 * @param tx_mcs: Pointer to store the MCS for transmission(TX).
 *                RC_OFF : manually configured MCS for transmission (TX)
 *                RC_ON  : the latest MCS set by Rate Control(RC) for transmission
 *                         and updated by tx data frames
 *
 * @param rx_mcs: Pointer to store the MCS for reception(RX).
 *                the latest MCS for reception(RX) and updated by rx data frames
 *
 * @return If successful, it returns WIFI_SUCCESS. Otherwise, an error code (tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_mcs_info(int vif_id, uint8_t *tx_mcs, uint8_t *rx_mcs);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_mcs(int vif_id, uint8_t *mcs)
 *
 * @brief Get MCS (RC_OFF : get manual MCS set by nrc_wifi_set_mcs, RC_ON : get latest MCS set by RC)
 *
 * @param vif_id: Network interface index
 *
 * @param mcs: Pointer to store the MCS for transmission (TX).
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_mcs(int vif_id, uint8_t *mcs);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_set_mcs(uint8_t mcs)
 *
 * @brief Set MCS, which is applied when rate control is disabled
 *
 * @param mcs: Modulation Coding Scheme (0~7, 10)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_mcs(uint8_t mcs);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_cca_threshold (int vif_id, int *cca_threshold)
 *
 * @brief Get CCA threshold
 *
 * @param vif_id: Network interface index
 *
 * @param cca_threshold: CCA threshold output.(time unit: dBm) (-100 ~ -35)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_cca_threshold (int vif_id, int *cca_threshold);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_cca_threshold (int vif_id, int cca_threshold)
 *
 * @brief Set CCA threshold
 *
 * @param vif_id: Network interface index
 *
 * @param cca_threshold: CCA threshold.(time unit: dBm) (-100 ~ -35)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_cca_threshold (int vif_id, int cca_threshold);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_tx_time (uint16_t cs_time, uint32_t pause_time)
 *
 * @brief Set carrier sense time and pause time
 *
 * @param cs_time: Carrier sensing time. Listen before talk (time unit: us) (0, or 52~13260; 0 restores the default)
 *
 * @param pause_time: Tx pause time (time unit : us)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_tx_time (uint16_t cs_time, uint32_t pause_time);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_enable_duty_cycle (uint32_t window, uint32_t duration, uint32_t margin)
  *
 * @brief Enable duty cycle
 *
 * @param window: duty cycle window in usec.
 *
 * @param duration: specify allowed tx duration within duty cycle window in usec.
 *
 * @param margin: duty margin in usec.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_enable_duty_cycle (uint32_t window, uint32_t duration, uint32_t margin);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_disable_duty_cycle (void)
 *
 * @brief Disable duty cycle
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_disable_duty_cycle (void);


/**********************************************
 * @fn bool nrc_wifi_tx_available_duty_cycle(uint32_t *time_us)
 *
 * @brief check the tx is available in duty cycle
 *
 * @param time_us: available duty cycle time (us)
 *
 * @return true if the duty cycle is enabled and Tx time is available. Otherwise, false is returned.
 ***********************************************/
bool nrc_wifi_tx_available_duty_cycle(uint32_t *time_us);

/**
 * @fn  tWIFI_STATUS nrc_wifi_configure_beacon_monitor_milestones(int vif_id, bool enable,
 *                                                                uint8_t pct1, uint8_t pct2, uint8_t pct3)
 *
 * @brief Configure milestone-based Probe Request sending.
 *
 *        Sends Probe Requests at configured percentages of the beacon-loss
 *        threshold to aid recovery before full timeout.
 *
 *        Milestones are defined by percentage points of the threshold. Up to three
 *        segments are supported. If `pct1 == 0`, the configuration is interpreted
 *        as a two-segment mode and only `pct2` and `pct3` are active.
 *
 *        Notes:
 *        - Percentages above 100 are clamped to 100.
 *        - Internally, percentages are ordered non-decreasing (pct1 <= pct2 <= pct3).
 *        - On each beacon update, milestone send-state is reset.
 *        - If a Probe Request was already sent at the 100% milestone, a duplicate
 *          send at the threshold boundary is suppressed.
 *        - The disconnect comes no sooner than one beacon monitor interval
 *          after the last Probe Request.
 *        - Milestones are ignored while scanning or if BSSID is not enabled.
 *
 *
 * @param vif_id  Network interface index.
 * @param enable  true = enable milestone sending, false = disable.
 * @param pct1    First milestone percentage (0~100). Set 0 to use two-segment mode.
 * @param pct2    Second milestone percentage (1~100).
 * @param pct3    Third milestone percentage (1~100).
 *
 * @return WIFI_SUCCESS on success;
 *         WIFI_INVALID if `vif_id` is invalid, or if `enable` is true and
 *         `pct2` or `pct3` is 0.
 *
 * @example
 *  // 3-segment: 50%, 75%, 100%
 *  nrc_wifi_configure_beacon_monitor_milestones(0, true, 50, 75, 100);
 *
 *  // 2-segment: 75%, 100% (pct1==0 selects two-segment mode)
 *  nrc_wifi_configure_beacon_monitor_milestones(0, true, 0, 75, 100);
 *
 *  // Disable
 *  nrc_wifi_configure_beacon_monitor_milestones(0, false, 0, 0, 0);
 */
tWIFI_STATUS nrc_wifi_configure_beacon_monitor_milestones(int vif_id, bool enable,
                                                          uint8_t pct1, uint8_t pct2, uint8_t pct3);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_system_memory (uint8_t rx_tx, uint16_t *avail_memory, uint16_t *total_memory)
 *
 * @brief Get the number of system buffers of the RX or TX pool
 *
 * @param rx_tx: 0 for the RX pool, 1 for the TX pool
 *
 * @param avail_memory: Pointer to store the number of free buffers
 *
 * @param total_memory: Pointer to store the total number of buffers
 *
 * @return WIFI_SUCCESS on success, otherwise tWIFI_STATUS error code.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_system_memory (uint8_t rx_tx, uint16_t *avail_memory, uint16_t *total_memory);

/**
 * Enable bypassing beacon for a limited duration.
 * Turns ON bypass beacon immediately and automatically turns it OFF after `seconds`.
 * Duration unit is seconds.
 *
 * Special cases:
 * - seconds == 0: Cancel any pending timer and turn bypass OFF immediately
 *                 (no ON is performed). Use this to force-disable bypass.
 *
 * @param seconds Duration to keep bypass enabled (in seconds). Use 0 to disable immediately.
 *                A duration that does not fit in the tick counter returns WIFI_INVALID.
 * @return WIFI_SUCCESS on success, otherwise tWIFI_STATUS error code.
 */
tWIFI_STATUS nrc_wifi_bypass_beacon_for(uint32_t seconds);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_enable_scan_random_delay(bool enable)
 *
 * @brief Enable or disable random additional delay before transmitting
 *        active Probe Request frames during scanning. This introduces
 *        a jitter (uniform random 0 ~ 2/3 dwell time) to reduce probe
 *        bursts collision patterns when multiple devices start scans
 *        simultaneously. A spread scan (SCAN_CONFIG_EXT.spread) ignores it and
 *        uses its own offset, U(0, 1/2 dwell).
 *
 * @param enable: true = enable random delay, false = disable.
 *
 * @return WIFI_SUCCESS on success, otherwise tWIFI_STATUS error code.
 ***********************************************/
tWIFI_STATUS nrc_wifi_enable_scan_random_delay(bool enable);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_scan_random_delay(bool *enabled)
 *
 * @brief Query whether random scan delay is currently enabled.
 *
 * @param enabled: Output pointer; set to true if enabled, else false.
 *
 * @return WIFI_SUCCESS on success, otherwise tWIFI_STATUS error code.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_scan_random_delay(bool *enabled);

/**********************************************
 * Active-scan spread (scanner side; SCAN_CONFIG_EXT.start_delay_ms /
 * active_dwell_ms / spread, nrc_wifi_scan_ex2()).
 *
 * nrc_wifi_set_active_scan_dwell(bw_mhz, ms)
 *   Per-channel dwell of a spread active scan by channel width (1, 2, 4
 *   MHz; 20..2000 ms). Default 300 / 250 / 200 ms: a probe sent at
 *   U(0, d/2) plus a responder's U(0, D_r) delay (D_r = d/2 - 20 ms,
 *   nrc_wifi_softap_set_presp_policy()) plus the response fits in d. A
 *   shorter dwell cuts the tail of the responders' window. Passive scans
 *   keep nrc_wifi_set_scan_dwell_time().
 *
 * nrc_wifi_scan_get_tries() / nrc_wifi_scan_reset_tries()
 *   tries: consecutive spread broadcast scans for one SSID that sent a
 *   probe and heard no probe response of that SSID (0..15). Sent in the
 *   probe's tries IE, which a SoftAP in PROB mode answers with p(tries).
 *   A probe response of the SSID or an association resets it.
 *
 * nrc_wifi_scan_set_tries_ie(oui, type)
 *   The tries IE's identity (EID 221, len 5: OUI, type, tries): the
 *   application's vendor OUI and an OUI type of its own, the same on the
 *   scanners and the responders. None set (the default; NULL or 00:00:00
 *   clears it): no probe carries the IE and a responder reads none, so
 *   every probe counts as tries 0.
 *
 * nrc_wifi_rand()
 *   The MAC-seeded generator the spread draws from, for any jitter of the
 *   application's own (a retry's backoff, a broadcast's delay): one
 *   generator, so nodes on one schedule never draw alike through two of
 *   them. The start jitter of a discovery is not the application's: the
 *   UMAC draws it from the spread settings (d_boot_s / d_rejoin_s,
 *   nrc_wifi_scan_set_spread()). Seeded from both MACs, the RTC and the TSF.
 *
 * nrc_wifi_rand_seed()
 *   Mixes the caller's own variation (a boot counter, say) into that
 *   generator; optional. Task context (the generator state is static,
 *   seeded on first use; no heap).
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_active_scan_dwell(uint8_t bw_mhz, uint16_t ms);
tWIFI_STATUS nrc_wifi_get_active_scan_dwell(uint8_t bw_mhz, uint16_t *ms);
uint8_t nrc_wifi_scan_get_tries(void);
void nrc_wifi_scan_reset_tries(void);
tWIFI_STATUS nrc_wifi_scan_set_tries_ie(const uint8_t oui[3], uint8_t type);
uint32_t nrc_wifi_rand(void);
void nrc_wifi_rand_seed(uint32_t salt);

/**********************************************
 * Active-scan spread settings: whether a device that looks for its parent /
 * AP by itself does it by spread broadcast active scans, and with what. The
 * scans stay per request (SCAN_CONFIG_EXT.spread); these are what an
 * application's discovery reads - a WSIO node sets them from its discovery
 * setting (sample_wsio_tree/wsio/wsio_node.c), Smart Connection's detached
 * discovery reads on - and what it hands its own SoftAP's probe response
 * policy. Not saved. AT+WSCANSPREAD, console "show scan spread".
 *   on         discovery by spread broadcast active scans (default off)
 *   tries_ie   spread scans carry the tries IE (default on; an identity
 *              must be set, nrc_wifi_scan_set_tries_ie())
 *   n          network size hint: the SoftAPs that can answer + 1 (0
 *              unknown), for the PROB probe response policy's n
 *   d_boot_s   with on: the first spread scan after power-up starts
 *              U(0, d_boot_s) later
 *   d_rejoin_s with on: the first spread scan after a lost association
 *              starts U(0, d_rejoin_s) later
 *   Both jitters are the UMAC's, drawn once per event (power-up, a lost
 *   association; the next association ends either) on top of the scan's own
 *   start_delay_ms; tries counts from the event. A scan that does not
 *   spread (directed, pinned, fast connect, passive) gets none and leaves
 *   the event to the next spread one. Suggested: D_boot ~ 0.15 s x the nodes
 *   powering up together (200 -> 30 s), D_rejoin ~ 0.15 s x the largest
 *   child count of one parent (10 s).
 * nrc_wifi_scan_set_spread(): WIFI_INVALID out of range, WIFI_FAIL no
 * memory (the settings live with the spread state, on the heap from the
 * first setting other than the default).
 ***********************************************/
typedef struct {
	bool		on;
	bool		tries_ie;
	uint16_t	n;
	uint16_t	d_boot_s;	/* <= NRC_SCAN_SPREAD_D_BOOT_MAX_S */
	uint16_t	d_rejoin_s;	/* <= NRC_SCAN_SPREAD_D_REJOIN_MAX_S */
} nrc_scan_spread_t;
#define NRC_SCAN_SPREAD_D_BOOT_MAX_S	600
#define NRC_SCAN_SPREAD_D_REJOIN_MAX_S	300
tWIFI_STATUS nrc_wifi_scan_set_spread(const nrc_scan_spread_t *s);
tWIFI_STATUS nrc_wifi_scan_get_spread(nrc_scan_spread_t *s);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_scan_get_vendor_ie(int vif_id, const char *bssid,
 *        uint32_t oui, uint8_t type, uint8_t *buf, uint16_t *len)
 *
 * @brief The first vendor-specific IE (EID 221) of OUI oui and type `type`
 *        in a BSS of the last scan's results, from its beacon or probe
 *        response, whichever the supplicant kept last.
 *
 * @param bssid: "xx:xx:xx:xx:xx:xx"
 * @param oui: 24-bit OUI, e.g. 0x123456
 * @param buf: gets the IE body: OUI(3) + type(1) + data (the layout of
 *        vendor_ie_bcn_t.vie_data)
 * @param len: in: size of buf, out: bytes written
 *
 * @return WIFI_SUCCESS, WIFI_FAIL (no such BSS or IE), WIFI_INVALID
 ***********************************************/
tWIFI_STATUS nrc_wifi_scan_get_vendor_ie(int vif_id, const char *bssid, uint32_t oui,
					 uint8_t type, uint8_t *buf, uint16_t *len);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_send_action(int vif_id, const uint8_t *da,
 *        const uint8_t *bssid, const uint8_t *body, uint16_t len)
 *
 * @brief Send one Action frame from vif_id, on its current channel, with
 *        A2 = the vif's MAC. Meant for Public Action (category 4) frames,
 *        Vendor Specific (action 9) among them, e.g. WSIO's Rescue Probe:
 *        broadcast to every node in range, connected or not, in or out of
 *        our BSS. A STA vif sends it too while associated (the frame does
 *        not go through the supplicant).
 *
 *        Group DA: no ACK and no retry, the call returns once the frame is
 *        queued. Group BSSID: sent unprotected (no key is looked up), so
 *        every receiver can read it - send nothing secret that way. A
 *        unicast DA waits for the ACK (or the driver's TX timeout): a missing
 *        ACK returns WIFI_TIMEOUT. A unicast BSSID with a key installed sends it protected. An
 *        unprotected unicast robust Action is dropped by a receiver on an SAE/OWE
 *        link (Public Action, category 4, is not; a SoftAP also ignores every category
 *        but Public and HT from a PMF station): use group addresses for such frames to
 *        unknown peers.
 *
 * @param vif_id: interface to send from
 * @param da: A1, NULL = ff:ff:ff:ff:ff:ff
 * @param bssid: A3, NULL = ff:ff:ff:ff:ff:ff (wildcard)
 * @param body: the frame body from the category byte on
 * @param len: body length, 2..NRC_WIFI_ACTION_BODY_MAX
 *
 * @return WIFI_SUCCESS, WIFI_TIMEOUT (unicast DA, no ACK), WIFI_INVALID,
 *         WIFI_FAIL (no interface, no memory, no TX buffer; always without
 *         INCLUDE_NRC_DRIVER_EVENT)
 ***********************************************/
#define NRC_WIFI_ACTION_BODY_MAX	256
tWIFI_STATUS nrc_wifi_send_action(int vif_id, const uint8_t *da, const uint8_t *bssid,
				  const uint8_t *body, uint16_t len);

/**********************************************
 * The receive side (the driver's management frame events), both off by
 * default - the driver then hands every frame on as before.
 *
 * nrc_wifi_set_vendor_action_rx(oui, type)
 *   A Public Action (category 4), Vendor Specific (action 9), of this OUI
 *   and OUI type, heard on any vif, goes to the application as
 *   WIFI_EVT_VENDOR_ACTION (nrc_types.h) instead of hostapd /
 *   wpa_supplicant. One (OUI, type) at a time; oui NULL or 00:00:00: none.
 *
 * nrc_wifi_set_ap_auth_events(on)
 *   WIFI_EVT_AP_AUTH_RX: every Authentication frame a SoftAP receives,
 *   reported before hostapd handles it (hostapd takes it as before).
 *
 * WIFI_EVT_CHANNEL_SWITCH (nrc_wifi_set_ch_switch_events(), below; on while
 *   Smart Connection runs): an associated STA vif followed its AP's channel
 *   switch announcement (nrc_types.h nrc_wifi_ch_switch_t: the new S1G
 *   frequency and bandwidth).
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_vendor_action_rx(const uint8_t oui[3], uint8_t type);
tWIFI_STATUS nrc_wifi_set_ap_auth_events(bool on);

/**********************************************
 * nrc_wifi_set_join_probe_bssid(vif_id, bssid) (the directed scans' family
 * with SCAN_CONFIG_EXT.bssid; WSIO turns it on)
 *   Every scan the supplicant starts on vif_id (a join's own scans) sends
 *   its probe request to bssid instead of broadcast, until called again
 *   with NULL (the default: broadcast). A SoftAP answers a probe addressed
 *   to it whatever its probe response policy. A scan with its own BSSID
 *   (SCAN_CONFIG_EXT.bssid) keeps that one. WIFI_INVALID: bad vif, group bssid;
 *   WIFI_FAIL: no STA interface on vif_id.
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_join_probe_bssid(int vif_id, const uint8_t *bssid);

/**********************************************
 * nrc_wifi_join_pin(vif_id, bssid, active, dwell_ms) /
 * nrc_wifi_join_unpin(vif_id) (WSIO turns it on)
 *   The scans of the joins on vif_id that follow (wifi_connect_with_vif(),
 *   nrc_wifi_connect()), for a join to one known BSS, until unpinned:
 *   - active: active whatever the passive scan mode
 *     (nrc_wifi_set_passive_scan(), a join's scan_mode) - a BSS with its
 *     beacon off answers a probe only; the mode as set again after;
 *   - dwell_ms: the scan dwell at least this long (0: as set) - a beacon to
 *     find the BSS by when its probe response is lost;
 *   - bssid: the probe requests addressed to it (NULL: broadcast;
 *     nrc_wifi_set_join_probe_bssid()).
 *   Held as the SDK's services hold the modem-global settings (their own
 *   claims stay); one pinned join at a time. Unpin after the join, whatever
 *   its result. WIFI_INVALID: bad vif, group bssid; WIFI_FAIL: no STA
 *   interface on vif_id or no memory (nothing pinned).
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 ***********************************************/
tWIFI_STATUS nrc_wifi_join_pin(int vif_id, const uint8_t *bssid, bool active, uint32_t dwell_ms);
void nrc_wifi_join_unpin(int vif_id);

/**********************************************
 * @fn tWIFI_STATE_ID nrc_wifi_get_state (int vif_id)
 *
 * @brief Get state of Wi-Fi connection
 *
 * @param vif_id: Network interface index
 *
 * @return wifi status.
 ***********************************************/
 tWIFI_STATE_ID nrc_wifi_get_state (int vif_id);


/**********************************************
 * @fn void nrc_wifi_set_state (int vif_id, tWIFI_STATE_ID state)
 *
 * @brief Set state of Wi-Fi connection
 *
 * @param vif_id: Network interface index
 *
 * @param state: State of Wi-Fi
 *
 * @return N/A
 ***********************************************/
 void nrc_wifi_set_state (int vif_id, tWIFI_STATE_ID state);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_add_network (int vif_id)
 *
 * @brief Add network index for Wi-Fi connection
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_add_network (int vif_id);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_remove_network (int vif_id)
 *
 * @brief Remove network index for Wi-Fi connection
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_remove_network (int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_device_mode (int vif_id, tWIFI_DEVICE_MODE mode)
 *
 * @brief Set Wi-Fi device mode
 *
 * @param vif_id: Network interface index
 *
 * @param mode: Wi-Fi device mode
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_device_mode (int vif_id, tWIFI_DEVICE_MODE mode);


/**********************************************
 * @fn tWIFI_COUNTRY_CODE nrc_wifi_country_from_string (const char *str_cc)
 *
 * @brief Get country code index from string
 *
 * @param str_cc: country code {"US","JP","K1","TW","EU","CN","NZ","AU","K2"}
 *
 * @return tWIFI_COUNTRY_CODE, see nrc_types.h
 ***********************************************/
tWIFI_COUNTRY_CODE nrc_wifi_country_from_string (const char *str_cc);


/**********************************************
 * @fn const char *nrc_wifi_country_to_string (tWIFI_COUNTRY_CODE cc)
 *
 * @brief Get string from country code index
 *
 * @param cc: country code index (tWIFI_COUNTRY_CODE)
 *
 * @return If success, NULL terminated country code. Otherwise null.
 ***********************************************/
const char *nrc_wifi_country_to_string (tWIFI_COUNTRY_CODE cc);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_country (tWIFI_COUNTRY_CODE *cc)
 *
 * @brief Get country code
 *
 * @param cc: country code index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_country (tWIFI_COUNTRY_CODE *cc);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_country (int vif_id, tWIFI_COUNTRY_CODE cc)
 *
 * @brief Set country code
 *
 * @param vif_id: Network interface index
 *
 * @param cc: country code index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_country (int vif_id, tWIFI_COUNTRY_CODE cc);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_channel_bandwidth (int vif_id, uint8_t bandwidth)
 *
 * @brief Get channel bandwidth
 *
 * @param vif_id: Network interface index
 *
 * @param bandwidth: 1(1M BW) or 2(2M BW) or 4(4M BW)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_channel_bandwidth (int vif_id, uint8_t *bandwidth);

/**********************************************
 * @fn bool nrc_wifi_scan_running(void)
 *
 * @brief The radio is scanning: nrc_wifi_get_channel_freq() and
 *        nrc_wifi_get_channel_bandwidth() read the radio's channel, one
 *        radio for every vif - during a scan that is the scan's channel,
 *        not the link's.
 *
 * @return true while a scan runs
 ***********************************************/
bool nrc_wifi_scan_running(void);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_channel_freq (int vif_id, uint16_t *s1g_freq)
 *
 * @brief Get frequency (Sub-1GHz)
 *
 * @param vif_id: Network interface index
 *
 * @param s1g_freq: S1G channel frequency (MHz/10)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_channel_freq (int vif_id, uint16_t *s1g_freq);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_channel_freq (int vif_id, uint16_t s1g_freq)
 *
 * @brief Set S1G channel
 *
 * @param vif_id: Network interface index
 *
 * @param s1g_freq: S1G channel frequency
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_channel_freq (int vif_id, uint16_t s1g_freq);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_channel_freq_bw (int vif_id, uint16_t s1g_freq, uint8_t bw)
 *
 * @brief Set S1G channel
 *
 * @param vif_id: Network interface index
 *
 * @param s1g_freq: S1G channel frequency
 *
 * @param bw: bandwidth (1,2,4)M
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_channel_freq_bw (int vif_id, uint16_t s1g_freq, uint8_t bw);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_ssid (int vif_id, char *ssid)
 *
 * @brief Set SSID of AP that STA wants to connect
 *
 * @param vif_id: Network interface index
 *
 * @param ssid: SSID
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_ssid (int vif_id, char *ssid);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_bssid (int vif_id, char *bssid)
 *
 * @brief Get the BSSID of the AP to establish connection
 *
 * @param vif_id: Network interface index
 *
 * @param bssid: BSSID
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_bssid (int vif_id, char **bssid);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_bssid (int vif_id, char *bssid)
 *
 * @brief Set BSSID of AP that STA wants to connect.
 *        To clear the BSSID filter (allow any BSSID), pass NULL, "", "any" or "00:00:00:00:00:00".
 *
 * @param vif_id: Network interface index
 *
 * @param bssid: BSSID string (e.g. "AA:BB:CC:DD:EE:FF"), or NULL/""/"any"/all-zeros to clear
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_bssid (int vif_id, char *bssid);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_ignore_broadcast_ssid(int vif_id, int *ignore_broadcast_ssid)
 *
 * @brief Get ignore_broadcast_ssid - Hide SSID in AP mode
 *
 * @param vif_id: Network interface index
 *
 * @param ignore_broadcast_ssid: ignore broadcast SSID type
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_ignore_broadcast_ssid(int vif_id, int *ignore_broadcast_ssid);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_ignore_broadcast_ssid(int vif_id, int ignore_broadcast_ssid)
 *
 * @brief Set ignore_broadcast_ssid - Hide SSID in AP mode
 *
 * @param vif_id: Network interface index
 *
 * @param ignore_broadcast_ssid: ignore broadcast SSID type
 *   0: send full SSID in beacon
 *   1: send empty SSID (length=0) in beacon and ignore probe request for broadcast SSID
 *   2: send clear SSID (ASCII 0), but keep the original length and ignore probe request for broadcast SSID
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_ignore_broadcast_ssid(int vif_id, int ignore_broadcast_ssid);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_security (int vif_id, int mode, char *password)
 *
 * @brief Set security parameters for Wi-Fi connection
 *
 * @param vif_id: Network interface index
 *
 * @param mode: security mode
 *
 * @param password: PASSWORD
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_security (int vif_id, int mode, char *password);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_eap_security(int vif_id, int mode, int eap, char *identity, char *password, const char *ca_cert, const char *client_cert, const char *private_key, char *private_key_password)
 *
 * @brief Set EAP security parameters for Wi-Fi connection
 *
 * @param vif_id: Network interface index
 *
 * @param mode: security mode
 *
 * @param eap: eap type
 *
 * @param identity: identity
 *
 * @param password: password
 *
 * @param ca_cert: ca certificate(only TLS type)
 *
 * @param client_cert: client certificate(only TLS type)
 *
 * @param private_key: private key(only TLS type)
 *
 * @param private_key_password: private key password(only TLS type)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_eap_security(int vif_id, int mode, int eap, char *identity, char *password, const char *ca_cert, const char *client_cert, const char *private_key, char *private_key_password);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_pmk (int vif_id, char *pmk)
 *
 * @brief Set PMK(Pairwise Master Key) parameters for Wi-Fi connection
 *
 * @param vif_id: Network interface index
 *
 * @param pmk: Pairwise master key
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_pmk(int vif_id, char *pmk);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_sae_pwe (int vif_id, int sae_pwe)
 *
 * @brief Set SAE mechanism for PWE derivation
 *
 * @param vif_id: Network interface index
 *
 * @param sae_pwe: SAE mechanism for PWE derivation
 *                 0 = hunting-and-pecking loop only
 *                 1 = hash-to-element only
 *                 2 = both hunting-and-pecking loop and hash-to-element enabled (NRC default)
 *
 * @note Set this before connecting, while the interface is initialized,
 *       disconnected, or configured as a SoftAP.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_sae_pwe (int vif_id, int sae_pwe);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_sae_pwe (int vif_id, int *sae_pwe)
 *
 * @brief Get current SAE mechanism for PWE derivation
 *
 * @param vif_id: Network interface index
 *
 * @param sae_pwe: SAE mechanism for PWE derivation
 *                 0 = hunting-and-pecking loop only
 *                 1 = hash-to-element only
 *                 2 = both hunting-and-pecking loop and hash-to-element enabled (NRC default)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_sae_pwe (int vif_id, int *sae_pwe);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_sae_groups (int vif_id, const char *sae_groups)
 *
 * @brief Set the preference list of enabled groups for SAE (e.g. "19" or "19 20 21")
 *
 * @param vif_id: index of virtual interface
 * @param sae_groups: space-separated SAE group id list string
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_sae_groups (int vif_id, const char *sae_groups);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_sae_groups (int vif_id, char *sae_groups, int len)
 *
 * @brief Get the current preference list of enabled groups for SAE
 *
 * @param vif_id: index of virtual interface
 * @param sae_groups: buffer to receive the SAE group id list string
 * @param len: size of the sae_groups buffer
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_sae_groups (int vif_id, char *sae_groups, int len);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_ndp_preq (int vif_id, bool *ndp_preq)
 *
 * @brief Get NDP Probe Request support
 *
 * @param vif_id: Network interface index
 *
 * @param ndp_preq: 0 = disable, 1 = enable
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_ndp_preq(int vif_id, bool *ndp_preq);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_ndp_preq (int vif_id, int ndp_preq)
 *
 * @brief Enable or disable NDP Probe Request
 *
 * @param vif_id: Network interface index
 *
 * @param ndp_preq: 0 = disable, 1 = enable
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_ndp_preq(int vif_id, int ndp_preq);


/**********************************************
 *	@fn		tWIFI_STATUS nrc_wifi_get_scan_freq_alloc (int vif_id,
 *				uint16_t **out_list, size_t *out_count)
 *
 *	@brief	Allocate and return the configured scan frequency list (S1G MHz).
 *
 *	@param	vif_id		Network interface index (VIF).
 *	@param	out_list	[OUT] Pointer to heap-allocated array of frequencies (MHz).
 *						On success and out_count>0, *out_list is non-NULL and must be freed
 *						by calling nrc_wifi_get_scan_freq_free().
 *	@param	out_count	[OUT] Number of valid entries in *out_list.
 *
 *	@return	If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 *
 *	@note	On success with no valid frequencies, *out_count == 0 and *out_list == NULL.
 *	@note	Memory for *out_list is obtained via nrc_mem_malloc().
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_scan_freq_alloc(int vif_id, uint16_t **out_list, size_t *out_count);;


/**********************************************
 *	@fn		void nrc_wifi_get_scan_freq_free (uint16_t *list)
 *
 *	@brief	Release memory previously returned by nrc_wifi_get_scan_freq_alloc().
 *
 *	@param	list	Pointer to the frequency array to free (NULL is allowed).
 *
 *	@return	None.
 *
 *	@note	This uses nrc_mem_free() to match the allocator used internally.
 ***********************************************/
void nrc_wifi_get_scan_freq_free(uint16_t *list);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_scan_freq (int vif_id, uint16_t *freq_list, uint8_t num_freq)
 *
 * @brief Set scan list for scan AP
 *
 * @param vif_id: Network interface index
 *
 * @param freq_list: freq list to scan
 *
 * @param num_freq: num of freq

 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_scan_freq (int vif_id, uint16_t *freq_list, uint8_t num_freq);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_scan_freq_bw (int vif_id, uint16_t *freq_list, uint8_t num_freq, uint8_t bw)
 *
 * @brief Set scan frequency list with bandwidth hint for correct Op35/Op36 channel mapping.
 *
 * @param vif_id: Network interface index
 * @param freq_list: S1G freq list to scan
 * @param num_freq: num of freq
 * @param bw: bandwidth in MHz (WIFI_1M=1, WIFI_2M=2, WIFI_4M=4). 0 falls back to default.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_scan_freq_bw (int vif_id, uint16_t *freq_list, uint8_t num_freq, uint8_t bw);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_scan_freq_nons1g(int vif_id, uint16_t *freq_list, uint8_t *num_freq)
 *
 * @brief Get scan list for scan AP. It specifically focuses on setting frequencies for non-1g channels.
 *
 * @param vif_id: Network interface index
 *
 * @param freq_list: freq list to scan
 *
 * @param num_freq: num of freq

 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_scan_freq_nons1g(int vif_id, uint16_t *freq_list, uint8_t *num_freq);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_set_scan_freq_nons1g(int vif_id, uint16_t *freq_list, uint8_t num_freq)
 *
 * @brief Set scan list for scan AP. It specifically focuses on setting frequencies for non-1g channels.
 *
 * @param vif_id: Network interface index
 *
 * @param freq_list: freq list to scan
 *
 * @param num_freq: num of freq

 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_scan_freq_nons1g(int vif_id, uint16_t *freq_list, uint8_t num_freq);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_aid (int vif_id, int *aid)
 *
 * @brief Get association ID, allocated by AP
 *
 * @param vif_id: Network interface index
 *
 * @param aid: association id
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_aid (int vif_id, int *aid);


/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_scan_ex(const SCAN_CONFIG *cfg)
 *
 * @brief  Unified Wi-Fi scan API (sync: block until scan is done or timeout_ms)
 *
 * @param  cfg: Pointer to SCAN_CONFIG
 *         - vif_id: Network interface index
 *         - timeout_ms: Blocking time (0 = wait until done)
 *         - ssid: SSID filter (NULL = all)
 *         - freq_list: Frequency list (NULL = all freqs by setting nrc_wifi_set_scan_freq()
 *         - num_freq: Number of freqs in list
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 *
 **********************************************/
tWIFI_STATUS nrc_wifi_scan_ex(const SCAN_CONFIG *cfg);

/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_scan_ex2(const SCAN_CONFIG_EXT *cfg)
 *
 * @brief  nrc_wifi_scan_ex() with the extensions of SCAN_CONFIG_EXT
 *         (nrc_types.h): a probe to one BSSID, the active-scan spread, an
 *         abort flag.
 *
 * @param  cfg: Pointer to SCAN_CONFIG_EXT (SCAN_CONFIG_EXT_INIT())
 *         - base: as nrc_wifi_scan_ex(); base.timeout_ms also covers
 *           start_delay_ms and a spread scan's boot / rejoin jitter (added here)
 *         - bssid, start_delay_ms, active_dwell_ms, pin_freq, spread, cancel:
 *           see SCAN_CONFIG_EXT; all 0 / NULL = nrc_wifi_scan_ex()
 *
 * @return If success, then WIFI_SUCCESS. WIFI_ABORTED: *cancel became true.
 *         Otherwise, error code(tWIFI_STATUS) is returned.
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 **********************************************/
tWIFI_STATUS nrc_wifi_scan_ex2(const SCAN_CONFIG_EXT *cfg);

/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_scan_discover(...)
 *
 * @brief  Discovery by probe, the active-scan spread's consumer for any
 *         application (Smart Connection's dynamic relay and the WSIO node
 *         runner use it): one broadcast active scan for ssid with the
 *         spread on (SCAN_CONFIG_EXT.spread: the tries IE, the responders'
 *         p(tries); nrc_wifi_scan_set_spread()), active even in the passive
 *         scan mode (the mode is put back), timeout sized from the scan
 *         channels and the longest active dwell. Then cb once for every BSS
 *         of ssid in the results, with the vendor IE of (vendor_oui,
 *         vendor_type) from its probe response or the beacon the supplicant
 *         kept (vie NULL: none). When and how often is the caller's; the
 *         start jitter is not: the first spread scan after power-up or
 *         after a lost association waits U(0, d_boot_s) / U(0, d_rejoin_s)
 *         of nrc_wifi_scan_set_spread() (the UMAC, once per event).
 *
 * @param  ssid: NULL - every SSID (a wildcard probe), cb for every BSS
 * @param  pin_freq: a channel first (0 none); cancel: WIFI_ABORTED, cb not
 *         called; heard (may be NULL): the BSSs of ssid
 *
 * @return the scan's status (WIFI_TIMEOUT keeps what it heard)
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 **********************************************/
#define NRC_WIFI_DISC_VIE_MAX	96
typedef struct {
	const char *bssid_str;		/* "xx:xx:...", valid during the call */
	uint8_t bssid[6];
	int8_t rssi;
	const uint8_t *vie;		/* OUI + type + payload, valid during the call */
	uint16_t vie_len;
	uint16_t freq;			/* its channel, the scan result's (S1G, 100 kHz) */
	uint8_t bw;			/* that channel's bandwidth, MHz (0: not known) */
	const char *ssid;		/* its SSID, valid during the call */
} nrc_wifi_disc_bss_t;
typedef void (*nrc_wifi_disc_cb_t)(const nrc_wifi_disc_bss_t *b, void *ctx);
tWIFI_STATUS nrc_wifi_scan_discover(int vif_id, const char *ssid, uint16_t pin_freq,
				    volatile const bool *cancel,
				    uint32_t vendor_oui, uint8_t vendor_type,
				    nrc_wifi_disc_cb_t cb, void *ctx, int *heard);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_scan (int vif_id)
 *
 * @brief Start scan procedure (sync: block until scan is done)
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_scan (int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_scan_ssid (int vif_id, char *ssid)
 *
 * @brief Start scan procedure (sync: block until scan is done)
 *         Probe requests carry the specified SSID
 *
 * @param vif_id: Network interface index
 *
 * @param ssid : SSID to scan for
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_scan_ssid (int vif_id, char *ssid);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_scan_timeout (int vif_id, uint32_t timeout, char *ssid)
 *
 * @brief Start scan procedure (sync: block until scan is done or timeout)
 *
 * @param vif_id: Network interface index
 *
 * @param timeout: blocking time in milliseconds
 *                 If timeout is 0, the caller will be blocked until the scan is done
 *
 * @param ssid: SSID to scan for. If NULL, scan for all SSID's.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_scan_timeout (int vif_id, uint32_t timeout, char *ssid);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_scan_results (int vif_id, SCAN_RESULTS *results)
 *
 * @brief Get scan results
 *
 * @param vif_id: Network interface index
 *
 * @param results: scan list
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_scan_results (int vif_id, SCAN_RESULTS *results);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_abort_scan (int vif_id)
 *
 * @brief Stop scan procedure (async: unblock regardless of getting scan done)
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_abort_scan (int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_auto_reconnect (int vif_id, int enable)
 *
 * @brief Control WiFi auto reconnect enable or disable if the device is disconnected from
 *        AP after connection. Default is enabled and the station will automatically connect
 *        back to AP if it ever disconnects.
 *
 * @param vif_id: Network interface index
 *
 * @param enable: set to 0 to disable, 1 to enable. (default is 1)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_auto_reconnect(int vif_id, int enable);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_select_network (int vif_id)
 *
 * @brief select network already configured for network interface (vif_id)
 *        If station is disconnected from AP and want to connect to different AP,
 *        set appropriate parameters such as SSID and call this function.
 *        It will use the new parameters to select network associated with
 *        the network interface to enable the Wifi network.
 *        Note: nrc_wifi_connect must not be called after calling nrc_wifi_select_network.
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_select_network(int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_connect (int vif_id, uint32_t timeout)
 *
 * @brief Start connection
 *
 * @param vif_id: Network interface index
 *
 * @param timeout: blocking time in milliseconds
 *                 If timeout is 0, the caller will be blocked until the connection is established.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_connect(int vif_id, uint32_t timeout);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_connect_ex(int vif_id, uint32_t timeout, uint32_t flags)
 *
 * @brief nrc_wifi_connect() with flags:
 *        NRC_WIFI_CONNECT_F_NO_AUTH_CONTROL - this connect sends its
 *        Authentication frames without the distributed auth control delay
 *        (the AP's Authentication Control IE): for a join that is no part
 *        of a crowd - a station that moves while connected (Smart
 *        Connection's roams). Set once this call owns the attempt (the
 *        state was DISCONNECTED), cleared when it returns: a call refused
 *        at once leaves nothing, and another caller's connect never gets
 *        it. No effect without auth control.
 ***********************************************/
#define NRC_WIFI_CONNECT_F_NO_AUTH_CONTROL	0x01u
tWIFI_STATUS nrc_wifi_connect_ex(int vif_id, uint32_t timeout, uint32_t flags);


/**********************************************
 * @fn int nrc_wifi_disconnect (int vif_id, uint32_t timeout)
 *
 * @brief Start disconnection
 *
 * @param vif_id: Network interface index
 *
 * @param timeout: blocking time in milliseconds
 *                 If timeout is 0, the caller will be blocked until the disconnection is completed.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_disconnect (int vif_id, uint32_t timeout);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_connect_abort(int vif_id)
 *
 * @brief Abort ongoing Wi-Fi connection attempt
 *
 * @param vif_id: Network interface index
 *
 * @return
 *  - WIFI_SUCCESS : Abort request accepted and event notified
 *  - WIFI_ABORTED : Connection attempt was aborted successfully
 *  - WIFI_NOOP    : No connection attempt in progress (nothing to abort)
 *  - WIFI_INVALID : Invalid vif_id
 *  - WIFI_INVALID_STATE : Invalid Wi-Fi state for abort
 *
 * @note
 *  - This API is intended to stop a connection attempt in TRY_CONNECT state.
 *  - If called while not in connection attempt state, it returns WIFI_NOOP.
 *  - It does not disconnect an already established connection.
 *    For that case, use nrc_wifi_disconnect().
 *  - When aborted, nrc_wifi_connect() waiting on event will return immediately
 *    with WIFI_ABORTED status.
 ***********************************************/
tWIFI_STATUS nrc_wifi_connect_abort(int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_wps_pbc (int vif_id)
 *
 * @brief Set WPS Push button
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_wps_pbc(int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_wps_cancel (int vif_id)
 *
 * @brief Cancels the pending WPS operation
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_wps_cancel (int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_conf (int vif_id, char *ssid, uint16_t s1g_freq, uint8_t bw, tWIFI_SECURITY sec_mode, char *password, uint8_t sae_pwe )
 *
 * @brief Set configuration for softap
 *
 * @param vif_id: Network interface index
 *
 * @param ssid: SSID
 *
 * @param s1g_freq: 11ah channel frequency
 *
 * @param bw: specify the bandwidth for a wireless connection
 *              (0(BW is selected Automatically), 1(WIFI_1M), 2(WIFI_2M), 4(WIFI_4M))
 *
 * @param sec_mode: security mode (tWIFI_SECURITY)
 *
 * @param password: PASSWORD
 *
 * @param sae_pwe:  sae pwe settings (0: hunting-and-pecking loop, 1: hash-to-element, 2:Both)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_conf (int vif_id, char *ssid, uint16_t s1g_freq, uint8_t bw, tWIFI_SECURITY sec_mode, char *password, uint8_t sae_pwe);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_bss_max_idle (int vif_id, int period, int retry_cnt);
 *
 * @brief Set BSS MAX IDLE period and retry count
 *
 * @param vif_id: Network interface index
 *
 * @param period: bss max idle period in seconds. (period value should be between 0 and 163,830,000; 0: disabled)
 *
 * @param retry_cnt: retry count for receiving keep alive packet from STA. (retry_cnt value should be between 0 and 100)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_bss_max_idle (int vif_id, int period, int retry_cnt);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_softap_get_max_num_sta(int vif_id, uint8_t *max_sta_num)
 *
 * @brief Get max station number to be connected
 *
 * @param vif_id: Network interface index
 *
 * @param max_sta_num: max station number
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_max_num_sta(int vif_id, uint8_t *max_sta_num);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_softap_set_max_num_sta(int vif_id, uint8_t max_sta_num)
 *
 * @brief Set max station number to be connected
 *
 * @param vif_id: Network interface index
 *
 * @param max_sta_num: max station number. (1 to MAX_STA, default MAX_STA; a larger value is reduced to MAX_STA)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_max_num_sta(int vif_id, uint8_t max_sta_num);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_softap_set_ip (int vif_id, char* ipaddr, char* netmask, char* gateway)
 *
 * @brief Set IP for softap
 *
 * @param vif_id: Network interface index
 *
 * @param ipaddr: IP address
 *
 * @param netmask: netmask for static IP
 *
 * @param gateway: gateway address for static IP
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_ip (int vif_id, char* ipaddr, char* netmask, char* gateway);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_start (int vif_id)
 *
 * @brief Start softap (sync : block until the softap is started)
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_start (int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_start_timeout (int vif_id, uint32_t timeout)
 *
 * @brief Start softap (async)
 *
 * @param vif_id: Network interface index
 *
 * @param timeout: blocking time in milliseconds
 *                 If timeout is 0, the caller will be blocked until the softap is started.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_start_timeout (int vif_id, uint32_t timeout);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_stop (int vif_id)
 *
 * @brief Stop softap
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_stop (int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_disassociate (int vif_id, char* mac_addr)
 *
 * @brief Disassociate all stations or a specific station equal to mac address.
 *
 * @param vif_id: Network interface index
 *
 * @param mac_addr: broadcast(ff:ff:ff:ff:ff:ff) or single sta's  MAC Address
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_disassociate (int vif_id, char* mac_addr);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_deauthenticate (int vif_id, char* mac_addr)
 *
 * @brief Deauthenticate all stations or a specific station equal to mac address.
 *
 * @param vif_id: Network interface index
 *
 * @param mac_addr: broadcast(ff:ff:ff:ff:ff:ff) or single sta's  MAC Address
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_deauthenticate (int vif_id, char* mac_addr);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_start_dhcp_server (int vif_id)
 *
 * @brief Start DHCP Server
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_start_dhcp_server (int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_stop_dhcp_server (int vif_id)
 *
 * @brief Stop DHCP Server
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_stop_dhcp_server (int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_sta_list(int vif_id, STA_LIST *info, uint16_t len)
 *
 * @brief get STAs' information (only for AP)
 *
 * @param vif_id: Network interface index
 *
 * @param info: STAs' information (state/addr/aid/SNR/RSSI)
 *
 * @param len: STA_LIST size
 *
 * @return If enabled, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_sta_list(int vif_id, STA_LIST *info, uint16_t len);


/**********************************************
 * @fn uint16_t nrc_wifi_child_node_list(int vif_id, uint8_t (*bssid_list)[6], uint8_t len)
 *
 * @brief Get child node list
 *
 * @param vif_id: Network interface index
 *
 * @param bssid_list: BSSID list of child nodes
 *
 * @param len: length of bssid_list
 *
 * @return number of child nodes associated
 ***********************************************/
uint16_t nrc_wifi_child_node_list(int vif_id, uint8_t (*bssid_list)[6], uint8_t len);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_sta_by_addr(int vif_id, uint8_t *addr, STA_INFO *sta)
 *
 * @brief get STA's information using MAC addr (only for AP)
 *
 * @param vif_id: Network interface index
 *
 * @param addr: STA's MAC addr

 * @param sta: STAs' information (state/addr/aid/SNR/RSSI)
 *
 * @return If found, then WIFI_SUCCESS. WIFI_FAIL_SOFTAP_NOSTA if no station has this address
 *         (also if vif_id is not a SoftAP), otherwise an error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_sta_by_addr(int vif_id, uint8_t *addr, STA_INFO *sta);


/**********************************************
 * @fn uint16_t nrc_wifi_softap_get_sta_num(int vif_id)
 *
 * @brief get number of station entries (only for AP)
 *
 * @param vif_id: Network interface index
 *
 * @return number of station entries
 ***********************************************/
uint16_t nrc_wifi_softap_get_sta_num(int vif_id);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_beacon(int vif_id, bool on)
 *
 * @brief Switch the SoftAP's beacon off or back on while the SoftAP stays
 *        up (BSS, stations, keys, hostapd untouched). Off skips the beacon
 *        at each TBTT and nothing else: the TBTT, the beacon interval and
 *        BI offset, the TSF, the DTIM count and the group frames sent at
 *        the DTIM go on as before; the beacon templates hostapd keeps
 *        sending are kept. On beacons again from the next TBTT, from the
 *        latest template - only on a SoftAP that is up (a stopped one
 *        stays silent until its own start). Probe responses (the probe
 *        response offload) do not depend on the beacon: a SoftAP with its
 *        beacon off still answers probes and takes authentications.
 *
 *        Sticky: off holds over a SoftAP stop / start, a channel restart,
 *        a hostapd beacon update and a modem recovery, until switched on;
 *        it may be set before the SoftAP starts (a fast connect restore
 *        that must not beacon). Default on. Non-blocking (no hostapd call),
 *        any task.
 *
 * @param vif_id: the SoftAP's interface
 * @param on: true = beacon, false = no beacon
 *
 * @return WIFI_SUCCESS, WIFI_INVALID (vif_id)
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_beacon(int vif_id, bool on);
/** true unless switched off with nrc_wifi_softap_set_beacon() */
bool nrc_wifi_softap_get_beacon(int vif_id);
/** TBTTs whose beacon was skipped (switched off) since boot; 16 bits, wraps */
uint16_t nrc_wifi_softap_get_beacon_skipped(int vif_id);

/**********************************************
 * @fn uint16_t nrc_wifi_child_node_num(int vif_id)
 *
 * @brief Get number of child nodes associated
 *
 * @param vif_id: Network interface index
 *
 * @return number of child nodes associated
 ***********************************************/
uint16_t nrc_wifi_child_node_num(int vif_id);


/**********************************************
 * @fn    tWIFI_STATUS nrc_wifi_softap_get_beacon_interval(int vif_id, uint16_t *beacon_interval)
 *
 * @brief Get beacon interval set for softAP (0 if not set: the softAP then uses 100)
 *
 * @param vif_id: Network interface index
 *
 * @param beacon_interval: beacon interval(TU). (1TU=1024us) (range 15..65535)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_beacon_interval(int vif_id, uint16_t *beacon_interval);


/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_softap_set_beacon_interval(int vif_id, uint16_t beacon_interval)
 *
 * @brief Set beacon interval for softAP(default: 100)
 *
 * @param vif_id: Network interface index
 *
 * @param beacon_interval: beacon interval(TU). (1TU=1024us) (range 15..65535)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_beacon_interval(int vif_id, uint16_t beacon_interval);


/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_softap_set_sae_anti_clogging(int vif_id, uint16_t threshold)
 *
 * @brief Set the running SoftAP's SAE anti-clogging threshold: the number of
 *        SAE sessions open in parallel before the AP asks for a token
 *        (default: 100, or SOFTAP_SAE_ANTI_CLOGGING_THRESHOLD (200) in a
 *        many-station SoftAP build; 0 asks always). Call after the SoftAP
 *        has started.
 *
 * @param vif_id: Network interface index
 *
 * @param threshold: open SAE sessions
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 *         WIFI_FAIL when no SoftAP is running.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_sae_anti_clogging(int vif_id, uint16_t threshold);


/*
 * The many-station SoftAP settings (sdk/apps/wifi_common/
 * softap_many_sta_profile.mk) at run time. Each starts from its build value
 * and exists only with it (-1 from the get: not in this build); global,
 * every SoftAP of the device; not saved (a reboot starts from the build
 * values again). Read where they act, so a change takes effect at once:
 *   sae_queue_max      SOFTAP_SAE_QUEUE_MAX: SAE commits in hostapd's queue
 *                      (0: hostapd's own size, ..MAX_STA). Keep it x 1.3 s
 *                      within the stations' SAE timeout.
 *   sae_pending_max    SOFTAP_SAE_PENDING_MAX: open SAE sessions and commits
 *                      waiting in the driver (0: no cap, ..MAX_STA)
 *   sae_min_free_heap  SOFTAP_SAE_MIN_FREE_HEAP: bytes of free heap under
 *                      which a new SAE commit is dropped (0: none, ..65535)
 *   sae_min_free_block SOFTAP_SAE_MIN_FREE_BLOCK: the same for the largest
 *                      free piece of the heap (0: none, ..16384)
 *   fc_restore_reap_s  SOFTAP_FC_RESTORE_REAP_S: s after a fast connect
 *                      restore the stations not heard are expired (0: off,
 *                      ..65535; a window in progress takes the new value)
 *   gtk_rekey_pace_ms  GTK_REKEY_PACE_MS: ms between two stations' Group M1
 *                      of a group rekey round (0..10000)
 *   pmksa_max          SOFTAP_PMKSA_MAX: PMKSA cache entries of a SoftAP
 *                      (the build's SOFTAP_SAE_PENDING_MAX..MAX_STA; a
 *                      lower value drops the excess at the next new entry)
 *   sae_min_free_block: with no commit waiting and none let in for 10 s,
 *                      one goes in under it
 * Not here, run-time already: the anti-clogging threshold
 * (nrc_wifi_softap_set_sae_anti_clogging()), the auth control
 * (nrc_wifi_set_auth_control_param()), the BSS max idle
 * (nrc_wifi_softap_set_bss_max_idle()), the group rekey period
 * (nrc_wifi_softap_set_group_rekey_period()), max_num_sta.
 */
typedef struct {
	int32_t sae_queue_max;
	int32_t sae_pending_max;
	int32_t sae_min_free_heap;
	int32_t sae_min_free_block;
	int32_t fc_restore_reap_s;
	int32_t gtk_rekey_pace_ms;
	int32_t pmksa_max;
} nrc_softap_many_sta_t;

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_many_sta(nrc_softap_many_sta_t *cfg)
 *
 * @brief The many-station SoftAP settings in force (above): -1 for one not
 *        in this build.
 *
 * @return WIFI_SUCCESS, WIFI_INVALID (cfg NULL), WIFI_FAIL (not a many-station SoftAP build)
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_many_sta(nrc_softap_many_sta_t *cfg);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_many_sta(const nrc_softap_many_sta_t *cfg)
 *
 * @brief Set the many-station SoftAP settings (above): a field of -1 stays
 *        as it is. All or nothing: a field out of its range, or not in this
 *        build, sets none.
 *
 * @return WIFI_SUCCESS, WIFI_INVALID (cfg NULL, a field out of range or not
 *         in this build), WIFI_FAIL (not a many-station SoftAP build)
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_many_sta(const nrc_softap_many_sta_t *cfg);

/**********************************************
 * @fn     void nrc_wifi_set_sae_auth_timeout(uint32_t seconds)
 *
 * @brief  The STA's SAE authentication timeout: how long wpa_supplicant waits
 *         from its commit for the AP's answers before it gives the attempt up
 *         (and, in a connect, rescans and commits again). A WSIO node of a
 *         tree in a join storm sets it longer than the 8 s default: the root
 *         answers late, and every retry is one more commit for it.
 *         Global, read at each SAE start.
 *
 * @param  seconds: the timeout, s; 0 the build's (CONFIG_SME_SAE_AUTH_TIMEOUT, 8)
 *
 * @return none
 ***********************************************/
void nrc_wifi_set_sae_auth_timeout(uint32_t seconds);
uint32_t nrc_wifi_get_sae_auth_timeout(void);

/**********************************************
 * @fn     void nrc_wifi_set_sae_retransmit(bool commit, bool confirm)
 *
 * @brief  The STA's SAE frames sent again while the AP's answer is out,
 *         within the SAE timeout: a commit as it was 2 and 4 s after it, a
 *         confirm (send-confirm one higher) 1, 2 and 4 s after it; ended by
 *         the first SAE frame from the AP. Builds with CONFIG_NRC_SAE_RETRANS
 *         (make CONFIG_SMART_CONN = 2, Smart Connection's extensions; WSIO
 *         builds): both off by default (v1.3); Smart Connection turns both
 *         on from start_smart_connection() to stop_smart_connection()
 *         unless this was called before - the application's choice stays.
 *         A no-op without. Not saved.
 *         The confirm's needs an AP that answers a confirm in Accepted (this
 *         SDK's SoftAP from the same change, CONFIG_NRC_SAE_FIX): an older
 *         one refuses it (status 1, the attempt fails) - off for nodes whose
 *         root is not updated.
 *
 * @param  commit: the commit sent again
 * @param  confirm: the confirm sent again
 *
 * @return none
 ***********************************************/
void nrc_wifi_set_sae_retransmit(bool commit, bool confirm);

/**********************************************
 * @fn     void nrc_wifi_set_keep_alive_max(uint32_t seconds)
 *
 * @brief  The STA's keep-alive (QoS Null to the AP that advertised a BSS max
 *         idle period) at most every this many seconds. Without it the STA
 *         sends one per idle period minus 1.5 s, counted in 1000 TU - later
 *         than an NRC SoftAP, which counts seconds, expires a silent STA.
 *         A station that sends nothing on its own for minutes sets it.
 *         Global, read when the keep-alive timer re-arms (each association,
 *         each keep-alive).
 *
 * @param  seconds: the longest period, s; 0 the AP's idle period only
 *
 * @return none
 ***********************************************/
void nrc_wifi_set_keep_alive_max(uint32_t seconds);
uint32_t nrc_wifi_get_keep_alive_max(void);

/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_get_bss_max_idle(int vif_id, uint32_t *period)
 *
 * @brief  A STA's BSS max idle period as its AP gave it (the BSS Max Idle
 *         Period element of the (Re)Association Response; a power save
 *         restore's record): what the keep-alive above runs from.
 *
 * @param  vif_id: the STA's vif
 * @param  period: in 1000 TU (1.024 s; an NRC SoftAP advertises its
 *         seconds setting as this number); 0: none given, or not associated
 *
 * @return WIFI_SUCCESS, WIFI_INVALID (a bad vif, a SoftAP's, period NULL)
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_bss_max_idle(int vif_id, uint32_t *period);


/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_softap_set_dtim_period(int vif_id, uint8_t period)
 *
 * @brief Configure the DTIM period for the SoftAP interface.
 *
 * @param vif_id: Network interface index
 *
 * @param period: DTIM(Delivery Traffic Indication Message) period in beacon intervals (default: 2)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_dtim_period(int vif_id, uint8_t period);


/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_softap_chan_switch(int vif_id, uint8_t count, uint16_t channel)
 *
 * @brief Trigger CSA(Channel Switch Announcement) on the SoftAP interface.
 *
 * @param vif_id: Network interface index
 *
 * @param count: Number of beacon intervals before channel switch
 *
 * @param channel: Target non-S1G channel number for CSA IE
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_chan_switch(int vif_id, uint8_t count, uint16_t channel);

/**********************************************
 * @fn     tWIFI_STATUS nrc_wifi_softap_chan_switch_freq(int vif_id, uint8_t count,
 *                                                       uint16_t s1g_freq, uint8_t bw)
 *
 * @brief nrc_wifi_softap_chan_switch() to an S1G frequency (100 kHz units,
 *        e.g. 9025 = 902.5 MHz) at bw
 *        (MHz; 0: the frequency's own entry), as a scan result gives it.
 *
 * @return WIFI_INVALID for a frequency not in the country's plan, else as
 *         nrc_wifi_softap_chan_switch()
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_chan_switch_freq(int vif_id, uint8_t count, uint16_t s1g_freq,
					      uint8_t bw);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_short_beacon (int vif_id, bool enable)
 *
 * @brief Configure the short beacon option
 *
 * @param vif_id: Network interface index
 *
 * @param enable: 1(enable) or 0(disable)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_short_beacon(int vif_id, bool enable);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_register_event_handler (int vif_id, event_callback_fn fn)
 *
 * @brief Register event handler for connection
 *
 * @param vif_id: Network interface index
 *
 * @param fn: Callback function for wifi connection
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_register_event_handler (int vif_id, event_callback_fn fn);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_unregister_event_handler (int vif_id, event_callback_fn fn)
 *
 * @brief Unregister event handler for connection
 *
 * @param vif_id: Network interface index
 *
 * @param fn: Callback function for wifi connection
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_unregister_event_handler (int vif_id, event_callback_fn fn);


/**********************************************
 * @fn tNET_ADDR_STATUS nrc_addr_get_state (int vif_id)
 *
 * @brief Get IP address setting state
 *
 * @param vif_id: Network interface index
 *
 * @return IP address setting state
 ***********************************************/
tNET_ADDR_STATUS nrc_addr_get_state (int vif_id);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_ip_mode (int vif_id, tWIFI_IP_MODE* mode)
 *
 * @brief Get IP address mode
 *
 * @param vif_id: Network interface index
 *
 * @param mode: WIFI_STATIC_IP or WIFI_DYNAMIC_IP
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_ip_mode (int vif_id, tWIFI_IP_MODE* mode);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_ip_mode (int vif_id, tWIFI_IP_MODE mode, char* ip_addr)
 *
 * @brief Store the IP address mode (read by nrc_wifi_get_ip_mode() and nrc_wifi_stop_dhcp_client();
 *        nrc_wifi_set_ip_address() takes its own mode and address arguments)
 *
 * @param vif_id: Network interface index
 *
 * @param mode: WIFI_STATIC_IP or WIFI_DYNAMIC_IP
 *
 * @param ip_addr: IP address for static IP
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_ip_mode (int vif_id, tWIFI_IP_MODE mode, char* ip_addr);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_ip_address (int vif_id, char **ip_addr)
 *
 * @brief Get the current IP address
 *
 * @param vif_id: Network interface index
 *
 * @param ip_addr: ip address
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_ip_address (int vif_id, char **ip_addr);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_ip_address (int vif_id, tWIFI_IP_MODE mode, uint32_t timeout, char* ipaddr, char *netmask, char *gateway)
 *
 * @brief Set IP address
 *
 * @param vif_id: Network interface index
 *
 * @param mode: WIFI_STATIC_IP or WIFI_DYNAMIC_IP
 *
 * @param timeout : seconds for which the DHCP result is monitored in the background if WIFI_DYNAMIC_IP is selected
 *                  (0: no limit; the call does not wait). This value ignored for WIFI_STATIC_IP.
 *
 * @param ipaddr: IP address for static IP
 *
 * @param netmask: netmask for static IP
 *
 * @param gateway: gateway address for static IP
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_ip_address (int vif_id, tWIFI_IP_MODE mode, uint32_t timeout, char* ipaddr, char *netmask, char *gateway);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_stop_dhcp_client (int vif_id)
 *
 * @brief Stop the DHCP client
 *
 * @param vif_id: Network interface index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_stop_dhcp_client(int vif_id);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_dns (char* pri_dns, char *sec_dns)
 *
 * @brief Set DNS server
 *
 * @param pri_dns: Primary DNS server
 *
 * @param sec_dns: Secondary DNS server
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_dns (char* pri_dns, char *sec_dns);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_dns_address (int vif_id, char **dns1_addr, char **dns2_addr)
 *
 * @brief Get DNS server addresses. Start DHCP or set static IP (Sync: block until getting DNS addresses)
 *
 * @param vif_id: Network interface index
 *
 * @param dns1_addr: Primary DNS server address
 *
 * @param dns2_addr: Secondary DNS server address
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_dns_address (int vif_id, char **dns1_addr, char **dns2_addr);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_add_etharp (int vif_id, const char *addr, char *mac_addr)
 *
 * @brief Add AP's ARP cache manually
 *
 * @param vif_id: Network interface index
 *
 * @param addr: IP address
 *
 * @param mac_addr: mac address
 *
 * @return If enabled, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_add_etharp (int vif_id, const char *addr, char *mac_addr);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_send_addba(int vif_id, tWIFI_TID tid, char * mac_addr)
 *
 * @brief Send ADDBA action frame
 *
 * @param vif_id: Network interface index
 *
 * @param tid: traffic identifier(WIFI_TID_BE, WIFI_TID_BK, WIFI_TID_VI, WIFI_TID_VO) in tWIFI_TID
 *
 * @param mac_addr: mac address
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_send_addba(int vif_id, tWIFI_TID tid, char * mac_addr);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_send_delba(int vif_id, tWIFI_TID tid, char * mac_addr)
 *
 * @brief Send DELBA action frame
 *
 * @param vif_id: Network interface index
 *
 * @param tid: traffic identifier(WIFI_TID_BE, WIFI_TID_BK, WIFI_TID_VI, WIFI_TID_VO) in tWIFI_TID
 *
 * @param mac_addr: mac address
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_send_delba(int vif_id, tWIFI_TID tid, char * mac_addr);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_set_tx_aggr_auto(int vif_id, tWIFI_TID tid, uint8_t max_agg_num)
 *
 * @brief Enable automatic tx aggregation
 *
 * @param vif_id: Network interface index
 *
 * @param tid: traffic identifier(WIFI_TID_BE, WIFI_TID_BK, WIFI_TID_VI, WIFI_TID_VO) in tWIFI_TID
 *
 * @param max_agg_num: maximum number to aggregate frames
                       max_agg_num is up to 8 when channel bandwidth is 1MHz.
                       max_agg_num is up to 16 when channel bandwidth is 2MHz or 4MHz.
                       Even though you set 16 on 1MHz channel, it is set to 8.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_tx_aggr_auto(int vif_id, tWIFI_TID tid, uint8_t max_agg_num);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_passive_scan(bool passive_scan_on)
 *
 * @brief Enable/Disable passive scan
 *
 * @param passive_scan_on 1(enable), 0(disable)
 *
 * @return If enabled, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_passive_scan(bool passive_scan_on);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_scan_dwell_time(int vif_id, uint32_t time_ms)
 *
 * @brief set scan dwell time (STA only)
 *
 * @param vif_id: Network interface index
 *
 * @param time_ms (ms, at least 100)
 *
 * @return If success, then WIFI_SUCCESS. WIFI_INVALID for an invalid vif_id or time_ms below 100,
 *         otherwise WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_scan_dwell_time(int vif_id, uint32_t time_ms);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_simple_bgscan(int vif_id, uint16_t short_interval, int signal_threshold, uint16_t long_interval)
 *
 * @brief Set simple back ground scan
 *
 * @param vif_id: Network interface index
 *
 * @param short_interval: short scan interval (sec)
 *
 * @param signal_threshold: short/long interval choice signal threshold (db) (ex : -45)
 *
 * @param long_interval: long scan interval (sec)
 *
 * @return If enabled, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_simple_bgscan(int vif_id, uint16_t short_interval, int signal_threshold, uint16_t long_interval);



/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_ap_info(int vif_id, AP_INFO *info)
 *
 * @brief get AP information (only for STA)
 *
 * @param vif_id: Network interface index
 *
 * @param info: AP's information  (bssid/ssid/ssid_len/Country_code/CH/FREQ/BW/Security)
 *
 * @return If enabled, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_ap_info(int vif_id, AP_INFO *info);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_rf_power(bool power_on)
 *
 * @brief set RF power on/off
 *
 * @param power_on: True: turn on RF, False: turn off RF
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_rf_power(bool power_on);

/**********************************************
 * @fn  void nrc_wifi_set_use_4address(bool value)
 *
 * @brief sets whether to use four-address support.
 *
 * @param value A boolean value indicating whether to use four-address frames.
 *              Set to true to enable, false to disable.
 *
 * @return void
***********************************************/
void nrc_wifi_set_use_4address(bool value);

/**********************************************
 * @fn bool  nrc_wifi_get_use_4address(void)
 *
 * @brief Check whether four-address frames are enabled for Wi-Fi communication.
 *
 * This get the current setting for whether to use four-address frames support.
 *
 * @return A boolean value indicating whether four-address
 *         frames are enabled (true) or disabled (false).
 ***********************************************/
bool nrc_wifi_get_use_4address(void);

/**********************************************
 * @fn  void nrc_wifi_set_4address_bcmc_as_uni(bool value)
 *
 * @brief Sets whether to use unicast when forwarding BC/MC frames from the AP to devices using four-address mode.
 *
 * @param value A boolean value indicating whether to use unicast for forwarding BC/MC frames.
 *              Set to true to enable, false to disable.
 *
 * @return void
***********************************************/
void nrc_wifi_set_4address_bcmc_as_uni(bool value);

/**********************************************
 * @fn bool  nrc_wifi_get_4address_bcmc_as_uni(void)
 *
 * @brief Check whether unicast is used for forwarding BC/MC frames in four-address mode for Wi-Fi communication.
 *
 * This get the current setting for whether to use unicast for forwarding BC/MC frames.
 *
 * @return A boolean value indicating whether use unicast for forwarding BC/MC frames.
 *         frames are enabled (true) or disabled (false).
 ***********************************************/
bool nrc_wifi_get_4address_bcmc_as_uni(void);

/**********************************************
 * @fn uint32_t nrc_wifi_get_bcmc_3addr_skipped(void)
 *
 * @brief The SoftAP's group frames sent without their 3-address copy.
 *
 * In four-address mode a group frame of the SoftAP goes as a pair: a
 * 3-address frame for its 3-address stations and a 4-address frame for the
 * others. The rule that left the 3-address frame out while every station
 * was 4-address is gone (a hop-1 node received fewer group frames with the
 * 4-address frame alone); kept for the API.
 *
 * @return 0
 ***********************************************/
uint32_t nrc_wifi_get_bcmc_3addr_skipped(void);

/**********************************************
 * @fn nrc_wifi_set_ap_dhcp_forward_block
 *
 * @brief Enable or disable suppression of downstream DHCP rebroadcast in SoftAP
 *        relay / 4-address mode. When enabled, DHCP frames (DISCOVER, REQUEST etc.)
 *        received from child 4-address stations are still forwarded upstream toward
 *        the existing DHCP server, but they are NOT rebroadcast back downstream. Use
 *        this when an upstream DHCP server exists to reduce airtime usage and
 *        mitigate excessive DHCP broadcast traffic with many 4-address stations
 *        connected.
 *
 * @param block true  = suppress downstream rebroadcast (only upstream forwarding kept)
 *              false = normal behavior (forward upstream and rebroadcast downstream)
 *
 * @return WIFI_SUCCESS on success; otherwise a tWIFI_STATUS error code.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_ap_dhcp_forward_block(bool block);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_ap_dhcp_forward_block(bool *block)
 *
 * @brief Query current DHCP forward block setting in SoftAP mode.
 *
 * @param block: Output pointer; true if DHCP forwarding is blocked, false otherwise.
 *
 * @return WIFI_SUCCESS on success, otherwise tWIFI_STATUS error code.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_ap_dhcp_forward_block(bool *block);

/**********************************************
 * @fn uint16_t nrc_get_hw_version
 *
 * @brief Get hw_version
 *
 * @param void
 *
 * @return hw_version: hw_version (uint16)
 ***********************************************/
uint16_t nrc_get_hw_version(void);

/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_gi(tWIFI_GI *gi)
 *
 * @brief Get guard interval type
 *
 * @param gi : Guard interval (Long GI:0, Short GI:1, automatic (default): WIFI_GI_UNKNOWN(-1))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_gi(tWIFI_GI *gi);

/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_set_gi(tWIFI_GI gi)
 *
 * @brief Set guard interval type
 *
 * @param gi : Guard interval (Long GI:0, Short GI:1)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_gi(tWIFI_GI gi);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_set_beacon_loss_detection(int vif_id, bool enable,
 *                      uint8_t beacon_loss_thresh)
 *
 * @brief Sets the operation for beacon loss detection (only for STA).
 *          the default :  beacon loss detection(1), beacon loss thresh(30)
 *          30 * BI(100) * 1024us = about 3 sec
 *
 * @param vif_id: Network interface index
 *
 * @param enable: Specifies whether to enable (1) or disable (0) beacon loss detection.
 *
 * @param beacon_loss_thresh: disconnection threshold about beacon loss
 *
 * @return If enabled, then WIFI_SUCCESS. Otherwise, WIFI_FAIL is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_beacon_loss_detection(int vif_id, bool enable, uint8_t beacon_loss_thresh);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_listen_interval(int vif_id, uint16_t *listen_interval, uint32_t *interval_ms)
 *
 * @brief Get listen interval (only for STA)
 *
 * @param vif_id: Network interface index
 *
 * @param listen_interval: listen interval
 *                      Listen Interval Time (us) = listen_interval * beacon_interval * 1TU (1024 us)
 *
 * @param interval_ms : listen interval time in TU (listen_interval * short beacon interval of the AP,
 *                      which is its beacon interval if the AP does not use short beacons)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_listen_interval(int vif_id, uint16_t *listen_interval, uint32_t *interval_ms);



/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_listen_interval(int vif_id, uint16_t listen_interval)
 *
 * @brief Set listen interval (only for STA)
 *
 * @param vif_id: Network interface index
 *
 * @param listen_interval: listen interval (1 ~ 65535; 0 returns WIFI_FAIL)
 *                      Listen Interval Time (us) = listen_interval * beacon_interval * 1TU (1024 us)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_listen_interval(int vif_id, uint16_t listen_interval);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_mic_scan(bool *enable, bool *channel_move, uint32_t *cnt_detected)
 *
 * @brief Retrieve MIC scan settings and channel detection count (applicable only to K2(KR MIC))
 *
 * @param enable: Pointer to a variable to store the MIC scan enable setting.
 *
 * @param channel_move: Pointer to a variable to store the channel move setting when the current channel is invalid.
 *
 * @param cnt_detected: Pointer to a variable to store the channel detection count.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_mic_scan(bool *enable, bool *channel_move, uint32_t *cnt_detected);


 /**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_mic_scan(bool enable, bool channel_move)
 *
 * @brief Configure MIC scan settings and channel detection count (applicable only to K2(KR MIC))
 *
 * @param enable:  MIC scan enable / disable (0|1)
 *
 * @param channel_move: channel move setting when the current channel is invalid.
 *                      This is used for access points (AP) mode.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_mic_scan (bool enable, bool channel_move);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_set_enable_auth_control(int vif_id, bool enable)
 *
 * @brief enable DAC (Distributed Auth Control) (refer to 802.11ah spec (11.3.9.3))
 *
 * @param vif_id : vif_id
 *
 * @param enable : true(enable), false(disable)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_enable_auth_control(int vif_id, bool enable);


/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_set_fast_connect(bool enable)
 *
 * @brief enable fast connect ((STA ONLY) connection recovery by information in flash)
 *
 * A SoftAP gets its record (ap.dat) only if fast connect is on when it
 * starts: a WSIO root or relay application enables fast connect before it
 * starts its SoftAP.
 *
 * A STA record of another network (the image's SSID or security changed) is
 * not restored when the application gives its network at boot:
 * nrc_get_fc_net_config() (wifi_common defines it; an application without
 * wifi_common defines its own - with wifi_common as well, the link fails on
 * the duplicate). Without it, the application calls nrc_wifi_set_ssid() and
 * nrc_wifi_set_security() whether or not nrc_wifi_get_state() is CONNECTED:
 * on a restored link of another SSID or security they drop the record and
 * the link (waiting up to 5 s for the disconnect), and the connect that
 * follows joins the new network. An SAE password is compared when it is
 * shorter than 32 characters; a WPA2-PSK passphrase is not (the record keeps
 * its PMK only): a new PSK passphrase on the same SSID is not detected.
 *
 * A STA restored by fast connect learns its AP's auth control (DAC) as a
 * STA connected by its application does (since ACSW-104: its network's
 * SSID was not given to the driver and no AP's DAC was learnt): with
 * nrc_wifi_set_enable_auth_control() on, its (re)joins - a sensor's or an
 * EPD's wake from deep sleep among them - wait the DAC delay the AP
 * advertises before their first Authentication frame.
 *
 * Where the SoftAP record is kept on the heap (the 65- and the 210-station
 * bases), enabling it again after a deep-sleep wake runs the first-enable
 * steps again (the IP record is reset, LittleFS mounted, ip.dat written):
 * a STA that sleeps enables it once, not at every wake.
 *
 * Disable erases the fast connect records (STA, SoftAP, IP) from the flash,
 * also when fast connect was not in use at this boot (a record an earlier
 * boot or image wrote would otherwise be restored by a later boot that wants
 * fast connect): the LittleFS volume is then mounted for the erase, mount
 * only (a volume that does not mount is never formatted).
 *
 * @param enable : true(enable), false(disable and erase the records)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned
 *         (disable: an erase failed, or the volume did not mount and the
 *         records could not be checked).
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_fast_connect(bool value);

/**********************************************
 * @fn  void nrc_wifi_fast_connect_seal(void)
 *
 * @brief No fast connect record is written until the next boot (an erase
 *        still is): an application that erased them and runs on - a clean
 *        that waits for a power cycle - keeps them erased. The SDK's other
 *        fast connect state is not saved meanwhile either (Smart
 *        Connection's saved path). No-op without
 *        CONFIG_FAST_CONNECT.
 ***********************************************/
void nrc_wifi_fast_connect_seal(void);

/**********************************************
 * @fn  void nrc_wifi_fast_connect_channel_switched(void)
 *
 * @brief The radio followed a channel switch announcement - a SoftAP's own
 *        (nrc_wifi_softap_chan_switch(), once its count ran out) or the
 *        parent's a STA followed, and a relay SoftAP with it: the fast
 *        connect records take the channel the radio is on now, written a
 *        debounce period later, or a boot would restore the old channel.
 *        The firmware does it by itself at every switch (with
 *        WIFI_EVT_CHANNEL_SWITCH for a STA); a call is only needed to write
 *        them again. No-op without CONFIG_FAST_CONNECT.
 ***********************************************/
void nrc_wifi_fast_connect_channel_switched(void);

/**********************************************
 * @fn  bool nrc_wifi_remove_fast_connect_sta(void)
 *
 * @brief Erase the STA's fast connect record (sta.dat; a write still queued
 *        is cancelled): the next boot does not restore this link, a SoftAP's
 *        record stays, and fast connect stays as it is - the next STA link
 *        writes a record again. For a link the application drops on
 *        purpose (a parent that no longer knows it). No-op without
 *        CONFIG_FAST_CONNECT.
 *        Only while fast connect is in use at this boot (wanted at the
 *        boot or enabled since): otherwise it does not touch the flash and
 *        returns true - a record an earlier boot or image wrote stays.
 *        nrc_wifi_set_fast_connect(false) erases all records also then.
 *
 * @return true when the record was erased (or there was none to erase, or
 *         fast connect is not in use: nothing erased);
 *         false when the erase failed and a record is left: the firmware
 *         then marks it in NVS (an internal key, in every application
 *         built with NVS, ATCMD included), so the next power-on does
 *         not restore it (a SoftAP record still restores), erases it
 *         again and joins normally. An image without NVS that turns fast
 *         connect on by its own means keeps no mark (the log says so).
 ***********************************************/
bool nrc_wifi_remove_fast_connect_sta(void);


/**********************************************
 * @fn  bool nrc_wifi_get_recovered_by_fast_connect(int vif_id)
 *
 * @brief return connection is recovered by fast connect
 *
 *        True on the boot that restored the link from its fast connect
 *        record (a power-on, reset or WDT boot with fast connect on), until
 *        the link goes; false on a normal join and on deep-sleep wakes.
 *        After a restore the firmware sends the AP an unprotected Null:
 *        at the restore's association on the 65-station base, 1.0-1.9 s
 *        after it on the 210-station base, then twice more 2 s (plus the
 *        same per-MAC slot) apart. An AP that dropped this station while
 *        it was off (BSS max idle, an AP restart) answers with a
 *        deauthentication within tens of ms (measured 9-20 ms; up to ~55 ms
 *        with the AP's retries), and the station rejoins. On a link with
 *        management frame protection (WPA3-SAE, OWE, DPP) that
 *        deauthentication is unprotected: the station checks it with an SA
 *        Query, which an AP that lost the station cannot answer, and
 *        leaves the link about 1.75 s after the Null (measured in firmware
 *        time on an NRC SoftAP, n=5; console timestamps had read 2.0-2.3 s
 *        on two APs), then rejoins.
 *        Asleep, the station would miss either and keep a dead link, so
 *        the SDK holds the first sleep request that keeps the link
 *        (nrc_ps_wifi_tim_deep_sleep(), nrc_ps_deep_sleep() while
 *        connected, ATCMD's AT+WDEEPSLEEP, modem sleep; TWT dozes only
 *        after such a request) until the answers to the first Null and to
 *        the next can be in: 0.5 s after the second Null, 2.5 s on a link
 *        with management frame protection (as scheduled at the restore; a
 *        Null the supplicant sends late moves it out). From the restore's
 *        association that is normally 2.5 s (4.5 s with protection) on
 *        the 65-station base and up to 5.3 s (7.3 s) on the 210-station
 *        base; a busy supplicant moves it out, never beyond 5.5 s
 *        (11.5 s) on the 65-station base and 9.2 s (15.2 s) on the
 *        210-station base (the bounds to size a timeout with). Measured
 *        on the 210-station base (a relay node whose slot puts the Null
 *        1.6 s after the association): an AP that had forgotten it
 *        deauthenticated it 60-91 ms after the Null (n=5); with WPA3-SAE
 *        the relay's own SoftAP start kept the supplicant busy ~3.5 s,
 *        the second Null went 1.2 s late and the SA Query ended 5.4 s
 *        after the association (n=3): a hold would have run to 7.9 s.
 *        The call blocks until then and sleeps, or fails (NRC_FAIL, as
 *        when not connected) if the AP ended the restored link meanwhile:
 *        ask again once connected. Within the hold, a request from the
 *        timer task, lwIP's thread, the supplicant's task, an interrupt or
 *        before the scheduler runs fails at once (they may not wait); a
 *        request from any other task blocks that task for the hold - an
 *        application task, an event callback (the event task) or a console
 *        command (the SYSTEM Task). The watchdog watches only the LMAC and
 *        SYSTEM Tasks: an application, AT or event task may wait any
 *        hold. The SYSTEM Task blocked for more than 10-12 s (6 missed
 *        2 s alive checks) makes the alive monitor print its report and
 *        stop reloading the watchdog, which resets ~50 s after the task
 *        stopped (two 20 s time-outs); a hold over 10 s there prints the
 *        report, without a reset. Do not call the sleep APIs from the
 *        SYSTEM Task (console commands, its work queue): there
 *        nrc_ps_deep_sleep() never completes, with or without fast
 *        connect. Not held: a sleep that leaves the link
 *        (nrc_ps_sleep_alone(), nrc_ps_start_schedule(),
 *        nrc_ps_resume_deep_sleep()), sleeps after a deep-sleep wake or a
 *        normal join, and any request after the hold. An application needs
 *        no wait of its own (sample_ps_standalone has none).
 *        Not covered: a link restored with an active TWT agreement sends
 *        no Null (TWT owns the keep-alive), so the hold runs its full
 *        length and an AP that forgot the station is not found out by it;
 *        a WDT boot keeps the power-save mode in the retention, so such a
 *        link may doze at its first TWT service period without a request;
 *        and the hold ends early, the sleep going ahead, if the restore
 *        state is cleared for another reason than the link's end (a
 *        failed recovery, fast connect turned off, the record erased).
 *        With DHCP, a plain STA's power-on restore also renews the lease
 *        at once (one unicast REQUEST/ACK). A lost one is sent again only
 *        after a minute awake (lwIP's coarse timer, 60 s period); a
 *        power-save station that sleeps before that does not send it
 *        again (a sleep of 2 min or more drops the retry). A relay or a
 *        station restored with a SoftAP IP record does not renew.
 *
 * @param vif_id : vif_id
 *
 * @return If recovered, then true. Otherwise, false is returned.
 ***********************************************/
bool nrc_wifi_get_recovered_by_fast_connect(int vif_id);


/**********************************************
 * @fn  bool nrc_wifi_fast_connect_supported(void)
 *
 * @brief Returns whether this build/platform supports fast connect.
 *
 * This wrapper lets higher-level code query support without directly
 * depending on platform-local helpers.
 *
 * @return true if fast connect is supported, false otherwise.
 ***********************************************/
bool nrc_wifi_fast_connect_supported(void);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_enable_auth_control(int vif_id, uint8_t *val)
 *
 * @brief get current DAC (Distributed Auth Control)
 *
 * @param vif_id : vif_id
 *
 * @param val : value (0(disable),1(enable))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_enable_auth_control(int vif_id, uint8_t *val);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_auth_control_param(uint8_t slot, uint8_t ti_min, uint8_t ti_max)
 *
 * @brief set DAC (Distributed Auth Control) parameter (auth control must be enabled)
 *
 * @param slot : authentication slot (in units of TUs, 0 to 127)
 *
 * @param ti_min : minimum transmission interval (in units of beacon intervals, 0 to 127)
 *
 * @param ti_max : maximum transmission interval (in units of beacon intervals)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_auth_control_param(uint8_t slot, uint8_t ti_min, uint8_t ti_max);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_auth_control_param(uint8_t* slot, uint8_t* ti_min, uint8_t* ti_max)
 *
 * @brief get DAC (Distributed Auth Control) parameter
 *
 * @param slot : authentication slot (in units of TUs)
 *
 * @param ti_min : minimum transmission interval (in units of beacon intervals)
 *
 * @param ti_max : maximum transmission interval (in units of beacon intervals)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_auth_control_param(uint8_t* slot, uint8_t* ti_min, uint8_t* ti_max);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_auth_control_scale(uint8_t scale_factor)
 *
 * @brief set scale factor (1: in units of BI for TI_MIN/TI_MAX or 10: in units of 10*BI for TI_MIN/TI_MAX)
 *
 * @param scale_factor value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_auth_control_scale(uint8_t scale_factor);


/**********************************************
 * @fn STATUS nrc_wifi_get_auth_control_scale(uint8_t *scale_factor)
 *
 * @brief get scale factor (1: in units of BI for TI_MIN/TI_MAX or 10: in units of 10*BI for TI_MIN/TI_MAX)
 *
 * @param scale_factor value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_auth_control_scale(uint8_t *scale_factor);


/** @brief A SoftAP's auth control adaptation (nrc_wifi_softap_get_auth_control_adapt()) */
typedef struct {
	bool on;
	uint8_t ti_min, ti_max;		/* advertised now (beacon intervals) */
	uint8_t top_min, top_max;	/* the SoftAP's setting: the start, and a crowd's */
	uint8_t low_min, low_max;	/* the floor */
	uint8_t quiet;			/* quiet windows in a row */
	uint8_t queue;			/* the SAE queue size its thresholds follow */
	uint16_t window_s;
	/* the last window: SAE commits in, unanswered, stations gone (net) */
	uint16_t win_in, win_lost, win_left;
	uint16_t changes;		/* since it was turned on */
} WIFI_AUTH_CONTROL_ADAPT;

/** the adaptation's window, s */
#define NRC_WIFI_AUTH_CONTROL_ADAPT_WINDOW_S	30
/** narrowed, its short check in between, s (a divisor of the window) */
#define NRC_WIFI_AUTH_CONTROL_ADAPT_CHECK_S	5
/** its floor when the caller gives none (0, 0) */
#define NRC_WIFI_AUTH_CONTROL_ADAPT_LOW_MIN	2
#define NRC_WIFI_AUTH_CONTROL_ADAPT_LOW_MAX	4

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_auth_control_adapt(int vif_id, bool enable, uint8_t ti_min_low, uint8_t ti_max_low)
 *
 * @brief Adapt the DAC (Distributed Auth Control) interval a SoftAP
 *        advertises to its SAE load: wide while many stations join at once
 *        (a power return, a reboot of the AP), narrow while it is quiet - a
 *        station that joins alone then waits less.
 *
 * It starts at the SoftAP's setting (nrc_wifi_set_auth_control_param(): the
 * interval a crowd needs) and judges every
 * NRC_WIFI_AUTH_CONTROL_ADAPT_WINDOW_S: an SAE commit that went unanswered
 * (refused, or the SAE queue full), as many commits in as the SAE queue holds
 * (softap_many_sta_profile.mk SOFTAP_SAE_QUEUE_MAX), or as many stations gone
 * (a mass idle expiry: they come back together) - back to the setting at
 * once; at most a third of that in 2 windows in a row - both ends halved,
 * down to the floor. Narrowed, it checks every
 * NRC_WIFI_AUTH_CONTROL_ADAPT_CHECK_S too: an SAE commit unanswered or half
 * the queue's commits in that span - back to the setting at once, a crowd
 * does not wait out a window behind the narrow interval; at the setting the
 * window alone runs. Each change prints one line. The advertised interval
 * only: the setting (nrc_wifi_get_auth_control_param(), what a fast connect
 * record keeps) stays, a relay's STA keeps its parent's interval and its
 * backoff; nrc_wifi_set_auth_control_param() meanwhile is the new start.
 * The advertised interval is one for every SoftAP vif, as the setting.
 * Call it after the SoftAP's auth control is set, at each start of the
 * SoftAP: it starts again from the setting.
 *
 * Needs the SoftAP's SAE admission (softap_many_sta_profile.mk), its input.
 *
 * @param vif_id : the SoftAP's vif
 * @param enable : true: on (again from the setting); false: off, the setting
 *                 advertised again
 * @param ti_min_low, ti_max_low : the floor (beacon intervals; 0, 0:
 *                 NRC_WIFI_AUTH_CONTROL_ADAPT_LOW_MIN / _MAX), never above
 *                 the setting
 *
 * @return WIFI_SUCCESS; WIFI_INVALID_STATE: auth control off or not set on
 *         this SoftAP; WIFI_FAIL: not in this build, or no heap;
 *         WIFI_INVALID: vif_id not 0 or 1
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_auth_control_adapt(int vif_id, bool enable, uint8_t ti_min_low,
						    uint8_t ti_max_low);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_auth_control_adapt(int vif_id, WIFI_AUTH_CONTROL_ADAPT *st)
 *
 * @brief The adaptation's state (on false: never turned on, or off)
 *
 * @return WIFI_SUCCESS; WIFI_FAIL: not in this build; WIFI_INVALID: st NULL
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_auth_control_adapt(int vif_id, WIFI_AUTH_CONTROL_ADAPT *st);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_auth_current_ti(uint8_t *ti)
 *
 * @brief get current transmission interval(TI) value of DAC
 *
 * @param ti value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_auth_current_ti(uint8_t *ti);



/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_auth_current_ti()
 *
 * @brief set current TI
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_auth_current_ti();


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_reset_auth_current_ti()
 *
 * @brief reset current TI
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_reset_auth_current_ti();


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_auth_bo_cnt(uint8_t *cnt);
 *
 * @brief get auth ctrl backoff count
 *
 * @param ti cnt
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_auth_bo_cnt(uint8_t *cnt);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_auth_bo_cnt(uint8_t cnt)
 *
 * @brief set backoff count
 *
 * @param cnt value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_auth_bo_cnt(uint8_t cnt);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_auth_control_ps(uint32_t threshold_ms)
 *
 * @brief set auth control powersave threshold (ms)
 *
 * @param threshold_ms threshold in ms. (0: disable, other values: enable)
 *        With the deferred delay (INCLUDE_AUTH_CONTROL_DEFER) a delay over
 *        it is slept (STA alone) and 0 waits every delay awake - a STA
 *        alone (no SoftAP) too: set a threshold for it to sleep a long
 *        delay out; without INCLUDE_AUTH_CONTROL_DEFER 0 is no delay at
 *        all. Not kept over a fast connect boot (0 then).
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_auth_control_ps(uint32_t threshold_ms);


/**********************************************
 * @fn uint32_t nrc_wifi_get_auth_control_delay_since(uint32_t since_ms)
 *
 * @brief the auth control delay the STA paid before its first Authentication
 *        frame (the AP's distributed auth control element, the STA's own
 *        NRC_WIFI_AUTH_CONTROL on), if it began at or after since_ms
 *
 * @param since_ms FreeRTOS tick time, ms (xTaskGetTickCount() x portTICK_PERIOD_MS)
 *
 * @return its length, ms; 0: none since then (or auth control not built)
 ***********************************************/
uint32_t nrc_wifi_get_auth_control_delay_since(uint32_t since_ms);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_auth_control_start_auth_rtc(uint64_t *time)
 *
 * @brief get start auth rtc time in auth control
 *
 * @param rtc time
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_auth_control_start_auth_rtc(uint64_t *time);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_auth_control_start_auth_rtc(uint64_t time)
 *
 * @brief set start auth rtc time in auth control
 *
 * @param rtc time in usec
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_auth_control_start_auth_rtc(uint64_t time);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_auth_control_retry_cnt(uint8_t count)
 *
 * @brief set retry count
 *
 * @param count value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_auth_control_retry_cnt(uint8_t count);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_auth_control_retry_cnt(uint8_t *count)
 *
 * @brief get retry count
 *
 * @param count value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_auth_control_retry_cnt(uint8_t *count);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_retry_block_limit(int vif_id, uint8_t limit)
 *
 * @brief When the consecutive failure count(8) reaches retry_block_limit,
 *        the STA is added to a blacklist and further TX retries/queuing for that STA are blocked.
 *        - 0 disables the blocking logic
 *        - Large values delay blacklist reaction
 *        - Only meaningful in SoftAP; ignored in STA mode
 *
 * @param vif_id VIF index
 * @param limit  threshold count (0~255 recommended)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, WIFI_FAIL.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_retry_block_limit(int vif_id, uint8_t limit);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_retry_block_limit(int vif_id, uint8_t *limit)
 *
 * @brief  Get current retry_block_limit (blacklist trigger threshold).
 *
 * @param vif_id VIF index
 * @param limit  out pointer
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, WIFI_FAIL.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_retry_block_limit(int vif_id, uint8_t *limit);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_auth_control_msg_cnt(uint32_t count)
 *
 * @brief set message count
 *
 * @param count value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_auth_control_msg_cnt(uint32_t count);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_auth_control_msg_cnt(uint32_t *count)
 *
 * @brief get retry count
 *
 * @param count value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_auth_control_msg_cnt(uint32_t *count);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_tsf(int vif_id, uint64_t *tsf)
 *
 * @brief get TSF (Timing Synchronization Function)
 *
 * @param vif_id : vif_id
 * @param tsf : TSF value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_tsf(int vif_id, uint64_t *tsf);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_tsf(int vif_id, uint64_t tsf)
 *
 * @brief set TSF (Timing Synchronization Function)
 *
 * @param vif_id : vif_id
 * @param tsf : TSF value
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_tsf(int vif_id, uint64_t tsf);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_bcmc_mcs(int8_t *mcs)
 *
 * @brief get current mcs for bcmc frames
 *
 * @param mcs (10 or [0-7] : enabled, -1 : disabled (follow system setting))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_bcmc_mcs(int8_t *mcs);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_bcmc_mcs(int8_t mcs)
 *
 * @brief set mcs for bcmc frames
 *
 * @param mcs (10 or [0-7] : enable, -1 : disable (follow system setting))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_bcmc_mcs(int8_t mcs);


/**********************************************
 * @fn bool nrc_wifi_get_bcmc_buffering()
 *
 * @brief Get broadcast/multicast buffering status for DTIM period.
 *
 * @param void
 *
 * @return Returns true if bcmc buffering enabled, false otherwise
 ***********************************************/
bool nrc_wifi_get_bcmc_buffering();


/**********************************************
 * @fn void nrc_wifi_set_bcmc_buffering(bool enable)
 *
 * @brief Whether to enable buffering broadcast/multicast packets in DTIM period.
 *
 * @param enable : true(enable), false(disable)
 *
 * @return void
 ***********************************************/
void nrc_wifi_set_bcmc_buffering(bool enable);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_dhcp_mcs(int8_t *mcs)
 *
 * @brief get current mcs for dhcp frames
 *
 * @param mcs (10 or [0-7] : enabled (manual setting), -1 : disabled (system setting))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_dhcp_mcs(int8_t *mcs);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_dhcp_mcs(int8_t mcs)
 *
 * @brief set mcs for dhcp frames
 *
 * @param mcs (10 or [0-7] : enable (manual setting), -1 : disable (system setting))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_dhcp_mcs(int8_t mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_arp_mcs(int8_t *mcs)
 *
 * @brief get current mcs for arp frames
 *
 * @param mcs (10 or [0-7] : fixed MCS, -1 : robust (MCS 10), -2 : rate control)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_arp_mcs(int8_t *mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_arp_mcs(int8_t mcs)
 *
 * @brief set mcs for arp frames
 *
 * @param mcs (10 or [0-7] : fixed MCS, -1 : robust (MCS 10), -2 : rate control)
 *
 * @return If success, then WIFI_SUCCESS. WIFI_INVALID for any other mcs value.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_arp_mcs(int8_t mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_beacon_mcs(int vif_id, int8_t *mcs)
 *
 * @brief get current mcs for beacon frames
 *
 * @param vif_id : vif_id
 *
 * @param mcs (10 or [0-7] : enabled (manual setting), -1 : disabled (system setting))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_beacon_mcs(int vif_id, int8_t *mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_beacon_mcs(int vif_id, int8_t mcs)
 *
 * @brief set mcs for beacon frames
 *
 * @param vif_id : vif_id
 *
 * @param mcs (10 or [0-7] : enable (manual setting), -1 : disable (system setting))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_beacon_mcs(int vif_id, int8_t mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_beacon_bw_1m(int vif_id, bool *enable)
 *
 * @brief get whether beacon frames are sent at 1 MHz on the primary channel
 *        for any beacon MCS (see nrc_wifi_set_beacon_bw_1m())
 *
 * @param vif_id : vif_id
 *
 * @param enable : true if on
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_beacon_bw_1m(int vif_id, bool *enable);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_beacon_bw_1m(int vif_id, bool enable)
 *
 * @brief send beacon frames at 1 MHz on the primary channel (no short GI),
 *        as MCS 10 is, also for a beacon MCS of 0..7, which otherwise goes
 *        at the channel's width. MCS 0 at 1 MHz takes half the airtime of
 *        MCS 10 for ~3 dB less reach.
 *        nrc_wifi_set_beacon_mcs() turns this off, so call this after it.
 *        While on, the beacon MCS is kept over a SoftAP restart (until set
 *        again or a reboot); while off, a restart sets it back to 10.
 *
 * @param vif_id : vif_id
 *
 * @param enable : true to send beacons at 1 MHz (default false)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_beacon_bw_1m(int vif_id, bool enable);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_probe_resp_mcs(int vif_id, int8_t *mcs)
 *
 * @brief get current mcs for probe response frames
 *
 * @param mcs (10 or [0-7] : enabled (manual setting), -1 : disabled (system setting))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_probe_resp_mcs(int8_t *mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_probe_resp_mcs(int vif_id, int8_t mcs)
 *
 * @brief set mcs for probe response frames
 *
 * @param mcs (10 or [0-7] : enable (manual setting), -1 : disable (system setting))
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_probe_resp_mcs(int8_t mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_tx_min_mcs(int8_t *mcs)
 *
 * @brief get current minimum MCS for all TX frames
 *
 * @param mcs ([0-7] : minimum MCS, -1 : disabled)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_tx_min_mcs(int8_t *mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_tx_min_mcs(int8_t mcs)
 *
 * @brief set minimum MCS for all TX frames
 *
 * When set, every frame whose MCS would be lower than this minimum is sent
 * at this minimum instead. MCS 10 counts as the lowest MCS, so it is raised
 * as well. This covers the rates of rate control and its retries, the
 * per-frame MCS settings (nrc_wifi_set_dhcp_mcs() and the like), the robust
 * MCS 10 of management, EAPOL and broadcast frames, and beacons.
 * A frame that the peer cannot receive at this MCS is lost: the range of
 * the link becomes that of this MCS.
 * The setting is common to all interfaces and is disabled (-1) at boot.
 * It is not kept across deep sleep: after a wake-up it is disabled again
 * and has to be set again.
 *
 * @param mcs ([0-7] : minimum MCS, -1 : disable minimum MCS enforcement)
 *
 * @return If success, then WIFI_SUCCESS. WIFI_INVALID for any other mcs value.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_tx_min_mcs(int8_t mcs);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_sta_set_filter_beacon_scan (bool on)
 *
 * @brief Enable or disable filtered beacon scan on current channel.
 *
 *        When enabled, only beacon frames with matching SSID and security
 *        information will be considered for vendor IE parsing.(WIFI_EVT_VENDOR_IE)
 *
 * @param on : true to enable, false to disable
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_sta_set_filter_beacon_scan(int vif_id, bool on);

/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_get_route_expire_time(uint32_t *time)
 *
 * @brief Get the current expiration timeout for Wi-Fi route entries.
 *
 * This function retrieves the configured timeout value (in seconds) used to
 * automatically remove inactive route entries from the routing table.
 *
 * @param[out] time timeout value. A value of 0 indicates that expiration is disabled.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 **********************************************/
tWIFI_STATUS nrc_wifi_get_route_expire_time(uint32_t *time);

/**********************************************
 * @fn  tWIFI_STATUS nrc_wifi_set_route_expire_time(uint32_t value)
 *
 * @brief Set the expiration timeout for Wi-Fi route entries.
 *
 * This function sets the duration (in seconds) after which inactive
 * route entries will be automatically removed from the routing table.
 *
 * Note: The expiration timer is activated only when 4address mode is enabled.
 *       Routing is only supported in SoftAP mode with 4address enabled.(ex Relay)
 *
 * @param value Timeout value in seconds. Set to 0 to disable expiration.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 **********************************************/
tWIFI_STATUS nrc_wifi_set_route_expire_time(uint32_t time);

/**********************************************
 * @fn	bool nrc_wifi_get_relay_time_sync(void)
 *
 * @brief Get the current status of relay time synchronization
 *
 * @param void
 *
 * @return Returns true if relay time synchronization is enabled
 *			 otherwise, returns false
 ***********************************************/
bool nrc_wifi_get_relay_time_sync(void);


/**********************************************
 * @fn void nrc_wifi_set_relay_time_sync(bool enable)
 *
 * @brief Enable or disable relay time synchronization
 *
 * @param enable : true(enable), false(disable)
 *
 * @return void
 ***********************************************/
void nrc_wifi_set_relay_time_sync(bool enable);


/**********************************************
 * @fn  uint16_t nrc_wifi_get_bi_offset(void)
 *
 * @brief Get the current TBTT (Target Beacon Transmission Time) offset value
 *
 * @param void
 *
 * @return Returns the current beacon interval offset in Time Units (TU, 1 TU = 1024 µs)
 ***********************************************/
uint16_t nrc_wifi_get_bi_offset(void);


/**********************************************
 * @fn  void nrc_wifi_set_bi_offset(uint16_t offset)
 *
 * @brief Set the TBTT (Target Beacon Transmission Time) offset value
 *
 * @param offset : Beacon interval offset in Time Units (TU, 1 TU = 1024 µs)
 *
 * @return void
 ***********************************************/
void nrc_wifi_set_bi_offset(uint16_t offset);


/**********************************************
 * @fn int nrc_wifi_get_null_data_mcs(void)
 *
 * @brief Get the MCS (Modulation and Coding Scheme) used for null data frames.
 *
 * This function retrieves the current MCS setting used for transmitting null data.
 *
 * Special values:
 *	 - `-1`: Use robust MCS 10 (Default)
 *	 - `-2`: Use internal rate control
 *	 - `0–7, 10`: Manual MCS setting
 *
 * @return Current Null data MCS value.
 ***********************************************/
 int nrc_wifi_get_null_data_mcs(void);


/**********************************************
 * @fn void nrc_wifi_set_null_data_mcs(int mcs)
 *
 * @brief Set the MCS (Modulation and Coding Scheme) for null data frames.
 *
 * This function configures the MCS to be used when sending null data packets.
 *
 * Special values:
 *	 - `-1`: Use robust MCS 10
 *	 - `-2`: Use internal rate control
 *	 - `0–7, 10`: Manual MCS setting
 *
 * @param mcs The MCS value to set for Null data.
 ***********************************************/
void nrc_wifi_set_null_data_mcs(int mcs);


/**********************************************
 * @fn int nrc_wifi_get_eapol_mcs(void)
 *
 * @brief Get the MCS (Modulation and Coding Scheme) used for eapol data frames.
 *
 * This function retrieves the current MCS setting used for transmitting eapol data.
 *
 * Special values:
 *	 - `-1`: Use robust MCS 10 (Default)
 *	 - `-2`: Use internal rate control
 *	 - `0–7, 10`: Manual MCS setting
 *
 * @return Current Null data MCS value.
 ***********************************************/
int nrc_wifi_get_eapol_mcs(void);


/**********************************************
 * @fn void nrc_wifi_set_eapol_data_mcs(int mcs)
 *
 * @brief Set the MCS (Modulation and Coding Scheme) for eapol data frames.
 *
 * This function configures the MCS to be used when sending null eapol packets.
 *
 * Special values:
 *	 - `-1`: Use robust MCS 10
 *	 - `-2`: Use internal rate control
 *	 - `0–7, 10`: Manual MCS setting
 *
 * @param mcs The MCS value to set for Null data.
 ***********************************************/
void nrc_wifi_set_eapol_data_mcs(int mcs);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_dpp_configurator(int vif_id, int configurator);
 *
 * @brief set DPP configurator
 *
 * @param vif_id : vif_id
 *
 * @param configurator : (0: enrollee, 1: configurator)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_dpp_configurator(int vif_id, int configurator);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_dpp_push_button(int vif_id, int configurator);
 *
 * @brief push button for DPP
 *
 * @param vif_id : vif_id
 *
 * @param configurator : (0: enrollee, 1: configurator)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_dpp_push_button(int vif_id, int configurator);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_add_vendor_ie_from_beacon (int vif_id, uint8_t subcmd, char *vendor_ie)
 *
 * @brief add vendor IE to beacon frame
 *
 * @param vif_id : vif_id
 *
 * @param oui : oui
 *
 * @param subcmd : sub command index
 *
 * @param vendor_ie : VENDOR IE data
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_add_vendor_ie_from_beacon (int vif_id, uint32_t oui, uint8_t subcmd, char *vendor_ie);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_remove_vendor_ie_from_beacon (int vif_id, uint8_t subcmd)
 *
 * @brief remove vendor IE to beacon frame
 *
 * @param vif_id : vif_id
 *
 * @param oui : oui
 *
 * @param subcmd : sub command index
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_remove_vendor_ie_from_beacon (int vif_id, uint32_t oui, uint8_t subcmd);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_best_ch(int pref_bw, int dwell_time, opt_ch_results *ch_info, int *cnt, uint16_t* scan_freq_list, uint8_t scan_freq_num)
 *
 * @brief Retrieve the best channel(s) based on CCA scanning.
 *
 * This function performs a CCA scan internally and selects up to @p cnt
 * channels with the lowest CCA values (i.e., the clearest channels).
 *
 * @param pref_bw
 *   - Preferred bandwidth to filter scan results.
 *   - Accepted values:
 *       - 0 : All bandwidths (1/2/4 MHz). Top-N selected across all.
 *       - 1 : Only 1 MHz channels.
 *       - 2 : Only 2 MHz channels.
 *       - 4 : Only 4 MHz channels.
 *
 * @param dwell_time
 *   - Dwell time (milliseconds) per channel during scan.
 *   - A longer dwell time increases scan accuracy, but also increases
 *     overall API execution time.
 *
 * @param ch_info
 *   - Output array of channel information structures.
 *   - Each element includes:
 *       - freq     : Channel frequency in MHz.
 *       - s1g_ch_idx : Channel index (mapped internally).
 *       - bw       : Bandwidth in MHz (1 / 2 / 4).
 *       - cca      : Raw value (the percentage is obtained by dividing this value by 10, lower value = clearer channel)
 *   - Caller must allocate an array with at least @p *cnt entries.
 *
 * @param cnt
 *   - [in]  Maximum number of channel results to return (capacity of @p ch_info).
 *   - [out] Actual number of channels returned (<= input value).
 *
 * @param scan_freq_list: freq list to scan
 *
 * @param scan_freq_num: num of freq to scan
 *
 * @return
 *   - WIFI_SUCCESS : Successfully scanned and selected channel(s).
 *   - Other error code (tWIFI_STATUS) if scan failed or parameters invalid.
 *
 * @note
 *   - If @p pref_bw is 0, results include all bandwidths and the top
 *     channels are selected globally by CCA value.
 *   - If no valid channel is found, @p *cnt is set to 0 and
 *     @p ch_info contents are cleared.
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_best_ch(int pref_bw, int dwell_time, OPT_CH_RESULTS *ch_info, int *cnt, uint16_t* scan_freq_list, uint8_t scan_freq_num);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_start_chmgr(uint8_t profile, const char *cc, int pref_bw, int dwell_ms, uint16_t *picked_ch, uint8_t *picked_bw)
 *
 * @brief Arm the FW channel manager (DCS) and get its boot pick
 *
 * @param profile: channel manager profile (0(conservative) 1(normal) 2(aggressive))
 *
 * @param cc: country code
 *
 * @param pref_bw: preferred bandwidth (1/2/4 MHz; 0: 1 MHz, or - only when cc is NULL or empty - the
 *                 current candidate channels when the channel manager is running or the SoftAP is
 *                 up with a candidate list)
 *
 * @param dwell_ms: boot-sweep dwell per candidate (ms)
 *
 * @param picked_ch: [out] picked S1G channel (freq x10)
 *
 * @param picked_bw: [out] picked bandwidth (bw_t)
 *
 * @return WIFI_SUCCESS on arm, WIFI_FAIL otherwise
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_start_chmgr(uint8_t profile, const char *cc, int pref_bw, int dwell_ms, uint16_t *picked_ch, uint8_t *picked_bw);


/**********************************************
 * @fn bool nrc_wifi_softap_get_ssid_match_probing(void)
 *
 * @brief Get current SSID Match Probing configuration for SoftAP.
 *
 * This API returns whether SSID Match Probing is enabled.
 * When enabled, the SoftAP will NOT respond to probe requests
 * whose SSID field is a wildcard.
 *
 * Note:
 *    The SoftAP start sets this from its hidden-SSID setting
 *    (ignore_broadcast_ssid); see nrc_wifi_softap_set_ssid_match_probing().
 *
 * @return true if SSID Match Probing is enabled, false otherwise.
 **********************************************/
bool nrc_wifi_softap_get_ssid_match_probing(void);


/**********************************************
 * @fn void nrc_wifi_softap_set_ssid_match_probing(bool enable)
 *
 * @brief Configure SSID Match Probing behavior for SoftAP.
 *
 * @param enable :
 *        - false : SoftAP responds normally to probe requests,
 *                  including wildcard SSID probe requests.
 *        - true  : SoftAP will NOT respond to probe requests
 *                  whose SSID is wildcard.
 *
 * Note:
 *    This setting must be applied after the SoftAP has started: the SoftAP
 *    start sets the probing type from its hidden-SSID setting
 *    (ignore_broadcast_ssid), which replaces a value set before.
 *
 * @return void
 **********************************************/
void nrc_wifi_softap_set_ssid_match_probing(bool enable);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_loc_1m_prim_ch(uint8_t *loc);
 *
 * @brief Get current location of 1MHz primary channel for 2MBW or 4MBW SoftAP
 *
 * @param loc: location (0 or 1 for 2MBW SoftAP, 0, 1, 2, or 3 for 4MBW SoftAP)
*
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 **********************************************/
tWIFI_STATUS nrc_wifi_softap_get_loc_1m_prim_ch(uint8_t *loc);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_loc_1m_prim_ch(uint8_t loc)
 *
 * @brief Configure location of 1MHz primary channel for 2MBW or 4MBW SoftAP
 *
 * @param loc: location (0 or 1 for 2MBW SoftAP, 0, 1, 2, or 3 for 4MBW SoftAP)
 *
 * Note:
 *	  This setting must be applied before starting the SoftAP.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 **********************************************/
tWIFI_STATUS nrc_wifi_softap_set_loc_1m_prim_ch(uint8_t loc);


/* Probe response policy of the SoftAP probe response offload */
typedef enum {
	NRC_PRESP_MODE_LEGACY = 0,	/* default: behaviour before this API */
	NRC_PRESP_MODE_ALWAYS = 1,	/* root / small network: answer at once */
	NRC_PRESP_MODE_PROB   = 2,	/* spread: directed at once, broadcast with p(t) */
	NRC_PRESP_MODE_DIRECTED = 3,	/* directed at once, no broadcast reply */
} nrc_presp_mode_t;

typedef struct {
	uint8_t		mode;		/* nrc_presp_mode_t */
	uint8_t		k;		/* target responders per broadcast probe */
	uint16_t	n;		/* responders in range, 0 = unknown -> p = 1 */
	uint8_t		growth;		/* p multiplier per unanswered round (>= 1) */
	uint8_t		t_full;		/* tries >= t_full -> p = 1 (0 = rule off) */
	uint8_t		rate_cap;	/* broadcast replies per second (0 = no cap) */
	uint8_t		ssid_filter;	/* 1 = no reply to a probe naming another SSID */
} nrc_presp_policy_t;

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_presp_policy(int vif_id, const nrc_presp_policy_t *policy)
 *
 * @brief Set how the SoftAP probe response offload answers probe requests,
 *        to spread replies when many APs hear the same active scan.
 *
 * Decision per received probe request (modes ALWAYS / PROB):
 *   1. SSID filter (ssid_filter = 1): a probe that names another SSID is
 *      not answered. A wildcard SSID is: with the tries IE (EID 221, len 5,
 *      OUI, type, tries: nrc_wifi_scan_set_tries_ie()) at p(tries), without
 *      it (an older build, another vendor's scanner) as tries 0. Hidden-SSID settings
 *      (ignore_broadcast_ssid) still apply first.
 *   2. Directed (addr1 or addr3 == our BSSID): always answered, at once,
 *      from a dedicated buffer.
 *   3. Broadcast: answered with p(t) after a uniform delay U(0, D_r),
 *      D_r = dwell/2 - 20 ms = 130 / 105 / 80 ms at 1 / 2 / 4 MHz.
 *      Skipped while the previous broadcast reply is still pending, and
 *      limited to rate_cap replies per second.
 *   ALWAYS answers broadcast probes at once with p = 1 (SSID filter and
 *   rate_cap still apply). DIRECTED answers directed probes only: a
 *   SoftAP that should not draw the scanners of a broadcast (a tree node
 *   without a path to its root). LEGACY keeps the behaviour before this API and
 *   is the default: until a policy other than it is set, the offload runs
 *   exactly as before (no state, no timer, no second buffer).
 *
 * Parameters (suggested values):
 *   mode      : NRC_PRESP_MODE_ALWAYS (root / small network) |
 *               NRC_PRESP_MODE_PROB (spread). A root uses ALWAYS once its
 *               nodes spread (WSIO: presp_always, AT+WPRESP=1).
 *   k         : target number of responders. Default 5. Keep k x 8 ms <= D_r/2
 *               so k 8 ms frames fit in the reply window D_r
 *               (1 MHz: D_r 130 ms -> k <= 8).
 *   n         : number of nodes that can answer (tree nodes + 1).
 *               0 = unknown -> p = 1. A tree application (e.g. WSIO) derives
 *               it from the root tree table and carries it hop by hop.
 *   growth    : factor p is multiplied by per round. Default 4
 *               (n=200, k=5: 2.5% -> 10% -> 40% -> 100%).
 *   t_full    : p = 1 at tries >= t_full. Default 3. This is the rescue bound
 *               for sparse areas; do not exceed 3 even in dense networks
 *               (avoids a 100% reply storm).
 *   rate_cap  : replies per second per responder. Default 5 (root 20).
 *   ssid_filter: 1 recommended (no reply to other SSIDs / foreign scanners).
 *   p(t) = min(1, k/n * growth^t), t = consecutive rounds without a reply
 *   (the tries byte of the probe, 0 when the IE is absent).
 *
 * @param vif_id: Network interface index (the SoftAP interface). Only
 *                range-checked: the policy is one for the whole device.
 *
 * @param policy: policy to apply. PROB requires k >= 1, growth >= 1,
 *                t_full <= 15.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise WIFI_INVALID (bad vif_id,
 *         policy NULL or refused, no memory for the policy state).
 **********************************************/
tWIFI_STATUS nrc_wifi_softap_set_presp_policy(int vif_id, const nrc_presp_policy_t *policy);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_presp_policy(int vif_id, nrc_presp_policy_t *policy)
 *
 * @brief Get the probe response policy (see nrc_wifi_softap_set_presp_policy).
 *
 * @param vif_id: Network interface index
 *
 * @param policy: current policy
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 **********************************************/
tWIFI_STATUS nrc_wifi_softap_get_presp_policy(int vif_id, nrc_presp_policy_t *policy);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_bw_4m_2m_prim_loc(int8_t *loc)
 *
 * @brief Get "4M op as 2M primary, forbid 1M" location (AP/STA common)
 *
 * @param loc: -1 (off), 0 (lower 2M), 1 (upper 2M)
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 **********************************************/
tWIFI_STATUS nrc_wifi_get_bw_4m_2m_prim_loc(int8_t *loc);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_set_bw_4m_2m_prim_loc(int8_t loc)
 *
 * @brief Configure a 4MHz BW node to operate with a 2MHz primary and forbid all
 *        1MHz BW frames (AP/STA common). On an AP this also advertises 2M primary
 *        (S1G Op IE B0=0/B1-4=3/B7=1); on a STA it enables 1M suppression while the
 *        STA is associated to a 4/2 AP (prim 2M from the AP IE).
 *
 * @param loc: -1 (off, default), 0 (lower 2M), 1 (upper 2M)
 *
 * Note:
 *	  AP: apply before starting the SoftAP. STA: apply before connecting.
 *
 * @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
 **********************************************/
tWIFI_STATUS nrc_wifi_set_bw_4m_2m_prim_loc(int8_t loc);


/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_get_tpc(int vif_id, bool *enable)
 *
 * @brief Retrieve TPC(TX Power Control) settings
 *
 * @param vif_id: Network interface index
 *
 * @param enable: Pointer to a variable to store the TPC enable setting.
 *
 * @return WIFI_SUCCESS, or WIFI_INVALID for a bad vif_id or enable NULL.
 ***********************************************/
tWIFI_STATUS nrc_wifi_get_tpc(int vif_id, bool *enable);


/**********************************************
* @fn tWIFI_STATUS nrc_wifi_set_tpc(int vif_id, bool enable)
*
* @brief Configure TPC(TX Power Control) settings.
*
* @param enable:  TPC enable / disable (0|1)
*
* @return If success, then WIFI_SUCCESS. Otherwise, error code(tWIFI_STATUS) is returned.
***********************************************/
tWIFI_STATUS nrc_wifi_set_tpc(int vif_id, bool enable);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_relay_backtrack_set_enable(bool enable)
 *
 * @brief Enable or disable relay backtrack feature.
 *        When enabled, if a relay reconnects to its parent AP on a different
 *        channel after beacon loss, it will temporarily switch back to the old
 *        channel and transmit CSA beacons to notify downstream STAs/relays
 *        of the channel change before switching to the new channel.
 *        This feature is only effective in relay mode (AP+STA concurrent).
 *
 *        Recommended usage with nrc_wifi_set_scan_dwell_time():
 *        Set scan dwell time >= beacon interval (e.g. 2100ms for BI=2s)
 *        so that when the scan passes through the old channel, at least
 *        one beacon is transmitted to keep downstream nodes connected
 *        during the reconnect scan phase.
 *
 * @param enable: true to enable, false to disable (default: disabled)
 *
 * @return WIFI_SUCCESS on success, WIFI_FAIL otherwise.
 **********************************************/
tWIFI_STATUS nrc_wifi_relay_backtrack_set_enable(bool enable);

/**********************************************
 * @fn bool nrc_wifi_relay_backtrack_get_enable(void)
 *
 * @brief Check if relay backtrack feature is enabled.
 *
 * @return true if enabled, false otherwise.
 **********************************************/
bool nrc_wifi_relay_backtrack_get_enable(void);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_relay_backtrack_set_beacon_count(uint8_t count)
 *
 * @brief Set the number of CSA beacons to transmit on the old channel
 *        before switching to the new channel. A larger count gives
 *        downstream STAs more time to receive the CSA but increases
 *        the time the relay is absent from the parent AP channel.
 *
 * @param count: Number of CSA beacons (1~20, default: 5)
 *
 * @return WIFI_SUCCESS on success, WIFI_FAIL otherwise.
 **********************************************/
tWIFI_STATUS nrc_wifi_relay_backtrack_set_beacon_count(uint8_t count);

/**********************************************
 * @fn uint8_t nrc_wifi_relay_backtrack_get_beacon_count(void)
 *
 * @brief Get the configured number of CSA beacons for relay backtrack.
 *
 * @return CSA beacon count.
 **********************************************/
uint8_t nrc_wifi_relay_backtrack_get_beacon_count(void);

/* Optional application hook, called after SDK socket retention with the
 * number of saved sockets, or a negative error. The default is a no-op. */
void nrc_wifi_socket_retention_saved(int sessions);
/*
 * SDK API additions of the v1.3 port (generic: any build has them). Names
 * that v1.3 already has keep v1.3's signature: nrc_wifi_get_recovered_by_fast_connect
 * takes the vif, nrc_wifi_set/get_route_expire_time is the route lifetime.
 */

/**********************************************
 * @fn bool nrc_wifi_is_local_mac(const uint8_t *addr)
 *
 * @brief Check whether a MAC address is one of this device's own interface
 *        addresses (any vif).
 *
 * @param addr: MAC address, 6 bytes
 *
 * @return true if addr is the address of one of our vifs, otherwise false.
 *         Always false in a build without lwIP and without WSIO.
 ***********************************************/
bool nrc_wifi_is_local_mac(const uint8_t *addr);

/**********************************************
 * @fn int nrc_wifi_get_ap_vif_id(void)
 *
 * @brief Get the index of the network interface running as SoftAP
 *
 * @return vif_id of the SoftAP interface, -1 if there is none.
 ***********************************************/
int nrc_wifi_get_ap_vif_id(void);

/**********************************************
 * @fn int nrc_wifi_get_sta_vif_id(void)
 *
 * @brief Get the index of the network interface running as station
 *
 * @return vif_id of the station interface, -1 if there is none.
 ***********************************************/
int nrc_wifi_get_sta_vif_id(void);

/**********************************************
 * @fn  bool nrc_wifi_get_recovered_by_fast_connect_vif(int vif_id)
 *
 * @brief Alias of nrc_wifi_get_recovered_by_fast_connect(vif_id), which on
 *        this SDK takes the vif too (there is no void variant); the WSIO
 *        services call it by this name.
 *
 * @return true if the vif's current link is the one fast connect restored at
 *         boot; false if it never was, or the restored STA link was lost since
 *         (see nrc_wifi_get_fast_connect_lost()).
 ***********************************************/
bool nrc_wifi_get_recovered_by_fast_connect_vif(int vif_id);

/**********************************************
 * @fn  bool nrc_wifi_get_fast_connect_lost(int vif_id, uint8_t *bssid)
 *
 * @brief Whether this boot restored the vif's STA link by fast connect and
 *        that link has been lost since (deauth, disassoc, beacon loss,
 *        disconnect) - typically before the application came up to see it.
 *        The vif is then no longer "recovered by fast connect": a connect
 *        after the loss is a normal one.
 *        A restored network (fast connect boot or deep sleep wake) scans the
 *        link's channel only: the application's scan list is not restored.
 *        After the loss the application sets its list again
 *        (nrc_wifi_set_scan_freq()), or an AP that moved channel meanwhile
 *        is not found.
 *
 * @param vif_id : vif_id
 * @param bssid : if not NULL, receives the BSSID the link was restored to (6 bytes)
 *
 * @return If lost, then true. Otherwise (never restored, still up, or a build
 *         without fast connect), false is returned.
 ***********************************************/
bool nrc_wifi_get_fast_connect_lost(int vif_id, uint8_t *bssid);

/**********************************************
 * @fn  bool nrc_wifi_get_fast_connect_channel(int vif_id, uint16_t *nons1g_freq, uint8_t *bw_mhz)
 *
 * @brief The channel of the STA link this boot restored by fast connect (the
 *        record's), whether the link is still up or lost since
 *        (nrc_wifi_get_fast_connect_lost()): where the parent was, the first
 *        channel worth a rejoin's scan.
 *
 * @param vif_id : the STA vif
 * @param nons1g_freq : out, non-S1G frequency (as nrc_wifi_set_scan_freq_nons1g())
 * @param bw_mhz : out, bandwidth in MHz (1, 2, 4); may be NULL
 *
 * @return true if this boot restored the vif and the record had a channel.
 ***********************************************/
bool nrc_wifi_get_fast_connect_channel(int vif_id, uint16_t *nons1g_freq, uint8_t *bw_mhz);

/** nrc_wifi_set_route_timeout(): routes are kept until a path change. Same
 *  value as nrc_wifi_set_route_expire_time()'s "disabled". */
#define NRC_WIFI_ROUTE_TIMEOUT_NEVER	0

/**
 * @fn void nrc_wifi_set_route_timeout(uint32_t sec)
 *
 * @brief Lifetime of a learned 4-address (WDS) route, in seconds, or
 *        NRC_WIFI_ROUTE_TIMEOUT_NEVER. Alias of
 *        nrc_wifi_set_route_expire_time().
 *
 * A route to a MAC behind an associated STA is refreshed by uplink frames from
 * that MAC and by nothing else, so the right value depends on how often the
 * application expects its stations to speak. The route time stamps are
 * absolute, so a shorter value applies to the routes already learned at once.
 *
 * @param sec lifetime in seconds, 0 = never expire
 */
void nrc_wifi_set_route_timeout(uint32_t sec);

/**
 * @fn uint32_t nrc_wifi_get_route_timeout(void)
 * @brief Current 4-address route lifetime in seconds, 0 if routes never expire
 *        (nrc_wifi_get_route_expire_time()).
 */
uint32_t nrc_wifi_get_route_timeout(void);

/* The last deauthentication or disassociation the STA's AP sent it. */
typedef struct {
	uint8_t bssid[6];	/* the AP (the frame's BSSID) */
	uint16_t reason;	/* reason code of the frame */
	uint32_t age_ms;	/* received this long ago */
	uint32_t seq;		/* such frames received on the vif since boot (1..) */
} WIFI_DEAUTH_RX;

/**********************************************
 * @fn  bool nrc_wifi_get_last_deauth_rx(int vif_id, WIFI_DEAUTH_RX *info)
 *
 * @brief the last deauthentication or disassociation frame the AP the vif
 *        was associated to sent it. WIFI_EVT_DISCONNECT carries only the
 *        peer address, the same for a drop by the AP, a beacon loss and a
 *        disconnect of our own; read this from the event callback (it is
 *        recorded before the event is raised) and compare the address, age
 *        and seq to tell them apart.
 *
 * @param vif_id : vif_id
 * @param info : out
 *
 * @return true if the vif has received one since boot, otherwise false.
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 ***********************************************/
bool nrc_wifi_get_last_deauth_rx(int vif_id, WIFI_DEAUTH_RX *info);

/**********************************************
 * @fn  bool nrc_wifi_get_csa_hint(int vif_id, uint16_t *nons1g_freq, uint8_t *bw_mhz)
 *
 * @brief the channel the BSS the STA was joining (or had its BSSID set to)
 *        announced a channel switch to while the STA was not associated. Such
 *        a STA does not move with the announcement (an associated one does,
 *        and raises WIFI_EVT_CHANNEL_SWITCH; a relay whose SoftAP holds
 *        children moves with them); its next scans can take this channel.
 *        Lasts from the announcement to a few minutes past its count,
 *        cleared by a CSA move the application is told of
 *        (WIFI_EVT_CHANNEL_SWITCH).
 *        Always false in a build without the STA channel switch hook
 *        (CONFIG_STA_CSA_SUPPORT = n or CONFIG_S1G_HOOK = n).
 *
 * @param vif_id : the STA vif
 * @param nons1g_freq : out, non-S1G frequency (as nrc_wifi_set_scan_freq_nons1g())
 * @param bw_mhz : out, bandwidth in MHz (0: not known); may be NULL
 *
 * @return true if there is one.
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 ***********************************************/
bool nrc_wifi_get_csa_hint(int vif_id, uint16_t *nons1g_freq, uint8_t *bw_mhz);

/**********************************************
 * Run-time switches of behaviours v1.3 did not have. Each is off by
 * default (the code path is v1.3's) and on while the application turns it
 * on here or Smart Connection runs (start_smart_connection() to
 * stop_smart_connection()); Smart Connection's stop does not turn off what
 * the application turned on. Not saved.
 *
 * nrc_wifi_set_ch_switch_events(on)
 *   WIFI_EVT_CHANNEL_SWITCH: an associated STA vif followed its AP's
 *   channel switch announcement.
 *
 * nrc_wifi_sta_set_boot_listen(on)
 *   With nrc_wifi_sta_set_filter_beacon_scan() on, a STA that has never
 *   associated (no SSID of its own) hears the vendor IEs of every SSID;
 *   off: none until it has an SSID to compare with (v1.3).
 *
 * nrc_wifi_sta_set_csa_hint(on)
 *   A STA vif that is not associated does not move with a channel switch
 *   announcement of the BSS it has its BSSID set to (unless a relay's
 *   SoftAP holds children); it notes the channel for nrc_wifi_get_csa_hint().
 *   Off: the radio moves as v1.3, no hint. No effect in a build without the STA
 *   channel switch hook (CONFIG_STA_CSA_SUPPORT = n or CONFIG_S1G_HOOK = n).
 *
 * nrc_wifi_set_auth_control_defer(on)
 *   The auth control delay of a STA's join is the supplicant's timer, a
 *   relay's STA included (its SoftAP keeps running). Off: the LMAC holds
 *   the delay and a STA next to a SoftAP has none (v1.3).
 *
 * @return WIFI_SUCCESS
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 ***********************************************/
tWIFI_STATUS nrc_wifi_set_ch_switch_events(bool on);
tWIFI_STATUS nrc_wifi_sta_set_boot_listen(bool on);
tWIFI_STATUS nrc_wifi_sta_set_csa_hint(bool on);
tWIFI_STATUS nrc_wifi_set_auth_control_defer(bool on);

/**********************************************
 * @fn  bool nrc_wifi_csa_pending(int vif_id)
 *
 * @brief the STA vif is associated and its BSS announced a channel switch
 *        whose count has not run out: the STA (and a relay's SoftAP with it)
 *        moves at the count's end. False once moved, for a SoftAP vif, a STA
 *        not associated, or without INCLUDE_STA_CSA_SUPPORT.
 *
 * @param vif_id : the STA vif
 *
 * @return true while the countdown runs.
 * Not in the AP-only and 2 MB libraries (v1.3's feature set): a call there fails
 * at the link on its name (see the note at the top of this file).
 ***********************************************/
bool nrc_wifi_csa_pending(int vif_id);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_set_group_rekey_period(int vif_id, uint32_t sec)
 *
 * @brief The running SoftAP's group key (GTK) rekey period: the next rekey
 *        round sec from now, then one every sec. 0: 86400 s, the period a
 *        SoftAP starts with (CCMP). The setting lasts until the SoftAP
 *        stops; a SoftAP (re)start, a reboot included, starts with 86400 s
 *        again.
 *
 * @param vif_id : the SoftAP vif
 * @param sec : 60 .. 0x7fffffff, or 0
 *
 * @return WIFI_SUCCESS, WIFI_INVALID (sec out of range) or WIFI_FAIL (no
 *         SoftAP with WPA running on vif_id)
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_set_group_rekey_period(int vif_id, uint32_t sec);

/**********************************************
 * @fn tWIFI_STATUS nrc_wifi_softap_get_group_rekey_period(int vif_id, uint32_t *sec)
 *
 * @brief The running SoftAP's group key (GTK) rekey period, s.
 *
 * @param vif_id : the SoftAP vif
 * @param sec : the period
 *
 * @return WIFI_SUCCESS or WIFI_FAIL (no SoftAP with WPA running on vif_id)
 ***********************************************/
tWIFI_STATUS nrc_wifi_softap_get_group_rekey_period(int vif_id, uint32_t *sec);

#if defined(WSIO_TEST_CMDS) && WSIO_TEST_CMDS
/* Test builds only (make WSIO_TEST_CMDS=1), a bench's GTK rekey tools:
 * nrc_wifi_test_softap_rekey_gtk() starts a group rekey round of the
 * SoftAP now (the next one wpa_group_rekey later); _sta_diag() writes one
 * line on a station: hostapd's flags and key state machines, the driver's
 * PS state, buffered units and last data RX. WIFI_SUCCESS or WIFI_FAIL. */
tWIFI_STATUS nrc_wifi_test_softap_rekey_gtk(int vif_id);
tWIFI_STATUS nrc_wifi_test_softap_sta_diag(int vif_id, const uint8_t *mac, char *buf, size_t len);
#endif

#ifdef __cplusplus
}
#endif

#endif /* __NRC_API_WIFI_H__ */
