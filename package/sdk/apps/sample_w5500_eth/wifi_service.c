#include "nrc_sdk.h"
#include "nrc_lwip.h"
#include "wifi_config_setup.h"
#include "wifi_connect_common.h"
#include "wifi_config.h"
#include "nrc_eth_if.h"

extern struct netif br_netif;

static uint16_t auto_channel;

uint16_t ap_auto_channel(void)
{
	return auto_channel;
}

/**
 * @brief the channel of an AP set to "Auto" (channel 0)
 *
 * The least busy channel of the bandwidth set (0 = of any bandwidth). If the
 * scan fails, the country's first channel of that bandwidth: the AP starts.
 */
static void pick_channel(WIFI_CONFIG* param)
{
	OPT_CH_RESULTS best = { 0 };
	const CHANNEL_MAPPING_TABLE* table;
	int n = 1;
	int index, j;

	if (nrc_wifi_softap_get_best_ch((int)param->bw, 100, &best, &n, param->scan_freq_list,
			param->scan_freq_num) == WIFI_SUCCESS && n > 0 && best.s1g_freq != 0) {
		nrc_usr_print("[%s] least busy: freq=%u bw=%u cca=%u\n", __func__, best.s1g_freq, best.bw, best.cca);
		param->channel = best.s1g_freq;
		param->bw = best.bw;
		return;
	}

	index = (int)system_get_cc_index((const char*)param->country);
	table = index < COUNTRY_CODE_MAX ? get_channel_mapping_tables(index) : NULL;
	for (j = 0; table && table[j].s1g_freq != 0; j++) {
		int bw = 1 << table[j].chan_spacing;

		if (table[j].chan_spacing > BW_4M || (param->bw != 0 && bw != param->bw))
			continue;
		nrc_usr_print("[%s] no scan result, first channel: freq=%u bw=%d\n", __func__, table[j].s1g_freq, bw);
		param->channel = table[j].s1g_freq;
		param->bw = bw;
		return;
	}
}

nrc_err_t start_softap(WIFI_CONFIG* param)
{
	/* "Auto" stays the setting: the channel taken is for this run only */
	uint16_t channel = param->channel;
	uint8_t bw = param->bw;
	bool pick = param->channel == 0 && !param->ap_chmgr;
	tWIFI_STATUS status;

	/* set initial wifi configuration */
	param->scan_period = 0;
	while(1) {
		if (wifi_init(param) == WIFI_SUCCESS) {
			nrc_usr_print ("\033[31m [%s] wifi_init Success !! \033[39m\n", __func__);
			break;
		} else {
			nrc_usr_print ("\033[31m [%s] wifi_init Failed !! \033[39m\n", __func__);
			_delay_ms(1000);
		}
	}
	nrc_usr_print ("\033[31m [%s] calling wifi_start_softap \033[39m\n", __func__);
	if (pick)
		pick_channel(param);
	status = wifi_start_softap(param);
	if (pick) {
		auto_channel = param->channel;
		param->channel = channel;
		param->bw = bw;
	}
	if (status != WIFI_SUCCESS) {
		nrc_usr_print ("[%s] ASSERT! Fail to start softap\n", __func__);
		return NRC_FAIL;
	}

	return NRC_SUCCESS;
}

nrc_err_t connect_to_ap(WIFI_CONFIG* param)
{
	int i = 0;
	int count = 0;
	int dhcp_server = 0;

	count = 10;
	dhcp_server = param->dhcp_server;

	if (wifi_init(param)!= WIFI_SUCCESS) {
		nrc_usr_print ("[%s] ASSERT! Fail for init\n", __func__);
		return NRC_FAIL;
	}

	netif_set_default(nrc_netif[0]);

	/* Try to connect */
	if (wifi_connect(param)!= WIFI_SUCCESS) {
		nrc_usr_print ("[%s] Fail for Wi-Fi connection (results:%d)\n", __func__);
		return NRC_FAIL;
	}

	if (param->network_mode == WIFI_NETWORK_MODE_BRIDGE) {
		/* ignore wifi state for bridge mode */
		netif_set_default(&br_netif);
		return WIFI_SUCCESS;
	}

	/* check if IP is ready */
	if (nrc_wait_for_ip(0, param->dhcp_timeout) == NRC_FAIL) {
		return NRC_FAIL;
	}

//	nrc_usr_print("[%s] setting wifi interface to promiscuous mode...\n",__func__);
//	system_api_set_promiscuous_mode(true);
	return NRC_SUCCESS;
}
