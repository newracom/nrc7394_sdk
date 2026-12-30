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
 * WSIO - the SDK's L2 tree API (nrc_sdk.h includes none of these headers: an
 * application includes the ones it uses; the functions are in both base
 * libraries, linked when called). Three headers, each on the one before:
 *
 *   api_wsio.h       1. L2 transport (nrc_wsio_*): raw frame TX/RX over the
 *                    802.11ah link, the relay forwarder
 *   api_wsio_tree.h  2. - 4. Tree service (nrc_wsio_tree_*): node registry
 *                    and L2 diagnostics, a node's part (its L2 settings, the
 *                    uplink's events), the tree's settings
 *   api_canopy.h     Canopy (nrc_canopy_*): the tree's extension for node
 *                    control and FOTA, built on api_wsio_tree.h
 *
 * docs/wsio.md is the guide.
 */

#ifndef __NRC_API_WSIO_H__
#define __NRC_API_WSIO_H__

#include <stdint.h>
#include <stdbool.h>
#include "FreeRTOS.h"
#include "task.h"
#include "nrc_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. L2 transport
 * ========================================================================= */

/**
 * WSIO - Wireless Socket I/O (L2 raw frame TX/RX)
 *
 * WSIO lets an application exchange Ethernet-style frames (DA/SA, the OUI
 * Extended EtherType and a protocol number + payload, see "Framing" below)
 * over the 802.11ah link using MAC addresses only. No IP, ARP, DHCP,
 * TCP or UDP is involved. It sits directly on the MAC driver:
 *
 *   TX: nrc_wsio_send() -> driver WSIO port (nrc_wsio_port_tx_8023_tag()) -> LMAC
 *   RX: LMAC -> driver 802.11->802.3 conversion -> WSIO port RX hook
 *   (lib/hostap/src/drivers/driver_nrc_wsio_port.h: the only driver services
 *   WSIO uses beyond the public api_wifi.h)
 *
 * Build modes
 *   CONFIG_WSIO=y CONFIG_LWIP=n : WSIO only. Every received data frame is
 *                                 owned by WSIO (dispatched or forwarded).
 *   CONFIG_WSIO=y CONFIG_LWIP=y : WSIO + lwIP. Frames of WSIO's EtherType
 *                                 (NRC_WSIO_ETHERTYPE) are owned by WSIO; the
 *                                 rest (IP/ARP/IPv6) go to lwIP as before.
 *
 * Relay (STA + SoftAP on one device, 4-address WDS)
 *   nrc_wsio_relay_enable(true) turns on the two-port forwarder:
 *     frame on the SoftAP vif not addressed to us  -> uplink STA vif
 *     frame on the STA vif not addressed to us     -> SoftAP vif (by DA)
 *   Downlink destination resolution uses the driver's 4-address route table
 *   (learned from the addr4 of uplink frames), so no FDB is kept here.
 *   A unicast the SoftAP has no route for (a node that has not spoken since
 *   the route was lost: SoftAP restore, route timeout) is flooded as a
 *   bridge does: once to every 4-address station, each relay applying the
 *   same rule below it. Only WSIO frames of this node's OUI (any protocol),
 *   at most the flood budget's copies (one per station a frame goes to) a
 *   second per node (nrc_wsio_set_flood_budget(); NRC_WSIO_FLOOD_COPIES_PER_S
 *   until set) - 0 by default: no flood, the unicast is dropped and
 *   counted (unknown_ucast_drop); a flood never waits for a TX buffer.
 *
 * Threading
 *   RX callbacks run on the MAC RX task. They must return quickly and must
 *   copy any payload they need to keep: the frame buffer is freed on return.
 *   nrc_wsio_send() may be called from any task, including from inside an RX
 *   callback (the frame is copied into a TX system buffer synchronously).
 */

