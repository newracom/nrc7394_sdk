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
 * wsio_host: the host side of a WSIO tree root (ATCMD_HSPI built with
 * ATCMD_WSIO=y, docs/atcmd_wsio.md), over raspi-atcmd-cli's AT / HSPI layer.
 *
 * An application - a dashboard, a desktop or web backend, this sample's
 * console - opens the host interface, brings the root SoftAP up, and then
 * exchanges frames with the tree nodes by MAC:
 *
 *   wsio_host_open()        the SPI (or UART) link and its receive thread
 *   wsio_host_wait_ready()  AT answers
 *   wsio_host_root_start()  the SoftAP as the tree root (kept if it runs)
 *   wsio_host_send()        one frame to a node, or to every node
 *   callbacks               frames from the nodes, stations, events
 *
 * Threads: the callbacks run on the receive thread. They must not block and
 * must not call any wsio_host_* function that sends an AT command: hand the
 * work over to another thread. Every sending function is to be called from
 * one thread at a time (wsio_host serializes them with a lock, so an
 * AT+WSIOSEND and its data are never split by another command).
 */

#ifndef __WSIO_HOST_H__
#define __WSIO_HOST_H__

#include <stdbool.h>
#include <stdint.h>

#define WSIO_HOST_MAC_LEN		6
#define WSIO_HOST_MAX_PAYLOAD	1495	/* NRC_WSIO_MAX_PAYLOAD */

typedef enum
{
	WSIO_HOST_HIF_SPI = 0,
	WSIO_HOST_HIF_UART,
} wsio_host_hif_type_t;

typedef struct
{
	wsio_host_hif_type_t type;
	const char *device;		/* "/dev/spidev0.0", "/dev/ttyAMA0" */
	uint32_t speed;			/* SPI clock (Hz) or UART baud rate */
	int spi_eirq;			/* -1 polling, 0 low, 1 high, 2 falling, 3 rising */
	bool uart_flowctrl;
	bool at_log;			/* print every AT line the library exchanges */
} wsio_host_hif_t;

/* The root SoftAP; it has to be the tree nodes' network */
typedef struct
{
	const char *country;	/* "US" */
	const char *freq;		/* "918.0@4": MHz[@bandwidth], as AT+WSOFTAP takes it */
	const char *ssid;
	const char *security;	/* "open", "wpa2-psk", "wpa3-owe", "wpa3-sae" */
	const char *password;	/* NULL for open / OWE */
	int max_sta;			/* 0: the firmware's (MAX_STA) */
	int fast_connect;		/* 1 on, 0 off, -1 leave as the target has it */
} wsio_host_softap_t;

/* AT+WSIO? */
typedef struct
{
	bool wsio_on;
	bool root;				/* the SoftAP runs as the tree root */
	bool softap;
	bool restored;			/* this boot's SoftAP came from its fast connect record */
	int stations;			/* associated to the root itself */
} wsio_host_status_t;

/* One entry of the root's node table (AT+WSIOTREE?) */
typedef struct
{
	uint8_t mac[WSIO_HOST_MAC_LEN];
	int hop;
	uint8_t parent[WSIO_HOST_MAC_LEN];
	uint32_t age_ms;
	int rssi;
	int children;
} wsio_host_node_t;

/* AT+WSIOSTAT? */
typedef struct
{
	uint32_t tx_ok, tx_err, rx_frames, rx_dropped, rx_queued;
	uint32_t tx_acked, tx_noack, tx_unconfirmed, tx_dropped;
	uint32_t stations, heap_free, heap_min;
} wsio_host_stats_t;

