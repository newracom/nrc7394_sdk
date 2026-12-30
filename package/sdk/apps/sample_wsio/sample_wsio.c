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
 * sample_wsio: L2-only (no IP) softap / relay / station tree using WSIO.
 *
 *   softap  : SoftAP on vif 0, WSIO tree root (node table, queries)
 *   relay   : STA on vif 1 (uplink) + SoftAP on vif 0 on the uplink channel,
 *             WSIO two-port forwarder, tree node
 *   station : STA on vif 0, tree node (leaf)
 *
 * One image for every role. Role selection: NVS key "wsio_role" (u8:
 * 0 softap, 1 station, 2 relay; console "role <name>", then reboot) if
 * present, otherwise relay. SSID/security/channel/beacon timing come from
 * wifi_user_config.h / NVS as usual (nrc_wifi_set_config); the station
 * ceiling, heap and Smart Connection from .config. All SoftAPs use the same
 * SSID so a node can join any parent.
 *
 * The role runs here, in sample_wsio_tree's order, on the node steps
 * of sample_wsio_tree/wsio/wsio_node.c (Wi-Fi config, Smart Connection's
 * start with the node's network, the relay SoftAP's ops) and the tree
 * service's node part (api_wsio_tree.h): root - SoftAP, tree service, Smart
 * Connection hop 0; relay / leaf - tree service, Smart Connection (the
 * first join and every rejoin, a relay's SoftAP on the uplink's channel),
 * then the loop: the WSIO tick and its events.
 *
 * Reporting is event-driven and an idle tree sends no tree frame: a node
 * reports when it starts and when its uplink, path or root changes, a relay
 * tells the root which stations left its SoftAP, and the root treats any
 * WSIO frame from (or relayed for) a node as proof that it is alive, aging
 * out what it no longer hears. "wsio tree" prints the root's table; "wsio
 * tree query" re-collects it, one answer per relay (docs/wsio.md, "Tree
 * service").
 *
 * Console:  wsio tree [query]|query <mac>|age|svc|forget|stats|ping <mac>|
 *           info <mac>; with make WSIO_DIAG_CLI=1 also poll|qmode|dfail|
 *           stats clear|send <mac>                                   (SDK)
 *           scgrace|scweak|scscore|scrssi|scrssioff|scrssiclear|scsigmin|
 *           scsigmargin|scdead|scfind                (smart_conn_console.c)
 *           wsiodisc|wsiojit|wsioscan                        (wsio_console.c)
 *           role [softap|relay|station]                             (this app)
 */

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "util_cmd.h"
#include "wsio_node.h"

#define TAG "[WSIO-APP] "

/* the role of a node whose NVS has none */
#define WSIO_ROLE WSIO_ROLE_RELAY
/* the loop's period */
#define NODE_LOOP_MS	500

static nrc_err_t start_softap(void)
{
	if (wsio_node_root_softap() != NRC_SUCCESS ||
	    nrc_wsio_tree_start(true, -1, WSIO_ROLE_ROOT_AP_VIF) != NRC_SUCCESS)
		return NRC_FAIL;
	return wsio_node_sc_start(SC_ROLE_ROOT);
}

static nrc_err_t start_node(int role)
{
	int sta = wsio_role_sta_vif(role);
	bool relay = role == WSIO_ROLE_RELAY;

	if ((relay && wsio_node_relay_prepare() != NRC_SUCCESS) ||
	    wsio_node_sta_init() != NRC_SUCCESS)
		return NRC_FAIL;
	if (nrc_wsio_tree_start(false, sta, relay ? WSIO_ROLE_RELAY_AP_VIF : -1) != NRC_SUCCESS)
		return NRC_FAIL;
	if (wsio_node_sc_start(SC_ROLE_ROAMER) != NRC_SUCCESS)
		return NRC_FAIL;
	wsio_node_uplink_wait();
	if (relay)
		wsio_node_relay_softap();	/* Smart Connection starts it */
	return NRC_SUCCESS;
}

