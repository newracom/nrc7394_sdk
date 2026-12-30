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
 */

/*
 * sample_wsio_l2: WSIO's L2 transport alone (api_wsio.h) - no tree service,
 * no Canopy, no Smart Connection (CONFIG_WSIO_TREE = n, docs/wsio.md "Build
 * switches").
 *
 *   SoftAP  (WSIO_L2_SOFTAP 1): starts the SoftAP, then broadcasts a frame
 *           every WSIO_L2_PERIOD_MS to its stations (counted unconfirmed:
 *           nobody ACKs a group frame)
 *   station (WSIO_L2_SOFTAP 0, default): joins the SoftAP, then sends a frame
 *           every WSIO_L2_PERIOD_MS to it (its BSSID), with the per-frame
 *           MAC result (nrc_wsio_send_ex(): acked / unacked)
 *
 * Both print what they receive of protocol WSIO_L2_PROTO and, now and then,
 * the transport's counters. SSID, security and channel: wifi_user_config.h
 * (or NVS, as every sample). The nodes need the same OUI (the SDK's default
 * here) and protocol number; frames of other protocols are counted
 * (rx_unhandled), not printed.
 */

#include "nrc_sdk.h"
#include "api_wsio.h"
#include "wifi_user_config.h"
#include "wifi_config_setup.h"
#include "wifi_connect_common.h"

#define TAG "[WSIO-L2] "

#ifndef WSIO_L2_SOFTAP
#define WSIO_L2_SOFTAP		0
#endif
/* the application protocol number both ends register (api_wsio.h) */
#define WSIO_L2_PROTO		NRC_WSIO_PROTO_APP
#define WSIO_L2_PERIOD_MS	5000
/* the counters every this many periods */
#define WSIO_L2_STATS_EVERY	6

/* nrc_wsio_send_ex() results: the MAC ACK of a unicast (acked / not), and
 * no ACK to report (unconfirmed: the SoftAP's broadcast always, api_wsio.h) */
static volatile uint32_t s_acked, s_unacked, s_unconfirmed;

/* MAC RX task: the payload is valid only during the call. One short print a
 * frame suits this sample's rate (a frame every 5 s); a receiver of real
 * traffic copies what it needs and returns (api_wsio.h "Threading") */
static void l2_rx(int vif_id, const uint8_t *sa, const uint8_t *da, uint16_t proto,
		  const uint8_t *payload, uint16_t len, void *ctx)
{
	char mac[18];

	(void)da;
	(void)proto;
	(void)ctx;
	nrc_wsio_mac_str(sa, mac);
	nrc_usr_print(TAG "rx vif %d from %s, %u B: %.*s\n", vif_id, mac, (unsigned)len,
		      len > 64 ? 64 : (int)len, (const char *)payload);
}

/* system task: quick, no send */
static void l2_tx_status(int vif_id, const uint8_t *da, uint32_t cookie,
			 nrc_wsio_tx_status_t st, void *ctx)
{
	(void)vif_id;
	(void)da;
	(void)cookie;
	(void)ctx;
	if (st == NRC_WSIO_TX_ACKED)
		s_acked++;
	else if (st == NRC_WSIO_TX_UNCONFIRMED)
		s_unconfirmed++;
	else
		s_unacked++;	/* NOACK, DROPPED, or a value added later */
}

static nrc_err_t l2_wifi_up(WIFI_CONFIG *wcfg, int *vif)
{
	while (wifi_init(wcfg) != WIFI_SUCCESS) {
		nrc_usr_print(TAG "wifi_init failed\n");
		_delay_ms(1000);
	}
#if WSIO_L2_SOFTAP
	if (wifi_start_softap(wcfg) != WIFI_SUCCESS)
		return NRC_FAIL;
	*vif = nrc_wsio_ap_vif();
#else
	while (wifi_connect(wcfg) != WIFI_SUCCESS) {
		nrc_usr_print(TAG "join %s failed, again\n", (char *)wcfg->ssid);
		_delay_ms(1000);
	}
	*vif = nrc_wsio_sta_vif();
#endif
	return *vif >= 0 ? NRC_SUCCESS : NRC_FAIL;
}

static void l2_stats(void)
{
	nrc_wsio_stats_t st;

	nrc_wsio_get_stats(&st);
	nrc_usr_print(TAG "tx ok %lu err %lu, acked %lu unacked %lu unconfirmed %lu; rx %lu unhandled %lu\n",
		      (unsigned long)st.tx_ok, (unsigned long)st.tx_err, (unsigned long)s_acked,
		      (unsigned long)s_unacked, (unsigned long)s_unconfirmed,
		      (unsigned long)st.rx_dispatched, (unsigned long)st.rx_unhandled);
}

void user_init(void)
{
	/* the Wi-Fi config: it outlives this call */
	static WIFI_CONFIG wcfg;
	uint8_t da[NRC_WSIO_ETH_ALEN];
	char buf[48];
	uint32_t seq;
	int vif = -1, n, rc;

	memset(&wcfg, 0, sizeof(wcfg));
	nrc_wifi_set_config(&wcfg);
	/* before the link: a frame that comes at once finds its receiver */
	if (nrc_wsio_init() != NRC_SUCCESS ||
	    nrc_wsio_register(WSIO_L2_PROTO, l2_rx, NULL) != NRC_SUCCESS) {
		nrc_usr_print(TAG "WSIO init failed\n");
		return;
	}
	if (l2_wifi_up(&wcfg, &vif) != NRC_SUCCESS) {
		nrc_usr_print(TAG "%s failed\n", WSIO_L2_SOFTAP ? "SoftAP" : "join");
		return;
	}
	nrc_usr_print(TAG "%s up on vif %d, protocol 0x%04x\n", WSIO_L2_SOFTAP ? "SoftAP" : "station",
		      vif, WSIO_L2_PROTO);

	for (seq = 1;; seq++) {
		_delay_ms(WSIO_L2_PERIOD_MS);
		if (seq % WSIO_L2_STATS_EVERY == 0)
			l2_stats();
#if !WSIO_L2_SOFTAP
		if (nrc_wifi_get_state(vif) == WIFI_STATE_DISCONNECTED) {
			nrc_usr_print(TAG "link lost, joining again\n");
			if (wifi_connect(&wcfg) != WIFI_SUCCESS)
				continue;
		}
		/* to the SoftAP itself: its BSSID is its MAC */
		if (nrc_wsio_get_parent_bssid(vif, da) != NRC_SUCCESS)
			continue;
#else
		/* broadcast: every station of the SoftAP */
		memset(da, 0xff, sizeof(da));
#endif
		if (!nrc_wsio_is_link_up(vif))
			continue;
		n = snprintf(buf, sizeof(buf), "wsio_l2 %s seq %lu", WSIO_L2_SOFTAP ? "ap" : "sta",
			     (unsigned long)seq);
		rc = nrc_wsio_send_ex(vif, da, WSIO_L2_PROTO, (const uint8_t *)buf, (uint16_t)n,
				      l2_tx_status, NULL, seq);
		if (rc < 0)
			nrc_usr_print(TAG "send seq %lu: error %d\n", (unsigned long)seq, rc);
	}
}
