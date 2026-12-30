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
 * Canopy - a reference implementation of node control and firmware update
 * over a WSIO tree (api_wsio_tree.h, which this header includes): the node
 * control and the FOTA receiver of a node, the root's FOTA sender, and the
 * node identity's capabilities and parent state they fill in.
 *
 * Canopy is an application-level function on the tree service. It is
 * provided to show that the nodes of a tree can be controlled and updated
 * over the tree, and as an example to evaluate and test with. It is not a
 * finished product function: it does not authenticate the sender or the
 * firmware image cryptographically ("What it checks" below), and its frames
 * can change between SDK releases. Whether to use it is the product
 * maker's decision. A product is expected to implement its own management
 * function as an application on the WSIO and tree APIs (api_wsio.h,
 * api_wsio_tree.h), with the authentication and the image verification its
 * use needs.
 *
 * docs/wsio.md is the guide.
 */

#ifndef __NRC_API_CANOPY_H__
#define __NRC_API_CANOPY_H__

#include "api_wsio_tree.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- Canopy module: the node control (api_canopy.c) -------------------
 *
 * The Canopy module (INCLUDE_CANOPY; in both base libraries, joined at
 * nrc_canopy_start()) controls a tree's nodes and updates their firmware
 * over the tree: the node control here and the FOTA
 * receiver ("Canopy FOTA" below); the root's host (for example the WebUI
 * Canopy) drives them. Built without it, the functions below are declared
 * but not in the image (a call does not link) and the node's identity says
 * so (NRC_CANOPY_NODE_CAP_CANOPY 0).
 *
 * What it checks, and what it does not: a node takes a control or an image
 * only from the tree's root as far as the node knows it (below), and checks
 * the image's CRC-32 before it applies it. It does not authenticate the
 * sender or the image cryptographically: a device inside the network (one
 * with the network's passphrase) can send frames with the root's address,
 * and a node takes them.
 * The op / result numbers stay: the identity names a control for any node.
 *
 * A node takes a control (PARENT included) from its tree's root only: the
 * root its parent's Smart Connection IE names, else the last one named in
 * this boot, else its parent at hop 1 (internal/api_wsio_tree_sender_rule.h).
 * Another sender's, and any while the node knows no root yet (a path source
 * runs: one beacon period or so after a boot), is answered
 * NRC_CANOPY_NCTRL_RES_REFUSED, counted and logged ("refused, not from the
 * root" / "the root not known yet"), and not remembered as a copy: the
 * root's retry is taken. With no path source ever run, or with the link up
 * for the grace (twice the beacon loss window, 30..300 s) while the
 * parent's IE names no root: from any sender, as before (docs/wsio.md). A root takes none over the air. This is no authentication (any
 * device with the network's passphrase can write any SA, the root's too).
 *
 * The controls: REBOOT, arg = the delay in s (0: 1..3 s at random); CLEAN,
 * arg NRC_CANOPY_NCTRL_CLEAN_F_NOREBOOT = the procedure without the
 * reboot (the erased state stays erased until the next boot); MCS (below) */
#define NRC_CANOPY_NCTRL_REBOOT		1
#define NRC_CANOPY_NCTRL_CLEAN		2
#define NRC_CANOPY_NCTRL_CLEAN_F_NOREBOOT	0x01
/* MCS: the node's TX rate, arg 0..7 or 10 = rate control off on its STA vif
 * and that fixed MCS (also its relay SoftAP's downlink: the MCS is the
 * device's), NRC_CANOPY_NCTRL_MCS_RC = rate control on (the fixed MCS
 * stays for the SoftAP). Run at once, no reboot; the application's hook
 * keeps it (sample_wsio_tree: NVS wifi_rc / wifi_mcs, over the build's at
 * every boot). The answer's tx_mcs is the setting taken (0..7, 10, _RC). */
