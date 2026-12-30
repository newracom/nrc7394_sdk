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
 *
 */

/*
 * The application frames of the sample_wsio_tree nodes
 * (sdk/apps/sample_wsio_tree/wsio/multi_role_wsio_app.h): one type byte, then
 * the body.
 *
 *   0x03 LINKSTAT  node -> root   smartconn.LinkStatus protobuf
 *                                 (sample_smart_conn/nanopb/link_status.proto),
 *                                 plus field 15: the node's output (0 off, 1 on)
 *   0x05 CTRL      root -> node   op 0x01 SET <state> / 0x02 GET <flags>, seq (BE)
 *                  node -> root   op 0x81 ACK <state>, the request's seq
 *   0x06 EVENT     node -> root   0x01 REBOOT, boot count (BE), reset reason
 *
 * The node's output (MR_WSIO_CTRL_GPIO, GPIO 10 on the EVK) stands for a
 * light here: SET switches it, GET reads it, and every LINKSTAT carries it.
 * Another node application has frames of its own; replace this file.
 */

#ifndef __SMARTCONN_H__
#define __SMARTCONN_H__

#include <stdbool.h>
#include <stdint.h>

#define SC_T_LINKSTAT		0x03
#define SC_T_CTRL			0x05
#define SC_T_EVENT			0x06

#define SC_CTRL_OP_SET		0x01
#define SC_CTRL_OP_GET		0x02
#define SC_CTRL_OP_ACK		0x81
#define SC_CTRL_F_REPORT	0x01	/* GET: send a full LINKSTAT now */
#define SC_CTRL_F_NOACK		0x02	/* GET: no ACK (a broadcast report request) */

#define SC_FRAME_MAX		8

/* CTRL SET (light on / off) and GET (state; report: a LINKSTAT too). The
 * frame length, into buf of SC_FRAME_MAX bytes. */
int sc_ctrl_set (uint8_t *buf, uint16_t seq, bool on);
int sc_ctrl_get (uint8_t *buf, uint16_t seq, bool report);
/* the report request to every node (broadcast): no ACK, each node answers
 * after a random delay up to spread_ms, so the tree does not answer at once */
int sc_report_all (uint8_t *buf, uint16_t seq, uint16_t spread_ms);

/* What a frame from a node says */
typedef struct
{
	int type;				/* SC_T_*, or -1 */
	/* LINKSTAT */
	bool linkstat;
	int hop;
	int rssi;
	bool parent_valid;
	uint8_t parent[6];
	int light;				/* -1 not known, 0 off, 1 on (LINKSTAT field 15, CTRL ACK) */
	bool ver_valid;
	unsigned int ver[3];
	int candidates;
	/* CTRL ACK */
	bool ack;
	uint16_t seq;
	/* EVENT REBOOT */
	bool reboot;
	uint32_t boots;
} sc_info_t;

/* Decode data into info and a one-line description; the description of
 * anything else is the payload as text (printable) or hex. */
void sc_describe (const uint8_t *data, int len, sc_info_t *info, char *text, int size);
/* a frame this console sent, in words */
void sc_describe_tx (const uint8_t *data, int len, char *text, int size);

#endif /* __SMARTCONN_H__ */
