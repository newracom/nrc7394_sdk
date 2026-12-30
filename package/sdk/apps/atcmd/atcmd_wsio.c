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
 * The root of a WSIO tree over AT. The firmware has no IP stack: the host
 * addresses the tree nodes by MAC and exchanges NRC_WSIO_PROTO_APP frames
 * with them. Command reference: docs/atcmd_wsio.md.
 *
 * This file is the tree root's core: its start, stop and role (AT+WSIO, the
 * root SoftAP's profile, the tree service and Smart Connection started on
 * it, the WSIO group's registration), the event queue and the WSIO AT task.
 * The commands by layer: the WSIO L2's in atcmd_wsio_tx.c (and the L2-only
 * atcmd_wsio_fwup.c, atcmd_wsio_test.c), the tree service's in
 * atcmd_wsio_tree.c and atcmd_wsio_cfg.c.
 */

#include "atcmd.h"

#if defined(CONFIG_ATCMD_WSIO)

#include "atcmd_wsio_i.h"

atcmd_wsio_state_t g_atcmd_wsio;

/* a group frame to the root's children at each SoftAP start: 0 one group
 * frame (the 3-address + 4-address pair; the nodes' group key holds since
 * the umac GTK slot fix), 1 one unicast copy per station (the driver's own
 * default; a tree that still has nodes without the fix) */
#define ATCMD_WSIO_BCMC_AS_UNI	0

/**********************************************************************************************/

