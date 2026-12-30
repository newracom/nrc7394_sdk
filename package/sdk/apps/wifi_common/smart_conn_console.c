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
 * The console commands of Smart Connection, on its public API
 * (api_smart_conn.h) alone: scgrace, scweak, scscore, the RSSI bench knob
 * (scrssi, scrssioff, scrssiclear) and its tuning in NVS (scsigmin,
 * scsigmargin, scdead, scfind; smart_connection_tuning_*()), with
 * sc_console_tuning_load(), which applies that tuning before a start. Any
 * application of the AID-path Smart Connection (make CONFIG_SMART_CONN = 2)
 * can list it in its Makefile: a WSIO tree node does (with
 * sample_wsio_tree/wsio/wsio_console.c, the node's discovery commands:
 * wsiodisc, wsiojit, wsioscan), sample_smart_conn does over lwIP.
 */

#include "nrc_sdk.h"

#include <ctype.h>
#include "util_cmd.h"
#include "api_smart_conn.h"
#include "smart_conn_console.h"

#if defined(INCLUDE_WSIO)
/* the tag sample_wsio has always logged these lines with */
#define TAG "[WSIO-APP] "
#else
#define TAG "[SC] "
#endif

/*
 * An application whose sig_min is not Smart Connection's built-in
 * (sample_smart_conn's -60) and the commands typed before its start: said
 * so. A WSIO node starts at the built-in and before any command: nothing to
 * say there (its build is not touched).
 */
#if !defined(INCLUDE_WSIO)
#define SIG_MIN_SRC()	(s_sig_min_start && s_sig_min_start != SC_TUNING_SIG_MIN_DEFAULT ? \
			 "the application's" : "built-in")
#define NOT_STARTED_NOTE() do { \
		if (!smart_connection_is_started()) \
			nrc_usr_print(TAG "Smart Connection not started yet: the values below " \
				      "are not in force\n"); \
	} while (0)
#else
#define SIG_MIN_SRC()	"built-in"
#define NOT_STARTED_NOTE() do { } while (0)
#endif

bool sc_console_parse_long(const char *s, long lo, long hi, long *out)
{
	char *end;
	long v;

	if (!s || !*s)
		return false;
	v = strtol(s, &end, 10);
	if (end == s || *end || v < lo || v > hi)
		return false;
	*out = v;
	return true;
}

bool sc_console_parse_mac(const char *s, uint8_t mac[6])
{
	char *end;
	int i;

	if (!s)
		return false;
	for (i = 0; i < 6; i++) {
		unsigned long b;

		if (!isxdigit((unsigned char)s[0]))
			return false;
		b = strtoul(s, &end, 16);
		if (b > 0xff || end - s > 2 || *end != (i < 5 ? ':' : '\0'))
			return false;
		mac[i] = (uint8_t)b;
		s = end + (i < 5);
	}
	return true;
}

/*
 * Smart Connection's tuning a console saved (smart_connection_tuning_*()),
 * applied before start_smart_connection(): NVS sc_sig_min / sc_sig_margin
 * over the application's p->sig_min / p->sig_margin, the dead-band (sc_dead)
 * and the find pass dwell (sc_find_dw), which outlive a stop and start. No
 * key: the application's values and Smart Connection's defaults stay.
 */
/* the application's sig_min before NVS (sc_console_tuning_load()): what
 * "scsigmin 0" goes back to, as the next start without the key does; 0:
 * none given, Smart Connection's built-in SC_TUNING_SIG_MIN_DEFAULT */
static int8_t s_sig_min_start;

void sc_console_tuning_load(smart_connection_param_t *p)
{
	int8_t db;

	s_sig_min_start = p->sig_min;
	smart_connection_tuning_sig_load(&p->sig_min, &p->sig_margin);
	/* not a start parameter: kept over a stop / start, set from NVS here */
	db = smart_connection_tuning_deadband_saved();
	if (db >= 0)
		smart_connection_set_sig_deadband(db);
	/* the find pass of a search over many channels (NVS sc_find_dw) */
	if (smart_connection_tuning_find_dwell_saved() >= 0)
		smart_connection_set_find_dwell((uint16_t)smart_connection_tuning_find_dwell_saved());
}

