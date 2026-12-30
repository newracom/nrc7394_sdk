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

/* sample_smart_conn WSIO build: the "smartconn" console command. */

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "FreeRTOS.h"
#include "util_cmd.h"

#include "multi_role_wsio_app_i.h"
#include "multi_role_collector.h"

#include "multi_role_fwid.h"
#include "multi_role_fota.h"

/* test build: the field diagnostics (multi_role_wsio_app.h) - [s]: the
 * answers' jitter (default 0 for one node, MR_DIAG_JITTER_S for all) */
#define MR_USAGE_DIAG \
	"   ctrl <mac>|all scinfo|stat [s] | ctrl <mac>|all sigmin <dBm>|0 [s]\n" \
	"   ctrl <mac>|all|bc cfg get [<key>|<id> ...] | ctrl <mac>|all|bc cfg set <key>|<id> <v> ...\n"
/* test build (multi_role_fwid.h): the board number, the EPD, FOTA */
#define MR_USAGE_TEST \
	"   summary | sumper <s> | find <board>|<mac> [off] | epdno [<n>|0] | epd | clean [noreboot] |\n" \
	"   relaywait [<ms>] | fota ... (smartconn fota help)\n"
#if WSIO_DIAG_CLI
#define MR_USAGE \
	"smartconn status [<page>|csv|clear] | ping [<mac>|root] [cnt] [len] | report | rspread [<ms>] |\n" \
	"   log [on|off] | ctrl <mac>|all on|off|get|reboot|clean [noreboot] | kick <mac>|all-stale |\n" \
	"   prov begin|end | lprobe [on|off]\n" \
	MR_USAGE_DIAG MR_USAGE_TEST
#define MR_HELP \
	"smartconn status [<page>|csv|clear]|summary|ping [<mac>|root] [cnt] [len]|report|rspread [<ms>]|" \
	"log [on|off]|ctrl <mac>|all on|off|get|reboot|clean [noreboot]|scinfo|stat [s]|sigmin <dBm> [s]|" \
	"cfg get|set ...|kick <mac>|all-stale|prov begin|end|lprobe [on|off]|find <board>|<mac> [off]|sumper <s>|" \
	"epdno [<n>]|epd|clean [noreboot]|fota ..."
#else
#define MR_USAGE \
	"smartconn status [<page>|csv|clear] | ping [<mac>|root] [cnt] [len] | report | rspread [<ms>] |\n" \
	"   ctrl <mac>|all on|off|get|reboot|clean [noreboot] | kick <mac>|all-stale | prov begin|end |\n" \
	"   lprobe [on|off]\n" \
	MR_USAGE_DIAG MR_USAGE_TEST
#define MR_HELP \
	"smartconn status [<page>|csv|clear]|summary|ping [<mac>|root] [cnt] [len]|report|rspread [<ms>]|" \
	"ctrl <mac>|all on|off|get|reboot|clean [noreboot]|scinfo|stat [s]|sigmin <dBm> [s]|" \
	"cfg get|set ...|kick <mac>|all-stale|prov begin|end|lprobe [on|off]|find <board>|<mac> [off]|sumper <s>|" \
	"epdno [<n>]|epd|clean [noreboot]|fota ..."
#endif

/* "smartconn epdno [<n>|0]": the board number (NVS epd_no; 0 deletes it),
 * shown on the EPD and reported to the root; every role, any time */
static int cli_epdno(int argc, char *argv[])
{
	if (argc > 2) {
		char *end;
		unsigned long n = strtoul(argv[2], &end, 0);

		if (*end || n > 0xFFFF) {
			nrc_usr_print(TAG "epdno: 0..65535\n");
			return CMD_RET_FAILURE;
		}
		if (multi_role_epd_no_set((uint16_t)n) != NRC_SUCCESS) {
			nrc_usr_print(TAG "epdno: NVS write failed\n");
			return CMD_RET_FAILURE;
		}
		multi_role_epd_kick();
	}
	nrc_usr_print(TAG "board %u (nvs epd_no %u)\n", multi_role_board_no(), multi_role_epd_no());
	return CMD_RET_SUCCESS;
}
/* The role: the vendor's NVS "system_role" ("nvs set system_role
 * softap|station|relay", then reboot; multi_role_wsio.c). */

/* a tree setting's id (CTRL CFG): its key name, or a number (a status id
 * 0x80..); -1 none */
