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
 * sample_smart_conn, WSIO build (sample_wsio_tree): the application layer the
 * WSIO build adds to the vendor app - the root's status collector and CTRL
 * commands, a node's link status reports, CTRL output and reboot event -
 * started by the role start (multi_role_wsio.c).
 *
 * Transport: the vendor UDP API over WSIO (multi_role_wsio_comm.h): one protocol,
 * NRC_WSIO_PROTO_APP (0x0100), a 1-byte application type the UDP port
 * picks, then the body. Node <-> root, unicast, except the root's report
 * request (broadcast, below):
 *
 *   0x01 DIR       port 60000  directory (reserved)
 *   0x02 FOTA      port 60010  tree FOTA (reserved)
 *   0x03 LINKSTAT  port  5000  smartconn.LinkStatus protobuf (nanopb/link_status.proto)
 *   0x04 TIME      port  5001  host time distribution (reserved)
 *   0x05 CTRL      port  5002  root -> node SET / GET, node -> root ACK (below)
 *   0x06 EVENT     port  5003  node -> root, one-off events (below)
 *
 * LINKSTAT, CTRL and EVENT are sent and handled in this build; a frame of
 * any other type is counted and dropped (the reserved ones:
 * docs/sample_smart_conn_l2.md, "Open"). The SDK frame format is unchanged
 * (docs/wsio.md). The byte offsets below count the body (the type byte
 * before it is the transport's).
 *
 * LINKSTAT: the protobuf, then (relay / leaf of this build) one field
 * the shared .proto does not declare: field 15, varint, the node's CTRL
 * output state (0 off, 1 on). A decoder that does not know it skips it.
 * More fields after it (MR_LS_FIELD_* below), each skipped the same way by
 * a decoder that does not know it. With WSIO_LINKSTAT_ON_REQUEST (the
 * default, multi_role_report.c) a node sends nothing by itself: no LINKSTAT
 * but on a request (CTRL GET REPORT, the periodic mode), and no REBOOT or
 * FOTA EVENT - the boot (17 boots, 18 reset cause, 19 uptime, 21 firmware)
 * and the last FOTA result (16 state, 14 result) are the LINKSTAT's; the
 * attach is the tree service's report.
 *
 * CTRL (4 bytes; a longer body is accepted, the rest ignored):
 *   byte 0    op: 0x01 SET, 0x02 GET, 0x81 ACK
 *   byte 1-2  seq, big-endian (the root's; an ACK repeats it)
 *   byte 3    SET: state (0 off, 1 on); GET: flags (MR_CTRL_F_*);
 *             ACK: the node's state after the request; RMODE (0x13): the
 *             report mode (MR_RMODE_*), byte 4 flags
 * A SET or a GET without MR_CTRL_F_NOACK is answered with one ACK to its
 * sender. Unicast, except the root's "report now" GET after a fast connect
 * restore (broadcast, which every relay also re-sends on its SoftAP,
 * REPORT | NOACK). That one GET carries 2 more bytes (6 bytes):
 *   byte 4-5  spread, ms, big-endian: a node answers after a random delay
 *             in 0 .. spread (0, or a 4-byte GET from an older root:
 *             MR_WSIO_REFILL_SPREAD_MS; capped at MR_WSIO_REFILL_SPREAD_MAX_MS)
 * An older node ignores them (a longer body is accepted).
 *
 * EVENT (6 bytes; a longer body is accepted, the rest ignored). REBOOT and
 * the FOTA kinds only with WSIO_LINKSTAT_ON_REQUEST 0 (an older node's);
 * the diagnostics' answers always:
 *   byte 0    kind: 0x01 REBOOT (once per boot, before the first report)
 *   byte 1-4  boot count, big-endian (0: not known)
 *   byte 5    reset reason (0: not known; the test build sends the PMC boot
 *             reason bits, drv_get_boot_reason(): 0x01 power-on, 0x02
 *             watchdog, 0x10 software reset, ...)
 *   test build, REBOOT only: byte 6 id_len, byte 7.. the firmware identity
 *             (multi_role_fw_id()) - the root attributes an applied FOTA
 *             to the reboot
 * Test build, FOTA kinds (6 bytes, docs/wsio.md):
 *   byte 0    kind: 0x02 FOTA_COMPLETE (image in, CRC ok), 0x03 FOTA_FAILED
 *   byte 1-2  the FOTA session, big-endian
 *   byte 3    percent received
 *   byte 4    FAILED: reason, MR_FOTA_FAIL_* (multi_role_fota.h); else 0
 *   byte 5    the node's FOTA state after it, MR_FOTA_*
 * Test build, field diagnostics: the answers to CTRL SCINFO / SIGMIN / STAT
 * (below); byte 1-2 the request's seq, big-endian, multi-byte fields
 * big-endian, "i8" signed:
 *   0x04 SCINFO (23 + 11 x n bytes): byte 3 flags (MR_SCI_F_*), 4 hop (i8,
 *        -1 none), 5 the parent link's RSSI (i8, -128 detached), 6-11 the
 *        parent BSSID (0 detached), 12 the parent's path_q (i8, 127 the root,
 *        -128 not heard), 13 the path_q this node advertises (i8), 14-15 the
 *        path score through the parent (i16, MR_SCI_SCORE_NONE not known),
 *        16 sig_min (i8), 17 sig_margin, 18 hyst, 19 hop_cost, 20 neighbors
 *        in the last listen, 21 the last score decision's age, s (255: older
 *        or none), 22 n: the best other candidates by score (at most
 *        MR_SCI_CAND), then per candidate BSSID (6), RSSI (i8, as scored),
 *        path_q (i8), its advertised hop (i8), score (i16)
 *   0x05 SIG (7 bytes): byte 3 result (MR_SIG_RES_*), 4 sig_min now (i8),
 *        5 sig_margin, 6 where sig_min comes from: 0 built-in, 1 NVS
 *   0x06 STAT (37 bytes): byte 3 flags (0x01 connected), 4-7 uptime s, 8-11
 *        free heap B, 12-15 minimum-ever free heap B, 16-19 boot count, 20
 *        reset cause (as REBOOT), 21 hop (i8), 22 uplink RSSI (i8, -128 not
 *        connected), 23-24 roams this boot, 25-26 reconnects this boot,
 *        27-28 uplink losses this boot, 29-30 ... of them silent (no
 *        deauth / disassoc heard: the beacon monitor's), 31-32 the last
 *        loss's 802.11 reason (0 none heard), 33-36 the last loss, uptime s
 *        (0xFFFFFFFF none this boot); counts saturate at 0xFFFF
 *        then 12 more (49 bytes; a decoder of 37 reads on): the relay
 *        down-forward slot (CTRL FSLOT) - byte 37
 *        flags (MR_STAT_FS_*), 38-39 the most a frame went out behind its
 *        due time, ms, 40-41 the average, ms, 42-43 the longest a frame
 *        was held, ms, 44-45 frames held, 46-47 of them sent early (the
 *        queue full), 48 the deepest the queue got (all since the boot)
 *   0x07 NBR (3 + the block): the answer to CTRL NBR, in every build; byte
 *        3.. the neighbor block with the path scores (api_wsio_tree.h
 *        nrc_wsio_tree_nbr_block(), at most nbr_n entries, the short BSSIDs
 *        relative to the node's STA MAC; byte 3 n 0: none heard or nbr_n 0)
 *
 * Files (wsio/): multi_role_wsio_app.c RX and task, multi_role_report.c a node's reporter,
 * multi_role_ctrl.c CTRL (a node's output, the root's command runner),
 * multi_role_collector.c the root's status collector (model: decoded fields, table, node
 * states, events) and multi_role_collector_print.c its console sink, multi_role_wsio_cli.c "smartconn";
 * multi_role_wsio_app_i.h what they share.
 */

#ifndef __MULTI_ROLE_WSIO_APP_H__
#define __MULTI_ROLE_WSIO_APP_H__

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "wsio_node.h"		/* wsio_role.h, wifi_config.h */
#include "multi_role_wsio_comm.h"
#include "link_status_push_client.h"	/* UDP_STATUS_SERVER_IP_STR / _PORT */

#define MR_WSIO_PROTO			MR_COMM_PROTO

/* the application types (multi_role_wsio_comm.h) and the ports that send them */
#define MR_WSIO_T_LINKSTAT	MR_COMM_T_LINKSTAT
#define MR_WSIO_T_CTRL		MR_COMM_T_CTRL
#define MR_WSIO_T_EVENT		MR_COMM_T_EVENT
#define MR_WSIO_PORT_LINKSTAT	UDP_STATUS_SERVER_PORT	/* link_status_push_client.h */
#define MR_WSIO_PORT_CTRL		MR_COMM_PORT_CTRL
#define MR_WSIO_PORT_EVENT	MR_COMM_PORT_EVENT
/* where a node's reports go: the vendor's status server, the tree root */
#define MR_WSIO_SERVER		UDP_STATUS_SERVER_IP_STR

/* CTRL body */
#define MR_CTRL_LEN		4
#define MR_CTRL_OP_SET		0x01
#define MR_CTRL_OP_GET		0x02
#define MR_CTRL_OP_ACK		0x81
/* test build (docs/wsio.md): answered with an ACK
 * first, then the node acts; byte 3 is 0. No NOACK flag: sent to every node
 * (group addressed, a reliable broadcast) they act all the same, without the
 * ACK - a broadcast is never ACKed (multi_role_ctrl.c ctrl_handler()) */
#define MR_CTRL_OP_REBOOT	0x10	/* reboot (1..3 s after the ACK) */
#define MR_CTRL_OP_CLEAN	0x11	/* the clean-boot procedure, then reboot */
/* CLEAN byte 3: the procedure and no reboot - what it erased stays erased
 * until the next boot (a power cycle of the tree). An older node ignores
 * byte 3: it reboots. */
#define MR_CTRL_CLEAN_F_NOREBOOT	0x01
#define MR_CTRL_OP_FIND		0x12	/* byte 3: 1 the EPD's find mark on, 0 off */
#define MR_CTRL_F_REPORT	0x01	/* GET: send a full LINKSTAT */
#define MR_CTRL_F_NOACK		0x02	/* GET: no ACK */
/* SET byte 4, optional flags: MR_CTRL_F_NOACK - the state applied, no ACK
 * (the broadcast form: a whole tree switched without 200 ACKs; unicast too).
 * Absent or the bit clear: ACKed as before. A node before it ignores the
 * byte and ACKs. */
/* GET with REPORT: the report at once, no random spread nor de-dup (a host's
 * unicast poll). An older node takes REPORT | NOACK | NOW as the broadcast
 * report request: it answers within MR_WSIO_REFILL_SPREAD_MS. */
#define MR_CTRL_F_NOW		0x04
/* the node's report mode (byte 3, MR_RMODE_*), not the output - SET's byte 3
 * is the output on every node, an older one turns it on for any non-zero
 * value, so the mode has an op of its own (an older node counts it unknown
 * and does not ACK). byte 4, optional: MR_CTRL_F_NOACK (a broadcast, sent
 * twice: a node takes one seq from one sender once within
 * MR_WSIO_REFILL_DEDUP_MS) */
#define MR_CTRL_OP_RMODE	0x13
#define MR_CTRL_SPREAD_LEN	2	/* the report request's spread (byte 4-5) */
/*
 * test build, field diagnostics: each answered with an EVENT of its own
 * (SCINFO, SIG, STAT, below) and, unless byte 4 says MR_CTRL_F_NOACK, an
 * ACK at once:
 *   byte 3    SIGMIN: sig_min, i8 dBm, MR_SIGMIN_LO..MR_SIGMIN_HI, applied
 *             at once and saved to NVS sc_sig_min (0: the built-in value,
 *             the key deleted; out of range: nothing changes, the SIG
 *             answer carries the value in use; a broadcast - NOACK, or one
 *             that came to every node: nothing changes, MR_SIG_RES_RO, one
 *             node at a time as CFG's sig_min); SCINFO / STAT: 0
 *   byte 4    flags, optional: MR_CTRL_F_NOACK (the broadcast form)
 *   byte 5    jitter, s, optional: the EVENT goes after a delay in 0 ..
 *             jitter picked from the node's MAC, so a tree asked at once does
 *             not answer at once (absent: none - with NOACK MR_DIAG_JITTER_S)
 * One seq from one sender is taken once within MR_WSIO_REFILL_DEDUP_MS (a
 * copy from another path, a retry): its ACK again, not the action or the
 * EVENT. An older node counts the op unknown (no ACK, no EVENT).
 */
#define MR_CTRL_OP_SCINFO	0x14	/* the path score view ("scscore") */
#define MR_CTRL_OP_SIGMIN	0x15
#define MR_CTRL_OP_STAT		0x16	/* heap, boots, uplink losses, uptime */
#define MR_CTRL_DIAG_LEN	6
/*
 * test build: the relay down-forward slot of a FOTA
 * (nrc_wsio_tree_fslot_set(): the FOTA protocol's group frames re-sent
 * (k_self - k_parent) x slot_ms after they came), unicast, always ACKed:
 *   byte 3    k_self (1..n; 0 with n 0: clear)
 *   byte 4    k_parent (0: the root)
 *   byte 5    n, the slots handed out
 *   byte 6-7  slot_ms, big-endian
 *   byte 8-9  TTL, s, big-endian (0: 3600)
 *   byte 10   flags, optional (a 10-byte body: 0):
 *             NRC_WSIO_TREE_FSLOT_F_GROUP the frames the slot re-sends go
 *             as group frames - one group frame, not a copy per child; per
 *             frame (NRC_WSIO_TXF_GROUP, api_wsio.h): bcmc_as_uni and the
 *             SoftAP's other group frames are not touched;
 *             NRC_WSIO_TREE_FSLOT_F_LEVEL (0x02) a level-slot session
 *             instead of a relay slot (api_wsio_tree.h "level slots"): bytes 3-5
 *             not used (a node before LEVEL takes 0/0/0 as the clear and
 *             ACKs no LEVEL flag), byte 6-7 W ms (1..500); the reliable
 *             broadcast on for the TTL - every node that is to take the
 *             frames, leaf or relay, gets one
 *   byte 11   group MCS, optional (a 10/11-byte body: 0): the SoftAP's
 *             group MCS while the slot is set (nrc_wsio_tree_fslot_set_ex(),
 *             modem-global; the one found is put back when it ends) -
 *             0 none (one an earlier set made is undone), 1..7 or 10
 *             that MCS, MR_FSLOT_MCS0 MCS 0; another value: result RANGE
 * The ACK (MR_CTRL_FSLOT_ACK_LEN) carries the result after the 4 bytes:
 *   byte 4    MR_CTRL_OP_FSLOT, 5 result (NRC_WSIO_TREE_FSLOT_*), 6 k_self,
 *   7 k_parent, 8 n, 9-10 slot_ms, 11-12 s left, 13 flags, 14 group MCS
 *   as byte 11 (all as now in force; 0s: none; a level session: byte 6 the
 *   node's hop, i8, 7-8 0, 9-10 W). A retry of the same seq
 *   sets the same again. A node before byte 11 ignores it and ACKs 14
 *   bytes.
 * An older node counts the op unknown (no ACK).
 */
#define MR_CTRL_OP_FSLOT	0x17
#define MR_CTRL_FSLOT_LEN	10
#define MR_CTRL_FSLOT_ACK_LEN	15
/*
 * test build (make WSIO_TEST_CMDS=1): root only - the node joins the root
 * directly and stays there (smart_connection_test_root_only()), the tree
 * FOTA'd by the root's group frames alone; a FOTA apply's reboot ends it and
 * drops the fast connect record to the root (the new image finds its parent
 * by the tree's rules):
 *   byte 3    minutes (0: off now)
 *   byte 4    flags, optional: MR_CTRL_F_NOACK (the broadcast form)
 *   byte 5    floor, i8 dBm, optional (0: none): a node that does not hear
 *             the root at it or better keeps its tree
 *   byte 6-7  spread, s, big-endian, optional (0: MR_ROOTJOIN_SPREAD_S): the
 *             join at a random point of it
 * The ACK (MR_CTRL_ROOTJOIN_ACK_LEN): byte 4 MR_CTRL_OP_ROOTJOIN, byte 5 1
 * on, 0 off. A build without it counts the op unknown (no ACK).
 */
#define MR_CTRL_OP_ROOTJOIN	0x18
#define MR_CTRL_ROOTJOIN_ACK_LEN	6
#define MR_ROOTJOIN_SPREAD_S	60
/*
 * The node's report settings (a host compares poll and periodic reports
 * over a tree): applied at once and saved - the mode in NVS MR_NVS_RMODE,
 * the period as the tree setting report_period_s - over the build's
 * (WSIO_REPORT_PERIODIC, report_period_s) from the next boot on too:
 *   byte 3    the mode, MR_RMODE_* (MR_RCFG_QUERY: nothing changes)
 *   byte 4    flags, optional: MR_CTRL_F_NOACK
 *   byte 5-6  the period, s, big-endian, optional (0: kept),
 *             MR_RCFG_PERIOD_MIN_S..MR_RCFG_PERIOD_MAX_S
 *   byte 7    the neighbors a node reports, optional (absent or
 *             MR_RCFG_NBR_KEEP: kept), 0..NRC_WSIO_TREE_NBR_MAX - the tree setting
 *             nbr_n, saved: the periodic LINKSTAT's field MR_LS_FIELD_NBR, the
 *             NBR answer and the SDK node info's neighbors (api_wsio_tree.h)
 * The ACK (MR_CTRL_RCFG_ACK_LEN): byte 4 MR_CTRL_OP_RCFG, byte 5 the
 * result (MR_RCFG_RES_*), byte 6 the mode in force, byte 7-8 the period in
 * force, s, byte 9 the neighbors in force (a node before byte 7 ends at
 * byte 8). The CTRL RMODE still switches the mode until the next boot. An
 * older node counts the op unknown (no ACK).
 */
#define MR_CTRL_OP_RCFG		0x19
#define MR_CTRL_RCFG_ACK_LEN	10
#define MR_RCFG_NBR_KEEP	0xff
/*
 * The neighbors now (a host's refresh of one node; the poll's are the SDK
 * node info's, the periodic mode's the LINKSTAT's): unicast, answered with
 * EVENT NBR (below) at once and, unless byte 4 says MR_CTRL_F_NOACK, an
 * ACK:
 *   byte 3    0
 *   byte 4    flags, optional: MR_CTRL_F_NOACK
 * One seq from one sender is taken once within MR_WSIO_REFILL_DEDUP_MS. An
 * older node counts the op unknown (no ACK, no EVENT).
 */
#define MR_CTRL_OP_NBR		0x1a
/*
 * The tree settings of a relay / leaf (api_wsio_tree.h "Saved settings", the
 * keys of "wsio cfg" by their id) and a few values this start set (the
 * status ids MR_CFG_ST_*, GET only; MR_CFG_NV_* GET and SET):
 *   byte 3    MR_CFG_GET or MR_CFG_SET
 *   byte 4    flags: MR_CTRL_F_NOACK (the broadcast form)
 *   byte 5    jitter, s: the EVENT after a delay in 0 .. jitter picked from
 *             the node's MAC (0: none - with NOACK MR_DIAG_JITTER_S)
 *   byte 6..  the items, at most MR_CFG_ITEMS_MAX: GET an id each; SET an id
 *             and its value, i32 big-endian (MR_CFG_SET_ITEM_LEN). A GET
 *             without items: every key of the node's scope, then every
 *             status id (one node's request only: with NOACK refused,
 *             MR_CFG_REQ_BAD - every node's whole table at once)
 * More items, a SET item cut short or another byte 3: the whole request
 * refused (MR_CFG_REQ_*), nothing applied, no EVENT. A SET is the console's
 * "wsio cfg <key> <v>" (nrc_wsio_tree_cfg_write(): range, applied now or at
 * the next start, saved). Answered with an ACK (MR_CTRL_CFG_ACK_LEN: byte 4
 * MR_CTRL_OP_CFG, 5 MR_CFG_REQ_*, 6 the items) unless NOACK, and when taken
 * with EVENT CFG (below), built when it goes: the values then. The broadcast
 * form (NOACK, the root's ff:ff:ff:ff:ff:ff - and a request that came to
 * every node without the flag, group addressed or in a reliable broadcast:
 * taken as if it had it, multi_role_wsio_rx_broadcast()): a SET is applied with no
 * answer at all - but the keys that go to one node at a time only
 * (multi_role_ctrl.c s_cfg_unicast[], MR_CFG_NV_FAST_CONNECT: not written,
 * the node's log says); a GET is answered by EVENT CFG after the jitter (each node
 * at its slot, MR_DIAG_JITTER_S when byte 5 is 0). The sender is checked as
 * every CTRL's is (the tree's root), not authenticated: a device inside the
 * network writes these settings, into NVS. One request pending: a
 * newer one before its EVENT went replaces it. One seq from one sender is
 * taken once within MR_WSIO_REFILL_DEDUP_MS. An older node counts the op
 * unknown (no ACK, no EVENT).
 */
#define MR_CTRL_OP_CFG		0x1b
#define MR_CTRL_CFG_LEN		6	/* the header, the items after it */
#define MR_CTRL_CFG_ACK_LEN	7
#define MR_CFG_GET		1
#define MR_CFG_SET		2
#define MR_CFG_SET_ITEM_LEN	5
#define MR_CFG_ITEMS_MAX	32
/* the ACK's byte 5 */
#define MR_CFG_REQ_OK		0	/* taken: EVENT CFG follows (a broadcast SET: none) */
#define MR_CFG_REQ_TOOMANY	1	/* more than MR_CFG_ITEMS_MAX items */
#define MR_CFG_REQ_BAD		2	/* byte 3 not GET / SET, a SET item cut short, a
					 * NOACK GET without items */
/* per item (EVENT CFG) */
#define MR_CFG_RES_LIVE		0	/* SET applied now and saved; GET: in force */
#define MR_CFG_RES_NEXT		1	/* a start key: SET saved, at the next start (the
					 * role's, a reboot); GET: what that start takes */
#define MR_CFG_RES_RANGE	2	/* SET out of the key's range: nothing changed */
#define MR_CFG_RES_KEY		3	/* no such id, or not of this node's scope (a root key) */
#define MR_CFG_RES_NVS		4	/* SET applied (a live key), the NVS write failed */
#define MR_CFG_RES_RO		5	/* not written remotely, or not by a broadcast
					 * (multi_role_ctrl.c s_cfg_ro[], s_cfg_unicast[];
					 * beacon_loss_min_ms 0; 0x8a), or a SET of a
					 * status id (0x80..0x88) */
#define MR_CFG_RES_NOMEM	6
#define MR_CFG_RES_NA		7	/* a status id with no value now (value 0) */
/* the status ids, GET only (value i32; 0x80..0x88) */
#define MR_CFG_ST_BASE		0x80
#define MR_CFG_ST_BMT		0x80	/* uplink beacon-loss detection, beacons (0 off) */
#define MR_CFG_ST_PARENT_BI	0x81	/* the parent's beacon interval, TU, as the uplink has it */
#define MR_CFG_ST_RELAY_BI	0x82	/* own relay SoftAP's beacon interval, TU (NA: a leaf) */
#define MR_CFG_ST_BCN_MAX_MS	0x83	/* the longest beacon gap the node sizes its waits
					 * from, ms: tree BI (own relay BI if longer) + the
					 * relay offset span (nrc_wsio_tree_bcn_period_max_ms()) */
#define MR_CFG_ST_BI_OFS_MAX	0x84	/* that relay offset span, TU */
#define MR_CFG_ST_FAST_CONNECT	0x85	/* fast connect on the joins, 0 / 1 */
#define MR_CFG_ST_BSS_MAX_IDLE	0x86	/* own relay SoftAP's BSS max idle, s (NA: a leaf) */
#define MR_CFG_ST_PARENT_IDLE	0x87	/* the BSS max idle the parent gave, 1000 TU (NA: none,
					 * not connected; api_wifi.h nrc_wifi_get_bss_max_idle()) */
#define MR_CFG_ST_PARENT_BCN_MS	0x88	/* since the parent's last beacon with the tree's IE, ms
					 * (NA: none since this association) */
/* the node's own settings outside the tree's table (wsio_node.h
 * wsio_node_nv_*()): GET the saved one with result NEXT (-1: none saved,
 * the build's); a SET of 0x89 (one node's request, not a broadcast) saves it
 * for the next boot (result NEXT; -1 erases the key: the build's again), a
 * SET of 0x8a is not taken (MR_CFG_RES_RO: the node's console writes it) */
#define MR_CFG_NV_FAST_CONNECT	0x89	/* fast connect on the joins, 0 / 1 */
#define MR_CFG_NV_MAX_NUM_STA	0x8a	/* the relay SoftAP's children at most, 1..MAX_STA */
#define MR_CFG_ST_N		11	/* 0x80.. in all, every one in a GET without items */
#define MR_RCFG_QUERY		0xff
#define MR_RCFG_PERIOD_MIN_S	30
#define MR_RCFG_PERIOD_MAX_S	3600
#define MR_RCFG_RES_OK		0	/* in force and saved */
#define MR_RCFG_RES_RANGE	1	/* a mode or a period out of range: nothing changed */
#define MR_RCFG_RES_NVS		2	/* in force, not saved */
#define MR_FSLOT_MCS0		0x80	/* byte 11: MCS 0 */
#define MR_DIAG_JITTER_S	20
#define MR_SIGMIN_LO		WSIO_SC_SIG_MIN_LO	/* -95 */
#define MR_SIGMIN_HI		WSIO_SC_SIG_MIN_HI	/* -50 */

/* EVENT body */
#define MR_EVENT_LEN		6
#define MR_EVENT_REBOOT		0x01
#define MR_EVENT_FOTA_COMPLETE	0x02	/* test build */
#define MR_EVENT_FOTA_FAILED	0x03	/* test build */
#define MR_EVENT_SCINFO		0x04	/* test build, the CTRL diagnostics' answers */
#define MR_EVENT_SIG		0x05
#define MR_EVENT_STAT		0x06
#define MR_EVENT_NBR		0x07
/* CTRL CFG's answer: byte 3 MR_CFG_GET / _SET, 4 n, then n items of
 * MR_EVENT_CFG_ITEM_LEN - id, result (MR_CFG_RES_*), the value in force
 * (i32 big-endian; the OUI in its 3 low bytes; 0 with RES_KEY / RES_NA) -
 * in the request's order */
#define MR_EVENT_CFG		0x08
#define MR_EVENT_CFG_LEN	5
#define MR_EVENT_CFG_ITEM_LEN	6
#define MR_EVENT_NBR_LEN	3	/* + the neighbor block */
#define MR_EVENT_SCINFO_LEN	23	/* + 11 per candidate */
#define MR_EVENT_SCI_CAND_LEN	11
#define MR_EVENT_SIG_LEN	7
#define MR_EVENT_STAT_LEN	37
#define MR_EVENT_STAT_FSLOT_LEN	12	/* the relay slot after the 37 */
#define MR_STAT_FS_ACTIVE	0x01	/* STAT byte 37: a slot is set */
#define MR_STAT_FS_GROUP	0x02	/* ... with GROUP */
#define MR_SCI_CAND		3
#define MR_SCI_SCORE_NONE	(-32768)
/* SCINFO byte 3 */
#define MR_SCI_F_CONNECTED	0x01	/* an uplink (Smart Connection not detached) */
#define MR_SCI_F_DECISION	0x02	/* a parent decision by score was made */
#define MR_SCI_F_LATEST		0x04	/* ... by the last selection */
#define MR_SCI_F_MOVE		0x08	/* ... and it says move */
#define MR_SCI_F_HELD		0x10	/* improvement roams held (a FOTA session) */
/* SIG byte 3 */
#define MR_SIG_RES_OK		0	/* applied and saved */
#define MR_SIG_RES_RANGE	1	/* out of range: nothing changed */
#define MR_SIG_RES_NVS		2	/* applied, the NVS write failed */
#define MR_SIG_RES_NOSC		3	/* no Smart Connection in this build */
#define MR_SIG_RES_RO		4	/* a broadcast: nothing changed (one node at a time) */

/* the LINKSTAT fields the shared .proto does not declare (above), each a
 * varint as "optional uint32" encodes it; a decoder without them skips them */
#define MR_LS_FIELD_FOTA_RES	14	/* the last FOTA result this boot: session |
					 * failed << 16 | reason << 17 (MR_FOTA_FAIL_*,
					 * 3 bits); absent: none (test build) */
#define MR_LS_FIELD_CTRL	15
#define MR_LS_FIELD_SENT	23	/* this report's number since the boot (1, 2, ...;
					 * a send that failed does not use one) */
