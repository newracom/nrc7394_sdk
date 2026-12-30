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
 * The tree and its nodes: AT+WSIOTREE, AT+WSIOPING, the tree service's
 * callbacks that queue their events (the WSIO AT task prints them) and the
 * +WSIONBR / +WSIONODE lines of a node's info. (The root's counters,
 * AT+WSIOSTAT - AT, L2 and system -, are in atcmd_wsio_tx.c.)
 * Layer: the tree service (api_wsio_tree.h) only.
 * The root of a WSIO tree over AT: atcmd_wsio.c, atcmd_wsio_i.h.
 */

#include "atcmd.h"

#if defined(CONFIG_ATCMD_WSIO)

#include "atcmd_wsio_i.h"

/**********************************************************************************************/

/*
 * AT+WSIOTREE: query every node now; the answers are in after the window.
 * The broadcast is sent by the tree task (nrc_wsio_tree_query_post()): it
 * goes out as one copy per 4-address station, each to the retry limit when
 * the station is gone, which would hold the AT task for seconds. A send that
 * fails is reported afterwards ("TREE_FAIL").
 */
static int _atcmd_wsio_tree_run (int argc, char *argv[])
{
	uint32_t wait;

	if (!_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;

	wait = nrc_wsio_tree_query_window_ms(0, 0);

	/* only a request still being sent refuses it */
	if (nrc_wsio_tree_query_post(NULL, 0, 0, _atcmd_wsio_tree_sent) != NRC_SUCCESS)
		return ATCMD_ERROR_BUSY;

	ATCMD_MSG_INFO("WSIOTREE", "%u", (unsigned)wait);

	return ATCMD_SUCCESS;
}

/* AT+WSIOTREE? reads the table this many nodes at a time */
#define ATCMD_WSIO_TREE_CHUNK	16

/*
 * AT+WSIOTREE?: the root's node table, one line a node. Read in pieces of
 * ATCMD_WSIO_TREE_CHUNK (~60 B a node, under 1 KB a piece): the whole table
 * in one allocation was ~12 KB for 200 nodes, which a root with 200 stations
 * and a crowd re-joining did not have - ERROR (NOMEM) or a 32-node snapshot,
 * and the gateway's list fell to 31 nodes (field 11-05 after the FOTA, root
 * heap 13..16 KB). A piece the heap cannot give is taken smaller, down to
 * two on the stack.
 */
static int _atcmd_wsio_tree_get (int argc, char *argv[])
{
	nrc_wsio_tree_node_t stack_nodes[2];
	nrc_wsio_tree_node_t *nodes = NULL;
	int max = ATCMD_WSIO_TREE_CHUNK;
	int total, shown = 0, n, i;

	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	if (!_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;

	for ( ; max > 2 ; max /= 2)
	{
		nodes = _atcmd_malloc(max * sizeof(nrc_wsio_tree_node_t));
		if (nodes)
			break;
	}
	if (!nodes)
	{
		nodes = stack_nodes;
		max = 2;
	}

	total = nrc_wsio_tree_node_count();

	do
	{
		n = nrc_wsio_tree_get_nodes_from(shown, nodes, max);

		for (i = 0 ; i < n ; i++)
		{
			nrc_wsio_tree_node_t *e = &nodes[i];

			ATCMD_MSG_INFO("WSIOTREE", MAC_FMT ",%d," MAC_FMT ",%u,%d,%u",
					MAC_ARG(e->sta_mac), e->hop, MAC_ARG(e->parent_bssid),
					(unsigned)e->age_ms, e->rssi, e->children);
		}
		shown += n;
	} while (n == max);

	if (nodes != stack_nodes)
		_atcmd_free(nodes);

	/* the table shrank while it was read: say what the count was */
	if (total > shown)
	{
		ATCMD_MSG_INFO("WSIOTREE", "\"TRUNCATED\",%d,%d", shown, total);
	}

	return ATCMD_SUCCESS;
}

/*
 * AT+WSIOTREE="<mac>": one node's info with its identity (api_wsio_tree.h
 * "node identity"). OK at once; the node's answer is +WSIONODE:
 * (below); none within a few seconds: not reached (the host's
 * timeout). Here on TREE and not a command of its own: one more
 * atcmd_info_t is RAM the root does not have.
 */
static int _atcmd_wsio_tree_set (int argc, char *argv[])
{
	uint8_t peer[6];
	nrc_err_t rc;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOTREE=\"<mac>\"");
			return ATCMD_SUCCESS;

		case 1:
			if (!_atcmd_wsio_parse_mac(argv[0], peer))
				return ATCMD_ERROR_INVAL;
			break;

		default:
			return ATCMD_ERROR_INVAL;
	}

	if (!_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;

	rc = nrc_wsio_tree_info_ex(peer, _atcmd_wsio_node_info);

	return rc == NRC_SUCCESS ? ATCMD_SUCCESS : ATCMD_ERROR_BUSY;
}

atcmd_info_t g_atcmd_wsio_tree =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "TREE",
	.id = ATCMD_WSIO_TREE,

	.handler[ATCMD_HANDLER_RUN] = _atcmd_wsio_tree_run,
	.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_tree_get,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_tree_set,
};