/* the tree service's uplink events (nrc_wsio_tree_node_tick()) */
static void node_event(nrc_wsio_tree_event_t ev, void *ctx)
{
	nrc_wsio_tree_evt_info_t info;

	(void)ctx;
	if (!nrc_wsio_tree_get_event_info(&info))
		return;
	/* a new parent: Smart Connection moves the relay SoftAP */
	if (ev == NRC_WSIO_TREE_EVT_UPLINK_DEAD)
		wsio_node_uplink_drop();
}

/*
 * This sample's tree settings, as it ran before they were the SDK's (its
 * defaults are sample_wsio_tree's tested tree): passive discovery, no
 * Rescue Probe, the UMAC's scan dwell, the root's probe response offload,
 * the relay at the tree's beacon interval, the SDK's beacon-loss time and
 * keep-alive, no acked uplink, no report heartbeat.
 */
static void sample_cfg(void)
{
	nrc_wsio_tree_cfg_t c;

	nrc_wsio_tree_cfg_get(&c);
	c.disc_mode = NRC_WSIO_TREE_DISC_PASSIVE;
	c.rp = false;
	c.active_dwell_ms = 0;
	c.presp_always = false;
	c.relay_beacon_interval_tu = 0;
	c.acked_uplink = false;
	c.beacon_loss_min_ms = 0;
	c.keep_alive_max_s = 0;
	c.heartbeat_s = 0;
	if (nrc_wsio_tree_cfg_set(&c) != NRC_SUCCESS)
		nrc_usr_print(TAG "tree settings not set\n");
}

void user_init(void)
{
	/* the node's Wi-Fi config: it outlives this call */
	static WIFI_CONFIG wcfg;
	int role = wsio_role_load(WSIO_ROLE_KEY_WSIO_ROLE, WSIO_ROLE);
	nrc_err_t rc = NRC_FAIL;

	nrc_usr_print(TAG "starting as %s (build default %s)\n",
		      wsio_role_name(role), wsio_role_name(WSIO_ROLE));
	sample_cfg();
	if (wsio_node_init(&wcfg, role) == NRC_SUCCESS)
		rc = role == WSIO_ROLE_SOFTAP ? start_softap() : start_node(role);
	nrc_usr_print(TAG "%s %s\n", wsio_role_name(role), rc == NRC_SUCCESS ? "up" : "FAILED");
	if (rc != NRC_SUCCESS || role == WSIO_ROLE_SOFTAP)
		return;
	if (nrc_wsio_tree_register_event_cb(node_event, NULL) != NRC_SUCCESS)
		nrc_usr_print(TAG "uplink events not taken (no callback slot)\n");
	for (;;) {
		nrc_wsio_tree_node_tick();
		_delay_ms(NODE_LOOP_MS);
	}
}

/* ------------------------------------------------------------------------- */

static int cmd_role(cmd_tbl_t *t, int argc, char *argv[])
{
	(void)t;
	if (argc < 2) {
		nrc_usr_print(TAG "role %s (" WSIO_ROLE_NAMES ", or 0|1|2); 'role <name>' saves "
			      "to NVS, then reboot\n",
			      wsio_role_name(wsio_role_load(WSIO_ROLE_KEY_WSIO_ROLE, WSIO_ROLE)));
		return CMD_RET_SUCCESS;
	}
#if defined(SUPPORT_NVS_FLASH)
	{
		int v = wsio_role_parse(argv[1]);
		int rc = v < 0 ? -2 : wsio_role_save(WSIO_ROLE_KEY_WSIO_ROLE, v);

		if (rc == -2) {
			nrc_usr_print(TAG "bad role\n");
			return CMD_RET_FAILURE;
		}
		if (rc != 0) {
			nrc_usr_print(TAG "nvs write failed\n");
			return CMD_RET_FAILURE;
		}
		nrc_usr_print(TAG "role %s saved, reboot to apply\n", wsio_role_name(v));
	}
#else
	nrc_usr_print(TAG "NVS not available: the role is %s\n", wsio_role_name(WSIO_ROLE));
#endif
	return CMD_RET_SUCCESS;
}

CMD_MAND(role,
	 cmd_role,
	 "WSIO sample role",
	 "role [" WSIO_ROLE_NAMES "]");