/* +WSIOEVENT, and the target's boot */
typedef enum
{
	WSIO_HOST_EV_BOOT = 0,		/* the target (re)booted: arg = reason */
	WSIO_HOST_EV_ROOT_UP,		/* mac = the root's BSSID, arg = restored by fast connect */
	WSIO_HOST_EV_ROOT_FAIL,
	WSIO_HOST_EV_SEND_DONE,		/* mac = DA, arg = bytes, id = TX id (0: none) */
	WSIO_HOST_EV_SEND_ERROR,	/* mac = DA, arg = error, text = why */
	WSIO_HOST_EV_TX_RESULT,		/* mac = DA, id, arg = 0 acked 1 no ACK 2 unconfirmed 3 dropped */
	WSIO_HOST_EV_RX_DROP,		/* arg = frames the target dropped so far */
	WSIO_HOST_EV_PING,			/* mac, id = seq, arg = RTT ms */
	WSIO_HOST_EV_PING_DONE,		/* mac, arg = received, id = sent, rtt = avg */
	WSIO_HOST_EV_TREE_FAIL,
	WSIO_HOST_EV_URC,			/* text = a +XXX: line outside a command the host does not read
								 * itself (+WSIONODE: a node's answer to AT+WSIOTREE="<mac>") */
} wsio_host_ev_type_t;

typedef struct
{
	wsio_host_ev_type_t type;
	uint8_t mac[WSIO_HOST_MAC_LEN];
	int arg;
	unsigned int id;
	unsigned int rtt;
	const char *text;
} wsio_host_event_t;

typedef struct
{
	/* a frame from a node (src = the node, however many relays it crossed) */
	void (*rx)(const uint8_t *src, const uint8_t *data, int len, void *ctx);
	/* a station associated to / left the root itself */
	void (*station)(bool joined, const uint8_t *mac, void *ctx);
	void (*event)(const wsio_host_event_t *ev, void *ctx);
	void *ctx;
	/* a frame of the protocol wsio_host_rx_proto() asked for
	 * (+WSIORXP); NULL: dropped */
	void (*rx_proto)(uint16_t proto, const uint8_t *src, const uint8_t *data, int len,
					 void *ctx);
} wsio_host_cb_t;

int wsio_host_open (const wsio_host_hif_t *hif, const wsio_host_cb_t *cb);
void wsio_host_close (void);
/* false once the receive thread died: nothing from the target arrives any more */
bool wsio_host_alive (void);

/* AT until it answers OK; 0 when it does */
int wsio_host_wait_ready (int timeout_ms);

/* The root SoftAP: started with ap unless a SoftAP runs already (fast connect
 * restored it, or an earlier run), then checked to run as the tree root.
 * 0 when the root runs. *kept (may be NULL): a running SoftAP was kept as
 * it is (wsio_host_status() says whether fast connect restored it). */
int wsio_host_root_start (const wsio_host_softap_t *ap, bool *kept);

int wsio_host_status (wsio_host_status_t *st);
int wsio_host_macaddr (char *buf, int len);

/* One frame. dst NULL: every node (broadcast). 0 once the target took it;
 * its result follows as SEND_DONE / SEND_ERROR (and TX_RESULT if on). */
int wsio_host_send (const uint8_t *dst, const void *data, int len);

/* tree FOTA: one frame under another
 * WSIO protocol (AT+WSIOSENDP, not 0x0000 / 0x0001), dst NULL: every node; the
 * protocol whose frames come in too, as rx_proto (AT+WSIOPROTO, 0 none) */
int wsio_host_send_proto (uint16_t proto, const uint8_t *dst, const void *data, int len);
int wsio_host_rx_proto (uint16_t proto);

/* the root's node table: up to max entries, the count (or -1) */
int wsio_host_nodes (wsio_host_node_t *out, int max);
/* ask every node to report now (the answers come within the returned window, ms) */
int wsio_host_tree_query (void);
/* tree echo, count requests 1 s apart: PING per reply, then PING_DONE */
int wsio_host_ping (const uint8_t *mac, int count);
int wsio_host_stats (wsio_host_stats_t *st);
/* per-frame TX results (TX_RESULT events) on / off */
int wsio_host_tx_result (bool on);

/* A raw AT command; info lines (+...) go to line(), if given. 0 on OK. */
int wsio_host_at (const char *cmd, void (*line)(const char *text, void *ctx), void *ctx);

int wsio_host_str_to_mac (const char *str, uint8_t *mac);
void wsio_host_mac_to_str (const uint8_t *mac, char *buf, int len);	/* AA:BB:CC:DD:EE:FF */

#endif /* __WSIO_HOST_H__ */
