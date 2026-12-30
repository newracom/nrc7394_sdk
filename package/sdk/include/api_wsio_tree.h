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

/**
 * WSIO tree service - the tree on the L2 transport (api_wsio.h, which this
 * header includes): sections 2 to 4 of the WSIO API (api_wsio.h names the
 * three headers). A module above the tree (an extension, e.g. Canopy) has
 * its own header, api_canopy.h.
 *
 * docs/wsio.md is the guide.
 */

#ifndef __NRC_API_WSIO_TREE_H__
#define __NRC_API_WSIO_TREE_H__

#include "api_wsio.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 2. Tree service
 * ========================================================================= */

/**
 * WSIO tree service: node registry and L2 diagnostics.
 *
 * Runs on top of the L2 transport (api_wsio.h; protocol NRC_WSIO_PROTO_TREE, 0x0001).
 *
 * An idle tree sends no tree frame at all. The root's table is kept by
 * events and by the traffic the tree carries anyway:
 *
 *   node -> root   TREE_REPORT  sta_mac, ap_mac, parent, rssi, hop, children,
 *                               AID path, uptime. Sent twice on an event,
 *                               since nothing acknowledges it:
 *                                 - at start;
 *                                 - once the uplink has moved and re-attached;
 *                                 - when the node's own AID path changes;
 *                                 - when the root named by the parent's Smart
 *                                   Connection IE changes;
 *                                 - when the service is turned on.
 *                               An event report goes out in the node's slot,
 *                                 (sta_mac low 24 bits % 64) * 50 ms
 *                               since one event (a root swap, a relay that
 *                               re-associated) reaches a whole subtree at
 *                               once; the first copy also waits a few
 *                               seconds for the node's path. Unicast to the
 *                               root the Smart Connection IE names,
 *                               broadcast without one.
 *   relay -> root  CHILD_LEFT   stations that left the relay's SoftAP
 *                               (deauth, disassoc, BSS max idle expiry), one
 *                               frame per burst (500 ms). The root drops each
 *                               entry still hanging under that relay; its
 *                               own SoftAP's departures it drops itself.
 *   table          entries      added by the node's own word only - its
 *                               report, its answer to a query, the tag of its
 *                               acked envelope: the table holds the nodes
 *                               heard from since the root's boot, less those
 *                               removed. The root prints a line as each one
 *                               comes in: "node <mac> in (hop, parent, rssi)".
 *   any frame      liveness     the root refreshes a node's last_seen from
 *                               ANY WSIO frame that node sends, or that a
 *                               hop-1 relay forwards up for it (its SA, and
 *                               the 802.11 transmitter), see
 *                               the RX observer. No keep-alive.
 *   age limit      expiry       an entry not seen for the age limit leaves
 *                               the table (nrc_wsio_tree_set_age(): by default
 *                               NRC_WSIO_TREE_AGE_FACTOR x the SoftAP idle
 *                               expiry the application declared, 0 = off).
 *                               A quiet node that is still there leaves too;
 *                               traffic from it, or a re-collect, brings it
 *                               back.
 *
 * Re-collect (explicit only: "wsio tree query"):
 *   root -> nodes  TREE_QUERY   broadcast; the answers are spread over
 *                               slot_ms/slots,
 *                                 (sta_mac low 24 bits % slots) * slot_ms.
 *                               Aggregated (default): every relay answers
 *                               once for itself and the stations of its
 *                               SoftAP (SUBTREE_REPORT, one frame up to
 *                               ~180 stations), leaves stay silent: a round
 *                               costs one answer per relay. A station list
 *                               (a relay's, or the root's own SoftAP's) adds
 *                               no entry and keeps none fresh - after a reset
 *                               it holds stations fast connect restored that
 *                               may never come back; it only renews the path
 *                               of an entry the node put under that relay.
 *                               the per-node query setting (debug):
 *                               every node answers for itself. A unicast
 *                               query is answered at once, by the node.
 *                               The query also carries the root's poll
 *                               period, which relays size their route
 *                               timeout from.
 *   periodic poll  off by default (NRC_WSIO_TREE_POLL_S = 0; nrc_wsio_tree_
 *                               set_poll(), "wsio poll <s>" with
 *                               WSIO_DIAG_CLI): with it off the relays' route
 *                               timeout is "never" - routes are learned from
 *                               traffic and dropped on a path change, and a
 *                               unicast with no route is dropped (flooded
 *                               only with a flood budget, 0 by default:
 *                               nrc_wsio_set_flood_budget()).
 *   restored AP -> subtree      a root or relay whose SoftAP came back from
 *                               fast connect has its stations but no
 *                               4-address routes to the nodes behind them:
 *                               two rounds 2 s apart in a 64 x 25 ms window
 *                               make every node below it send one frame up
 *                               (root: a per-node TREE_QUERY; relay:
 *                               ROUTE_REFRESH, answered to the relay). With
 *                               the service off there are none: those nodes
 *                               are unreachable until they send (or a flood
 *                               budget is set).
 *
 * Reading the table ("wsio tree", nrc_wsio_tree_get_nodes()) costs no frame.
 *
 * Service on/off (the console's "wsio svc", NVS "wsio_tree_en", default on):
 * off, there is no table and no report, query, route refresh or child-left;
 * forwarding, 4-address routing (the flood, with a budget), fast connect and Smart
 * Connection run as before, and the host may draw the topology itself from
 * the SA of the application frames. Echo, info, throughput and delivery-fail
 * work either way.
 *
 * Delivery-fail: a relay that cannot forward a unicast of another node's
 * application traffic to its next hop (no MAC ACK within the retry limit,
 * no route, no TX buffer) sends the origin one DELIVERY_FAIL (at most 4 a
 * second, one per origin/DA pair a second). Negative and event-only: there
 * is no positive end-to-end acknowledgement here.
 *
 * Nodes are known by their STA MAC, and the tree is drawn from the AID paths
 * Smart Connection advertises (pushed to the tree service): a node's parent
 * is the node whose path is its own minus the last element. Without Smart
 * Connection there is no path, and only the reported parent BSSID is shown.
 *
 * Diagnostics (any node answers, any node can ask; regardless of the
 * service setting):
 *   ECHO_REQ/REP   L2 ping (RTT, loss)
 *   INFO_REQ/REP   rssi / mcs / hop / path / parent / children / uptime / heap
 *   TPUT_*         L2 throughput: sender streams frames for a duration, receiver
 *                  reports frames/bytes/loss back to the sender.
 *
 * Root table: one 32 B entry per node (40 B of heap with the allocator's 8 B
 * header, ~10 kB for 254), allocated when the node first appears and never
 * freed (a removed entry is reused), at most NRC_WSIO_TREE_MAX_NODES; past
 * that, with an age limit (the tree's age setting, or AUTO with a
 * heartbeat) no entry seen within it is dropped - the new node is refused
 * and counted (nrc_wsio_tree_ctl_stats_t tbl_full_refused) -, and an entry
 * past it is taken over; with no age limit the entry heard from least
 * recently is taken over. An entry is the node's own word: a report or a
 * relay's aggregated answer is taken only from the node it is about (its SA
 * is the report's sta_mac; else dropped, rx_bad_sender). A silent tree
 * costs nothing.
 *
 * Persistence (SUPPORT_NVS_FLASH only): the service setting
 * ("wsio_tree_en"). Keys no firmware reads any more - the node-ID tree
 * format's (TREE_VER 2: wsio_node, wsio_tbl, wsio_lease, wsio_poll) and the
 * node runner's uplink record (wsio_uplink; fast connect restores the
 * parent) - are erased at start.
 */

#define NRC_WSIO_TREE_MAX_NODES     254      /* root table entries */
/* Longest AID path a report carries. A deeper node reports none and is listed
 * by its parent BSSID only. */
#define NRC_WSIO_TREE_PATH_MAX      8

/* Widest broadcast query window: 255 slots of 50 ms = 12.75 s. A query sizes
 * its window from the table instead (at least 8 slots), so a tree of a few nodes
 * answers inside a second. */
#define NRC_WSIO_TREE_QUERY_SLOT_MS 50
#define NRC_WSIO_TREE_QUERY_SLOTS   255

typedef struct {
	uint8_t  sta_mac[6];
	uint8_t  ap_mac[6];          /* zero if the node has no SoftAP */
	uint8_t  parent_bssid[6];
	int8_t   rssi;               /* to parent */
	int8_t   hop;                /* -1 unknown, 0 root */
	uint8_t  children;
	uint8_t  path_len;           /* 0: none (root, or not known) */
	uint8_t  path[NRC_WSIO_TREE_PATH_MAX];  /* AIDs, root's child first */
	uint32_t uptime_s;
	uint32_t age_ms;             /* root table only: time since last seen */
} nrc_wsio_tree_node_t;

typedef void (*nrc_wsio_tree_echo_cb_t)(const uint8_t *peer, uint16_t seq, uint32_t rtt_ms);

/**
 * Start the service.
 * @param is_root    root keeps the node table and queries; a node reports
 * @param sta_vif    uplink vif (-1 on the root)
 * @param ap_vif     SoftAP vif (-1 on a leaf)
 */
