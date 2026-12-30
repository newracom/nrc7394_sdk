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
 * The console commands of a WSIO tree node's settings in its NVS
 * (wsio_node.c): the node's parent discovery - wsiodisc, wsiojit,
 * wsioscan. An application lists wsio_console.c next to wsio_node.c, with
 * wifi_common/smart_conn_console.c (Smart Connection's own commands:
 * scgrace, scweak, scscore, scrssi, scrssioff, scrssiclear, and its roam
 * thresholds in NVS - scsigmin, scsigmargin, scdead, scfind).
 */

#include "nrc_sdk.h"

#if defined(INCLUDE_WSIO)

#include "util_cmd.h"
#include "smart_conn_console.h"
#include "wsio_node.h"
#include "api_wsio_tree.h"

/* the tag sample_wsio has always logged these lines with */
#define TAG "[WSIO-APP] "

/* NRC_WSIO_TREE_DISC_*: the setting's names */
static const char *const disc_str[] = { "none", "passive", "active", "active_dyn" };

static int cmd_wsiodisc(cmd_tbl_t *t, int argc, char *argv[])
{
	uint8_t m;

	(void)t;
	if (argc >= 2) {
		for (m = 0; m <= NRC_WSIO_TREE_DISC_ACTIVE_DYN && strcmp(argv[1], disc_str[m]); m++)
			;
		if (m > NRC_WSIO_TREE_DISC_ACTIVE_DYN) {
			nrc_usr_print(TAG "usage: wsiodisc [passive|active|active_dyn]\n");
			return CMD_RET_FAILURE;
		}
		if (!smart_connection_tuning_set_disc(m))
			nrc_usr_print(TAG "nvs write failed\n");
	}
	smart_connection_tuning_disc_get(&m, NULL, NULL);
	nrc_usr_print(TAG "discovery %s (from the next boot; nvs %s)\n", disc_str[m & 3],
		      NVS_WSIO_DISC);
	return CMD_RET_SUCCESS;
}

CMD_MAND(wsiodisc,
	 cmd_wsiodisc,
	 "WSIO node: parent discovery (active: the first join's scans spread, a relay "
	 "spreads its probe responses; active_dyn: also the relay beacon off), saved to "
	 "NVS wsio_disc, from the next boot",
	 "wsiodisc [passive|active|active_dyn]");

static int cmd_wsiojit(cmd_tbl_t *t, int argc, char *argv[])
{
	uint16_t b, r;
	long v;

	(void)t;
	smart_connection_tuning_disc_get(NULL, &b, &r);
	if (argc >= 2) {
		if (!sc_console_parse_long(argv[1], 0, NRC_SCAN_SPREAD_D_BOOT_MAX_S, &v))
			goto usage;
		b = (uint16_t)v;
	}
	if (argc >= 3) {
		if (!sc_console_parse_long(argv[2], 0, NRC_SCAN_SPREAD_D_REJOIN_MAX_S, &v))
			goto usage;
		r = (uint16_t)v;
	}
	if (argc >= 2 && !smart_connection_tuning_set_jitter(b, r))
		nrc_usr_print(TAG "nvs write failed\n");
	nrc_usr_print(TAG "discovery jitter: boot U(0, %u s), rejoin U(0, %u s) (active "
		      "discovery only; from the next boot)\n", b, r);
	return CMD_RET_SUCCESS;
usage:
	nrc_usr_print(TAG "usage: wsiojit [boot_s 0..%u] [rejoin_s 0..%u]\n",
		      NRC_SCAN_SPREAD_D_BOOT_MAX_S, NRC_SCAN_SPREAD_D_REJOIN_MAX_S);
	return CMD_RET_FAILURE;
}

CMD_MAND(wsiojit,
	 cmd_wsiojit,
	 "WSIO node: the jitter of the first discovery scan after power-up / a parent loss "
	 "(s), saved to NVS wsio_dboot / wsio_drejoin, from the next boot",
	 "wsiojit [boot_s] [rejoin_s]");

static int cmd_wsioscan(cmd_tbl_t *t, int argc, char *argv[])
{
	bool saved;
	int v;

	(void)t;
	if (argc >= 2) {
		if (!strcmp(argv[1], "all"))
			v = 0;
		else if (!strcmp(argv[1], "pin"))
			v = 1;
		else if (!strcmp(argv[1], "default"))
			v = -1;
		else {
			nrc_usr_print(TAG "usage: wsioscan [all|pin|default]\n");
			return CMD_RET_FAILURE;
		}
		if (!node_scan_pin_set(v))
			nrc_usr_print(TAG "nvs write failed\n");
	}
	v = node_scan_pin_get(&saved);
	nrc_usr_print(TAG "clean boot first join: %s (%s; from the next boot)\n",
		      v ? "the tree channel only" : "every channel", saved ? "nvs" : "built-in");
	return CMD_RET_SUCCESS;
}

CMD_MAND(wsioscan,
	 cmd_wsioscan,
	 "WSIO node: the first join's scan on a clean boot (all: every channel; pin: "
	 "NRC_WIFI_CHANNEL only, a one-channel test), saved to NVS wsio_scanpin (default: "
	 "key deleted, the build's), from the next boot; a fast connect boot scans the "
	 "tree channel either way",
	 "wsioscan [all|pin|default]");

#endif /* INCLUDE_WSIO */
