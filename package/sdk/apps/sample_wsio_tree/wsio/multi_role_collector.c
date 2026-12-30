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

/* sample_smart_conn WSIO build: the root's status collector (multi_role_collector.h). */

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "FreeRTOS.h"
#include "semphr.h"

#include "pb_decode.h"
#include "link_status.pb.h"

#include "multi_role_wsio_app.h"	/* MR_LS_FIELD_* */
#include "multi_role_collector.h"
#include "multi_role_fota.h"	/* test build: MR_FOTA_* */

/* the tree service's table is looked at this often (a node it no longer
 * lists twice in a row has left: one miss may be a roam in progress) */
#define MR_COL_TREE_MS		15000
/* ... through a snapshot of this many entries, taken at the start (no
 * allocation per look), the whole table in pieces of it
 * (nrc_wsio_tree_get_nodes_from(): col_tree_look()) */
#define MR_COL_TREE_SNAP	64
/* node state transitions handed to the sink per multi_role_col_tick() */
#define MR_COL_TICK_MAX		8
/* MR_NODE_F_*, private: the tree dropped it, a LEFT is due */
#define MR_NODE_F_GONE		0x10
/* ... and: its REBOOT was heard, the next numbered report restarts rx_b */
#define MR_NODE_F_BOOTED	0x20

/* the root's heap: cap entries of it from the start */
_Static_assert(sizeof(struct multi_role_node) == 56, "status table entry size");

static struct {
	SemaphoreHandle_t lock;
	struct multi_role_node *tab;
	nrc_wsio_tree_node_t *snap;	/* MR_COL_TREE_SNAP entries */
	uint16_t cap, n;
	uint32_t reports, bad, evicted;
	uint32_t stale_ms, left_ms, tree_ms;
	multi_role_col_sink_t sink;
} s_col;

nrc_err_t multi_role_col_init(uint16_t cap, uint32_t period_ms)
{
	s_col.lock = xSemaphoreCreateMutex();
	s_col.cap = cap;
	s_col.stale_ms = period_ms * 22 / 10;
	s_col.left_ms = s_col.stale_ms + 2 * period_ms;
	s_col.tab = pvPortMalloc((size_t)s_col.cap * sizeof(*s_col.tab));
	s_col.snap = pvPortMalloc(MR_COL_TREE_SNAP * sizeof(*s_col.snap));
	if (!s_col.lock || !s_col.tab || !s_col.snap) {
		multi_role_col_deinit();
		return NRC_FAIL;
	}
	return NRC_SUCCESS;
}

void multi_role_col_deinit(void)
{
	if (s_col.tab) {
		vPortFree(s_col.tab);
		s_col.tab = NULL;
	}
	if (s_col.snap) {
		vPortFree(s_col.snap);
		s_col.snap = NULL;
	}
	if (s_col.lock) {
		vSemaphoreDelete(s_col.lock);
		s_col.lock = NULL;
	}
}

uint16_t multi_role_col_cap(void)
{
	return s_col.cap;
}

uint32_t multi_role_col_stale_ms(void)
{
	return s_col.stale_ms;
}

uint32_t multi_role_col_left_ms(void)
{
	return s_col.left_ms;
}

const char *multi_role_col_ctl_name(int ctl)
{
	return ctl == MR_CTL_ON ? "on" : ctl == MR_CTL_OFF ? "off" : "-";
}

/* the fields the shared .proto does not declare (multi_role_wsio_app.h): the body
 * walked again for them, the decoder having skipped them */