/* Console: Smart Connection's knobs. */
static int cmd_scgrace(cmd_tbl_t *t, int argc, char *argv[])
{
	uint32_t lost_ms;
	bool lost;
	long v;

	(void)t;
	if (argc >= 2) {
		/* 3600000: smart_connection_set_orphan_grace_ms()'s cap */
		if (!sc_console_parse_long(argv[1], 0, 3600000, &v)) {
			nrc_usr_print(TAG "usage: scgrace [0..3600000 ms]\n");
			return CMD_RET_FAILURE;
		}
		smart_connection_set_orphan_grace_ms((uint32_t)v);
	}
	lost = smart_connection_upstream_lost(&lost_ms);
	nrc_usr_print(TAG "orphan grace %u ms, upstream %s",
		      (unsigned)smart_connection_get_orphan_grace_ms(), lost ? "lost" : "ok");
	if (lost)
		nrc_usr_print(" for %u s", (unsigned)(lost_ms / 1000));
	nrc_usr_print("\n");
	return CMD_RET_SUCCESS;
}

CMD_MAND(scgrace,
	 cmd_scgrace,
	 "smart connection: hold an orphaned parent this long (ms, 0 = no hold); "
	 "under sig_min only after max(2 x grace, 60 s); sig_min: scsigmin",
	 "scgrace [ms]");

static int cmd_scweak(cmd_tbl_t *t, int argc, char *argv[])
{
	uint8_t n, streak;
	int8_t rssi;
	long v;

	(void)t;
	if (argc >= 2) {
		/* 20: SC_WEAK_LINK_CYCLES_MAX */
		if (!sc_console_parse_long(argv[1], 0, 20, &v)) {
			nrc_usr_print(TAG "usage: scweak [0..20 cycles]\n");
			return CMD_RET_FAILURE;
		}
		smart_connection_set_weak_link_cycles((uint8_t)v);
	}
	n = smart_connection_get_weak_link_cycles(&streak, &rssi);
	NOT_STARTED_NOTE();
	nrc_usr_print(TAG "weak link roam after %u cycles%s under sig_min %d", n,
		      n ? "" : " (off)", smart_connection_get_sig_min());
	if (streak)
		nrc_usr_print("; parent weak for %u (rssi %d)", streak, rssi);
	nrc_usr_print("\n");
	return CMD_RET_SUCCESS;
}

CMD_MAND(scweak,
	 cmd_scweak,
	 "smart connection: leave a parent under sig_min for this many scan cycles in "
	 "a row for the best candidate at sig_min or better, even a hop deeper (0 = off)",
	 "scweak [cycles]");

#define MAC_FMT "%02x:%02x:%02x:%02x:%02x:%02x"
#define MAC_ARG(m) (m)[0], (m)[1], (m)[2], (m)[3], (m)[4], (m)[5]

static const smart_connection_rssi_ctl_t *rssi_ctl_find(const smart_connection_rssi_ctl_t *ctl,
							 int n, const uint8_t *bssid)
{
	int i;

	for (i = 0; i < n; i++) {
		if (!memcmp(ctl[i].bssid, bssid, SC_BSSID_LEN))
			return &ctl[i];
	}
	return NULL;
}

static void rssi_ctl_print(const smart_connection_rssi_ctl_t *c)
{
	nrc_usr_print(" " MAC_FMT, MAC_ARG(c->bssid));
	if (c->flags & SC_RSSI_F_FIXED)
		nrc_usr_print("  fixed %d dBm%s", c->fixed,
			      (c->flags & SC_RSSI_F_OFFSET) ? " (offset ignored)" : "");
	if (c->flags & SC_RSSI_F_OFFSET)
		nrc_usr_print("  offset %d dB", c->offset);
	nrc_usr_print("\n");
}

/*
 * The parent decision by path score: each neighbor of the last listen with
 * its link (measured, applied: the bench knob), the path_q it advertises, the
 * weakest link q through it and its score; then the last decision by score.
 */
