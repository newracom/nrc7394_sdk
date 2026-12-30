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
 * sample_smart_conn WSIO build: the status collector on the console
 * (multi_role_collector.h) - one rate-limited line per report, and the "smartconn status" table.
 * The default sink; an ATCMD root would add its own (fixed-field event
 * lines) next to it.
 */

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "FreeRTOS.h"

#include "multi_role_wsio_app_i.h"
#include "multi_role_collector.h"
#include "multi_role_wsio_host.h"
#include "multi_role_fota.h"	/* test build: MR_FOTA_* */

/* arrival lines: a burst of MR_WSIO_LOG_BURST, then one per MR_WSIO_LOG_MS */
#define MR_WSIO_LOG_BURST		8
#define MR_WSIO_LOG_MS		250

static struct {
	bool log_on;
	int tokens;
	uint32_t tok_ms;
	uint32_t suppressed;
} s_cp;

void multi_role_col_print_init(void)
{
	s_cp.log_on = true;
	s_cp.tokens = MR_WSIO_LOG_BURST;
}

#if WSIO_DIAG_CLI
/* "smartconn log" */
void multi_role_col_print_log_set(bool on)
{
	s_cp.log_on = on;
}

bool multi_role_col_print_log_on(void)
{
	return s_cp.log_on;
}
#endif

static bool col_log_token(uint32_t now)
{
	int add;

	if (!s_cp.tok_ms)
		s_cp.tok_ms = now;
	add = (int)((now - s_cp.tok_ms) / MR_WSIO_LOG_MS);
	if (add > 0) {
		s_cp.tokens += add;
		if (s_cp.tokens > MR_WSIO_LOG_BURST)
			s_cp.tokens = MR_WSIO_LOG_BURST;
		s_cp.tok_ms += (uint32_t)add * MR_WSIO_LOG_MS;
	}
	if (s_cp.tokens <= 0)
		return false;
	s_cp.tokens--;
	return true;
}

/*
 * The event line: one per node state transition, never rate limited nor
 * switched off ("smartconn log" is for the arrival lines), fixed grammar
 * (docs/sample_smart_conn_l2.md, "Event lines"):
 *   [SC] ev <mac> <event> key=val ...
 */
static const char *ctrl_op_name(uint8_t op, uint8_t arg)
{
	if (op == MR_CTRL_OP_SET)
		return arg ? "on" : "off";
	if (op == MR_CTRL_OP_REBOOT)
		return "reboot";
	if (op == MR_CTRL_OP_CLEAN)
		return (arg & MR_CTRL_CLEAN_F_NOREBOOT) ? "clean-noreboot" : "clean";
	if (op == MR_CTRL_OP_FIND)
		return arg ? "find" : "find-off";
	if (op == MR_CTRL_OP_SCINFO)
		return "scinfo";
	if (op == MR_CTRL_OP_SIGMIN)
		return "sigmin";
	if (op == MR_CTRL_OP_STAT)
		return "stat";
	if (op == MR_CTRL_OP_CFG)
		return arg == MR_CFG_SET ? "cfg-set" : "cfg-get";
	return "get";
}

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] << 8 | p[1]);
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)rd16(p) << 16 | rd16(p + 2);
}

/* a path_q: "root", "-" (none), or dBm */
static const char *pq_str(char *o, size_t n, int8_t q)
{
	if (q == 127)
		snprintf(o, n, "root");
	else if (q == -128)
		snprintf(o, n, "-");
	else
		snprintf(o, n, "%d", q);
	return o;
}

/* test build: the answer to a CTRL diagnostic (multi_role_wsio_app.h EVENT
 * SCINFO / SIG / STAT), one line:
 *   [MR] ev <mac> scinfo seq=.. hop=.. parent=.. rssi=.. pq=.. score=.. ...
 *   [MR] ev <mac> sigmin seq=.. res=.. sig_min=.. margin=.. src=..
 *   [MR] ev <mac> stat seq=.. up=.. heap=.. heap_min=.. boots=.. ...
 * and to a CTRL CFG (EVENT CFG):
 *   [MR] ev <mac> cfg seq=.. get|set n=.. 0x<id>=<result>:<value> ... */
