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

/*
 * SoftAP role: TPC gives SNR feedback to the associated STAs.
 * A UDP receiver counts the packets the STA role sends to NRC_REMOTE_ADDRESS:NRC_REMOTE_PORT.
 */

#define AP_VIF 0
#define RX_BUF_SIZE 1500

static volatile uint32_t rx_packets;
static volatile uint32_t rx_bytes;

static void udp_rx_task(void *arg)
{
	WIFI_CONFIG *param = (WIFI_CONFIG *)arg;
	static uint8_t buf[RX_BUF_SIZE];
	struct sockaddr_in addr;
	int sock;

	sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (sock < 0) {
		nrc_usr_print("[TPC] Failed to create UDP socket\n");
		vTaskDelete(NULL);
		return;
	}

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(param->remote_port);
	if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		nrc_usr_print("[TPC] Failed to bind UDP port %d\n", param->remote_port);
		close(sock);
		vTaskDelete(NULL);
		return;
	}

	nrc_usr_print("[TPC] UDP receiver on port %d\n", param->remote_port);
	while (1) {
		int len = recvfrom(sock, buf, sizeof(buf), 0, NULL, NULL);

		if (len > 0) {
			rx_packets++;
			rx_bytes += len;
		}
	}
}

nrc_err_t tpc_run_softap(WIFI_CONFIG *param)
{
	uint32_t last_packets = 0;

	param->device_mode = WIFI_MODE_AP;
	if (param->channel == 0 && TPC_SOFTAP_CHANNEL != 0)
		param->channel = TPC_SOFTAP_CHANNEL;
	nrc_usr_print("[TPC] SoftAP channel %d%s\n", (int)param->channel,
		param->channel ? "" : " (ACS)");
	memset(param->static_ip, 0, sizeof(param->static_ip));
	strncpy((char *)param->static_ip, TPC_SOFTAP_IP, sizeof(param->static_ip) - 1);
	/* The DHCP server hands out this gateway (router option), so it must be the SoftAP itself */
	memset(param->gateway, 0, sizeof(param->gateway));
	strncpy((char *)param->gateway, TPC_SOFTAP_IP, sizeof(param->gateway) - 1);

	/*
	 * A relay STA sends 4-address frames for the devices behind its bridge (the relay's
	 * own bridge and leaf STAs). The upstream SoftAP must accept them ("set 4addr on",
	 * as in sample_multi_roles). The driver default is off; TPC_SOFTAP_4ADDR or
	 * NVS "tpc_4addr" selects it here.
	 */
	{
		bool from_nvs = false;
		uint8_t use_4addr = tpc_nvs_get_u8(NVS_TPC_4ADDR, 1, TPC_SOFTAP_4ADDR, &from_nvs);

		nrc_wifi_set_use_4address(use_4addr ? true : false);
		nrc_usr_print("[TPC] 4addr=%s (%s)\n", use_4addr ? "on" : "off",
			from_nvs ? "nvs " NVS_TPC_4ADDR : "build");
	}

	while (wifi_init(param) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] wifi_init failed, retrying\n");
		_delay_ms(1000);
	}

	/* nrc_wifi_set_tpc() runs in wifi_start_softap(), before nrc_wifi_softap_start() */
	if (wifi_start_softap(param) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to start SoftAP\n");
		return NRC_FAIL;
	}

	if (nrc_wifi_softap_set_ip(AP_VIF, (char *)param->static_ip, (char *)param->netmask,
			(char *)param->gateway) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to set SoftAP IP\n");
		return NRC_FAIL;
	}

	/*
	 * The STA role gets its IP from this SoftAP, so the DHCP server always runs.
	 * dhcp_server can be 0 when a previous app left NVS "dhcps_on_wlan" set to 0.
	 */
	if (param->dhcp_server != 1) {
		nrc_usr_print("[TPC] dhcp_server=%d in config (NVS dhcps_on_wlan?), starting DHCP server anyway\n",
			param->dhcp_server);
	}
	if (nrc_wifi_softap_start_dhcp_server(AP_VIF) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to start DHCP server (wifi_state:%d)\n", nrc_wifi_get_state(AP_VIF));
		return NRC_FAIL;
	}
	nrc_usr_print("[TPC] DHCP server started on vif%d\n", AP_VIF);

	nrc_usr_print("[TPC] SoftAP %s started, IP %s\n", param->ssid, param->static_ip);
	xTaskCreate(udp_rx_task, "tpc_udp_rx", 2048, (void *)param, 5, NULL);

	nrc_usr_print("[TPC] iperf server: iperf -s -u (STA: iperf -c %s -u -b %s -t %d)\n",
		param->static_ip, TPC_IPERF_BANDWIDTH, TPC_IPERF_TIME);
	tpc_report_ap(AP_VIF, "started");
	tpc_run_cli("set tpc show");

	while (1) {
		if (tpc_report_wait()) {
			char tag[48];
			uint32_t packets = rx_packets;

			snprintf(tag, sizeof(tag), "rx=%u (+%u) bytes=%u", (unsigned)packets,
				(unsigned)(packets - last_packets), (unsigned)rx_bytes);
			last_packets = packets;
			tpc_report_ap(AP_VIF, tag);
			tpc_run_cli("set tpc show");
		}
	}

	return NRC_SUCCESS;
}
