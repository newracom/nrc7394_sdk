/*
 * MIT License
 *
 * Copyright (c) 2026 Newracom, Inc.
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

#ifndef __SAMPLE_TPC_H__
#define __SAMPLE_TPC_H__

#include "nrc_sdk.h"
#include "wifi_config_setup.h"
#include "wifi_connect_common.h"
/* Pulls in wifi_user_config.h so that its TPC_* overrides apply below */
#include "wifi_config.h"

/*
 * Role of this device
 *   0: STA     - TPC controls this device's TX power (power control side)
 *   1: SoftAP  - TPC gives SNR feedback to associated STAs (feedback side)
 *   2: Relay   - STA vif (upstream) and AP vif (downstream) in one device.
 *                nrc_wifi_set_tpc() is not per vif on a relay: enabling it enables both.
 */
#define TPC_ROLE_STA		0
#define TPC_ROLE_SOFTAP		1
#define TPC_ROLE_RELAY		2

#ifndef TPC_ROLE
#define TPC_ROLE TPC_ROLE_STA
#endif

/* NVS key (u8) that overrides TPC_ROLE at boot: "nvs set_u8 tpc_role <0-2>" */
#define NVS_TPC_ROLE "tpc_role"

/*
 * SoftAP role: accept 4-address frames ("set 4addr on"). Needed when a relay connects.
 * The NVS key "tpc_4addr" overrides it at boot: "nvs set_u8 tpc_4addr <0|1>".
 * A relay turns 4-address on by itself when it creates the bridge.
 */
#ifndef TPC_SOFTAP_4ADDR
#define TPC_SOFTAP_4ADDR 1
#endif
#define NVS_TPC_4ADDR "tpc_4addr"

/* NVS key (u8) that overrides TX_POWER_CONTROL at boot: "nvs set_u8 tpc_on <0|1>" */
#define NVS_TPC_ON "tpc_on"

/* NVS key (u32) that overrides TPC_REPORT_INTERVAL_MS at boot: "nvs set_u32 tpc_report_ms <ms>" */
#define NVS_TPC_REPORT_MS "tpc_report_ms"

/* SoftAP role: own IP */
#ifndef TPC_SOFTAP_IP
#define TPC_SOFTAP_IP "192.168.200.1"
#endif

/*
 * SoftAP role: channel (S1G frequency in 0.1 MHz units, 9085 = 908.5 MHz) when
 * NVS "wifi_channel" / NRC_WIFI_CHANNEL leave it 0. 0: ACS. Applied by the SoftAP
 * role only, so a STA image (or a role picked with NVS) is never locked to it.
 */
#ifndef TPC_SOFTAP_CHANNEL
#define TPC_SOFTAP_CHANNEL 0
#endif

/*
 * Test mode (STA role only, ignored by other roles)
 *   0: Active. Send UDP periodically and report TPC state periodically.
 *   1: NON-TIM deep sleep. Send a burst on every wake, then nrc_ps_deep_sleep().
 *   2: TIM deep sleep. Send a burst on every wake, then nrc_ps_wifi_tim_deep_sleep().
 */
#ifndef TPC_TEST_MODE
#define TPC_TEST_MODE 0
#endif

/* UDP payload size in bytes (STA role), at least 2 (ends with CR LF) */
#ifndef TPC_PAYLOAD_SIZE
#define TPC_PAYLOAD_SIZE 100
#endif
#if (TPC_PAYLOAD_SIZE < 2)
#error "TPC_PAYLOAD_SIZE must be at least 2"
#endif

/* Gap between UDP packets in ms (STA role) */
#ifndef TPC_SEND_INTERVAL_MS
#define TPC_SEND_INTERVAL_MS 100
#endif

/*
 * Packets to send (STA role).
 *   Mode 0: a short check (one line per packet), then the STA idles for a manual iperf run.
 *           0 means send forever.
 *   Mode 1/2: packets per wake.
 */
#ifndef TPC_SEND_COUNT
#if (TPC_TEST_MODE == 0)
#define TPC_SEND_COUNT 10
#else
#define TPC_SEND_COUNT 1
#endif
#endif

