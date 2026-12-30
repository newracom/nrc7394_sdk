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

#include "nrc_sdk.h"
#include "wifi_config_setup.h"
#include "wifi_connect_common.h"

#define CHMGR_POLL_MS    5000 /* how often the channel is read */
#define CHMGR_CONFIRM_MS 1000 /* a new channel is read again after this */

/* The radio's channel; false while a scan uses the radio */
static bool _get_channel(uint16_t *freq, uint8_t *bw)
{
	if (nrc_wifi_scan_running())
		return false;

	return nrc_wifi_get_channel_freq(0, freq) == WIFI_SUCCESS &&
		nrc_wifi_get_channel_bandwidth(0, bw) == WIFI_SUCCESS;
}

/******************************************************************************
 * FunctionName : chmgr_monitor_task
 * Description  : print the AP channel when the channel manager switches it
 * Parameters   : WIFI_CONFIG
 * Returns      : none
 *******************************************************************************/
static void chmgr_monitor_task(void *pvParameters)
{
	uint16_t cur_freq = 0, freq, freq2;
	uint8_t cur_bw = 0, bw, bw2;

	while (1) {
		if (_get_channel(&freq, &bw) && (freq != cur_freq || bw != cur_bw)) {
			/* The manager measures other channels for a short time: a new
			 * channel counts only when it is read again a moment later. */
			_delay_ms(CHMGR_CONFIRM_MS);
			if (_get_channel(&freq2, &bw2) && freq2 == freq && bw2 == bw) {
				if (cur_freq)
					nrc_usr_print("[CHMGR] channel switched: %u.%u MHz %uM -> %u.%u MHz %uM\n",
						cur_freq / 10, cur_freq % 10, cur_bw, freq / 10, freq % 10, bw);
				else
					nrc_usr_print("[CHMGR] AP channel: %u.%u MHz %uM\n",
						freq / 10, freq % 10, bw);
				cur_freq = freq;
				cur_bw = bw;
			}
		}
		_delay_ms(CHMGR_POLL_MS);
	}
}

/******************************************************************************
 * FunctionName : run_sample_softap_chmgr
 * Description  : SoftAP on the channel the channel manager picks
 * Parameters   : WIFI_CONFIG
 * Returns      : 0 or -1 (0: success, -1: fail)
 *******************************************************************************/
nrc_err_t run_sample_softap_chmgr(WIFI_CONFIG *param)
{
	/* set initial wifi configuration */
	while (1) {
		if (wifi_init(param) == WIFI_SUCCESS) {
			nrc_usr_print("[%s] wifi_init Success !!\n", __func__);
			break;
		} else {
			nrc_usr_print("[%s] wifi_init Failed !!\n", __func__);
			_delay_ms(1000);
		}
	}

	/* the channel manager starts here (WIFI_AP_CHMGR in wifi_user_config.h) */
	if (wifi_start_softap(param) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] ASSERT! Fail to start softap\n", __func__);
		return NRC_FAIL;
	}

	if (nrc_wifi_softap_set_ip(0, (char *)&param->static_ip, (char *)&param->netmask,
			(char *)&param->gateway) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail set AP's IP\n", __func__);
		return NRC_FAIL;
	}

	if (param->dhcp_server == 1) {
		nrc_usr_print("[%s] Trying to start DHCP Server\n", __func__);
		if (nrc_wifi_softap_start_dhcp_server(0) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to start dhcp server\n", __func__);
			return NRC_FAIL;
		}
	}

	xTaskCreate(chmgr_monitor_task, "chmgr_monitor_task", 1024, (void *)param, 5, NULL);

	return NRC_SUCCESS;
}

/******************************************************************************
 * FunctionName : user_init
 * Description  : Start Code for User Application, Initialize User function
 * Parameters   : none
 * Returns      : none
 *******************************************************************************/
WIFI_CONFIG wifi_config;
WIFI_CONFIG *param = &wifi_config;

void user_init(void)
{
	nrc_uart_console_enable(true);

	memset(param, 0x0, WIFI_CONFIG_SIZE);

	nrc_wifi_set_config(param);
	run_sample_softap_chmgr(param);
}