static void ls_ext(const uint8_t *body, uint16_t len, multi_role_linkstat_t *ls)
{
	pb_istream_t is = pb_istream_from_buffer(body, len);
	pb_wire_type_t wt;
	uint32_t tag;
	uint64_t v;
	bool eof;

	while (pb_decode_tag(&is, &wt, &tag, &eof)) {
		if (wt == PB_WT_VARINT && ((tag >= MR_LS_FIELD_CTRL && tag <= MR_LS_FIELD_HEAP &&
		    tag != MR_LS_FIELD_FW) ||
		    (tag >= MR_LS_FIELD_SENT && tag <= MR_LS_FIELD_RMODE))) {
			if (!pb_decode_varint(&is, &v))
				return;
			switch (tag) {
			case MR_LS_FIELD_CTRL:
				ls->has_ctl = true;
				ls->ctl = v ? 1 : 0;
				break;
			case MR_LS_FIELD_FOTA:
				ls->has_fota = true;
				ls->fota = (uint8_t)v;
				ls->fota_pct = (uint8_t)(v >> 8);
				break;
			case MR_LS_FIELD_SENT:
				ls->sent = (uint32_t)v;
				break;
			case MR_LS_FIELD_ROAM_B:
				ls->roam_b = (uint32_t)v;
				break;
			case MR_LS_FIELD_ROAM_T:
				ls->roam_t = (uint32_t)v;
				break;
			case MR_LS_FIELD_RC_B:
				ls->rc_b = (uint32_t)v;
				break;
			case MR_LS_FIELD_RC_T:
				ls->rc_t = (uint32_t)v;
				break;
			case MR_LS_FIELD_RMODE:
				ls->has_rmode = true;
				ls->rmode = (uint8_t)v;
				break;
			case MR_LS_FIELD_BOOTS:
				ls->boots = (uint32_t)v;
				break;
			case MR_LS_FIELD_RST:
				ls->rst = (uint8_t)v;
				break;
			case MR_LS_FIELD_UPTIME:
				ls->up_s = (uint32_t)v;
				break;
			case MR_LS_FIELD_BOARD:
				ls->board = (uint16_t)v;
				break;
			case MR_LS_FIELD_HEAP:
				ls->heap_kb = (uint16_t)v;
				break;
			default:
				break;
			}
			continue;
		}
		if (wt == PB_WT_STRING && tag == MR_LS_FIELD_FW) {
			pb_istream_t sub;
			uint8_t tmp[32];
			size_t n;

			if (!pb_make_string_substream(&is, &sub))
				return;
			n = sub.bytes_left;
			if (n < sizeof(tmp) && pb_read(&sub, tmp, n)) {
				if (n >= sizeof(ls->fw))
					n = sizeof(ls->fw) - 1;
				memcpy(ls->fw, tmp, n);
				ls->fw[n] = '\0';
			} else if (!pb_read(&sub, NULL, sub.bytes_left)) {
				return;
			}
			if (!pb_close_string_substream(&is, &sub))
				return;
			continue;
		}
		if (!pb_skip_field(&is, wt))
			return;
	}
}

static uint16_t sat16(uint32_t v)
{
	return (uint16_t)(v > 0xFFFF ? 0xFFFF : v);
}

/* ---- firmware identities (test build): a node keeps an index ---------- */

static char s_fw[MR_COL_FW_MAX][24];

const char *multi_role_col_fw_name(uint8_t idx)
{
	if (!idx)
		return "-";
	if (idx > MR_COL_FW_MAX || !s_fw[idx - 1][0])
		return "?";
	return s_fw[idx - 1];
}

/* under the lock, or before the task runs */
static uint8_t fw_index(const char *id)
{
	int i;

	if (!id || !id[0])
		return 0;
	for (i = 0; i < MR_COL_FW_MAX; i++) {
		if (!s_fw[i][0]) {
			snprintf(s_fw[i], sizeof(s_fw[i]), "%s", id);
			return (uint8_t)(i + 1);
		}
		if (!strncmp(s_fw[i], id, sizeof(s_fw[i]) - 1))
			return (uint8_t)(i + 1);
	}
	return MR_COL_FW_OTHER;
}

uint8_t multi_role_col_fw_index(const char *id)
{
	uint8_t i;

	if (!s_col.lock)
		return fw_index(id);
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	i = fw_index(id);
	xSemaphoreGive(s_col.lock);
	return i;
}

const char *multi_role_col_state_name(int st)
{
	switch (st) {
	case MR_NODE_OK:    return "ok";
	case MR_NODE_STALE: return "stale";
	case MR_NODE_LEFT:  return "left";
	default:            return "?";
	}
}

void multi_role_col_set_sink(multi_role_col_sink_t fn)
{
	s_col.sink = fn;
}

/* the entry of mac, or a new one (the least recently heard when full) */
static struct multi_role_node *col_entry(const uint8_t *mac, uint32_t now, bool *fresh)
{
	struct multi_role_node *e, *old = NULL;
	int i;

