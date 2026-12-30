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
 * A WSIO tree node's SoftAPs (wsio_node_i.h): the root's, and a relay's for
 * Smart Connection (smart_connection_softap_ops_t) - started on the
 * uplink's channel after the application's first report, restarted, moved
 * after a rejoin elsewhere, stopped -, a relay SoftAP fast connect
 * restored, its children deauthenticated for provisioning.
 */

#include "wsio_node_i.h"

#if defined(INCLUDE_WSIO)
#include "api_wsio_tree.h"

static void print_mac(const char *what, int vif)
{
	uint8_t m[6];

	if (nrc_wsio_get_mac(vif, m) == NRC_SUCCESS)
		nrc_usr_print(TAG "%s vif %d mac %02x:%02x:%02x:%02x:%02x:%02x\n",
			      what, vif, m[0], m[1], m[2], m[3], m[4], m[5]);
}

/* ------------------------------------------------------------------------- */
/* SoftAPs                                                                   */

/*
 * A SoftAP stop with the beacon period stretch cleared first: the stop
 * writes beacon interval 0, and the MAC takes a set offset modulo that
 * (lmac_set_beacon_interval()) instead of stopping the beacon. The SDK keeps
 * one offset (nrc_wifi_set_bi_offset()); a fast connect restore of a relay
 * SoftAP sets it from the record.
 */
void softap_stop(int vif)
{
	nrc_wifi_set_bi_offset(0);
	nrc_wifi_softap_stop(vif);
}

/* Rate control of the SoftAPs this node starts, when the build sets one
 * (NRC_AP_RATE_CONTROL: wifi_common/softap_many_sta_profile.mk makes it 0 -
 * with rate control off the UMAC does not allocate a PER_NODE (109 B) per
 * associated STA; TX uses the fixed MCS from cfg->mcs). Without it the
 * SoftAP keeps the config's rate control. The config is the STA vif's too
 * (s_node.wcfg, rate control on): set for the SoftAP call only, the return
 * value is what softap_diet_end() puts back - a later STA init (a
 * re-provision) would otherwise take the SoftAP's. */
static uint8_t softap_diet(WIFI_CONFIG *cfg)
{
	uint8_t rc = cfg->rc;

#if defined(NRC_AP_RATE_CONTROL)
	cfg->rc = NRC_AP_RATE_CONTROL;
#endif
	return rc;
}

static void softap_diet_end(WIFI_CONFIG *cfg, uint8_t rc)
{
	cfg->rc = rc;
}

/*
 * A SoftAP fast connect restored: the record set the fixed MCS it was saved
 * with (nrc_driver_ap_recovery(): the device's, the STA's uplink included),
 * from before a node control "mcs" changed it - or after, a later save
 * catching a value since changed again. The configuration's (NVS wifi_mcs
 * over the build's, wsio_node_mcs_keep()) is the node's: apply it again.
 * Both restore paths: softap_start() and wsio_node_relay_prepare().
 */
static void softap_restored_mcs(const WIFI_CONFIG *cfg)
{
	if (!cfg)
		return;
	if (nrc_wifi_set_mcs(cfg->mcs) != WIFI_SUCCESS)
		nrc_usr_print(TAG "softap restored: mcs %u not applied\n", (unsigned)cfg->mcs);
}

/*
 * wifi_start_softap_with_vif() needs the network index and country code of
 * *that* vif, and only wifi_init_with_vif() creates them. Initialising just
 * the STA vif is not enough: the SoftAP then fails with "CC index is invalid"
 * / "Fail to set sotftap config". hostapd sends one broadcast deauth as the
 * SoftAP comes up: the children of a previous run hear their parent forgot
 * them.
 */
static nrc_err_t softap_start_ap_rc(int vif, WIFI_CONFIG *cfg);

static nrc_err_t softap_start(int vif, WIFI_CONFIG *cfg)
{
	uint8_t rc = softap_diet(cfg);
	nrc_err_t st = softap_start_ap_rc(vif, cfg);

	softap_diet_end(cfg, rc);
	return st;
}

