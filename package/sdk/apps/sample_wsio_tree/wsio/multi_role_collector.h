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
 * sample_smart_conn WSIO build: the root's status collector, the model.
 *
 * One entry per reporting node, keyed by the frame's SA (the node's STA vif
 * MAC), up to the capacity given at multi_role_col_init(); the least recently heard
 * entry goes when it is full. multi_role_col_linkstat() decodes a LINKSTAT body into
 * the fixed fields of multi_role_linkstat_t, updates the table and hands one event
 * to the sink. Every node the tree service lists is an entry too (the tree's
 * report is what a node sends by itself - its attach, a change, its heartbeat -
 * with the report merge and LINKSTAT on request): multi_role_col_tick() takes
 * its place (parent, hop, RSSI) and age from the tree's table every 15 s; at
 * most MR_COL_TICK_MAX of those events a look go to the sink, the rest in one
 * summary line (the model's only line of its own). The model prints nothing: what an event becomes is the sink's
 * business - the console line (multi_role_collector_print.c, the default) or, on an ATCMD
 * root, a fixed-field event line for the host. Per-node data belongs in
 * multi_role_col_event_t / struct multi_role_node, not in a sink.
 *
 * Node state, from what the root already hears (no frame is sent for it):
 *   ok     a report (a LINKSTAT, or the tree's) within the stale limit
 *          (2.2 report periods)
 *   stale  no report for longer than that
 *   left   the tree service no longer lists the node (a departure its
 *          relay reported, the SoftAP's idle expiry, the tree's age limit),
 *          or stale for two more report periods
 * Any report puts it back to ok. Each transition is an event; entries are
 * kept (a left node stays in the table until evicted or cleared).
 *
 * Threads: multi_role_col_linkstat(), multi_role_col_reboot() and multi_role_col_tick() run on the
 * mr_wsio task, the snapshot and clear on the console; the table is behind a
 * mutex, the sink is called without it (on the mr_wsio task).
 */

#ifndef __MULTI_ROLE_COLLECTOR_H__
#define __MULTI_ROLE_COLLECTOR_H__

#include "nrc_sdk.h"

/* one decoded LinkStatus (smartconn.LinkStatus), full width */
typedef struct {
	bool has_parent;	/* parent_mac present, 6 bytes */
	uint8_t parent[6];
	int32_t hop;		/* -1 travels as 0xffffffff */
	int32_t rssi;
	bool has_ver;
	uint32_t ver[3];	/* major, minor, patch */
	uint32_t n_cand;	/* Smart Connection candidates */
	uint32_t n_bl;		/* blacklist entries */
	bool has_ctl;		/* field MR_LS_FIELD_CTRL present (multi_role_wsio_app.h) */
	uint8_t ctl;		/* the node's CTRL output, 0 off 1 on */
	/* fields MR_LS_FIELD_SENT..RC_T: 0 from an older node */
	uint32_t sent;		/* the report's number since the node's boot */
	uint32_t roam_b, roam_t, rc_b, rc_t;	/* its uplink counters */
	/* field MR_LS_FIELD_RMODE: absent from an older node */
	bool has_rmode;
	uint8_t rmode;		/* its report mode, MR_RMODE_* */
	/* test build (multi_role_wsio_app.h, fields 16..): absent = 0 / "" */
	bool has_fota;
	uint8_t fota, fota_pct;	/* MR_FOTA_* (multi_role_fota.h), percent */
	char fw[24];		/* the firmware identity (MR_FWID_MAX) */
	uint32_t boots;		/* the node's boot count */
	uint8_t rst;		/* its last reset cause (PMC boot reason bits) */
	uint32_t up_s;		/* its uptime */
	uint16_t board;		/* its board number (EPD) */
	uint16_t heap_kb;	/* its minimum-ever free heap, KB */
} multi_role_linkstat_t;

typedef enum {
	MR_COL_EVT_NEW = 0,	/* a node the table did not hold */
	MR_COL_EVT_CHANGE,	/* its parent or hop moved */
	MR_COL_EVT_UPDATE,	/* same place, a fresh report */
	MR_COL_EVT_BAD,		/* the body did not decode */
	MR_COL_EVT_OK,		/* a stale or left node reported again (before its
				 * CHANGE / UPDATE); age_s: how long it was silent */
	MR_COL_EVT_STALE,	/* no report within the stale limit; age_s */
	MR_COL_EVT_LEFT,	/* gone (left_by); age_s */
	MR_COL_EVT_REBOOT,	/* the node's REBOOT event; boots, reason */
	MR_COL_EVT_CTRL,	/* its CTRL output: a CTRL ACK, or a report that
				 * shows a new state (after its CHANGE / UPDATE);
				 * ctl, seq, src */
	MR_COL_EVT_CTRL_RESULT,	/* a command's end for one node; op, arg, res,
				 * ctl (ACK only), seq, tries, ms */
	MR_COL_EVT_CTRL_DONE,	/* a command's end; sa NULL; op, arg, n, n_ack,
				 * n_noack, n_dfail, ms */
	MR_COL_EVT_FOTA,	/* test build: the node's FOTA event; fota_kind,
				 * session, fota_pct, fota_reason, fota_cur */
	MR_COL_EVT_DIAG,	/* test build: the answer to a CTRL diagnostic
				 * (EVENT SCINFO / SIG / STAT); diag, len */
} multi_role_col_evt_t;

/* MR_COL_EVT_CTRL_RESULT res */
enum {
	MR_CTRL_RES_ACK = 0,	/* the node's CTRL ACK */
	MR_CTRL_RES_NOACK,	/* no ACK within the tries */
	MR_CTRL_RES_DFAIL,	/* the last try was lost on the way */
};

/* MR_COL_EVT_CTRL src */
enum {
	MR_COL_CTL_SRC_ACK = 0,
	MR_COL_CTL_SRC_REPORT,
};

/* struct multi_role_node.ctl */
enum {
	MR_CTL_UNKNOWN = 0,
	MR_CTL_OFF = 1,
	MR_CTL_ON = 2,
};

/* node state (struct multi_role_node.st) */
enum {
	MR_NODE_OK = 0,
	MR_NODE_STALE = 1,
	MR_NODE_LEFT = 2,
};

/* MR_COL_EVT_LEFT: what said so */
enum {
	MR_COL_LEFT_TREE = 1,	/* the tree service no longer lists it */
	MR_COL_LEFT_AGE = 2,	/* stale for two more report periods */
};

typedef struct {
	multi_role_col_evt_t evt;
	const uint8_t *sa;		/* the node */
	const multi_role_linkstat_t *ls;	/* NEW / CHANGE / UPDATE only */
	uint16_t reports;		/* the entry's report count, this one included */
	uint16_t len;			/* MR_COL_EVT_BAD: body length; DIAG: diag's */
	const uint8_t *diag;		/* DIAG: the EVENT body, the kind first
					 * (multi_role_wsio_app.h) */
	const char *err;		/* MR_COL_EVT_BAD: the decoder's reason */
	uint32_t now_ms;
	uint32_t age_s;			/* OK / STALE / LEFT: time since the last report */
	uint8_t left_by;		/* LEFT: MR_COL_LEFT_* */
	uint8_t reason;			/* REBOOT: reset reason (0 unknown) */
	uint32_t boots;			/* REBOOT: boot count (0 unknown) */
	uint8_t ctl;			/* CTRL*: 0 off, 1 on */
	uint8_t op, arg;		/* CTRL_RESULT / DONE: MR_CTRL_OP_SET|GET, state */
	uint8_t res;			/* CTRL: MR_COL_CTL_SRC_*; CTRL_RESULT: MR_CTRL_RES_* */
	uint8_t tries;			/* CTRL_RESULT */
	uint16_t seq;			/* CTRL / CTRL_RESULT: the command's seq */
	uint32_t ms;			/* CTRL_RESULT: first try -> end; DONE: duration */
	uint16_t n, n_ack, n_noack, n_dfail;	/* CTRL_DONE */
	/* test build */
	const char *fw;			/* REBOOT: the identity it boots ("" unknown) */
	uint16_t session;		/* FOTA: the event's session */
	uint8_t fota_kind;		/* FOTA: MR_EVENT_FOTA_* */
	uint8_t fota_pct;		/* FOTA: percent received */
	uint8_t fota_reason;		/* FOTA: MR_FOTA_FAIL_* */
	bool fota_cur;			/* FOTA: of the root's current / last session */
} multi_role_col_event_t;

/* mr_wsio task, after the table is updated (no lock held) */
typedef void (*multi_role_col_sink_t)(const multi_role_col_event_t *ev);

/* one node of the table (56 B; st sits in what was padding) */
struct multi_role_node {
	uint8_t mac[6];
	uint8_t parent[6];
	uint8_t has_parent;
	int8_t hop;
	int8_t rssi;
	uint8_t n_cand;
	uint8_t n_bl;
	uint8_t ver[3];
	uint16_t reports;
	uint8_t st;		/* MR_NODE_* in bits 0-1, MR_NODE_F_* */
	uint8_t ctl;		/* MR_CTL_* */
	uint32_t last_ms;	/* the entry's age is now - last_ms */
	/* report loss. sent: the last report's number (low 16 bits; 0 an
	 * older node's); rx_b: reports heard since the node's boot - an entry
	 * that starts mid-boot (new, the root rebooted, cleared) starts level
	 * with sent - so its loss is MR_NODE_LOST(e) */
	uint16_t sent;
	uint16_t rx_b;
	uint16_t roam_b, roam_t;	/* uplink counters, as reported (saturated) */
	uint16_t rc_b, rc_t;
	/* test build */
	uint8_t fw;		/* firmware identity: multi_role_col_fw_name() index */
	uint8_t fota;		/* MR_FOTA_* (multi_role_fota.h) */
	uint8_t fota_pct;
	uint8_t fota_fl;	/* MR_FOTA_FL_* (the root's own) */
	uint16_t boots;		/* as reported (low 16 bits) */
	uint16_t board;		/* board number, 0 none */
	uint32_t up_s;		/* uptime at the last report */
	uint8_t rst;		/* reset cause bits */
	uint8_t fota_ses;	/* the low byte of the session fota_fl is about */
	uint16_t heap_kb;	/* its minimum-ever free heap, KB (0 not reported) */
};
/* struct multi_role_node.fw: 0 not reported, 1..MR_COL_FW_MAX an identity,
 * MR_COL_FW_OTHER one past the table's room */
#define MR_COL_FW_MAX		8
#define MR_COL_FW_OTHER		0xFF
#define MR_NODE_STATE(e)	((e)->st & 0x03)
#define MR_NODE_LOST(e)		((int16_t)(uint16_t)((e)->sent - (e)->rx_b))
#define MR_NODE_F_IN_TREE	0x04	/* the tree service listed it */
#define MR_NODE_F_TREE_MISS	0x08	/* ... and missed it once since */
#define MR_NODE_F_POLL		0x40	/* its last report said poll mode (0x10, 0x20:
					 * the collector's own) */

typedef struct {
	uint16_t cap, n;
	uint32_t reports, bad, evicted;
} multi_role_col_stats_t;

/* the table of cap entries (heap), node states for reports every period_ms;
 * NRC_FAIL: no memory (nothing is kept) */
nrc_err_t multi_role_col_init(uint16_t cap, uint32_t period_ms);
void multi_role_col_deinit(void);
uint16_t multi_role_col_cap(void);

/* NULL: no sink */
void multi_role_col_set_sink(multi_role_col_sink_t fn);

/* a LINKSTAT body from sa: decode, update, one event to the sink */
void multi_role_col_linkstat(const uint8_t *sa, const uint8_t *body, uint16_t len);

/* an EVENT REBOOT from sa: one event to the sink (the report that follows it
 * fills the entry; an entry it has restarts its report count). Test build:
 * fw, the identity it booted ("" unknown), goes into an existing entry at
 * once, which a session's target also gets MR_FOTA_FL_BOOTED. */
void multi_role_col_reboot(const uint8_t *sa, uint32_t boots, uint8_t reason, const char *fw);

/* CTRL (multi_role_ctrl.c): an ACK from sa (state 0 off / 1 on: the entry's ctl,
 * not created if absent, and one event); a command's result for one node;
 * a command's end */
void multi_role_col_ctrl_ack(const uint8_t *sa, uint8_t state, uint16_t seq);
void multi_role_col_ctrl_result(const uint8_t *mac, uint8_t op, uint8_t arg, uint8_t res,
			uint8_t state, uint16_t seq, uint8_t tries, uint32_t ms);
void multi_role_col_ctrl_done(uint8_t op, uint8_t arg, uint16_t n, uint16_t n_ack, uint16_t n_noack,
		      uint16_t n_dfail, uint32_t ms);
const char *multi_role_col_ctl_name(int ctl);	/* MR_CTL_*: "-", "off", "on" */

/* about once a second: the stale / left transitions (at most a few per
 * call; the rest follow on the next), the tree service's table every 15 s */
void multi_role_col_tick(uint32_t now);

/* stale and left limits (ms), from the report period */
uint32_t multi_role_col_stale_ms(void);
uint32_t multi_role_col_left_ms(void);
const char *multi_role_col_state_name(int st);

/* the table and its counters, copied under the lock. *copy is heap
 * (vPortFree() it), NULL when the table is empty; -1: no memory for the
 * copy (st is filled anyway). */
int multi_role_col_snapshot(struct multi_role_node **copy, multi_role_col_stats_t *st);

/* the entries per state, cnt[MR_NODE_OK / STALE / LEFT], counted under the
 * lock (no copy) */
void multi_role_col_counts(uint16_t cnt[3]);

/* up to max entries from index start into out (the caller's buffer, no
 * allocation: a page of a 200-node table); returns how many, st filled */
int multi_role_col_snapshot_range(uint16_t start, uint16_t max, struct multi_role_node *out,
				  multi_role_col_stats_t *st);

/* test build: FOTA - a node's FOTA event (EVENT kind MR_EVENT_FOTA_*): for the root's
 * current / last session the entry's state, percent and flags (a node not
 * a target - a late joiner the INFO repeat reached - becomes one); one
 * event to the sink either way */
void multi_role_col_fota_event(const uint8_t *sa, uint8_t kind, uint16_t session, uint8_t pct,
			       uint8_t reason, uint8_t st);
/* the whole table summed up under the lock, no copy ("smartconn summary",
 * the root's periodic "[MR] sum" line) */
typedef struct {
	uint16_t n, st[3];		/* entries; per MR_NODE_* */
	uint16_t hop[7];		/* [0] unknown, [1..5] hop 1..5, [6] 6 and more */
	uint16_t rssi[5];		/* >= -50, -51..-60, -61..-70, -71..-80, < -80 */
	uint16_t fota[8];		/* per MR_FOTA_* */
	uint32_t fota_pct_sum;		/* of the receiving ones */
	uint16_t applied;		/* MR_FOTA_FL_APPLIED */
	uint16_t fw[MR_COL_FW_MAX + 2];	/* [0] not reported, [1..8], [9] other */
	uint16_t boots_min, boots_max, rebooted;	/* rebooted: boots > 1 */
	uint32_t boots_sum;
	uint16_t rst_por, rst_wdt, rst_sw, rst_other;	/* last reset cause */
	uint32_t up_min_s;
	uint16_t targets;		/* MR_FOTA_FL_TARGET */
	uint16_t updated;		/* fw == img */
	uint16_t heap_min_kb;		/* the lowest reported (0: none reported) */
} multi_role_col_sum_t;
/* img: the FOTA image's fw index (0: none) for "updated" */
void multi_role_col_summary(multi_role_col_sum_t *s, uint8_t img);
/* the entry of a board number (first match); false if none */
bool multi_role_col_find_board(uint16_t board, uint8_t mac[6]);

/* test build: an EVENT SCINFO / SIG / STAT from sa (the body, kind first):
 * one event to the sink, the table untouched */
void multi_role_col_diag(const uint8_t *sa, const uint8_t *body, uint16_t len);

/* the identity of struct multi_role_node.fw ("-" for 0, "?" for OTHER) */
const char *multi_role_col_fw_name(uint8_t idx);
/* the index of an identity, added if new (0 for "") */
uint8_t multi_role_col_fw_index(const char *id);

/* empty the table and zero its counters */
void multi_role_col_clear(void);

/* drop the entry of mac (the rest keep their order); false if none */
bool multi_role_col_remove(const uint8_t *mac);

/* ---- the console presentation (multi_role_collector_print.c) -------------------------- */

/* the default sink: one rate-limited line per report (multi_role_col_print_init()
 * arms it: a burst of 8, then one per 250 ms) */
void multi_role_col_print_event(const multi_role_col_event_t *ev);
void multi_role_col_print_init(void);
/* "smartconn log on|off" (WSIO_DIAG_CLI builds): the arrival lines (bad bodies are
 * still logged); on in any other build */
void multi_role_col_print_log_set(bool on);
bool multi_role_col_print_log_on(void);
/* "smartconn status [page]" on the root: the table, joined with the tree
 * service's, MR_COL_PAGE rows a page (page 0: all if it fits one page); the
 * page's report loss / uplink counters summed */
#define MR_COL_PAGE		50
void multi_role_col_print_table(int page);
/* "smartconn status csv": one line per node, "CSV," first (host logging) */
void multi_role_col_print_csv(void);
/* "smartconn summary" */
void multi_role_col_print_summary(void);
/* the root's periodic one-line summary for a PC logger ("[MR] sum ...") */
void multi_role_col_print_sum_line(void);

#endif /* __MULTI_ROLE_COLLECTOR_H__ */