	*fresh = false;
	for (i = 0; i < s_col.n; i++) {
		e = &s_col.tab[i];
		if (!memcmp(e->mac, mac, 6))
			return e;
		if (!old || (int32_t)(e->last_ms - old->last_ms) < 0)
			old = e;
	}
	if (s_col.n < s_col.cap) {
		e = &s_col.tab[s_col.n++];
	} else {
		e = old;
		s_col.evicted++;
	}
	memset(e, 0, sizeof(*e));
	memcpy(e->mac, mac, 6);
	e->last_ms = now;
	*fresh = true;
	return e;
}

static void col_emit(const multi_role_col_event_t *ev)
{
	multi_role_col_sink_t sink = s_col.sink;

	if (sink)
		sink(ev);
}

void multi_role_col_linkstat(const uint8_t *sa, const uint8_t *body, uint16_t len)
{
	smartconn_LinkStatus msg = smartconn_LinkStatus_init_zero;
	pb_istream_t is = pb_istream_from_buffer(body, len);
	multi_role_col_event_t ev;
	multi_role_linkstat_t ls;
	struct multi_role_node *e;
	bool fresh, back = false, ctl_moved = false;
	uint32_t back_s = 0;

	memset(&ev, 0, sizeof(ev));
	ev.sa = sa;
	ev.now_ms = nrc_wsio_now_ms();
	if (!pb_decode(&is, smartconn_LinkStatus_fields, &msg)) {
		s_col.bad++;
		ev.evt = MR_COL_EVT_BAD;
		ev.len = len;
		ev.err = PB_GET_ERROR(&is);
		col_emit(&ev);
		return;
	}
	memset(&ls, 0, sizeof(ls));
	ls.has_parent = msg.has_parent_mac && msg.parent_mac.size == 6;
	if (ls.has_parent)
		memcpy(ls.parent, msg.parent_mac.bytes, 6);
	ls.hop = (int32_t)msg.hop;
	ls.rssi = msg.rssi;
	ls.has_ver = msg.has_ver;
	if (msg.has_ver) {
		ls.ver[0] = msg.ver.major;
		ls.ver[1] = msg.ver.minor;
		ls.ver[2] = msg.ver.patch;
	}
	ls.n_cand = msg.candidates_count;
	ls.n_bl = msg.blacklist_count;
	ls_ext(body, len, &ls);

	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	e = col_entry(sa, ev.now_ms, &fresh);
	/* back from stale / left: the silence it ends, before the report */
	if (!fresh && MR_NODE_STATE(e) != MR_NODE_OK) {
		back = true;
		back_s = (ev.now_ms - e->last_ms) / 1000;
	}
	e->st = (uint8_t)((e->st & ~(0x03 | MR_NODE_F_GONE)) | MR_NODE_OK);
	if (fresh)
		ev.evt = MR_COL_EVT_NEW;
	else if (e->has_parent != ls.has_parent || e->hop != (int8_t)ls.hop ||
		 (ls.has_parent && memcmp(e->parent, ls.parent, 6) != 0))
		ev.evt = MR_COL_EVT_CHANGE;
	else
		ev.evt = MR_COL_EVT_UPDATE;
	e->has_parent = ls.has_parent;
	if (e->has_parent)
		memcpy(e->parent, ls.parent, 6);
	else
		memset(e->parent, 0, 6);
	e->hop = (int8_t)ls.hop;
	e->rssi = (int8_t)ls.rssi;
	e->n_cand = (uint8_t)ls.n_cand;
	e->n_bl = (uint8_t)ls.n_bl;
	e->ver[0] = ls.has_ver ? (uint8_t)ls.ver[0] : 0;
	e->ver[1] = ls.has_ver ? (uint8_t)ls.ver[1] : 0;
	e->ver[2] = ls.has_ver ? (uint8_t)ls.ver[2] : 0;
	if (ls.has_ctl) {
		uint8_t c = ls.ctl ? MR_CTL_ON : MR_CTL_OFF;

		ctl_moved = !fresh && e->ctl != c;
		e->ctl = c;
	}
	if (ls.has_rmode)
		e->st = (uint8_t)(ls.rmode == MR_RMODE_POLL ? e->st | MR_NODE_F_POLL :
				  e->st & ~MR_NODE_F_POLL);
	if (ls.sent) {
		uint16_t s = (uint16_t)ls.sent;

		if (e->st & MR_NODE_F_BOOTED)
			e->rx_b = 1;	/* its REBOOT came first: counted from the boot */
		else if (fresh || !e->sent)
			e->rx_b = s;	/* mid-boot: what came before is not known */
		else if ((int16_t)(uint16_t)(s - e->sent) < 0)
			e->rx_b = 1;	/* it rebooted: its count restarted at 1 */
		else
			e->rx_b++;	/* a repeat of e->sent counts too (loss < 0) */
		e->sent = s;
	} else {
		e->sent = e->rx_b = 0;
	}
	e->st &= (uint8_t)~MR_NODE_F_BOOTED;
	e->roam_b = sat16(ls.roam_b);
	e->roam_t = sat16(ls.roam_t);
	e->rc_b = sat16(ls.rc_b);
	e->rc_t = sat16(ls.rc_t);
	if (ls.has_fota) {
		e->fota = ls.fota;
		e->fota_pct = ls.fota_pct;
	}
	if (ls.fw[0])
		e->fw = fw_index(ls.fw);
	e->boots = (uint16_t)ls.boots;
	e->rst = ls.rst;
	e->up_s = ls.up_s;
	e->board = ls.board;
	e->heap_kb = ls.heap_kb;
	e->reports++;
	e->last_ms = ev.now_ms;
	ev.reports = e->reports;
	s_col.reports++;
	xSemaphoreGive(s_col.lock);

	if (back) {
		multi_role_col_event_t ok = ev;

		ok.evt = MR_COL_EVT_OK;
		ok.ls = NULL;
		ok.age_s = back_s;
		col_emit(&ok);
	}
	ev.ls = &ls;
	col_emit(&ev);
	if (ctl_moved) {
		multi_role_col_event_t c = ev;

		c.evt = MR_COL_EVT_CTRL;
		c.ls = NULL;
		c.ctl = ls.ctl;
		c.res = MR_COL_CTL_SRC_REPORT;
		col_emit(&c);
	}
}

