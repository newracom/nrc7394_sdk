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
 * The steps of a WSIO tree node (wsio_node.h): the node's WIFI_CONFIG
 * (wifi_user_config.h, then NVS) pinned to the tree channel and timing, the
 * tree service's node part (api_wsio_tree.h) set up from the same settings, the
 * relay SoftAP's ops, Smart Connection's start. Smart Connection owns the
 * uplink from the first join on (smart_connection_set_network()): the first
 * join, a fast connect restore's channel, the rejoins, the relay SoftAP's
 * start and its moves (smart_connection_set_softap_ops()), the parent's
 * channel switch; its tuning in NVS is its own (smart_connection_tuning_*()).
 *
 * Its parts (wsio_node_i.h): the settings in multi_role_config.c, the
 * SoftAPs in wifi_relay_service.c, Smart Connection's start in sc_config.c.
 */

#include "wsio_node_i.h"
#if defined(SUPPORT_NVS_FLASH)
#include "nvs.h"
#include "nvs_config.h"	/* NVS_BSS_MAX_IDLE, NVS_WIFI_SOFTAP_MAX_NUM_STA */
#endif

#if defined(INCLUDE_WSIO)
#include "api_canopy.h"

/*
 * The tree's settings are the SDK's (api_wsio_tree.h nrc_wsio_tree_cfg_t: its
 * defaults, nrc_wsio_tree_cfg_set(), AT+WSIOCFG / "wsio cfg" over them;
 * docs/wsio.md "Settings") and Smart Connection's (smart_connection_cfg_t):
 * wsio_node_init() reads them.
 */

/*
 * The SoftAPs' BSS max idle (s; nrc_wsio_tree_cfg_t bss_max_idle_root_s /
 * _relay_s, an NVS bss_max_idle over them). A relay's SoftAP expires a child
 * that has stopped answering after it x the retry count (default 3, ~6
 * min): without it the child keeps one of MAX_STA station slots, its
 * per-STA heap and its AID for good - hostapd's own inactivity timer is a
 * no-op in this port (the driver has no get_inact_sec) and the SDK's idle
 * timer is only armed when this is non-zero. Nothing is needed on the
 * child's side: an associated STA starts its keep-alive from the value its
 * AP advertises. The root's default, 0, expires no child: its tree table
 * ages entries out on its own (application policy, "wsio age").
 */

/* NVS "fast_connect" (wifi_common: 1 on, 0 off; no key: NRC_WIFI_FAST_CONNECT) */
int nrc_get_nvs_fast_connect(void);

/* the node (wsio_node_init()); wsio_node_i.h */
struct wsio_node_state s_node = { .role = -1, .report_wait_ms = WSIO_NODE_RELAY_REPORT_WAIT_DEFAULT_MS };