#define MR_LS_FIELD_ROAM_B	24	/* uplink roams, this boot (at most 0xFFFF) */
#define MR_LS_FIELD_ROAM_T	25	/* ... over all boots */
#define MR_LS_FIELD_RC_B	26	/* uplink reconnects, this boot */
#define MR_LS_FIELD_RC_T	27	/* ... over all boots */
#define MR_LS_FIELD_RMODE	28	/* the report mode, MR_RMODE_* */
#define MR_LS_FIELD_RPERIOD	29	/* the periodic report's period, s (CTRL RCFG) */
/* bytes, the periodic (brief) report only: the neighbor block without the
 * scores (api_wsio_tree.h nrc_wsio_tree_nbr_block(), nbr_n entries; absent: nbr_n
 * 0 or none heard). A full report has them in field 6 (candidates). */
#define MR_LS_FIELD_NBR		30

/* a node's report mode (CTRL MR_CTRL_OP_RMODE; the build's at every boot,
 * multi_role_wsio_app_i.h WSIO_REPORT_PERIODIC): periodic - every
 * MR_WSIO_REPORT_PERIOD_MS and on a change -; poll - no periodic report, a
 * full one on each GET with REPORT, an attach or a change. RMODE: not saved;
 * RCFG: saved. */
#define MR_RMODE_PERIODIC	0
#define MR_RMODE_POLL		1
/* ... and those of the 200-node test build (docs/wsio.md):
 * varint unless noted */