bool _atcmd_wsio_parse_mac (const char *param, uint8_t mac[6])
{
	char str[ATCMD_STR_SIZE(17)];
	unsigned int v[6];
	int i;

	if (!param)
		return false;

	if (param[0] == '"')
	{
		if (!atcmd_param_to_str(param, str, sizeof(str)))
			return false;
		param = str;
	}

	if (strlen(param) != 17 ||
			sscanf(param, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
		return false;

	for (i = 0 ; i < 6 ; i++)
	{
		if (v[i] > 0xff)
			return false;
		mac[i] = (uint8_t)v[i];
	}

	return true;
}

static int _atcmd_wsio_hex_val (char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* "<hex>" or <hex> into buf; the byte count, or -1 */
int _atcmd_wsio_hex_decode (const char *param, uint8_t *buf, int size)
{
	int len = strlen(param);
	int i, n = 0;

	if (len >= 2 && param[0] == '"' && param[len - 1] == '"')
	{
		param++;
		len -= 2;
	}

	if (len == 0 || (len & 1) || len / 2 > size)
		return -1;

	for (i = 0 ; i < len ; i += 2)
	{
		int h = _atcmd_wsio_hex_val(param[i]);
		int l = _atcmd_wsio_hex_val(param[i + 1]);

		if (h < 0 || l < 0)
			return -1;

		buf[n++] = (uint8_t)((h << 4) | l);
	}

	return n;
}

/* the AT security strings (atcmd_wifi.c), indexed by tWIFI_SECURITY */
static const char *const g_atcmd_wsio_sec_str[] =
{
	[WIFI_SEC_OPEN] = "open",
	[WIFI_SEC_WPA2] = "wpa2-psk",
	[WIFI_SEC_WPA3_OWE] = "wpa3-owe",
	[WIFI_SEC_WPA3_SAE] = "wpa3-sae",
};

static tWIFI_SECURITY _atcmd_wsio_sec_mode (const char *security)
{
	int i;

	for (i = 0 ; security && i < (int)(sizeof(g_atcmd_wsio_sec_str) / sizeof(g_atcmd_wsio_sec_str[0])) ; i++)
	{
		if (g_atcmd_wsio_sec_str[i] && strcmp(security, g_atcmd_wsio_sec_str[i]) == 0)
			return (tWIFI_SECURITY)i;
	}

	return WIFI_SEC_OPEN;
}

void _atcmd_wsio_count (uint32_t *counter)
{
	portENTER_CRITICAL();
	(*counter)++;
	portEXIT_CRITICAL();
}

/* what an nrc_wsio_send*() error is, for +WSIOEVENT:"SEND_ERROR" */
static const char *_atcmd_wsio_err_str (int rc)
{
	switch (rc)
	{
		case NRC_WSIO_ERR_ARG:
			return "bad parameter";
		case NRC_WSIO_ERR_NOLINK:
			return "no link";
		case NRC_WSIO_ERR_NOMEM:
			return "no buffer";
		case NRC_WSIO_ERR_NOROUTE:
			return "no route";
		default:
			return "fail";
	}
}

int _atcmd_wsio_err_rc (int rc)
{
	switch (rc)
	{
		case NRC_WSIO_OK:
			return ATCMD_SUCCESS;
		case NRC_WSIO_ERR_NOMEM:
			return ATCMD_ERROR_NOMEM;
		case NRC_WSIO_ERR_ARG:
			return ATCMD_ERROR_INVAL;
		default:
			return ATCMD_ERROR_FAIL;
	}
}

/**********************************************************************************************/

/* An event nobody will take (the task stopped) is freed. */
void _atcmd_wsio_ev_push (wsio_ev_t *ev)
{
	bool queued = false;

	ev->next = NULL;

	portENTER_CRITICAL();
	if (g_atcmd_wsio.task)
	{
		if (g_atcmd_wsio.tail)
			g_atcmd_wsio.tail->next = ev;
		else
			g_atcmd_wsio.head = ev;
		g_atcmd_wsio.tail = ev;
		/* in here: the task cannot exit between the check and this */
		xTaskNotifyGive(g_atcmd_wsio.task);
		queued = true;
	}
	else if (ev->type == WSIO_EV_RX)
	{
		g_atcmd_wsio.q_frames--;
		g_atcmd_wsio.q_bytes -= ev->len;
	}
	portEXIT_CRITICAL();

	if (!queued)
		_atcmd_free(ev);
}

static wsio_ev_t *_atcmd_wsio_ev_pop (void)
{
	wsio_ev_t *ev;

	portENTER_CRITICAL();
	ev = g_atcmd_wsio.head;
	if (ev)
	{
		g_atcmd_wsio.head = ev->next;
		if (!g_atcmd_wsio.head)
			g_atcmd_wsio.tail = NULL;
		if (ev->type == WSIO_EV_RX)
		{
			g_atcmd_wsio.q_frames--;
			g_atcmd_wsio.q_bytes -= ev->len;
			g_atcmd_wsio.pop_tick = xTaskGetTickCount();
		}
	}
	portEXIT_CRITICAL();

	return ev;
}

wsio_ev_t *_atcmd_wsio_ev_new (uint8_t type, const uint8_t *mac)
{
	wsio_ev_t *ev = _atcmd_malloc(sizeof(wsio_ev_t));

	if (ev)
	{
		memset(ev, 0, sizeof(wsio_ev_t));
		ev->type = type;
		if (mac)
			memcpy(ev->mac, mac, 6);
	}

	return ev;
}

/* a frame not taken: refused (no ACK, sent again) while the host drains the
 * queue, else acked and dropped (_atcmd_wsio_rx()) */
#define ATCMD_WSIO_REFUSE_MS	10000

static void _atcmd_wsio_refuse (void)
{
	if (g_atcmd_wsio.pop_tick &&
		(xTaskGetTickCount() - g_atcmd_wsio.pop_tick) < pdMS_TO_TICKS(ATCMD_WSIO_REFUSE_MS))
		nrc_wsio_rx_refuse();
}

/* the application channel's LINKSTAT kind (the WSIO samples' 0x03,
 * multi_role_wsio_comm.h): a node's state, asked for again by the host's
 * next poll */
#define ATCMD_WSIO_APP_LINKSTAT	0x03

/*
 * The part of the queue a LINKSTAT may not take: kept for every other frame
 * - a node's ACK of the host's command (CTRL 0x05, op 0x81), its events and
 * AT+WSIOPROTO's protocol. A tree of ~200 nodes reporting fills the queue
 * with LINKSTATs; an ACK arriving then was dropped and the host could not
 * tell (SWQV-2061 C-1). A quarter of each limit: 4 frames, and 4 of the
 * largest tree payload (NRC_WSIO_TREE_PAYLOAD_MAX 480 B, 1920 B) fit in
 * 2048 B; the LINKSTATs keep 12 frames / 6 KB.
 */
#define ATCMD_WSIO_RXQ_RSV_FRAMES	4
#define ATCMD_WSIO_RXQ_RSV_BYTES	2048

/* the queue has no room for a frame of len bytes; bulk: a LINKSTAT, which
 * stops at the limits less the reserve */
static inline bool _atcmd_wsio_rxq_full (uint16_t q_frames, uint32_t q_bytes, uint16_t len,
										bool bulk)
{
	uint16_t max_frames = ATCMD_WSIO_RXQ_FRAMES;
	uint32_t max_bytes = ATCMD_WSIO_RXQ_BYTES;

	if (bulk)
	{
		max_frames -= ATCMD_WSIO_RXQ_RSV_FRAMES;
		max_bytes -= ATCMD_WSIO_RXQ_RSV_BYTES;
	}

	return q_frames >= max_frames || q_bytes + len > max_bytes;
}

/* MAC RX task: queue it, never block; the protocol goes in v[0] (+WSIORXD
 * for the application's, +WSIORXP for AT+WSIOPROTO's) */
void _atcmd_wsio_rx (int vif_id, const uint8_t *sa, const uint8_t *da, uint16_t proto,
							const uint8_t *payload, uint16_t len, void *ctx)
{
	wsio_ev_t *ev;
	bool full, nohost, linkstat;

	(void)vif_id;
	(void)da;
	(void)ctx;

	/* A host that does not read (atcmd_transmit() stalled): a LINKSTAT is
	 * not queued for it - acked and dropped at once, counted. Events and the
	 * other protocols queue while there is room, as they did. */
	linkstat = proto == NRC_WSIO_PROTO_APP && len && payload[0] == ATCMD_WSIO_APP_LINKSTAT;
	nohost = linkstat && !atcmd_host_reads();

	/* not taken (nrc_wsio_rx_refuse()): an acked frame then goes unacked and
	 * its sender sends it again - the queue full or no memory while the host
	 * drains it (a frame taken within ATCMD_WSIO_REFUSE_MS), a moment's
	 * state. A host that stopped reading, or one not there yet (before the
	 * HIF opens), would leave every node without an ACK past its uplink dead
	 * (a rejoin storm): those stay acked and dropped as before. A LINKSTAT
	 * past the limits less the reserve takes the same way. */
	portENTER_CRITICAL();
	g_atcmd_wsio.rx_frames++;
	full = nohost || _atcmd_wsio_rxq_full(g_atcmd_wsio.q_frames, g_atcmd_wsio.q_bytes, len,
										  linkstat);
	if (full)
		g_atcmd_wsio.rx_drop++;
	else
	{
		/* reserved now, released by the pop or below */
		g_atcmd_wsio.q_frames++;
		g_atcmd_wsio.q_bytes += len;
	}
	portEXIT_CRITICAL();

	if (full)
	{
		if (!nohost)
			_atcmd_wsio_refuse();
		return;
	}

	ev = _atcmd_malloc(sizeof(wsio_ev_t) + len);
	if (!ev)
	{
		portENTER_CRITICAL();
		g_atcmd_wsio.q_frames--;
		g_atcmd_wsio.q_bytes -= len;
		g_atcmd_wsio.rx_drop++;
		portEXIT_CRITICAL();
		_atcmd_wsio_refuse();
		return;
	}

	ev->type = WSIO_EV_RX;
	memcpy(ev->mac, sa, 6);
	ev->v[0] = proto;
	ev->len = len;
	if (len)
		memcpy(ev->data, payload, len);

	_atcmd_wsio_ev_push(ev);
}

/* system task (a work-queue item): queue it, return quickly */
static void _atcmd_wsio_tx_status (int vif_id, const uint8_t *da, uint32_t cookie,
									nrc_wsio_tx_status_t st, void *ctx)
{
	wsio_ev_t *ev;

	(void)vif_id;
	(void)ctx;

	portENTER_CRITICAL();
	if ((unsigned)st < 4)
		g_atcmd_wsio.tx_status[st]++;
	portEXIT_CRITICAL();

	ev = _atcmd_wsio_ev_new(WSIO_EV_TX_RESULT, da);
	if (!ev)
		return;

	ev->v[0] = cookie;
	ev->v[1] = st;

	_atcmd_wsio_ev_push(ev);
}

/* AT+WSIOBC's end (the timer service, a sender's task, the AT task):
 * queue it */
void _atcmd_wsio_bc_done (int vif_id, const uint8_t *da, uint32_t cookie,
									nrc_wsio_tx_status_t st, void *ctx)
{
	wsio_ev_t *ev = _atcmd_wsio_ev_new(WSIO_EV_BC_DONE, NULL);

	(void)vif_id;
	(void)da;
	(void)ctx;

	if (!ev)
		return;

	ev->v[0] = cookie;
	ev->v[1] = st;

	_atcmd_wsio_ev_push(ev);
}

/*
 * One URC in one atcmd_transmit(), so no other output lands inside it.
 *   binary : +WSIORXD:<len>,"<mac>" CR LF <len bytes>, as +RXD
 *   hex    : +WSIORXD:<len>,"<mac>","<hex>" CR LF
 */
static void _atcmd_wsio_emit_rx (wsio_ev_t *ev)
{
	static const char hex[] = "0123456789ABCDEF";
	bool bin = g_atcmd_wsio.rx_mode == ATCMD_WSIO_RXMODE_BINARY;
	int size = 48 + (bin ? ev->len : ev->len * 2);
	char *buf = _atcmd_malloc(size);
	int n, i;

	if (!buf)
	{
		_atcmd_wsio_count(&g_atcmd_wsio.rx_drop);
		return;
	}

	if (ev->v[0] != NRC_WSIO_PROTO_APP)
		n = snprintf(buf, size, "+WSIORXP:%u,%u," MAC_FMT, (unsigned)ev->v[0], ev->len,
					MAC_ARG(ev->mac));
	else
		n = snprintf(buf, size, "+WSIORXD:%u," MAC_FMT, ev->len, MAC_ARG(ev->mac));

	if (bin)
	{
		n += snprintf(buf + n, size - n, "\r\n");
		memcpy(buf + n, ev->data, ev->len);
		n += ev->len;
	}
	else
	{
		n += snprintf(buf + n, size - n, ",\"");
		for (i = 0 ; i < ev->len ; i++)
		{
			buf[n++] = hex[ev->data[i] >> 4];
			buf[n++] = hex[ev->data[i] & 0xf];
		}
		buf[n++] = '"';
		buf[n++] = '\r';
		buf[n++] = '\n';
	}

	atcmd_transmit(buf, n);
	_atcmd_free(buf);
}

static void _atcmd_wsio_task (void *arg)
{
	wsio_ev_t *ev;
	uint32_t drop;
	bool report;

	(void)arg;

	while (!g_atcmd_wsio.stop)
	{
		ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));

		while ((ev = _atcmd_wsio_ev_pop()) != NULL)
		{
			switch (ev->type)
			{
				case WSIO_EV_RX:
					_atcmd_wsio_emit_rx(ev);
					break;

				case WSIO_EV_TX_RESULT:
					ATCMD_MSG_WSIO_EVENT("\"TX_RESULT\"," MAC_FMT ",%u,%u",
							MAC_ARG(ev->mac), (unsigned)ev->v[0], (unsigned)ev->v[1]);
					break;

				case WSIO_EV_PING:
					ATCMD_MSG_EVENT("WSIOPING", MAC_FMT ",%u,%u",
							MAC_ARG(ev->mac), (unsigned)ev->v[0], (unsigned)ev->v[1]);
					break;

				case WSIO_EV_PING_DONE:
					ATCMD_MSG_WSIO_EVENT("\"PING_DONE\"," MAC_FMT ",%u,%u,%u,%u",
							MAC_ARG(ev->mac), (unsigned)ev->v[0], (unsigned)ev->v[1],
							(unsigned)ev->v[2], (unsigned)ev->v[3]);
					break;

				case WSIO_EV_TREE_FAIL:
					ATCMD_MSG_WSIO_EVENT("\"TREE_FAIL\"");
					break;

				case WSIO_EV_NODE:
					_atcmd_wsio_emit_node(ev);
					break;

				case WSIO_EV_BC_DONE:
					ATCMD_MSG_WSIO_EVENT("\"BC_DONE\",%u,%u",
							(unsigned)ev->v[0], (unsigned)ev->v[1]);
					break;
			}

			_atcmd_free(ev);
		}

		/* one snapshot with the clear of AT+WSIOSTAT=0: no "RX_DROP",0 */
		portENTER_CRITICAL();
		drop = g_atcmd_wsio.rx_drop;
		report = drop != g_atcmd_wsio.rx_drop_reported;
		g_atcmd_wsio.rx_drop_reported = drop;
		portEXIT_CRITICAL();

		if (report)
		{
			ATCMD_MSG_WSIO_EVENT("\"RX_DROP\",%u", (unsigned)drop);
		}
	}

	/* atcmd_wsio_disable(): nothing is queued once the handle is gone */
	portENTER_CRITICAL();
	g_atcmd_wsio.task = NULL;
	portEXIT_CRITICAL();

	vTaskDelete(NULL);
}

/**********************************************************************************************/

/*
 * NVS keys of this build. The SoftAP's network (the last AT+WSOFTAP that
 * started) is what AT+WSOFTAP? shows for a SoftAP fast connect restored.
 */
#define NVS_WSIO_AP_SSID	"wsio_ap_ssid"
#define NVS_WSIO_AP_SEC		"wsio_ap_sec"
#define NVS_WSIO_AP_PW		"wsio_ap_pw"
#define NVS_WSIO_MAXSTA		"wsio_maxsta"	/* u8 AT+WMAXSTA, 0: MAX_STA */
#define NVS_WSIO_ON			"wsio_auto"		/* u8 AT+WSIO; absent: on */


#if defined(SUPPORT_NVS_FLASH)
static bool _atcmd_wsio_nvs_get_u8 (const char *key, uint8_t *v)
{
	nvs_handle_t h = 0;
	bool ok;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) != NVS_OK)
		return false;
	ok = nvs_get_u8(h, key, v) == NVS_OK;
	nvs_close(h);

	return ok;
}

