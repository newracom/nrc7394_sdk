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
 * The frames to and from the nodes: AT+WSIOSEND, AT+WSIOSENDP,
 * AT+WSIOPROTO, AT+WSIOBCMC, AT+WSIOBC, AT+WSIORXMODE, AT+WSIOTXRES; their
 * counters: AT+WSIOSTAT (the AT side's, the TX results, WSIO's L2, the system).
 * Layer: the WSIO L2 (api_wsio.h); AT+WSIOBCMC is a Wi-Fi setting.
 * The root of a WSIO tree over AT: atcmd_wsio.c, atcmd_wsio_i.h.
 */

#include "atcmd.h"

#if defined(CONFIG_ATCMD_WSIO)

#include "atcmd_wsio_i.h"
#include "api_wsio.h"

/**********************************************************************************************/

/*
 * AT+WSIOSEND="<mac>",<length>[,"<hex>"]
 *   With <hex>: one frame now, its result in the response. Without: <length>
 *   raw bytes follow in data mode, then +WSIOEVENT:"SEND_DONE" or
 *   "SEND_ERROR". With AT+WSIOTXRES=1 the frame has an id - in +WSIOSEND:<id>
 *   or SEND_DONE - and its TX result follows as +WSIOEVENT:"TX_RESULT".
 *   A unicast to a MAC the root has no route to yet is not sent (+WSIOSEND
 *   error) unless the SDK's flood budget is set (nrc_wsio_set_flood_budget(),
 *   0 by default); flooded, its TX result is 2, unconfirmed.
 */
static int _atcmd_wsio_send_set (int argc, char *argv[])
{
	uint8_t da[6];
	int16_t len;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOSEND=\"<mac>\",<length>[,\"<hex>\"]");
			return ATCMD_SUCCESS;

		case 2:
		case 3:
			if (!_atcmd_wsio_parse_mac(argv[0], da))
				return ATCMD_ERROR_INVAL;
			if (atcmd_param_to_int16(argv[1], &len) != 0 ||
					len < 1 || len > NRC_WSIO_MAX_PAYLOAD)
				return ATCMD_ERROR_INVAL;
			break;

		default:
			return ATCMD_ERROR_INVAL;
	}

	/* nothing to send through before the root is up */
	if (!_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;

	if (argc == 3)
	{
		uint8_t buf[ATCMD_WSIO_HEX_MAX];
		uint16_t id;
		int rc;

		if (_atcmd_wsio_hex_decode(argv[2], buf, sizeof(buf)) != len)
			return ATCMD_ERROR_INVAL;

		rc = _atcmd_wsio_tx(da, NRC_WSIO_PROTO_APP, buf, (uint16_t)len, &id);
		if (rc != NRC_WSIO_OK)
			return _atcmd_wsio_err_rc(rc);

		if (id)
			ATCMD_MSG_INFO("WSIOSEND", "%u", id);

		return ATCMD_SUCCESS;
	}
	else
	{
		atcmd_data_mode_params_t params;

		/* A DA the root has no route to yet is not refused here: as for
		 * the inline form, the SDK sends it if it has a route by then, or
		 * floods it within its budget (0 by default: it fails then). */
		atcmd_data_mode_init_params(ATCMD_DATA_WSIOSEND, &params);

		params.len = len;
		params.timeout = 1000;
		params.done_event = false;
		memcpy(params.wsiosend.da, da, 6);

		if (atcmd_data_mode_enable(&params) != 0)
			return ATCMD_ERROR_BUSY;

		return ATCMD_SUCCESS;
	}
}

atcmd_info_t g_atcmd_wsio_send =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "SEND",
	.id = ATCMD_WSIO_SEND,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = NULL,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_send_set,
};

/**********************************************************************************************/

/*
 * What a module above the tree needs from the host (e.g. a tree FOTA on
 * protocol 0x0002, sent by the host instead of a sample root)
 * - frames of another protocol both ways, and the
 * broadcast pass as one group frame.
 */

/* <proto>: decimal or 0x hex; not 0x0000 (reserved) nor 0x0001 (the tree service) */
static bool _atcmd_wsio_parse_proto (const char *param, uint16_t *proto, bool zero_ok)
{
	char *end;
	unsigned long v = strtoul(param, &end, 0);

	if (*end || v > 0xFFFF || (!zero_ok && v == NRC_WSIO_PROTO_RESERVED) ||
			v == NRC_WSIO_PROTO_TREE)
		return false;

	*proto = (uint16_t)v;
	return true;
}

/*
 * AT+WSIOSENDP=<proto>,"<mac>",<length>[,"<hex>"]: AT+WSIOSEND under another
 * protocol - inline hex up to ATCMD_WSIO_HEX_MAX bytes, or <length> bytes in
 * data mode (the same events). FF:FF:FF:FF:FF:FF: every child of the SoftAP
 * (AT+WSIOBCMC: one copy each, or one group frame).
 */
