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
 * A WSIO tree node's Smart Connection (wsio_node_i.h): its parameters -
 * the tree's (nrc_wsio_tree_sc_param()), this node's in NVS, the roam
 * timeout by security -, the node's network and the first join it hands
 * Smart Connection, its start.
 */

#include "wsio_node_i.h"

#if defined(INCLUDE_WSIO)
#include "api_wsio_tree.h"

/*
 * Smart Connection's parameters of this node (wsio_node_sc_start(); the
 * tree's own are nrc_wsio_tree_sc_param()'s). The roam / fallback / return
 * connect timeout, by the key exchange that has to finish inside it (an SAE
 * rejoin measured 15.9 s, past a flat 15 s). The first join (Smart
 * Connection's, smart_connection_network_t conn_timeout_ms) takes the same.
 */
#define SC_ROAM_TIMEOUT_OPEN_MS 15000
#define SC_ROAM_TIMEOUT_WPA2_MS 25000
#define SC_ROAM_TIMEOUT_SAE_MS  40000
#define SC_SIG_MARGIN		10
/* the first join's empty scans before every channel, the pin-fail round off */
#define WSIO_NODE_FJ_WIDEN_DEFAULT	3
#define SC_SIG_MIN		SC_TUNING_SIG_MIN_DEFAULT

/* the discovery modes Smart Connection keeps in NVS are the tree's */
_Static_assert(SC_TUNING_DISC_MAX == NRC_WSIO_TREE_DISC_ACTIVE_DYN &&
	       SC_TUNING_DISC_PASSIVE == NRC_WSIO_TREE_DISC_PASSIVE, "SC_TUNING_DISC_* != NRC_WSIO_TREE_DISC_*");

static uint32_t connect_timeout_ms(uint8_t security_mode)
{
	switch (security_mode) {
	case WIFI_SEC_WPA3_SAE:	return SC_ROAM_TIMEOUT_SAE_MS;
	case WIFI_SEC_WPA2:	return SC_ROAM_TIMEOUT_WPA2_MS;
	default:		return SC_ROAM_TIMEOUT_OPEN_MS;
	}
}

/*
 * Smart Connection's first join (smart_connection_network_t join, its scan
 * task, the join's scans pinned around it): the Wi-Fi config's own join
 * (wifi_connect_with_vif(): the security with its SAE / PMK / auth control
 * settings) to the BSS it picked, at its BSSID, channel and timeout, the
 * active scan mode with the spread on (the passive mode is the pin's to
 * hold off, not the join's to set); cfg's own values back after it (the
 * relay SoftAP reads cfg).
 */
static tWIFI_STATUS node_join(void *ctx, int vif, const smart_connection_join_t *j)
{
	WIFI_CONFIG *cfg = s_node.wcfg;
	uint8_t keep_bssid[sizeof(cfg->bssid)], keep_ssid[sizeof(cfg->ssid)];
	uint8_t keep_mode = cfg->scan_mode, keep_bw = cfg->bw;
	uint16_t keep_ch = cfg->channel;
	uint32_t keep_to = cfg->conn_timeout;
	tWIFI_STATUS st;

	(void)ctx;
	memcpy(keep_bssid, cfg->bssid, sizeof(keep_bssid));
	memcpy(keep_ssid, cfg->ssid, sizeof(keep_ssid));
	snprintf((char *)cfg->bssid, sizeof(cfg->bssid), "%s", j->bssid);
	if (j->ssid && *j->ssid)
		snprintf((char *)cfg->ssid, sizeof(cfg->ssid), "%s", j->ssid);
	if (j->freq)
		cfg->channel = j->freq;
	if (j->bw)
		cfg->bw = j->bw;
	cfg->conn_timeout = j->timeout_ms;
	if (j->active)
		cfg->scan_mode = WIFI_SCAN_MODE_ACTIVE;
	st = wifi_connect_with_vif(vif, cfg);
	cfg->scan_mode = keep_mode;
	cfg->conn_timeout = keep_to;
	cfg->channel = keep_ch;
	cfg->bw = keep_bw;
	memcpy(cfg->ssid, keep_ssid, sizeof(keep_ssid));
	memcpy(cfg->bssid, keep_bssid, sizeof(keep_bssid));
	return st;
}