#define NRC_CANOPY_NCTRL_MCS			3
#define NRC_CANOPY_NCTRL_MCS_RC		0xff
/* PARENT: the node's parent (nrc_canopy_node_parent(): the request
 * carries the BSSID), arg the mode - ONCE one roam to it, PIN kept there
 * (saved), UNPIN the pin dropped; Smart Connection decides at once:
 * RES_OK taken (the roam follows, a host sees it in the tree; a parent not
 * heard in the node's last listen too: probed first, dropped if it does not
 * answer - the pin fields show it), RES_REFUSED (ourselves, our own subtree,
 * past hop_max, no path, another root's, a once while pinned elsewhere, a
 * root or a node without Smart Connection), RES_UNKNOWN only from a build
 * without the directed probe. Not offered to the hook. The answer's pin
 * fields are the state after it. */
#define NRC_CANOPY_NCTRL_PARENT		4
#define NRC_CANOPY_NCTRL_PARENT_ONCE		0
#define NRC_CANOPY_NCTRL_PARENT_PIN		1
#define NRC_CANOPY_NCTRL_PARENT_UNPIN	2
#define NRC_CANOPY_NCTRL_RES_OK		0	/* taken: armed / done */
/* busy, or the hook refused it, or a node without the Canopy module (the
 * tree's NRC_WSIO_TREE_NI_XRES_REFUSED) */
#define NRC_CANOPY_NCTRL_RES_REFUSED		1
#define NRC_CANOPY_NCTRL_RES_UNKNOWN		2	/* PARENT: not heard (no probe) */
/* no control in the request (the tree's NRC_WSIO_TREE_NI_XRES_NONE) */
#define NRC_CANOPY_NCTRL_RES_NONE		0xff
/**
 * Start the Canopy module: its node control and FOTA receiver joined to the
 * tree service (the identity's control, capabilities and FOTA state, the
 * console's "canopy nctrl" / "canopy fota"). Once, before the tree service
 * starts (nrc_wsio_tree_node_start()); again is harmless.
 * nrc_canopy_fota_node_start() calls it. An application that never calls
 * either links none of the module: its node answers the identity with the
 * control refused and capability 0.
 */
void nrc_canopy_start(void);
/** an MCS control's arg this build takes */
bool nrc_canopy_nctrl_mcs_valid(uint8_t arg);
/** One control to peer, from the root (a node refuses another node's); its
 *  answer (the info: nrc_canopy_node_info() ctrl_op / ctrl_res) via cb. */
nrc_err_t nrc_canopy_node_ctrl(const uint8_t *peer, uint8_t op, uint8_t arg,
				  nrc_wsio_tree_info2_cb_t cb);
/** The PARENT control to peer: bssid its new parent's (UNPIN: any, NULL),
 *  mode NRC_CANOPY_NCTRL_PARENT_*; the answer via cb as above. */
nrc_err_t nrc_canopy_node_parent(const uint8_t *peer, const uint8_t *bssid, uint8_t mode,
				    nrc_wsio_tree_info2_cb_t cb);

/*
 * Node: the hook a control runs through, on the tree task after the answer
 * went out. true: the application does it (its own reboot timer, its clean
 * procedure - it may block for the delay); false: the SDK's default - a
 * reboot after delay_ms (a one-shot timer, nrc_sw_reset()); the clean = the
 * tree's persisted state dropped (as "wsio forget") and the fast
 * connect records erased - STA, SoftAP, IP, also when fast connect is not in
 * use (nrc_wifi_set_fast_connect(false): fast connect is off at run time for
 * the rest of that boot, NVS fast_connect kept); a root's or relay's SoftAP
 * starts fresh after the reboot and every node joins again; an erase that
 * failed keeps the acked root (the do-not-restore mark it set, where a STA
 * record may be left, is not touched; the line names both) - then the reboot unless
 * NOREBOOT (sealed first: nothing written until the power cycle); the MCS =
 * the setting applied (not kept: a hook that keeps it returns false to have
 * the SDK apply it). A copy of a control (the root's retry, same sender and
 * seq within 10 s) is answered again and not run again.
 */
typedef bool (*nrc_canopy_nctrl_hook_t)(uint8_t op, uint8_t arg, uint32_t delay_ms);
void nrc_canopy_set_nctrl_hook(nrc_canopy_nctrl_hook_t hook);

