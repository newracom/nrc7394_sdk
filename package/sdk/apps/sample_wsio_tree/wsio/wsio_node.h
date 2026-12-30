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
 * The steps of a WSIO tree node, on wifi_common's Wi-Fi configuration
 * (WIFI_CONFIG from wifi_user_config.h, then NVS) and the SDK's WSIO node
 * helpers (api_wsio_tree.h): sample_wsio_tree (multi_role_wsio.c) and
 * sample_wsio run their role with them:
 *
 *   root:   wsio_node_init() -> wsio_node_root_softap() -> tree service ->
 *           wsio_node_sc_start(SC_ROLE_ROOT)
 *   relay:  wsio_node_init() -> wsio_node_relay_prepare() ->
 *           wsio_node_sta_init() -> tree service ->
 *           wsio_node_sc_start(SC_ROLE_ROAMER) -> wsio_node_uplink_wait() ->
 *           (the application's layer) -> wsio_node_relay_softap()
 *   leaf:   the relay's without the SoftAP steps
 *   loop:   nrc_wsio_tree_node_tick(), the events
 *           (nrc_wsio_tree_register_event_cb()) to wsio_node_uplink_drop()
 *
 * The uplink is Smart Connection's from the first join on
 * (smart_connection_set_network() in wsio_node_sc_start()): the first join,
 * a fast connect restore's channel, every rejoin and roam, the parent's
 * channel switch, and a relay's SoftAP through the ops wsio_node_relay_softap()
 * hands it (started on the uplink's channel, moved after a rejoin elsewhere).
 */

#ifndef __WSIO_NODE_H__
#define __WSIO_NODE_H__

#include "nrc_sdk.h"
#include "wifi_config.h"
#include "wifi_config_setup.h"	/* WIFI_CONFIG */
#include "smart_conn_console.h"	/* SC_CONSOLE_SIG_MIN_LO / _HI (checked below) */
#include "wsio_role.h"

#if defined(INCLUDE_WSIO)

/* The node's Wi-Fi configuration in wcfg (it has to outlive the node), the
 * tree's L2 settings (nrc_wsio_tree_node_start()), the role check of what fast
 * connect restored, and for a relay or leaf the discovery settings (the
 * spread, Smart Connection's dynamic relay). First of all. */
nrc_err_t wsio_node_init(WIFI_CONFIG *wcfg, int role);

/* root: its SoftAP on WSIO_ROLE_ROOT_AP_VIF (or the one fast connect
 * restored), the tree table age */
nrc_err_t wsio_node_root_softap(void);

/* relay, before its uplink: 4-address on, a SoftAP fast connect restored
 * kept as Smart Connection left it (and hop -1 on it while the uplink is
 * not back) */
nrc_err_t wsio_node_relay_prepare(void);
/* relay / leaf: the uplink STA vif's Wi-Fi init and beacon-loss detection */
nrc_err_t wsio_node_sta_init(void);
/* Smart Connection on the role's vifs with the tree's parameters
 * (nrc_wsio_tree_sc_param()) and this node's (NVS sig_min / sig_margin /
 * dead-band, the roam timeout by security, the build's switches); a relay /
 * leaf with the node's network: Smart Connection joins (an active scan for
 * the SSID - the first after power-up waits the spread's U(0, d_boot_s),
 * the UMAC's -, the best RSSI joined by its BSSID and channel, again after
 * a back-off until a join holds), or takes the link fast connect restored */
nrc_err_t wsio_node_sc_start(smart_connection_role_t role);
/* relay / leaf: until the uplink is up (Smart Connection's first join).
 * Blocks. */
void wsio_node_uplink_wait(void);
/* relay: its SoftAP's ops to Smart Connection, which starts it on the
 * uplink's channel at BI + its offset (a running one, fast connect's, is
 * kept) - after the first report, at most the wait below - and moves it
 * after a rejoin on another channel */
void wsio_node_relay_softap(void);

/* NRC_WSIO_TREE_EVT_UPLINK_DEAD: the fast connect record erased and the link
 * dropped - Smart Connection joins again */
void wsio_node_uplink_drop(void);

/* The root's MCS control (api_canopy.h NRC_CANOPY_NCTRL_MCS; arg 0..7, 10 or
 * _RC) kept: the configuration's MCS for the next SoftAP start, NVS wifi_rc /
 * wifi_mcs for the next boot (the configuration reads them over the build's).
 * The running vifs are the SDK's to set (the control's default). */
void wsio_node_mcs_keep(uint8_t arg);

/*
 * Provisioning (a relay / leaf): Smart Connection stopped (NRC_FAIL, nothing
 * else done, when it cannot stop yet - try again), a relay's children
 * deauthenticated and its SoftAP stopped, the uplink's fast connect record
 * erased and the link dropped. The node runs nothing on the air until its
 * start runs again (wsio_node_init() with the new settings, then the role's
 * steps), which sets the configuration's scan list on the uplink. The tree
 * service keeps running: with no uplink and no SoftAP it sends nothing.
 */
nrc_err_t wsio_node_provision_stop(void);

/*
 * The application's first report on this uplink (WSIO_NODE_REPORT_*): weak,
 * the application overrides it; the default says "out" (no wait). A relay's
 * first SoftAP start waits for it at most the wait below (the start holds
 * the CPU for seconds above the application tasks); why it is not out goes
 * to the log when the wait runs out.
 */
#define WSIO_NODE_REPORT_OUT		1
#define WSIO_NODE_REPORT_SLOT		2	/* held for its slot: no wait */
#define WSIO_NODE_REPORT_PENDING	0
#define WSIO_NODE_REPORT_NO_DEST	(-1)	/* no root to report to */
#define WSIO_NODE_REPORT_SEND_ERR	(-2)	/* its send failed */
int wsio_node_app_report_state(void);
/* that wait, ms, at run time (not saved); 0: none, the start at once */
#define WSIO_NODE_RELAY_REPORT_WAIT_DEFAULT_MS	3000
void wsio_node_relay_report_wait_set(uint16_t ms);
uint16_t wsio_node_relay_report_wait_get(void);

/* what this start set (CTRL CFG's status): the uplink's beacon-loss
 * detection in beacons (0: off; wsio_node_sta_init()), fast connect on the
 * joins, the SoftAP's BSS max idle (s; the relay's, the root's) */
uint8_t wsio_node_bmt(void);
bool wsio_node_fast_connect(void);
uint32_t wsio_node_bss_max_idle(void);

/* the node's own saved settings outside the tree's table (CTRL CFG): the
 * NVS keys the next boot's configuration reads over the build's -
 * fast_connect (0 / 1; none: NRC_WIFI_FAST_CONNECT) and max_num_sta (its
 * SoftAP's children, 1..MAX_STA; none: MAX_STA). get: false none saved;
 * set: -1 erases (the build's), returns 0, -1 out of range, -2 NVS */
#define WSIO_NODE_NV_FAST_CONNECT	0
#define WSIO_NODE_NV_MAX_NUM_STA	1
#define WSIO_NODE_NV_N			2
bool wsio_node_nv_get(int which, int32_t *v);
int wsio_node_nv_set(int which, int32_t v);

/* ---- this node's settings in NVS (consoles, CTRL) ------------------------- */

/*
 * Smart Connection's own, the same keys as before (api_smart_conn.h
 * smart_connection_tuning_*(): set, saved, read): its roam thresholds and
 * dead-band (wsio_node_sc_start() loads them), and the parent discovery of
 * a relay / leaf (NRC_WSIO_TREE_DISC_*, the tree setting disc_mode; NVS over it):
 * ACTIVE / ACTIVE_DYN turn the spread on (the first join's scans spread, a
 * relay SoftAP spreads its probe responses), ACTIVE_DYN also the relay
 * beacon off (bp); the jitter of the first scan after power-up / a loss, s
 * (the spread's d_boot_s / d_rejoin_s), from the next boot.
 */
#define NVS_SC_SIG_MIN		SC_NVS_SIG_MIN		/* int8, dBm: scsigmin */
#define NVS_SC_SIG_MARGIN	SC_NVS_SIG_MARGIN	/* int8, dB: scsigmargin */
#define NVS_SC_DEADBAND		SC_NVS_DEADBAND		/* int8, dB: scdead */
#define NVS_WSIO_DISC		SC_NVS_DISC		/* u8: NRC_WSIO_TREE_DISC_* */
#define NVS_WSIO_DBOOT		SC_NVS_DBOOT		/* u16, s */
#define NVS_WSIO_DREJOIN	SC_NVS_DREJOIN		/* u16, s */
/* what a remote or console sig_min may be set to (a typo like -30 refused):
 * Smart Connection's one range, the tree setting sig_min's too */
#define WSIO_SC_SIG_MIN_LO	SC_TUNING_SIG_MIN_LO	/* -95 */
#define WSIO_SC_SIG_MIN_HI	SC_TUNING_SIG_MIN_HI	/* -50 */
/* the console's "scsigmin" checks its own copy (wifi_common/smart_conn_console.h) */
_Static_assert(SC_CONSOLE_SIG_MIN_LO == SC_TUNING_SIG_MIN_LO &&
	       SC_CONSOLE_SIG_MIN_HI == SC_TUNING_SIG_MIN_HI,
	       "scsigmin's range is not Smart Connection's sig_min range");
/*
 * The first join of a relay / leaf scans every channel on a clean boot (no
 * fast connect record restored, after provisioning) and the tree's channel
 * (NRC_WIFI_CHANNEL) on a fast connect boot. NVS wsio_scanpin (u8; console
 * wsioscan) 1: NRC_WIFI_CHANNEL on a clean boot too, 0: every channel; none:
 * the build's WSIO_NODE_SCAN_PIN (0). From the next boot.
 */
#define NVS_WSIO_SCANPIN	"wsio_scanpin"
bool node_scan_pin_get(bool *saved);
bool node_scan_pin_set(int v);
#define WSIO_NODE_D_BOOT_DEFAULT_S	30
#define WSIO_NODE_D_REJOIN_DEFAULT_S	10

#endif /* INCLUDE_WSIO */
#endif /* __WSIO_NODE_H__ */