nrc_err_t wsio_node_init(WIFI_CONFIG *wcfg, int role)
{
	nrc_wsio_tree_node_cfg_t cfg;
	nrc_wsio_tree_cfg_t tc;

	s_node.wcfg = wcfg;
	s_node.role = (int8_t)role;
	wsio_role_cur = role;	/* the role this node runs (wsio_role.h) */
#if defined(INCLUDE_CANOPY)
	/* the Canopy module (the node control, the FOTA receiver; the root's
	 * sender), joined to the tree service before it starts */
	nrc_canopy_start();
#if defined(INCLUDE_CANOPY_FOTA_TX)
	nrc_canopy_fota_tx_init();
#endif
#endif
	memset(wcfg, 0, WIFI_CONFIG_SIZE);
	nrc_wifi_set_config(wcfg);
	pin_tree_channel(wcfg);
	tree_timing_config(wcfg);
#if defined(MAX_STA)
	/* the children a SoftAP of this node accepts: the build's station
	 * ceiling (the platform's MAX_STA; the SDK default of 30 would cap every
	 * parent long before it does). max_num_sta is a uint8_t. */
	if (!nvs_key_set(NVS_WIFI_SOFTAP_MAX_NUM_STA, true))
		wcfg->max_num_sta = MAX_STA > 255 ? 255 : MAX_STA;
#endif
#if defined(INCLUDE_FAST_CONNECT)
	/* wifi_connect_with_vif() arms fast connect before each join (the
	 * firmware disarms it when a link is lost); as at boot and for Smart
	 * Connection's joins: off unless wanted - NVS fast_connect = 1, or no
	 * key and the build's NRC_WIFI_FAST_CONNECT 1 (this sample's default,
	 * wifi_user_config.h) */
	wcfg->fast_connect = nrc_get_nvs_fast_connect() == 1 ?
			     WIFI_ENABLE_FAST_CONNECT : WIFI_DISABLE_FAST_CONNECT;
#endif
	nrc_wsio_tree_cfg_get(&tc);
	if (!nvs_key_set(NVS_BSS_MAX_IDLE, false))
		wcfg->bss_max_idle = role == WSIO_ROLE_SOFTAP ? tc.bss_max_idle_root_s :
				     tc.bss_max_idle_relay_s;

	/* a relay parent beacons at its own interval: every wait sized from
	 * the longest beacon period covers it */
	if (tc.relay_beacon_interval_tu >= 15)
		nrc_wsio_tree_set_relay_beacon_interval(tc.relay_beacon_interval_tu);
	if (tc.keep_alive_max_s) {
		nrc_wifi_set_keep_alive_max(tc.keep_alive_max_s);
		nrc_usr_print(TAG "uplink keep-alive at most every %u s\n",
			      (unsigned)tc.keep_alive_max_s);
	}
#if defined(WSIO_RELAY_SSID_OWN)
	nrc_usr_print(TAG "ssid %s, relay softap ssid %s (split: every node joins the root)\n",
		      (char *)wcfg->ssid, NRC_WIFI_RELAY_SSID);
#else
	nrc_usr_print(TAG "ssid %s, relay softap the same (unified: multi-hop)\n",
		      (char *)wcfg->ssid);
#endif

	/* the tree's L2 settings, before anything else of the tree */
	memset(&cfg, 0, sizeof(cfg));
	cfg.sta_vif = wsio_role_sta_vif(role);
	cfg.ap_vif = wsio_role_ap_vif(role);
	cfg.bcn_interval = wcfg->bcn_interval;
	cfg.bi_ofs_min_tu = tc.bi_ofs_min_tu;
	cfg.bi_ofs_max_tu = tc.bi_ofs_max_tu;
	cfg.bmt_min_ms = tc.beacon_loss_min_ms;
	memcpy(cfg.oui, tc.oui, sizeof(cfg.oui));
	cfg.log_tag = tc.log_tag ? tc.log_tag : TAG;
	/* it applies the live settings too: the acked uplink, the report
	 * spread and heartbeat, Smart Connection's detached fast, uplink
	 * pending and tree lost */
	if (nrc_wsio_tree_node_start(&cfg) != NRC_SUCCESS)
		return NRC_FAIL;
#if defined(INCLUDE_FAST_CONNECT)
	fast_connect_role_check(role);
#endif
	if (role != WSIO_ROLE_SOFTAP) {
		/* the first join's scan list: every channel on a clean boot */
		node_scan_list(wcfg, s_node.reprovision);
		/* the node's own discovery (nrc_wsio_tree_cfg_t disc_mode; NVS
		 * wsio_disc over it, Smart Connection's - nothing comes from the
		 * root) */
		smart_connection_tuning_disc_load(tc.disc_mode, WSIO_NODE_D_BOOT_DEFAULT_S,
						  WSIO_NODE_D_REJOIN_DEFAULT_S);
		disc_apply();
	}
	return NRC_SUCCESS;
}

void wsio_node_mcs_keep(uint8_t arg)
{
	bool rc = arg == NRC_CANOPY_NCTRL_MCS_RC;
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h = 0;
	bool ok = false;
#endif

	/* a SoftAP start sets the configuration's MCS (its rate control is the
	 * many-station profile's, off: cfg->rc is not the SoftAP's) */
	if (!rc && s_node.wcfg)
		s_node.wcfg->mcs = arg;
#if defined(SUPPORT_NVS_FLASH)
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) == NVS_OK) {
		ok = nvs_set_u8(h, NVS_WIFI_RATE_CONTROL, rc ? 1 : 0) == NVS_OK &&
		     (rc || nvs_set_u8(h, NVS_WIFI_MCS, arg) == NVS_OK) && nvs_commit(h) == NVS_OK;
		nvs_close(h);
	}
	if (rc)
		nrc_usr_print(TAG "mcs control: rate control on, %s\n", ok ? "saved" : "not saved");
	else
		nrc_usr_print(TAG "mcs control: mcs %u, %s\n", arg, ok ? "saved" : "not saved");
#endif
}

uint8_t wsio_node_bmt(void)
{
	return s_node.bmt;
}

bool wsio_node_fast_connect(void)
{
#if defined(INCLUDE_FAST_CONNECT)
	return s_node.wcfg && s_node.wcfg->fast_connect == WIFI_ENABLE_FAST_CONNECT;
#else
	return false;
#endif
}