/*
 * iperf command printed when the STA is ready (mode 0) and by the SoftAP.
 * Default: uplink UDP at 4 Mbit/s for 120 s.
 */
#ifndef TPC_IPERF_BANDWIDTH
#define TPC_IPERF_BANDWIDTH "4M"
#endif

#ifndef TPC_IPERF_TIME
#define TPC_IPERF_TIME 120
#endif

/*
 * Period of the TPC state report ("set tpc show" / "set tpc stats") in ms, 0: off.
 * STA mode 0: also while idle after "iperf test ready". Not used in STA power save modes.
 * The NVS key "tpc_report_ms" overrides it; the value in use is tpc_report_ms.
 */
#ifndef TPC_REPORT_INTERVAL_MS
#define TPC_REPORT_INTERVAL_MS 5000
#endif

/*
 * 1: the report also runs "set tpc show" (and "set tpc stats" for a STA vif).
 * Set 0 while measuring current: UART output keeps the device awake longer.
 */
#ifndef TPC_REPORT_CLI
#define TPC_REPORT_CLI 1
#endif

/* TPC debug level applied on cold boot (0: leave unchanged, 1..6: "set tpc debug on <level>") */
#ifndef TPC_DEBUG_LEVEL
#define TPC_DEBUG_LEVEL 0
#endif

/*
 * API order check (STA role only).
 *   0: nrc_wifi_set_tpc() runs in wifi_init(), before connect (correct order).
 *   1: wifi_init() runs with TPC off, then nrc_wifi_set_tpc() runs after connect.
 */
#ifndef TPC_SET_AFTER_CONNECT
#define TPC_SET_AFTER_CONNECT 0
#endif

/*
 * Relay AP (downstream) settings. The relay STA (upstream) uses STR_SSID,
 * NRC_WIFI_SECURE and NRC_WIFI_PASSWORD. Channel and bandwidth follow the upstream AP.
 * Build the leaf STA image with STR_SSID / NRC_WIFI_SECURE / NRC_WIFI_PASSWORD set to these.
 */
#ifndef TPC_RELAY_SSID
#define TPC_RELAY_SSID "halow_tpc_relay"
#endif

#ifndef TPC_RELAY_SECURE
#define TPC_RELAY_SECURE NRC_WIFI_SECURE
#endif

#ifndef TPC_RELAY_PASSWORD
#define TPC_RELAY_PASSWORD NRC_WIFI_PASSWORD
#endif

/* Catch invalid combinations at build time. A role set from NVS is checked at boot instead */
#if (TPC_ROLE != TPC_ROLE_STA) && (TPC_TEST_MODE != 0)
#error "TPC_TEST_MODE 1/2 (power save) is supported on the STA role only"
#endif

#if (TPC_ROLE != TPC_ROLE_STA) && (TPC_SET_AFTER_CONNECT != 0)
#error "TPC_SET_AFTER_CONNECT is supported on the STA role only"
#endif

/* Common helpers (sample_tpc.c) */
void tpc_run_cli(const char *cmd);
void tpc_report_sta(int vif, const char *tag);
void tpc_report_ap(int vif, const char *tag);
void tpc_wait_ip(int vif);
uint8_t tpc_nvs_get_u8(const char *key, uint8_t max, uint8_t def, bool *from_nvs);
uint32_t tpc_nvs_get_u32(const char *key, uint32_t def, bool *from_nvs);

/* Report period in ms (TPC_REPORT_INTERVAL_MS or NVS tpc_report_ms), 0: off */
extern uint32_t tpc_report_ms;

/* Sleep one report period (1 s when reports are off); true when a report is due */
bool tpc_report_wait(void);

/* Role entry points */
nrc_err_t tpc_run_sta(WIFI_CONFIG *param, uint8_t boot);
nrc_err_t tpc_run_softap(WIFI_CONFIG *param);
nrc_err_t tpc_run_relay(WIFI_CONFIG *param);

#endif /* __SAMPLE_TPC_H__ */
