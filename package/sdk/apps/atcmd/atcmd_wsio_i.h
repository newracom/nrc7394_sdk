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
 * The WSIO AT commands' shared part (atcmd_wsio*.c): the root's state, the
 * event queue, the helpers. Private to the WSIO AT commands.
 */

#ifndef __ATCMD_WSIO_I_H__
#define __ATCMD_WSIO_I_H__

#include "api_smart_conn.h"
#include "api_wsio_tree.h"

#if defined(SUPPORT_NVS_FLASH)
#include "nvs.h"
#endif

/*
 * The root SoftAP profile, as sample_wsio / sample_wsio_tree run their
 * root (sample_wsio_tree/wsio/wsio_node.c): the tree beacon interval, which every
 * node of the tree has to share (4000 TU, the samples'), DTIM 1, no short beacon,
 * max_num_sta up to the build's MAX_STA, and - with the many-station profile
 * (NRC_AP_RATE_CONTROL 0) - no rate control state per station, a fixed MCS.
 * The BSS max idle is the AT SoftAP's (AT+WBSSMAXIDLE; by default the
 * many-station profile's, 300 s x 3, as the samples' root).
 */
#define WSIO_BEACON_INTERVAL_TU		4000
#define ATCMD_WSIO_DTIM_PERIOD		1
/* MCS 0 at the channel's width: on a 4 MHz tree 1.35 Mb/s against MCS 10's
 * 0.15 (1 MHz, repeated) - with MCS 10 the root's TX pool ran dry in a whole
 * tree's power-loss recovery (AT+WMCS changes it at run time) */
#define ATCMD_WSIO_MCS				0
/* the beacons: the tree setting bcn_mcs_root (AT+WSIOCFG, default MCS 0) at
 * 1 MHz on the primary (api_wifi.h nrc_wifi_set_beacon_bw_1m()) - MCS 0
 * takes half the airtime of MCS 10 for ~3 dB less reach; at the channel's
 * 4 MHz it would be ~9 dB less (atcmd_wsio.c _atcmd_wsio_root_rate()) */
#if defined(MAX_STA) && MAX_STA < 255
#define ATCMD_WSIO_MAX_NUM_STA		MAX_STA
#else
#define ATCMD_WSIO_MAX_NUM_STA		255
#endif

/* AT+WSIOSEND inline hex: what fits the command line with a MAC and a
 * length; longer payloads go in data mode */
#define ATCMD_WSIO_HEX_MAX			40

/* AT+WSIOSENDP under it: a chunk of the root's own new image
 * (AT+WSIOFWUP), taken by the root, never sent */
#define ATCMD_WSIO_PROTO_FWUP		0xFFFE

/*
 * Received frames wait here for the host. The MAC RX task only queues; the
 * WSIO AT task prints. A host slower than the tree fills the queue, and what
 * does not fit is dropped and counted (+WSIOEVENT:"RX_DROP").
 */
#define ATCMD_WSIO_RXQ_FRAMES		16
#define ATCMD_WSIO_RXQ_BYTES		8192

#define ATCMD_WSIO_TASK_STACK		((3 * 1024) / sizeof(StackType_t))

#define ATCMD_WSIO_LOG_TAG			"[WSIO-AT] "

#define _atcmd_wsio_info(fmt, ...)	_atcmd_info("wsio: " fmt, ##__VA_ARGS__)

/* MAC addresses in AT output: quoted, upper case (as +WEVENT does) */
#define MAC_FMT		"\"%02X:%02X:%02X:%02X:%02X:%02X\""
#define MAC_ARG(m)	(m)[0], (m)[1], (m)[2], (m)[3], (m)[4], (m)[5]

enum wsio_ev_type
{
	WSIO_EV_RX = 0,
	WSIO_EV_TX_RESULT,
	WSIO_EV_PING,
	WSIO_EV_PING_DONE,
	WSIO_EV_TREE_FAIL,
	WSIO_EV_BC_DONE,
	WSIO_EV_NODE,		/* a node's info (AT+WSIOTREE="<mac>"): data = nrc_wsio_tree_node_info_t */
};

typedef struct wsio_ev
{
	struct wsio_ev *next;
	uint8_t type;
	uint8_t mac[6];
	uint16_t len;		/* WSIO_EV_RX: payload bytes */
	uint32_t v[4];		/* TX_RESULT, BC_DONE: id, status / PING: seq, rtt / PING_DONE: sent, rcvd, avg, max */
	uint8_t data[];
} wsio_ev_t;

/* AT+WSIO? <role> */
enum
{
	ATCMD_WSIO_ROLE_NONE = 0,
	ATCMD_WSIO_ROLE_ROOT,
};

/* the SoftAP vif the root runs on (the WSIO samples' too) */
#define ATCMD_WSIO_ROOT_AP_VIF	0

/* AT+WSIORXMODE */
enum
{
	ATCMD_WSIO_RXMODE_BINARY = 0,
	ATCMD_WSIO_RXMODE_HEX,
};

