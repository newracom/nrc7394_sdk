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
 * sample_smart_conn WSIO build: what the application layer's files
 * share (multi_role_wsio_app.c transport and task, multi_role_report.c reporter,
 * multi_role_collector.c / multi_role_collector_print.c status collector, multi_role_wsio_cli.c console). Not for
 * other modules: multi_role_wsio_app.h is the application's interface.
 */

#ifndef __MULTI_ROLE_WSIO_APP_I_H__
#define __MULTI_ROLE_WSIO_APP_I_H__

#include "multi_role_wsio_app.h"
#include "api_wsio_tree.h"
#include "link_status.h"

#define TAG "[MR] "

/* largest application frame this build takes in (a LINKSTAT is <= 1 + 368,
 * + 2 B CTRL field + the uplink-counter and test build's fields, multi_role_report.c) */
#define MR_WSIO_RX_MAX		468

/* link status reports (relay / leaf): the period and the heartbeat are the
 * tree's settings (api_wsio_tree.h nrc_wsio_tree_cfg_t report_period_s,
 * heartbeat_s), read when the reports start (multi_role_report_init()) */
uint32_t multi_role_report_period_ms(void);
uint32_t multi_role_heartbeat_ms(void);
#define MR_WSIO_REPORT_PERIOD_MS	multi_role_report_period_ms()
#define MR_WSIO_HEARTBEAT_MS		multi_role_heartbeat_ms()
#define MR_WSIO_REPORT_JITTER_PCT	10
/*
 * the report mode a node boots in:
 *  - WSIO_REPORT_PERIODIC 1: periodic (MR_RMODE_PERIODIC) - a brief report
 *    every period, a full one on an attach or change; switched to poll by
 *    the root, a node that hears no GET with REPORT for
 *    MR_WSIO_POLL_FALLBACK_MS goes back to periodic (a host that stopped
 *    polling does not leave the tree silent);
 *  - WSIO_REPORT_PERIODIC 0 (default): poll - the node sends a full report
 *    on an attach, a change (parent, hop), a GET with REPORT (the root's
 *    poll, the refill) and its event (REBOOT), nothing periodic. A
 *    root that stops asking still hears it: one heartbeat report after
 *    MR_WSIO_HEARTBEAT_MS without a request or a report (0: none).
 *    The root's CTRL RMODE still switches it to periodic (until a reboot).
 */
#define WSIO_REPORT_PERIODIC		0
#define MR_WSIO_POLL_FALLBACK_MS	(5 * MR_WSIO_REPORT_PERIOD_MS)
/* the longest a live node goes without a report: the root's collector
 * (stale after 2.2 of it) and tree age follow it. 0: no bound - a poll
 * build without a heartbeat speaks only when asked (its fallback to
 * periodic is the periodic build's), so silence says nothing: no stale,
 * no left by age, no tree age */
#define MR_WSIO_REPORT_GAP_MS		(WSIO_REPORT_PERIODIC ? MR_WSIO_REPORT_PERIOD_MS : \
					 MR_WSIO_HEARTBEAT_MS)
/*
 * The report spread: the first report after an attach - or after the path
 * above came back while the link stayed (a relay or the root restarting) -
 * and the boot's EVENT REBOOT before it wait for this node's slot of the
 * tree service's report spread (nrc_wsio_tree_report_slot_ms()), counted
 * from the attach or the path to the root (hop -1 -> >= 0: after the attach
 * when a relay above got its own later, or back), whichever came last, so a
 * tree that attaches or gets its path together (a root's fast connect
 * restore, nodes rebooted at once, a power return) does not report in the
 * same second; the tree service's own report goes after the slot and its
 * grace, and this report, acked with its tag, spares it. The hop and the
 * root's first ACK are waited for after the slot (NRC_WSIO_TREE_APP_HOP_WAIT_MS at
 * most). Requested, refill and heartbeat reports do not wait.
 * ms (the tree's setting, nrc_wsio_tree_cfg_t report_spread_ms; 0: off,
 * this report at once as before), NVS MR_NVS_REPORT_SPREAD over it
 * ("smartconn rspread").
 */
