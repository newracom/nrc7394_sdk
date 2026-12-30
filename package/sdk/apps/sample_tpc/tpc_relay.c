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
#include "nrc_lwip.h"
#include "netif/bridgeif.h"

/*
 * Relay role: the STA vif connects upstream (power control side) and the AP vif
 * serves leaf STAs (feedback side). Both vifs are bridged, as in sample_wifi_relay.
 * Traffic comes from the leaf STA (sample_tpc STA role built with STR_SSID = TPC_RELAY_SSID).
 */

#define AP_VIF 0
#define STA_VIF 1

extern struct netif br_netif;

/* A port already in the bridge is not added twice (bridgeif_add_port()) */
static bool relay_bridge_add_port(int vif)
{
	err_t ret;

	if (!br_netif.state) {
		nrc_usr_print("[TPC] Bridge is not initialized\n");
		return false;
	}

	if (!nrc_netif[vif]) {
		nrc_usr_print("[TPC] nrc_netif[%d] is not initialized\n", vif);
		return false;
	}

	ret = bridgeif_add_port(&br_netif, nrc_netif[vif]);
	if (ret != ERR_OK) {
		nrc_usr_print("[TPC] Failed to add nrc_netif[%d] to bridge: %d\n", vif, ret);
		return false;
	}
	return true;
}

static nrc_err_t relay_connect_upstream(WIFI_CONFIG *param)
{
	if (nrc_wifi_get_recovered_by_fast_connect(STA_VIF)) {
		return NRC_SUCCESS;
	}

	/* nrc_wifi_set_tpc(STA_VIF) runs here, before connect */
	if (wifi_init_with_vif(STA_VIF, param) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] wifi_init_with_vif(%d) failed\n", STA_VIF);
		return NRC_FAIL;
	}

	if (wifi_connect_with_vif(STA_VIF, param) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to connect to %s\n", param->ssid);
		return NRC_FAIL;
	}
	return NRC_SUCCESS;
}

/* Same sequence as relay_start_softap() in sample_wifi_relay */
static nrc_err_t relay_start_softap(WIFI_CONFIG *param)
{
	if (nrc_wifi_get_recovered_by_fast_connect(AP_VIF)) {
		return NRC_SUCCESS;
	}

	nrc_usr_print("[TPC] Starting relay AP (SSID:%s, S1G_CH:%d, BW:%d)\n",
		(char *)param->ssid, (int)param->channel, (int)param->bw);

	if (nrc_wifi_add_network(AP_VIF) < 0) {
		return NRC_FAIL;
	}

	if (nrc_wifi_softap_set_conf(AP_VIF, (char *)param->ssid, (int)param->channel, (int)param->bw,
			(int)param->security_mode, (char *)param->password, (int)param->sae_pwe) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to set relay AP config\n");
		return NRC_FAIL;
	}

	if (param->bss_max_idle > 0) {
		nrc_wifi_softap_set_bss_max_idle(AP_VIF, param->bss_max_idle, param->bss_retry_cnt);
	}

	if (nrc_wifi_set_rate_control(AP_VIF, (bool)param->rc) != WIFI_SUCCESS ||
		nrc_wifi_set_mcs(param->mcs) != WIFI_SUCCESS ||
		nrc_wifi_set_cca_threshold(AP_VIF, param->cca_thres) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to set relay AP rate/CCA\n");
		return NRC_FAIL;
	}

	/* On a relay TPC is not per vif: this enables both the AP and the STA vif */
	if (nrc_wifi_set_tpc(AP_VIF, param->tpc) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to set TPC on relay AP\n");
		return NRC_FAIL;
	}

	if (nrc_wifi_softap_set_ignore_broadcast_ssid(AP_VIF, param->ignore_broadcast_ssid) != WIFI_SUCCESS ||
		nrc_wifi_softap_set_max_num_sta(AP_VIF, param->max_num_sta) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to set relay AP options\n");
		return NRC_FAIL;
	}

	if (nrc_wifi_softap_start(AP_VIF) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to start relay AP\n");
		return NRC_FAIL;
	}
	return NRC_SUCCESS;
}

static void relay_report(const char *tag)
{
	tpc_report_sta(STA_VIF, tag);
	tpc_report_ap(AP_VIF, tag);
	tpc_run_cli("set tpc show");
	tpc_run_cli("set tpc stats");
}

nrc_err_t tpc_run_relay(WIFI_CONFIG *param)
{
	/* Relay AP config: a copy of the relay STA config with its own SSID and security */
	static WIFI_CONFIG ap_param;
	uint16_t freq = 0;
	uint8_t bw = 0;

	param->network_mode = WIFI_NETWORK_MODE_BRIDGE;

	if (!netif_is_up(&br_netif) && !setup_wifi_bridge_interface()) {
		nrc_usr_print("[TPC] Bridge interface bring up failed\n");
		return NRC_FAIL;
	}

	while (relay_connect_upstream(param) != NRC_SUCCESS) {
		_delay_ms(1000);
	}

	/* The STA vif joins the bridge on association; add the AP vif here */
	if (!relay_bridge_add_port(AP_VIF))
		return NRC_FAIL;

	if (nrc_wifi_get_channel_freq(STA_VIF, &freq) != WIFI_SUCCESS) {
		nrc_usr_print("[TPC] Failed to get upstream channel\n");
		return NRC_FAIL;
	}
	nrc_wifi_get_channel_bandwidth(STA_VIF, &bw);

	memcpy(&ap_param, param, sizeof(ap_param));
	memset(ap_param.ssid, 0, sizeof(ap_param.ssid));
	strncpy((char *)ap_param.ssid, TPC_RELAY_SSID, sizeof(ap_param.ssid) - 1);
	ap_param.security_mode = TPC_RELAY_SECURE;
	memset(ap_param.password, 0, sizeof(ap_param.password));
	strncpy((char *)ap_param.password, TPC_RELAY_PASSWORD, sizeof(ap_param.password) - 1);
	ap_param.channel = freq;
	ap_param.bw = bw;

	if (relay_start_softap(&ap_param) != NRC_SUCCESS) {
		return NRC_FAIL;
	}

	while (nrc_wifi_get_state(STA_VIF) != WIFI_STATE_CONNECTED) {
		_delay_ms(1000);
	}

	if (param->ip_mode == WIFI_STATIC_IP) {
		ip4_addr_t ip, mask, gw;

		ip4addr_aton((char *)param->static_ip, &ip);
		ip4addr_aton((char *)param->netmask, &mask);
		ip4addr_aton((char *)param->gateway, &gw);
		netif_set_addr(&br_netif, &ip, &mask, &gw);
	}

	tpc_run_cli("set tpc stats on");
	relay_report("started");

	while (1) {
		if (tpc_report_wait()) {
			relay_report("periodic");
		}
	}

	return NRC_SUCCESS;
}