static void col_diag_line(const multi_role_col_event_t *ev, const char *m)
{
	const uint8_t *b = ev->diag;
	char p[18], q[8];
	int i, n;

	if (b[0] == MR_EVENT_SCINFO && ev->len >= MR_EVENT_SCINFO_LEN) {
		int16_t sc = (int16_t)rd16(b + 14);

		if (b[3] & MR_SCI_F_CONNECTED)
			nrc_wsio_mac_str(b + 6, p);
		else
			snprintf(p, sizeof(p), "-");
		nrc_usr_print(TAG "ev %s scinfo seq=%u hop=%d parent=%s rssi=%d pq=%s", m,
			      rd16(b + 1), (int8_t)b[4], p, (int8_t)b[5],
			      pq_str(q, sizeof(q), (int8_t)b[12]));
		if (sc == MR_SCI_SCORE_NONE)
			nrc_usr_print(" score=-");
		else
			nrc_usr_print(" score=%d", sc);
		nrc_usr_print(" own_pq=%s sig_min=%d margin=%u hyst=%d cost=%d heard=%u dec=%s",
			      pq_str(q, sizeof(q), (int8_t)b[13]), (int8_t)b[16], b[17],
			      (int8_t)b[18], (int8_t)b[19], b[20],
			      !(b[3] & MR_SCI_F_DECISION) ? "none" :
			      (b[3] & MR_SCI_F_MOVE) ? "move" : "stay");
		if (b[3] & MR_SCI_F_DECISION)
			nrc_usr_print("%s/%us", (b[3] & MR_SCI_F_LATEST) ? "" : "(old)", b[21]);
		nrc_usr_print(" held=%u cand=", (b[3] & MR_SCI_F_HELD) ? 1 : 0);
		n = b[22];
		if (MR_EVENT_SCINFO_LEN + n * MR_EVENT_SCI_CAND_LEN > ev->len)
			n = (ev->len - MR_EVENT_SCINFO_LEN) / MR_EVENT_SCI_CAND_LEN;
		for (i = 0; i < n; i++) {
			const uint8_t *c = b + MR_EVENT_SCINFO_LEN + i * MR_EVENT_SCI_CAND_LEN;

			nrc_wsio_mac_str(c, p);
			nrc_usr_print("%s%s/%d/%s/%d/%d", i ? "," : "", p, (int8_t)c[6],
				      pq_str(q, sizeof(q), (int8_t)c[7]), (int8_t)c[8],
				      (int16_t)rd16(c + 9));
		}
		nrc_usr_print("%s\n", n ? "" : "-");
	} else if (b[0] == MR_EVENT_SIG && ev->len >= MR_EVENT_SIG_LEN) {
		static const char *const res[] = { "ok", "range", "nvs-fail", "no-sc" };

		nrc_usr_print(TAG "ev %s sigmin seq=%u res=%s sig_min=%d margin=%u src=%s\n", m,
			      rd16(b + 1), b[3] < 4 ? res[b[3]] : "?", (int8_t)b[4], b[5],
			      b[6] ? "nvs" : "built-in");
	} else if (b[0] == MR_EVENT_STAT && ev->len >= MR_EVENT_STAT_LEN) {
		uint32_t last = rd32(b + 33);

		nrc_usr_print(TAG "ev %s stat seq=%u conn=%u up=%u heap=%u heap_min=%u boots=%u "
			      "rst=0x%02x hop=%d rssi=%d roam=%u rc=%u loss=%u silent=%u", m,
			      rd16(b + 1), b[3] & 0x01, (unsigned)rd32(b + 4), (unsigned)rd32(b + 8),
			      (unsigned)rd32(b + 12), (unsigned)rd32(b + 16), b[20], (int8_t)b[21],
			      (int8_t)b[22], rd16(b + 23), rd16(b + 25), rd16(b + 27), rd16(b + 29));
		if (last == 0xFFFFFFFF)
			nrc_usr_print(" last=-");
		else
			nrc_usr_print(" last=reason%u@%us", rd16(b + 31), (unsigned)last);
		/* a node with the relay slots: its slot and timing */
		if (ev->len >= MR_EVENT_STAT_LEN + MR_EVENT_STAT_FSLOT_LEN)
			nrc_usr_print(" fslot=%s late_max=%u late_avg=%u held_max=%u deferred=%u "
				      "overflow=%u max_q=%u",
				      !(b[37] & MR_STAT_FS_ACTIVE) ? "off" :
				      (b[37] & MR_STAT_FS_GROUP) ? "group" : "copies",
				      rd16(b + 38), rd16(b + 40), rd16(b + 42), rd16(b + 44),
				      rd16(b + 46), b[48]);
		nrc_usr_print("\n");
	} else if (b[0] == MR_EVENT_CFG && ev->len >= MR_EVENT_CFG_LEN) {
		/* id=result:value ... (result MR_CFG_RES_*) */
		n = b[4];
		if (MR_EVENT_CFG_LEN + n * MR_EVENT_CFG_ITEM_LEN > ev->len)
			n = (ev->len - MR_EVENT_CFG_LEN) / MR_EVENT_CFG_ITEM_LEN;
		nrc_usr_print(TAG "ev %s cfg seq=%u %s n=%d", m, rd16(b + 1),
			      b[3] == MR_CFG_SET ? "set" : "get", n);
		for (i = 0; i < n; i++) {
			const uint8_t *c = b + MR_EVENT_CFG_LEN + i * MR_EVENT_CFG_ITEM_LEN;

			nrc_usr_print(" 0x%02x=%u:%ld", c[0], c[1], (long)(int32_t)rd32(c + 2));
		}
		nrc_usr_print("\n");
	} else {
		nrc_usr_print(TAG "ev %s diag kind=0x%02x len=%u (short)\n", m, b[0], ev->len);
	}
}