static int cmd_scscore(cmd_tbl_t *t, int argc, char *argv[])
{
	/* for the length of the command only: no static copy (RAM) */
	smart_connection_neighbor_info_t *nb = malloc(SC_MAX_NODES * sizeof(*nb));
	smart_connection_rssi_ctl_t ctl[SC_RSSI_CTL_MAX];
	smart_connection_score_info_t si;
	smart_connection_status_t st;
	int8_t hyst, cost, tol, sig_min = smart_connection_get_sig_min();
	int n, n_ctl, i;

	(void)t; (void)argc; (void)argv;
	smart_connection_get_status(&st);
	smart_connection_get_score_params(&hyst, &cost, &tol);
	n = nb ? smart_connection_get_neighbor_list(nb, SC_MAX_NODES) : 0;
	n_ctl = smart_connection_get_rssi_ctl(ctl, SC_RSSI_CTL_MAX);
	NOT_STARTED_NOTE();
	nrc_usr_print(TAG "path score: sig_min %d, sig_margin %u -> hyst %d, hop cost %d "
		      "(a hop shorter wins within %d dB), dead-band %u\n", sig_min,
		      smart_connection_get_sig_margin(), hyst, cost, tol,
		      smart_connection_get_sig_deadband(NULL));
	if (!n) {
		nrc_usr_print(nb ? " no neighbor in the last listen\n" : " neighbors: no memory\n");
	} else {
		nrc_usr_print(" bssid              hop  rssi  appl  path_q     q  score\n");
		for (i = 0; i < n; i++) {
			const smart_connection_neighbor_info_t *e = &nb[i];
			const smart_connection_rssi_ctl_t *c = rssi_ctl_find(ctl, n_ctl, e->bssid);
			int8_t appl = smart_connection_rssi_applied(e->bssid, e->rssi);
			bool parent = st.link != SC_LINK_DETACHED &&
				      !memcmp(e->bssid, st.parent, SC_BSSID_LEN);
			char pq[8], q[8], sc[8];

			if (e->path_q == 127)
				snprintf(pq, sizeof(pq), "root");
			else if (e->path_q == -128)
				snprintf(pq, sizeof(pq), "-");
			else
				snprintf(pq, sizeof(pq), "%d", e->path_q);
			if (e->current_hop < 0) {
				snprintf(q, sizeof(q), "-");
				snprintf(sc, sizeof(sc), "-");
			} else {
				int qq = (e->path_q != -128 && e->path_q < appl) ? e->path_q : appl;

				snprintf(q, sizeof(q), "%d", qq);
				snprintf(sc, sizeof(sc), "%d",
					 smart_connection_path_score(appl, e->path_q, e->current_hop));
			}
			nrc_usr_print(" " MAC_FMT "  %3d  %4d  %4d%s  %6s  %4s  %5s%s\n",
				      MAC_ARG(e->bssid), e->current_hop, e->rssi, appl,
				      c ? "*" : " ", pq, q, sc, parent ? "  parent" : "");
		}
		nrc_usr_print(" (hop: advertised, ours is one more; rssi: measured average - "
			      "a parent the tiers judged may show +sig_margin; *: bench knob)\n");
	}
	if (!smart_connection_get_score_info(&si)) {
		nrc_usr_print(" decision: none by score yet (the tiers decide while the parent's "
			      "path_q is unknown, detached, orphaned or R4)\n");
	} else {
		nrc_usr_print(" decision %u s ago%s: parent " MAC_FMT " %d (q %d, hop %u)\n",
			      (unsigned)(si.age_ms / 1000), si.latest ? "" : " (tiers decided since)",
			      MAC_ARG(si.parent), si.cur_score, si.cur_q, si.cur_hop);
		if (si.have_best)
			nrc_usr_print("   best " MAC_FMT " %d (q %d, hop %u), moves at %d: %s\n",
				      MAC_ARG(si.best_bssid), si.best_score, si.best_q, si.best_hop,
				      si.cur_score + si.hyst, si.move ? "move" : "stay");
		else
			nrc_usr_print("   no candidate qualifies: stay\n");
	}
	for (i = 0; i < n_ctl; i++)
		rssi_ctl_print(&ctl[i]);
	free(nb);
	return CMD_RET_SUCCESS;
}

CMD_MAND(scscore,
	 cmd_scscore,
	 "smart connection: neighbors with link, path_q, score min(q, sig_min) - hop_cost x hop, "
	 "and the last parent decision by score",
	 "scscore");