/*
 * Framing. Every WSIO frame is an 802.3 frame of the IEEE 802 OUI Extended
 * EtherType (0x88B7) with its 5-byte protocol identifier, then the payload:
 *
 *    0        6        12     14         17      19
 *   +--------+--------+------+----------+-------+------------------------+
 *   |   DA   |   SA   | 88B7 | OUI (3B) | proto | payload                |
 *   +--------+--------+------+----------+-------+------------------------+
 *                                         (BE16)  <= NRC_WSIO_MAX_PAYLOAD
 *
 * OUI: the deployment's (set by the SDK; the samples: the tree
 * setting oui), the same on every node of a tree. A frame of WSIO's
 * EtherType with another OUI is dropped and counted (rx_other_oui): neither
 * delivered nor forwarded. proto: the protocol number under that OUI, the
 * key of nrc_wsio_register() / nrc_wsio_send*() (NRC_WSIO_PROTO_*). No
 * other EtherType is WSIO's: a frame of the previous framing (raw
 * 0x88B5..0x88B7) is not understood - every node of a tree runs this one.
 */
#define NRC_WSIO_ETH_ALEN        6
#define NRC_WSIO_OUI_LEN         3
#define NRC_WSIO_MAX_PAYLOAD     1495	/* 1500 - the protocol identifier */

/*
 * Protocol numbers under the OUI (host byte order here, big-endian on air):
 *   0x0000          reserved: never sent, not registrable
 *   0x0001          tree control (api_wsio_tree*.c: reports, queries,
 *                   child-left, delivery-fail, echo/info/throughput)
 *   0x0002          reserved: a module above the tree (its own header
 *                   names it)
 *   0x0003          the acked uplink (NRC_WSIO_PROTO_ACKED: an envelope with
 *                   a seq, and its ACK; "Acked uplink" below)
 *   0x0004          reliable broadcast (NRC_WSIO_PROTO_RBC: an envelope with
 *                   the sender's seq; "Reliable broadcast" below)
 *   0x0005..0x00FF  reserved (SDK services)
 *   0x0100..0xFEFF  application
 *   0xFF00..0xFFFF  test / diagnostics ("wsio send/sendw")
 */
#define NRC_WSIO_PROTO_RESERVED     0x0000
#define NRC_WSIO_PROTO_TREE         0x0001
#define NRC_WSIO_PROTO_ACKED        0x0003
#define NRC_WSIO_PROTO_RBC          0x0004
#define NRC_WSIO_PROTO_APP_FIRST    0x0100
#define NRC_WSIO_PROTO_APP_LAST     0xFEFF
#define NRC_WSIO_PROTO_TEST_FIRST   0xFF00
#define NRC_WSIO_PROTO_TEST_LAST    0xFFFF

/* Application data between tree nodes (sample_wsio_tree; the ATCMD
 * AT+WSIOSEND / +WSIORXD channel). Every node exchanging application
 * frames needs the same value. */
#ifndef NRC_WSIO_PROTO_APP
#define NRC_WSIO_PROTO_APP          NRC_WSIO_PROTO_APP_FIRST
#endif

/* Result codes of nrc_wsio_send*(). NRC_WSIO_ERR_NOMEM means the TX buffer
 * pool is full: back off and retry, do not drop the link. */
typedef enum {
	NRC_WSIO_OK          =  0,
	NRC_WSIO_ERR_ARG     = -1,   /* bad parameter or WSIO not initialised */
	NRC_WSIO_ERR_NOLINK  = -2,   /* vif not associated / SoftAP not running */
	NRC_WSIO_ERR_NOMEM   = -3,   /* TX system buffer pool exhausted */
	NRC_WSIO_ERR_NOROUTE = -4,   /* DA unknown on this vif (SoftAP side) */
	NRC_WSIO_ERR_TIMEOUT = -5,   /* the blocking send: no result in time */
	NRC_WSIO_ERR_CONTEXT = -6,   /* the blocking send on a task it would
	                                deadlock (MAC RX task, system task) */
} nrc_wsio_err_t;

