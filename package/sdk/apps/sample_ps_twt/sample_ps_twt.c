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

/* TWT STA sample: set up TWT, then wake, send one UDP message and sleep again */

#include "nrc_sdk.h"
#include "wifi_config_setup.h"
#include "wifi_connect_common.h"
#include "lwip/sockets.h"

#define TWT_WAKE_INTERVAL_US	4194304	/* TWT wake interval (about 4.2 s) */
#define TWT_SP_US		65280	/* SP: up to 65280 us (256 us unit) */
#define TWT_PS_IDLE_MS		30	/* sleep after this idle time in an SP; keep it below the SP */
#define TWT_APP_WAKE_MS		10000	/* app wake without TWT, or TIM app timer; nonTIM TWT wakes every SP */
#define TWT_PS_NONTIM		0	/* 1: wake every SP; 0: TIM: DL or first SP after TWT_APP_WAKE_MS */
#define TWT_IP_WAIT_MS		10000	/* wait for the link and IP, then connect again */
#define TWT_IP_WAIT_SP		3	/* DHCP DL comes only in SPs: wait this many wake intervals too */
#define TWT_LINK_GONE_MS	1000	/* not connected this long after a wake: connect again */
#define TWT_CONNECT_RETRY	3	/* connect tries before a sleep and a new try */
#define TWT_RETRY_SLEEP_MS	5000	/* sleep without the link when no AP answers */
#define TWT_REQ_BACKOFF_MAX	32	/* without an agreement, ask again at most every this many wakes */
#define TWT_AGREE_WAIT_MS	2000	/* stay awake this long for the AP to agree, then sleep without TWT */

static bool _ip_ready(void)
{
	return nrc_addr_get_state(0) == NET_ADDR_SET && nrc_wifi_get_state(0) == WIFI_STATE_CONNECTED;
}

static bool _link_down(void)
{
	tWIFI_STATE_ID s = nrc_wifi_get_state(0);

	return s == WIFI_STATE_INIT || s == WIFI_STATE_DISCONNECTED;
}

static bool _wait_ip(uint32_t ms)
{
	uint32_t t, down = 0;

	for (t = 0; t < ms; t += 10) {
		if (_ip_ready()) {
			return true;
		}
		/* the link is gone (e.g. no AP): do not wait the full time */
		down = _link_down() ? down + 10 : 0;
		if (down >= TWT_LINK_GONE_MS) {
			return false;
		}
		_delay_ms(10);
	}
	return false;
}

static uint32_t _ip_wait_ms(void)
{
	nrc_twt_status_t st = {0};
	uint32_t ms = 0;

	if (nrc_ps_twt_get_status(&st) == NRC_SUCCESS && st.active) {
		ms = (uint32_t)(st.wake_interval_us / 1000) * TWT_IP_WAIT_SP;
	}
	return ms > TWT_IP_WAIT_MS ? ms : TWT_IP_WAIT_MS;
}

static void _twt_start(void)
{
	nrc_twt_config_t cfg = {
		.wake_interval_us = TWT_WAKE_INTERVAL_US,
		.service_period_us = TWT_SP_US,
		.setup = NRC_TWT_SETUP_SUGGEST,
		.unannounced = false,	/* unannounced TWT is not supported */
		.sp_only = false,	/* true: TX only in SPs */
	};

	if (nrc_ps_twt_set_config(&cfg) != NRC_SUCCESS || nrc_ps_twt_start() != NRC_SUCCESS) {
		nrc_usr_print("[%s] TWT not available\n", __func__);
	}
}

/* cold boot, or the link did not come back after a wake: set up TWT and connect */
static bool _twt_connect(WIFI_CONFIG *param)
{
	int i;

	nrc_wifi_set_config(param);
	while (wifi_init(param) != WIFI_SUCCESS) {
		_delay_ms(10);
	}
	/* before association: the STA asks for TWT in its association */
	_twt_start();
	for (i = 0; i < TWT_CONNECT_RETRY; i++) {
		if (wifi_connect(param) == WIFI_SUCCESS) {
			uint32_t ms = _ip_wait_ms();

			if (_wait_ip(ms)) {
				return true;
			}
			/* give the link up cleanly, or the AP's PMF SA Query blocks the next connect */
			nrc_usr_print("[%s] no IP in %lu ms: disconnect\n", __func__, (unsigned long)ms);
			nrc_wifi_disconnect(0, 5000);
			return false;
		}
		_delay_ms(1000);
	}
	nrc_usr_print("[%s] connect failed %d times\n", __func__, TWT_CONNECT_RETRY);
	return false;
}

/* kept over deep sleep: no NVS read on a wake */
struct twt_app_data {
	uint32_t count;
	uint16_t remote_port;
	uint8_t req_backoff;	/* wakes between TWT requests */
	uint8_t req_skip;	/* wakes left before the next one */
	char remote_addr[MAX_STATIC_IP_LENGTH + 1];
};

/* no agreement (AP rejected or did not answer): ask again, less often each time */
static void _twt_request_again(struct twt_app_data *d, const nrc_twt_status_t *st)
{
	if (st->active || !st->ap_support) {
		d->req_backoff = 0;
		d->req_skip = 0;
		return;
	}
	if (d->req_skip) {
		d->req_skip--;
		return;
	}
	nrc_usr_print("[%s] no TWT agreement: request again\n", __func__);
	/* stopped on an earlier wake: set the config again before the start */
	if (st->enabled)
		nrc_ps_twt_start();
	else
		_twt_start();
	d->req_backoff = d->req_backoff ? d->req_backoff * 2 : 1;
	if (d->req_backoff > TWT_REQ_BACKOFF_MAX)
		d->req_backoff = TWT_REQ_BACKOFF_MAX;
	d->req_skip = d->req_backoff;
}