nrc_err_t nrc_wsio_tree_start(bool is_root, int sta_vif, int ap_vif);

/** The root as last pushed; false while not known. Not authenticated. */
bool nrc_wsio_tree_get_root(uint8_t root[6]);

/*
 * Events of the tree service, for the layers above it. A callback takes the
 * ones it knows and ignores the others. The uplink's (PARENT .. UPLINK_DEAD)
 * are a relay's or leaf's, raised by nrc_wsio_tree_node_tick() on its
 * caller's task; their details: nrc_wsio_tree_get_event_info() inside the
 * callback (a copy per dispatch, for that task only).
 */
typedef enum {
	NRC_WSIO_TREE_EVT_FORGET = 1,	/* "wsio forget": drop persisted state */
	NRC_WSIO_TREE_EVT_SERVICE = 2,	/* the service on/off changed (an AT event) */
	NRC_WSIO_TREE_EVT_PARENT = 3,	/* attached to bssid (attach), or its hop changed */
	NRC_WSIO_TREE_EVT_ROAM = 4,	/* the parent changed from old to bssid */
	NRC_WSIO_TREE_EVT_DETACHED = 5,	/* uplink lost, reason */
	/* the acked uplink found the root acking nothing of ours on bssid
	 * while associated: it does not know us any more; or Smart
	 * Connection's link probe found no protected round trip with the
	 * parent bssid while its beacons come (INCLUDE_SMART_CONN: the link
	 * probe ops nrc_wsio_tree_node_start() registers). The application
	 * drops the link (nrc_wifi_remove_fast_connect_sta(),
	 * nrc_wifi_disconnect()); Smart Connection joins again. */
	NRC_WSIO_TREE_EVT_UPLINK_DEAD = 6,
} nrc_wsio_tree_event_t;
typedef void (*nrc_wsio_tree_event_cb_t)(nrc_wsio_tree_event_t ev, void *user);
#define NRC_WSIO_TREE_EVENT_CBS	3
/** Add an event callback (at most NRC_WSIO_TREE_EVENT_CBS; registering the
 *  same callback again is a no-op). Called on the task raising the event. */
nrc_err_t nrc_wsio_tree_register_event_cb(nrc_wsio_tree_event_cb_t cb, void *user);

/* An uplink event's details (PARENT .. UPLINK_DEAD) */
typedef struct {
	bool attach;		/* PARENT: the uplink was down before */
	int8_t hop;		/* PARENT */
	uint16_t reason;	/* DETACHED: the parent's deauth/disassoc reason; 0 none heard */
	uint8_t bssid[6];	/* PARENT, ROAM, UPLINK_DEAD: the parent; DETACHED: the one lost */
	uint8_t old[6];		/* ROAM */
} nrc_wsio_tree_evt_info_t;
/** Inside an event callback of an uplink event: its details into out.
 *  false (out untouched) for any other event, or outside a callback. */
bool nrc_wsio_tree_get_event_info(nrc_wsio_tree_evt_info_t *out);

/** Root only: copy up to max nodes out of the table; returns the count.
 *  ap_mac and uptime_s are not kept in the table and come back zero. */
int nrc_wsio_tree_get_nodes(nrc_wsio_tree_node_t *out, int max);

/** Root only: as nrc_wsio_tree_get_nodes(), from the start-th entry of the
 *  table on: a reader with a small buffer takes the table in pieces
 *  (AT+WSIOTREE?, 16 at a time - a 200-node table in one piece is ~12 KB
 *  the heap may not have). An entry added or removed between two pieces
 *  may show twice or not at all in that read. */
int nrc_wsio_tree_get_nodes_from(int start, nrc_wsio_tree_node_t *out, int max);

/** Root only: entries in the table (what get_nodes would copy with no cap). */
int nrc_wsio_tree_node_count(void);

/** The uplink can carry a frame to the root: the root itself, or a node with
 *  its STA link up and its path to the root known - when there is a path
 *  source (Smart Connection); without one the STA link up alone. The acked
 *  uplink (nrc_wsio_send_acked()) holds its frames while this is false. */
bool nrc_wsio_tree_uplink_ready(void);

/*
 * Parent discovery modes: a node's own setting (the tree setting disc_mode,
 * nrc_wsio_tree_cfg_t; the SDK samples: NVS wsio_disc over it). Nothing of
 * it travels down the tree. A root has none: what its SoftAP does (probe
 * responses, auth control) is its application's (AT+WPRESP, AT+WAUTHCTRL;
 * the tree setting presp_always, SOFTAP_AUTH_CONTROL_TI_MIN/MAX). The modules that
 * act are the Wi-Fi spread settings (nrc_wifi_scan_set_spread()) and Smart
 * Connection's dynamic relay (smart_connection_set_dyn_policy()), which the
 * application sets from it.
 *   NONE (0) / PASSIVE: the spread off
 *   ACTIVE     the first join's scans active with the probe spread
 *              (SCAN_CONFIG_EXT.spread); a relay's SoftAP spreads its probe
 *              responses (nrc_wsio_tree_node_tick())
 *   ACTIVE_DYN ACTIVE with bp (a relay's beacon managed by Smart
 *              Connection: off without children, Rescue Probe)
 */
#define NRC_WSIO_TREE_DISC_NONE		0	/* a policy's 0 */
#define NRC_WSIO_TREE_DISC_PASSIVE	1
#define NRC_WSIO_TREE_DISC_ACTIVE	2
#define NRC_WSIO_TREE_DISC_ACTIVE_DYN	3

/*
 * Tree size N: the root's N = min(255, its live table entries + 1),
 * refreshed at a change of max(2, 10 %) or after 60 s, always advertised.
 * It reaches the nodes in the tree service's slot of
 * Smart Connection's beacon IE (internal/api_smart_conn_ie_ext.h SC_IE_SLOT_TREE,
 * nrc_wsio_tree_node_start() registers it; docs/wsio.md): every node takes what its parent
 * advertises, advertises the same and caches it in NVS "wsio_n", which
 * is what the getter returns before the first parent beacon. 0: not known.
 * A node's spread settings take it as their n.
 */

uint8_t nrc_wsio_tree_get_n(void);

/** How long a broadcast query with these parameters takes to answer; pass the
 *  same 0s you passed to the query. */
uint32_t nrc_wsio_tree_query_window_ms(uint16_t slot_ms, uint8_t slots);

/**
 * Root only: a query sent by the tree task instead of the
 * caller. A broadcast goes out as one unicast copy per 4-address station,
 * and each copy to a station that is gone runs to the retry limit (~110 ms):
 * a SoftAP full of absent relays held the sender for 22 s. For a handler
 * that must not block on that (an AT command). One request at a time,
 * shared with the console's "wsio tree/query/poll/info/tput/send".
 * @param done  called on the tree task with the query's result,
 *              after the slot is free; NULL for none
 * @return NRC_FAIL when not the root or a request is still being sent
 */
typedef void (*nrc_wsio_tree_query_sent_cb_t)(nrc_err_t rc);
nrc_err_t nrc_wsio_tree_query_post(const uint8_t *peer, uint16_t slot_ms, uint8_t slots,
				   nrc_wsio_tree_query_sent_cb_t done);

bool nrc_wsio_tree_is_enabled(void);

/*
 * Root table age limit: an entry not seen (no report or answer of its own,
 * no frame from or relayed for it) for this long leaves the
 * table. NRC_WSIO_TREE_AGE_AUTO (default): NRC_WSIO_TREE_AGE_FACTOR x the
 * SoftAP idle expiry declared by the application's SoftAP setting - the
 * time a silent child keeps its association - so a hop-1 node is gone at
 * about the time its SoftAP drops it; 0 there, or 0 here: off.
 */
#define NRC_WSIO_TREE_AGE_AUTO      0xFFFFFFFFu
void nrc_wsio_tree_set_age(uint32_t seconds);
/** The limit in force, s; 0 = off. */
uint32_t nrc_wsio_tree_get_age(void);
/**
 * The longest a live child stays silent, s (its report heartbeat when nobody
 * asks; 0 = not declared, the default): NRC_WSIO_TREE_AGE_AUTO is then at
 * least 2.1 x it, so a child is not aged out between two heartbeats (with an
 * idle expiry; none: off as before). On a node with the application's
 * reports (below): its heartbeat in poll mode.
 */
void nrc_wsio_tree_set_heartbeat(uint32_t seconds);

/**
 * Report spread, ms: a node's event report (its link up, its path - the
 * first, a new one, one back -, a new root) goes in its slot of a window
 * this wide, counted from the last of them - the NIC-specific half
 * of its STA MAC mod (ms / 50), x 50 ms: consecutive MACs 50 ms apart - plus
 * a grace (internal/api_wsio_tree_i.h REPORT_SPREAD_GRACE_MS), so that an
 * application frame sent in the slot with the acked uplink (it carries the
 * report's tag) spares it: a tree that attaches together reports spread,
 * once per node. 0: the window of before (64 x 50 ms, no grace). At most
 * 60000; from the next report armed. Default NRC_WSIO_TREE_REPORT_SPREAD_MS.
 */