/* written only when it changed */
static bool _atcmd_wsio_nvs_set_u8 (const char *key, uint8_t v)
{
	nvs_handle_t h = 0;
	uint8_t cur;
	bool ok;

	if (_atcmd_wsio_nvs_get_u8(key, &cur) && cur == v)
		return true;
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK)
		return false;
	ok = nvs_set_u8(h, key, v) == NVS_OK && nvs_commit(h) == NVS_OK;
	nvs_close(h);

	if (!ok)
		_atcmd_wsio_info("%s not saved", key);

	return ok;
}

static bool _atcmd_wsio_net_load (atcmd_wsio_net_t *net)
{
	nvs_handle_t h = 0;
	size_t len;
	bool ok;

	memset(net, 0, sizeof(*net));

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) != NVS_OK)
		return false;

	len = sizeof(net->ssid);
	ok = nvs_get_str(h, NVS_WSIO_AP_SSID, net->ssid, &len) == NVS_OK &&
		 nvs_get_u8(h, NVS_WSIO_AP_SEC, &net->security) == NVS_OK;
	len = sizeof(net->password);
	if (ok && nvs_get_str(h, NVS_WSIO_AP_PW, net->password, &len) != NVS_OK)
		net->password[0] = '\0';

	nvs_close(h);

	net->ssid[sizeof(net->ssid) - 1] = '\0';
	net->password[sizeof(net->password) - 1] = '\0';

	return ok && net->ssid[0] && net->security <= WIFI_SEC_WPA3_SAE;
}