typedef struct {
	uint32_t tx_ok;          /* frames handed to the MAC */
	uint32_t tx_err;         /* nrc_wsio_send*() failures */
	uint32_t rx_dispatched;  /* frames delivered to a registered callback */
	uint32_t rx_unhandled;   /* frames for us with no registered protocol */
	uint32_t fwd_up;         /* relay: SoftAP vif -> STA vif */
	uint32_t fwd_down;       /* relay: STA vif -> SoftAP vif */
	uint32_t fwd_drop;       /* relay: forward failed (no route / no mem) */
	uint32_t fwd_loop;       /* relay: own-subtree broadcast echoed back, dropped */
	uint32_t fwd_grp_down;   /* relay: group frames of fwd_down */
	uint32_t fwd_grp_drop;   /* relay: group frames re-sent down that failed (queue full / TX error) */
	uint32_t unknown_ucast_flood;  /* SoftAP: unicasts with no route sent to every relay station */
	uint32_t unknown_ucast_drop;   /* SoftAP: unicasts with no route not flooded (rate limit,
	                                  no relay station, TX error) */
	/* nrc_wsio_send_ex() results (per hop, see nrc_wsio_tx_status_t) */
	uint32_t tx_acked;
	uint32_t tx_noack;
	uint32_t tx_nostatus;    /* NRC_WSIO_TX_UNCONFIRMED (the old name kept) */
	uint32_t fwd_noack;     /* relay: forwarded unicast the next hop did not ACK */
	uint32_t fwd_fail;       /* relay: forward failures handed to the fwd-fail hook */
	/* appended: NRC_WSIO_TX_DROPPED results, of nrc_wsio_send_ex() frames
	 * and of the relay's tracked forwards */
	uint32_t tx_dropped;
	uint32_t fwd_dropped;
	/* appended: frames of WSIO's EtherType with another OUI (another
	 * deployment's, or too short to carry one): dropped, neither delivered
	 * nor forwarded */
	uint32_t rx_other_oui;
	/* appended: unicast frames that came on a STA vif - from the parent,
	 * for us or to forward down; any EtherType (lwIP's in a dual build too):
	 * the parent's unicast reaches us (Smart Connection's link probe) */
	uint32_t rx_ucast_sta;
} nrc_wsio_stats_t;

/**
 * RX callback.
 *
 * @param vif_id     interface the frame arrived on (0 = STA, 1 = SoftAP on a relay)
 * @param sa         source MAC (original sender, preserved across 4-address relays)
 * @param da         destination MAC (our MAC, or broadcast/multicast)
 * @param proto      protocol number (NRC_WSIO_PROTO_*), host byte order
 * @param payload    payload after the NRC_WSIO_HDR_LEN-byte header (valid only during the call)
 * @param len        payload length
 * @param ctx        user context given at registration
 */
typedef void (*nrc_wsio_rx_cb_t)(int vif_id, const uint8_t *sa, const uint8_t *da,
				 uint16_t proto, const uint8_t *payload, uint16_t len,
				 void *ctx);

/**
 * From inside an RX callback only: the frame was not taken (the callback's
 * queue full, no memory, its consumer not there - the ATCMD root before the
 * host opens the HIF). An acked frame is then not acked, so its sender sends
 * it again; the ACK means "handed up", not "heard". A plain frame is lost
 * as before. Not calling it: taken.
 */
void nrc_wsio_rx_refuse(void);

/**
 * From inside an RX callback only: whether the frame went to every node -
 * group addressed, or in a reliable broadcast (a relay may hand that one
 * to its children as unicast copies, so da alone does not tell). false for
 * a frame to this node alone, and outside a callback.
 */
bool nrc_wsio_rx_is_broadcast(void);

/**
 * Initialise WSIO. Call once before any other WSIO function, before the
 * STA connects or the SoftAP starts.
 */
nrc_err_t nrc_wsio_init(void);

/* the relay's down-forward txf */
#define NRC_WSIO_TXF_GROUP	0x01	/* a group frame goes once as a group
					 * frame (the driver's 3-address +
					 * 4-address pair, no ACK) even where the
					 * SoftAP sends group frames as one copy per
					 * 4-address station
					 * (nrc_wifi_set_4address_bcmc_as_uni());
					 * this frame only, the setting is not
					 * touched */