#define NRC_WSIO_TREE_REPORT_SPREAD_MS	20000
#define NRC_WSIO_TREE_REPORT_SPREAD_MAX_MS	60000
void nrc_wsio_tree_set_report_spread_ms(uint16_t ms);
uint16_t nrc_wsio_tree_get_report_spread_ms(void);
/** This node's slot in the spread, ms from the event (0: the spread off):
 *  where an application that reports on an attach sends its first frame -
 *  counted from its attach or its path to the root, whichever came last. */
uint32_t nrc_wsio_tree_report_slot_ms(void);

/**
 * Delivery-fail: on (default), a relay that could not forward a unicast of
 * another node's sends the origin one frame; the origin hands it to cb
 * (MAC RX task, return quickly): relay = the reporting relay, dst = the
 * frame's DA, proto = its protocol number, reason = a forward-fail
 * code (NRC_WSIO_FWD_FAIL_*).
 */
typedef void (*nrc_wsio_tree_delivery_fail_cb_t)(const uint8_t *relay, const uint8_t *dst,
					    uint16_t proto, uint8_t reason);
void nrc_wsio_tree_set_delivery_fail_cb(nrc_wsio_tree_delivery_fail_cb_t cb);

/* --- the application's reports and commands -------------------------------- */
/*
 * The tree service carries an application's own reports and commands, so
 * that the application only builds payloads and acts on commands. The tree
 * service decides when a node reports - its attach (in its slot of the
 * report spread, after its path and the root's first ACK, at most
 * NRC_WSIO_TREE_APP_HOP_WAIT_MS past the slot), a change of parent or hop
 * (at most every NRC_WSIO_TREE_APP_CHANGE_GAP_MS), periodic or a heartbeat
 * (the report mode below), a request (nrc_wsio_tree_report_request(): now,
 * or spread), its boot (REBOOT, once, before the first report) and the
 * application's events (nrc_wsio_tree_report_event()) -, where to (the root
 * the parent's Smart Connection IE names, or the parent at hop 1 before
 * that), how (the acked uplink where the root acks: a newer report replaces
 * one not acked yet), and a command's ACK and its de-duplication; on the
 * root, a command job over many nodes with retries.
 *
 * The application channel (nrc_wsio_tree_set_app_channel()): the frames of
 * one protocol, [kind][body], the kind byte the application's own (one for
 * its reports, one for its events, one for its commands). A command body is
 * [op][seq BE16][arg][...]; its ACK [ack_op][seq BE16][the handler's ack
 * bytes]. The application receives every frame of its channel itself (its
 * RX callback) and hands a command body (after the kind byte) to
 * nrc_wsio_tree_ctrl_input() on its own task. The channel's layout is the
 * one the SDK samples have always sent (sample_smart_conn's nrc_udp_comm
 * types over WSIO): a root and its host read the same frames.
 *
 * One frame per attach: an application report goes as an acked envelope,
 * which carries this node's position (the tree service's tag); with the
 * merge on (nrc_wsio_tree_set_report_merge()) the tree service's own report
 * of that attach waits for it and is spared once it is acked - sent only
 * when it is not (a root without the acked uplink).
 *
 * Context: everything below runs on the task that calls
 * nrc_wsio_tree_app_tick() - the payload callback, the command handler, the
 * sends - except the getters and setters, which any task may call.
 */

/* the reasons the payload callback is asked for */
#define NRC_WSIO_TREE_PL_ATTACH		1	/* the first after an attach / the path back */
#define NRC_WSIO_TREE_PL_CHANGE		2	/* the parent or the hop moved */
#define NRC_WSIO_TREE_PL_PERIODIC	3	/* the period (a brief one) */
#define NRC_WSIO_TREE_PL_HEARTBEAT	4	/* poll mode, quiet for the heartbeat */
#define NRC_WSIO_TREE_PL_REQUEST	5	/* nrc_wsio_tree_report_request() */
#define NRC_WSIO_TREE_PL_REBOOT		6	/* once per boot, before the first report: an event */
#define NRC_WSIO_TREE_PL_EVENT		0x80	/* | id (0..NRC_WSIO_TREE_APP_EVENTS - 1): an event */

/* the most the payload callback may write */
#define NRC_WSIO_TREE_PAYLOAD_MAX	480
/* the most a command handler may add to its ACK */
#define NRC_WSIO_TREE_CTRL_ACK_MAX	16

typedef struct {
	uint16_t proto;		/* the channel's protocol (NRC_WSIO_PROTO_APP ...) */
	uint8_t kind_report;	/* the kind byte of a report */
	uint8_t kind_event;	/* ... of an event (REBOOT, nrc_wsio_tree_report_event()) */
	uint8_t kind_ctrl;	/* ... of a command and its ACK */
	uint8_t ctrl_ack_op;	/* the op of an ACK */
	nrc_wsio_tx_status_cb_t tx_cb;	/* every send's per-hop status (NULL: none) */
	const char *log_tag;	/* the log lines of these; NULL: the node's */
} nrc_wsio_tree_app_chan_t;
/** The channel (copied). Before the payload callback, the command handler
 *  and the tick. NRC_FAIL: no memory, a bad argument. */
nrc_err_t nrc_wsio_tree_set_app_channel(const nrc_wsio_tree_app_chan_t *chan);

/*
 * A payload: the report or event body (the kind byte is the tree service's)
 * into buf, at most max bytes; its length, 0: none (nothing sent - a send
 * error for a report, the event dropped). reason NRC_WSIO_TREE_PL_*.
 */
typedef uint16_t (*nrc_wsio_tree_payload_cb_t)(uint8_t *buf, uint16_t max, uint8_t reason);
void nrc_wsio_tree_set_payload_cb(nrc_wsio_tree_payload_cb_t cb);

/*
 * A command (a node), or an ACK (the root: op is ctrl_ack_op, ack NULL,
 * before a job takes it). body is the whole command body (body[0] op,
 * body[1..2] seq, body[3] arg, ...), len its length. A node's handler adds up
 * to NRC_WSIO_TREE_CTRL_ACK_MAX bytes to its ACK at ack (*ack_len 0 in) and
 * returns true to have it sent - [ack_op][seq][ack bytes] to sa -, false for
 * none (a broadcast's "no ACK"). A copy is not handed up again
 * (NRC_WSIO_TREE_CTRL_DEDUP_MS): its ACK goes again as it went.
 */
typedef bool (*nrc_wsio_tree_ctrl_cb_t)(const uint8_t *sa, uint8_t op, uint16_t seq,
					const uint8_t *body, uint16_t len, uint8_t *ack,
					uint16_t *ack_len);
void nrc_wsio_tree_set_ctrl_cb(nrc_wsio_tree_ctrl_cb_t cb);
/** A command body from the channel (after its kind byte), from sa. Call it
 *  from the task that runs nrc_wsio_tree_app_tick(), never from the RX
 *  callback (the MAC RX task): it runs the command handler and sends the
 *  ACK, and its state is that task's. The RX callback copies the frame
 *  and passes it to that task (sample_wsio_tree: a queue to its mr_wsio
 *  task). On a node
 *  only a command from the tree's root is taken (the root its parent's Smart
 *  Connection IE names, else the last one named in this boot, else the parent
 *  at hop 1; with no path source ever run, or with the link up for the
 *  grace (twice the beacon loss window, 30..300 s) while the parent's IE
 *  names no root, any sender): another sender's,
 *  and any while the node knows no root yet, is dropped without an ACK and
 *  not remembered as a copy (the root's job tries again), counted in
 *  "wsio stats" (ctrl not from the root) and logged at most once a second
 *  with why. The root takes its nodes' ACKs. */
void nrc_wsio_tree_ctrl_input(const uint8_t *sa, const uint8_t *body, uint16_t len);

/**
 * The reports' and commands' clock: from the application's task, again at
 * the latest after the ms it returns (<= 1000) and after every
 * nrc_wsio_tree_ctrl_input(). A no-op before nrc_wsio_tree_start().
 */
uint32_t nrc_wsio_tree_app_tick(void);

/*
 * The report mode. PERIODIC: a brief report every period_ms +/- jitter_pct,
 * a full one on an attach or a change. POLL: a full report on an attach, a
 * change, a request and an event only - and one heartbeat
 * (nrc_wsio_tree_set_heartbeat()) after that long without a request or a
 * report (0: none); poll_fallback_ms (0: none) without a request back to
 * PERIODIC (a host that stopped polling does not leave the tree silent).
 * Default POLL, period 60 s +/- 10 %, no fallback, no heartbeat.
 */
#define NRC_WSIO_TREE_RMODE_POLL	0
#define NRC_WSIO_TREE_RMODE_PERIODIC	1
void nrc_wsio_tree_set_report_period(uint32_t period_ms, uint8_t jitter_pct,
				     uint32_t poll_fallback_ms);
/** The mode now (its window starts now; PERIODIC: the next report anywhere
 *  in a period). */