static nrc_err_t softap_start_ap_rc(int vif, WIFI_CONFIG *cfg)
{
#if defined(WSIO_BEACON_MCS)
	/* a restored SoftAP's too; kept over the restarts. The root's: the
	 * tree setting bcn_mcs_root (a change later at once, the tree
	 * service's) */
	uint8_t mcs = WSIO_BEACON_MCS;

	if (s_node.role == WSIO_ROLE_SOFTAP) {
		nrc_wsio_tree_cfg_t tc;

		nrc_wsio_tree_cfg_get(&tc);
		mcs = tc.bcn_mcs_root;
	}
	if (nrc_wifi_set_beacon_mcs(vif, (int8_t)mcs) != WIFI_SUCCESS ||
	    nrc_wifi_set_beacon_bw_1m(vif, true) != WIFI_SUCCESS)
		nrc_usr_print(TAG "softap beacon mcs %u not set (vif %d)\n", mcs, vif);
#endif
	if (wifi_init_with_vif(vif, cfg) != WIFI_SUCCESS) {
		nrc_usr_print(TAG "softap wifi init failed (vif %d)\n", vif);
		return NRC_FAIL;
	}
	if (nrc_wsio_tree_softap_restored(vif)) {
		/* The record restores max_num_sta as the SoftAP last ran it
		 * (wpas_ap_retent()), and each retent re-saves what the restore
		 * set: a record from a build that ran with the SDK default (30)
		 * carried it across every reboot, while a fresh start took
		 * cfg's. The limit is the app's: apply it to the running AP. */
		if (nrc_wifi_softap_set_max_num_sta(vif, cfg->max_num_sta) != WIFI_SUCCESS)
			nrc_usr_print(TAG "softap restored: max_num_sta %u not applied (vif %d)\n",
				      (unsigned)cfg->max_num_sta, vif);
		softap_restored_mcs(cfg);
		nrc_usr_print(TAG "softap fast connect recovery is done (vif %d, beacon interval %u TU, max_num_sta %u, mcs %u)\n",
			      vif, (unsigned)system_modem_api_get_beacon_interval(vif),
			      (unsigned)cfg->max_num_sta, (unsigned)cfg->mcs);
		return NRC_SUCCESS;
	}
	if (wifi_start_softap_with_vif(vif, cfg) != WIFI_SUCCESS) {
		nrc_usr_print(TAG "softap start failed (vif %d)\n", vif);
		return NRC_FAIL;
	}
	/* read back from the beacon manager, which is what hostapd's value
	 * reached - not our own config */
	nrc_usr_print(TAG "softap vif %d beacon interval %u TU (dtim %u)\n", vif,
		      (unsigned)system_modem_api_get_beacon_interval(vif),
		      (unsigned)cfg->dtim_period);
	return NRC_SUCCESS;
}

/*
 * A SoftAP of this node up (started, restarted or restored): its auth
 * control interval from its setting (the crowd's), narrower while few join
 * (nrc_wsio_tree_cfg_t dac_adapt; api_wifi.h
 * nrc_wifi_softap_set_auth_control_adapt()). Auth control off: nothing.
 */
static void softap_dac_adapt(int vif)
{
	nrc_wsio_tree_cfg_t tc;
	uint8_t on = 0;

	nrc_wsio_tree_cfg_get(&tc);
	if (tc.dac_adapt && nrc_wifi_get_enable_auth_control(vif, &on) == WIFI_SUCCESS && on &&
	    nrc_wifi_softap_set_auth_control_adapt(vif, true, 0, 0) != WIFI_SUCCESS)
		nrc_usr_print(TAG "softap auth control adaptation not started (vif %d)\n", vif);
}

/* a relay SoftAP's beacon interval, TU (nrc_wsio_tree_cfg_t
 * relay_beacon_interval_tu; 0: the tree's, cfg->bcn_interval). Another
 * value than the root's keeps a relay's own beacon TX from sitting on its
 * parent's TBTT: with the same interval the two drift together for many
 * beacons (clock offset only), and the half-duplex relay misses its
 * parent's beacons for that whole time - 24 in a row is a beacon-loss
 * disconnect. With 4096 TU against the root's 4000 the overlap slides 96 TU
 * a beacon: one or two lost beacons. Its children read it from the
 * beacons. */
static uint16_t relay_bi(uint16_t tree_bi)
{
	nrc_wsio_tree_cfg_t tc;

	nrc_wsio_tree_cfg_get(&tc);
	return tc.relay_beacon_interval_tu >= 15 ? tc.relay_beacon_interval_tu : tree_bi;
}