#define MR_WSIO_REPORT_SPREAD_MAX_MS	60000
#define MR_NVS_REPORT_SPREAD		"sc_rspread"	/* u16, ms */
#define MR_NVS_RMODE			"sc_rmode"	/* u8, MR_RMODE_* (CTRL RCFG) */

/* the default "smartconn ping" size */
#define MR_WSIO_ECHO_LEN		16

/* status collector (root) */
#define MR_WSIO_STATUS_MAX	NRC_WSIO_TREE_MAX_NODES

/* test build: the root's "[MR] sum" line every this many ms (0 off;
 * "smartconn sumper <s>") */
#define MR_WSIO_SUM_PERIOD_MS	60000
extern uint32_t multi_role_wsio_sum_ms;

/* Bench console commands ("smartconn log"; the SDK's "wsio poll/qmode/dfail/stats/
 * send"): built with make WSIO_DIAG_CLI=1, default 0. */
#ifndef WSIO_DIAG_CLI
#define WSIO_DIAG_CLI		0
#endif

/* the role this node runs and its uplink (-1 on the root), set by multi_role_wsio_start() */
extern int multi_role_wsio_role;
extern int multi_role_wsio_sta_vif;

/* Counters of the transport (multi_role_wsio_app.c): frames taken in, per-frame TX
 * results, delivery-fails. Written by the RX task, the system task and the
 * mr_wsio task; read by the console. */
struct multi_role_wsio_stat {
	uint32_t rx_long, rx_qdrop, rx_type[7], rx_unknown, rx_not_root;
	volatile uint32_t tx_acked, tx_noack, tx_nostatus, dfail;
};
extern struct multi_role_wsio_stat multi_role_wsio_stat;
/* the per-send TX status callback that counts into it (system task); a
 * sender with its own callback calls it from there */
void multi_role_wsio_tx_count(int vif_id, const uint8_t *da, uint32_t cookie,
			      nrc_wsio_tx_status_t st, void *ctx);

/* ---- relay / leaf: reporter (multi_role_report.c), mr_wsio task ------------------- */

/* once, at the start: the tree service's report schedule and the payload
 * callback (the channel is set before, multi_role_wsio_start()) */
void multi_role_report_init(const uint8_t mac[6]);
/* every task tick (~1 s): the counters' NVS write (the
 * reports themselves: the tree service's tick, nrc_wsio_tree_app_tick()) */
void multi_role_report_tick(uint32_t now);
/* the application's event ids of the tree service (nrc_wsio_tree_report_event()) */
#define MR_TEV_FOTA		0
#define MR_TEV_SCINFO		1	/* the CTRL diagnostics' answers: MR_CTRL_OP_SCINFO + n */
#define MR_TEV_SIG		2
#define MR_TEV_STAT		3
#define MR_TEV_NBR		4	/* CTRL NBR's answer */
#define MR_TEV_CFG		5	/* CTRL CFG's answer */
/* "smartconn report": a full report at the next tick */
void multi_role_report_kick(void);
/* where a report goes now (the root, or the parent at hop 1); false: unknown */
bool multi_role_report_dest(uint8_t da[6]);
/* "smartconn status" on a relay / leaf */
void multi_role_report_print(void);
/* the root's broadcast report request: a full report after a random delay
 * (0 .. spread_ms, seeded from the MAC); returns the delay */
uint32_t multi_role_report_refill(uint32_t spread_ms);
/* the mr_wsio task (CTRL RMODE): the report mode, MR_RMODE_* (by: who asked,
 * for the log line); a poll mode's window starts now */