void nrc_wsio_tree_set_report_mode(uint8_t mode);
uint8_t nrc_wsio_tree_get_report_mode(void);
/** A request came (the root's poll): the poll mode's window starts over. */
void nrc_wsio_tree_report_polled(void);
/** A full report (NRC_WSIO_TREE_PL_REQUEST): spread_ms 0 at the next tick,
 *  else after U(0, spread_ms) (a broadcast request: the tree does not answer
 *  at once). Returns the delay. */
uint32_t nrc_wsio_tree_report_request(uint32_t spread_ms);
/** The application's event id (0..NRC_WSIO_TREE_APP_EVENTS - 1) after
 *  delay_ms: the payload callback builds it then (NRC_WSIO_TREE_PL_EVENT |
 *  id); a send that fails is tried again every 2 s, tries in all (0: until
 *  sent). One per id: a newer one replaces one not sent yet. */
nrc_err_t nrc_wsio_tree_report_event(uint8_t id, uint32_t delay_ms, uint8_t tries);
/** The tree service's own report of an attach waits for the application's
 *  (see above). Default off. */
void nrc_wsio_tree_set_report_merge(bool on);
/** The application reports on request only (NRC_WSIO_TREE_PL_REQUEST, and
 *  NRC_WSIO_TREE_PL_PERIODIC in the periodic mode): an attach, a change and
 *  the heartbeat are the tree service's own report, the root's table their
 *  end - no payload asked for them; the boot's event (if the payload
 *  callback builds one: 0 B is none) still goes in the attach's slot (the
 *  first state below follows it). The merge does not apply. Default off. */
void nrc_wsio_tree_set_report_on_request(bool on);
/** Where a report goes now; false: not known. */
bool nrc_wsio_tree_report_dest(uint8_t da[6]);

/* the first report on this uplink */
#define NRC_WSIO_TREE_FIRST_OUT		1	/* sent (or no payload callback) */
#define NRC_WSIO_TREE_FIRST_SLOT	2	/* held for its slot */
#define NRC_WSIO_TREE_FIRST_PENDING	0
#define NRC_WSIO_TREE_FIRST_NO_DEST	(-1)	/* no root to report to */
#define NRC_WSIO_TREE_FIRST_SEND_ERR	(-2)	/* its send failed, the retry waits */
int nrc_wsio_tree_report_first_state(void);

typedef struct {
	uint32_t sent, full, brief, err, no_dest;
	uint32_t polled;		/* requests taken (nrc_wsio_tree_report_polled()) */
	uint32_t last_ago_ms;		/* since the last report (valid with sent_any) */
	int32_t next_in_ms;		/* to the next periodic one */
	int32_t heartbeat_in_ms;	/* to the heartbeat (poll mode with one) */
	uint32_t polled_ago_ms;		/* since the last request (or the mode switch) */
	uint8_t mode;			/* NRC_WSIO_TREE_RMODE_* */
	bool sent_any;			/* a report since the attach */
	bool reboot_sent;
} nrc_wsio_tree_report_stats_t;
void nrc_wsio_tree_get_report_stats(nrc_wsio_tree_report_stats_t *st);

/*
 * Root: a command job - body (at least 4 B: op, two bytes the job's seq goes
 * into, arg, ...) unicast to n targets, NRC_WSIO_TREE_CTRL_GAP_MS apart,
 * at most NRC_WSIO_TREE_CTRL_SLOTS in flight; a target is done on its ACK,
 * or after NRC_WSIO_TREE_CTRL_TRIES tries with no ACK within
 * NRC_WSIO_TREE_CTRL_ACK_MS per hop of the target each (its hop in the
 * root's table; 1 when not known, at most 4): DFAIL when the last try was reported
 * lost (no MAC ACK at the first hop, a relay's delivery-fail, the send
 * failed), else NOACK. Every try carries the job's seq: an ACK of any try
 * counts; a lost try is tried again at once, and a lost last try still
 * waits its time out when a try before it was not reported lost (the
 * node may have taken that one). result: per target (ack: the ACK's bytes after its
 * seq), done: the summary. One job at a time. 0, -1 busy, -2 no target or
 * a bad body (NULL, len < 4 or > NRC_WSIO_TREE_CTRL_BODY_MAX), -3 no memory.
 */
#define NRC_WSIO_TREE_CTRL_SLOTS	8
#define NRC_WSIO_TREE_CTRL_GAP_MS	50
#define NRC_WSIO_TREE_CTRL_ACK_MS	2000
#define NRC_WSIO_TREE_CTRL_TRIES	2
#define NRC_WSIO_TREE_CTRL_BODY_MAX	16
#define NRC_WSIO_TREE_CTRL_RES_ACK	0
#define NRC_WSIO_TREE_CTRL_RES_NOACK	1
#define NRC_WSIO_TREE_CTRL_RES_DFAIL	2
typedef void (*nrc_wsio_tree_ctrl_result_cb_t)(const uint8_t *mac, uint8_t op, uint8_t arg,
					       uint8_t res, const uint8_t *ack, uint16_t ack_len,
					       uint16_t seq, uint8_t tries, uint32_t ms);
typedef void (*nrc_wsio_tree_ctrl_done_cb_t)(uint8_t op, uint8_t arg, uint16_t n, uint16_t ack,
					     uint16_t noack, uint16_t dfail, uint32_t ms);
int nrc_wsio_tree_ctrl_job(const uint8_t (*mac)[6], uint16_t n, const uint8_t *body,
			   uint16_t len, nrc_wsio_tree_ctrl_result_cb_t result,
			   nrc_wsio_tree_ctrl_done_cb_t done);
bool nrc_wsio_tree_ctrl_busy(void);
/** Root: body broadcast on the SoftAP (each relay sends it on). seq 0: a new
 *  seq, else that one (a repeat); the seq is written into body[1..2].
 *  Returns the seq, also when the send failed (only logged); 0, nothing
 *  sent: a bad body (as the job's), before nrc_wsio_tree_start(), no SoftAP
 *  vif or no heap. */
uint16_t nrc_wsio_tree_ctrl_broadcast(uint8_t *body, uint16_t len, uint16_t seq);
/** Root: the seqs of this boot from base (a node keys its copies on (sender,
 *  seq): a rebooted root must not reuse the last boot's). */
void nrc_wsio_tree_ctrl_seed(uint16_t base);



/* --- diagnostics ---------------------------------------------------------- */

/* As the plain echo, plus done: called on the tree task once the last
 * reply arrived or its wait (one interval, at least 1 s) ran out. Quiet: no
 * summary line (a service's echo - a link probe - has its
 * result in done; the statistics count it either way). */
typedef void (*nrc_wsio_tree_echo_done_cb_t)(const uint8_t *peer, int sent, int rcvd,
					uint32_t rtt_avg_ms, uint32_t rtt_max_ms);
/* As the extended echo, with NRC_WSIO_TREE_ECHO_F_*: _LOG prints the
 * summary (an echo a console or an AT command started). */
#define NRC_WSIO_TREE_ECHO_F_LOG	0x01
nrc_err_t nrc_wsio_tree_echo_opt(const uint8_t *peer, int count, uint16_t len,
				 uint32_t interval_ms, nrc_wsio_tree_echo_cb_t cb,
				 nrc_wsio_tree_echo_done_cb_t done, uint8_t flags);

/* --- node identity (api_wsio_tree_nid.c) ----------------------------------
 *
 * The node info exchange above, extended: the request may ask for the
 * node's identity (its firmware id, boot count, this boot's reset cause) -
 * what a root's host monitors every node by, whatever the node's
 * application. Every WSIO build answers it. No new frame type, no new RAM on
 * the root beyond one pointer: an older node answers the plain info (ext
 * false below), an older root's plain request gets the plain answer.
 *
 * The identity also carries an extension's bytes the tree does not read
 * (the x* fields below): the result of an op the request carried, a state,
 * and a tail after the firmware id. The extension that sent them decodes
 * them (e.g. Canopy - its control's result, its FOTA state, its
 * capabilities: its header's decoder); a node without one sends them 0 and
 * an op refused.
 *
 * A node application registers its identity once (the string must stay
 * valid, a constant); without it the SDK's build id goes out and the boot
 * count is 0.
 */
#define NRC_WSIO_TREE_NODE_FW_MAX	32	/* the firmware id string with its NUL */
/* an extension's bytes in it (nrc_wsio_tree_node_info_t below) */
#define NRC_WSIO_TREE_NI_XSTATE_LEN	6
#define NRC_WSIO_TREE_NI_XTAIL_LEN	8
#define NRC_WSIO_TREE_NI_XRES_NONE	0xff	/* xres: no op in the request */
#define NRC_WSIO_TREE_NI_XRES_REFUSED	1	/* xres: the op refused (no extension took it) */
void nrc_wsio_tree_set_identity(const char *fw_id, uint32_t boots);