/* written only when it changed */
static void _atcmd_wsio_net_save (const char *ssid, const char *security, const char *password)
{
	atcmd_wsio_net_t cur, net;
	nvs_handle_t h = 0;
	bool ok;

	if (!ssid || !ssid[0])
		return;

	memset(&net, 0, sizeof(net));
	snprintf(net.ssid, sizeof(net.ssid), "%s", ssid);
	net.security = _atcmd_wsio_sec_mode(security);
	snprintf(net.password, sizeof(net.password), "%s", password ? password : "");

	if (_atcmd_wsio_net_load(&cur) && memcmp(&cur, &net, sizeof(net)) == 0)
		return;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK)
		return;

	ok = nvs_set_str(h, NVS_WSIO_AP_SSID, net.ssid) == NVS_OK &&
		 nvs_set_u8(h, NVS_WSIO_AP_SEC, net.security) == NVS_OK &&
		 nvs_set_str(h, NVS_WSIO_AP_PW, net.password) == NVS_OK &&
		 nvs_commit(h) == NVS_OK;

	nvs_close(h);

	if (!ok)
		_atcmd_wsio_info("softap network not saved");
}
#else
static bool _atcmd_wsio_nvs_get_u8 (const char *key, uint8_t *v)
{
	(void)key; (void)v;
	return false;
}

static bool _atcmd_wsio_nvs_set_u8 (const char *key, uint8_t v)
{
	(void)key; (void)v;
	return false;
}

static bool _atcmd_wsio_net_load (atcmd_wsio_net_t *net)
{
	memset(net, 0, sizeof(*net));
	return false;
}

static void _atcmd_wsio_net_save (const char *ssid, const char *security, const char *password)
{
	(void)ssid; (void)security; (void)password;
}
#endif

/* WSIO for AT+WSOFTAP: on unless AT+WSIO=0 */
bool atcmd_wsio_on (void)
{
	uint8_t v;

	return !_atcmd_wsio_nvs_get_u8(NVS_WSIO_ON, &v) || v != 0;
}


/* AT+WFASTCONN? (atcmd_wifi.c): this boot's SoftAP came from its fast
 * connect record */
bool atcmd_wsio_fast_connect_restored (void)
{
	return g_atcmd_wsio.restored;
}


uint8_t atcmd_wsio_max_num_sta_ceiling (void)
{
	return ATCMD_WSIO_MAX_NUM_STA;
}

/* AT+WMAXSTA: the root's SoftAP takes it from here on, after a reset too */
void atcmd_wsio_max_num_sta_set (uint8_t max_num_sta)
{
	g_atcmd_wsio.max_sta_user = max_num_sta;
	_atcmd_wsio_nvs_set_u8(NVS_WSIO_MAXSTA, max_num_sta);
}

static uint8_t _atcmd_wsio_max_num_sta (void)
{
	uint8_t v;

	if (g_atcmd_wsio.max_sta_user == 0 && _atcmd_wsio_nvs_get_u8(NVS_WSIO_MAXSTA, &v) &&
			v <= ATCMD_WSIO_MAX_NUM_STA)
		g_atcmd_wsio.max_sta_user = v;

	return g_atcmd_wsio.max_sta_user ? g_atcmd_wsio.max_sta_user : ATCMD_WSIO_MAX_NUM_STA;
}

static void _atcmd_wsio_set_max_num_sta (int vif_id)
{
	uint8_t n = _atcmd_wsio_max_num_sta();

	if (nrc_wifi_softap_set_max_num_sta(vif_id, n) != WIFI_SUCCESS)
	{
		_atcmd_wsio_info("max_num_sta %u not set", n);
		if (nrc_wifi_softap_get_max_num_sta(vif_id, &n) != WIFI_SUCCESS)
			return;
	}

	atcmd_wifi_softap_max_num_sta_sync(n);
}

/**********************************************************************************************/

bool _atcmd_wsio_root_running (void)
{
	return g_atcmd_wsio.services && atcmd_wifi_softap_active();
}

/*
 * The root's rates: the beacon MCS, and with the many-station profile
 * (NRC_AP_RATE_CONTROL 0) no rate control state per station and a fixed MCS
 * (AT+WMCS / AT+WRATECTRL over it until the next start). Before a start
 * (atcmd_wsio_softap_conf()) and after it (_atcmd_wsio_root_setup()): a
 * fast connect restore starts the SoftAP without the former.
 */
static void _atcmd_wsio_root_rate (int vif_id)
{
	nrc_wsio_tree_cfg_t tc;

	/* the tree setting bcn_mcs_root (AT+WSIOCFG; a change on a running
	 * root: at once, by the tree service) at 1 MHz */
	nrc_wsio_tree_cfg_get(&tc);
	if (nrc_wifi_set_beacon_mcs(vif_id, (int8_t)tc.bcn_mcs_root) != WIFI_SUCCESS ||
	    nrc_wifi_set_beacon_bw_1m(vif_id, true) != WIFI_SUCCESS)
		_atcmd_wsio_info("beacon mcs %u not set", tc.bcn_mcs_root);
#if defined(NRC_AP_RATE_CONTROL)
	if (nrc_wifi_set_rate_control(vif_id, NRC_AP_RATE_CONTROL) != WIFI_SUCCESS)
		_atcmd_wsio_info("rate control not set");
	else if (!NRC_AP_RATE_CONTROL && nrc_wifi_set_mcs(ATCMD_WSIO_MCS) != WIFI_SUCCESS)
		_atcmd_wsio_info("fixed mcs %u not set", ATCMD_WSIO_MCS);
#endif
}

/*
 * The root's auth control and rates, after each start (AT+WSOFTAP, a restart
 * of a running root, or a fast connect restore). The SAE admission
 * (anti-clogging, stale commit drop) is the SoftAP's own:
 * softap_many_sta_profile.mk.
 */