/**
 * Register (cb != NULL) or unregister (cb == NULL) the receiver for one
 * protocol number (NRC_WSIO_PROTO_*, under this node's OUI; not
 * NRC_WSIO_PROTO_RESERVED). At most NRC_WSIO_MAX_FILTERS protocols can be
 * registered. A relay forwards every protocol of its OUI, registered or not.
 * A frame is handed to the cb with the ctx of the same registration (both
 * are read together). After a removal or a change returns, a callback
 * already started on the MAC RX task may still be running with the old
 * ctx: free that ctx only once no frame can be in it (for example after the
 * next frame of another protocol was delivered, or never).
 */
nrc_err_t nrc_wsio_register(uint16_t proto, nrc_wsio_rx_cb_t cb, void *ctx);

/* true if a callback is registered for proto */
bool nrc_wsio_is_registered(uint16_t proto);

/**
 * true if nrc_wsio_send() has a way to da: broadcast/multicast, an
 * associated STA or a MAC routed behind one (SoftAP), or a STA vif whose
 * link is up (the parent forwards any DA).
 */
bool nrc_wsio_has_route(const uint8_t *da);

/**
 * Send one frame. The header is built here (SA = MAC of vif_id, then
 * NRC_WSIO_ETHERTYPE, this node's OUI and proto; see "Framing"); len is the
 * payload's, up to NRC_WSIO_MAX_PAYLOAD. proto: a protocol number
 * (NRC_WSIO_PROTO_*), not NRC_WSIO_PROTO_RESERVED.
 * On a STA vif any DA may be used (the AP forwards it). On a SoftAP vif the
 * DA must be an associated STA, a MAC routed behind one, or broadcast.
 *
 * @return NRC_WSIO_OK or a negative nrc_wsio_err_t
 */
int nrc_wsio_send(int vif_id, const uint8_t *da, uint16_t proto,
		  const uint8_t *payload, uint16_t len);

/*
 * Per-frame TX result. A frame sent with nrc_wsio_send_ex() gets exactly one
 * status once it left this node:
 *   NRC_WSIO_TX_ACKED        the next hop (parent, or the station the frame
 *                            went to) acknowledged it at the MAC;
 *   NRC_WSIO_TX_NOACK        no MAC ACK within the retry limit;
 *   NRC_WSIO_TX_DROPPED      the MAC gave the frame up before its retry
 *                            limit without an ACK: its queue was flushed
 *                            (the link was lost) or its station removed.
 *                            Not delivered, like NOACK;
 *   NRC_WSIO_TX_UNCONFIRMED  sent, but no MAC ACK exists to report: a group
 *                            frame, a unicast flooded for want of a route
 *                            (one copy per station; only with a flood
 *                            budget, nrc_wsio_set_flood_budget()), one held
 *                            for a dozing
 *                            station, the driver had no free tracking slot,
 *                            or its buffer did not come back within 5 s.
 * One hop only: whether the frame reached its DA across further relays is
 * not known here (a relay that cannot forward it may send a delivery-fail,
 * api_wsio_tree.h); an end-to-end acknowledgement is the application's.
 * Values are stable (0, 1, 3 and 2 as before; UNCONFIRMED is the old
 * NO_STATUS); new ones are only ever appended, so a caller should take an
 * unknown value as "not acknowledged".
 */
typedef enum {
	NRC_WSIO_TX_ACKED       = 0,
	NRC_WSIO_TX_NOACK       = 1,
	NRC_WSIO_TX_UNCONFIRMED = 2,
	NRC_WSIO_TX_DROPPED     = 3,
} nrc_wsio_tx_status_t;

/*
 * A frame's status, to the callback given with it (nrc_wsio_send_ex()).
 * Called on the system task (a work-queue item, never an interrupt or the
 * caller's task), in the order the MAC finished the frames; return quickly
 * and do not send from it, nor block (the system task also carries the TX
 * work a send may wait on). vif_id/da: the send's; cookie/ctx: as given.
 */
typedef void (*nrc_wsio_tx_status_cb_t)(int vif_id, const uint8_t *da, uint32_t cookie,
					nrc_wsio_tx_status_t st, void *ctx);

/* frames nrc_wsio_send_ex()/nrc_wsio_send_wait() (and the relay's forward
 * tracking: a relay's own sends share the pool with what it forwards) may
 * have in flight; past that they return NRC_WSIO_ERR_NOMEM. 24 B each. The
 * forwards hold 8 of them at most (a forward past that goes untracked), so
 * at least 16 stay the application's. */
