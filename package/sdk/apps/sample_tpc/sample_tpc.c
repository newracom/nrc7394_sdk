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
#include "util_cmd.h"
#include "nvs.h"
#include "sample_tpc_version.h"

static const char *role_name(uint8_t role)
{
	switch (role) {
	case TPC_ROLE_STA:
		return "STA";
	case TPC_ROLE_SOFTAP:
		return "SoftAP";
	case TPC_ROLE_RELAY:
		return "Relay";
	default:
		return "Unknown";
	}
}

/* NVS u8 value of key if it is in 0..max, otherwise def (the build value) */
uint8_t tpc_nvs_get_u8(const char *key, uint8_t max, uint8_t def, bool *from_nvs)
{
	nvs_handle_t handle;
	uint8_t value = def;

	*from_nvs = false;
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &handle) != NVS_OK) {
		return def;
	}

	if (nvs_get_u8(handle, key, &value) == NVS_OK) {
		if (value <= max) {
			*from_nvs = true;
		} else {
			nrc_usr_print("[TPC] Invalid NVS %s=%d, using build value %d\n", key, value, def);
			value = def;
		}
	} else {
		value = def;
	}
	nvs_close(handle);
	return value;
}

/* NVS u32 value of key, otherwise def (the build value) */
uint32_t tpc_nvs_get_u32(const char *key, uint32_t def, bool *from_nvs)
{
	nvs_handle_t handle;
	uint32_t value = def;

	*from_nvs = false;
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &handle) != NVS_OK) {
		return def;
	}

	if (nvs_get_u32(handle, key, &value) == NVS_OK) {
		*from_nvs = true;
	} else {
		value = def;
	}
	nvs_close(handle);
	return value;
}

uint32_t tpc_report_ms = TPC_REPORT_INTERVAL_MS;

bool tpc_report_wait(void)
{
	_delay_ms(tpc_report_ms > 0 ? tpc_report_ms : 1000);
	return tpc_report_ms > 0;
}

/* TPC_ROLE from the build, overridden by the NVS key "tpc_role" if it holds a valid role */
static uint8_t load_role(bool *from_nvs)
{
	return tpc_nvs_get_u8(NVS_TPC_ROLE, TPC_ROLE_RELAY, TPC_ROLE, from_nvs);
}