/* the node's capabilities (the identity's caps): the Canopy module - the
 * node control (make CONFIG_CANOPY) -, its FOTA receiver running
 * (the application started it, nrc_canopy_fota_node_start()), and the parent
 * control (NRC_CANOPY_NCTRL_PARENT: the module and Smart Connection's
 * roamer running) */
#define NRC_CANOPY_NODE_CAP_CANOPY	0x01
#define NRC_CANOPY_NODE_CAP_FOTA		0x02
#define NRC_CANOPY_NODE_CAP_PARENT	0x04

/* pin_flags (nrc_canopy_node_info_t below): pinned
 * (pin_bssid), a once pending, the asked parent refused by the node's path
 * rules when it came to the roam (a loop, past hop_max, another root: the
 * request was taken on the listen before; it stays so until the next
 * request - a pin stays, a once is dropped) */
#define NRC_CANOPY_NODE_PARENT_PINNED	0x01
#define NRC_CANOPY_NODE_PARENT_ONCE	0x02
#define NRC_CANOPY_NODE_PARENT_REFUSED	0x04

/*
 * What a node's identity (nrc_wsio_tree_info_ex(), api_wsio_tree.h) says of
 * the module: the control's answer, the FOTA receiver's state and last
 * result, the capabilities and the parent control's state. The tree carries
 * them as an extension's bytes (nrc_wsio_tree_node_info_t xop / xres /
 * xstate / xtail); nrc_canopy_node_info() reads them - every build has it (a
 * static inline: no link to the module, a root built without it reads any
 * node). Any node answers them: one without the module 0, the control
 * refused.
 */
typedef struct {
	uint8_t  fota_state;		/* NRC_CANOPY_FOTA_* */
	uint8_t  fota_pct;
	uint8_t  fota_res;		/* NRC_CANOPY_FOTA_RES_* (this boot's last) */
	uint8_t  fota_reason;		/* NRC_CANOPY_FOTA_FAIL_* with RES_FAILED */
	uint16_t fota_session;
	/* the control answered (NRC_CANOPY_NCTRL_*; 0 none) and its result */
	uint8_t  ctrl_op;
	uint8_t  ctrl_res;		/* NRC_CANOPY_NCTRL_RES_* (_NONE: no control) */
	/* the capabilities (NRC_CANOPY_NODE_CAP_*); caps_known false: a node
	 * older than them (it may have the module or not) */
	bool     caps_known;
	uint8_t  caps;
	/* the parent control's state (NRC_CANOPY_NODE_PARENT_*) and the pinned
	 * parent; pin_known false: a node older than it */
	bool     pin_known;
	uint8_t  pin_flags;
	uint8_t  pin_bssid[6];
} nrc_canopy_node_info_t;

/* where they are in the identity's bytes (the wire's, every node's) */
#define NRC_CANOPY_NI_FOTA_STATE	0	/* xstate[] */
#define NRC_CANOPY_NI_FOTA_PCT		1
#define NRC_CANOPY_NI_FOTA_RES		2
#define NRC_CANOPY_NI_FOTA_REASON	3
#define NRC_CANOPY_NI_FOTA_SESSION	4	/* 2 bytes, little-endian */
#define NRC_CANOPY_NI_CAPS		0	/* xtail[] */
#define NRC_CANOPY_NI_PIN_FLAGS		1
#define NRC_CANOPY_NI_PIN_BSSID		2	/* 6 bytes */
#define NRC_CANOPY_NI_CAPS_LEN		1	/* xtail_len: the capabilities came */
#define NRC_CANOPY_NI_PIN_LEN		8	/* ... and the parent control's state */