static void _atcmd_wsio_root_setup (int vif_id)
{
	uint8_t on = 0, slot = 0, ti_min = 0, ti_max = 0, scale = 0;
	nrc_wsio_tree_cfg_t tc;

	_atcmd_wsio_root_rate(vif_id);

	/* a group frame to the children: one group frame by default - the
	 * nodes' group key holds (the umac GTK slot fix) and a broadcast costs
	 * one air time
	 * instead of one per station; ATCMD_WSIO_BCMC_AS_UNI 1 (above) for a
	 * unicast copy per station (nodes without the GTK fix in the tree) */
	nrc_wifi_set_4address_bcmc_as_uni(!!ATCMD_WSIO_BCMC_AS_UNI);
	_atcmd_wsio_info("root group frames: %s (WSIO_BCMC_AS_UNI %d)",
					ATCMD_WSIO_BCMC_AS_UNI ? "a unicast copy per station" : "one group frame",
					ATCMD_WSIO_BCMC_AS_UNI ? 1 : 0);

#if defined(CONFIG_NRC_SOFTAP_AUTH_CONTROL_SLOT)
	/* the many-station SoftAP profile's (make SOFTAP_AUTH_CONTROL=0: off) -
	 * the nodes' SAE timeout (8 s) outlasts a slot, and their joins after
	 * a reset or a power return spread over the delay it advertises */
	if (nrc_wifi_set_enable_auth_control(vif_id, true) != WIFI_SUCCESS ||
			nrc_wifi_set_auth_control_param(CONFIG_NRC_SOFTAP_AUTH_CONTROL_SLOT,
				CONFIG_NRC_SOFTAP_AUTH_CONTROL_TI_MIN,
				CONFIG_NRC_SOFTAP_AUTH_CONTROL_TI_MAX) != WIFI_SUCCESS ||
			nrc_wifi_set_auth_control_scale(CONFIG_NRC_SOFTAP_AUTH_CONTROL_SCALE) != WIFI_SUCCESS)
		_atcmd_wsio_info("root auth control not set");
#endif
	/* the root answers every probe (the tree setting presp_always;
	 * AT+WPRESP at run time): a tree whose nodes spread their discovery */
	nrc_wsio_tree_cfg_get(&tc);
	if (tc.presp_always)
	{
		nrc_presp_policy_t p;

		if (nrc_wifi_softap_get_presp_policy(vif_id, &p) == WIFI_SUCCESS) {
			p.mode = NRC_PRESP_MODE_ALWAYS;
			p.rate_cap = 20;
			p.ssid_filter = 1;
			if (nrc_wifi_softap_set_presp_policy(vif_id, &p) != WIFI_SUCCESS)
				_atcmd_wsio_info("root probe responses not set");
		}
	}

	/* what the beacon advertises, whoever set it (the fast connect record
	 * restores the SoftAP with the setting it was saved with) */
	if (nrc_wifi_get_enable_auth_control(vif_id, &on) == WIFI_SUCCESS && on)
	{
		nrc_wifi_get_auth_control_param(&slot, &ti_min, &ti_max);
		nrc_wifi_get_auth_control_scale(&scale);
	}
	_atcmd_wsio_info("root auth control %s (slot %u TU, TI %u..%u BI, scale %u)",
					on ? "on" : "off", (unsigned)slot, (unsigned)ti_min,
					(unsigned)ti_max, (unsigned)scale);
	/* from that interval (a crowd's), narrower while few join (the tree
	 * setting dac_adapt; "wsio dac" on the console) */
	if (tc.dac_adapt && on &&
			nrc_wifi_softap_set_auth_control_adapt(vif_id, true, 0, 0) != WIFI_SUCCESS)
		_atcmd_wsio_info("root auth control adaptation not started");
}

static void _atcmd_wsio_root_up_event (int vif_id, bool restored)
{
	uint8_t mac[6];

	if (nrc_wsio_get_mac(vif_id, mac) != NRC_SUCCESS)
		memset(mac, 0, sizeof(mac));

	ATCMD_MSG_WSIO_EVENT("\"ROOT_UP\"," MAC_FMT ",%d,%d", MAC_ARG(mac), restored ? 1 : 0,
						ATCMD_WSIO_ROLE_ROOT);
}

/*
 * The root's services on the running SoftAP, as the WSIO samples run their
 * root (sample_wsio_tree/wsio/wsio_node.c): the tree's L2 settings
 * (nrc_wsio_tree_node_start(): the tree timing, the OUI, Smart Connection's IE
 * slots), the tree table age, the tree service as root and Smart
 * Connection's hop 0 advertisement. hostapd deauths the old BSS once as the
 * SoftAP comes up; a restored SoftAP keeps its stations.
 */
static int _atcmd_wsio_root_start (int vif_id, bool restored, const char *ssid,
									tWIFI_SECURITY security)
{
	nrc_wsio_tree_node_cfg_t cfg;
	nrc_wsio_tree_cfg_t tc;
	smart_connection_param_t p;
	uint32_t idle = 0, retry = 0;

	if (g_atcmd_wsio.services)
		return 0;

	if (vif_id != ATCMD_WSIO_ROOT_AP_VIF)
	{
		_atcmd_wsio_info("softap on vif %d, the root runs on vif %d", vif_id,
						ATCMD_WSIO_ROOT_AP_VIF);
		ATCMD_MSG_WSIO_EVENT("\"ROOT_FAIL\"");
		return -1;
	}

	/* the tree settings (AT+WSIOCFG): the relay stretch the tree shares,
	 * the OUI; no uplink, no beacon-loss time. nrc_wsio_tree_node_start()
	 * applies the live ones - the acked uplink, the nodes' heartbeat the
	 * table ages by, Smart Connection's detached fast */
	nrc_wsio_tree_cfg_get(&tc);
	memset(&cfg, 0, sizeof(cfg));
	cfg.sta_vif = -1;
	cfg.ap_vif = vif_id;
	cfg.bcn_interval = WSIO_BEACON_INTERVAL_TU;
	cfg.bi_ofs_min_tu = tc.bi_ofs_min_tu;
	cfg.bi_ofs_max_tu = tc.bi_ofs_max_tu;
	memcpy(cfg.oui, tc.oui, sizeof(cfg.oui));
	cfg.log_tag = tc.log_tag ? tc.log_tag : ATCMD_WSIO_LOG_TAG;

	if (nrc_wsio_tree_node_start(&cfg) != NRC_SUCCESS)
		goto fail;

#if defined(CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_S)
	/* the SoftAP's idle expiry: the tree table ages entries out at
	 * NRC_WSIO_TREE_AGE_FACTOR x it ("auto"; a restored SoftAP keeps its
	 * record's, AT+WBSSMAXIDLE? shows the start's); without it the root
	 * expires no child and its table ages entries by itself */
	{
		uint16_t period;
		uint8_t r;

		atcmd_wifi_softap_bss_max_idle(&period, &r);
		idle = period;
		retry = r;
	}
#endif
	/* "auto" covers two heartbeats of a node that only reports when asked
	 * (2 x 300 s would equal a 600 s heartbeat: a polling pause would make
	 * the table flap at its edge): nrc_wsio_tree_node_start() declared the
	 * heartbeat_s setting before the age below, which logs the limit that
	 * follows from it */
	nrc_wsio_tree_root_age(idle, retry, -1);

	if (nrc_wsio_tree_start(true, -1, vif_id) != NRC_SUCCESS)
		goto fail;

	/* advertise hop 0 so roamers can find the top of the tree; the root
	 * never roams, the rest is as the samples' */
	nrc_wsio_tree_sc_param(&p);
	p.role = SC_ROLE_ROOT;
	p.vif = -1;
	p.ap_vif = vif_id;
	p.roam_conn_timeout = security == WIFI_SEC_WPA3_SAE ? 40000 :
			      security == WIFI_SEC_WPA2 ? 25000 : 15000;
	p.sig_margin = 10;
	p.sig_min = -70;
	p.ssid_len = ssid ? (uint8_t)strnlen(ssid, MAX_SSID_LENGTH) : 0;
	if (p.ssid_len)
		memcpy(p.ssid, ssid, p.ssid_len);
	smart_connection_set_parent_select(SC_PARENT_SELECT_SCORE);
	if (smart_connection_set_hop_max(NRC_WSIO_TREE_HOP_MAX) != 0)
		_atcmd_wsio_info("hop max %d rejected", NRC_WSIO_TREE_HOP_MAX);
	if (start_smart_connection(&p) != NRC_SUCCESS)
		goto fail;

	g_atcmd_wsio.services = true;

	_atcmd_wsio_root_setup(vif_id);
	_atcmd_wsio_root_up_event(vif_id, restored);

	return 0;

fail:
	_atcmd_wsio_info("root start failed");
	ATCMD_MSG_WSIO_EVENT("\"ROOT_FAIL\"");
	return -1;
}