static void col_ev_line(const multi_role_col_event_t *ev)
{
	const multi_role_linkstat_t *ls = ev->ls;
	char m[18], p[18];

	if (ev->evt == MR_COL_EVT_CTRL_DONE) {
		nrc_usr_print(TAG "ctrl done: %s to %u node(s) - ack %u, no ack %u, "
			      "delivery fail %u (%u ms)\n", ctrl_op_name(ev->op, ev->arg),
			      ev->n, ev->n_ack, ev->n_noack, ev->n_dfail, (unsigned)ev->ms);
		return;
	}
	nrc_wsio_mac_str(ev->sa, m);
	switch (ev->evt) {
	case MR_COL_EVT_CTRL_RESULT:
		if (ev->res == MR_CTRL_RES_ACK)
			nrc_usr_print(TAG "ctrl %s %s ack state=%s seq=%u try=%u ms=%u\n", m,
				      ctrl_op_name(ev->op, ev->arg), ev->ctl ? "on" : "off", ev->seq,
				      ev->tries, (unsigned)ev->ms);
		else
			nrc_usr_print(TAG "ctrl %s %s %s seq=%u try=%u\n", m,
				      ctrl_op_name(ev->op, ev->arg),
				      ev->res == MR_CTRL_RES_DFAIL ? "delivery fail" : "no ack",
				      ev->seq, ev->tries);
		break;
	case MR_COL_EVT_NEW:
	case MR_COL_EVT_CHANGE:
		if (ls->has_parent)
			nrc_wsio_mac_str(ls->parent, p);
		else
			snprintf(p, sizeof(p), "-");
		if (ev->evt == MR_COL_EVT_NEW)
			nrc_usr_print(TAG "ev %s attach hop=%d parent=%s rssi=%d ctl=%s\n", m,
				      (int)ls->hop, p, (int)ls->rssi,
				      ls->has_ctl ? (ls->ctl ? "on" : "off") : "-");
		else
			nrc_usr_print(TAG "ev %s change hop=%d parent=%s rssi=%d\n", m,
				      (int)ls->hop, p, (int)ls->rssi);
		break;
	case MR_COL_EVT_CTRL:
		nrc_usr_print(TAG "ev %s ctrl state=%s seq=%u src=%s\n", m, ev->ctl ? "on" : "off",
			      ev->seq, ev->res == MR_COL_CTL_SRC_ACK ? "ack" : "report");
		break;
	case MR_COL_EVT_OK:
		nrc_usr_print(TAG "ev %s ok age=%u\n", m, (unsigned)ev->age_s);
		break;
	case MR_COL_EVT_STALE:
		nrc_usr_print(TAG "ev %s stale age=%u\n", m, (unsigned)ev->age_s);
		break;
	case MR_COL_EVT_LEFT:
		nrc_usr_print(TAG "ev %s left age=%u by=%s\n", m, (unsigned)ev->age_s,
			      ev->left_by == MR_COL_LEFT_TREE ? "tree" : "age");
		break;
	case MR_COL_EVT_REBOOT:
		nrc_usr_print(TAG "ev %s reboot boots=%u reason=%u fw=%s\n", m, (unsigned)ev->boots,
			      ev->reason, ev->fw && ev->fw[0] ? ev->fw : "-");
		break;
	case MR_COL_EVT_DIAG:
		col_diag_line(ev, m);
		break;
	case MR_COL_EVT_FOTA:
		/* test build; "other" when not the root's current / last session */
		if (ev->fota_kind == MR_EVENT_FOTA_COMPLETE)
			nrc_usr_print(TAG "ev %s fota complete pct=%u session=%u%s\n", m, ev->fota_pct,
				      ev->session, ev->fota_cur ? "" : " other");
		else
			nrc_usr_print(TAG "ev %s fota failed reason=%s pct=%u session=%u%s\n", m,
				      multi_role_fota_fail_name(ev->fota_reason), ev->fota_pct,
				      ev->session, ev->fota_cur ? "" : " other");
		break;
	default:
		break;
	}
}