static inline void nrc_canopy_node_info(const nrc_wsio_tree_node_info_t *ni, nrc_canopy_node_info_t *c)
{
	int k;

	c->fota_state = ni->xstate[NRC_CANOPY_NI_FOTA_STATE];
	c->fota_pct = ni->xstate[NRC_CANOPY_NI_FOTA_PCT];
	c->fota_res = ni->xstate[NRC_CANOPY_NI_FOTA_RES];
	c->fota_reason = ni->xstate[NRC_CANOPY_NI_FOTA_REASON];
	c->fota_session = (uint16_t)(ni->xstate[NRC_CANOPY_NI_FOTA_SESSION] |
				     ni->xstate[NRC_CANOPY_NI_FOTA_SESSION + 1] << 8);
	c->ctrl_op = ni->xop;
	c->ctrl_res = ni->xres;
	c->caps_known = ni->xtail_len >= NRC_CANOPY_NI_CAPS_LEN;
	c->caps = c->caps_known ? ni->xtail[NRC_CANOPY_NI_CAPS] : 0;
	c->pin_known = ni->xtail_len >= NRC_CANOPY_NI_PIN_LEN;
	c->pin_flags = c->pin_known ? ni->xtail[NRC_CANOPY_NI_PIN_FLAGS] : 0;
	for (k = 0; k < 6; k++)
		c->pin_bssid[k] = c->pin_known ? ni->xtail[NRC_CANOPY_NI_PIN_BSSID + k] : 0;
}

/* ==========================================================================
 * Canopy FOTA: the node's receiver (api_canopy_fota.c, Canopy module)
 * ==========================================================================
 *
 * The image receiver of the tree FOTA (sample_wsio_tree's multi_role_fota.c
 * before it; the sender is the root's host - Canopy -
 * or the sample root), a part of the Canopy module (make
 * CONFIG_CANOPY; "Canopy module" above): its functions exist with it
 * only. The states, reasons and their names below are every build's - the
 * node identity carries them, a root names them for any node. Protocol
 * NRC_CANOPY_PROTO_FOTA (0x0002), its own RX callback and task ("canopy_fota");
 * not the application protocol (a chunk does not fit its frames). Byte 0 of
 * every payload is the type, multi-byte fields big-endian:
 *
 *   0x20 INFO   root -> all   session(2) len(4) chunk_size(2) chunks(2)
 *                             crc32(4) flags(1) id_len(1) id(id_len)
 *   0x21 CHUNK  root -> all / node   session(2) idx(2) len(2) data(len)
 *   0x22 END    root -> all / node   session(2) round(1) window_ms(2)
 *   0x23 NACK   node -> root  session(2) state(1) received(2) missing(2)
 *                             flags(1) n(1) n x (first(2) last(2)), n <= 32
 *   0x26 APPLY  root -> node  session(2) delay_s(2) spread_s(2) hop_step_s(1)
 *   0xA6 APPLY_ACK node -> root  session(2) result(1) delay_ms(4)
 *   0x27 ABORT  root -> all   session(2) (0: any)
 *
 * The image: the build's .bin (what goes at the firmware slot), 1024-byte
 * chunks, at most NRC_CANOPY_FOTA_MAX_CHUNKS; CRC-32 (zlib) over the whole
 * image. Not authenticated: the sender checks below stop a misconfigured
 * node or a second root, not a device that writes any SA.
 *
 * Senders (internal/api_canopy_fota_wire.h cfota_sender_ok()): INFO from the
 * tree's root only (the root the parent's IE names, else the last one named
 * in this boot, else the parent at hop 1), refused while no root is known
 * and a path source (Smart Connection) runs; CHUNK and END from the INFO's
 * sender only; APPLY and ABORT from the root or from the INFO's sender. No
 * path source ever ran: from any sender, as before (logged once). Refusals
 * are counted ("not from the root", nrc_canopy_fota_print()).
 *
 * INFO (a new session): the slot
 * is erased one 4 KB sector at a time on the task (chunks meanwhile are
 * dropped and NACKed later), a bitmap tracks chunks, each written when it
 * first arrives; with all in, the CRC-32 over the slot decides COMPLETE (or
 * FAILED: erase and collect again). END: a NACK after a random delay in
 * its window. APPLY: the ACK, then after the delay (the application's
 * policy may change it) nrc_fota_set_info() + nrc_fota_update_done() (a
 * reboot; the bootloader installs the image). A session nothing was heard
 * of for 15 min closes (a complete image stays appliable). While a session
 * runs, Smart Connection's improvement roams are held (a roam takes the
 * uplink for seconds). An INFO of the identity this node runs is answered
 * SAME (no collection) unless its flags say force.
 *
 * The application: the hooks below (every one optional), and the state /
 * result getters for its own reports. The node identity (api_wsio_tree.h)
 * carries the state and the last result as the module's bytes, which the
 * tree does not read; a requester gets them with nrc_canopy_node_info().
 */
