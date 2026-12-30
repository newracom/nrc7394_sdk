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
 * A WSIO tree node's settings (wsio_node_i.h), which wsio_node_init()
 * applies: NVS, the tree channel and timing in the node's WIFI_CONFIG, the
 * network fast connect checks its records against and the role check of
 * what it restored, the discovery setting to the modules that do it, the
 * names an application's wifi_user_config.h had for the settings.
 */

#include "wsio_node_i.h"
#if defined(SUPPORT_NVS_FLASH)
#include "nvs.h"
#endif

#if defined(INCLUDE_WSIO)
#include "api_wsio_tree.h"

/* ------------------------------------------------------------------------- */
/* NVS                                                                       */

#if defined(SUPPORT_NVS_FLASH)
/* the user set this key in NVS (nrc_wifi_set_config() has loaded it) */
bool nvs_key_set(const char *key, bool u8)
{
	nvs_handle_t h;
	int32_t v32;
	uint8_t v8;
	bool set;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) != NVS_OK)
		return false;
	set = u8 ? nvs_get_u8(h, key, &v8) == NVS_OK : nvs_get_i32(h, key, &v32) == NVS_OK;
	nvs_close(h);
	return set;
}

#else
bool nvs_key_set(const char *key, bool u8)
{
	(void)key;
	(void)u8;
	return false;
}

#endif

/* ------------------------------------------------------------------------- */
/* The node's configuration                                                  */

/*
 * The tree's channel, NRC_WIFI_CHANNEL: the root SoftAP starts there
 * instead of running the "optimal channel" survey, and it is the STA side's
 * scan list until node_scan_list() decides the first join's. Applied after
 * nrc_wifi_set_config() so a stale NVS wifi_channel cannot win.
 */
#ifndef NRC_WIFI_CHANNEL
#error "NRC_WIFI_CHANNEL must come from wifi_user_config.h"
#endif

/* the first join pinned to NRC_WIFI_CHANNEL on a clean boot too (a test
 * that keeps every node on one channel); NVS wsio_scanpin over it */
#ifndef WSIO_NODE_SCAN_PIN
#define WSIO_NODE_SCAN_PIN	0
#endif

void pin_tree_channel(WIFI_CONFIG *cfg)
{
#if NRC_WIFI_CHANNEL
	cfg->channel = NRC_WIFI_CHANNEL;
	cfg->ap_optimal_channel_enable = 0;
	cfg->scan_freq_num = 1;
	cfg->scan_freq_list[0] = NRC_WIFI_CHANNEL;
	/* cfg->nons1g_freq is not touched: nothing in wifi_connect_common.c or
	 * the API layer reads it (wifi_config_setup.c only writes it), and
	 * STAGetNonS1GFreq* returns 0 this early, before the country table is
	 * loaded. The SDK derives the non-S1G frequency from cfg->channel and
	 * cfg->bw at set_network time (api_wifi.c). */
	nrc_usr_print(TAG "channel pinned to %u (bw %u)\n", cfg->channel, cfg->bw);
#endif
}

/* NVS wsio_scanpin: 1 pinned, 0 every channel; none: WSIO_NODE_SCAN_PIN */
bool node_scan_pin_get(bool *saved)
{
	bool pin = WSIO_NODE_SCAN_PIN != 0;
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h;
	uint8_t v;

	if (saved)
		*saved = false;
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) != NVS_OK)
		return pin;
	if (nvs_get_u8(h, NVS_WSIO_SCANPIN, &v) == NVS_OK) {
		pin = v != 0;
		if (saved)
			*saved = true;
	}
	nvs_close(h);
#else
	if (saved)
		*saved = false;
#endif
	return pin;
}

/* 1 / 0 saved, -1 the key erased (the build's again); from the next boot */
bool node_scan_pin_set(int v)
{
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h;
	nvs_err_t e;
	bool ok;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK)
		return false;
	if (v < 0) {
		e = nvs_erase_key(h, NVS_WSIO_SCANPIN);
		ok = e == NVS_OK || e == NVS_ERR_NVS_NOT_FOUND;
	} else {
		ok = nvs_set_u8(h, NVS_WSIO_SCANPIN, v ? 1 : 0) == NVS_OK;
	}
	ok = ok && nvs_commit(h) == NVS_OK;
	nvs_close(h);
	return ok;
#else
	(void)v;
	return false;
#endif
}

/*
 * The first join's scan list of a relay / leaf (wsio_node_init(), after the
 * fast connect role check): every channel of the country on a clean boot -
 * nothing restored by fast connect (new NVS, "fc clear", Canopy's clean) -
 * and after provisioning, so a node finds its tree on whatever channel it
 * runs; NRC_WIFI_CHANNEL (pin_tree_channel()) on a fast connect boot, as
 * before - Smart Connection scans the restored link's own channel instead
 * when the record has one (nrc_wifi_get_fast_connect_channel()), widened to every channel when its first join hears nothing there
 * (smart_connection_set_first_join_widen(), wsio_node_sc_start()) - and when
 * the pin is asked for (node_scan_pin_get(); no widening then). Joined,
 * Smart Connection keeps the scan on the channel it joined (the roams and
 * rejoins), and its tree-lost round still searches every channel.
 *
 * Every channel is the discovery's active scan over the whole plan at the
 * spread dwell by width (US: 1 MHz x 26 at 300 ms, 2 MHz x 12 / 24 at 250,
 * 4 MHz x 6 / 12 at the tree's active_dwell_ms - ~13-18 s a scan, the one
 * channel's ~0.3 s), after the same boot jitter; the join itself scans the
 * channel picked only.
 */