static int cli_cfg_id(const char *s)
{
	nrc_wsio_tree_cfg_key_info_t ki;
	char *end;
	long v = strtol(s, &end, 0);
	int i;

	if (!*end && v >= 0 && v <= 0xFF)
		return (int)v;
	for (i = 0; nrc_wsio_tree_cfg_key_info(i, &ki); i++) {
		if (!strcmp(ki.key, s))
			return ki.id;
	}
	return -1;
}

/* "ctrl <target> cfg get|set ..." into b (multi_role_wsio_app.h CFG), as
 * many items as one job's body holds; 0 or -1 (printed) */
static int cli_cfg_body(int argc, char *argv[], uint8_t *b, uint16_t *len)
{
	bool set = !strcmp(argv[4], "set");
	uint16_t l = MR_CTRL_CFG_LEN;
	char *end;
	int i, id;
	long v;

	memset(b, 0, MR_CTRL_CFG_LEN);
	b[3] = set ? MR_CFG_SET : MR_CFG_GET;
	/* the answers spread: "all" as the diagnostics; "bc" the node's default */
	b[5] = strcmp(argv[2], "all") ? 0 : MR_DIAG_JITTER_S;
	for (i = 5; i < argc; i += set ? 2 : 1) {
		id = cli_cfg_id(argv[i]);
		if (id < 0 || (set && i + 1 >= argc) ||
		    l + (set ? MR_CFG_SET_ITEM_LEN : 1) > NRC_WSIO_TREE_CTRL_BODY_MAX)
			goto usage;
		b[l++] = (uint8_t)id;
		if (set) {
			v = strtol(argv[i + 1], &end, 0);
			if (*end)
				goto usage;
			b[l++] = (uint8_t)((uint32_t)v >> 24);
			b[l++] = (uint8_t)((uint32_t)v >> 16);
			b[l++] = (uint8_t)((uint32_t)v >> 8);
			b[l++] = (uint8_t)v;
		}
	}
	if (set && l == MR_CTRL_CFG_LEN)
		goto usage;
	*len = l;
	return 0;
usage:
	nrc_usr_print(TAG "ctrl cfg: get [<key>|<id> ...] (none: all; at most %d), set <key>|<id> <v> "
		      "... (at most %d)\n", NRC_WSIO_TREE_CTRL_BODY_MAX - MR_CTRL_CFG_LEN,
		      (NRC_WSIO_TREE_CTRL_BODY_MAX - MR_CTRL_CFG_LEN) / MR_CFG_SET_ITEM_LEN);
	return -1;
}

/* "smartconn ctrl <mac>|all on|off|get" (root): the command runner (multi_role_ctrl.c);
 * "all" is every entry of the status table, one unicast each; "bc" (cfg
 * only) one broadcast, no ACK */