void multi_role_report_set_mode(uint8_t mode, const char *by);
uint8_t multi_role_report_mode(void);
/* the mr_wsio task (CTRL RCFG): the mode (MR_RMODE_*, MR_RCFG_QUERY none),
 * the period (s, 0 kept) and the neighbors reported (nbr_n,
 * MR_RCFG_NBR_KEEP kept) in force and saved; MR_RCFG_RES_*, what is in
 * force after it in *mode_out / *period_out / *nbr_out */
uint8_t multi_role_report_rcfg(uint8_t mode, uint16_t period_s, uint8_t nbr, const char *by,
			       uint8_t *mode_out, uint16_t *period_out, uint8_t *nbr_out);
/* ... a GET with REPORT came (any): the poll mode's window restarts */
void multi_role_report_polled(void);
/* the report spread (report_spread_ms): now and from the next boot
 * (false: the NVS write failed, the value applies anyway); this node's slot in it */
bool multi_role_report_spread_set(uint16_t ms);
uint16_t multi_role_report_spread(void);
uint32_t multi_role_report_slot_ms(void);

/* Uplink counters (relay / leaf), sent with every report (fields 24..27).
 * roam: the parent changed (NRC_WSIO_TREE_EVT_ROAM); reconnect: an attach
 * after this boot's first, to the same parent or another (a roam is one
 * too). _b this boot, _t over all boots: NVS "sc_roams" / "sc_recon" + this
 * boot's, written a minute after a change and at most once a minute (flash
 * wear); multi_role_link_cnt_flush() writes them now (before a reboot the
 * application makes). */
typedef struct {
	uint32_t roam_b, roam_t;
	uint32_t rc_b, rc_t;
} multi_role_link_cnt_t;
/* the node task (multi_role_wsio_uplink_event()) */
void multi_role_link_cnt_event(nrc_wsio_tree_event_t ev, const nrc_wsio_tree_evt_info_t *info);
void multi_role_link_cnt_get(multi_role_link_cnt_t *c);
/* this boot's uplink losses (NRC_WSIO_TREE_EVT_DETACHED; RAM only, CTRL
 * STAT): silent - no deauth / disassoc heard, the beacon monitor's; the
 * last one's 802.11 reason (0 none heard) and uptime (has_last) */
typedef struct {
	uint32_t loss, silent;
	uint16_t last_reason;
	bool has_last;
	uint32_t last_s;
} multi_role_link_loss_t;
void multi_role_link_loss_get(multi_role_link_loss_t *l);
/* any task; no-op on the root */
void multi_role_link_cnt_flush(void);

/* test build, the canopy_fota task: a FOTA event (MR_EVENT_FOTA_*, multi_role_wsio_app.h)
 * to the root at the next tick, retried until sent; one slot, a newer one
 * replaces one not sent yet */
void multi_role_report_fota_event(uint8_t kind, uint16_t session, uint8_t pct, uint8_t reason,
				  uint8_t st);

/* ---- CTRL (multi_role_ctrl.c) ------------------------------------------------------ */

/* The node's output: the NRC7394 EVK's green LED, GPIO 10 (the pin
 * sample_gpio and sample_aws_switch drive; SWD IO until the first SET sets
 * it up). DEFINE += -DMR_WSIO_CTRL_GPIO=<pin> in the application's .config
 * picks another, -1 none (the state is kept in software only). */
#ifndef MR_WSIO_CTRL_GPIO
#if defined(NRC7394)
#define MR_WSIO_CTRL_GPIO		10
#else
#define MR_WSIO_CTRL_GPIO		-1
#endif
#endif

/* The root's report request after a fast connect restore goes at its first
 * task tick with the tree service on (the service starts before the
 * application), at the latest this long after the start (service off) ... */
#define MR_WSIO_REFILL_DELAY_MS	2000
/* ... and once more, same seq, this much later (a broadcast has no ACK) */
#define MR_WSIO_REFILL_REPEAT_MS	1000
/* the nodes spread their answers (unicast, ~60 B each) over what the
 * request carries: the root sets MR_WSIO_REFILL_SPREAD_PER_STA_MS x its
 * SoftAP's stations, at least MR_WSIO_REFILL_SPREAD_MS (also a node's default
 * for a request without one), at most MR_WSIO_REFILL_SPREAD_MAX_MS
 * (200 stations: 10 s) */