/* its protocol: the module's number under the OUI (api_wsio.h keeps
 * 0x0002 reserved for it) */
#define NRC_CANOPY_PROTO		0x0002
#define NRC_CANOPY_PROTO_FOTA		NRC_CANOPY_PROTO
#define NRC_CANOPY_FOTA_CHUNK		1024
#define NRC_CANOPY_FOTA_MAX_CHUNKS	2048	/* the bitmap: 256 B */

/* the node's state */
enum {
	NRC_CANOPY_FOTA_IDLE = 0,		/* no session */
	NRC_CANOPY_FOTA_RECEIVING,	/* erasing the slot, or collecting chunks */
	NRC_CANOPY_FOTA_COMPLETE,		/* every chunk in, CRC ok: ready to apply */
	NRC_CANOPY_FOTA_APPLIED,		/* apply accepted, reboot pending */
	NRC_CANOPY_FOTA_FAILED,		/* CRC or flash error (collects again) */
	NRC_CANOPY_FOTA_SAME,		/* the image is the one running (no force) */
	NRC_CANOPY_FOTA_ST_MAX
};
/* a failure's reason */
enum {
	NRC_CANOPY_FOTA_FAIL_NONE = 0,
	NRC_CANOPY_FOTA_FAIL_CRC,		/* all chunks in, CRC wrong (collects again) */
	NRC_CANOPY_FOTA_FAIL_ERASE,	/* the slot's erase failed (session closed) */
	NRC_CANOPY_FOTA_FAIL_WRITE,	/* a chunk's flash write failed (repaired later) */
	NRC_CANOPY_FOTA_FAIL_TIMEOUT,	/* the session went idle before the image was in */
	NRC_CANOPY_FOTA_FAIL_ABORT,	/* the root's ABORT */
	NRC_CANOPY_FOTA_FAIL_MEMORY,	/* no heap for the bitmap */
	NRC_CANOPY_FOTA_FAIL_INSTALL,	/* APPLY: nrc_fota_set_info / update_done failed */
	NRC_CANOPY_FOTA_FAIL_MAX		/* 3 bits */
};
/* this boot's last result (nrc_canopy_fota_result(), the node info) */
#define NRC_CANOPY_FOTA_RES_NONE		0
#define NRC_CANOPY_FOTA_RES_COMPLETE	1
#define NRC_CANOPY_FOTA_RES_FAILED	2

typedef struct {
	/* the identity this node runs (NULL: the tree's, nrc_wsio_tree_set_identity()) */
	const char *(*fw_id)(void);
	/* the state changed (the task): the application's report / display */
	void (*state)(uint8_t st, uint8_t pct);
	/* a result: complete (ok), or failed with its reason at pct */
	void (*result)(bool ok, uint16_t session, uint8_t pct, uint8_t reason);
	/* the policy of an APPLY: the delay to use (delay_ms: the root's -
	 * delay + hop steps + spread), UINT32_MAX refuses it (the root hears
	 * "not complete"); NULL: the root's delay */
	uint32_t (*apply)(uint16_t session, uint32_t delay_ms);
	/* right before the install (the reboot follows): flush what must survive */
	void (*before_install)(void);
} nrc_canopy_fota_hooks_t;

/** Start the receiver (once; the tree's node part must be started: its STA
 *  vif, its root). hooks copied (NULL: none). NRC_FAIL: no memory. */
nrc_err_t nrc_canopy_fota_node_start(const nrc_canopy_fota_hooks_t *hooks);
/** The state and percent (0 / 0 before the start). */
void nrc_canopy_fota_get(uint8_t *st, uint8_t *pct);
/** The slot is being erased (RECEIVING, no chunk taken yet). */
bool nrc_canopy_fota_erasing(void);
/** This boot's last result: false none; else *res NRC_CANOPY_FOTA_RES_*. */
bool nrc_canopy_fota_result(uint16_t *session, uint8_t *res, uint8_t *pct, uint8_t *reason);
/** Smart Connection's improvement roams are held for a session here. */
bool nrc_canopy_fota_roam_held(void);
/** The receiver's state and counters on the console. */
void nrc_canopy_fota_print(void);
/** The names of a state / a reason (api_canopy_names.c: in every WSIO build,
 *  with the module or not - a root names them for any node). */
