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

#include "sample_tpc.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"

/* STA role: TPC controls this device's TX power */

#define STA_VIF 0

static void sta_report(const char *tag)
{
	tpc_report_sta(STA_VIF, tag);
	tpc_run_cli("set tpc show");
	tpc_run_cli("set tpc stats");
}

static void prepare_test_data(uint8_t *data, size_t length)
{
	char c = 'A';

	for (int i = 0; i < length - 2; i++, c++) {
		if (c > 'Z') {
			c = 'A';
		}
		data[i] = c;
	}
	data[length - 2] = '\r';
	data[length - 1] = '\n';
}

static bool ready_ip_address(void)
{
	return (nrc_addr_get_state(STA_VIF) == NET_ADDR_SET &&
		nrc_wifi_get_state(STA_VIF) == WIFI_STATE_CONNECTED);
}

static void wifi_start(WIFI_CONFIG *param, uint8_t boot)
{
	uint8_t tpc = param->tpc;

#if TPC_SET_AFTER_CONNECT
	param->tpc = 0;
#endif

	while (wifi_init(param) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] wifi_init failed, retrying\n");
		_delay_ms(100);
	}

	while (wifi_connect(param) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to connect to %s, retrying\n", param->ssid);
		_delay_ms(1000);
	}

	tpc_wait_ip(STA_VIF);

#if TPC_SET_AFTER_CONNECT
	param->tpc = tpc;
	/* After a deep sleep wake the connection is restored, so only the cold boot calls this */
	if (boot == NRC_WAKEUP_REASON_COLDBOOT) {
		nrc_usr_print("[TPC] nrc_wifi_set_tpc(%d, %d) after connect\n", STA_VIF, tpc);
		if (nrc_wifi_set_tpc(STA_VIF, tpc) != WIFI_SUCCESS) {
			nrc_usr_print("[TPC] nrc_wifi_set_tpc failed\n");
		}
	}
#else
	(void)tpc;
	(void)boot;
#endif
}

static int udp_open(WIFI_CONFIG *param, struct sockaddr_in *addr)
{
	int sock = socket(AF_INET, SOCK_DGRAM, 0);

	if (sock < 0) {
		nrc_usr_print("[TPC] Failed to create UDP socket\n");
		return -1;
	}

	memset(addr, 0, sizeof(*addr));
	addr->sin_family = AF_INET;
	addr->sin_port = htons(param->remote_port);
	addr->sin_addr.s_addr = inet_addr((char *)param->remote_addr);
	return sock;
}

/* Send count packets (0: forever). Mode 0 reports TPC state every tpc_report_ms. */
static void udp_send_burst(WIFI_CONFIG *param, uint32_t count)
{
	static uint8_t data[TPC_PAYLOAD_SIZE];
	struct sockaddr_in addr;
	uint32_t sent = 0;
	uint32_t failed = 0;
	uint32_t i = 0;
	uint32_t last_report = 0;
	int sock;

	sock = udp_open(param, &addr);
	if (sock < 0) {
		return;
	}

	prepare_test_data(data, sizeof(data));
	nrc_usr_print("[TPC] Sending %d bytes to %s:%d every %d ms (count:%d)\n",
		(int)sizeof(data), param->remote_addr, param->remote_port,
		TPC_SEND_INTERVAL_MS, (int)count);

	last_report = sys_now();
	while (count == 0 || i < count) {
		if (!ready_ip_address()) {
			nrc_usr_print("[TPC] Disconnected, waiting for reconnection\n");
			tpc_wait_ip(STA_VIF);
		}

		bool ok = sendto(sock, data, sizeof(data), 0, (struct sockaddr *)&addr, sizeof(addr)) > 0;

		if (ok) {
			sent++;
		} else {
			failed++;
		}
		i++;

#if (TPC_TEST_MODE == 0)
		/* Short check before the iperf run: one line per packet */
		if (count > 0) {
			nrc_usr_print("[TPC] UDP %u/%u to %s:%d %s\n", (unsigned)i, (unsigned)count,
				param->remote_addr, param->remote_port, ok ? "sent" : "send failed");
		}
#endif

#if (TPC_TEST_MODE == 0)
		if (tpc_report_ms > 0 && sys_now() - last_report >= tpc_report_ms) {
			char tag[32];

			snprintf(tag, sizeof(tag), "sent=%u failed=%u", (unsigned)sent, (unsigned)failed);
			sta_report(tag);
			last_report = sys_now();
		}
#endif
		if (TPC_SEND_INTERVAL_MS > 0) {
			_delay_ms(TPC_SEND_INTERVAL_MS);
		}
	}

	close(sock);
	nrc_usr_print("[TPC] Burst done: sent=%u failed=%u\n", (unsigned)sent, (unsigned)failed);
}