#define MR_LS_FIELD_FOTA	16	/* FOTA state | percent << 8 (multi_role_fota.h) */
#define MR_LS_FIELD_BOOTS	17	/* boot count (NVS sc_boots) */
#define MR_LS_FIELD_RST		18	/* last reset cause, PMC boot reason bits */
#define MR_LS_FIELD_UPTIME	19	/* uptime, s */
#define MR_LS_FIELD_BOARD	20	/* board number (NVS epd_no / e-tag ID), 0 none */
#define MR_LS_FIELD_FW		21	/* bytes: the firmware identity, "<hash>-<tag>" */
#define MR_LS_FIELD_HEAP	22	/* minimum-ever free heap, KB */

/* the WSIO role this node runs (wsio_role.h) */
#define MR_WSIO_IS_ROOT(role)	((role) == WSIO_ROLE_SOFTAP)

/*
 * The application layer: the RX handlers of LINKSTAT / CTRL / EVENT, the
 * root's status collector and CTRL commands or a node's link status
 * reporter, CTRL output and reboot event, and the "smartconn" console
 * command. Once, at the role's start
 * (multi_role_wsio.c; root: tree service running; node: uplink started).
 * sta_vif: the uplink (-1 on the root).
 */
nrc_err_t multi_role_wsio_start(int role, int sta_vif);

/* the uplink's events (nrc_wsio_tree_node_tick(), on the node task: multi_role_wsio.c) */
void multi_role_wsio_uplink_event(nrc_wsio_tree_event_t ev, const nrc_wsio_tree_evt_info_t *info);

/* Provisioning of a relay / leaf (multi_role_wsio.c; "smartconn prov
 * begin|end"): begin stops Smart Connection, a relay's SoftAP (its children
 * deauthenticated first) and the uplink; the settings change meanwhile (the
 * application's: SSID, password, WPS PBC); end starts the role again with
 * them. Requests to the node task; NRC_FAIL on the root. */
nrc_err_t app_provision_begin(void);
nrc_err_t app_provision_end(void);
bool app_provisioning(void);

/* the boot count saved so far (NVS "sc_boots", not counted; 0 without NVS):
 * the role start's spread seed, before multi_role_boot_count() runs */
uint32_t multi_role_boot_count_saved(void);

#endif /* __MULTI_ROLE_WSIO_APP_H__ */