const char *nrc_canopy_fota_state_name(int st);
const char *nrc_canopy_fota_fail_name(int reason);

/* ==========================================================================
 * Canopy FOTA: the root's sender and loader (api_canopy_fota_tx.c)
 * ==========================================================================
 *
 * The other end of the receiver above, sample_wsio_tree's multi_role_fota.c
 * root side before it - the frames and the session unchanged. A part of the
 * Canopy module (INCLUDE_CANOPY_FOTA_TX: with CONFIG_CANOPY in
 * every build but the ATCMD WSIO root); its functions are declared always and
 * exist with it only (a call does not link without it).
 * The ATCMD root, whose host runs the FOTA (Canopy), builds without it.
 *
 * Self-contained: no application callback. Who is there is the tree's
 * table; what a node runs and its FOTA state are the SDK's own - its NACKs
 * and APPLY answers, and the node identity (nrc_wsio_tree_info_ex(): the
 * sender asks the nodes itself, quietly - a "census" - after an apply until
 * every target is back, and on a "status" / "missing" command). The sender
 * keeps one record per node it knows (16 B each), prints its own console
 * lines ("[CANOPY] fota: ..."; MACs, no board numbers), keeps the "apply all"
 * summary in NVS. An application polls the getters below (a display, its
 * own tables).
 *
 * The loader puts the image into the root's own FOTA slot: begin(len, crc)
 * erases the slot one 4 KB sector at a time, then numbered pieces are
 * written at the next offset, end checks length and CRC-32 and looks for the
 * image's identity ("\x01CANOPY-FWID:<id>" in the image, at most
 * NRC_CANOPY_FOTA_TX_ID_MAX - 1 characters). It answers on the console, the
 * lines a host loader reads: "FOTA LOAD READY max <n> erase <ms>
 * ms", "FOTA LD <seq> OK" / "FOTA LD <next> ERR <reason>", "FOTA LOAD OK
 * <len> crc <crc> id <id>", "FOTA LOAD FAIL <reason>". The console command
 * "load" takes the console UART's input itself from the end of the erase:
 * every line ":<seq> <crc32> <base64>" is a piece, ":END" the end, any other
 * line stops the load and runs as a command; the console's other output is
 * muted meanwhile (Smart Connection's log; an application mutes its own
 * lines while nrc_canopy_fota_tx_activity() says LOAD). Another feeder (a host
 * interface) calls begin / data / end.
 *
 * A session: the targets (the tree's table) get INFO x3, a wait for their
 * erase, a first pass (one group frame per chunk; or one copy per station,
 * or unicast per node), then rounds - END, every target's NACK in its
 * window, a broadcast pass of the missing chunks' union - and a unicast
 * repair per node. APPLY to the nodes deepest hop first, the root's own
 * install after them ("self", "all": once every target runs the image), the
 * result line, and before an "apply all" install the summary in NVS
 * (NRC_CANOPY_FOTA_TX_NVS_SUM) that answers after the root's own reboot.
 *
 * RAM: a few bytes in an image that never runs a FOTA command as the root.
 * The state (~0.9 KB) comes from the heap at the first command, the task
 * ("canopy_fota_tx", 4 KB stack) and its queue at the first command that needs
 * them, the node records with the first session or census, the console
 * loader's line buffers (2 KB) with the first console load.
 */

/* per node, the session's (the node entry's flags); a session's start
 * clears every node's, then sets TARGET on its targets */