uint32_t wsio_node_bss_max_idle(void)
{
	return s_node.wcfg ? s_node.wcfg->bss_max_idle : 0;
}

#if defined(SUPPORT_NVS_FLASH)
/* the u8 NVS key of each (wifi_common's, read at the next boot's
 * configuration over the build's) and its range */
static const struct {
	const char *key;
	int32_t min, max;
} s_nv[WSIO_NODE_NV_N] = {
	[WSIO_NODE_NV_FAST_CONNECT] = { NVS_WIFI_FAST_CONNECT, 0, 1 },
#if defined(MAX_STA)
	[WSIO_NODE_NV_MAX_NUM_STA] = { NVS_WIFI_SOFTAP_MAX_NUM_STA, 1, MAX_STA > 255 ? 255 : MAX_STA },
#else
	[WSIO_NODE_NV_MAX_NUM_STA] = { NVS_WIFI_SOFTAP_MAX_NUM_STA, 1, 255 },
#endif
};

bool wsio_node_nv_get(int which, int32_t *v)
{
	nvs_handle_t h = 0;
	uint8_t u8;
	bool ok;

	if (which < 0 || which >= WSIO_NODE_NV_N ||
	    nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) != NVS_OK)
		return false;
	ok = nvs_get_u8(h, s_nv[which].key, &u8) == NVS_OK;
	nvs_close(h);
	if (ok)
		*v = u8;
	return ok;
}

int wsio_node_nv_set(int which, int32_t v)
{
	nvs_handle_t h = 0;
	nvs_err_t e;
	bool ok;

	if (which < 0 || which >= WSIO_NODE_NV_N ||
	    (v != -1 && (v < s_nv[which].min || v > s_nv[which].max)))
		return -1;
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK)
		return -2;
	if (v < 0) {
		e = nvs_erase_key(h, s_nv[which].key);
		ok = e == NVS_OK || e == NVS_ERR_NVS_NOT_FOUND;
	} else {
		ok = nvs_set_u8(h, s_nv[which].key, (uint8_t)v) == NVS_OK;
	}
	ok = ok && nvs_commit(h) == NVS_OK;
	nvs_close(h);
	nrc_usr_print(TAG "nvs %s %s%s\n", s_nv[which].key, v < 0 ? "erased (the build's)" : "set",
		      ok ? "" : " - failed");
	return ok ? 0 : -2;
}
#else
bool wsio_node_nv_get(int which, int32_t *v)
{
	(void)which;
	(void)v;
	return false;
}

int wsio_node_nv_set(int which, int32_t v)
{
	(void)which;
	(void)v;
	return -2;
}
#endif

/* ------------------------------------------------------------------------- */
/* The uplink                                                                */

nrc_err_t wsio_node_sta_init(void)
{
	nrc_wsio_tree_cfg_t tc;
	int vif = STA_VIF();
	uint8_t bmt;

	if (wifi_init_with_vif(vif, s_node.wcfg) != WIFI_SUCCESS) {
		nrc_usr_print(TAG "wifi init failed (vif %d)\n", vif);
		return NRC_FAIL;
	}
	/* after provisioning the vif keeps its first init's settings (the init
	 * runs once) and Smart Connection's last scan pin, and an init does not
	 * set an empty list: the configuration's scan list, which the first
	 * join scans (none: every channel, node_scan_list()) */
	if (s_node.reprovision || !s_node.wcfg->scan_freq_num) {
		WIFI_CONFIG *cfg = s_node.wcfg;
		tWIFI_STATUS st = WIFI_SUCCESS;

		s_node.reprovision = false;
		if (cfg->scan_freq_num > 0)
			st = cfg->bw > 0 ?
			     nrc_wifi_set_scan_freq_bw(vif, cfg->scan_freq_list, cfg->scan_freq_num, cfg->bw) :
			     nrc_wifi_set_scan_freq(vif, cfg->scan_freq_list, cfg->scan_freq_num);
		else
			st = nrc_wifi_set_scan_freq(vif, NULL, 0);	/* every channel */
		if (st != WIFI_SUCCESS)
			nrc_usr_print(TAG "first join: scan list not set (vif %d)\n", vif);
	}
	/* the 4 MHz active scan dwell (nrc_wsio_tree_cfg_t active_dwell_ms; 0:
	 * the UMAC's) */
	nrc_wsio_tree_cfg_get(&tc);
	if (tc.active_dwell_ms &&
	    nrc_wifi_set_active_scan_dwell(4, tc.active_dwell_ms) != WIFI_SUCCESS)
		nrc_usr_print(TAG "active scan dwell 4M %u ms not set\n", tc.active_dwell_ms);
	/* counted in the parent's beacons, which the monitor learns at join;
	 * 0 (beacon_loss_min_ms 0): off - the parent is left only when its
	 * SoftAP removes us or by the other rules (uplink dead, Smart
	 * Connection's roams) */
	bmt = nrc_wsio_tree_bmt_beacons();
	nrc_wifi_set_beacon_loss_detection(vif, bmt != 0, bmt);
	s_node.bmt = bmt;
	if (!bmt)
		nrc_usr_print(TAG "uplink beacon-loss detection off (beacon_loss_min_ms 0)\n");
	return NRC_SUCCESS;
}