/**********************************************************************************************/

/*
 * AT+WSIOPING="<mac>"[,<count>[,<length>[,<interval ms>]]]: echo requests
 * of the tree service, one an interval (1000 ms; 100..10000);
 * +WSIOPING:"<mac>",<seq>,<rtt ms> per reply, then
 * +WSIOEVENT:"PING_DONE","<mac>",<sent>,<received>,<rtt avg>,<rtt max> -
 * once every request is answered, at the latest an interval (1 s at least)
 * after the last one.
 */
static int _atcmd_wsio_ping_set (int argc, char *argv[])
{
	uint8_t peer[6];
	int16_t count = 5;
	int16_t len = 32;
	int32_t interval = 1000;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOPING=\"<mac>\"[,<count>[,<length>[,<interval ms>]]]");
			return ATCMD_SUCCESS;

		case 4:
			if (atcmd_param_to_int32(argv[3], &interval) != 0 ||
					interval < 100 || interval > 10000)
				return ATCMD_ERROR_INVAL;

		case 3:
			if (atcmd_param_to_int16(argv[2], &len) != 0 || len < 0 || len > 1024)
				return ATCMD_ERROR_INVAL;

		case 2:
			if (atcmd_param_to_int16(argv[1], &count) != 0 || count < 1 || count > 1000)
				return ATCMD_ERROR_INVAL;

		case 1:
			if (!_atcmd_wsio_parse_mac(argv[0], peer))
				return ATCMD_ERROR_INVAL;
			break;

		default:
			return ATCMD_ERROR_INVAL;
	}

	if (!_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;

	if (nrc_wsio_tree_echo_opt(peer, count, (uint16_t)len, (uint32_t)interval,
							_atcmd_wsio_ping_reply, _atcmd_wsio_ping_done,
							NRC_WSIO_TREE_ECHO_F_LOG) != NRC_SUCCESS)
		return ATCMD_ERROR_BUSY;

	return ATCMD_SUCCESS;
}

atcmd_info_t g_atcmd_wsio_ping =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "PING",
	.id = ATCMD_WSIO_PING,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = NULL,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_ping_set,
};

/**********************************************************************************************/

/* tree task: queue it, the tree task stack is small */
void _atcmd_wsio_ping_reply (const uint8_t *peer, uint16_t seq, uint32_t rtt_ms)
{
	wsio_ev_t *ev = _atcmd_wsio_ev_new(WSIO_EV_PING, peer);

	if (!ev)
		return;

	ev->v[0] = seq;
	ev->v[1] = rtt_ms;

	_atcmd_wsio_ev_push(ev);
}

void _atcmd_wsio_ping_done (const uint8_t *peer, int sent, int rcvd,
									uint32_t rtt_avg_ms, uint32_t rtt_max_ms)
{
	wsio_ev_t *ev = _atcmd_wsio_ev_new(WSIO_EV_PING_DONE, peer);

	if (!ev)
		return;

	ev->v[0] = sent;
	ev->v[1] = rcvd;
	ev->v[2] = rtt_avg_ms;
	ev->v[3] = rtt_max_ms;

	_atcmd_wsio_ev_push(ev);
}

/* RX dispatch: a node's info (with its identity, a control's result) in */
void _atcmd_wsio_node_info (const uint8_t *peer, const nrc_wsio_tree_node_info_t *info)
{
	wsio_ev_t *ev = _atcmd_malloc(sizeof(wsio_ev_t) + sizeof(*info));

	if (!ev)
		return;

	memset(ev, 0, sizeof(wsio_ev_t));
	ev->type = WSIO_EV_NODE;
	memcpy(ev->mac, peer, 6);
	ev->len = sizeof(*info);
	memcpy(ev->data, info, sizeof(*info));

	_atcmd_wsio_ev_push(ev);
}

