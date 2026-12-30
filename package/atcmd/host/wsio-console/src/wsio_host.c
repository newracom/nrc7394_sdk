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

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "raspi-hif.h"
#include "nrc-atcmd.h"

#include "wsio_host.h"

/**********************************************************************************************/

/*
 * What an AT query answers in its +<CMD>: lines arrives on the receive thread
 * before its OK, so it is in place once nrc_atcmd_send_cmd() returns. Each
 * query fills its own part; g_host.lock keeps one query at a time.
 */
static struct
{
	bool open;
	volatile bool stop;
	volatile bool failed;
	pthread_t thread;
	bool thread_running;
	pthread_mutex_t lock;

	enum RASPI_HIF_TYPE hif_type;
	uint32_t hif_flags;
	char hif_device[64];
	uint32_t hif_speed;

	wsio_host_cb_t cb;

	/* +WSOFTAP / +WSIO / +WMACADDR */
	bool softap_active;
	wsio_host_status_t status;
	bool status_valid;
	char macaddr[24];

	/* +WSIOTREE: the table being collected, or the query window */
	wsio_host_node_t *nodes;
	int nodes_max;
	int nodes_n;
	int tree_window;

	/* +WSIOSTAT */
	wsio_host_stats_t *stats;
	bool stats_valid;

	/* wsio_host_at(): every info line */
	void (*line)(const char *text, void *ctx);
	void *line_ctx;
} g_host;

/**********************************************************************************************/