/*
 * The neighbor block: the strongest parents a node heard in Smart
 * Connection's last listen (its snapshot, strongest RSSI first), at most n
 * of them (nrc_wsio_tree_cfg_t nbr_n), for a host to draw a node's
 * alternatives. One layout wherever it goes - a node's info answer
 * (nrc_wsio_tree_info_ex()), and an application's own reports
 * (sample_wsio_tree: its LINKSTAT, its NBR event):
 *   byte 0    n (bits 0-3) | NRC_WSIO_TREE_NBR_F_SCORE
 *   n entries: hf (NRC_WSIO_TREE_NBR_HF_*, the advertised hop in bits 0-5:
 *             NRC_WSIO_TREE_NBR_HOP_NONE none), RSSI (i8, dBm, as heard), the
 *             BSSID - 3 bytes with NRC_WSIO_TREE_NBR_HF_SHORT (its first 3 the
 *             reporting node's STA MAC's, byte 0 ^ 0x02 with
 *             NRC_WSIO_TREE_NBR_HF_LA: a relay SoftAP of the same make), else 6 -,
 *             then with NRC_WSIO_TREE_NBR_F_SCORE the path score (i16,
 *             big-endian, smart_connection_path_score(); -32768 none)
 */
#define NRC_WSIO_TREE_NBR_MAX		5
#define NRC_WSIO_TREE_NBR_F_SCORE	0x80
#define NRC_WSIO_TREE_NBR_N_MASK	0x0f
#define NRC_WSIO_TREE_NBR_HF_SHORT	0x80
#define NRC_WSIO_TREE_NBR_HF_LA		0x40
#define NRC_WSIO_TREE_NBR_HOP_NONE	0x3f
#define NRC_WSIO_TREE_NBR_SCORE_NONE	(-32768)
#define NRC_WSIO_TREE_NBR_BLOCK_MAX	(1 + NRC_WSIO_TREE_NBR_MAX * (2 + 6 + 2))
/** The block into b (at most max bytes; entries that do not fit are left
 *  out), own the reporting node's STA MAC, at most n entries (capped at
 *  NRC_WSIO_TREE_NBR_MAX), score: with the path scores. Its length; 0: b NULL,
 *  n 0 or max under 1. */
uint16_t nrc_wsio_tree_nbr_block(uint8_t *b, uint16_t max, const uint8_t own[6], uint8_t n,
				 bool score);
/** nbr_n in force (nrc_wsio_tree_cfg_t). */
uint8_t nrc_wsio_tree_nbr_n(void);

typedef struct {
	nrc_wsio_tree_node_t node;
	uint32_t free_heap;
	uint8_t  tx_mcs;		/* 0xff: none */
	bool     is_root;
	/* the identity block (false: an older node, the rest 0) */
	bool     ext;
	uint8_t  boot_reason;		/* the PMC boot reason bits (drv_get_boot_reason()) */
	uint32_t boots;
	char     fw[NRC_WSIO_TREE_NODE_FW_MAX];
	/* an extension's bytes, as the node sent them (the tree reads none):
	 * the op the request carried (0 none) and its result
	 * (NRC_WSIO_TREE_NI_XRES_NONE: no op; NRC_WSIO_TREE_NI_XRES_REFUSED:
	 * refused - what a node without an extension answers; the other values
	 * the extension's), the state, and the tail after the
	 * firmware id - xtail_len of it came (0: a node older than it) */
	uint8_t  xop;
	uint8_t  xres;
	uint8_t  xstate[NRC_WSIO_TREE_NI_XSTATE_LEN];
	uint8_t  xtail_len;
	uint8_t  xtail[NRC_WSIO_TREE_NI_XTAIL_LEN];
	/* the node's neighbors (nrc_wsio_tree_nbr_block()), nbr_len 0: none (an
	 * older node, none heard, nbr_n 0, or a request without them) */
	uint8_t  nbr_len;
	uint8_t  nbr[NRC_WSIO_TREE_NBR_BLOCK_MAX];
} nrc_wsio_tree_node_info_t;
typedef void (*nrc_wsio_tree_info2_cb_t)(const uint8_t *peer, const nrc_wsio_tree_node_info_t *info);

/** Ask peer for its info with the identity and its neighbors; the answer
 *  via cb (NULL: the log line only). One answer callback at a time (the
 *  latest request's). */
nrc_err_t nrc_wsio_tree_info_ex(const uint8_t *peer, nrc_wsio_tree_info2_cb_t cb);

/* --- relay down-forward slots --------------------------------------------- */
/*
 * A relay re-sends a group frame from its parent at once, so when every relay
 * of a tree re-sends a paced broadcast stream (a FOTA pass) the copies collide
 * with each other and with the root's next frame. With a slot set, a relay
 * holds the group frames of one protocol (the slot's protocol setting) on
 * their way down for (k_self - k_parent) x slot_ms and then re-sends them:
 * relay k transmits k slots after the root (k 0), whatever its depth. The slots
 * are handed out by whoever knows the tree (the root's host); the relays know
 * nothing of each other. Unicast, other protocols and every frame while no slot
 * is set are forwarded at once, as without this. At most 4 frames wait (heap, a
 * copy each); a 5th sends the oldest at once. The slot ends by itself after its
 * TTL. The tree task re-sends; while set the slot holds the transport's
 * down-forward hook.
 *
 * A relay SoftAP sends a group frame as one unicast copy per 4-address station
 * (nrc_wifi_set_4address_bcmc_as_uni(), on by default), so its re-send lasts
 * about one frame per child. With NRC_WSIO_TREE_FSLOT_F_GROUP the frames the
 * slot re-sends go as group frames (NRC_WSIO_TXF_GROUP: the driver's 3-address
 * + 4-address pair, no ACK), whatever the number of children. Per frame:
 * bcmc_as_uni is not touched, every other group frame of the SoftAP (ARP, CTRL
 * broadcasts, tree queries) and the driver's loop handling of group frames stay
 * as they are.
 *
 * A slot may set the SoftAP's group MCS too (nrc_wsio_tree_fslot_set_ex()
 * group_mcs; nrc_wifi_set_bcmc_mcs(), modem-global: every group data frame
 * of the SoftAP, not only the slot's) while it is set; when the slot ends
 * (cleared, its TTL, a set without one) the MCS it found is put back. With
 * MCS 0..7 a group frame goes at the operating bandwidth, MCS 10 at 1 MHz
 * (a frame too long for MCS 10 goes at the lowest MCS of the narrowest
 * bandwidth it fits - lmac_queue_manager_11ah.c).
 *
 * A GROUP slot keeps the SoftAP's DTIM buffering of group frames off
 * (nrc_wifi_set_bcmc_buffering(), modem-global) while it is set and puts
 * back what it found when it ends. A tree SoftAP starts with it off
 * (nrc_wsio_tree_start()); the slot holds it off against a change since.
 */

#define NRC_WSIO_TREE_FSLOT_F_GROUP	0x01	/* the re-sent frames as group frames */
/*
 * LEVEL: not a relay slot but a level-slot session ("level slots" below):
 * k_self, k_parent, n and the protocol are not used (any value); slot_ms is
 * W (1..NRC_WSIO_TREE_LSLOT_W_MAX_MS); for the TTL the reliable broadcast is
 * on with the level-slot policy and the fan-out (GROUP too: every forward
 * one group frame, fan-out 0), the group MCS and the DTIM buffering held
 * off as a GROUP slot does. Its end - clear, TTL, a relay slot set - puts
 * the reliable broadcast back to its resting state (NRC_WSIO_TREE_RBC_DEFAULT:
 * on, W 50 ms, fan-out 3; 0: off). A node, leaf or relay, needs the switch
 * on to take the frames.
 */
#define NRC_WSIO_TREE_FSLOT_F_LEVEL	0x02
#define NRC_WSIO_TREE_FSLOT_MCS_NONE	(-1)	/* the slot leaves the group MCS alone */

enum {
	NRC_WSIO_TREE_FSLOT_OK = 0,		/* set, or cleared */
	NRC_WSIO_TREE_FSLOT_RANGE = 1,	/* 1 <= k_self <= n, k_parent < k_self,
					 * 1..2000 ms, TTL <= 86400 s, group
					 * MCS none, 0..7 or 10: nothing
					 * changed */
	NRC_WSIO_TREE_FSLOT_NOMEM = 2,
	NRC_WSIO_TREE_FSLOT_NOPROTO = 3,	/* no protocol registered */
};

typedef struct {
	bool active;
	uint16_t proto;
	uint8_t k_self, k_parent, n;
	uint16_t slot_ms;
	uint8_t flags;			/* NRC_WSIO_TREE_FSLOT_F_* in force */
	int8_t group_mcs;		/* the group MCS it set, NRC_WSIO_TREE_FSLOT_MCS_NONE */
	bool bcbuf;			/* the SoftAP's DTIM buffering of group frames, now */
	bool bcbuf_held;		/* ... held off by the slot (GROUP) */
	uint32_t delay_ms;		/* (k_self - k_parent) x slot_ms */
	uint32_t left_s;		/* until the TTL ends it */
	uint8_t queued, max_q;
	uint32_t deferred;		/* frames held */
	uint32_t sent;			/* ... re-sent when due */
	uint32_t overflow_now;		/* ... re-sent early: the queue was full */
	uint32_t nomem_now;		/* not held, no heap: sent at once */
	uint32_t flushed;		/* ... re-sent early: the slot ended */
	uint32_t expired;		/* slots the TTL ended */
	uint32_t late_max_ms;		/* re-sent when due: the most behind its due time */
	uint32_t late_avg_ms;		/* ... on average */
	uint32_t late_cnt;		/* ... over this many (sent) */
	uint32_t dwell_max_ms;		/* the longest a frame was held, any way out */
} nrc_wsio_tree_fslot_info_t;