void multi_role_col_ctrl_ack(const uint8_t *sa, uint8_t state, uint16_t seq)
{
	multi_role_col_event_t ev;
	int i;

	if (s_col.tab) {
		xSemaphoreTake(s_col.lock, portMAX_DELAY);
		for (i = 0; i < s_col.n; i++)
			if (!memcmp(s_col.tab[i].mac, sa, 6)) {
				s_col.tab[i].ctl = state ? MR_CTL_ON : MR_CTL_OFF;
				break;
			}
		xSemaphoreGive(s_col.lock);
	}
	memset(&ev, 0, sizeof(ev));
	ev.evt = MR_COL_EVT_CTRL;
	ev.sa = sa;
	ev.now_ms = nrc_wsio_now_ms();
	ev.ctl = state;
	ev.seq = seq;
	ev.res = MR_COL_CTL_SRC_ACK;
	col_emit(&ev);
}

void multi_role_col_ctrl_result(const uint8_t *mac, uint8_t op, uint8_t arg, uint8_t res,
			uint8_t state, uint16_t seq, uint8_t tries, uint32_t ms)
{
	multi_role_col_event_t ev;

	memset(&ev, 0, sizeof(ev));
	ev.evt = MR_COL_EVT_CTRL_RESULT;
	ev.sa = mac;
	ev.now_ms = nrc_wsio_now_ms();
	ev.op = op;
	ev.arg = arg;
	ev.res = res;
	ev.ctl = state;
	ev.seq = seq;
	ev.tries = tries;
	ev.ms = ms;
	col_emit(&ev);
}

void multi_role_col_ctrl_done(uint8_t op, uint8_t arg, uint16_t n, uint16_t n_ack, uint16_t n_noack,
		      uint16_t n_dfail, uint32_t ms)
{
	multi_role_col_event_t ev;

	memset(&ev, 0, sizeof(ev));
	ev.evt = MR_COL_EVT_CTRL_DONE;
	ev.now_ms = nrc_wsio_now_ms();
	ev.op = op;
	ev.arg = arg;
	ev.n = n;
	ev.n_ack = n_ack;
	ev.n_noack = n_noack;
	ev.n_dfail = n_dfail;
	ev.ms = ms;
	col_emit(&ev);
}

/* the entry of mac, NULL if none; under the lock */
static struct multi_role_node *col_find(const uint8_t *mac)
{
	int i;

	for (i = 0; i < s_col.n; i++)
		if (!memcmp(s_col.tab[i].mac, mac, 6))
			return &s_col.tab[i];
	return NULL;
}