/* the role start's wait for the uplink (the vendor main goes on connected) */
#define UPLINK_WAIT_POLL_MS	200

void wsio_node_uplink_wait(void)
{
	int sta = STA_VIF();

	if (sta < 0 || nrc_wifi_get_state(sta) == WIFI_STATE_CONNECTED)
		return;
	nrc_usr_print(TAG "waiting for Smart Connection's first join (vif %d)\n", sta);
	while (nrc_wifi_get_state(sta) != WIFI_STATE_CONNECTED)
		_delay_ms(UPLINK_WAIT_POLL_MS);
}

void wsio_node_uplink_drop(void)
{
	int sta = STA_VIF();

	if (sta < 0 || nrc_wifi_get_state(sta) != WIFI_STATE_CONNECTED) {
		nrc_usr_print(TAG "uplink dead: not associated any more, nothing to drop\n");
		return;
	}
	/* a reboot must not restore this association: the root does not know it */
	nrc_usr_print(TAG "uplink dead: dropping the fast connect record and the link, "
		      "Smart Connection joins again\n");
	if (!nrc_wifi_remove_fast_connect_sta())
		nrc_usr_print(TAG "uplink dead: fast connect record not erased\n");
	if (nrc_wifi_disconnect(sta, 3000) != WIFI_SUCCESS)
		nrc_usr_print(TAG "uplink dead: disconnect failed\n");
}

/* ------------------------------------------------------------------------- */
/* Provisioning                                                              */

/* a relay's provisioning stop: the children deauthenticated, then this
 * long for the tree service's child-left batch (LEFT_BATCH_MS 500) */
#define PROV_CHILD_LEFT_WAIT_MS	600

nrc_err_t wsio_node_provision_stop(void)
{
	int sta = STA_VIF(), ap = AP_VIF();

	if (s_node.role != WSIO_ROLE_RELAY && s_node.role != WSIO_ROLE_STATION)
		return NRC_FAIL;
	/* Smart Connection first: no roam, rejoin or tree-lost round from here
	 * (it waits for its tasks, at most 20 s; one still inside a join says
	 * so and nothing below is done - the caller tries again) */
	if (stop_smart_connection() != NRC_SUCCESS) {
		nrc_usr_print(TAG "provisioning: smart connection did not stop, try again\n");
		return NRC_FAIL;
	}
	if (s_node.role == WSIO_ROLE_RELAY && s_node.ap_up) {
		relay_children_deauth(ap);
		/* the tree service's child-left batch (500 ms from the first
		 * station gone) goes up to the root before the uplink does */
		_delay_ms(PROV_CHILD_LEFT_WAIT_MS);
		softap_stop(ap);
		s_node.ap_up = false;
	}
	/* the relay SoftAP starts as a first one again, wherever the uplink
	 * goes; nothing of the old link is applied (Smart Connection's is
	 * cleared by its stop) */
	s_node.ap_freq = 0;
	s_node.ap_check = false;
	/* the uplink: no fast connect record of the old network, no link */
	if (!nrc_wifi_remove_fast_connect_sta())
		nrc_usr_print(TAG "provisioning: fast connect record not erased\n");
	/* nor any acked copy for the old root (the new network's root is
	 * asked afresh) */
	nrc_wsio_acked_flush();
	if (nrc_wifi_get_state(sta) == WIFI_STATE_CONNECTED &&
	    nrc_wifi_disconnect(sta, 3000) != WIFI_SUCCESS)
		nrc_usr_print(TAG "provisioning: disconnect failed\n");
	s_node.reprovision = true;
	nrc_usr_print(TAG "provisioning: stopped (smart connection, %suplink)\n",
		      s_node.role == WSIO_ROLE_RELAY ? "relay softap, " : "");
	return NRC_SUCCESS;
}

#endif /* INCLUDE_WSIO */