#define MR_WSIO_REFILL_SPREAD_MS		3000
#define MR_WSIO_REFILL_SPREAD_PER_STA_MS	50
#define MR_WSIO_REFILL_SPREAD_MAX_MS	60000
/* a node takes a request once: the same seq from the same sender within
 * this is a copy (another path, the repeat); anything else is new, so a
 * root that rebooted is heard whatever seq it starts from */
#define MR_WSIO_REFILL_DEDUP_MS	10000

/* this boot's number (NVS "sc_boots" + 1, saved back; 0 without NVS); call
 * once per boot (multi_role_report.c) */
uint32_t multi_role_boot_count(void);
/* ... what it returned this boot (0 before it ran, or without NVS) */
uint32_t multi_role_boots(void);

/* the CTRL handler into the tree service (nrc_wsio_tree_set_ctrl_cb(): it
 * takes the CTRL bodies, nrc_wsio_tree_ctrl_input(), ACKs and copies) */
void multi_role_ctrl_init(void);
/* in the CTRL handler only (the mr_wsio task): the command came to every
 * node - group addressed or in a reliable broadcast -, whatever its flags
 * say. Such a command is never ACKed (multi_role_ctrl.c ctrl_handler()) */
bool multi_role_wsio_rx_broadcast(void);
/* node: a diagnostic's EVENT (MR_TEV_SCINFO .. STAT) into b, its length */
uint16_t multi_role_ctrl_diag_payload(uint8_t tev, uint8_t *b, uint16_t max);
/* node: CTRL NBR's EVENT (MR_TEV_NBR) into b, its length */
uint16_t multi_role_ctrl_nbr_payload(uint8_t *b, uint16_t max);
/* node: CTRL CFG's EVENT (MR_TEV_CFG) into b, its length */
uint16_t multi_role_ctrl_cfg_payload(uint8_t *b, uint16_t max);
/* node: the output's state for the report (0 off, 1 on) */
uint8_t multi_role_ctrl_state(void);
/* root: a job over n targets (op MR_CTRL_OP_SET / GET, arg the state);
 * console. 0, -1 busy, -2 no target or a bad body, -3 no memory */
int multi_role_ctrl_start(const uint8_t (*mac)[6], uint16_t n, uint8_t op, uint8_t arg);
/* ... a diagnostic one (MR_CTRL_OP_SCINFO / SIGMIN / STAT, ACKed): each
 * node answers with its EVENT within jitter_s */
int multi_role_ctrl_start_diag(const uint8_t (*mac)[6], uint16_t n, uint8_t op, uint8_t arg,
			       uint8_t jitter_s);
/* ... a CTRL CFG (MR_CTRL_OP_CFG): body its MR_CTRL_CFG_LEN header (byte 3
 * GET / SET, byte 5 the jitter) and items, at most
 * NRC_WSIO_TREE_CTRL_BODY_MAX; n 0 (mac NULL): the broadcast form (NOACK
 * set here), no job - 0 or -2 nothing sent */
int multi_role_ctrl_start_cfg(const uint8_t (*mac)[6], uint16_t n, uint8_t *body, uint16_t len);
bool multi_role_ctrl_busy(void);
/* root, at the start: the CTRL seq base, boots x 256 (a seq never repeats
 * across reboots until 256 boots; 0 boots: seeded from the uptime) */
void multi_role_ctrl_seed(uint32_t boots);
/* root, mr_wsio task: the broadcast report request (fast connect restore);
 * seq 0 sends a new one and returns its seq, else repeats that seq */
uint16_t multi_role_ctrl_refill(int stations, uint16_t seq);

#endif /* __MULTI_ROLE_WSIO_APP_I_H__ */