void multi_role_col_reboot(const uint8_t *sa, uint32_t boots, uint8_t reason, const char *fw)
{
	multi_role_col_event_t ev;
	struct multi_role_node *e;

	if (s_col.tab) {
		xSemaphoreTake(s_col.lock, portMAX_DELAY);
		e = col_find(sa);
		if (e) {
			e->st |= MR_NODE_F_BOOTED;
			/* test build: the identity it booted, at once - an applied FOTA is
			 * attributed to this reboot, not to the report that follows */
			if (fw && fw[0]) {
				e->fw = fw_index(fw);
				if (e->fota_fl & MR_FOTA_FL_TARGET)
					e->fota_fl |= MR_FOTA_FL_BOOTED;
			}
		}
		xSemaphoreGive(s_col.lock);
	}
	memset(&ev, 0, sizeof(ev));
	ev.evt = MR_COL_EVT_REBOOT;
	ev.sa = sa;
	ev.now_ms = nrc_wsio_now_ms();
	ev.boots = boots;
	ev.reason = reason;
	ev.fw = fw ? fw : "";
	col_emit(&ev);
}

/*
 * The tree service's table: what the nodes send by themselves. With the
 * report merge (multi_role_report.c WSIO_REPORT_MERGE) and LINKSTAT on
 * request (WSIO_LINKSTAT_ON_REQUEST) a node's attach, its change of place
 * and its heartbeat are the tree service's report, not a LINKSTAT: a table
 * fed by LINKSTATs alone held none of the nodes after a root restart (the
 * nodes had nothing to say) and kept a node that roamed "left". So a node
 * the tree lists is an entry here too: new (its place from the tree: parent,
 * hop, RSSI; the rest comes with its next LINKSTAT), its place as the tree
 * has it when the tree heard it after the last LINKSTAT, its age the tree's
 * (last_ms the tree's last word from it, when later), back to ok when that
 * is within the stale limit. A node the tree stops listing (two looks in a
 * row) has left. No frame is sent for any of it.
 */
#define MR_NODE_F_LOOK		0x80	/* listed by the tree in this look */

/* one entry of the tree's table (the lock not held: taken here, the event
 * after it) */
static void col_tree_entry(const nrc_wsio_tree_node_t *t, uint32_t now, int *budget, int *quiet)
{
	static const uint8_t zero[6] = {0};
	multi_role_col_event_t ev;
	multi_role_linkstat_t ls;
	struct multi_role_node *e;
	uint32_t seen = now - t->age_ms, back_s = 0;
	bool fresh = false, back = false, place = false;

	memset(&ls, 0, sizeof(ls));
	ls.has_parent = memcmp(t->parent_bssid, zero, 6) != 0;
	if (ls.has_parent)
		memcpy(ls.parent, t->parent_bssid, 6);
	ls.hop = t->hop;
	ls.rssi = t->rssi;
	memset(&ev, 0, sizeof(ev));
	ev.sa = t->sta_mac;
	ev.now_ms = now;
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	e = col_find(t->sta_mac);
	if (!e)
		e = col_entry(t->sta_mac, seen, &fresh);
	e->st = (uint8_t)((e->st | MR_NODE_F_IN_TREE | MR_NODE_F_LOOK) &
			  ~(MR_NODE_F_TREE_MISS | MR_NODE_F_GONE));
	if (fresh || (int32_t)(seen - e->last_ms) > 0) {
		/* the tree heard it last: its place and age are the tree's */
		place = !fresh && (e->has_parent != ls.has_parent || e->hop != (int8_t)ls.hop ||
				   (ls.has_parent && memcmp(e->parent, ls.parent, 6) != 0));
		if (!fresh && MR_NODE_STATE(e) != MR_NODE_OK && now - seen <= s_col.stale_ms) {
			back = true;
			back_s = (seen - e->last_ms) / 1000;
			e->st = (uint8_t)((e->st & ~0x03) | MR_NODE_OK);
		}
		e->has_parent = ls.has_parent;
		memcpy(e->parent, ls.parent, 6);
		e->hop = (int8_t)ls.hop;
		e->rssi = (int8_t)ls.rssi;
		e->last_ms = seen;
	}
	ev.reports = e->reports;
	xSemaphoreGive(s_col.lock);

	/* the look's event budget: a root (re)start would hand the sink one
	 * attach per node of the table in one call (200 lines) */
	if ((back || fresh || place) && *budget <= 0) {
		(*quiet)++;
		return;
	}
	if (back || fresh || place)
		(*budget)--;
	if (back) {
		ev.evt = MR_COL_EVT_OK;
		ev.age_s = back_s;
		col_emit(&ev);
	}
	if (fresh || place) {
		ev.evt = fresh ? MR_COL_EVT_NEW : MR_COL_EVT_CHANGE;
		ev.age_s = 0;
		ev.ls = &ls;
		col_emit(&ev);
	}
}