int wsio_host_str_to_mac (const char *str, uint8_t *mac)
{
	unsigned int v[6];
	int i;

	if (!str)
		return -1;

	if (sscanf(str, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6 &&
			sscanf(str, "%2x%2x%2x%2x%2x%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
		return -1;

	for (i = 0 ; i < 6 ; i++)
	{
		if (v[i] > 0xff)
			return -1;
		mac[i] = (uint8_t)v[i];
	}

	return 0;
}

void wsio_host_mac_to_str (const uint8_t *mac, char *buf, int len)
{
	snprintf(buf, len, "%02X:%02X:%02X:%02X:%02X:%02X",
			mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

/* "\"AA:BB:..\"" (a quoted argument of an AT line) */
static int _arg_mac (const char *arg, uint8_t *mac)
{
	char str[32];

	if (!arg || !nrc_atcmd_param_to_str(arg, str, sizeof(str)))
		return -1;

	return wsio_host_str_to_mac(str, mac);
}

/**********************************************************************************************/

/* failed reads in a row before the interface is set up again, and how many
 * such tries before the link is given up */
#define READ_FAIL_REOPEN	5
#define READ_REOPEN_MAX		3

/* Everything the target sends; raspi-atcmd-cli parses it and calls back. */
static void *_recv_thread (void *arg)
{
	bool eirq_poll = (g_host.hif_type == RASPI_HIF_SPI) && (g_host.hif_flags & RASPI_HIF_EIRQ_MASK);
	static char buf[64 * 1024];
	int read_fails = 0, reopens = 0;
	int ret;

	(void)arg;

	while (!g_host.stop)
	{
		if (eirq_poll)
		{
			ret = raspi_eirq_poll(100);

			if (ret < 0 && ret != -ETIME)
				break;

			if (ret == 1)
			{
				switch (raspi_hif_hspi_eirq_status())
				{
					case HSPI_EIRQ_BOOT_DONE:
						if (raspi_hif_reopen(g_host.hif_type, g_host.hif_device,
										g_host.hif_speed, g_host.hif_flags) < 0)
							fprintf(stderr, "wsio_host: reopening the host interface failed\n");
						/* fall through */
					case HSPI_EIRQ_READ_READY:
						nrc_atcmd_set_ready(true);
						break;

					case HSPI_EIRQ_DEEP_SLEEP:
						nrc_atcmd_set_ready(false);
						/* fall through */
					default:
						continue;
				}
			}
		}

		ret = raspi_hif_read(buf, sizeof(buf));

		if (ret >= 0)
		{
			read_fails = 0;
			reopens = 0;
		}

		if (ret > 0)
			nrc_atcmd_recv(buf, ret);
		else if (ret < 0 && ret != -EAGAIN)
		{
			if (nrc_atcmd_get_ready())
				fprintf(stderr, "wsio_host: read failed (%s)\n", strerror(-ret));

			/*
			 * Every read failing after the target's reset (bench 11-09:
			 * a read failure a second for minutes after "target
			 * booted", no AT answer, a new host program answered at
			 * once): the interface is set up again here, and after
			 * READ_REOPEN_MAX tries the link is given up - the host
			 * program (Canopy) starts a new console.
			 */
			if (++read_fails >= READ_FAIL_REOPEN)
			{
				read_fails = 0;
				if (++reopens > READ_REOPEN_MAX)
				{
					fprintf(stderr, "wsio_host: the host interface does not recover: giving up\n");
					break;
				}
				fprintf(stderr, "wsio_host: %d reads failed in a row: reopening the host interface\n",
						READ_FAIL_REOPEN);
				if (raspi_hif_reopen(g_host.hif_type, g_host.hif_device,
								g_host.hif_speed, g_host.hif_flags) < 0)
					fprintf(stderr, "wsio_host: reopening the host interface failed\n");
				else
					nrc_atcmd_set_ready(true);
			}
			sleep(1);
		}
		else if (!eirq_poll)
			usleep(1000);
	}

	/* left on our own: nothing from the target will be seen again */
	if (!g_host.stop)
		g_host.failed = true;

	return NULL;
}

static void _event (wsio_host_ev_type_t type, const uint8_t *mac, int arg, unsigned int id,
					unsigned int rtt, const char *text)
{
	wsio_host_event_t ev;

	if (!g_host.cb.event)
		return;

	memset(&ev, 0, sizeof(ev));
	ev.type = type;
	if (mac)
		memcpy(ev.mac, mac, WSIO_HOST_MAC_LEN);
	ev.arg = arg;
	ev.id = id;
	ev.rtt = rtt;
	ev.text = text;

	g_host.cb.event(&ev, g_host.cb.ctx);
}

static void _rxd_cb (atcmd_rxd_t *rxd, char *data)
{
	uint8_t mac[WSIO_HOST_MAC_LEN];

	if (!rxd || rxd->type != ATCMD_DATA_WSIO)
		return;

	if (wsio_host_str_to_mac(rxd->wsio.src_mac, mac) != 0)
		memset(mac, 0, sizeof(mac));

	if (rxd->wsio.proto)
	{
		if (g_host.cb.rx_proto)
			g_host.cb.rx_proto((uint16_t)rxd->wsio.proto, mac, (const uint8_t *)data,
							rxd->length, g_host.cb.ctx);
		return;
	}

	if (g_host.cb.rx)
		g_host.cb.rx(mac, (const uint8_t *)data, rxd->length, g_host.cb.ctx);
}

static int _event_cb (enum ATCMD_EVENT event, int argc, char *argv[])
{
	uint8_t mac[WSIO_HOST_MAC_LEN];
	char text[64] = "";

	memset(mac, 0, sizeof(mac));
	if (argc > 0)
		_arg_mac(argv[0], mac);

	switch (event)
	{
		case ATCMD_WEVENT_STA_CONNECT:
		case ATCMD_WEVENT_STA_DISCONNECT:
			if (argc >= 1 && g_host.cb.station)
				g_host.cb.station(event == ATCMD_WEVENT_STA_CONNECT, mac, g_host.cb.ctx);
			break;

		case ATCMD_WSIOEVENT_ROOT_UP:		/* "<mac>",<restored>,<role> */
			_event(WSIO_HOST_EV_ROOT_UP, mac, argc > 1 ? atoi(argv[1]) : 0, 0, 0, NULL);
			break;

		case ATCMD_WSIOEVENT_ROOT_FAIL:
			_event(WSIO_HOST_EV_ROOT_FAIL, NULL, 0, 0, 0, NULL);
			break;

		case ATCMD_WSIOEVENT_SEND_DONE:		/* "<mac>",<len>[,<id>] */
			_event(WSIO_HOST_EV_SEND_DONE, mac, argc > 1 ? atoi(argv[1]) : 0,
					argc > 2 ? (unsigned int)atoi(argv[2]) : 0, 0, NULL);
			break;

		case ATCMD_WSIOEVENT_SEND_ERROR:	/* "<mac>",<err>,"<text>" */
			if (argc > 2)
				nrc_atcmd_param_to_str(argv[2], text, sizeof(text));
			_event(WSIO_HOST_EV_SEND_ERROR, mac, argc > 1 ? atoi(argv[1]) : 0, 0, 0, text);
			break;

		case ATCMD_WSIOEVENT_SEND_DROP:
		case ATCMD_WSIOEVENT_SEND_EXIT:
			_event(WSIO_HOST_EV_SEND_ERROR, mac, 0, 0, 0,
					event == ATCMD_WSIOEVENT_SEND_EXIT ? "data mode exit" : "data dropped");
			break;

		case ATCMD_WSIOEVENT_TX_RESULT:		/* "<mac>",<id>,<status> */
			_event(WSIO_HOST_EV_TX_RESULT, mac, argc > 2 ? atoi(argv[2]) : -1,
					argc > 1 ? (unsigned int)atoi(argv[1]) : 0, 0, NULL);
			break;

		case ATCMD_WSIOEVENT_RX_DROP:		/* <total> */
			_event(WSIO_HOST_EV_RX_DROP, NULL, argc > 0 ? atoi(argv[0]) : 0, 0, 0, NULL);
			break;

		case ATCMD_WSIOEVENT_PING_DONE:		/* "<mac>",<sent>,<received>,<avg>,<max> */
			_event(WSIO_HOST_EV_PING_DONE, mac, argc > 2 ? atoi(argv[2]) : 0,
					argc > 1 ? (unsigned int)atoi(argv[1]) : 0,
					argc > 3 ? (unsigned int)atoi(argv[3]) : 0, NULL);
			break;

		case ATCMD_WSIOEVENT_TREE_FAIL:
			_event(WSIO_HOST_EV_TREE_FAIL, NULL, 0, 0, 0, NULL);
			break;

		case ATCMD_WSIOEVENT_BC_DONE:		/* <id>,<status>: as the line itself (the host reads it) */
			snprintf(text, sizeof(text), "+WSIOEVENT:\"BC_DONE\",%d,%d",
					argc > 0 ? atoi(argv[0]) : 0, argc > 1 ? atoi(argv[1]) : -1);
			_event(WSIO_HOST_EV_URC, NULL, 0, 0, 0, text);
			break;

		default:
			break;
	}

	return 0;
}

/* the lines this file reads for its own state (below): every other +XXX:
 * line outside a command - a node's answer that comes after the OK
 * (+WSIONODE: of AT+WSIOTREE="<mac>") - is the host's as WSIO_HOST_EV_URC */
static bool _info_consumed (const char *cmd)
{
	return strcmp(cmd, "WSOFTAP") == 0 || strcmp(cmd, "WSIO") == 0 ||
			strcmp(cmd, "WMACADDR") == 0 || strcmp(cmd, "WSIOTREE") == 0 ||
			strcmp(cmd, "WSIOSTAT") == 0 || strcmp(cmd, "WSIOPING") == 0;
}

static void _info_line (const char *cmd, int argc, char *argv[])
{
	char text[256];
	int n, i;

	n = snprintf(text, sizeof(text), "+%s:", cmd);
	for (i = 0 ; i < argc && n < (int)sizeof(text) ; i++)
		n += snprintf(text + n, sizeof(text) - n, "%s%s", i ? "," : "", argv[i]);

	if (g_host.line)
		g_host.line(text, g_host.line_ctx);
	else if (!_info_consumed(cmd))
		_event(WSIO_HOST_EV_URC, NULL, 0, 0, 0, text);
}

static int _info_cb (const char *cmd, int argc, char *argv[])
{
	_info_line(cmd, argc, argv);

	if (strcmp(cmd, "WSOFTAP") == 0)
		g_host.softap_active = true;	/* only reported while it runs */
	else if (strcmp(cmd, "WSIO") == 0 && argc >= 6)
	{
		/* <on>,<role>,<ap up>,<sta up>,<restored>,<stations> */
		g_host.status.wsio_on = atoi(argv[0]) == 1;
		g_host.status.root = atoi(argv[1]) == 1;
		g_host.status.softap = atoi(argv[2]) == 1;
		g_host.status.restored = atoi(argv[4]) == 1;
		g_host.status.stations = atoi(argv[5]);
		g_host.status_valid = true;
	}
	else if (strcmp(cmd, "WMACADDR") == 0 && argc >= 1)
		nrc_atcmd_param_to_str(argv[0], g_host.macaddr, sizeof(g_host.macaddr));
	else if (strcmp(cmd, "WSIOTREE") == 0)
	{
		/* "<mac>",<hop>,"<parent>",<age ms>,<rssi>,<children>, or <window ms> */
		if (argc == 1)
			g_host.tree_window = atoi(argv[0]);
		else if (argc >= 6 && g_host.nodes && g_host.nodes_n < g_host.nodes_max)
		{
			wsio_host_node_t *n = &g_host.nodes[g_host.nodes_n];

			if (_arg_mac(argv[0], n->mac) == 0)
			{
				n->hop = atoi(argv[1]);
				if (_arg_mac(argv[2], n->parent) != 0)
					memset(n->parent, 0, sizeof(n->parent));
				n->age_ms = strtoul(argv[3], NULL, 10);
				n->rssi = atoi(argv[4]);
				n->children = atoi(argv[5]);
				g_host.nodes_n++;
			}
		}
	}
	else if (strcmp(cmd, "WSIOSTAT") == 0 && g_host.stats && argc >= 1)
	{
		wsio_host_stats_t *st = g_host.stats;
		char kind[16];

		if (!nrc_atcmd_param_to_str(argv[0], kind, sizeof(kind)))
			return 0;

		if (strcmp(kind, "AT") == 0 && argc >= 6)
		{
			st->tx_ok = strtoul(argv[1], NULL, 10);
			st->tx_err = strtoul(argv[2], NULL, 10);
			st->rx_frames = strtoul(argv[3], NULL, 10);
			st->rx_dropped = strtoul(argv[4], NULL, 10);
			st->rx_queued = strtoul(argv[5], NULL, 10);
			g_host.stats_valid = true;
		}
		else if (strcmp(kind, "TXRES") == 0 && argc >= 5)
		{
			st->tx_acked = strtoul(argv[1], NULL, 10);
			st->tx_noack = strtoul(argv[2], NULL, 10);
			st->tx_unconfirmed = strtoul(argv[3], NULL, 10);
			st->tx_dropped = strtoul(argv[4], NULL, 10);
		}
		else if (strcmp(kind, "SYS") == 0 && argc >= 4)
		{
			st->stations = strtoul(argv[1], NULL, 10);
			st->heap_free = strtoul(argv[2], NULL, 10);
			st->heap_min = strtoul(argv[3], NULL, 10);
		}
	}
	else if (strcmp(cmd, "WSIOPING") == 0 && argc >= 3)
	{
		/* a reply: "<mac>",<seq>,<rtt ms> */
		uint8_t mac[WSIO_HOST_MAC_LEN];

		if (_arg_mac(argv[0], mac) == 0)
			_event(WSIO_HOST_EV_PING, mac, atoi(argv[2]), (unsigned int)atoi(argv[1]), 0, NULL);
	}

	return 0;
}

static int _boot_cb (int reason, bool event)
{
	(void)event;

	_event(WSIO_HOST_EV_BOOT, NULL, reason, 0, 0, NULL);

	return 0;
}

/**********************************************************************************************/

int wsio_host_open (const wsio_host_hif_t *hif, const wsio_host_cb_t *cb)
{
	uint32_t flags = 0;
	int ret;

	if (g_host.open)
		return -EBUSY;
	if (!hif || !hif->device)
		return -EINVAL;

	memset(&g_host, 0, sizeof(g_host));
	pthread_mutex_init(&g_host.lock, NULL);
	if (cb)
		g_host.cb = *cb;

	if (hif->type == WSIO_HOST_HIF_SPI)
	{
		switch (hif->spi_eirq)
		{
			case 0: flags |= RASPI_HIF_EIRQ_LOW; break;
			case 1: flags |= RASPI_HIF_EIRQ_HIGH; break;
			case 2: flags |= RASPI_HIF_EIRQ_FALLING; break;
			case 3: flags |= RASPI_HIF_EIRQ_RISING; break;
			default: break;
		}
		g_host.hif_type = RASPI_HIF_SPI;
	}
	else
	{
		if (hif->uart_flowctrl)
			flags |= RASPI_HIF_UART_HFC;
		g_host.hif_type = RASPI_HIF_UART;
	}

	ret = raspi_hif_open(g_host.hif_type, (char *)hif->device, hif->speed, flags);
	if (ret < 0)
		return ret;

	g_host.hif_flags = flags;
	g_host.hif_speed = hif->speed;
	snprintf(g_host.hif_device, sizeof(g_host.hif_device), "%s", hif->device);

	nrc_atcmd_register_callback(ATCMD_CB_BOOT, _boot_cb);
	nrc_atcmd_register_callback(ATCMD_CB_INFO, _info_cb);
	nrc_atcmd_register_callback(ATCMD_CB_EVENT, _event_cb);
	nrc_atcmd_register_callback(ATCMD_CB_RXD, _rxd_cb);

	if (hif->at_log)
		nrc_atcmd_log_on();
	else
		nrc_atcmd_log_off();

	if (pthread_create(&g_host.thread, NULL, _recv_thread, NULL) != 0)
	{
		ret = -errno;
		raspi_hif_close();
		return ret;
	}

	g_host.thread_running = true;
	g_host.open = true;

	return 0;
}

void wsio_host_close (void)
{
	if (!g_host.open)
		return;

	if (g_host.thread_running)
	{
		g_host.stop = true;
		pthread_join(g_host.thread, NULL);
		g_host.thread_running = false;
	}

	nrc_atcmd_unregister_callback(ATCMD_CB_BOOT);
	nrc_atcmd_unregister_callback(ATCMD_CB_INFO);
	nrc_atcmd_unregister_callback(ATCMD_CB_EVENT);
	nrc_atcmd_unregister_callback(ATCMD_CB_RXD);

	raspi_hif_close();
	pthread_mutex_destroy(&g_host.lock);

	g_host.open = false;
}

bool wsio_host_alive (void)
{
	return g_host.open && !g_host.failed;
}

/**********************************************************************************************/

/* one AT command, under the lock; 0 on OK */
static int _cmd (const char *fmt, ...)
{
	char cmd[ATCMD_MSG_LEN_MAX + 1];
	va_list ap;
	int ret;

	va_start(ap, fmt);
	vsnprintf(cmd, sizeof(cmd), fmt, ap);
	va_end(ap);

	ret = nrc_atcmd_send_cmd("%s", cmd);

	return ret == ATCMD_RET_OK ? 0 : -1;
}

int wsio_host_wait_ready (int timeout_ms)
{
	int waited;

	for (waited = 0 ; waited < timeout_ms ; waited += 500)
	{
		pthread_mutex_lock(&g_host.lock);
		if (_cmd("AT") == 0)
		{
			pthread_mutex_unlock(&g_host.lock);
			return 0;
		}
		pthread_mutex_unlock(&g_host.lock);

		usleep(500 * 1000);
	}

	return -1;
}

static int _status_locked (wsio_host_status_t *st)
{
	g_host.status_valid = false;

	if (_cmd("AT+WSIO?") != 0 || !g_host.status_valid)
		return -1;

	if (st)
		*st = g_host.status;

	return 0;
}

int wsio_host_status (wsio_host_status_t *st)
{
	int ret;

	pthread_mutex_lock(&g_host.lock);
	ret = _status_locked(st);
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_macaddr (char *buf, int len)
{
	int ret;

	pthread_mutex_lock(&g_host.lock);
	g_host.macaddr[0] = '\0';
	ret = _cmd("AT+WMACADDR?");
	snprintf(buf, len, "%s", g_host.macaddr);
	pthread_mutex_unlock(&g_host.lock);

	return (ret == 0 && buf[0]) ? 0 : -1;
}

int wsio_host_root_start (const wsio_host_softap_t *ap, bool *kept)
{
	wsio_host_status_t st;
	int ret = -1;

	if (!ap || !ap->freq || !ap->ssid || !ap->security)
		return -EINVAL;

	if (kept)
		*kept = false;

	pthread_mutex_lock(&g_host.lock);

	/* AT+WSOFTAP fails while a SoftAP runs: keep the running one */
	g_host.softap_active = false;
	if (_cmd("AT+WSOFTAP?") == 0 && g_host.softap_active)
	{
		if (kept)
			*kept = true;
	}
	else
	{
		/* fast connect saves the SoftAP when it starts: set it before */
		if (ap->fast_connect >= 0 && _cmd("AT+WFASTCONN=%d", ap->fast_connect ? 1 : 0) != 0)
			goto out;
		if (ap->country && _cmd("AT+WCOUNTRY=\"%s\"", ap->country) != 0)
			goto out;
		if (ap->max_sta > 0 && _cmd("AT+WMAXSTA=%d", ap->max_sta) != 0)
			goto out;
		/* the SoftAP that starts next is the tree root */
		if (_cmd("AT+WSIO=1") != 0)
			goto out;

		if (strcmp(ap->security, "open") == 0)
			ret = _cmd("AT+WSOFTAP=%s,\"%s\"", ap->freq, ap->ssid);
		else if (strcmp(ap->security, "wpa3-owe") == 0)
			ret = _cmd("AT+WSOFTAP=%s,\"%s\",\"%s\"", ap->freq, ap->ssid, ap->security);
		else
			ret = _cmd("AT+WSOFTAP=%s,\"%s\",\"%s\",\"%s\"", ap->freq, ap->ssid, ap->security,
					ap->password ? ap->password : "");
		if (ret != 0)
			goto out;
	}

	ret = -1;
	if (_status_locked(&st) != 0 || !st.root)
		goto out;
	ret = 0;

out:
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_send (const uint8_t *dst, const void *data, int len)
{
	static const uint8_t bcast[WSIO_HOST_MAC_LEN] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	char mac[24];
	int ret = -1;

	if (!data || len <= 0 || len > WSIO_HOST_MAX_PAYLOAD)
		return -EINVAL;

	wsio_host_mac_to_str(dst ? dst : bcast, mac, sizeof(mac));

	/* the command and its data together: nothing else in between */
	pthread_mutex_lock(&g_host.lock);
	if (_cmd("AT+WSIOSEND=\"%s\",%d", mac, len) == 0 &&
			nrc_atcmd_send_data((char *)data, len) == 0)
		ret = 0;
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_send_proto (uint16_t proto, const uint8_t *dst, const void *data, int len)
{
	static const uint8_t bcast[WSIO_HOST_MAC_LEN] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	char mac[24];
	int ret = -1;

	if (!data || len <= 0 || len > WSIO_HOST_MAX_PAYLOAD || proto <= 1)
		return -EINVAL;

	wsio_host_mac_to_str(dst ? dst : bcast, mac, sizeof(mac));

	pthread_mutex_lock(&g_host.lock);
	if (_cmd("AT+WSIOSENDP=%u,\"%s\",%d", proto, mac, len) == 0 &&
			nrc_atcmd_send_data((char *)data, len) == 0)
		ret = 0;
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_rx_proto (uint16_t proto)
{
	int ret;

	pthread_mutex_lock(&g_host.lock);
	ret = _cmd("AT+WSIOPROTO=%u", proto);
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_nodes (wsio_host_node_t *out, int max)
{
	int ret;

	if (!out || max <= 0)
		return -1;

	pthread_mutex_lock(&g_host.lock);
	g_host.nodes = out;
	g_host.nodes_max = max;
	g_host.nodes_n = 0;
	ret = _cmd("AT+WSIOTREE?") == 0 ? g_host.nodes_n : -1;
	g_host.nodes = NULL;
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_tree_query (void)
{
	int ret;

	pthread_mutex_lock(&g_host.lock);
	g_host.tree_window = -1;
	ret = _cmd("AT+WSIOTREE") == 0 ? g_host.tree_window : -1;
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_ping (const uint8_t *mac, int count)
{
	char str[24];
	int ret;

	if (!mac)
		return -EINVAL;

	wsio_host_mac_to_str(mac, str, sizeof(str));

	pthread_mutex_lock(&g_host.lock);
	ret = _cmd("AT+WSIOPING=\"%s\",%d", str, count > 0 ? count : 5);
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_stats (wsio_host_stats_t *st)
{
	int ret;

	if (!st)
		return -1;

	memset(st, 0, sizeof(*st));

	pthread_mutex_lock(&g_host.lock);
	g_host.stats = st;
	g_host.stats_valid = false;
	ret = (_cmd("AT+WSIOSTAT?") == 0 && g_host.stats_valid) ? 0 : -1;
	g_host.stats = NULL;
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_tx_result (bool on)
{
	int ret;

	pthread_mutex_lock(&g_host.lock);
	ret = _cmd("AT+WSIOTXRES=%d", on ? 1 : 0);
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}

int wsio_host_at (const char *cmd, void (*line)(const char *text, void *ctx), void *ctx)
{
	int ret;

	if (!cmd || !cmd[0])
		return -1;

	pthread_mutex_lock(&g_host.lock);
	g_host.line = line;
	g_host.line_ctx = ctx;
	ret = _cmd("%s", cmd);
	g_host.line = NULL;
	pthread_mutex_unlock(&g_host.lock);

	return ret;
}