#define NRC_WSIO_TX_TRACK        24

/**
 * nrc_wsio_send() with a TX result: exactly one status follows a successful
 * call, to cb (with ctx and cookie). cb == NULL: the status is counted in
 * the statistics only (nrc_wsio_get_stats()). No status follows a failed
 * call.
 *
 * @return the frame's tx handle (1..65535) or a
 *         negative nrc_wsio_err_t (NRC_WSIO_ERR_NOMEM also: no free
 *         tracking slot, NRC_WSIO_TX_TRACK)
 */
int nrc_wsio_send_ex(int vif_id, const uint8_t *da, uint16_t proto,
		     const uint8_t *payload, uint16_t len,
		     nrc_wsio_tx_status_cb_t cb, void *ctx, uint32_t cookie);

/**
 * nrc_wsio_send_ex() that waits for the status (typically some ms; a
 * unicast to an absent station takes its retries, ~110 ms at 1 MHz).
 * A task only, and not the MAC RX task (an RX callback) or the system task
 * (the console, a tx-done callback): the status comes on the system task.
 *
 * @return the nrc_wsio_tx_status_t (>= 0), NRC_WSIO_ERR_TIMEOUT (the frame
 *         may still go out; its status is lost), NRC_WSIO_ERR_CONTEXT, or
 *         a negative nrc_wsio_err_t of the send
 */
int nrc_wsio_send_wait(int vif_id, const uint8_t *da, uint16_t proto,
		       const uint8_t *payload, uint16_t len, uint32_t timeout_ms);