/** The relay slot set that also sets the SoftAP's group MCS while the
 *  slot is set: group_mcs 0..7 or 10, NRC_WSIO_TREE_FSLOT_MCS_NONE none (one
 *  a set before made is undone). */
int nrc_wsio_tree_fslot_set_ex(uint8_t k_self, uint8_t k_parent, uint8_t n, uint16_t slot_ms,
			       uint32_t ttl_s, uint8_t flags, int8_t group_mcs);

/** The slot and its counters ("wsio fslot"). */
void nrc_wsio_tree_fslot_get(nrc_wsio_tree_fslot_info_t *out);

/* --- level slots: the reliable broadcast's forward policy ------------------ */
/*
 * Slots by hop level instead of by relay (api_wsio.h "Reliable broadcast"):
 * the sender (the root) sends a frame at T; the relays at hop 1 forward it
 * in [T, T + W), those at hop 2 in [T + W, T + 2W), ... - a random point of
 * their level's window, so that relays of one level that cannot hear each
 * other rarely collide, and a level never sends over the one before. A relay
 * knows its hop (the tree's) and how far the frame is behind its sender (the
 * envelope's age plus NRC_WSIO_TREE_LSLOT_AIR_MS a hop for the air and the
 * queues the age does not count); a frame past its level's window goes at
 * once (late). The sender paces a stream at (depth + 1) x W a frame.
 *
 * On: the reliable broadcast switch on, this policy
 * as the forward-delay hook and the fan-out (fanout:
 * NRC_WSIO_TREE_LSLOT_FANOUT_DEFAULT: a relay with at most 3 stations sends
 * unicast copies, more one group frame). Off: all three off - the node takes
 * no envelope. Any task but the MAC RX task. Plain frames (every protocol
 * but NRC_WSIO_PROTO_RBC) are forwarded as before either way, a relay slot
 * (k-mode FSLOT) included.
 *
 * The resting state: the tree settings rbc / lslot_w_ms / lslot_fanout
 * (section 4, nrc_wsio_tree_cfg_t; AT+WSIOCFG, "wsio cfg"), by default
 * NRC_WSIO_TREE_RBC_DEFAULT 1: on, W 50 ms, fan-out 3, from the tree's start
 * (nrc_wsio_tree_start()); 0: off (the builds before). A level-slot session (CTRL FSLOT
 * NRC_WSIO_TREE_FSLOT_F_LEVEL: W the slot's
 * slot_ms, for its TTL) sets its own W / fan-out; its end - FSLOT 0, the
 * TTL, a relay slot set - goes back to the resting state, not off.
 */

#define NRC_WSIO_TREE_LSLOT_W_MAX_MS		500

typedef struct {
	bool on;
	uint16_t w_ms;
	int8_t fanout;
	int8_t hop;			/* this node's, now (-1 none) */
	uint32_t asked;			/* forwards the policy timed */
	uint32_t delayed;		/* ... held to their level's window */
	uint32_t in_window;		/* ... in their window already: at once */
	uint32_t late;			/* ... past it: at once */
	uint32_t nohop;			/* ... no hop known: at once */
	uint32_t late_max_ms;		/* the most a late one was past its window */
} nrc_wsio_tree_lslot_info_t;

void nrc_wsio_tree_lslot_get(nrc_wsio_tree_lslot_info_t *out);

/* =========================================================================
 * 3. Tree service, a node's part
 * ========================================================================= */

/**
 * What the tree service needs of a node's application around its own start
 * (INCLUDE_WSIO builds). The application runs the
 * node - its role, its Wi-Fi, the joins, the SoftAPs, the tree service
 * (nrc_wsio_tree_start()) and Smart Connection (start_smart_connection());
 * the SDK samples' sequence is sample_wsio_tree/wsio/wsio_node.c - and
 * these give it the tree's part:
 *
 * nrc_wsio_tree_node_start() before anything else of the tree (a root's
 * too): nrc_wsio_init(), the tree's OUI (WSIO frames, the tries IE of the
 * probe spread, Smart Connection's IE) and the tree service's slots of Smart
 * Connection's IE, the tree timing (beacon interval, relay stretch). Then the
 * derived values: nrc_wsio_tree_bmt_beacons() (the uplink's beacon-loss
 * count), nrc_wsio_tree_relay_bi_offset() (a relay SoftAP's stretch),
 * nrc_wsio_tree_sc_param() (Smart Connection's tree parameters),
 * nrc_wsio_tree_root_age() (a root). From the application's loop,
 * nrc_wsio_tree_node_tick(): the tree's N into the spread settings, a relay
 * SoftAP's probe responses after them, and the uplink's events to the event
 * callbacks (nrc_wsio_tree_register_event_cb(), NRC_WSIO_TREE_EVT_PARENT ..
 * UPLINK_DEAD). Nothing here joins, scans or disconnects: the application
 * acts on the events, Smart Connection keeps the uplink once it runs.
 *
 * A build with the tree service always has Smart Connection
 * (CONFIG_SMART_CONN=2, sdk/api/module.mk): nrc_wsio_tree_node_start()
 * always registers the IE slots and nrc_wsio_tree_sc_param() always fills
 * its argument.
 */

#define NRC_WSIO_TREE_NODE_TAG_DEFAULT	"[WSIO-APP] "
/* Maximum hop a candidate parent may advertise (smart_connection_set_hop_max()).
 * The Smart Connection default caps the tree shallower than a WSIO tree. */
#define NRC_WSIO_TREE_HOP_MAX		4

/*
 * The node's tree settings (nrc_wsio_tree_node_start(), copied). Every node
 * of a tree has to agree on bcn_interval, bi_ofs_max_tu and oui: the waits a
 * node sizes are derived from them.
 */
typedef struct {
	/* the uplink STA vif (-1: none, the root) and the SoftAP vif (-1:
	 * none, a leaf) the node runs */
	int sta_vif;
	int ap_vif;
	/* Tree timing. bcn_interval: the beacon interval of every SoftAP of
	 * the tree, TU (15..65535, below 15: 100); a relay SoftAP beacons at
	 * bcn_interval + an offset drawn once from its STA MAC in
	 * [bi_ofs_min_tu, bi_ofs_max_tu] (max 0: no stretch; kept below
	 * bcn_interval; nrc_wsio_tree_relay_bi_offset()). */
	uint16_t bcn_interval;
	uint16_t bi_ofs_min_tu;
	uint16_t bi_ofs_max_tu;
	/* the uplink's beacon-loss detection lasts at least this long, ms
	 * (below 3000: 3 s; the count is still at least 4 of the parent's
	 * longest beacon periods and at least 6 beacons;
	 * nrc_wsio_tree_bmt_beacons()); 0: the detection off (the tree setting
	 * beacon_loss_min_ms - pass it on, the SDK samples do) */
	uint32_t bmt_min_ms;
	/* The tree's OUI: every WSIO frame's and the
	 * Smart Connection vendor IE's, the same on every node (a node of
	 * another OUI is neither heard nor found as a parent); 00:00:00:
	 * NRC_WSIO_OUI_DEFAULT. */
	uint8_t oui[NRC_WSIO_OUI_LEN];
	const char *log_tag;		/* the node's log lines; NULL: NRC_WSIO_TREE_NODE_TAG_DEFAULT */
} nrc_wsio_tree_node_cfg_t;

/* Before anything else of the tree (see above). NRC_FAIL: cfg NULL, no
 * heap for the tree settings, or nrc_wsio_init() failed. */
nrc_err_t nrc_wsio_tree_node_start(const nrc_wsio_tree_node_cfg_t *cfg);

/* the boot restored this SoftAP from its fast connect record, with its stations */
bool nrc_wsio_tree_softap_restored(int vif);

/* The uplink's beacon-loss count (nrc_wifi_set_beacon_loss_detection()):
 * the parent's beacons in cfg.bmt_min_ms (at least 3 s), at least 4 of its
 * longest beacon periods (a relay parent beacons at BI + its offset), and
 * at least 6 beacons. 0: bmt_min_ms 0, the detection off - call
 * nrc_wifi_set_beacon_loss_detection(vif, false, 0), never (vif, true, 0). */
uint8_t nrc_wsio_tree_bmt_beacons(void);
/* A relay SoftAP's beacon period stretch, TU, from the MAC of sta_vif (one
 * per node, the same at every start): the application sets it
 * (nrc_wifi_set_bi_offset()) right before the relay SoftAP's start and
 * clears it (0) right before its stop. Logged. */
uint16_t nrc_wsio_tree_relay_bi_offset(int sta_vif);
/* The root's tree table age limit from its SoftAP's idle expiry (BSS max
 * idle s x retries, 0 / 0: never; the limit 2 x that, none without one), or
 * tree_age_s >= 0 (s, 0: off). "wsio age" overrides it at run time. */
void nrc_wsio_tree_root_age(uint32_t bss_max_idle, uint32_t bss_retry_cnt, int32_t tree_age_s);