static int _atcmd_wsio_sendp_set (int argc, char *argv[])
{
	uint8_t da[6];
	uint16_t proto;
	int16_t len;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOSENDP=<proto>,\"<mac>\",<length>[,\"<hex>\"]");
			return ATCMD_SUCCESS;

		case 3:
		case 4:
			if (!_atcmd_wsio_parse_proto(argv[0], &proto, false) ||
					!_atcmd_wsio_parse_mac(argv[1], da))
				return ATCMD_ERROR_INVAL;
			if (atcmd_param_to_int16(argv[2], &len) != 0 ||
					len < 1 || len > NRC_WSIO_MAX_PAYLOAD)
				return ATCMD_ERROR_INVAL;
			break;

		default:
			return ATCMD_ERROR_INVAL;
	}

	/* the root's own new image (AT+WSIOFWUP) needs no tree */
	if (proto != ATCMD_WSIO_PROTO_FWUP && !_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;

	if (argc == 4)
	{
		uint8_t buf[ATCMD_WSIO_HEX_MAX];
		uint16_t id;
		int rc;

		if (_atcmd_wsio_hex_decode(argv[3], buf, sizeof(buf)) != len)
			return ATCMD_ERROR_INVAL;

		rc = _atcmd_wsio_tx(da, proto, buf, (uint16_t)len, &id);
		if (rc != NRC_WSIO_OK)
			return _atcmd_wsio_err_rc(rc);

		if (id)
			ATCMD_MSG_INFO("WSIOSENDP", "%u", id);

		return ATCMD_SUCCESS;
	}
	else
	{
		atcmd_data_mode_params_t params;

		atcmd_data_mode_init_params(ATCMD_DATA_WSIOSEND, &params);

		params.len = len;
		params.timeout = 1000;
		params.done_event = false;
		memcpy(params.wsiosend.da, da, 6);
		params.wsiosend.proto = proto;

		if (atcmd_data_mode_enable(&params) != 0)
			return ATCMD_ERROR_BUSY;

		return ATCMD_SUCCESS;
	}
}

atcmd_info_t g_atcmd_wsio_sendp =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "SENDP",
	.id = ATCMD_WSIO_SENDP,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = NULL,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_sendp_set,
};

/* AT+WSIOPROTO?: +WSIOPROTO:<proto> (0: none) */
static int _atcmd_wsio_proto_get (int argc, char *argv[])
{
	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	ATCMD_MSG_INFO("WSIOPROTO", "%u", g_atcmd_wsio.rx_proto);

	return ATCMD_SUCCESS;
}

/*
 * AT+WSIOPROTO=<proto>: take that protocol's frames in too, as +WSIORXP
 * (one at a time: a new one replaces the last; 0 none; not the
 * application's, which is always taken). Not saved.
 */
static int _atcmd_wsio_proto_set (int argc, char *argv[])
{
	uint16_t proto;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOPROTO=<proto, 0:none>");
			return ATCMD_SUCCESS;

		case 1:
			if (!_atcmd_wsio_parse_proto(argv[0], &proto, true) || proto == NRC_WSIO_PROTO_APP)
				return ATCMD_ERROR_INVAL;
			break;

		default:
			return ATCMD_ERROR_INVAL;
	}

	if (proto == g_atcmd_wsio.rx_proto)
		return ATCMD_SUCCESS;

	if (g_atcmd_wsio.rx_proto)
		nrc_wsio_register(g_atcmd_wsio.rx_proto, NULL, NULL);
	g_atcmd_wsio.rx_proto = 0;

	if (proto)
	{
		if (nrc_wsio_register(proto, _atcmd_wsio_rx, NULL) != NRC_SUCCESS)
			return ATCMD_ERROR_FAIL;
		g_atcmd_wsio.rx_proto = proto;
	}

	return ATCMD_SUCCESS;
}

atcmd_info_t g_atcmd_wsio_proto =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "PROTO",
	.id = ATCMD_WSIO_PROTO,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_proto_get,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_proto_set,
};

/* AT+WSIOBCMC?: +WSIOBCMC:<1 a unicast copy per station | 0 one group frame> */
static int _atcmd_wsio_bcmc_get (int argc, char *argv[])
{
	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	ATCMD_MSG_INFO("WSIOBCMC", "%d", nrc_wifi_get_4address_bcmc_as_uni() ? 1 : 0);

	return ATCMD_SUCCESS;
}

/*
 * AT+WSIOBCMC=<0|1>: how a group frame goes to the SoftAP's children - 1 one
 * unicast copy per station (ACKed, n x the air time; the driver's default),
 * 0 one group frame (the 3-address + 4-address pair, no ACK). Tree FOTA
 * turns it 0 for a broadcast pass and back after. Modem-global, not saved.
 */