/* send at once: with a sleep API in use the FW sends outside the SP too */
static void _send(WIFI_CONFIG *param, struct twt_app_data *d)
{
	nrc_twt_status_t st = {0};
	struct sockaddr_in addr = {0};
	char msg[64];
	int sock, n;

	nrc_ps_twt_get_status(&st);
	sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (sock < 0) {
		return;
	}
	addr.sin_family = AF_INET;
	addr.sin_port = htons(param->remote_port);
	addr.sin_addr.s_addr = inet_addr(param->remote_addr);
	n = snprintf(msg, sizeof(msg), "twt %lu sp %d left %lu us\r\n",
		(unsigned long)d->count, st.in_service, (unsigned long)st.remaining_us);
	sendto(sock, msg, n, 0, (struct sockaddr *)&addr, sizeof(addr));
	close(sock);
	nrc_usr_print("[%s] #%lu TWT active %d interval %llu us SP %lu us\n", __func__,
		(unsigned long)d->count, st.active, st.wake_interval_us, (unsigned long)st.service_period_us);
	if (!st.active && !st.ap_support)
		nrc_usr_print("[%s] AP does not support TWT\n", __func__);
	_twt_request_again(d, &st);
}

/* no agreement: wait a little for the AP, then sleep without TWT (asked again on a later wake) */
static void _twt_no_agreement(uint32_t *wait_ms)
{
	nrc_twt_status_t st = {0};

	nrc_ps_twt_get_status(&st);
	if (st.ap_support && *wait_ms < TWT_AGREE_WAIT_MS) {
		*wait_ms += 100;
		return;
	}
	nrc_usr_print("[%s] no TWT agreement (AP support %d): sleep without TWT\n", __func__, st.ap_support);
	nrc_ps_twt_stop();
}

static nrc_err_t _sleep(void)
{
#if TWT_PS_NONTIM
	/* nonTIM: the FW sleeps to the next SP and runs the app in every SP */
	return nrc_ps_deep_sleep(TWT_APP_WAKE_MS);
#else
	/* TIM: the FW wakes for DL in an SP or after TWT_APP_WAKE_MS */
	return nrc_ps_wifi_tim_deep_sleep(TWT_PS_IDLE_MS, TWT_APP_WAKE_MS);
#endif
}

WIFI_CONFIG wifi_config;
WIFI_CONFIG *param = &wifi_config;

void user_init(void)
{
	uint8_t reason = NRC_WAKEUP_REASON_COLDBOOT;
	struct twt_app_data d = {0};
	uint64_t t0 = system_get_time(), t1;
	uint32_t agree_wait_ms = 0;
	bool up;

	nrc_uart_console_enable(true);
	memset(param, 0x0, WIFI_CONFIG_SIZE);
	nrc_ps_wakeup_reason(&reason);
	/* a cold boot clears the retention; an abnormal wake keeps it but reports a cold boot */
	nrc_ps_load_user_data(&d, sizeof(d));
	if (reason == NRC_WAKEUP_REASON_COLDBOOT) {
		up = _twt_connect(param);
	} else {
		/* deep sleep wake: the TWT agreement and Wi-Fi are restored by the FW */
		param->remote_port = d.remote_port;
		memcpy(param->remote_addr, d.remote_addr, sizeof(d.remote_addr));
		up = _wait_ip(TWT_IP_WAIT_MS);
		if (!up) {
			nrc_usr_print("[%s] link lost (wifi %d ip %d): connect again\n", __func__,
				nrc_wifi_get_state(0), nrc_addr_get_state(0));
			up = _twt_connect(param);
		}
	}
	if (!up) {
		nrc_usr_print("[%s] no connection: retry in %d ms\n", __func__, TWT_RETRY_SLEEP_MS);
		while (1) {
			nrc_ps_sleep_alone(TWT_RETRY_SLEEP_MS);
			_delay_ms(100);
		}
	}
	d.remote_port = param->remote_port;
	memcpy(d.remote_addr, param->remote_addr, sizeof(d.remote_addr));

	t1 = system_get_time();
	d.count++;
	_send(param, &d);
	nrc_usr_print("[%s] reason %d start->ip %llu ms ip->sent %llu ms\n", __func__, reason,
		t1 - t0, system_get_time() - t1);
	nrc_ps_save_user_data(&d, sizeof(d));

	nrc_ps_set_wakeup_source(WAKEUP_SOURCE_RTC);
	/* sleep right after the send: the FW sleeps once the frame is out and the STA is idle.
	 * A sleep fails while the AP does not ack PM1: never sleep as connected without a link */
	while (1) {
		nrc_err_t err;

		if (_link_down()) {
			nrc_usr_print("[%s] link lost before sleep: connect again\n", __func__);
			if (!_twt_connect(param)) {
				nrc_ps_sleep_alone(TWT_RETRY_SLEEP_MS);
			}
		} else if ((err = _sleep()) == NRC_SUCCESS) {
			break;
		} else if (err == NRC_ERR_TWT_NO_AGREEMENT) {
			_twt_no_agreement(&agree_wait_ms);
		}
		_delay_ms(100);
	}
}