/* "scrssi <bssid> <dBm>", "scrssioff <bssid> <dB>": RAM only */
static int rssi_knob(bool fixed, int argc, char *argv[])
{
	smart_connection_rssi_ctl_t ctl[SC_RSSI_CTL_MAX];
	uint8_t bssid[SC_BSSID_LEN];
	long v;
	int n, i;

	if (argc == 1) {
		n = smart_connection_get_rssi_ctl(ctl, SC_RSSI_CTL_MAX);
		nrc_usr_print(TAG "rssi knob: %d of %d BSSIDs%s\n", n, SC_RSSI_CTL_MAX,
			      n ? "" : " (decisions use the measured RSSI)");
		for (i = 0; i < n; i++)
			rssi_ctl_print(&ctl[i]);
		return CMD_RET_SUCCESS;
	}
	if (argc != 3 || !sc_console_parse_mac(argv[1], bssid) ||
	    !sc_console_parse_long(argv[2], fixed ? -127 : -100, fixed ? 0 : 100, &v)) {
		nrc_usr_print(TAG "usage: %s\n", fixed ? "scrssi <bssid> <-127..0 dBm>" :
			      "scrssioff <bssid> <-100..100 dB>");
		return CMD_RET_FAILURE;
	}
	if ((fixed ? smart_connection_set_rssi_fixed(bssid, (int8_t)v) :
		     smart_connection_set_rssi_offset(bssid, (int8_t)v)) != 0) {
		nrc_usr_print(TAG "rssi knob full (%d BSSIDs): scrssiclear first\n", SC_RSSI_CTL_MAX);
		return CMD_RET_FAILURE;
	}
	nrc_usr_print(TAG MAC_FMT " %s %ld - RAM only, from the next scan cycle\n", MAC_ARG(bssid),
		      fixed ? "fixed RSSI" : "RSSI offset", v);
	return CMD_RET_SUCCESS;
}

static int cmd_scrssi(cmd_tbl_t *t, int argc, char *argv[])
{
	(void)t;
	return rssi_knob(true, argc, argv);
}

CMD_MAND(scrssi,
	 cmd_scrssi,
	 "smart connection bench knob: decide on this RSSI for one BSSID (link, parent, "
	 "advertised path_q), offset ignored; RAM only; no argument lists the knob",
	 "scrssi [<bssid> <dBm>]");

static int cmd_scrssioff(cmd_tbl_t *t, int argc, char *argv[])
{
	(void)t;
	return rssi_knob(false, argc, argv);
}

CMD_MAND(scrssioff,
	 cmd_scrssioff,
	 "smart connection bench knob: add this many dB to the measured RSSI of one BSSID; "
	 "RAM only",
	 "scrssioff [<bssid> <dB>]");

static int cmd_scrssiclear(cmd_tbl_t *t, int argc, char *argv[])
{
	uint8_t bssid[SC_BSSID_LEN];

	(void)t;
	if (argc > 2 || (argc == 2 && !sc_console_parse_mac(argv[1], bssid))) {
		nrc_usr_print(TAG "usage: scrssiclear [<bssid>]\n");
		return CMD_RET_FAILURE;
	}
	nrc_usr_print(TAG "rssi knob: %d removed\n",
		      smart_connection_clear_rssi(argc == 2 ? bssid : NULL));
	return CMD_RET_SUCCESS;
}

CMD_MAND(scrssiclear,
	 cmd_scrssiclear,
	 "smart connection bench knob: drop the fixed RSSI and offset of one BSSID, of all "
	 "without one",
	 "scrssiclear [<bssid>]");

/* The roam thresholds without moving pads: on a hop-2 node that hears the
 * root at -77, "scsigmin -80" makes it eligible (improvement roam to hop 1),
 * "scsigmin -70" then makes that link weak (roam back after scweak cycles). */
static int cmd_scsigmin(cmd_tbl_t *t, int argc, char *argv[])
{
	(void)t;
	if (argc >= 2) {
		long v;

		if (!sc_console_parse_long(argv[1], SC_CONSOLE_SIG_MIN_LO, 0, &v) ||
		    (v && v > SC_CONSOLE_SIG_MIN_HI)) {
			nrc_usr_print(TAG "usage: scsigmin [%d..%d dBm | 0: built-in]\n",
				      SC_CONSOLE_SIG_MIN_LO, SC_CONSOLE_SIG_MIN_HI);
			return CMD_RET_FAILURE;
		}
		/* a WSIO tree node's CTRL "sigmin" takes the same path */
		if (!smart_connection_tuning_set_sig_min((int8_t)v))
			nrc_usr_print(TAG "nvs write failed\n");
		/* 0: the key deleted, so the next start runs at the
		 * application's value - now too, where it is not Smart
		 * Connection's built-in (sample_smart_conn's -60) */
		if (!v && s_sig_min_start && s_sig_min_start != SC_TUNING_SIG_MIN_DEFAULT)
			smart_connection_set_sig_min(s_sig_min_start);
	}
	NOT_STARTED_NOTE();
	nrc_usr_print(TAG "sig_min %d dBm (%s, sig_margin %u dB), from the next scan cycle\n",
		      smart_connection_get_sig_min(),
		      smart_connection_tuning_sig_min_saved() ? "nvs" : SIG_MIN_SRC(),
		      smart_connection_get_sig_margin());
	return CMD_RET_SUCCESS;
}