#if (TPC_TEST_MODE != 0)
static void enter_deep_sleep(WIFI_CONFIG *param)
{
	nrc_ps_set_wakeup_source(WAKEUP_SOURCE_RTC);

	/* GPIO setup for the NRC7394 EVK. Adjust to the target board to avoid leakage in sleep */
	nrc_ps_set_gpio_direction(0xFFF7FDC7);
	nrc_ps_set_gpio_out(0x0);
	nrc_ps_set_gpio_pullup(0x0);

	while (1) {
		nrc_err_t ret;

#if (TPC_TEST_MODE == 1)
		nrc_usr_print("[TPC] NON-TIM deep sleep %d ms\n", param->ps_sleep);
		ret = nrc_ps_deep_sleep(param->ps_sleep);
#else
		nrc_usr_print("[TPC] TIM deep sleep idle %d ms, sleep %d ms\n", param->ps_idle, param->ps_sleep);
		ret = nrc_ps_wifi_tim_deep_sleep(param->ps_idle, param->ps_sleep);
#endif
		/* Sleep starts after ps_idle; calling again before that asserts in FW (as sample_ps_udp) */
		if (ret == NRC_SUCCESS) {
			break;
		}
		nrc_usr_print("[TPC] Failed to enter sleep (wifi_state:%d ip_state:%d)\n",
			nrc_wifi_get_state(STA_VIF), nrc_addr_get_state(STA_VIF));
		tpc_wait_ip(STA_VIF);
		_delay_ms(100);
	}
}
#endif

#if (TPC_TEST_MODE == 0)
/* The short UDP check is done; the STA stays connected and idle for a manual iperf run */
static void print_iperf_ready(WIFI_CONFIG *param)
{
	char *ip = NULL;

	nrc_wifi_get_ip_address(STA_VIF, &ip);
	nrc_usr_print("[TPC] ===== iperf test ready =====\n");
	nrc_usr_print("[TPC] STA %s -> server %s, TPC %s\n", ip ? ip : "?", param->remote_addr,
		param->tpc ? "ON" : "OFF");
	nrc_usr_print("[TPC] server: iperf -s -u\n");
	nrc_usr_print("[TPC] STA   : iperf -c %s -u -b %s -t %d\n", param->remote_addr,
		TPC_IPERF_BANDWIDTH, TPC_IPERF_TIME);
	nrc_usr_print("[TPC] before: set tpc show / set tpc stats, after: set tpc stats\n");
}
#endif

nrc_err_t tpc_run_sta(WIFI_CONFIG *param, uint8_t boot)
{
	wifi_start(param, boot);
	tpc_run_cli("set tpc stats on");
	sta_report(boot == NRC_WAKEUP_REASON_COLDBOOT ? "connected" : "woke");

#if (TPC_TEST_MODE == 0)
	udp_send_burst(param, TPC_SEND_COUNT);
	sta_report("done");
	print_iperf_ready(param);
	/* Idle for the manual iperf run; "nvs set_u32 tpc_report_ms 0" keeps the UART quiet */
	while (1) {
		if (tpc_report_wait()) {
			sta_report("periodic");
		}
	}
#else
	udp_send_burst(param, TPC_SEND_COUNT > 0 ? TPC_SEND_COUNT : 1);
	sta_report("before sleep");
	enter_deep_sleep(param);
#endif

	return NRC_SUCCESS;
}