/* every MR_COL_TREE_MS: the whole table, in pieces of MR_COL_TREE_SNAP (an
 * entry added or removed between two pieces may be missed once: a departure
 * takes two looks). An empty or stopped table says nothing. */
static void col_tree_look(uint32_t now)
{
	struct multi_role_node *e;
	int i, nt, start = 0, budget = MR_COL_TICK_MAX, quiet = 0;

	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	for (i = 0; i < s_col.n; i++)
		s_col.tab[i].st &= (uint8_t)~MR_NODE_F_LOOK;
	xSemaphoreGive(s_col.lock);
	do {
		nt = nrc_wsio_tree_get_nodes_from(start, s_col.snap, MR_COL_TREE_SNAP);
		for (i = 0; i < nt; i++)
			col_tree_entry(&s_col.snap[i], now, &budget, &quiet);
		if (nt > 0)
			start += nt;
	} while (nt == MR_COL_TREE_SNAP && start < NRC_WSIO_TREE_MAX_NODES);
	/* beyond the budget: taken in, one line for all of them (the model's
	 * only line of its own; "smartconn status" lists them) */
	if (quiet)
		nrc_usr_print("[MR] tree: %d more node(s) taken from the tree's table or moved, "
			      "not printed one by one\n", quiet);
	if (!start)
		return;
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	for (i = 0; i < s_col.n; i++) {
		e = &s_col.tab[i];
		if ((e->st & MR_NODE_F_LOOK) || !(e->st & MR_NODE_F_IN_TREE))
			continue;
		if (e->st & MR_NODE_F_TREE_MISS)
			e->st = (uint8_t)((e->st & ~(MR_NODE_F_IN_TREE | MR_NODE_F_TREE_MISS)) |
					  MR_NODE_F_GONE);
		else
			e->st |= MR_NODE_F_TREE_MISS;
	}
	xSemaphoreGive(s_col.lock);
}

void multi_role_col_tick(uint32_t now)
{
	struct {
		uint8_t mac[6];
		uint8_t evt, by;
		uint32_t age_s;
	} tr[MR_COL_TICK_MAX];
	multi_role_col_event_t ev;
	struct multi_role_node *e;
	int i, n = 0;

	if (!s_col.tab)
		return;
	/* the tree service's table (col_tree_look(): entries made from it too,
	 * so an empty table here looks as well). Only this task uses the
	 * snapshot. */
	if (now - s_col.tree_ms >= MR_COL_TREE_MS && nrc_wsio_tree_is_enabled()) {
		s_col.tree_ms = now;
		col_tree_look(now);
	}
	if (!s_col.n)
		return;

	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	for (i = 0; i < s_col.n && n < MR_COL_TICK_MAX; i++) {
		uint32_t age;
		int st, to = -1, by = 0;

		e = &s_col.tab[i];
		age = now - e->last_ms;
		st = MR_NODE_STATE(e);
		if (st != MR_NODE_LEFT && (e->st & MR_NODE_F_GONE)) {
			to = MR_NODE_LEFT;
			by = MR_COL_LEFT_TREE;
		} else if (st != MR_NODE_LEFT && s_col.left_ms && age > s_col.left_ms) {
			to = MR_NODE_LEFT;
			by = MR_COL_LEFT_AGE;
		} else if (st == MR_NODE_OK && s_col.stale_ms && age > s_col.stale_ms) {
			to = MR_NODE_STALE;
		}
		if (to < 0)
			continue;
		e->st = (uint8_t)((e->st & ~(0x03 | MR_NODE_F_GONE)) | to);
		memcpy(tr[n].mac, e->mac, 6);
		tr[n].evt = to == MR_NODE_LEFT ? MR_COL_EVT_LEFT : MR_COL_EVT_STALE;
		tr[n].by = (uint8_t)by;
		tr[n].age_s = age / 1000;
		n++;
	}
	xSemaphoreGive(s_col.lock);

	for (i = 0; i < n; i++) {
		memset(&ev, 0, sizeof(ev));
		ev.evt = (multi_role_col_evt_t)tr[i].evt;
		ev.sa = tr[i].mac;
		ev.now_ms = now;
		ev.age_s = tr[i].age_s;
		ev.left_by = tr[i].by;
		col_emit(&ev);
	}
}