nrc_err_t wsio_node_root_softap(void)
{
	WIFI_CONFIG *cfg = s_node.wcfg;
	int vif = WSIO_ROLE_ROOT_AP_VIF;
	nrc_wsio_tree_cfg_t tc;

	if (softap_start(vif, cfg) != NRC_SUCCESS)
		return NRC_FAIL;
	/* the root answers every probe (nrc_wsio_tree_cfg_t presp_always) */
	nrc_wsio_tree_cfg_get(&tc);
	if (tc.presp_always) {
		nrc_presp_policy_t p;

		if (nrc_wifi_softap_get_presp_policy(vif, &p) == WIFI_SUCCESS) {
			p.mode = NRC_PRESP_MODE_ALWAYS;
			p.rate_cap = 20;
			p.ssid_filter = 1;
			if (nrc_wifi_softap_set_presp_policy(vif, &p) == WIFI_SUCCESS)
				nrc_usr_print(TAG "root probe responses: always\n");
		}
	}
	nrc_wsio_tree_root_age(cfg->bss_max_idle, cfg->bss_retry_cnt, -1);
	softap_dac_adapt(vif);
	print_mac("root ap", vif);
	return NRC_SUCCESS;
}

/* the application's first report: "out" unless it says otherwise */
__attribute__((weak)) int wsio_node_app_report_state(void)
{
	return WSIO_NODE_REPORT_OUT;
}

void wsio_node_relay_report_wait_set(uint16_t ms)
{
	s_node.report_wait_ms = ms;
}

uint16_t wsio_node_relay_report_wait_get(void)
{
	return s_node.report_wait_ms;
}

/*
 * A relay's first SoftAP start waits for the application's first report a
 * moment - the start (hostapd's enable: the setup, the SAE H2E password
 * element derived for the BSS) keeps the CPU for seconds at a priority far
 * above the application tasks, and the report that the root waits for (the
 * reboot event among it) went out only after it (HW: +3.7 s).
 */
static void relay_start_report_wait(void)
{
	static const char *const why[] = { "not out yet", "no root to report to",
					   "its send failed" };
	uint32_t t0 = nrc_wsio_now_ms(), t;
	int r;

	while ((r = wsio_node_app_report_state()) != WSIO_NODE_REPORT_OUT &&
	       r != WSIO_NODE_REPORT_SLOT && nrc_wsio_now_ms() - t0 < s_node.report_wait_ms)
		_delay_ms(100);
	t = nrc_wsio_now_ms() - t0;
	if (r == WSIO_NODE_REPORT_SLOT)
		nrc_usr_print(TAG "relay softap start after %u ms: the first report waits for its slot\n",
			      (unsigned)t);
	else if (r == WSIO_NODE_REPORT_OUT && t)
		nrc_usr_print(TAG "relay softap start after the first report: %u ms\n", (unsigned)t);
	else if (r != WSIO_NODE_REPORT_OUT)
		nrc_usr_print(TAG "relay softap start after %u ms without the first report (%s)\n",
			      (unsigned)t, r < 0 && -r < (int)(sizeof(why) / sizeof(why[0])) ?
			      why[-r] : why[0]);
}

/*
 * The relay SoftAP on the uplink's channel at the uplink's bandwidth (Smart
 * Connection's, the ops below), not the build's (a tree on a 1 MHz channel
 * got a 4 MHz SoftAP on that 1 MHz centre otherwise - an invalid channel),
 * at relay_bi() and BI + this node's offset (set right before, cleared on a
 * failure), the relay SSID. cfg's channel, bw, beacon interval and SSID go
 * back after the start: they are the joins' too. restart: the SoftAP was
 * stopped (softap_stop()), started again without the init.
 */
