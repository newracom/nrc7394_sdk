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
 * sample_smart_conn, WSIO build (sample_wsio_tree): the vendor UDP API
 * (nrc_udp_comm.h - start_udp_server(), sendto_network()) over WSIO, in
 * place of nrc_udp_comm.c. The build compiles multi_role_wsio_comm.c instead of
 * nrc_udp_comm.c; a module written against nrc_udp_comm.h runs unchanged.
 *
 * Wire: one WSIO protocol, NRC_WSIO_PROTO_APP (0x0100, under the tree's OUI,
 * docs/wsio.md "Framing"). The WSIO payload is a 1-byte application type,
 * then the "datagram" as the caller gave it. The UDP port picks the type
 * (the table below); a port not in it is refused.
 *
 *   type  port                         what
 *   0x01  NRC_FOTA_CTRL_PORT   60000   directory REGISTER / ACK / STATUS (reserved)
 *   0x02  NRC_FOTA_DATA_PORT   60010   tree FOTA (reserved)
 *   0x03  UDP_STATUS_SERVER_PORT 5000  link status (smartconn.LinkStatus protobuf)
 *   0x04  MR_COMM_PORT_TIME      5001   host time distribution (reserved)
 *   0x05  MR_COMM_PORT_CTRL      5002   root -> node SET / GET, node -> root ACK
 *   0x06  MR_COMM_PORT_EVENT     5003   node -> root one-off events
 *
 * The first three are the vendor ports of the lwIP build; TIME / CTRL /
 * EVENT have no lwIP counterpart and take the ports after the status port.
 *
 * Addresses (the "ip" string of sendto_network()). There is no IP in this
 * build, so an address is resolved to a MAC:
 *   - the server: UDP_STATUS_SERVER_IP_STR ("192.168.200.1", the lwIP build's
 *     root SoftAP address and status server) or "root" -> the tree root as
 *     the tree service knows it (nrc_wsio_tree_get_root()); before it has
 *     learned it, a node at hop 1 takes its uplink parent (which is the
 *     root). Unknown on the root itself.
 *   - broadcast: "255.255.255.255", any a.b.c.255, or unicast = false ->
 *     FF:FF:FF:FF:FF:FF on the node's own link (the root's SoftAP; every
 *     relay re-sends a broadcast from its parent on its SoftAP).
 *   - a node: its MAC as text, "xx:xx:xx:xx:xx:xx" - the address the root's
 *     status collector table (wsio/multi_role_collector.c, "smartconn status") lists for it; a
 *     node has no IP, so there is no IP-to-MAC table to look one up in.
 *   - any other IPv4 address: refused (NRC_WSIO_ERR_NOROUTE).
 * The frame goes out on the role's link: the root's SoftAP, a relay's or
 * leaf's uplink (the tree service routes it on from there).
 *
 * Differences to nrc_udp_comm.c a module has to know:
 *   - start_udp_server() starts no task: the handler runs on the MAC RX task
 *     for each frame of its port and has to return quickly (copy and hand
 *     over); buffer is only valid during the call and must not be written.
 *     A NULL handler removes the port's. multi_role_wsio_comm_peer() is the sender
 *     (recvfrom()'s address) during the call.
 *   - sendto_network() checks nothing beyond the address and the link (no
 *     "path lost" refusal at hop -1, no retry loop: WSIO queues the frame
 *     or says why not).
 */

#ifndef __MULTI_ROLE_WSIO_COMM_H__
#define __MULTI_ROLE_WSIO_COMM_H__

#include "nrc_sdk.h"
#include "api_wsio.h"
#include "nrc_udp_comm.h"

#define MR_COMM_PROTO		NRC_WSIO_PROTO_APP

/* the application types (the payload's first byte); their bodies:
 * wsio/multi_role_wsio_app.h (a node of the default build sends LINKSTAT on
 * request only and no REBOOT / FOTA EVENT: those are LINKSTAT fields) */
#define MR_COMM_T_DIR		0x01
#define MR_COMM_T_FOTA		0x02
#define MR_COMM_T_LINKSTAT	0x03
#define MR_COMM_T_TIME		0x04
#define MR_COMM_T_CTRL		0x05
#define MR_COMM_T_EVENT		0x06

/* the ports that have no vendor macro (the others: multi_role_proto.h,
 * link_status_push_client.h) */
#define MR_COMM_PORT_TIME	5001
#define MR_COMM_PORT_CTRL	5002
#define MR_COMM_PORT_EVENT	5003

/* the largest datagram (after the type byte) */
#define MR_COMM_MAX_MSG	(NRC_WSIO_MAX_PAYLOAD - 1)

/*
 * sendto_network() with WSIO's result: NRC_WSIO_OK or a negative
 * nrc_wsio_err_t (an address that does not resolve: NRC_WSIO_ERR_NOROUTE, a
 * port not in the table or a datagram too long: NRC_WSIO_ERR_ARG). cb (may
 * be NULL: no status): the frame's TX status with ctx and cookie, as
 * nrc_wsio_send_ex() gives it - after NRC_WSIO_OK only, and never for a
 * broadcast (no ACK to report: sent untracked).
 */
int sendto_network_ex(const char *ip, uint16_t remote_port, const void *message, size_t size,
		      bool unicast, nrc_wsio_tx_status_cb_t cb, void *ctx, uint32_t cookie);
/*
 * sendto_network_ex() to a unicast address with WSIO's acked uplink
 * (nrc_wsio_send_acked(): where the root acks it, the frame is sent again
 * until it does, and a newer one of the same key, non-zero, replaces one not
 * acked yet; elsewhere the plain frame as sendto_network_ex() sends it).
 */
int sendto_network_acked(const char *ip, uint16_t remote_port, const void *message, size_t size,
		       uint8_t key, nrc_wsio_tx_status_cb_t cb, void *ctx, uint32_t cookie);
/* sendto_network_acked() keys */
#define MR_ACKED_KEY_LINKSTAT	1
/* the same to a MAC (a node, the root, or broadcast) */
int multi_role_wsio_sendto_mac(const uint8_t da[6], uint16_t remote_port, const void *message,
		      size_t size, nrc_wsio_tx_status_cb_t cb, void *ctx, uint32_t cookie);
/* an address as sendto_network() resolves it; false: it does not */
bool multi_role_wsio_comm_resolve(const char *ip, bool unicast, uint8_t da[6]);
/* the sender of the frame a server_input_handler is called for (only
 * during the call) */
const uint8_t *multi_role_wsio_comm_peer(void);
/* ... and whether that frame went to every node: group addressed or a
 * reliable broadcast (api_wsio.h nrc_wsio_rx_is_broadcast()) */
bool multi_role_wsio_comm_peer_broadcast(void);
/* frames taken in with no handler for their type (an unknown type, or a
 * port nobody serves) */
uint32_t multi_role_wsio_comm_rx_dropped(void);

#endif /* __MULTI_ROLE_WSIO_COMM_H__ */