void node_scan_list(WIFI_CONFIG *cfg, bool reprovision)
{
	const char *why = NULL;

	if (!cfg->scan_freq_num)
		return;		/* every channel already */
	if (node_scan_pin_get(NULL))
		why = "scan pin set";
#if defined(INCLUDE_FAST_CONNECT)
	else if (!reprovision && (nrc_wifi_get_recovered_by_fast_connect_vif(STA_VIF()) ||
				  nrc_wifi_get_fast_connect_lost(STA_VIF(), NULL)))
		why = "fast connect boot";
#endif
	if (why) {
		nrc_usr_print(TAG "first join scans %u (%s)\n", cfg->scan_freq_list[0], why);
		return;
	}
	cfg->scan_freq_num = 0;
	nrc_usr_print(TAG "first join scans every channel (%s)\n",
		      reprovision ? "provisioning" : "clean boot");
}

/*
 * One beacon interval for the whole tree: the config's (the build default
 * NRC_WIFI_BCN_INTERVAL, or an NVS bcn_interval over it). It goes to the
 * SDK services (nrc_wsio_tree_node_start()), and the config carries it to every
 * SoftAP this node starts: wifi_start_softap_with_vif() hands
 * cfg->bcn_interval to hostapd ("set beacon_int") before it enables the AP,
 * and hostapd only reads it at enable. Every node of a tree needs the same
 * one.
 *
 * DTIM 1: nothing in the tree depends on it - no member dozes and the tree
 * service turns bcmc buffering off - but a group frame that is buffered
 * anyway (before that switch) then waits one beacon, not two. Short beacons
 * stay off: with them on, the full beacon would go out only every 10 BI.
 */
void tree_timing_config(WIFI_CONFIG *cfg)
{
	if (cfg->bcn_interval < 15)
		cfg->bcn_interval = NRC_WIFI_BCN_INTERVAL;
	cfg->dtim_period = 1;
	cfg->short_beacon = 0;
}

#if defined(INCLUDE_FAST_CONNECT)
/*
 * The record restores whatever STA vif it was saved from, before this code
 * runs, while the role comes from NVS and may have changed since (a former
 * leaf now set up as root, a leaf turned relay). A link on a vif this role
 * does not use as its uplink would hold that vif (a root SoftAP on a
 * "connected" vif 0, say): drop it and the record.
 */
void fast_connect_role_check(int role)
{
	int want = wsio_role_sta_vif(role);
	int want_ap = role == WSIO_ROLE_SOFTAP ? WSIO_ROLE_ROOT_AP_VIF :
		      role == WSIO_ROLE_RELAY ? WSIO_ROLE_RELAY_AP_VIF : -1;
	bool dropped = false;
	int v;

	for (v = 0; v <= WSIO_ROLE_RELAY_STA_VIF; v++) {
		/* a restored SoftAP: kept only where this role runs its own */
		if (nrc_wsio_tree_softap_restored(v)) {
			if (v == want_ap)
				continue;
			nrc_usr_print(TAG "fast connect restored a SoftAP on vif %d, not the %s's: "
				      "stopping it\n", v, wsio_role_name(role));
			softap_stop(v);
			dropped = true;
			continue;
		}
		if (v == want || !nrc_wifi_get_recovered_by_fast_connect_vif(v))
			continue;
		nrc_usr_print(TAG "fast connect restored vif %d, not the %s uplink: dropping it\n",
			      v, wsio_role_name(role));
		nrc_wifi_disconnect(v, 3000);
		dropped = true;
	}
	if (dropped)
		nrc_wifi_set_fast_connect(false);
}
#endif

/* the discovery setting to the modules that do it: the Wi-Fi spread settings
 * (on, the tree's N, the jitter) and Smart Connection's dynamic relay (bp of
 * active_dyn, the build's Rescue Probe) */
void disc_apply(void)
{
	uint8_t disc = NRC_WSIO_TREE_DISC_PASSIVE;
	uint16_t d_boot_s = 0, d_rejoin_s = 0;
	bool active;
	smart_connection_dyn_policy_t dp;
	nrc_wsio_tree_cfg_t tc;
	nrc_scan_spread_t sp;

	/* the setting and its jitter: Smart Connection's, NVS over the tree's */
	smart_connection_tuning_disc_get(&disc, &d_boot_s, &d_rejoin_s);
	active = disc == NRC_WSIO_TREE_DISC_ACTIVE || disc == NRC_WSIO_TREE_DISC_ACTIVE_DYN;
	if (nrc_wifi_scan_get_spread(&sp) != WIFI_SUCCESS)
		memset(&sp, 0, sizeof(sp));
	sp.on = active;
	sp.n = nrc_wsio_tree_get_n();
	if (active) {
		sp.d_boot_s = d_boot_s;
		sp.d_rejoin_s = d_rejoin_s;
	}
	if (nrc_wifi_scan_set_spread(&sp) != WIFI_SUCCESS)
		nrc_usr_print(TAG "spread settings not set\n");
	memset(&dp, 0, sizeof(dp));
	dp.bp = disc == NRC_WSIO_TREE_DISC_ACTIVE_DYN;
	dp.set = SC_DYN_POL_BP;
	/* the Rescue Probe this node's switch follows (nrc_wsio_tree_cfg_t rp;
	 * NVS sc_rp, "sc rp on|off", over it) */
	nrc_wsio_tree_cfg_get(&tc);
	if (tc.rp) {
		dp.rp = true;
		dp.set |= SC_DYN_POL_RP;
	}
	smart_connection_set_dyn_policy(&dp);
	nrc_usr_print(TAG "discovery %s, jitter boot %u s / rejoin %u s\n",
		      active ? (dp.bp ? "active, bp" : "active") : "passive",
		      d_boot_s, d_rejoin_s);
}

#endif /* INCLUDE_WSIO */