static nrc_err_t relay_softap_start(bool restart, uint16_t up_freq, uint8_t up_bw)
{
	WIFI_CONFIG *cfg = s_node.wcfg;
	int ap = WSIO_ROLE_RELAY_AP_VIF, sta = WSIO_ROLE_RELAY_STA_VIF;
	uint16_t tree_bi = cfg->bcn_interval, join_ch = cfg->channel;
	uint8_t join_bw = cfg->bw;
	bool first = !s_node.ap_freq;
	nrc_err_t st;
#if defined(WSIO_RELAY_SSID_OWN)
	uint8_t join_ssid[sizeof(cfg->ssid)];
#endif

	cfg->channel = up_freq;
	if (up_bw != cfg->bw)
		nrc_usr_print(TAG "relay softap at the uplink's %u MHz (build %u MHz)\n",
			      (unsigned)up_bw, (unsigned)cfg->bw);
	cfg->bw = up_bw;
	nrc_wifi_set_bi_offset(nrc_wsio_tree_relay_bi_offset(sta));
	cfg->bcn_interval = relay_bi(tree_bi);
#if defined(WSIO_RELAY_SSID_OWN)
	memcpy(join_ssid, cfg->ssid, sizeof(join_ssid));
	snprintf((char *)cfg->ssid, sizeof(cfg->ssid), "%s", NRC_WIFI_RELAY_SSID);
#endif
	if (restart) {
		uint8_t rc = softap_diet(cfg);

		st = wifi_start_softap_with_vif(ap, cfg) == WIFI_SUCCESS ? NRC_SUCCESS : NRC_FAIL;
		softap_diet_end(cfg, rc);
	} else {
		st = softap_start(ap, cfg);
	}
#if defined(WSIO_RELAY_SSID_OWN)
	memcpy(cfg->ssid, join_ssid, sizeof(join_ssid));
	if (st == NRC_SUCCESS)
		nrc_usr_print(TAG "relay softap ssid %s (join ssid %s)\n", NRC_WIFI_RELAY_SSID,
			      (char *)cfg->ssid);
#endif
	cfg->bcn_interval = tree_bi;
	cfg->channel = join_ch;
	cfg->bw = join_bw;
	if (st != NRC_SUCCESS) {
		nrc_wifi_set_bi_offset(0);
		nrc_usr_print(TAG "relay softap %s failed, Smart Connection starts it again\n",
			      restart ? "restart" : "start");
		s_node.ap_up = false;
		return NRC_FAIL;
	}
	s_node.ap_up = true;
	s_node.ap_freq = up_freq;
	softap_dac_adapt(ap);
	print_mac("relay ap", ap);
	nrc_usr_print(TAG "relay softap up on freq %u\n", up_freq);
	/* A beacon off at the power loss stays off, as for a SoftAP fast
	 * connect restored (wsio_node_relay_prepare()): a relay without
	 * children has no record to restore. */
	if (first)
		smart_connection_relay_restore(ap);
	return NRC_SUCCESS;
}

/* a relay SoftAP fast connect restored: started by this build? An older
 * firmware's record (the tree's beacon interval, before
 * the relay beacon interval and the relay SSID came) is not */
static bool relay_softap_matches(void)
{
	uint16_t want = relay_bi(s_node.wcfg->bcn_interval);
	/* the beacon manager's, what the restored BSS beacons at */
	uint16_t bi = system_modem_api_get_beacon_interval(WSIO_ROLE_RELAY_AP_VIF);

	if (!bi || !want || bi == want)
		return true;
	nrc_usr_print(TAG "restored softap beacon interval %u TU, this build's %u TU\n",
		      (unsigned)bi, (unsigned)want);
	return false;
}

/* a beacon Smart Connection switched off stays off over the restart
 * (nrc_wifi_softap_set_beacon() is sticky) */
static nrc_err_t relay_softap_restart(uint16_t freq, uint8_t bw)
{
	softap_stop(WSIO_ROLE_RELAY_AP_VIF);
	s_node.ap_up = false;
	return relay_softap_start(true, freq, bw);
}

/*
 * Smart Connection's calls (smart_connection_softap_ops_t, its scan task).
 * start: the uplink is up on freq. A SoftAP fast connect restored runs
 * already (wsio_node_relay_prepare()): kept, unless an older firmware's
 * record started it (its SSID / beacon interval) or it runs on another
 * channel - restarted then. The first start of a role start waits for the
 * application's first report a moment (relay_start_report_wait()).
 */
static nrc_err_t relay_ops_start(void *ctx, uint16_t freq, uint8_t bw)
{
	uint16_t cur = 0;

	(void)ctx;
	if (s_node.ap_up) {
		if (s_node.ap_check) {
			s_node.ap_check = false;
			if (!relay_softap_matches()) {
				nrc_usr_print(TAG "restored softap is not this build's, restarting it\n");
				return relay_softap_restart(freq, bw);
			}
		}
		if (nrc_wifi_get_channel_freq(WSIO_ROLE_RELAY_AP_VIF, &cur) == WIFI_SUCCESS && cur &&
		    cur != freq) {
			nrc_usr_print(TAG "restored softap on %u, the uplink on %u: restarting it "
				      "(%u children)\n", cur, freq,
				      (unsigned)nrc_wifi_softap_get_sta_num(WSIO_ROLE_RELAY_AP_VIF));
			return relay_softap_restart(freq, bw);
		}
		s_node.ap_freq = freq;
		return NRC_SUCCESS;
	}
	if (s_node.report_due) {
		s_node.report_due = false;
		relay_start_report_wait();
	}
	return relay_softap_start(false, freq, bw);
}

static nrc_err_t relay_ops_stop(void *ctx)
{
	(void)ctx;
	softap_stop(WSIO_ROLE_RELAY_AP_VIF);
	s_node.ap_up = false;
	return NRC_SUCCESS;
}