/*
 * +WSIONODE:"<mac>",<hop>,"<parent>",<rssi>,<children>,<uptime s>,<free heap>,
 *           <tx mcs>,"<path>",<ext>,<boots>,<rst>,"<fw>"[<extension fields>]
 * ext 0: an older node (the identity fields 0 / ""). The extension fields:
 * a module above the tree that carries its own bytes in the answer prints
 * them after the tree's 13 (_atcmd_wsio_node_ext(), atcmd_wsio_i.h; its own
 * reference); none in a build without one. A host reads the 13 and leaves
 * the rest to that module's reader. One URC in one atcmd_transmit() (the
 * wsio task).
 */

/*
 * +WSIONBR:"<mac>","<hex>" before the node's +WSIONODE when its answer
 * carries neighbors: the neighbor block as it came (api_wsio_tree.h
 * nrc_wsio_tree_nbr_block(): the strongest parents the node heard, the
 * short BSSIDs relative to <mac>), none for a node without them - a host
 * that reads +WSIONODE only is not affected.
 */
static void _atcmd_wsio_emit_nbr (const uint8_t *mac, const nrc_wsio_tree_node_info_t *i)
{
	static const char hex[] = "0123456789ABCDEF";
	/* +WSIONBR:"<mac>"," (30) + the hex + "\r\n */
	char line[34 + 2 * NRC_WSIO_TREE_NBR_BLOCK_MAX];
	int n, k;

	if (!i->nbr_len || i->nbr_len > NRC_WSIO_TREE_NBR_BLOCK_MAX)
		return;

	n = snprintf(line, sizeof(line), "+WSIONBR:" MAC_FMT ",\"", MAC_ARG(mac));
	if (n < 0)
		return;
	for (k = 0 ; k < i->nbr_len ; k++)
	{
		line[n++] = hex[i->nbr[k] >> 4];
		line[n++] = hex[i->nbr[k] & 0xF];
	}
	line[n++] = '"';
	line[n++] = '\r';
	line[n++] = '\n';
	atcmd_transmit(line, n);
}

/* the weak reference to the extension (atcmd_wsio_i.h): 0 in a build
 * without one, so the call below is guarded */
int _atcmd_wsio_node_ext (const nrc_wsio_tree_node_info_t *info, char *buf, int len)
	__attribute__((weak));

void _atcmd_wsio_emit_node (wsio_ev_t *ev)
{
	const nrc_wsio_tree_node_info_t *i = (const nrc_wsio_tree_node_info_t *)ev->data;
	char path[NRC_WSIO_TREE_PATH_MAX * 4 + 1];
	int n = 0, k;

	if (ev->len < sizeof(*i))
		return;

	_atcmd_wsio_emit_nbr(ev->mac, i);

	if (!i->node.path_len)
		path[n++] = '-';
	for (k = 0 ; k < i->node.path_len && k < NRC_WSIO_TREE_PATH_MAX ; k++)
		n += snprintf(path + n, sizeof(path) - n, "%s%u", k ? "." : "", i->node.path[k]);
	path[n] = '\0';

	/* NRC: its own buffer - over 120 characters (a long uptime, a hop-2
	 * path), more than an AT message line (ATCMD_MSG_LEN_MAX) holds: the
	 * line came out cut, its LF lost. 13 fields and an extension's ten
	 * at their widest, the path and the firmware id: ~289 B of the wsio
	 * task's stack. */
	char line[224 + sizeof(path) + NRC_WSIO_TREE_NODE_FW_MAX];

	n = snprintf(line, sizeof(line) - 2,
			"+WSIONODE:" MAC_FMT ",%d," MAC_FMT ",%d,%u,%u,%u,%u,\"%s\",%u,%u,%u,\"%.*s\"",
			MAC_ARG(ev->mac), i->node.hop, MAC_ARG(i->node.parent_bssid), i->node.rssi,
			i->node.children, (unsigned)i->node.uptime_s, (unsigned)i->free_heap,
			i->tx_mcs, path, i->ext ? 1 : 0, (unsigned)i->boots, i->boot_reason,
			(int)sizeof(i->fw), i->fw);
	if (n < 0)
		return;
	if (n > (int)sizeof(line) - 3)
		n = sizeof(line) - 3;
	else if (_atcmd_wsio_node_ext)
		n += _atcmd_wsio_node_ext(i, line + n, sizeof(line) - 2 - n);
	line[n++] = '\r';
	line[n++] = '\n';
	atcmd_transmit(line, n);
}

/* tree task: the AT+WSIOTREE query went out, or did not */
void _atcmd_wsio_tree_sent (nrc_err_t rc)
{
	wsio_ev_t *ev;

	if (rc == NRC_SUCCESS)
		return;

	ev = _atcmd_wsio_ev_new(WSIO_EV_TREE_FAIL, NULL);
	if (ev)
		_atcmd_wsio_ev_push(ev);
}

#endif /* #if defined(CONFIG_ATCMD_WSIO) */