/* The SoftAP's network as AT+WSOFTAP gave it, for a SoftAP fast connect restores */
typedef struct
{
	char ssid[MAX_SSID_LENGTH + 1];
	uint8_t security;		/* tWIFI_SECURITY */
	char password[MAX_PW_LENGTH + 1];
} atcmd_wsio_net_t;

typedef struct
{
	bool enabled;
	bool services;			/* the root's tree service runs: once a boot */
	TickType_t pop_tick;		/* the last RX frame the task took (host draining) */
	bool restored;			/* the boot restored the SoftAP */
	uint8_t max_sta_user;	/* AT+WMAXSTA, 0: not set */
	int rx_mode;			/* ATCMD_WSIO_RXMODE_* */
	bool tx_result;			/* AT+WSIOTXRES */
	uint16_t tx_id;			/* the last AT+WSIOSEND id */
	uint16_t rx_proto;		/* AT+WSIOPROTO: one more protocol taken in, 0 none */

	/* NULL once the task exits; read and cleared in a critical section */
	TaskHandle_t task;
	bool stop;
	wsio_ev_t *head, *tail;
	uint16_t q_frames;		/* WSIO_EV_RX queued */
	uint32_t q_bytes;

	/* written from the MAC RX, system, WSIO and AT tasks: in critical sections */
	uint32_t rx_frames;
	uint32_t rx_drop;
	uint32_t rx_drop_reported;
	uint32_t tx_ok;
	uint32_t tx_err;
	uint32_t tx_status[4];	/* AT+WSIOTXRES results by nrc_wsio_tx_status_t */
} atcmd_wsio_state_t;

extern atcmd_wsio_state_t g_atcmd_wsio;


bool _atcmd_wsio_parse_mac (const char *param, uint8_t mac[6]);
int _atcmd_wsio_hex_decode (const char *param, uint8_t *buf, int size);
void _atcmd_wsio_count (uint32_t *counter);
int _atcmd_wsio_err_rc (int rc);
/* the event queue (atcmd_wsio.c): a new event, and its push to the WSIO AT
 * task (an event nobody will take is freed) */
wsio_ev_t *_atcmd_wsio_ev_new (uint8_t type, const uint8_t *mac);
void _atcmd_wsio_ev_push (wsio_ev_t *ev);
/* the WSIO AT task: a WSIO_EV_NODE event's +WSIONBR / +WSIONODE
 * (atcmd_wsio_tree.c) */
void _atcmd_wsio_emit_node (wsio_ev_t *ev);
void _atcmd_wsio_rx (int vif_id, const uint8_t *sa, const uint8_t *da, uint16_t proto,
							const uint8_t *payload, uint16_t len, void *ctx);
void _atcmd_wsio_bc_done (int vif_id, const uint8_t *da, uint32_t cookie,
									nrc_wsio_tx_status_t st, void *ctx);
void _atcmd_wsio_ping_reply (const uint8_t *peer, uint16_t seq, uint32_t rtt_ms);
void _atcmd_wsio_ping_done (const uint8_t *peer, int sent, int rcvd,
									uint32_t rtt_avg_ms, uint32_t rtt_max_ms);
void _atcmd_wsio_node_info (const uint8_t *peer, const nrc_wsio_tree_node_info_t *info);
void _atcmd_wsio_tree_sent (nrc_err_t rc);
bool _atcmd_wsio_root_running (void);
uint16_t _atcmd_wsio_next_id (void);
int _atcmd_wsio_tx (const uint8_t *da, uint16_t proto, const uint8_t *payload, uint16_t len,
							uint16_t *id);
int _atcmd_wsio_bc_set (int argc, char *argv[]);
/*
 * A node's +WSIONODE answer past the tree's fields: a module above the tree
 * whose bytes ride in the answer (nrc_wsio_tree_node_info_t xop / xres /
 * xstate / xtail, api_wsio_tree.h) prints its own fields, each with its
 * leading comma, into buf (len bytes, the NUL included) and returns how many
 * characters it wrote. Its caller (atcmd_wsio_tree.c) holds a weak reference: a
 * build without such a module links none, and the line ends at the tree's
 * fields. The module's definition is a strong one.
 */
int _atcmd_wsio_node_ext (const nrc_wsio_tree_node_info_t *info, char *buf, int len);
int _atcmd_wsio_fwup_chunk (const uint8_t *payload, uint16_t len);
int _atcmd_wsio_fwup_get (int argc, char *argv[]);
int _atcmd_wsio_fwup_set (int argc, char *argv[]);

extern atcmd_info_t g_atcmd_wsio_send;
extern atcmd_info_t g_atcmd_wsio_sendp;
extern atcmd_info_t g_atcmd_wsio_proto;
extern atcmd_info_t g_atcmd_wsio_bcmc;
extern atcmd_info_t g_atcmd_wsio_rxmode;
extern atcmd_info_t g_atcmd_wsio_txres;
extern atcmd_info_t g_atcmd_wsio_cfg;
extern atcmd_info_t g_atcmd_wsio_tree;
extern atcmd_info_t g_atcmd_wsio_ping;
extern atcmd_info_t g_atcmd_wsio_stat;
extern atcmd_info_t g_atcmd_wsio_test;

#endif /* __ATCMD_WSIO_I_H__ */