static int _atcmd_wsio_bcmc_set (int argc, char *argv[])
{
	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOBCMC=<0:group frame|1:unicast copies>");
			return ATCMD_SUCCESS;

		case 1:
			if (strcmp(argv[0], "0") != 0 && strcmp(argv[0], "1") != 0)
				return ATCMD_ERROR_INVAL;
			nrc_wifi_set_4address_bcmc_as_uni(argv[0][0] == '1');
			return ATCMD_SUCCESS;

		default:
			return ATCMD_ERROR_INVAL;
	}
}

atcmd_info_t g_atcmd_wsio_bcmc =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "BCMC",
	.id = ATCMD_WSIO_BCMC,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_bcmc_get,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_bcmc_set,
};

/*
 * AT+WSIOBC=<proto>,"<hex>"[,<copies>]: a reliable broadcast to the whole
 * tree (api_wsio.h "Reliable broadcast", nrc_wsio_send_rbc()): the payload
 * (up to ATCMD_WSIO_HEX_MAX bytes) under <proto> (decimal or 0x..; an
 * application's 0x0100.., or 0x0002 - reserved for a module above the tree
 * (api_wsio.h); not 0x0000 / 0x0001 / 0x0003 / 0x0004)
 * in the envelope, <copies> 1..4 group frames from the root (default: the
 * SDK's, 2) - the envelope tells every relay to send its group forward as
 * many times. +WSIOBC:<id> OK; +WSIOEVENT:"BC_DONE",<id>,<status> when the
 * root's last copy went (2) or one did not (3). A node takes it once, under
 * <proto>, as a frame to the broadcast address.
 */
int _atcmd_wsio_bc_set (int argc, char *argv[])
{
	static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	uint8_t buf[ATCMD_WSIO_HEX_MAX];
	int32_t copies = 0;
	uint16_t proto, id;
	int vif, len, rc;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOBC=<proto>,\"<hex>\"[,<copies 1..%u>]", NRC_WSIO_RBC_COPIES_MAX);
			return ATCMD_SUCCESS;

		case 2:
		case 3:
			if (!_atcmd_wsio_parse_proto(argv[0], &proto, false) ||
					proto == NRC_WSIO_PROTO_ACKED || proto == NRC_WSIO_PROTO_RBC)
				return ATCMD_ERROR_INVAL;
			len = _atcmd_wsio_hex_decode(argv[1], buf, sizeof(buf));
			if (len < 1)
				return ATCMD_ERROR_INVAL;
			if (argc == 3 && (atcmd_param_to_int32(argv[2], &copies) != 0 ||
					copies < 1 || copies > NRC_WSIO_RBC_COPIES_MAX))
				return ATCMD_ERROR_INVAL;
			break;

		default:
			return ATCMD_ERROR_INVAL;
	}

	if (!_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;
	vif = nrc_wsio_route_vif(bcast);
	if (vif < 0)
		return ATCMD_ERROR_FAIL;

	id = _atcmd_wsio_next_id();
	rc = nrc_wsio_send_rbc(vif, bcast, proto, buf, (uint16_t)len, NRC_WSIO_TXF_GROUP,
							(uint8_t)copies, _atcmd_wsio_bc_done, NULL, id);
	_atcmd_wsio_count(rc == NRC_WSIO_OK ? &g_atcmd_wsio.tx_ok : &g_atcmd_wsio.tx_err);
	if (rc != NRC_WSIO_OK)
		return _atcmd_wsio_err_rc(rc);

	ATCMD_MSG_INFO("WSIOBC", "%u", id);

	return ATCMD_SUCCESS;
}

/**********************************************************************************************/

static int _atcmd_wsio_rxmode_get (int argc, char *argv[])
{
	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	ATCMD_MSG_INFO("WSIORXMODE", "%d", g_atcmd_wsio.rx_mode);

	return ATCMD_SUCCESS;
}

static int _atcmd_wsio_rxmode_set (int argc, char *argv[])
{
	int8_t mode;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIORXMODE=<0:binary|1:hex>");
			return ATCMD_SUCCESS;

		case 1:
			if (atcmd_param_to_int8(argv[0], &mode) != 0 ||
					mode < ATCMD_WSIO_RXMODE_BINARY || mode > ATCMD_WSIO_RXMODE_HEX)
				return ATCMD_ERROR_INVAL;
			g_atcmd_wsio.rx_mode = mode;
			return ATCMD_SUCCESS;

		default:
			return ATCMD_ERROR_INVAL;
	}
}