/*
 * Acked uplink to the root (a transport option; what the frames mean is
 * the sender's). nrc_wsio_send_acked() sends the payload in a
 * NRC_WSIO_PROTO_ACKED envelope (6 B: type, flags, seq, the inner protocol;
 * internal/api_wsio_acked_rule.h) and keeps a copy; the receiver hands the inner
 * frame to the inner protocol's callback as if it had come plain and then
 * answers the envelope with an ACK of the seq, unicast to the sender - an
 * ACK that comes back proves the route both ways; a callback that could not
 * take the frame (nrc_wsio_rx_refuse()) gets it again instead (a copy
 * that comes again after a lost ACK is acked, not handed up twice: per
 * sender its newest seq and the 31 before, up to 256 senders, on the heap
 * at the first envelope; a sender's restart - the boot id in the envelope's
 * stamp - starts it over). Until the ACK the sender re-sends the copy after
 * 10 s, 20 s, 40 s ... capped at 10 min, each +-20 % (nrc_wifi_rand());
 * the first copy goes out at once, at the caller's time. A newer send of the
 * same protocol and key (non-zero) replaces a copy not acked yet; at most 4
 * copies are kept (a 5th drops the oldest). The retries run once a second
 * on the transport's own task (started at the first acked send: a node that
 * sends none, a root, has none); the transport's poll ticks them as well.
 *
 * Hold: while the uplink cannot carry it - the registered service's answer
 * (a ready callback; the tree service's:
 * the STA link down, or the path to the root
 * not known while a path source runs), without one the STA link down -
 * nothing is sent or re-sent: a send is kept unsent (same rules: the key's
 * newest, 4 at most) and no miss is counted. Once it is ready again every
 * kept copy goes out after U(0, 5 s), as a first copy: the backoff and the
 * miss count start over. Asked at every send and every tick.
 *
 * Every build that sends it must have it on: on (nrc_wsio_acked_enable();
 * the tree setting acked_uplink, nrc_wsio_tree_cfg_t, on by default - root
 * and nodes alike, nrc_wsio_tree_node_start() applies it; nrc_wsio_init()
 * turns it on), to a
 * unicast DA. Off, or broadcast: nrc_wsio_send_acked() is nrc_wsio_send_ex()
 * (cb NULL: nrc_wsio_send()) of the plain frame, as before.
 * Whether it is acked depends on the DA and the acked state.
 *
 * The DA: the receiver's MAC on the vif the frame reaches it on - for the
 * tree's root its SoftAP MAC, which nrc_wsio_tree_report_dest() gives. The
 * receiver acks from that vif, and an ACK is taken only when its SA is the
 * DA its copy (or the probe) went to; one from another MAC is counted
 * (ack_foreign, "wsio acked") and ignored. A DA that names another of the
 * receiver's MACs (its STA vif's, for a frame that reaches its SoftAP) is
 * never acked: with no ACK from that receiver yet the frames go plain, as to
 * a root without the acked uplink (no dead report); a copy kept after
 * another DA's ACK is sent again unacked and counts toward the dead report
 * as any unacked copy does.
 *
 * No ACK from the root yet (the start, and again after a dead report): every
 * frame goes plain, as without the acked uplink - a root without it (an
 * older build) drops envelopes - and a probe asks (an envelope with no inner
 * frame, inner protocol NRC_WSIO_PROTO_ACKED, the tag; at once, then 10 s,
 * 20 s ... at most 5 min apart; a receiver acks it, hands nothing up). Its
 * ACK turns the envelopes on ("acked uplink: the root acks, envelopes from
 * now on"). After a dead report the kept copies
 * go once plain, then the frames, until a probe is acked again: a root
 * replaced by an older build loses nothing it would have taken plain.
 *
 * Uplink dead: no ACK for 60 s (WSIO_ACKED_DEAD_MIN_MS) and n copies (any
 * of the kept ones, default 3) sent again in that time - an ACK, the uplink
 * ready again or a dead report starts both over; one retry round of 3 kept
 * copies is no dead uplink - the root no longer knows this node, whatever
 * its own association says - once an ACK came since the
 * start or the last dead report (a root without the acked uplink, an old
 * one during a migration, never makes the node rejoin; logged "no ACK from
 * this root yet: not dead"); after a dead report, the probes to the root
 * whose ACK came last count as the copies would (n of them unacked, 60 s:
 * dead again - a root that acked and stopped is not taken for an old one;
 * the probes to another root never count; a fast connect restore under
 * the root that acked before - kept in NVS by the tree service - counts
 * them from the start, once, with a longer rule of its own (300 s + 0-30 s,
 * n + 1 probes, then a final probe unacked 10 s): docs/wsio.md "After a fast connect restore")
 * - is reported once to the
 * callback (the uplink-dead callback, on the task of the tick); what
 * to do is the callback's (nrc_wsio_tree_node_tick() reports it to the
 * application, NRC_WSIO_TREE_EVT_UPLINK_DEAD: it drops the fast connect
 * record and the link, Smart Connection joins again). The copies stay.
 *
 * Returns: NRC_WSIO_OK (or a tx handle, cb set) when the first copy went
 * out, or was kept to go out once the uplink is ready (cb not called then);
 * else the send's error (nothing kept). Console "wsio acked".
 */

nrc_err_t nrc_wsio_acked_enable(bool on);
/* Drop every kept copy (not sent again) and forget the root's state, as at a
 * start: plain frames and a probe until a root acks. For a node leaving its
 * network (provisioning): no copy goes to the old root later, and the new
 * one is not taken for a root that acks. On or off, the setting stays. */
void nrc_wsio_acked_flush(void);
int nrc_wsio_send_acked(int vif_id, const uint8_t *da, uint16_t proto, const uint8_t *payload,
		      uint16_t len, uint8_t key, nrc_wsio_tx_status_cb_t cb, void *ctx,
		      uint32_t cookie);

/*
 * The acked uplink's sender counters (since boot; all 0 while it was never
 * turned on): what an application may watch to see what it lost.
 *   evicted  kept copies dropped unacked because a newer send needed the
 *            room (a 5th while 4 are kept: the oldest goes; logged, at most
 *            one line a second). A newer send of the same protocol and
 *            non-zero key replacing its own copy is not counted.
 *   dropped  kept copies dropped when it was turned off or flushed
 *            (nrc_wsio_acked_enable(false), nrc_wsio_acked_flush())
 *   tx, retx, acked  envelopes sent first, copies sent again, ACKs taken
 *            (of copies and of probes)
 *   dead     uplink dead reports
 *   kept     copies kept now (0..4; an acked one until the next tick)
 * Appended to only: an application built with this header and the library
 * of the same SDK agree on its size.
 */