/*
 * wifi_api_start_softap(), the SoftAP configured and about to start (its
 * fast connect record armed just before: atcmd_wifi_fast_connect_arm()):
 * with WSIO on the SoftAP gets the root profile.
 */
void atcmd_wsio_softap_conf (int vif_id)
{
	if (!atcmd_wsio_on())
		return;

	if (nrc_wifi_softap_set_beacon_interval(vif_id, WSIO_BEACON_INTERVAL_TU) != WIFI_SUCCESS)
		_atcmd_wsio_info("beacon interval %u not set", WSIO_BEACON_INTERVAL_TU);
	if (nrc_wifi_softap_set_dtim_period(vif_id, ATCMD_WSIO_DTIM_PERIOD) != WIFI_SUCCESS)
		_atcmd_wsio_info("dtim not set");
	if (nrc_wifi_softap_set_short_beacon(vif_id, false) != WIFI_SUCCESS)
		_atcmd_wsio_info("short beacon not cleared");

	_atcmd_wsio_set_max_num_sta(vif_id);
	_atcmd_wsio_root_rate(vif_id);

	_atcmd_wsio_info("root softap: bi %u TU, dtim %u, max_num_sta %u",
					WSIO_BEACON_INTERVAL_TU, ATCMD_WSIO_DTIM_PERIOD, _atcmd_wsio_max_num_sta());
}

/* _atcmd_wifi_softap_run(): AT+WSOFTAP started the SoftAP */
void atcmd_wsio_softap_started (int vif_id, const char *ssid, const char *security,
								const char *password)
{
	_atcmd_wsio_net_save(ssid, security, password);

	if (!g_atcmd_wsio.enabled || !atcmd_wsio_on())
		return;

	if (g_atcmd_wsio.services)
	{
		/* the services run on (Smart Connection advertises hop 0 on the
		 * new BSS by itself); a SoftAP restart is a root restart for the
		 * children, so tell the stale ones */
		if (nrc_wifi_softap_deauthenticate(vif_id, "ff:ff:ff:ff:ff:ff") != WIFI_SUCCESS)
			_atcmd_wsio_info("restart deauth failed");
		/* the new BSS's hostapd config starts from the defaults */
		_atcmd_wsio_root_setup(vif_id);
		_atcmd_wsio_root_up_event(vif_id, false);
		return;
	}

	_atcmd_wsio_root_start(vif_id, false, ssid, _atcmd_wsio_sec_mode(security));
}

/*
 * _atcmd_wifi_init(), before the HIF opens: the boot restored the SoftAP by
 * fast connect, with its stations. Taken over as one AT+WSOFTAP started; the
 * root's services start with atcmd_wsio_start(), once the HIF can carry the
 * event.
 */
bool atcmd_wsio_softap_restored (int vif_id)
{
	atcmd_wsio_net_t net;
	bool known;

	/* the record keeps max_num_sta as the SoftAP last ran it */
	if (nrc_wifi_softap_set_max_num_sta(vif_id, _atcmd_wsio_max_num_sta()) != WIFI_SUCCESS)
		_atcmd_wsio_info("max_num_sta %u not set", _atcmd_wsio_max_num_sta());

	known = _atcmd_wsio_net_load(&net);
	if (!known)
		_atcmd_wsio_info("restored softap: network not saved, AT+WSOFTAP? shows the defaults");

	atcmd_wifi_softap_restored(known ? net.ssid : NULL,
							known ? g_atcmd_wsio_sec_str[net.security] : NULL,
							known ? net.password : NULL, _atcmd_wsio_max_num_sta());

	g_atcmd_wsio.restored = true;

	return true;
}

/**********************************************************************************************/

/* the next frame id, 1..65535 (AT+WSIOSEND with AT+WSIOTXRES=1, AT+WSIOBC) */
uint16_t _atcmd_wsio_next_id (void)
{
	uint16_t next;

	portENTER_CRITICAL();
	next = ++g_atcmd_wsio.tx_id;
	if (next == 0)
		next = g_atcmd_wsio.tx_id = 1;
	portEXIT_CRITICAL();

	return next;
}

/* one frame to da under proto; *id: the AT+WSIOSEND id with AT+WSIOTXRES=1 */
int _atcmd_wsio_tx (const uint8_t *da, uint16_t proto, const uint8_t *payload, uint16_t len,
							uint16_t *id)
{
	int vif;
	int rc;

	*id = 0;

	/* the root's own new image: written here, never sent */
	if (proto == ATCMD_WSIO_PROTO_FWUP)
		return _atcmd_wsio_fwup_chunk(payload, len);

	vif = nrc_wsio_route_vif(da);
	if (vif < 0)
		rc = NRC_WSIO_ERR_NOLINK;
	else if (g_atcmd_wsio.tx_result)
	{
		uint16_t next = _atcmd_wsio_next_id();

		rc = nrc_wsio_send_ex(vif, da, proto, payload, len,
							_atcmd_wsio_tx_status, NULL, next);
		if (rc > 0)
		{
			*id = next;
			rc = NRC_WSIO_OK;
		}
	}
	else
		rc = nrc_wsio_send(vif, da, proto, payload, len);

	_atcmd_wsio_count(rc == NRC_WSIO_OK ? &g_atcmd_wsio.tx_ok : &g_atcmd_wsio.tx_err);

	return rc;
}

/*
 * The data mode of AT+WSIOSEND: the frame, then its event. The frame is
 * accounted for either way (SEND_DONE or SEND_ERROR), so the data mode adds
 * no SEND_DROP on top.
 */
int atcmd_wsio_send_data (const uint8_t *da, uint16_t proto, char *buf, int len)
{
	uint16_t id;
	int rc = _atcmd_wsio_tx(da, proto ? proto : NRC_WSIO_PROTO_APP, (const uint8_t *)buf,
							(uint16_t)len, &id);

	if (rc != NRC_WSIO_OK)
		ATCMD_MSG_WSIO_EVENT("\"SEND_ERROR\"," MAC_FMT ",%d,\"%s\"", MAC_ARG(da), -rc,
							_atcmd_wsio_err_str(rc));
	else if (id)
		ATCMD_MSG_WSIO_EVENT("\"SEND_DONE\"," MAC_FMT ",%d,%u", MAC_ARG(da), len, id);
	else
		ATCMD_MSG_WSIO_EVENT("\"SEND_DONE\"," MAC_FMT ",%d", MAC_ARG(da), len);

	return len;
}