int multi_role_col_snapshot(struct multi_role_node **copy, multi_role_col_stats_t *st)
{
	int n;

	*copy = NULL;
	if (!s_col.lock) {
		/* not initialised (multi_role_col_init() failed): an empty table */
		memset(st, 0, sizeof(*st));
		return 0;
	}
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	n = s_col.n;
	*copy = n ? pvPortMalloc((size_t)n * sizeof(**copy)) : NULL;
	if (*copy)
		memcpy(*copy, s_col.tab, (size_t)n * sizeof(**copy));
	st->cap = s_col.cap;
	st->n = (uint16_t)n;
	st->reports = s_col.reports;
	st->bad = s_col.bad;
	st->evicted = s_col.evicted;
	xSemaphoreGive(s_col.lock);
	if (n && !*copy)
		return -1;
	return n;
}

void multi_role_col_counts(uint16_t cnt[3])
{
	int i;

	cnt[0] = cnt[1] = cnt[2] = 0;
	if (!s_col.lock)
		return;
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	for (i = 0; i < s_col.n; i++) {
		int st = MR_NODE_STATE(&s_col.tab[i]);

		cnt[st <= MR_NODE_LEFT ? st : MR_NODE_OK]++;
	}
	xSemaphoreGive(s_col.lock);
}

int multi_role_col_snapshot_range(uint16_t start, uint16_t max, struct multi_role_node *out,
				  multi_role_col_stats_t *st)
{
	int n = 0;

	memset(st, 0, sizeof(*st));
	if (!s_col.lock)
		return 0;
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	if (start < s_col.n) {
		n = s_col.n - start;
		if (n > max)
			n = max;
		memcpy(out, &s_col.tab[start], (size_t)n * sizeof(*out));
	}
	st->cap = s_col.cap;
	st->n = s_col.n;
	st->reports = s_col.reports;
	st->bad = s_col.bad;
	st->evicted = s_col.evicted;
	xSemaphoreGive(s_col.lock);
	return n;
}

void multi_role_col_summary(multi_role_col_sum_t *s, uint8_t img)
{
	int i;

	memset(s, 0, sizeof(*s));
	if (!s_col.lock)
		return;
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	s->n = s_col.n;
	for (i = 0; i < s_col.n; i++) {
		const struct multi_role_node *e = &s_col.tab[i];
		int st = MR_NODE_STATE(e);

		s->st[st <= MR_NODE_LEFT ? st : MR_NODE_OK]++;
		s->hop[e->hop < 1 ? 0 : e->hop > 5 ? 6 : e->hop]++;
		s->rssi[e->rssi >= -50 ? 0 : e->rssi >= -60 ? 1 : e->rssi >= -70 ? 2 :
			e->rssi >= -80 ? 3 : 4]++;
		s->fota[e->fota < 8 ? e->fota : 0]++;
		if (e->fota == MR_FOTA_RECEIVING)
			s->fota_pct_sum += e->fota_pct;
		if (e->fota_fl & MR_FOTA_FL_APPLIED)
			s->applied++;
		s->fw[e->fw == MR_COL_FW_OTHER ? MR_COL_FW_MAX + 1 :
		      e->fw <= MR_COL_FW_MAX ? e->fw : 0]++;
		if (!i || e->boots < s->boots_min)
			s->boots_min = e->boots;
		if (e->boots > s->boots_max)
			s->boots_max = e->boots;
		if (e->boots > 1)
			s->rebooted++;
		s->boots_sum += e->boots;
		if (e->rst & 0x01)		/* BR_POR */
			s->rst_por++;
		else if (e->rst & 0x02)		/* BR_WDOG */
			s->rst_wdt++;
		else if (e->rst & 0x30)		/* BR_SYSRST_CM3 / CM0 */
			s->rst_sw++;
		else if (e->rst)
			s->rst_other++;
		if (!i || e->up_s < s->up_min_s)
			s->up_min_s = e->up_s;
		if (e->fota_fl & MR_FOTA_FL_TARGET)
			s->targets++;
		if (img && e->fw == img)
			s->updated++;
		if (e->heap_kb && (!s->heap_min_kb || e->heap_kb < s->heap_min_kb))
			s->heap_min_kb = e->heap_kb;
	}
	xSemaphoreGive(s_col.lock);
}