void multi_role_col_print_event(const multi_role_col_event_t *ev)
{
	const multi_role_linkstat_t *ls = ev->ls;
	char m[18], p[18];

	/* a host attached ("wsioh on", multi_role_wsio_host.c) reads the
	 * frames themselves; this line, printed at the frame's moment, came out
	 * mixed with its "@W rx" */
	if (multi_role_wsio_host_attached())
		return;

	/* the root's FOTA loader owns the console (the table keeps updating) */
	if (multi_role_fota_loading())
		return;
	col_ev_line(ev);
	if (ev->evt != MR_COL_EVT_NEW && ev->evt != MR_COL_EVT_CHANGE &&
	    ev->evt != MR_COL_EVT_UPDATE && ev->evt != MR_COL_EVT_BAD)
		return;
	if (ev->evt == MR_COL_EVT_BAD) {
		if (col_log_token(ev->now_ms)) {
			nrc_wsio_mac_str(ev->sa, m);
			nrc_usr_print(TAG "bad LinkStatus from %s (%u B): %s\n", m, ev->len, ev->err);
		}
		return;
	}
	if (!s_cp.log_on)
		return;
	if (!col_log_token(ev->now_ms)) {
		s_cp.suppressed++;
		return;
	}
	nrc_wsio_mac_str(ev->sa, m);
	if (ls->has_parent)
		nrc_wsio_mac_str(ls->parent, p);
	else
		snprintf(p, sizeof(p), "-");
	if (ls->has_ver)
		nrc_usr_print(TAG "st %s hop %d parent %s rssi %d v%u.%u.%u cand %u bl %u (#%u)",
			      m, (int)ls->hop, p, (int)ls->rssi, (unsigned)ls->ver[0],
			      (unsigned)ls->ver[1], (unsigned)ls->ver[2],
			      (unsigned)ls->n_cand, (unsigned)ls->n_bl, ev->reports);
	else
		nrc_usr_print(TAG "st %s hop %d parent %s rssi %d cand %u bl %u (#%u)",
			      m, (int)ls->hop, p, (int)ls->rssi,
			      (unsigned)ls->n_cand, (unsigned)ls->n_bl, ev->reports);
	if (s_cp.suppressed) {
		nrc_usr_print(" [+%u not shown]", (unsigned)s_cp.suppressed);
		s_cp.suppressed = 0;
	}
	nrc_usr_print("\n");
}