nrc_err_t wsio_node_sc_start(smart_connection_role_t role)
{
	WIFI_CONFIG *cfg = s_node.wcfg;
	smart_connection_param_t p;

	nrc_wsio_tree_sc_param(&p);
	p.role = role;
	p.vif = role == SC_ROLE_ROOT ? -1 : STA_VIF();
	p.ap_vif = AP_VIF();
	p.roam_conn_timeout = connect_timeout_ms(cfg->security_mode);
	p.sig_margin = SC_SIG_MARGIN;
	p.sig_min = SC_SIG_MIN;
	/* NVS over them; the dead-band and the find pass dwell
	 * (wifi_common/smart_conn_console.c) */
	sc_console_tuning_load(&p);
	p.ssid_len = (uint8_t)strnlen((const char *)cfg->ssid, MAX_SSID_LENGTH);
	memcpy(p.ssid, cfg->ssid, p.ssid_len);
	/* a tree node picks its parent by path score (Smart Connection's
	 * default is the tiers). Detached fast, uplink pending and tree lost
	 * are the tree's settings (nrc_wsio_tree_cfg_t), which
	 * nrc_wsio_tree_node_start() gave Smart Connection. */
	smart_connection_set_parent_select(SC_PARENT_SELECT_SCORE);
	/* before the start: the SDK default would make a restored node at
	 * depth >= 2 trip R4 on its first beacon */
	if (smart_connection_set_hop_max(NRC_WSIO_TREE_HOP_MAX) != 0)
		nrc_usr_print(TAG "hop max %d rejected\n", NRC_WSIO_TREE_HOP_MAX);
	if (role == SC_ROLE_ROAMER) {
		/* The uplink is Smart Connection's from the first join on: the
		 * node's one SSID (split: the root's - no station picks a relay),
		 * its credentials and scan list, by reference into cfg. */
		smart_connection_network_t n;

		memset(&n, 0, sizeof(n));
		n.ssid[0] = (const char *)cfg->ssid;
		n.security = cfg->security_mode;
		n.password = (const char *)cfg->password;
		n.scan_freq = cfg->scan_freq_list;
		n.scan_freq_num = cfg->scan_freq_num;
		n.bw = cfg->bw;
		n.bssid = (const char *)cfg->bssid;
		n.conn_timeout_ms = p.roam_conn_timeout;
		n.join = node_join;
		if (smart_connection_set_network(&n) != NRC_SUCCESS)
			nrc_usr_print(TAG "smart connection: network not taken, no first join\n");
		/* a fast connect boot's first join on the tree channel that hears
		 * nothing (the tree moved while the node was off): every channel
		 * after the pin-fail round's count of scans or the tree-lost time,
		 * the tree-lost round's rule; not with the scan pin asked for */
		smart_connection_set_first_join_widen(node_scan_pin_get(NULL) ? 0 :
						      smart_connection_get_pin_fail_round() ?
						      smart_connection_get_pin_fail_round() :
						      WSIO_NODE_FJ_WIDEN_DEFAULT);
	}
	if (start_smart_connection(&p) != NRC_SUCCESS) {
		nrc_usr_print(TAG "smart connection not started\n");
		return NRC_FAIL;
	}
	nrc_usr_print(TAG "smart connection sig_min %d dBm, sig_margin %d dB, dead-band %u dB\n",
		      p.sig_min, p.sig_margin, smart_connection_get_sig_deadband(NULL));
	return NRC_SUCCESS;
}

#endif /* INCLUDE_WSIO */
