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
 * sample_wsio_tree test build: FOTA over WSIO (test only; the Canopy
 * FOTA cut down to the v13 framing and this app).
 * docs/wsio.md has the procedure. Both ends are the SDK's
 * Canopy module (api_canopy.h "Canopy module", make CONFIG_CANOPY): the
 * node's receiver with this build's hooks (multi_role_fota.c), the root's
 * sender and loader (INCLUDE_CANOPY_FOTA_TX: "smartconn fota" is
 * the SDK's "canopy fota"), which this build polls; without the module the
 * functions below are the stubs at the end (no FOTA, the state idle).
 *
 * Transport: WSIO protocol MR_FOTA_PROTO (0x0002, NRC_CANOPY_PROTO -
 * reserved for it), its own RX callbacks and tasks ("canopy_fota", "canopy_fota_tx"); not the
 * application protocol 0x0100 (a chunk does not fit its 400-byte frames).
 * Byte 0 of every payload is the type, multi-byte fields big-endian:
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
 * chunks, at most MR_FOTA_MAX_CHUNKS (the 4 MB flash's FOTA slot holds
 * 1,940 KB); CRC-32 (zlib) over the whole image. Not authenticated: a test
 * build only.
 */

#ifndef __MULTI_ROLE_FOTA_H__
#define __MULTI_ROLE_FOTA_H__

#include "nrc_sdk.h"
#include "api_canopy.h"

/* the node's receiver is the SDK's (api_canopy.h "Canopy FOTA"): the protocol,
 * the states and the reasons are its; the names here are this build's */
#define MR_FOTA_PROTO		NRC_CANOPY_PROTO_FOTA	/* 0x0002 */
#define MR_FOTA_CHUNK		NRC_CANOPY_FOTA_CHUNK
#define MR_FOTA_MAX_CHUNKS	NRC_CANOPY_FOTA_MAX_CHUNKS

/* a node's FOTA state (LINKSTAT field 16: state | percent << 8) */
enum {
	MR_FOTA_IDLE = NRC_CANOPY_FOTA_IDLE,
	MR_FOTA_RECEIVING = NRC_CANOPY_FOTA_RECEIVING,
	MR_FOTA_COMPLETE = NRC_CANOPY_FOTA_COMPLETE,
	MR_FOTA_APPLIED = NRC_CANOPY_FOTA_APPLIED,
	MR_FOTA_FAILED = NRC_CANOPY_FOTA_FAILED,
	MR_FOTA_SAME = NRC_CANOPY_FOTA_SAME,
	MR_FOTA_ST_MAX = NRC_CANOPY_FOTA_ST_MAX
};
/* the SDK's names (the node identity's: every build has them) */
static inline const char *multi_role_fota_state_name(int st)
{
	return nrc_canopy_fota_state_name(st);
}

/* a node's FOTA_FAILED event: why (EVENT byte 4, multi_role_wsio_app.h) */
enum {
	MR_FOTA_FAIL_NONE = NRC_CANOPY_FOTA_FAIL_NONE,
	MR_FOTA_FAIL_CRC = NRC_CANOPY_FOTA_FAIL_CRC,
	MR_FOTA_FAIL_ERASE = NRC_CANOPY_FOTA_FAIL_ERASE,
	MR_FOTA_FAIL_WRITE = NRC_CANOPY_FOTA_FAIL_WRITE,
	MR_FOTA_FAIL_TIMEOUT = NRC_CANOPY_FOTA_FAIL_TIMEOUT,
	MR_FOTA_FAIL_ABORT = NRC_CANOPY_FOTA_FAIL_ABORT,
	MR_FOTA_FAIL_MEMORY = NRC_CANOPY_FOTA_FAIL_MEMORY,
	MR_FOTA_FAIL_INSTALL = NRC_CANOPY_FOTA_FAIL_INSTALL,
	MR_FOTA_FAIL_MAX = NRC_CANOPY_FOTA_FAIL_MAX	/* fits MR_FOTA_FL_REASON (3 bits) */
};
/* this build's console says "-" for no reason, the SDK "none" */
static inline const char *multi_role_fota_fail_name(int reason)
{
	return reason == MR_FOTA_FAIL_NONE ? "-" : nrc_canopy_fota_fail_name(reason);
}

/* the status table's flags per node (struct multi_role_node.fota_fl), for
 * the current / last session, from the nodes' FOTA / REBOOT events (the
 * collector's own): the SDK sender's flag values (it keeps its own) */
#define MR_FOTA_FL_APPLIED	NRC_CANOPY_FOTA_TX_FL_APPLIED
#define MR_FOTA_FL_TARGET	NRC_CANOPY_FOTA_TX_FL_TARGET
#define MR_FOTA_FL_SILENT	NRC_CANOPY_FOTA_TX_FL_SILENT
#define MR_FOTA_FL_COMPLETE	NRC_CANOPY_FOTA_TX_FL_COMPLETE
#define MR_FOTA_FL_BOOTED	NRC_CANOPY_FOTA_TX_FL_BOOTED
#define MR_FOTA_FL_REASON_SHIFT	NRC_CANOPY_FOTA_TX_FL_REASON_SHIFT
#define MR_FOTA_FL_REASON	NRC_CANOPY_FOTA_TX_FL_REASON
#define MR_FOTA_FL_SESSION	NRC_CANOPY_FOTA_TX_FL_SESSION
#define MR_FOTA_REASON(fl)	(((fl) & MR_FOTA_FL_REASON) >> MR_FOTA_FL_REASON_SHIFT)

#if defined(INCLUDE_CANOPY)
/* once, at the role start: a node's receiver (its task, queue, the
 * protocol's RX); the root's sender's RX (its task and queue come with the
 * first "smartconn fota" command) */
nrc_err_t multi_role_fota_init(int role);

/* a node: its FOTA state and percent (LINKSTAT, EPD) */
void multi_role_fota_get(uint8_t *st, uint8_t *pct);
/* node: Smart Connection's improvement roams are held for a session here */
bool multi_role_fota_roam_held(void);
/* the EPD's FOTA line (node: its state; root: the sender's); returns a code
 * that changes with the state, *pct the percent */
uint8_t multi_role_fota_epd(char *o, size_t n, uint8_t *pct);

/* root: the loaded image's index in the status table's identities
 * (multi_role_col_fw_index()), 0 none */
uint8_t multi_role_fota_image_fw(void);
/* root: the identity nodes should run - the loaded image's, or with none
 * loaded the root's own (after "apply all" the root runs the image) - as a
 * status table index (0: unknown); the current / last session (0 none) */
uint8_t multi_role_fota_target_fw(void);
uint16_t multi_role_fota_session(void);
/* root, after its reboot from "apply all" (no session since, the target its
 * own identity): the summary saved before the install against the table
 * now - session, applied / targets, missing (the table's plus saved entries
 * not seen since the boot); false: none answers */
bool multi_role_fota_persisted(uint16_t *session, uint16_t *applied, uint16_t *targets,
			       uint16_t *missing);
/* root: the sender's tally (targets, running the target, nodes not running
 * it, APPLY acked); false: no sender (a node, a build without it) */
bool multi_role_fota_tally(uint16_t *targets, uint16_t *applied, uint16_t *missing,
			   uint16_t *acked);
/* root: the loader runs - the console's other output stays off */
bool multi_role_fota_loading(void);

/* "smartconn fota ..." (multi_role_wsio_cli.c) */
int multi_role_fota_cli(int argc, char *argv[]);

#else /* !INCLUDE_CANOPY: an image without the Canopy module */

#include "util_cmd.h"		/* CMD_RET_FAILURE */

static inline nrc_err_t multi_role_fota_init(int role)
{
	(void)role;
	return NRC_SUCCESS;
}

static inline void multi_role_fota_get(uint8_t *st, uint8_t *pct)
{
	*st = MR_FOTA_IDLE;
	*pct = 0;
}

static inline bool multi_role_fota_roam_held(void)
{
	return false;
}

static inline uint8_t multi_role_fota_epd(char *o, size_t n, uint8_t *pct)
{
	if (n)
		o[0] = '\0';
	*pct = 0;
	return 0;
}

static inline uint8_t multi_role_fota_image_fw(void)
{
	return 0;
}

static inline uint8_t multi_role_fota_target_fw(void)
{
	return 0;
}

static inline uint16_t multi_role_fota_session(void)
{
	return 0;
}

static inline bool multi_role_fota_persisted(uint16_t *session, uint16_t *applied,
					     uint16_t *targets, uint16_t *missing)
{
	(void)session;
	(void)applied;
	(void)targets;
	(void)missing;
	return false;
}

static inline bool multi_role_fota_tally(uint16_t *targets, uint16_t *applied,
					 uint16_t *missing, uint16_t *acked)
{
	*targets = *applied = *missing = *acked = 0;
	return false;
}

static inline bool multi_role_fota_loading(void)
{
	return false;
}

static inline int multi_role_fota_cli(int argc, char *argv[])
{
	(void)argc;
	(void)argv;
	nrc_usr_print("[MR] fota: not in this build (make CONFIG_CANOPY=y)\n");
	return CMD_RET_FAILURE;
}

#endif /* INCLUDE_CANOPY */

#endif /* __MULTI_ROLE_FOTA_H__ */