/* Smart Connection rejoined on another channel (the new parent's): the
 * SoftAP does not follow the STA vif. Our children see us disappear
 * briefly and re-attach (they treat it like any parent loss). */
static nrc_err_t relay_ops_move(void *ctx, uint16_t freq, uint8_t bw)
{
	(void)ctx;
	return relay_softap_restart(freq, bw);
}

static const smart_connection_softap_ops_t s_relay_ops = {
	.start = relay_ops_start,
	.stop = relay_ops_stop,
	.move = relay_ops_move,
};

void wsio_node_relay_softap(void)
{
	/* a SoftAP fast connect restored has no wait */
	s_node.report_due = !s_node.ap_up && s_node.report_wait_ms;
	smart_connection_set_softap_ops(&s_relay_ops, NULL);
}

nrc_err_t wsio_node_relay_prepare(void)
{
	int ap = WSIO_ROLE_RELAY_AP_VIF, sta = WSIO_ROLE_RELAY_STA_VIF;

	/* 4-address framing must be on before association */
	if (nrc_wsio_relay_enable(true) != NRC_SUCCESS)
		return NRC_FAIL;
	if (!nrc_wsio_tree_softap_restored(ap))
		return NRC_SUCCESS;
	/* A restored relay SoftAP is up already, with its children, also while
	 * the uplink is not (an orphan restore). It started with the saved
	 * beacon period stretch; its channel is the one to compare the
	 * uplink's with. A beacon that was off at the power loss stays off
	 * (Smart Connection decides: nobody restored, still managed). */
	smart_connection_relay_restore(ap);
	s_node.ap_up = true;
	s_node.ap_check = true;
	if (nrc_wifi_get_channel_freq(ap, &s_node.ap_freq) != WIFI_SUCCESS)
		s_node.ap_freq = 0;
	softap_dac_adapt(ap);
	softap_restored_mcs(s_node.wcfg);
#if defined(WSIO_BEACON_MCS)
	/* softap_start() sets it before the restore there; this restore is the
	 * fast connect's alone, which beaconed at the default (MCS 10) */
	if (nrc_wifi_set_beacon_mcs(ap, WSIO_BEACON_MCS) != WIFI_SUCCESS ||
	    nrc_wifi_set_beacon_bw_1m(ap, true) != WIFI_SUCCESS)
		nrc_usr_print(TAG "softap beacon mcs %u not set (vif %d)\n", WSIO_BEACON_MCS, ap);
#endif
	print_mac("relay ap", ap);
	nrc_usr_print(TAG "relay softap restored on freq %u, mcs %u\n", s_node.ap_freq,
		      s_node.wcfg ? (unsigned)s_node.wcfg->mcs : 0u);
	/* Fast connect restored the SoftAP but not the uplink: the children
	 * are back on us long before Smart Connection's join. Hop -1 on its
	 * beacon now, not the hop they heard before. */
	if (nrc_wifi_get_state(sta) != WIFI_STATE_CONNECTED) {
		smart_connection_param_t p;

		nrc_wsio_tree_sc_param(&p);
		p.vif = sta;
		p.ap_vif = ap;
		p.role = SC_ROLE_ROAMER;
		smart_connection_advertise_orphan(&p);
	}
	return NRC_SUCCESS;
}

/* every station of the relay SoftAP deauthenticated (before its stop, which
 * would leave them to their beacon loss) */
void relay_children_deauth(int ap)
{
	STA_LIST *l = pvPortMalloc(sizeof(*l));
	char s[18];
	int i, n = 0;

	if (!l || nrc_wifi_softap_get_sta_list(ap, l, sizeof(*l)) != WIFI_SUCCESS) {
		nrc_usr_print(TAG "provisioning: station list not read, the softap stop drops them\n");
		if (l)
			vPortFree(l);
		return;
	}
	for (i = 0; i < MAX_STA_CONN_NUM; i++) {
		const uint8_t *m = l->sta[i].addr;

		if (!l->sta[i].aid || !(m[0] | m[1] | m[2] | m[3] | m[4] | m[5]))
			continue;
		snprintf(s, sizeof(s), "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4],
			 m[5]);
		if (nrc_wifi_softap_deauthenticate(ap, s) == WIFI_SUCCESS)
			n++;
	}
	vPortFree(l);
	nrc_usr_print(TAG "provisioning: %d child(ren) deauthenticated\n", n);
}

#endif /* INCLUDE_WSIO */