void tpc_run_cli(const char *cmd)
{
#if TPC_REPORT_CLI
	char buf[64];

	/* The CLI parser tokenizes in place, so pass a writable copy */
	strncpy(buf, cmd, sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = '\0';
	nrc_usr_print("[TPC] > %s\n", cmd);
	util_cmd_run_command(buf);
#endif
}

/* STA vif: TPC controls this vif's TX power. cfg_txpwr is the configured
 * power, not the one TPC applies ("set tpc show" / "set tpc stats"). */
void tpc_report_sta(int vif, const char *tag)
{
	bool tpc = false;
	uint8_t txpwr = 0;
	uint8_t tx_mcs = 0;
	uint8_t rx_mcs = 0;
	uint8_t snr = 0;
	int8_t rssi = 0;

	nrc_wifi_get_tpc(vif, &tpc);
	nrc_wifi_get_tx_power(vif, &txpwr);
	nrc_wifi_get_mcs_info(vif, &tx_mcs, &rx_mcs);
	nrc_wifi_get_rssi(vif, &rssi);
	nrc_wifi_get_snr(vif, &snr);

	nrc_usr_print("[TPC] STA(vif%d) %s: tpc=%d cfg_txpwr=%d tx_mcs=%d rx_mcs=%d rssi=%d snr=%d\n",
		vif, tag, tpc, txpwr, tx_mcs, rx_mcs, rssi, snr);
}

/* AP vif: TPC gives feedback to the associated STAs */
void tpc_report_ap(int vif, const char *tag)
{
	static STA_LIST list;
	bool tpc = false;
	uint8_t txpwr = 0;

	nrc_wifi_get_tpc(vif, &tpc);
	nrc_wifi_get_tx_power(vif, &txpwr);

	memset(&list, 0, sizeof(list));
	if (nrc_wifi_softap_get_sta_list(vif, &list, sizeof(list)) != WIFI_SUCCESS) {
		list.total_num = 0;
	}

	nrc_usr_print("[TPC] AP(vif%d) %s: tpc=%d cfg_txpwr=%d sta=%d 4addr=%d\n",
		vif, tag, tpc, txpwr, list.total_num, nrc_wifi_get_use_4address());
	for (int i = 0; i < list.total_num && i < MAX_STA_CONN_NUM; i++) {
		STA_INFO *sta = &list.sta[i];

		nrc_usr_print("[TPC]   aid=%d %02x:%02x:%02x:%02x:%02x:%02x rssi=%d snr=%d tx_mcs=%d rx_mcs=%d\n",
			sta->aid, sta->addr[0], sta->addr[1], sta->addr[2],
			sta->addr[3], sta->addr[4], sta->addr[5],
			sta->rssi, sta->snr, sta->tx_mcs, sta->rx_mcs);
	}
}

void tpc_wait_ip(int vif)
{
	int retry = 0;

	nrc_usr_print("[TPC] Waiting for IP address (vif%d)\n", vif);
	while (!(nrc_addr_get_state(vif) == NET_ADDR_SET &&
			nrc_wifi_get_state(vif) == WIFI_STATE_CONNECTED)) {
		if (++retry > 4000) {
			nrc_usr_print("[TPC] Not ready (wifi_state:%d ip_state:%d), retrying\n",
				nrc_wifi_get_state(vif), nrc_addr_get_state(vif));
			retry = 0;
		}
		_delay_ms(10);
	}
	nrc_usr_print("[TPC] IP is ready (vif%d)\n", vif);
}

/******************************************************************************
 * FunctionName : run_sample_tpc
 * Description  : TX Power Control test application (STA / SoftAP / Relay)
 * Parameters   : WIFI_CONFIG
 * Returns      : 0 or -1 (0: success, -1: fail)
 *******************************************************************************/
nrc_err_t run_sample_tpc(WIFI_CONFIG *param)
{
	uint8_t boot = NRC_WAKEUP_REASON_COLDBOOT;
	bool role_from_nvs = false;
	bool tpc_from_nvs = false;
	uint8_t role = load_role(&role_from_nvs);

	bool report_from_nvs = false;

	/* TX_POWER_CONTROL from the build, overridden by the NVS key "tpc_on" */
	param->tpc = tpc_nvs_get_u8(NVS_TPC_ON, 1, param->tpc, &tpc_from_nvs);
	/* TPC_REPORT_INTERVAL_MS from the build, overridden by the NVS key "tpc_report_ms" */
	tpc_report_ms = tpc_nvs_get_u32(NVS_TPC_REPORT_MS, TPC_REPORT_INTERVAL_MS, &report_from_nvs);

	nrc_ps_wakeup_reason(&boot);

	if (boot == NRC_WAKEUP_REASON_COLDBOOT) {
		nrc_usr_print("[TPC] %s v%d.%d.%d role=%s (%s)\n", SAMPLE_TPC_APP_NAME,
			SAMPLE_TPC_MAJOR, SAMPLE_TPC_MINOR, SAMPLE_TPC_PATCH, role_name(role),
			role_from_nvs ? "nvs " NVS_TPC_ROLE : "build");
		nrc_usr_print("[TPC] report every %u ms (%s)%s\n", (unsigned)tpc_report_ms,
			report_from_nvs ? "nvs " NVS_TPC_REPORT_MS : "build", tpc_report_ms ? "" : ", off");
		if (role != TPC_ROLE_STA && (TPC_TEST_MODE != 0 || TPC_SET_AFTER_CONNECT != 0)) {
			nrc_usr_print("[TPC] TPC_TEST_MODE / TPC_SET_AFTER_CONNECT are STA only, ignored\n");
		}
		nrc_usr_print("[TPC] tpc=%d (%s) mode=%d set_after_connect=%d payload=%d interval=%d ms count=%d\n",
			param->tpc, tpc_from_nvs ? "nvs " NVS_TPC_ON : "build", TPC_TEST_MODE, TPC_SET_AFTER_CONNECT, TPC_PAYLOAD_SIZE,
			TPC_SEND_INTERVAL_MS, TPC_SEND_COUNT);
#if (TPC_DEBUG_LEVEL > 0)
		{
			char cmd[32];

			snprintf(cmd, sizeof(cmd), "set tpc debug on %d", TPC_DEBUG_LEVEL);
			nrc_usr_print("[TPC] > %s\n", cmd);
			util_cmd_run_command(cmd);
		}
#endif
	} else {
		nrc_usr_print("[TPC] Wake up (reason:%d)\n", boot);
	}

	switch (role) {
	case TPC_ROLE_SOFTAP:
		return tpc_run_softap(param);
	case TPC_ROLE_RELAY:
		return tpc_run_relay(param);
	default:
		return tpc_run_sta(param, boot);
	}
}

/******************************************************************************
 * FunctionName : user_init
 * Description  : Start Code for User Application, Initialize User function
 * Parameters   : none
 * Returns      : none
 *******************************************************************************/
WIFI_CONFIG wifi_config;
WIFI_CONFIG* param = &wifi_config;

void user_init(void)
{
	nrc_uart_console_enable(true);

	memset(param, 0x0, WIFI_CONFIG_SIZE);

	nrc_wifi_set_config(param);
	run_sample_tpc(param);
}
