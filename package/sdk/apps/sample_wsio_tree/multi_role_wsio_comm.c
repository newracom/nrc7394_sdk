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
 * sample_smart_conn, WSIO build: the vendor UDP API over WSIO
 * (multi_role_wsio_comm.h has the port table, the address rules and what differs
 * from nrc_udp_comm.c).
 */

#include <stdio.h>
#include <string.h>

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "api_smart_conn.h"		/* get_current_hop() */
#include "multi_role_proto.h"		/* NRC_FOTA_CTRL_PORT, NRC_FOTA_DATA_PORT */
#include "link_status_push_client.h"	/* UDP_STATUS_SERVER_IP_STR / _PORT */
#include "multi_role_wsio_comm.h"
#include "wsio_role.h"			/* the role this node runs */

/* a datagram up to this (with its type byte) is framed on the stack, a
 * longer one in a heap buffer; a link status report is 1 + <= 370 B */
#define MR_COMM_STACK_BUF	400

static const struct {
	uint16_t port;
	uint8_t type;
} s_map[] = {
	{ NRC_FOTA_CTRL_PORT,		MR_COMM_T_DIR },
	{ NRC_FOTA_DATA_PORT,		MR_COMM_T_FOTA },
	{ UDP_STATUS_SERVER_PORT,	MR_COMM_T_LINKSTAT },
	{ MR_COMM_PORT_TIME,		MR_COMM_T_TIME },
	{ MR_COMM_PORT_CTRL,		MR_COMM_T_CTRL },
	{ MR_COMM_PORT_EVENT,		MR_COMM_T_EVENT },
};
#define MAP_N	(sizeof(s_map) / sizeof(s_map[0]))

static server_input_handler s_handler[MAP_N];	/* by s_map index */
static bool s_registered;			/* the protocol is ours */
static const uint8_t *s_peer;			/* MAC RX task, during a handler call */
static bool s_peer_bcast;			/* ... its frame went to every node */
static uint32_t s_rx_dropped;

static int map_by_port(uint16_t port)
{
	unsigned int i;

	for (i = 0; i < MAP_N; i++)
		if (s_map[i].port == port)
			return (int)i;
	return -1;
}

static int map_by_type(uint8_t type)
{
	unsigned int i;

	for (i = 0; i < MAP_N; i++)
		if (s_map[i].type == type)
			return (int)i;
	return -1;
}

/* ---- RX (MAC RX task) ------------------------------------------------------ */

static void mr_comm_rx(int vif_id, const uint8_t *sa, const uint8_t *da, uint16_t proto,
		  const uint8_t *payload, uint16_t len, void *ctx)
{
	server_input_handler h;
	int i;

	(void)vif_id;
	(void)da;
	(void)proto;
	(void)ctx;
	if (!len)
		return;
	i = map_by_type(payload[0]);
	h = i >= 0 ? s_handler[i] : NULL;
	if (!h) {
		s_rx_dropped++;
		return;
	}
	s_peer = sa;
	s_peer_bcast = nrc_wsio_rx_is_broadcast();
	/* the vendor handler type takes a char *: it must not write it */
	h((char *)(uintptr_t)(payload + 1), (size_t)(len - 1));
	s_peer = NULL;
	s_peer_bcast = false;
}

nrc_err_t start_udp_server(uint16_t port, server_input_handler input_handler)
{
	int i = map_by_port(port);

	if (i < 0)
		return NRC_FAIL;
	if (input_handler && !s_registered) {
		if (nrc_wsio_register(MR_COMM_PROTO, mr_comm_rx, NULL) != NRC_SUCCESS)
			return NRC_FAIL;
		s_registered = true;
	}
	s_handler[i] = input_handler;
	return NRC_SUCCESS;
}

const uint8_t *multi_role_wsio_comm_peer(void)
{
	return s_peer;
}

bool multi_role_wsio_comm_peer_broadcast(void)
{
	return s_peer_bcast;
}

uint32_t multi_role_wsio_comm_rx_dropped(void)
{
	return s_rx_dropped;
}

/* ---- addresses ------------------------------------------------------------- */