/*
 * Relay SoftAPs may beacon at BI + an offset of their own
 * (nrc_wifi_set_bi_offset(), a period stretch: the beacons of parent and
 * siblings slide past each other instead of staying locked together), while
 * every beacon still advertises BI. The largest offset any SoftAP of the
 * tree uses, in TU (0 = none, the default); set with the beacon interval
 * (nrc_wsio_tree_node_start(): cfg bi_ofs_max_tu).
 * nrc_wsio_tree_bcn_period_max_ms() is then the longest time between two beacons
 * of one parent, BI + that offset, in ms rounded up: every wait that has to
 * span a parent's beacon (Smart Connection listen, roam dwell, IE
 * coalescing, R2 hold, boot listen rule, the tree
 * report's path wait) is sized from it; beacon counts the SDK takes in
 * advertised intervals (beacon-loss detection) must be scaled by the caller.
 * The tree's timing (api_wsio_tree_node.c), not the L2's.
 */
void nrc_wsio_tree_set_bi_offset_max(uint16_t tu);
uint16_t nrc_wsio_tree_get_bi_offset_max(void);
uint32_t nrc_wsio_tree_bcn_period_max_ms(void);
/* A relay SoftAP that beacons at its own interval (longer than the tree's
 * BI, e.g. relay_beacon_interval_tu 4096 under a 4000 TU root): the
 * bound above is taken from the longer one. 0: the tree's (default). */
void nrc_wsio_tree_set_relay_beacon_interval(uint16_t tu);

/*
 * Smart Connection's tree parameters: p zeroed, then what every node of the
 * tree shares - the vendor IE (the tree's OUI, subcmd 0), the Rescue Probe's
 * OUI type, the scan interval and duration from the tree timing (a listen of
 * two longest beacon periods within 35 % of the interval, at least 20 s).
 * The rest (role, vifs, SSID, roam connect timeout, sig_min / sig_margin) is
 * the application's. After nrc_wsio_tree_node_start().
 */
struct smart_connection_param;
void nrc_wsio_tree_sc_param(struct smart_connection_param *p);

/*
 * A relay's or leaf's (a no-op on the root and before
 * nrc_wsio_tree_node_start()), from the application's loop (every 0.5 s in
 * the SDK samples): the tree's N into the spread settings' n
 * (nrc_wifi_scan_set_spread(), the rest of them left), the relay SoftAP's
 * probe response policy after the spread (on: PROB over n, off: LEGACY), and
 * the uplink's events (NRC_WSIO_TREE_EVT_PARENT .. UPLINK_DEAD) to the event
 * callbacks, on this task.
 */
void nrc_wsio_tree_node_tick(void);

/* =========================================================================
 * 4. Tree settings
 * ========================================================================= */

/*
 * The tree's behaviour settings, one structure (docs/wsio.md "Settings"):
 * nrc_wsio_tree_cfg_default() fills the SDK's defaults - a tested 200-node
 * tree's values - the application changes what it wants and hands it to
 * nrc_wsio_tree_cfg_set(), nrc_wsio_tree_cfg_get() reads what is in force.
 * The same settings by name: nrc_wsio_tree_cfg_set_key() / _key_get() below
 * (AT+WSIOCFG on the ATCMD root, "wsio cfg" on the console). Build
 * capabilities stay defines (CONFIG_WSIO, CONFIG_SMART_CONN,
 * CONFIG_FAST_CONNECT, WSIO_DIAG_CLI, WSIO_TEST_CMDS); the network (SSID,
 * password, country, channel) stays the application's (wifi_user_config.h).
 *
 * When a setting takes effect:
 *  - live: report_spread_ms, heartbeat_s, acked_uplink, detached_fast, rbc,
 *    lslot_w_ms, lslot_fanout and -
 *    on a node with an uplink - tree_lost_s, uplink_pending, dac_adapt (a
 *    running SoftAP keeps its adaptation; Smart Connection's roam takes it
 *    at once): at once once nrc_wsio_tree_node_start() ran, which applies
 *    them in the first place;
 *  - start: the rest - read when the node part, its SoftAP or its uplink
 *    starts (nrc_wsio_tree_node_start(), the SDK samples' node steps, the
 *    ATCMD root's SoftAP); a change after that takes effect at the next one
 *    (a reboot, a role restart).
 * A setting changed elsewhere since (its own setter or console command:
 * "wsio acked", "smartconn rspread", ...) is what _get() returns for a live
 * one. A structure set here is not saved; a key written by name is
 * (nrc_wsio_tree_cfg_write(), AT+WSIOCFG, "wsio cfg": "Saved settings"
 * below). NVS keys of their own stay where they were (wsio_disc, sc_rp,
 * sc_rspread, ...).
 *
 * Every node of a tree has to agree on oui and bi_ofs_max_tu (and the
 * beacon interval, the application's). acked_uplink is negotiated: a node
 * sends plain frames until its root acks a probe (api_wsio.h, "Acked uplink
 * to the root"), so a root without it costs nothing but the envelopes.
 */
#define NRC_WSIO_TREE_BI_OFS_MAX_AUTO	0xFFFF	/* bi_ofs_max_tu: the beacon interval - 1 */
#define NRC_WSIO_TREE_FC_REAP_BUILD	0xFFFF	/* fc_reap_root_s: the build's */

typedef struct {
	/* the uplink's beacon-loss detection, at least this long, ms
	 * (nrc_wsio_tree_bmt_beacons(); 1..2999: 3 s, still at least 4 of
	 * the parent's longest beacon periods and 6 beacons; 0: off - the node
	 * leaves a silent parent only by its other rules, docs/wsio.md). At
	 * the uplink's Wi-Fi init (a role start: the next boot). Default 96000. */
	uint32_t beacon_loss_min_ms;
	/* Smart Connection's tree lost, s (the Smart Connection setting;
	 * a node with an uplink; 0: off). Default 300. */
	uint16_t tree_lost_s;
	/* the report spread, ms (nrc_wsio_tree_set_report_spread_ms(); at most
	 * NRC_WSIO_TREE_REPORT_SPREAD_MAX_MS). Default 20000. */
	uint16_t report_spread_ms;
	/* the longest a live child stays silent, s (nrc_wsio_tree_set_heartbeat():
	 * a node's heartbeat report in poll mode, a root's age floor). Default
	 * 600. */
	uint16_t heartbeat_s;
	/* the periodic report's period, s (nrc_wsio_tree_set_report_period(),
	 * the application's report setup; periodic mode). Default 60. */
	uint16_t report_period_s;
	/* a relay SoftAP's beacon interval, TU (nrc_wsio_tree_set_relay_beacon_interval();
	 * 0: the tree's). Default 4096. */
	uint16_t relay_beacon_interval_tu;
	/* a relay SoftAP's beacon period stretch, TU: one offset per node in
	 * [min, max] (nrc_wsio_tree_relay_bi_offset(); max 0: none,
	 * NRC_WSIO_TREE_BI_OFS_MAX_AUTO: the beacon interval - 1). Defaults
	 * NRC_WSIO_TREE_BI_OFS_MIN_TU (20), AUTO. */
	uint16_t bi_ofs_min_tu;
	uint16_t bi_ofs_max_tu;
	/* the SoftAPs' BSS max idle, s (WIFI_CONFIG.bss_max_idle; NVS
	 * bss_max_idle over it): the samples' root (0: it expires no child; the
	 * ATCMD root's is AT+WBSSMAXIDLE) and relays. Defaults 0, 120. */
	uint16_t bss_max_idle_root_s;
	uint16_t bss_max_idle_relay_s;
	/* the uplink STA's keep-alive at most every this many s
	 * (nrc_wifi_set_keep_alive_max(); 0: once per the parent's BSS max idle
	 * period). Default 90. */
	uint16_t keep_alive_max_s;
	/* a 4 MHz active scan's dwell, ms (nrc_wifi_set_active_scan_dwell(); 0:
	 * the UMAC's). Default 300. */
	uint16_t active_dwell_ms;
	/* a node's parent discovery, NRC_WSIO_TREE_DISC_* (NVS wsio_disc over it).
	 * Default NRC_WSIO_TREE_DISC_ACTIVE_DYN. */
	uint8_t disc_mode;
	/* the tree's OUI (WSIO frames, Smart Connection's IE); 00:00:00:
	 * NRC_WSIO_OUI_DEFAULT. Default 00:00:00. */
	uint8_t oui[NRC_WSIO_OUI_LEN];
	/* the acked uplink to the root (nrc_wsio_acked_enable()). Default on. */
	bool acked_uplink;
	/* the root SoftAP answers every probe (ALWAYS, 20/s, SSID filter).
	 * Default on. */
	bool presp_always;
	/* the Rescue Probe (smart_connection_set_dyn_policy(); NVS sc_rp over
	 * it). Default on. */
	bool rp;
	/* Smart Connection's detached fast.
	 * Default on. */
	bool detached_fast;
	/* Smart Connection's uplink pending (advertised;
	 * off for a tree with nodes of older firmware). Default on. */
	bool uplink_pending;
	/* the SoftAPs' auth control adaptation
	 * (nrc_wifi_softap_set_auth_control_adapt()), and with it a roam while
	 * connected waits for the parent's auth control delay
	 * (Smart Connection's roam_dac_skip off). Default on. */
	bool dac_adapt;
	/* the reliable broadcast's resting state (the level-slot policy,
	 * "level slots" above): on, the level window W in ms (0: the default,
	 * at most NRC_WSIO_TREE_LSLOT_W_MAX_MS) and the fan-out - at the tree's
	 * start and when a level-slot session ends; a change after the node
	 * part's start applies at once (a session under way ends). Defaults
	 * NRC_WSIO_TREE_RBC_DEFAULT, NRC_WSIO_TREE_LSLOT_W_DEFAULT_MS (50),
	 * NRC_WSIO_TREE_LSLOT_FANOUT_DEFAULT (3). "wsio rbc" shows the state in
	 * force. */
	bool rbc;
	int8_t lslot_fanout;
	uint16_t lslot_w_ms;
	/* a node's acked uplink is dead after this many acked frames that its
	 * root did not ack while the association stands ("Acked uplink to the
	 * root"); 0: never. Default 3, at most
	 * 10; from the node part's next tick. */
	uint8_t acked_dead_n;
	/* Smart Connection's scan cycle on a node (nrc_wsio_tree_sc_param(),
	 * read at its start): the listen window's floor, s (Smart Connection
	 * stretches it to two of the longest parent beacon periods + 0.5 s),
	 * the scan interval's floor, s, raised so that the listen takes at most
	 * sc_listen_duty_pct % of it (1..100). Defaults 4 s, 20 s, 35 %. */
	uint8_t sc_listen_duty_pct;
	uint16_t sc_scan_interval_s;
	uint16_t sc_scan_duration_s;
	/* the neighbors a node reports - the strongest of Smart Connection's
	 * last listen (nrc_wsio_tree_nbr_block()): in its info answer when the
	 * requester asks for them, and the application's reports; 0 none, at
	 * most NRC_WSIO_TREE_NBR_MAX. Default NRC_WSIO_TREE_NBR_MAX. */
	uint8_t nbr_n;
	/* the root SoftAP's beacon MCS, 0..7 or 10 (nrc_wifi_set_beacon_mcs();
	 * its 1 MHz beacon setting kept): the root application's at each start
	 * (the ATCMD root's, sample_wsio_tree's root), a change after the node
	 * part's start at once. Default 0. */
	uint8_t bcn_mcs_root;
	/* the root's fast connect restore reap, s (nrc_softap_many_sta_t
	 * fc_restore_reap_s, api_wifi.h: the stations a restore brought back
	 * and not heard in this long are expired; 0 off, at most 65534);
	 * NRC_WSIO_TREE_FC_REAP_BUILD: the build's SOFTAP_FC_RESTORE_REAP_S, as
	 * it is. A value of its own needs that build setting (a build without it
	 * takes only the default). At the root's start, a change after it at
	 * once (a window under way takes it). Default NRC_WSIO_TREE_FC_REAP_BUILD. */
	uint16_t fc_reap_root_s;
	/* the node part's log lines; NULL: NRC_WSIO_TREE_NODE_TAG_DEFAULT */
	const char *log_tag;
} nrc_wsio_tree_cfg_t;