#define NRC_CANOPY_FOTA_TX_FL_APPLIED	0x01	/* its APPLY was acknowledged */
#define NRC_CANOPY_FOTA_TX_FL_TARGET	0x02	/* a target of the session */
#define NRC_CANOPY_FOTA_TX_FL_SILENT	0x04	/* did not answer the last END */
#define NRC_CANOPY_FOTA_TX_FL_COMPLETE	0x08	/* complete (its NACK / its identity's result) */
#define NRC_CANOPY_FOTA_TX_FL_BOOTED	0x10	/* booted since the session start */
#define NRC_CANOPY_FOTA_TX_FL_REASON_SHIFT 5	/* bits 5-7: the last NRC_CANOPY_FOTA_FAIL_* */
#define NRC_CANOPY_FOTA_TX_FL_REASON	0xE0
#define NRC_CANOPY_FOTA_TX_FL_SESSION	(NRC_CANOPY_FOTA_TX_FL_APPLIED | NRC_CANOPY_FOTA_TX_FL_SILENT | \
					 NRC_CANOPY_FOTA_TX_FL_COMPLETE | NRC_CANOPY_FOTA_TX_FL_BOOTED | \
					 NRC_CANOPY_FOTA_TX_FL_REASON)

/* the session's tally against the target identity: per target complete
 * (flag, or running it), applied (running it), failed (a reason, not
 * complete), pending (the rest), acked (APPLY acknowledged); missing: nodes
 * (any) not running it */
typedef struct {
	uint16_t n, targets, complete, applied, failed, pending, missing, acked;
} nrc_canopy_fota_tx_tally_t;

/* nrc_canopy_fota_tx_activity() */
enum {
	NRC_CANOPY_FOTA_TX_ACT_NONE = 0,	/* no image loaded, nothing runs */
	NRC_CANOPY_FOTA_TX_ACT_IMAGE,	/* an image loaded */
	NRC_CANOPY_FOTA_TX_ACT_SEND,	/* a session or an apply runs */
	NRC_CANOPY_FOTA_TX_ACT_LOAD,	/* the loader runs (mute the console) */
	NRC_CANOPY_FOTA_TX_ACT_INSTALL,	/* the root's own install is due */
};

/** Start the sender: joined to the tree service (the census answers, the
 *  console's "canopy fota ..." on a root). Once, before the tree service
 *  starts; again is harmless. nrc_canopy_fota_tx_start() calls it. An
 *  application that never calls either links none of the sender. */
void nrc_canopy_fota_tx_init(void);
/** The root, at its start (or the first command does it): the protocol's
 *  RX; frames before the first command are dropped. Again (and every
 *  console command): the protocol taken back when another user of it (a
 *  root's host) has given it up - one that still holds it keeps it. */
nrc_err_t nrc_canopy_fota_tx_start(void);
/**
 * The console command ("canopy fota ..."), argv[0] the sub-command (argc 0:
 * "status"):
 *   load <len> <crc32> | start [pace_ms] [wait_s] [bcast|copies|ucast] [force] |
 *   apply all [wait_s] [delay_s] [spread_s] [hop_step_s] |
 *   apply [nodes|self|<mac>] [delay_s] [spread_s] [hop_step_s] | abort [nodes] |
 *   status [page] | missing
 * NRC_FAIL: refused (the line printed says why).
 */
nrc_err_t nrc_canopy_fota_tx_cli(int argc, char *argv[]);
/** The loaded image: true and its identity ("" none found), length, CRC
 *  (any may be NULL); false none loaded. */
bool nrc_canopy_fota_tx_image(const char **id, uint32_t *len, uint32_t *crc);
/** The current / last session (0 none since the boot). */
uint16_t nrc_canopy_fota_tx_session(void);
/** What runs: NRC_CANOPY_FOTA_TX_ACT_*. */
uint8_t nrc_canopy_fota_tx_activity(void);
/** The tally of the nodes the sender knows (zero before its first session
 *  or census). */
void nrc_canopy_fota_tx_tally(nrc_canopy_fota_tx_tally_t *t);
/** After the root's reboot from "apply all" (no session since, the target
 *  its own identity): the saved summary against the nodes known now -
 *  session, applied / targets, missing (the known nodes' plus saved
 *  entries not seen since the boot); false: none answers. */
bool nrc_canopy_fota_tx_persisted(uint16_t *session, uint16_t *applied, uint16_t *targets,
				uint16_t *missing);

#ifdef __cplusplus
}
#endif

#endif /* __NRC_API_CANOPY_H__ */