atcmd_info_t g_atcmd_wsio_rxmode =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "RXMODE",
	.id = ATCMD_WSIO_RXMODE,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_rxmode_get,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_rxmode_set,
};

/**********************************************************************************************/

/*
 * AT+WSIOTXRES=<0|1>: the next-hop TX result of each AT+WSIOSEND frame,
 * +WSIOEVENT:"TX_RESULT","<mac>",<id>,<status> - status 0 acked, 1 no ACK,
 * 2 unconfirmed (group frame, flooded, buffered for a dozing station, or no
 * result within 5 s), 3 dropped by the MAC (link lost). One hop only.
 * Up to NRC_WSIO_TX_TRACK frames can wait for a result; past that a send is
 * refused as "no buffer". Off by default.
 */
static int _atcmd_wsio_txres_get (int argc, char *argv[])
{
	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	ATCMD_MSG_INFO("WSIOTXRES", "%d", g_atcmd_wsio.tx_result ? 1 : 0);

	return ATCMD_SUCCESS;
}

static int _atcmd_wsio_txres_set (int argc, char *argv[])
{
	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOTXRES=<0:off|1:on>");
			return ATCMD_SUCCESS;

		case 1:
			if (strcmp(argv[0], "0") != 0 && strcmp(argv[0], "1") != 0)
				return ATCMD_ERROR_INVAL;
			g_atcmd_wsio.tx_result = argv[0][0] == '1';
			return ATCMD_SUCCESS;

		default:
			return ATCMD_ERROR_INVAL;
	}
}

atcmd_info_t g_atcmd_wsio_txres =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "TXRES",
	.id = ATCMD_WSIO_TXRES,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_txres_get,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_txres_set,
};

/**********************************************************************************************/

static int _atcmd_wsio_stat_get (int argc, char *argv[])
{
	nrc_wsio_stats_t st;
	int ap_vif = nrc_wsio_ap_vif();

	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	nrc_wsio_get_stats(&st);

	ATCMD_MSG_INFO("WSIOSTAT", "\"AT\",%u,%u,%u,%u,%u",
			(unsigned)g_atcmd_wsio.tx_ok, (unsigned)g_atcmd_wsio.tx_err,
			(unsigned)g_atcmd_wsio.rx_frames, (unsigned)g_atcmd_wsio.rx_drop,
			(unsigned)g_atcmd_wsio.q_frames);
	ATCMD_MSG_INFO("WSIOSTAT", "\"TXRES\",%u,%u,%u,%u",
			(unsigned)g_atcmd_wsio.tx_status[NRC_WSIO_TX_ACKED],
			(unsigned)g_atcmd_wsio.tx_status[NRC_WSIO_TX_NOACK],
			(unsigned)g_atcmd_wsio.tx_status[NRC_WSIO_TX_UNCONFIRMED],
			(unsigned)g_atcmd_wsio.tx_status[NRC_WSIO_TX_DROPPED]);
	ATCMD_MSG_INFO("WSIOSTAT", "\"L2\",%u,%u,%u,%u,%u,%u,%u,%u,%u",
			(unsigned)st.tx_ok, (unsigned)st.tx_err, (unsigned)st.rx_dispatched,
			(unsigned)st.rx_unhandled, (unsigned)st.fwd_up, (unsigned)st.fwd_down,
			(unsigned)st.fwd_drop, (unsigned)st.unknown_ucast_flood,
			(unsigned)st.unknown_ucast_drop);
	ATCMD_MSG_INFO("WSIOSTAT", "\"SYS\",%u,%u,%u",
			ap_vif >= 0 ? (unsigned)nrc_wifi_softap_get_sta_num(ap_vif) : 0,
			(unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize());

	return ATCMD_SUCCESS;
}

static int _atcmd_wsio_stat_set (int argc, char *argv[])
{
	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOSTAT=0");
			return ATCMD_SUCCESS;

		case 1:
			if (strcmp(argv[0], "0") != 0)
				return ATCMD_ERROR_INVAL;
			nrc_wsio_clear_stats();
			portENTER_CRITICAL();
			g_atcmd_wsio.tx_ok = g_atcmd_wsio.tx_err = 0;
			g_atcmd_wsio.rx_frames = 0;
			g_atcmd_wsio.rx_drop = g_atcmd_wsio.rx_drop_reported = 0;
			memset(g_atcmd_wsio.tx_status, 0, sizeof(g_atcmd_wsio.tx_status));
			portEXIT_CRITICAL();
			return ATCMD_SUCCESS;

		default:
			return ATCMD_ERROR_INVAL;
	}
}

atcmd_info_t g_atcmd_wsio_stat =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "STAT",
	.id = ATCMD_WSIO_STAT,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_stat_get,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_stat_set,
};

#endif /* #if defined(CONFIG_ATCMD_WSIO) */