/* "255.255.255.255" or any a.b.c.255 */
static bool addr_is_bcast(const char *ip)
{
	unsigned int a, b, c, d;
	char tail;

	if (sscanf(ip, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4)
		return false;
	return a <= 255 && b <= 255 && c <= 255 && d == 255;
}

/* the tree root, or the uplink parent at hop 1 before the tree service
 * knows the root (that parent is the root) */
static bool resolve_root(uint8_t da[6])
{
	int vif;

	if (wsio_role_current() == WSIO_ROLE_SOFTAP)
		return false;
	if (nrc_wsio_tree_get_root(da))
		return true;
	vif = wsio_role_cur_sta_vif();
	return vif >= 0 && get_current_hop() == 1 &&
	       nrc_wsio_get_parent_bssid(vif, da) == NRC_SUCCESS;
}

bool multi_role_wsio_comm_resolve(const char *ip, bool unicast, uint8_t da[6])
{
	if (!ip || !*ip || !da)
		return false;
	if (!unicast || addr_is_bcast(ip)) {
		memset(da, 0xff, 6);
		return true;
	}
	if (!strcmp(ip, "root") || !strcmp(ip, UDP_STATUS_SERVER_IP_STR))
		return resolve_root(da);
	return nrc_wsio_mac_parse(ip, da);
}

/* ---- TX -------------------------------------------------------------------- */

/* the role's link: the root's SoftAP, a relay's or leaf's uplink */
static int mr_comm_vif(void)
{
	int role = wsio_role_current();

	if (role < 0)
		return -1;
	return role == WSIO_ROLE_SOFTAP ? wsio_role_cur_ap_vif() : wsio_role_cur_sta_vif();
}

/* acked: a nrc_wsio_send_acked() key, -1 plain */
static int mr_comm_tx(const uint8_t da[6], uint16_t remote_port, const void *message, size_t size,
		      nrc_wsio_tx_status_cb_t cb, void *ctx, uint32_t cookie, int acked)
{
	static const uint8_t bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	uint8_t sbuf[MR_COMM_STACK_BUF], *b = sbuf;
	int i = map_by_port(remote_port);
	int vif = mr_comm_vif();
	int rc;

	if (i < 0 || !da || (size && !message) || size > MR_COMM_MAX_MSG)
		return NRC_WSIO_ERR_ARG;
	if (vif < 0)
		return NRC_WSIO_ERR_NOLINK;
	if (1 + size > sizeof(sbuf)) {
		b = pvPortMalloc(1 + size);
		if (!b)
			return NRC_WSIO_ERR_NOMEM;
	}
	b[0] = s_map[i].type;
	if (size)
		memcpy(b + 1, message, size);
	/* a broadcast has no ACK to report (UNCONFIRMED at best): not tracked,
	 * no slot taken (nrc_wsio_send) */
	if (acked >= 0 && memcmp(da, bc, 6)) {
		rc = nrc_wsio_send_acked(vif, da, MR_COMM_PROTO, b, (uint16_t)(1 + size), (uint8_t)acked,
				       cb, ctx, cookie);
		if (rc > 0)
			rc = NRC_WSIO_OK;
	} else if (!cb || !memcmp(da, bc, 6)) {
		rc = nrc_wsio_send(vif, da, MR_COMM_PROTO, b, (uint16_t)(1 + size));
	} else {
		rc = nrc_wsio_send_ex(vif, da, MR_COMM_PROTO, b, (uint16_t)(1 + size),
				      cb, ctx, cookie);
		if (rc > 0)
			rc = NRC_WSIO_OK;	/* the tx handle: not needed here */
	}
	if (b != sbuf)
		vPortFree(b);
	return rc;
}

int multi_role_wsio_sendto_mac(const uint8_t da[6], uint16_t remote_port, const void *message,
		      size_t size, nrc_wsio_tx_status_cb_t cb, void *ctx, uint32_t cookie)
{
	return mr_comm_tx(da, remote_port, message, size, cb, ctx, cookie, -1);
}

int sendto_network_ex(const char *ip, uint16_t remote_port, const void *message, size_t size,
		      bool unicast, nrc_wsio_tx_status_cb_t cb, void *ctx, uint32_t cookie)
{
	uint8_t da[6];

	if (!multi_role_wsio_comm_resolve(ip, unicast, da))
		return NRC_WSIO_ERR_NOROUTE;
	return mr_comm_tx(da, remote_port, message, size, cb, ctx, cookie, -1);
}

int sendto_network_acked(const char *ip, uint16_t remote_port, const void *message, size_t size,
		       uint8_t key, nrc_wsio_tx_status_cb_t cb, void *ctx, uint32_t cookie)
{
	uint8_t da[6];

	if (!multi_role_wsio_comm_resolve(ip, true, da))
		return NRC_WSIO_ERR_NOROUTE;
	return mr_comm_tx(da, remote_port, message, size, cb, ctx, cookie, key);
}

int sendto_network(const char *ip, uint16_t remote_port, const void *message, size_t size,
		   bool unicast)
{
	return sendto_network_ex(ip, remote_port, message, size, unicast, NULL, NULL, 0) ==
		NRC_WSIO_OK ? 0 : -1;
}