CMD_MAND(scsigmin,
	 cmd_scsigmin,
	 "smart connection: candidate floor and weak-parent threshold (dBm, -95..-50), "
	 "from the next scan cycle; saved to NVS sc_sig_min (0: the built-in value, key deleted)",
	 "scsigmin [dBm|0]");

static int cmd_scsigmargin(cmd_tbl_t *t, int argc, char *argv[])
{
	(void)t;
	if (argc >= 2) {
		long v;

		if (!sc_console_parse_long(argv[1], 0, 50, &v)) {
			nrc_usr_print(TAG "usage: scsigmargin [0..50 dB]\n");
			return CMD_RET_FAILURE;
		}
		smart_connection_set_sig_margin((uint8_t)v);
#if defined(SUPPORT_NVS_FLASH)
		if (!smart_connection_tuning_sig_save(SC_NVS_SIG_MARGIN, (int8_t)v))
			nrc_usr_print(TAG "nvs write failed\n");
#endif
	}
	NOT_STARTED_NOTE();
	nrc_usr_print(TAG "sig_margin %u dB (sig_min %d dBm), from the next scan cycle\n",
		      smart_connection_get_sig_margin(), smart_connection_get_sig_min());
	return CMD_RET_SUCCESS;
}

CMD_MAND(scsigmargin,
	 cmd_scsigmargin,
	 "smart connection: how much an improvement candidate must beat the parent by "
	 "(dB, 0..50), from the next scan cycle; saved to NVS sc_sig_margin",
	 "scsigmargin [dB]");

static int cmd_scdead(cmd_tbl_t *t, int argc, char *argv[])
{
	bool dflt;
	uint8_t db;
	int sig_min = smart_connection_get_sig_min();

	(void)t;
	if (argc >= 2) {
		long v;

		if (!sc_console_parse_long(argv[1], -1, SC_TUNING_DEADBAND_MAX, &v)) {
			nrc_usr_print(TAG "usage: scdead [0..%d dB | -1: default]\n",
				      SC_TUNING_DEADBAND_MAX);
			return CMD_RET_FAILURE;
		}
		if (!smart_connection_tuning_set_deadband((int8_t)v))
			nrc_usr_print(TAG "nvs write failed\n");
	}
	db = smart_connection_get_sig_deadband(&dflt);
	NOT_STARTED_NOTE();
	nrc_usr_print(TAG "sig_min dead-band %u dB (%s): to a shorter path at %d or better, "
		      "weak link under %d (sig_min %d), from the next scan cycle\n", db,
		      dflt ? "default: hyst" : "nvs", sig_min + db, sig_min - db, sig_min);
	return CMD_RET_SUCCESS;
}

CMD_MAND(scdead,
	 cmd_scdead,
	 "smart connection: dead-band around sig_min (dB, 0..20): a healthy path takes a "
	 "candidate only at sig_min + dB, the parent is weak only under sig_min - dB; "
	 "saved to NVS sc_dead (-1: the default, hyst, key deleted)",
	 "scdead [dB|-1]");

static int cmd_scfind(cmd_tbl_t *t, int argc, char *argv[])
{
	(void)t;
	if (argc >= 2) {
		long v;

		if (!strcmp(argv[1], "default")) {
			v = -1;
		} else if (!sc_console_parse_long(argv[1], 0, 2000, &v)) {
			nrc_usr_print(TAG "usage: scfind [ms 0..2000 | default]\n");
			return CMD_RET_FAILURE;
		}
		if (!smart_connection_tuning_set_find_dwell((int32_t)v))
			nrc_usr_print(TAG "nvs write failed\n");
	}
	nrc_usr_print(TAG "find pass dwell %u ms%s (%s)\n", smart_connection_get_find_dwell(),
		      smart_connection_get_find_dwell() ? "" : ", off",
		      smart_connection_tuning_find_dwell_saved() >= 0 ? "nvs" : "built-in");
	return CMD_RET_SUCCESS;
}

CMD_MAND(scfind,
	 cmd_scfind,
	 "smart connection: the find pass of a search over every channel (a clean boot's "
	 "first join, a tree-lost round): its active dwell per channel (ms, 20..2000; 0: "
	 "off, the discovery over every channel), saved to NVS sc_find_dw (default: key "
	 "deleted, the build's 100 ms)",
	 "scfind [ms|0|default]");