typedef struct {
	uint32_t tx;
	uint32_t retx;
	uint32_t acked;
	uint32_t evicted;
	uint32_t dropped;
	uint32_t dead;
	uint8_t kept;
} nrc_wsio_acked_counts_t;
void nrc_wsio_acked_get_counts(nrc_wsio_acked_counts_t *out);

/*
 * Reliable broadcast (a transport option; what the frames mean is the
 * sender's). A group frame goes once and nobody ACKs it: a lost copy is lost
 * on that hop and below. A reliable broadcast puts the frame in a
 * NRC_WSIO_PROTO_RBC envelope (8 B: type, flags, the sender's seq, the inner
 * protocol, age; internal/api_wsio_rbc_rule.h) and
 *   - the sender sends it NRC_WSIO_RBC_COPIES_DEFAULT times (copies), each
 *     copy 1..jitter_ms after the one before (the timer service; a copy that
 *     finds no TX buffer is tried again 5 ms later, twice at most);
 *   - a receiver hands the inner frame to the inner protocol's callback once
 *     per (sender, inner protocol, seq): the newest seq and the 63 before it,
 *     NRC_WSIO_RBC_PEERS (sender, protocol) pairs, the oldest replaced - a copy
 *     seen is dropped, neither handed up nor forwarded;
 *   - a relay forwards a frame (its first copy): at once, or after the
 *     delay the forward-delay hook asks for (a policy: the tree service's
 *     level slots), its hold added to the age field on the way out. A
 *     forward sent as one group frame goes as many times as the sender sent
 *     it (the envelope's flags; not said: this node's copies), each further
 *     copy 1..jitter_ms after the one before and no later than the end of
 *     the window the hook gave (if it gave one), the same seq; one sent as a
 *     unicast copy per station (the fan-out, bcmc_as_uni) goes once.
 * A frame under NRC_WSIO_PROTO_RBC may also be built elsewhere (a host
 * through the root's AT+WSIOSENDP, which sends it as it is: the host sends
 * its copies).
 *
 * The switch (off until something turns it on - the
 * tree service does at its start, as its build's default says): off, a node handles
 * an envelope as a frame of any protocol nobody registered - not handed up,
 * forwarded at once as every frame - and nothing of this section runs on
 * the receive or forward path; the forward-delay hook and the fan-out are
 * never asked. On, the receive / forward rules above - for the envelopes
 * only: every other frame is received and forwarded by the same code as
 * with the switch off. A sender asks for it per frame (nrc_wsio_send_rbc()),
 * on or off: the frame's receivers must have the
 * switch on. The tree service sets it with its level-slot policy
 * (the level-slot policy: on with the build's default at the tree's
 * start, a level-slot session's own W for the session, the default again
 * when the session ends).
 *
 * State on the heap at the first use (a node that never uses it pays a
 * pointer). Console "wsio rbc".
 */

#define NRC_WSIO_RBC_COPIES_MAX		4

/*
 * Fan-out of the reliable broadcast forwards (the switch on; no other frame):
 * a relay with at most uni_max stations sends a forward as one unicast copy
 * per station (MAC ACK and retries), with more as one group frame (the
 * driver's pair, no ACK) - per frame, the SoftAP's bcmc_as_uni setting is
 * not touched. NRC_WSIO_RBC_FANOUT_OFF (the default): as the setting says;
 * 0 always one group frame; NRC_WSIO_RBC_FANOUT_COPIES always copies.
 */
#define NRC_WSIO_RBC_FANOUT_OFF		(-1)
#define NRC_WSIO_RBC_FANOUT_COPIES	127

/*
 * nrc_wsio_send_rbc() (txf: NRC_WSIO_TXF_GROUP or 0)
 * with this frame's copies, 1..NRC_WSIO_RBC_COPIES_MAX (0: the setting's) -
 * the envelope's flags carry them to the relays' group forwards - and its
 * end: cb (may be NULL) once, when the last copy went
 * (NRC_WSIO_TX_UNCONFIRMED: nobody ACKs a group frame) or a copy did not
 * (NRC_WSIO_TX_DROPPED: no TX buffer, the queue full, no heap to hold the
 * copies), with da and cookie as given. On the caller's task (one copy, no
 * heap), the timer service's or another sender's: return quickly. Not
 * called when the first copy was not sent (the return: NRC_WSIO_ERR_*).
 */