/* the SDK's defaults (fixed values, no make override) */
void nrc_wsio_tree_cfg_default(nrc_wsio_tree_cfg_t *c);
/* NRC_FAIL (nothing changed): c NULL, a value out of range, or no heap for
 * the copy (the first use puts one on the heap, ~60 B) */
nrc_err_t nrc_wsio_tree_cfg_set(const nrc_wsio_tree_cfg_t *c);
void nrc_wsio_tree_cfg_get(nrc_wsio_tree_cfg_t *c);

/*
 * The settings by name, one table: the tree's above and - with Smart
 * Connection in the build - Smart Connection's settings,
 * their field names as the keys (tree_lost_s, sig_min, oui as
 * "12:34:56", ...). set_key: NRC_FAIL for a key not known or a value out of
 * range. key_get: the i-th key from 0 and its value as text, false past the
 * last; *live (may be NULL): it takes effect at once (see above).
 */
nrc_err_t nrc_wsio_tree_cfg_set_key(const char *key, const char *val);
bool nrc_wsio_tree_cfg_key_get(int i, const char **key, char *val, int len, bool *live);
/* the value of one key as text; false: not known */
bool nrc_wsio_tree_cfg_get_key(const char *key, char *val, int len);

/*
 * A key's scope: the role it means something on - a root (no uplink: the
 * ATCMD root, a sample root), a node with an uplink (relay, leaf), or both.
 * The front ends show and take the keys of their role only: AT+WSIOCFG the
 * root's, "wsio cfg" this node's.
 */
#define NRC_WSIO_TREE_CFG_ROOT	0x01
#define NRC_WSIO_TREE_CFG_NODE	0x02
#define NRC_WSIO_TREE_CFG_BOTH	(NRC_WSIO_TREE_CFG_ROOT | NRC_WSIO_TREE_CFG_NODE)

typedef struct {
	const char *key;
	const char *type;	/* "u8" "u16" "u32" "i8" "bool" "oui" (text "12:34:56") */
	const char *desc;
	int32_t min, max;	/* oui: 0, 0 */
	uint8_t scope;		/* NRC_WSIO_TREE_CFG_* */
	bool live;		/* at once (see above), else at the next start */
	uint8_t id;		/* the key's for good, never reused (NVS "wcfg<id>"; a
				 * remote front end's number for it) */
} nrc_wsio_tree_cfg_key_info_t;

/* the i-th key from 0, as nrc_wsio_tree_cfg_key_get(); false past the last */
bool nrc_wsio_tree_cfg_key_info(int i, nrc_wsio_tree_cfg_key_info_t *info);
/* a key of that scope is one of role's */
#define NRC_WSIO_TREE_CFG_IN_SCOPE(scope, role)	(((scope) & (role)) != 0)

/*
 * One key for a role's front end (role NRC_WSIO_TREE_CFG_*: the keys it may
 * touch). Results: NRC_WSIO_TREE_CFG_OK, or
 *   _ERR_KEY    not a key
 *   _ERR_VALUE  not a value of the key's type, or out of its range
 *   _ERR_SCOPE  a key of the other role
 *   _ERR_NOMEM  no heap for the settings' copy
 *   _ERR_NVS    NVS not there, or its write failed (a write: set, not saved)
 */
#define NRC_WSIO_TREE_CFG_OK		0
#define NRC_WSIO_TREE_CFG_ERR_KEY	(-1)
#define NRC_WSIO_TREE_CFG_ERR_VALUE	(-2)
#define NRC_WSIO_TREE_CFG_ERR_SCOPE	(-3)
#define NRC_WSIO_TREE_CFG_ERR_NOMEM	(-4)
#define NRC_WSIO_TREE_CFG_ERR_NVS	(-5)
/* the value (as nrc_wsio_tree_cfg_get_key()) */
int nrc_wsio_tree_cfg_read(uint8_t role, const char *key, char *val, int len);
/* set (as nrc_wsio_tree_cfg_set_key()) and saved */
int nrc_wsio_tree_cfg_write(uint8_t role, const char *key, const char *val);

/*
 * Saved settings (NVS "wcfg01".. - the key's id in the table, its value an
 * i32). A write saves its key; the first use of the settings takes the
 * saved ones in over the defaults (nrc_wsio_tree_cfg_get(), a change, the
 * node part's start - before the application reads them); Smart
 * Connection's once it has started (the node's tick: after its start
 * parameters and the start's own choices - sig_min / sig_margin,
 * parent_select, roam_dac_skip from dac_adapt - which they replace; a
 * restart of Smart Connection in the same boot keeps its start's). What
 * the application sets itself after that is its own, not saved. The NVS
 * keys of before (wsio_disc, sc_rp, ...) stay where they act; sig_min,
 * sig_margin and sig_dead are saved under Smart Connection's own keys
 * (sc_sig_min, sc_sig_margin, sc_dead; sig_dead -1 erases sc_dead), the ones
 * its console writes: one value each, the last write wins.
 *   _save(role)  every key of role as it is in force; the count
 *   _load()      the saved ones in force now (Smart Connection's at its
 *                start if it has not started); the count
 *   _reset(role) every saved one erased (any role), the tree's keys of
 *                role back to the defaults now, Smart Connection's at its
 *                next start; the count erased
 * Negative: NRC_WSIO_TREE_CFG_ERR_*.
 */
int nrc_wsio_tree_cfg_save(uint8_t role);
int nrc_wsio_tree_cfg_load(void);
int nrc_wsio_tree_cfg_reset(uint8_t role);
/* the key's line of "help": "<key>",<type>,<min>,<max>,"<scope>","<desc>"
 * (what AT+WSIOCFG=? and "wsio cfg help" print after +WSIOCFG:); false past
 * the last */
bool nrc_wsio_tree_cfg_help_line(int i, char *buf, int len);

#ifdef __cplusplus
}
#endif

#endif /* __NRC_API_WSIO_TREE_H__ */