/* the tree table's hop for mac, -2 if the tree does not list it */
static int tree_hop(const nrc_wsio_tree_node_t *t, int nt, const uint8_t *mac)
{
	int i;

	for (i = 0; t && i < nt; i++)
		if (!memcmp(t[i].sta_mac, mac, 6))
			return t[i].hop;
	return -2;
}

/* rows copied from the table at a time: the console's stack, no heap copy
 * of a 200-node table (the root's heap is scarce with 200 stations) */
#define MR_COL_ROWS		8

static void fmt_up(char *o, size_t n, uint32_t s)
{
	if (s >= 86400)
		snprintf(o, n, "%ud%02uh", (unsigned)(s / 86400), (unsigned)(s % 86400 / 3600));
	else if (s >= 3600)
		snprintf(o, n, "%uh%02um", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
	else
		snprintf(o, n, "%um%02us", (unsigned)(s / 60), (unsigned)(s % 60));
}

/* page 0: everything when it fits one page, else page 1 */
void multi_role_col_print_table(int page)
{
	struct multi_role_node rows[MR_COL_ROWS];
	nrc_wsio_tree_node_t *tree = NULL;
	multi_role_col_stats_t cs;
	uint32_t now = nrc_wsio_now_ms();
	uint16_t cnt[3], first, last, start;
	int i, n, nt = 0, cap, pages;
	char m[18], p[18], th[8], up[10], x[40];
	/* the report loss / uplink counters of the page's entries that number reports */
	uint32_t seq = 0, sent = 0, rx = 0, lost_nodes = 0, lost_max = 0;
	uint32_t roam_b = 0, roam_t = 0, rc_b = 0, rc_t = 0;
	int32_t lost = 0;

	multi_role_col_counts(cnt);
	(void)multi_role_col_snapshot_range(0, 0, rows, &cs);
	pages = cs.n ? (cs.n + MR_COL_PAGE - 1) / MR_COL_PAGE : 1;
	if (page <= 0)
		page = 1;
	if (page > pages)
		page = pages;
	first = (uint16_t)((page - 1) * MR_COL_PAGE);
	last = (uint16_t)(first + MR_COL_PAGE);

	cap = nrc_wsio_tree_node_count();
	if (cap > 0) {
		tree = pvPortMalloc((size_t)cap * sizeof(*tree));
		if (tree)
			nt = nrc_wsio_tree_get_nodes(tree, cap);
	}

	nrc_usr_print(TAG "status: %u node(s) of %u, reports %u (bad %u), evicted %u; "
		      "rx type ls %u other %u, dropped long %u queue %u; tree %d node(s)%s\n",
		      cs.n, (unsigned)cs.cap, (unsigned)cs.reports, (unsigned)cs.bad,
		      (unsigned)cs.evicted, (unsigned)multi_role_wsio_stat.rx_type[MR_WSIO_T_LINKSTAT],
		      (unsigned)(multi_role_wsio_stat.rx_unknown + multi_role_wsio_comm_rx_dropped()),
		      (unsigned)multi_role_wsio_stat.rx_long,
		      (unsigned)multi_role_wsio_stat.rx_qdrop, nt,
		      cap > 0 && !tree ? " (no memory for the tree column)" : "");
	if (cs.n) {
		nrc_usr_print(TAG "nodes: ok %u stale %u left %u (stale after %u s, left after %u s "
			      "or when the tree drops it; 0: never); page %d of %d (%u rows a page)\n",
			      cnt[MR_NODE_OK], cnt[MR_NODE_STALE], cnt[MR_NODE_LEFT],
			      (unsigned)(multi_role_col_stale_ms() / 1000),
			      (unsigned)(multi_role_col_left_ms() / 1000), page, pages, MR_COL_PAGE);
		nrc_usr_print("  #  node               board hop  parent             rssi  ver     "
			      "cand bl  reports    age  state  ctl  tree  boots up       sent  lost  "
			      "roam b/t    rc b/t    fw\n");
	}
	for (start = first; start < last; start = (uint16_t)(start + n)) {
		n = multi_role_col_snapshot_range(start, MR_COL_ROWS, rows, &cs);
		if (n <= 0)
			break;
		for (i = 0; i < n && start + i < last; i++) {
			const struct multi_role_node *e = &rows[i];
			int h = tree_hop(tree, nt, e->mac);

			nrc_wsio_mac_str(e->mac, m);
			if (e->has_parent)
				nrc_wsio_mac_str(e->parent, p);
			else
				snprintf(p, sizeof(p), "-");
			if (h == -2)
				snprintf(th, sizeof(th), "-");
			else
				snprintf(th, sizeof(th), "h%d%s", h, h != e->hop ? "!" : "");
			fmt_up(up, sizeof(up), e->up_s);
			/* an older node numbers no report: its loss is not known */
			if (e->sent) {
				int l = MR_NODE_LOST(e);

				snprintf(x, sizeof(x), "%5u %5d  %4u/%-5u  %4u/%-5u", e->sent, l,
					 e->roam_b, e->roam_t, e->rc_b, e->rc_t);
				seq++;
				sent += e->sent;
				rx += e->rx_b;
				lost += l;
				if (l > 0) {
					lost_nodes++;
					if ((uint32_t)l > lost_max)
						lost_max = (uint32_t)l;
				}
				roam_b += e->roam_b;
				roam_t += e->roam_t;
				rc_b += e->rc_b;
				rc_t += e->rc_t;
			} else {
				snprintf(x, sizeof(x), "    -     -");
			}
			nrc_usr_print("%3d  %s  %5u %3d  %-17s  %4d  %u.%u.%-3u %4u %2u  %7u  %4us  "
				      "%-5s  %-3s  %-4s  %5u %-7s %s  %s\n",
				      start + i + 1, m, e->board, e->hop, p, e->rssi, e->ver[0],
				      e->ver[1], e->ver[2], e->n_cand, e->n_bl, e->reports,
				      (unsigned)((now - e->last_ms) / 1000),
				      multi_role_col_state_name(MR_NODE_STATE(e)),
				      multi_role_col_ctl_name(e->ctl), th, e->boots, up, x,
				      multi_role_col_fw_name(e->fw));
		}
	}
	if (cs.n)
		nrc_usr_print(TAG "reports (this page): %u node(s) numbering them: sent %u, heard %u, "
			      "lost %d (%u node(s) with a loss, at most %u); uplink roams %u (this boot) "
			      "%u (total), reconnects %u / %u\n", (unsigned)seq, (unsigned)sent,
			      (unsigned)rx, (int)lost, (unsigned)lost_nodes, (unsigned)lost_max,
			      (unsigned)roam_b, (unsigned)roam_t, (unsigned)rc_b, (unsigned)rc_t);
	if (pages > 1)
		nrc_usr_print(TAG "more: smartconn status <1..%d>, smartconn status csv, "
			      "smartconn summary\n", pages);
	if (tree)
		vPortFree(tree);
}

/*
 * CSV for a host logger: a header line, one line per node, an end line.
 * Columns: idx,mac,board,state,age_s,hop,parent,rssi,reports,boots,rst,up_s,
 * fw,fota,fota_pct,fota_flags,ctl,heap_kb
 */
void multi_role_col_print_csv(void)
{
	struct multi_role_node rows[MR_COL_ROWS];
	multi_role_col_stats_t cs;
	uint32_t now = nrc_wsio_now_ms();
	uint16_t start = 0;
	int i, n;
	char m[18], p[18];

	nrc_usr_print("CSV,idx,mac,board,state,age_s,hop,parent,rssi,reports,boots,rst,up_s,fw,"
		      "fota,fota_pct,fota_flags,ctl,heap_kb\n");
	while ((n = multi_role_col_snapshot_range(start, MR_COL_ROWS, rows, &cs)) > 0) {
		for (i = 0; i < n; i++) {
			const struct multi_role_node *e = &rows[i];

			nrc_wsio_mac_str(e->mac, m);
			if (e->has_parent)
				nrc_wsio_mac_str(e->parent, p);
			else
				p[0] = '\0';
			nrc_usr_print("CSV,%u,%s,%u,%s,%u,%d,%s,%d,%u,%u,0x%02x,%u,%s,%u,%u,0x%02x,%s,%u\n",
				      start + i + 1, m, e->board,
				      multi_role_col_state_name(MR_NODE_STATE(e)),
				      (unsigned)((now - e->last_ms) / 1000), e->hop, p, e->rssi,
				      e->reports, e->boots, e->rst, (unsigned)e->up_s,
				      multi_role_col_fw_name(e->fw), e->fota, e->fota_pct, e->fota_fl,
				      multi_role_col_ctl_name(e->ctl), e->heap_kb);
		}
		start = (uint16_t)(start + n);
	}
	nrc_usr_print("CSV,end,%u\n", start);
}

/* the table summed up; the FOTA targets and the APPLY acks are the SDK
 * sender's (the root's: it marks them, not the table) */
static void col_summary(multi_role_col_sum_t *s)
{
	uint16_t targets, applied, missing, acked;

	multi_role_col_summary(s, multi_role_fota_image_fw());
	if (multi_role_fota_tally(&targets, &applied, &missing, &acked)) {
		s->targets = targets;
		s->applied = acked;
	}
}

void multi_role_col_print_summary(void)
{
	multi_role_col_sum_t s;
	int i;

	col_summary(&s);
	nrc_usr_print(TAG "summary: %u node(s): ok %u stale %u left %u\n", s.n,
		      s.st[MR_NODE_OK], s.st[MR_NODE_STALE], s.st[MR_NODE_LEFT]);
	nrc_usr_print(TAG "  hop: 1:%u 2:%u 3:%u 4:%u 5:%u 6+:%u unknown:%u\n", s.hop[1], s.hop[2],
		      s.hop[3], s.hop[4], s.hop[5], s.hop[6], s.hop[0]);
	nrc_usr_print(TAG "  rssi: >=-50:%u -51..-60:%u -61..-70:%u -71..-80:%u <-80:%u\n",
		      s.rssi[0], s.rssi[1], s.rssi[2], s.rssi[3], s.rssi[4]);
	nrc_usr_print(TAG "  fota: targets %u: idle %u receiving %u (avg %u%%) complete %u "
		      "applied %u (acked %u) failed %u same %u; running the image %u\n", s.targets,
		      s.fota[MR_FOTA_IDLE], s.fota[MR_FOTA_RECEIVING],
		      s.fota[MR_FOTA_RECEIVING] ? (unsigned)(s.fota_pct_sum / s.fota[MR_FOTA_RECEIVING]) : 0,
		      s.fota[MR_FOTA_COMPLETE], s.fota[MR_FOTA_APPLIED], s.applied,
		      s.fota[MR_FOTA_FAILED], s.fota[MR_FOTA_SAME], s.updated);
	{
		/* the SDK sender's knowledge: the nodes it asked (smartconn fota
		 * status / missing ask them again) */
		uint8_t tgt = multi_role_fota_target_fw();
		uint16_t ps, pa, pt, pm, targets, applied, missing, acked;

		(void)multi_role_fota_tally(&targets, &applied, &missing, &acked);
		if (tgt && !multi_role_fota_session() && multi_role_fota_persisted(&ps, &pa, &pt, &pm))
			nrc_usr_print(TAG "  fota target %s: session %u (persisted) applied %u/%u, "
				      "missing %u (smartconn fota missing)\n",
				      multi_role_col_fw_name(tgt), ps, pa, pt, pm);
		else if (tgt)
			nrc_usr_print(TAG "  fota target %s: session %u applied %u/%u, missing %u "
				      "(smartconn fota missing)\n", multi_role_col_fw_name(tgt),
				      multi_role_fota_session(), applied, targets, missing);
		else
			nrc_usr_print(TAG "  fota target unknown (the loaded image has no identity)\n");
	}
	nrc_usr_print(TAG "  boots: min %u max %u avg %u, rebooted (boots > 1) %u; last reset "
		      "power-on %u watchdog %u software %u other %u; min uptime %u s; "
		      "lowest node heap %u KB\n",
		      s.boots_min, s.boots_max, s.n ? (unsigned)(s.boots_sum / s.n) : 0, s.rebooted,
		      s.rst_por, s.rst_wdt, s.rst_sw, s.rst_other, (unsigned)s.up_min_s,
		      s.heap_min_kb);
	nrc_usr_print(TAG "  fw:");
	for (i = 1; i <= MR_COL_FW_MAX; i++)
		if (s.fw[i])
			nrc_usr_print(" %s:%u", multi_role_col_fw_name((uint8_t)i), s.fw[i]);
	nrc_usr_print(" not-reported:%u", s.fw[0]);
	if (s.fw[MR_COL_FW_MAX + 1])
		nrc_usr_print(" other:%u", s.fw[MR_COL_FW_MAX + 1]);
	nrc_usr_print("\n");
}

/*
 * One line, fixed keys, for a PC logger (grep "[MR] sum "):
 *   [MR] sum up=<s> n=<entries> ok= stale= left= sta=<root SoftAP stations>
 *   h1= h2= h3= h4+= rx=<fota receiving> done=<complete+applied+same>/<targets>
 *   fail= upd=<running the image> boots_max= rst_wdt= heap=<root free KB>/<min-ever KB>
 *   nheap=<lowest node min-ever KB>
 */
void multi_role_col_print_sum_line(void)
{
	multi_role_col_sum_t s;

	col_summary(&s);
	nrc_usr_print(TAG "sum up=%u n=%u ok=%u stale=%u left=%u sta=%d h1=%u h2=%u h3=%u h4+=%u "
		      "rx=%u done=%u/%u fail=%u upd=%u boots_max=%u rst_wdt=%u heap=%u/%u nheap=%u\n",
		      (unsigned)(nrc_wsio_now_ms() / 1000), s.n, s.st[MR_NODE_OK],
		      s.st[MR_NODE_STALE], s.st[MR_NODE_LEFT],
		      nrc_wifi_softap_get_sta_num(WSIO_ROLE_ROOT_AP_VIF), s.hop[1], s.hop[2],
		      s.hop[3], (unsigned)(s.hop[4] + s.hop[5] + s.hop[6]), s.fota[MR_FOTA_RECEIVING],
		      (unsigned)(s.fota[MR_FOTA_COMPLETE] + s.fota[MR_FOTA_APPLIED] +
				 s.fota[MR_FOTA_SAME]), s.targets, s.fota[MR_FOTA_FAILED], s.updated,
		      s.boots_max, s.rst_wdt, (unsigned)(xPortGetFreeHeapSize() / 1024),
		      (unsigned)(xPortGetMinimumEverFreeHeapSize() / 1024), s.heap_min_kb);
}