int nrc_wsio_send_rbc(int vif_id, const uint8_t *da, uint16_t proto, const uint8_t *payload,
		      uint16_t len, uint8_t txf, uint8_t copies, nrc_wsio_tx_status_cb_t cb,
		      void *ctx, uint32_t cookie);

/** MAC address of a vif. */
nrc_err_t nrc_wsio_get_mac(int vif_id, uint8_t mac[NRC_WSIO_ETH_ALEN]);

/** "xx:xx:xx:xx:xx:xx" into out (18 bytes). */
void nrc_wsio_mac_str(const uint8_t *m, char *out /* 18 */);
/** "xx:xx:xx:xx:xx:xx" (six hex fields) to six bytes; false if s is not one
 *  (NULL, fewer than six fields, a field above ff). */
bool nrc_wsio_mac_parse(const char *s, uint8_t m[NRC_WSIO_ETH_ALEN]);

/** true if the STA vif is associated, or the SoftAP vif is running. */
bool nrc_wsio_is_link_up(int vif_id);

/**
 * BSSID of the parent a STA vif is associated to. Fails (and leaves bssid
 * untouched) if the vif is not an associated station.
 */
nrc_err_t nrc_wsio_get_parent_bssid(int vif_id, uint8_t bssid[NRC_WSIO_ETH_ALEN]);

/**
 * The 802.11 transmitter of the frame being delivered (A2: on a relayed
 * group frame the SoftAP it came from, which sa - the originator - does
 * not tell), its RSSI (dBm) and MCS (0xff = unknown). rssi / mcs may be
 * NULL. Only inside an RX callback or observer, the same rule as sa:
 * false outside the call, or when the driver recorded nothing.
 */
bool nrc_wsio_rx_meta(uint8_t ta[NRC_WSIO_ETH_ALEN], int8_t *rssi, uint8_t *mcs);

/**
 * Enable/disable the two-port relay forwarder. Enabling also turns on
 * 4-address (WDS) framing, which every hop of the tree must use.
 */
nrc_err_t nrc_wsio_relay_enable(bool enable);

/**
 * The unknown-unicast flood budget ("Relay" above): the copies (frame x
 * station) this node may flood a second. 0, the default
 * (NRC_WSIO_FLOOD_COPIES_PER_S until set): no flood - a unicast the SoftAP
 * has no station or route for is dropped and counted (unknown_ucast_drop).
 * Keep it 0 on a root with many stations joining: flood copies hold TX
 * buffers the joins need. Any task, any time, independent of
 * nrc_wsio_init(); a lower value takes effect at once, also within the
 * current second. Console "wsio flood [<n>]".
 */
void nrc_wsio_set_flood_budget(uint16_t copies_per_s);
uint16_t nrc_wsio_get_flood_budget(void);

/**
 * Pick the vif to reach da: the SoftAP vif if da is an associated STA or a
 * MAC routed behind one (4-address route table), otherwise the STA vif.
 * With a SoftAP vif and no STA vif (the root): the SoftAP vif for any da.
 * Returns -1 if neither exists.
 */
int nrc_wsio_route_vif(const uint8_t *da);

/** Copy out counters. */
void nrc_wsio_get_stats(nrc_wsio_stats_t *out);

/** Zero counters. */
void nrc_wsio_clear_stats(void);

/** The SoftAP vif / the station vif, -1 if there is none. */
int nrc_wsio_ap_vif(void);
int nrc_wsio_sta_vif(void);

/* the tick clock in ms (wraps after ~49.7 days: compare differences, never
 * absolute values); MAC helpers: nrc_wsio_mac_str() / _parse(), api_wsio.h */
static inline uint32_t nrc_wsio_now_ms(void)
{
	return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

#ifdef __cplusplus
}
#endif

#endif /* __NRC_API_WSIO_H__ */