bool multi_role_col_find_board(uint16_t board, uint8_t mac[6])
{
	bool found = false;
	int i;

	if (!s_col.lock || !board)
		return false;
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	for (i = 0; i < s_col.n; i++)
		if (s_col.tab[i].board == board) {
			memcpy(mac, s_col.tab[i].mac, 6);
			found = true;
			break;
		}
	xSemaphoreGive(s_col.lock);
	return found;
}

void multi_role_col_diag(const uint8_t *sa, const uint8_t *body, uint16_t len)
{
	multi_role_col_event_t ev;

	memset(&ev, 0, sizeof(ev));
	ev.evt = MR_COL_EVT_DIAG;
	ev.sa = sa;
	ev.now_ms = nrc_wsio_now_ms();
	ev.diag = body;
	ev.len = len;
	col_emit(&ev);
}

void multi_role_col_fota_event(const uint8_t *sa, uint8_t kind, uint16_t session, uint8_t pct,
			       uint8_t reason, uint8_t st)
{
	multi_role_col_event_t ev;
	struct multi_role_node *e;
	uint16_t cur = multi_role_fota_session();

	memset(&ev, 0, sizeof(ev));
	ev.evt = MR_COL_EVT_FOTA;
	ev.sa = sa;
	ev.now_ms = nrc_wsio_now_ms();
	ev.session = session;
	ev.fota_kind = kind;
	ev.fota_pct = pct;
	ev.fota_reason = reason;
	ev.fota_cur = cur && session == cur;
	if (ev.fota_cur && s_col.lock) {
		xSemaphoreTake(s_col.lock, portMAX_DELAY);
		e = col_find(sa);
		if (e) {
			/* a late joiner the INFO repeat reached: a target from now */
			if (!(e->fota_fl & MR_FOTA_FL_TARGET) || e->fota_ses != (uint8_t)session)
				e->fota_fl = (uint8_t)((e->fota_fl & ~MR_FOTA_FL_SESSION) |
						       MR_FOTA_FL_TARGET);
			e->fota_ses = (uint8_t)session;
			e->fota_fl &= (uint8_t)~MR_FOTA_FL_SILENT;
			if (kind == MR_EVENT_FOTA_COMPLETE) {
				e->fota = MR_FOTA_COMPLETE;
				e->fota_pct = 100;
				e->fota_fl = (uint8_t)((e->fota_fl | MR_FOTA_FL_COMPLETE) &
						       ~MR_FOTA_FL_REASON);
			} else {
				if (st < MR_FOTA_ST_MAX)
					e->fota = st;
				e->fota_pct = pct;
				if (reason >= MR_FOTA_FAIL_MAX)
					reason = MR_FOTA_FAIL_MAX - 1;
				e->fota_fl = (uint8_t)((e->fota_fl & ~MR_FOTA_FL_REASON) |
						       reason << MR_FOTA_FL_REASON_SHIFT);
				/* an image dropped (abort, erase, timeout) is no longer in */
				if (st != MR_FOTA_COMPLETE && st != MR_FOTA_APPLIED)
					e->fota_fl &= (uint8_t)~MR_FOTA_FL_COMPLETE;
			}
		}
		xSemaphoreGive(s_col.lock);
	}
	col_emit(&ev);
}

void multi_role_col_clear(void)
{
	if (!s_col.lock)
		return;
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	s_col.n = 0;
	s_col.reports = s_col.bad = s_col.evicted = 0;
	xSemaphoreGive(s_col.lock);
}

bool multi_role_col_remove(const uint8_t *mac)
{
	bool found = false;
	int i;

	if (!s_col.lock)
		return false;
	xSemaphoreTake(s_col.lock, portMAX_DELAY);
	for (i = 0; i < s_col.n; i++)
		if (!memcmp(s_col.tab[i].mac, mac, 6)) {
			memmove(&s_col.tab[i], &s_col.tab[i + 1],
				(size_t)(s_col.n - i - 1) * sizeof(*s_col.tab));
			s_col.n--;
			found = true;
			break;
		}
	xSemaphoreGive(s_col.lock);
	return found;
}