void atcmd_wsio_send_event_idle (const uint8_t *da, uint32_t done, uint32_t drop, uint32_t wait)
{
	ATCMD_MSG_WSIO_EVENT("\"SEND_IDLE\"," MAC_FMT ",%u,%u,%u", MAC_ARG(da),
						(unsigned)done, (unsigned)drop, (unsigned)wait);
}

void atcmd_wsio_send_event_drop (const uint8_t *da, uint32_t drop)
{
	ATCMD_MSG_WSIO_EVENT("\"SEND_DROP\"," MAC_FMT ",%u", MAC_ARG(da), (unsigned)drop);
}

void atcmd_wsio_send_event_exit (const uint8_t *da, uint32_t done, uint32_t drop)
{
	ATCMD_MSG_WSIO_EVENT("\"SEND_EXIT\"," MAC_FMT ",%u,%u", MAC_ARG(da),
						(unsigned)done, (unsigned)drop);
}

/**********************************************************************************************/

/* AT+WSIO? <role>: what runs now */
static int _atcmd_wsio_role (void)
{
	return _atcmd_wsio_root_running() ? ATCMD_WSIO_ROLE_ROOT : ATCMD_WSIO_ROLE_NONE;
}

static int _atcmd_wsio_on_get (int argc, char *argv[])
{
	bool ap = atcmd_wifi_softap_active();

	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	/* <sta up> stays 0: this build runs no uplink */
	ATCMD_MSG_INFO("WSIO", "%d,%d,%d,0,%d,%u", atcmd_wsio_on() ? 1 : 0, _atcmd_wsio_role(),
			ap ? 1 : 0, g_atcmd_wsio.restored ? 1 : 0,
			ap ? (unsigned)nrc_wifi_softap_get_sta_num(vif_id_ap) : 0);

	return ATCMD_SUCCESS;
}

/*
 * AT+WSIO="CSA",<count>,<non-S1G channel>: the root SoftAP announces a
 * channel switch (nrc_wifi_softap_chan_switch()): <count> beacons from now
 * it moves there - at the target channel's bandwidth - and the tree with it,
 * associated: every relay counts the same count down to its own children
 * (a relay with its beacon off does not: it finds the tree again by its
 * rejoin). Give the count a few beacons per hop. At the move the firmware
 * rewrites the root's fast connect record with the new channel by itself
 * (system_modem_api_csa_done(): a power cycle restores the SoftAP there);
 * AT+WSIO="CSA" writes it again, nothing more. The host's own SoftAP
 * settings are its own. Here and not a command of its own: one more
 * atcmd_info_t is RAM the root does not have.
 * The nodes follow the switch associated; their fast connect records follow
 * the same way, Smart Connection's scan pin by WIFI_EVT_CHANNEL_SWITCH.
 */
static int _atcmd_wsio_csa (int argc, char *argv[])
{
	unsigned long count, ch;
	char *end;

	if (argc == 1)
	{
		nrc_wifi_fast_connect_channel_switched();
		_atcmd_wsio_info("csa: fast connect record on the current channel");
		return ATCMD_SUCCESS;
	}
	if (argc != 3)
		return ATCMD_ERROR_INVAL;
	count = strtoul(argv[1], &end, 10);
	if (*end || count < 1 || count > 255)
		return ATCMD_ERROR_INVAL;
	ch = strtoul(argv[2], &end, 10);
	if (*end || ch < 1 || ch > 255)
		return ATCMD_ERROR_INVAL;
	if (!atcmd_wifi_softap_active())
		return ATCMD_ERROR_NOTSUPP;
	if (nrc_wifi_softap_chan_switch(vif_id_ap, (uint8_t)count, (uint16_t)ch) != WIFI_SUCCESS)
		return ATCMD_ERROR_FAIL;
	_atcmd_wsio_info("csa: to channel %lu in %lu beacons", ch, count);
	return ATCMD_SUCCESS;
}

/*
 * AT+WSIO=<0|1>: WSIO for the next AT+WSOFTAP, saved. A root that runs keeps
 * running (its tree service takes its side once a boot) until AT+WSOFTAP=0
 * or a reset. AT+WSIO="CSA",...: above.
 */
static int _atcmd_wsio_on_set (int argc, char *argv[])
{
	char op[8];

	if (argc >= 1)
	{
		/* quoted or not, as the other string parameters of this file; the
		 * whole word ("CSAx" is not it) */
		if (!atcmd_param_to_str(argv[0], op, sizeof(op)) &&
		    snprintf(op, sizeof(op), "%s", argv[0]) >= (int)sizeof(op))
			op[0] = '\0';
		if (strcmp(op, "CSA") == 0)
			return _atcmd_wsio_csa(argc, argv);
	}

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIO=<0:off|1:on>, AT+WSIO=\"CSA\"[,<count>,<non-S1G channel>]");
			return ATCMD_SUCCESS;

		case 1:
			if (strcmp(argv[0], "0") != 0 && strcmp(argv[0], "1") != 0)
				return ATCMD_ERROR_INVAL;

			if (!_atcmd_wsio_nvs_set_u8(NVS_WSIO_ON, argv[0][0] == '1'))
				return ATCMD_ERROR_FAIL;

			return ATCMD_SUCCESS;

		default:
			return ATCMD_ERROR_INVAL;
	}
}

static atcmd_info_t g_atcmd_wsio_on =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "",
	.id = ATCMD_WSIO_ON,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_on_get,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_on_set,
};

/**********************************************************************************************/

static atcmd_group_t g_atcmd_group_wsio =
{
	.list.next = NULL,
	.list.prev = NULL,

	.name = "WSIO",
	.id = ATCMD_GROUP_WSIO,

	.cmd_prefix = "WSIO",
	.cmd_prefix_size = 4,

	.cmd_list_head.next = NULL,
	.cmd_list_head.prev = NULL,
};

static atcmd_info_t *g_atcmd_info_wsio[] =
{
	&g_atcmd_wsio_on,
	&g_atcmd_wsio_send,
	&g_atcmd_wsio_rxmode,
	&g_atcmd_wsio_txres,
	&g_atcmd_wsio_tree,
	&g_atcmd_wsio_ping,
	&g_atcmd_wsio_stat,
	&g_atcmd_wsio_sendp,
	&g_atcmd_wsio_proto,
	&g_atcmd_wsio_bcmc,
	&g_atcmd_wsio_cfg,
#if defined(WSIO_TEST_CMDS) && WSIO_TEST_CMDS
	&g_atcmd_wsio_test,
#endif

	NULL
};

/*
 * Commands of the WSIO group registered as a heap copy of their template
 * (flash): an atcmd_info_t is 32 B of static RAM, which a 200-station root
 * does not have (ATCMD root test ~24 B free); the copy goes with the group.
 */