static int cli_ctrl(int argc, char *argv[])
{
	uint8_t one[6], (*list)[6] = NULL;
	uint8_t cb[NRC_WSIO_TREE_CTRL_BODY_MAX];
	struct multi_role_node rows[8];
	multi_role_col_stats_t cs;
	uint8_t op, arg = 0;
	uint16_t start = 0, k = 0, max, cl = 0;
	int i, n, rc, jitter = -1;
	bool diag = false, cfg = false;
	char *end;

	if (!MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
		nrc_usr_print(TAG "ctrl: root only\n");
		return CMD_RET_FAILURE;
	}
	if (argc < 4) {
		nrc_usr_print(MR_USAGE);
		return CMD_RET_FAILURE;
	}
	if (!strcmp(argv[3], "on") || !strcmp(argv[3], "off")) {
		op = MR_CTRL_OP_SET;
		arg = !strcmp(argv[3], "on");
	} else if (!strcmp(argv[3], "get")) {
		op = MR_CTRL_OP_GET;
#if defined(INCLUDE_CANOPY)
	} else if (!strcmp(argv[3], "reboot")) {
		op = MR_CTRL_OP_REBOOT;
	} else if (!strcmp(argv[3], "clean")) {
		op = MR_CTRL_OP_CLEAN;
		if (argc > 4 && !strcmp(argv[4], "noreboot"))
			arg = MR_CTRL_CLEAN_F_NOREBOOT;
#endif
	} else if (!strcmp(argv[3], "scinfo") || !strcmp(argv[3], "stat")) {
		op = !strcmp(argv[3], "stat") ? MR_CTRL_OP_STAT : MR_CTRL_OP_SCINFO;
		diag = true;
		if (argc > 4)
			jitter = (int)strtol(argv[4], &end, 0);
	} else if (!strcmp(argv[3], "sigmin") && argc > 4) {
		long v = strtol(argv[4], &end, 0);

		if (*end || (v && (v < MR_SIGMIN_LO || v > MR_SIGMIN_HI))) {
			nrc_usr_print(TAG "ctrl sigmin: %d..%d dBm, 0 the built-in value\n",
				      MR_SIGMIN_LO, MR_SIGMIN_HI);
			return CMD_RET_FAILURE;
		}
		op = MR_CTRL_OP_SIGMIN;
		arg = (uint8_t)(int8_t)v;
		diag = true;
		if (argc > 5)
			jitter = (int)strtol(argv[5], &end, 0);
	} else if (!strcmp(argv[3], "cfg") && argc > 4 &&
		   (!strcmp(argv[4], "get") || !strcmp(argv[4], "set"))) {
		if (cli_cfg_body(argc, argv, cb, &cl))
			return CMD_RET_FAILURE;
		op = MR_CTRL_OP_CFG;
		cfg = true;
	} else {
		nrc_usr_print(MR_USAGE);
		return CMD_RET_FAILURE;
	}
	if (jitter > 255) {
		nrc_usr_print(TAG "ctrl: jitter 0..255 s\n");
		return CMD_RET_FAILURE;
	}
	if (jitter < 0)
		jitter = strcmp(argv[2], "all") ? 0 : MR_DIAG_JITTER_S;
	if (multi_role_ctrl_busy()) {
		nrc_usr_print(TAG "ctrl: a command is running\n");
		return CMD_RET_FAILURE;
	}
	if (cfg && !strcmp(argv[2], "bc")) {
		rc = multi_role_ctrl_start_cfg(NULL, 0, cb, cl);
		if (!rc)
			nrc_usr_print(TAG "ctrl cfg %s broadcast (seq %u)\n", argv[4],
				      (unsigned)(cb[1] << 8 | cb[2]));
	} else if (strcmp(argv[2], "all")) {
		if (!nrc_wsio_mac_parse(argv[2], one)) {
			nrc_usr_print(MR_USAGE);
			return CMD_RET_FAILURE;
		}
		rc = cfg ? multi_role_ctrl_start_cfg((const uint8_t (*)[6])one, 1, cb, cl) :
		     diag ? multi_role_ctrl_start_diag((const uint8_t (*)[6])one, 1, op, arg,
						       (uint8_t)jitter) :
		     multi_role_ctrl_start((const uint8_t (*)[6])one, 1, op, arg);
	} else {
		/* every entry, a page at a time (no copy of the whole table) */
		(void)multi_role_col_snapshot_range(0, 0, rows, &cs);
		if (!cs.n) {
			nrc_usr_print(TAG "ctrl: no node in the table\n");
			return CMD_RET_FAILURE;
		}
		max = cs.n;
		list = pvPortMalloc((size_t)max * 6);
		if (!list) {
			nrc_usr_print(TAG "ctrl: no memory\n");
			return CMD_RET_FAILURE;
		}
		while (k < max && (n = multi_role_col_snapshot_range(start, 8, rows, &cs)) > 0) {
			for (i = 0; i < n && k < max; i++)
				memcpy(list[k++], rows[i].mac, 6);
			start = (uint16_t)(start + n);
		}
		rc = cfg ? multi_role_ctrl_start_cfg((const uint8_t (*)[6])list, k, cb, cl) :
		     diag ? multi_role_ctrl_start_diag((const uint8_t (*)[6])list, k, op, arg,
						       (uint8_t)jitter) :
		     multi_role_ctrl_start((const uint8_t (*)[6])list, k, op, arg);
		vPortFree(list);
	}
	if (rc != 0) {
		nrc_usr_print(TAG "ctrl: %s\n", rc == -1 ? "a command is running" :
			      rc == -2 ? "no target" : "no memory");
		return CMD_RET_FAILURE;
	}
	return CMD_RET_SUCCESS;
}

/* one MAC of "smartconn kick": deauthenticate it on the root SoftAP (a node
 * already gone is not associated: the deauth fails, the entry goes anyway)
 * and drop its status table entry; one result line */