static const atcmd_info_t g_atcmd_info_wsio_heap[] =
{
	{
		.group = ATCMD_GROUP_WSIO,
		.cmd = "BC",
		.id = ATCMD_WSIO_BC,
		.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_bc_set,
	},
	{
		.group = ATCMD_GROUP_WSIO,
		.cmd = "FWUP",
		.id = ATCMD_WSIO_FWUP,
		.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_fwup_get,
		.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_fwup_set,
	},
};

#define ATCMD_WSIO_HEAP_CMDS	(int)(sizeof(g_atcmd_info_wsio_heap) / sizeof(g_atcmd_info_wsio_heap[0]))

/* The worker task and its queue: the task exits by itself (it may be in
 * atcmd_transmit() with the TX lock), what it left queued is freed here. */
static void _atcmd_wsio_task_stop (void)
{
	wsio_ev_t *ev;
	int i;

	if (g_atcmd_wsio.task)
	{
		portENTER_CRITICAL();
		g_atcmd_wsio.stop = true;
		if (g_atcmd_wsio.task)
			xTaskNotifyGive(g_atcmd_wsio.task);
		portEXIT_CRITICAL();

		for (i = 0 ; g_atcmd_wsio.task && i < 100 ; i++)
			_delay_ms(20);

		if (g_atcmd_wsio.task)
			_atcmd_wsio_info("task did not stop");
	}

	if (!g_atcmd_wsio.task)
	{
		while ((ev = _atcmd_wsio_ev_pop()) != NULL)
			_atcmd_free(ev);
		g_atcmd_wsio.stop = false;
	}
}

static void _atcmd_wsio_cmd_unregister (void)
{
	atcmd_info_t *info;
	int i;

	for (i = 0 ; i < ATCMD_WSIO_HEAP_CMDS ; i++)
	{
		info = atcmd_info_search(&g_atcmd_group_wsio,
								(enum ATCMD_ID)g_atcmd_info_wsio_heap[i].id);
		if (info)
		{
			atcmd_info_unregister(ATCMD_GROUP_WSIO, (enum ATCMD_ID)info->id);
			_atcmd_free(info);
		}
	}
	for (i = 0 ; g_atcmd_info_wsio[i] ; i++)
		atcmd_info_unregister(ATCMD_GROUP_WSIO, g_atcmd_info_wsio[i]->id);

	atcmd_group_unregister(ATCMD_GROUP_WSIO);
}

/*
 * After the Wi-Fi group (atcmd_enable()): the command parser tries the
 * groups last registered first, so AT+WSIO... reaches this group before the
 * Wi-Fi group's "W" prefix.
 */
int atcmd_wsio_enable (void)
{
	int i;

	if (nrc_wsio_init() != NRC_SUCCESS)
	{
		_atcmd_wsio_info("init failed");
		return -1;
	}
	/* the acked uplink (the tree setting acked_uplink, AT+WSIOCFG): on
	 * before any node's probe can come */
	{
		nrc_wsio_tree_cfg_t tc;

		nrc_wsio_tree_cfg_get(&tc);
		if (tc.acked_uplink)
			nrc_wsio_acked_enable(true);
	}

	/* the task first: the RX callback queues to it */
	g_atcmd_wsio.stop = false;
	if (xTaskCreate(_atcmd_wsio_task, "atcmd_wsio", ATCMD_WSIO_TASK_STACK, NULL,
					ATCMD_TASK_PRIORITY, &g_atcmd_wsio.task) != pdPASS)
	{
		g_atcmd_wsio.task = NULL;
		_atcmd_wsio_info("task create failed");
		return -1;
	}

	if (nrc_wsio_register(NRC_WSIO_PROTO_APP, _atcmd_wsio_rx, NULL) != NRC_SUCCESS)
	{
		_atcmd_wsio_info("protocol 0x%04x not registered", NRC_WSIO_PROTO_APP);
		goto fail_task;
	}

	if (atcmd_group_register(&g_atcmd_group_wsio) != 0)
		goto fail_rx;

	for (i = 0 ; g_atcmd_info_wsio[i] ; i++)
	{
		if (atcmd_info_register(ATCMD_GROUP_WSIO, g_atcmd_info_wsio[i]) != 0)
			goto fail_cmd;
	}
	for (i = 0 ; i < ATCMD_WSIO_HEAP_CMDS ; i++)
	{
		atcmd_info_t *info = _atcmd_malloc(sizeof(atcmd_info_t));

		if (!info)
			goto fail_cmd;
		*info = g_atcmd_info_wsio_heap[i];
		if (atcmd_info_register(ATCMD_GROUP_WSIO, info) != 0)
		{
			_atcmd_free(info);
			goto fail_cmd;
		}
	}

	atcmd_info_print(&g_atcmd_group_wsio);

	g_atcmd_wsio.enabled = true;

	_atcmd_wsio_info("%s, protocol 0x%04x, tree beacon interval %u TU, max_num_sta %u",
					atcmd_wsio_on() ? "on" : "off (AT+WSIO=0)", NRC_WSIO_PROTO_APP,
					WSIO_BEACON_INTERVAL_TU, _atcmd_wsio_max_num_sta());

	return 0;

fail_cmd:
	/* unregistering one that is not registered is harmless */
	_atcmd_wsio_cmd_unregister();
fail_rx:
	nrc_wsio_register(NRC_WSIO_PROTO_APP, NULL, NULL);
fail_task:
	_atcmd_wsio_task_stop();
	return -1;
}

/*
 * After the HIF opened: a SoftAP fast connect restored with its stations
 * (taken over by atcmd_wsio_softap_restored()) gets the root's services
 * back, with the event. Nothing else starts by itself: the host starts the
 * SoftAP (AT+WSOFTAP).
 */
void atcmd_wsio_start (void)
{
	atcmd_wsio_net_t net;
	bool known;

	if (!g_atcmd_wsio.enabled || !g_atcmd_wsio.restored)
		return;

	if (!atcmd_wsio_on())
	{
		_atcmd_wsio_info("restored softap runs without WSIO (AT+WSIO=0)");
		return;
	}

	known = _atcmd_wsio_net_load(&net);
	_atcmd_wsio_root_start(vif_id_ap, true, known ? net.ssid : NULL,
						known ? (tWIFI_SECURITY)net.security : WIFI_SEC_OPEN);
}

void atcmd_wsio_disable (void)
{
	if (!g_atcmd_wsio.enabled)
		return;

	_atcmd_wsio_cmd_unregister();

	/* the RX callback first, then the task it queues to */
	nrc_wsio_register(NRC_WSIO_PROTO_APP, NULL, NULL);
	if (g_atcmd_wsio.rx_proto)
		nrc_wsio_register(g_atcmd_wsio.rx_proto, NULL, NULL);
	g_atcmd_wsio.rx_proto = 0;
	g_atcmd_wsio.enabled = false;

	_atcmd_wsio_task_stop();
}

#endif /* #if defined(CONFIG_ATCMD_WSIO) */