static void kick_one(const uint8_t *mac)
{
	char s[18];
	tWIFI_STATUS ws;
	bool rm;

	snprintf(s, sizeof(s), "%02x:%02x:%02x:%02x:%02x:%02x",
		 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	ws = nrc_wifi_softap_deauthenticate(WSIO_ROLE_ROOT_AP_VIF, s);
	rm = multi_role_col_remove(mac);
	nrc_usr_print(TAG "kick %s: deauth %s (%d), entry %s\n", s,
		      ws == WIFI_SUCCESS ? "ok" : "fail", (int)ws, rm ? "removed" : "none");
}

/* "smartconn kick <mac>|all-stale" (root): <mac> deauthenticated and out of
 * the status table; all-stale: every entry in state stale or left */
static int cli_kick(int argc, char *argv[])
{
	uint8_t one[6], (*list)[6] = NULL;
	struct multi_role_node *copy = NULL;
	multi_role_col_stats_t cs;
	int i, n, k = 0;

	if (!MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
		nrc_usr_print(TAG "kick: root only\n");
		return CMD_RET_FAILURE;
	}
	if (argc < 3) {
		nrc_usr_print(MR_USAGE);
		return CMD_RET_FAILURE;
	}
	if (strcmp(argv[2], "all-stale")) {
		if (!nrc_wsio_mac_parse(argv[2], one)) {
			nrc_usr_print(MR_USAGE);
			return CMD_RET_FAILURE;
		}
		kick_one(one);
		return CMD_RET_SUCCESS;
	}
	/* the stale / left MACs first, kicked afterwards (a removal shifts
	 * the table) */
	n = multi_role_col_snapshot(&copy, &cs);
	if (n < 0) {
		nrc_usr_print(TAG "kick: no memory\n");
		return CMD_RET_FAILURE;
	}
	list = n ? pvPortMalloc((size_t)n * 6) : NULL;
	if (n && !list) {
		vPortFree(copy);
		nrc_usr_print(TAG "kick: no memory\n");
		return CMD_RET_FAILURE;
	}
	for (i = 0; i < n; i++) {
		int st = MR_NODE_STATE(&copy[i]);

		if (st == MR_NODE_STALE || st == MR_NODE_LEFT)
			memcpy(list[k++], copy[i].mac, 6);
	}
	if (copy)
		vPortFree(copy);
	for (i = 0; i < k; i++)
		kick_one(list[i]);
	nrc_usr_print(TAG "kick all-stale: %d of %d entries\n", k, n);
	if (list)
		vPortFree(list);
	return CMD_RET_SUCCESS;
}

/* "smartconn find <board>|<mac> [off]" (root): the node's EPD find mark
 * (CTRL FIND through the command runner, ACKed); the board number is the
 * one the node reports (NVS epd_no, or its e-tag ID) */
static int cli_find(int argc, char *argv[])
{
	uint8_t mac[6];
	char *end;
	unsigned long b;
	int rc;

	if (!MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
		nrc_usr_print(TAG "find: root only\n");
		return CMD_RET_FAILURE;
	}
	if (argc < 3) {
		nrc_usr_print("smartconn find <board>|<mac> [off]\n");
		return CMD_RET_FAILURE;
	}
	if (!nrc_wsio_mac_parse(argv[2], mac)) {
		b = strtoul(argv[2], &end, 0);
		if (*end || !b || b > 0xFFFF || !multi_role_col_find_board((uint16_t)b, mac)) {
			nrc_usr_print(TAG "find: no node reports board %s\n", argv[2]);
			return CMD_RET_FAILURE;
		}
	}
	if (multi_role_ctrl_busy()) {
		nrc_usr_print(TAG "find: a command is running\n");
		return CMD_RET_FAILURE;
	}
	rc = multi_role_ctrl_start((const uint8_t (*)[6])mac, 1, MR_CTRL_OP_FIND,
				   argc > 3 && !strcmp(argv[3], "off") ? 0 : 1);
	if (rc != 0) {
		nrc_usr_print(TAG "find: %s\n", rc == -1 ? "a command is running" : "no memory");
		return CMD_RET_FAILURE;
	}
	return CMD_RET_SUCCESS;
}

static int cmd_smartconn(cmd_tbl_t *t, int argc, char *argv[])
{
	(void)t;
	if (argc < 2) {
		nrc_usr_print(MR_USAGE);
		return CMD_RET_SUCCESS;
	}
	if (!strcmp(argv[1], "status") || !strcmp(argv[1], "st")) {
		if (multi_role_wsio_role < 0) {
			nrc_usr_print(TAG "not started\n");
		} else if (MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
			if (argc > 2 && !strcmp(argv[2], "clear")) {
				multi_role_col_clear();
				nrc_usr_print(TAG "status table cleared\n");
			} else if (argc > 2 && !strcmp(argv[2], "csv")) {
				multi_role_col_print_csv();
			} else {
				multi_role_col_print_table(argc > 2 ? atoi(argv[2]) : 0);
			}
		} else {
			multi_role_report_print();
		}
	} else if (!strcmp(argv[1], "summary") || !strcmp(argv[1], "sum")) {
		if (!MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
			nrc_usr_print(TAG "summary: root only\n");
			return CMD_RET_FAILURE;
		}
		multi_role_col_print_summary();
	} else if (!strcmp(argv[1], "ping")) {
		uint8_t mac[6];
		int cnt = argc > 3 ? atoi(argv[3]) : 4;
		int len = argc > 4 ? atoi(argv[4]) : MR_WSIO_ECHO_LEN;

		if (argc < 3 || !strcmp(argv[2], "root")) {
			if (MR_WSIO_IS_ROOT(multi_role_wsio_role) || !multi_role_report_dest(mac)) {
				nrc_usr_print(TAG "no root to ping: smartconn ping <mac>\n");
				return CMD_RET_FAILURE;
			}
		} else if (!nrc_wsio_mac_parse(argv[2], mac)) {
			nrc_usr_print(MR_USAGE);
			return CMD_RET_FAILURE;
		}
		if (cnt <= 0 || len < 0 || len > 1024) {
			nrc_usr_print(TAG "ping: cnt >= 1, len 0..1024\n");
			return CMD_RET_FAILURE;
		}
		/* the tree service's echo: it prints each reply and the summary */
		if (nrc_wsio_tree_echo_opt(mac, cnt, (uint16_t)len, 1000, NULL, NULL,
					   NRC_WSIO_TREE_ECHO_F_LOG) != NRC_SUCCESS)
			nrc_usr_print(TAG "echo busy or tree service not running\n");
	} else if (!strcmp(argv[1], "report")) {
		if (multi_role_wsio_role < 0 || MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
			nrc_usr_print(TAG "report: relay / station only\n");
			return CMD_RET_FAILURE;
		}
		multi_role_report_kick();
#if WSIO_DIAG_CLI
	} else if (!strcmp(argv[1], "log")) {
		if (argc > 2)
			multi_role_col_print_log_set(!strcmp(argv[2], "on"));
		nrc_usr_print(TAG "arrival log %s\n", multi_role_col_print_log_on() ? "on" : "off");
	} else if (!strcmp(argv[1], "abortscan")) {
		/* test: an SDK wpa_cli request (abort_scan) on the uplink, e.g.
		 * while a join waits out the auth control delay (B8) */
		uint32_t t0 = xTaskGetTickCount() * portTICK_PERIOD_MS;
		tWIFI_STATUS st;
		/* [vif]: the uplink is known only once the role is up, and the
		 * join (and its delay) comes before that - a relay's STA by default */
		int vif = argc > 2 ? atoi(argv[2]) :
			  multi_role_wsio_sta_vif >= 0 ? multi_role_wsio_sta_vif :
			  WSIO_ROLE_RELAY_STA_VIF;

		st = nrc_wifi_abort_scan(vif);
		nrc_usr_print(TAG "abortscan vif %d: status %d in %u ms\n", vif,
			      (int)st, (unsigned)(xTaskGetTickCount() * portTICK_PERIOD_MS - t0));
#endif
	} else if (!strcmp(argv[1], "ctrl")) {
		return cli_ctrl(argc, argv);
	} else if (!strcmp(argv[1], "kick")) {
		return cli_kick(argc, argv);
	} else if (!strcmp(argv[1], "epdno")) {
		return cli_epdno(argc, argv);
	} else if (!strcmp(argv[1], "epd")) {
		multi_role_epd_print();
	} else if (!strcmp(argv[1], "fota")) {
		return multi_role_fota_cli(argc, argv);
	} else if (!strcmp(argv[1], "find")) {
		return cli_find(argc, argv);
	} else if (!strcmp(argv[1], "relaywait")) {
		/* a relay's first SoftAP start after its first report (wsio_node.c),
		 * at most this long; 0: none. Not saved. */
		if (argc > 2) {
			char *end;
			unsigned long ms = strtoul(argv[2], &end, 10);

			if (*end || ms > 0xFFFF) {
				nrc_usr_print(TAG "relaywait: 0..65535 ms\n");
				return CMD_RET_FAILURE;
			}
			wsio_node_relay_report_wait_set((uint16_t)ms);
		}
		nrc_usr_print(TAG "relay softap first start waits for the first report: at most "
			      "%u ms (0: no wait; not saved)\n", wsio_node_relay_report_wait_get());
	} else if (!strcmp(argv[1], "prov")) {
		/* provisioning (multi_role_wsio_app.h): the node task does it */
		bool begin = argc > 2 && !strcmp(argv[2], "begin");

		if (argc < 3 || (!begin && strcmp(argv[2], "end"))) {
			nrc_usr_print(TAG "smartconn prov begin|end (relay / leaf; now %s)\n",
				      app_provisioning() ? "provisioning" : "running");
			return CMD_RET_FAILURE;
		}
		if ((begin ? app_provision_begin() : app_provision_end()) != NRC_SUCCESS) {
			nrc_usr_print(TAG "prov: a relay or leaf only\n");
			return CMD_RET_FAILURE;
		}
		nrc_usr_print(TAG "prov %s: requested\n", argv[2]);
	} else if (!strcmp(argv[1], "lprobe")) {
		/* Smart Connection's link probe on / off, saved (NVS sc_lprobe) */
		uint32_t probes, answered, dead;
		smart_connection_link_probe_cfg_t c;

		if (argc > 2 && strcmp(argv[2], "on") && strcmp(argv[2], "off")) {
			nrc_usr_print(TAG "smartconn lprobe [on|off]\n");
			return CMD_RET_FAILURE;
		}
		if (argc > 2)
			smart_connection_set_link_probe_enable(!strcmp(argv[2], "on"), true);
		smart_connection_get_link_probe_stats(&probes, &answered, &dead);
		nrc_usr_print(TAG "link probe %s: %u probes, %u answered, %u dead links\n",
			      smart_connection_get_link_probe_enable() ? "on" : "off",
			      (unsigned)probes, (unsigned)answered, (unsigned)dead);
		smart_connection_get_link_probe(&c);
		nrc_usr_print(TAG "  after join %s, acked miss %u, downlink idle %u s, 1 + %u tries %u ms apart\n",
			      c.after_join ? "on" : "off", c.acked_miss, c.dl_idle_s, c.retries, c.retry_ms);
	} else if (!strcmp(argv[1], "rspread")) {
		/* the report spread (multi_role_wsio_app_i.h): from the next
		 * attach, saved */
		if (argc > 2) {
			char *end;
			unsigned long ms = strtoul(argv[2], &end, 10);

			if (*end || ms > MR_WSIO_REPORT_SPREAD_MAX_MS) {
				nrc_usr_print(TAG "rspread: 0..%u ms\n", MR_WSIO_REPORT_SPREAD_MAX_MS);
				return CMD_RET_FAILURE;
			}
			if (!multi_role_report_spread_set((uint16_t)ms))
				nrc_usr_print(TAG "rspread: nvs write failed\n");
		}
		nrc_usr_print(TAG "report spread %u ms (0: off; nvs %s), this node's slot %u ms, "
			      "from the next attach\n", (unsigned)multi_role_report_spread(),
			      MR_NVS_REPORT_SPREAD, (unsigned)multi_role_report_slot_ms());
	} else if (!strcmp(argv[1], "sumper")) {
		if (argc > 2)
			multi_role_wsio_sum_ms = (uint32_t)atoi(argv[2]) * 1000;
		nrc_usr_print(TAG "summary line every %u s (0: off)\n",
			      (unsigned)(multi_role_wsio_sum_ms / 1000));
	} else if (!strcmp(argv[1], "clean")) {
		/* this board: the clean-boot procedure now, then a reboot (noreboot:
		 * none, the erased state kept erased until the next boot) */
		if (argc > 2 && !strcmp(argv[2], "noreboot"))
			multi_role_clean_only("console", 0);
		else
			multi_role_clean_and_reboot("console", 0);
	} else {
		nrc_usr_print(MR_USAGE);
	}
	return CMD_RET_SUCCESS;
}

CMD_MAND(smartconn,
	 cmd_smartconn,
	 "sample_smart_conn WSIO: status collector, echo, reports",
	 MR_HELP);
