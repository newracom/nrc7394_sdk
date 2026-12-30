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
 * wsio-console: a terminal application on the root's host (Raspberry Pi) that
 * exchanges frames with the WSIO tree nodes and logs everything it sends and
 * receives. The model of a dashboard backend: an operator's action (a light
 * on / off) becomes a frame to a node over AT, and what the nodes report
 * keeps a table of their state. wsio_host.c is the part such an application
 * takes over as is; smartconn.c is the sample nodes' message format.
 */

#include <errno.h>
#include <getopt.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "wsio_host.h"
#include "smartconn.h"

#define APP_NAME		"wsio-console"
#define APP_VERSION		"1.0.0"

#define NODE_MAX		256
/* a log line: "hex on" logs a whole frame (a LINKSTAT of ~460 B: 1.4 KB) */
#define LINE_MAX_LEN	1600
#define HEX_MAX_LEN		(LINE_MAX_LEN - 96)
/* a command line: "sendp" carries up to 1495 bytes as hex */
#define CMD_LINE_MAX	4096

/**********************************************************************************************/

/* The nodes this console has heard of, with what their frames said */
typedef struct
{
	bool used;
	uint8_t mac[WSIO_HOST_MAC_LEN];
	bool station;			/* associated to the root itself */
	time_t last_seen;
	uint32_t rx_frames;
	int hop;				/* -1 not known */
	int rssi;
	int light;				/* -1 not known, 0 off, 1 on */
} node_t;

static struct
{
	volatile bool stop;
	bool show_hex;
	FILE *log_file;
	pthread_mutex_t log_lock;

	pthread_mutex_t node_lock;
	node_t node[NODE_MAX];

	uint16_t seq;			/* CTRL seq */
} g;

/**********************************************************************************************/

/* One log line: "2026-10-15 17:40:01.123 [TAG ] text", to stdout and the log file */
static void logf_ (const char *tag, const char *fmt, ...)
{
	char line[LINE_MAX_LEN];
	struct timeval tv;
	struct tm tm;
	va_list ap;
	int n;

	gettimeofday(&tv, NULL);
	localtime_r(&tv.tv_sec, &tm);

	n = strftime(line, sizeof(line), "%Y-%m-%d %H:%M:%S", &tm);
	n += snprintf(line + n, sizeof(line) - n, ".%03ld [%-4s] ", (long)(tv.tv_usec / 1000), tag);

	va_start(ap, fmt);
	vsnprintf(line + n, sizeof(line) - n, fmt, ap);
	va_end(ap);

	pthread_mutex_lock(&g.log_lock);
	printf("%s\n", line);
	fflush(stdout);
	if (g.log_file)
	{
		fprintf(g.log_file, "%s\n", line);
		fflush(g.log_file);
	}
	pthread_mutex_unlock(&g.log_lock);
}

#define LOG_SYS(...)	logf_("SYS", __VA_ARGS__)
#define LOG_ERR(...)	logf_("ERR", __VA_ARGS__)
#define LOG_CMD(...)	logf_("CMD", __VA_ARGS__)

static void hex_str (const uint8_t *data, int len, char *buf, int size)
{
	int i, n = 0;

	buf[0] = '\0';
	for (i = 0 ; i < len && n < size - 4 ; i++)
		n += snprintf(buf + n, size - n, "%s%02x", i ? " " : "", data[i]);
	if (i < len)
		snprintf(buf + n, size - n, " ...");
}

/**********************************************************************************************/

/* the entry of mac, added if new; under node_lock */
static node_t *node_get (const uint8_t *mac)
{
	node_t *free_slot = NULL;
	int i;

	for (i = 0 ; i < NODE_MAX ; i++)
	{
		if (g.node[i].used && memcmp(g.node[i].mac, mac, WSIO_HOST_MAC_LEN) == 0)
			return &g.node[i];
		if (!g.node[i].used && !free_slot)
			free_slot = &g.node[i];
	}

	if (free_slot)
	{
		memset(free_slot, 0, sizeof(*free_slot));
		free_slot->used = true;
		memcpy(free_slot->mac, mac, WSIO_HOST_MAC_LEN);
		free_slot->hop = -1;
		free_slot->light = -1;
	}

	return free_slot;
}

/*
 * A node argument: "all", a MAC ("88:57:1d:f1:e0:f1" or "88571df1e0f1"), or
 * the number of a "list" line. 1: *mac set, 0: all (broadcast), -1: no such.
 */
static int node_arg (const char *arg, uint8_t *mac)
{
	int i, n;

	if (!arg)
		return -1;

	if (strcmp(arg, "all") == 0)
		return 0;

	if (wsio_host_str_to_mac(arg, mac) == 0)
		return 1;

	if (strlen(arg) <= 3 && sscanf(arg, "%d", &n) == 1 && n >= 1)
	{
		pthread_mutex_lock(&g.node_lock);
		for (i = 0 ; i < NODE_MAX ; i++)
		{
			if (g.node[i].used && --n == 0)
			{
				memcpy(mac, g.node[i].mac, WSIO_HOST_MAC_LEN);
				pthread_mutex_unlock(&g.node_lock);
				return 1;
			}
		}
		pthread_mutex_unlock(&g.node_lock);
	}

	return -1;
}

/**********************************************************************************************/

/* the receive thread: log, update the table, return */

static void on_rx (const uint8_t *src, const uint8_t *data, int len, void *ctx)
{
	char mac[24], text[256], hex[HEX_MAX_LEN];
	sc_info_t info;
	node_t *n;

	(void)ctx;

	wsio_host_mac_to_str(src, mac, sizeof(mac));
	sc_describe(data, len, &info, text, sizeof(text));

	pthread_mutex_lock(&g.node_lock);
	n = node_get(src);
	if (n)
	{
		n->last_seen = time(NULL);
		n->rx_frames++;
		if (info.linkstat)
		{
			n->hop = info.hop;
			n->rssi = info.rssi;
		}
		if (info.light >= 0)
			n->light = info.light;
	}
	pthread_mutex_unlock(&g.node_lock);

	logf_("RX", "%s %d B  %s", mac, len, text);

	if (g.show_hex)
	{
		hex_str(data, len, hex, sizeof(hex));
		logf_("RX", "%s       %s", mac, hex);
	}
}

/* a frame of the protocol "proto" asked for (tree FOTA's NACK /
 * APPLY_ACK) - every byte, one line ("[RXP ] <mac> proto <p> <len> B <hex>") */
static void on_rx_proto (uint16_t proto, const uint8_t *src, const uint8_t *data, int len,
						 void *ctx)
{
	char mac[24], hex[HEX_MAX_LEN];
	int i, n = 0;

	(void)ctx;

	wsio_host_mac_to_str(src, mac, sizeof(mac));
	for (i = 0 ; i < len && n + 3 < (int)sizeof(hex) ; i++)
		n += snprintf(hex + n, sizeof(hex) - n, "%02x", data[i]);
	hex[n] = '\0';
	logf_("RXP", "%s proto %u %d B %s%s", mac, proto, len, hex, i < len ? " ..." : "");
}

static void on_station (bool joined, const uint8_t *mac, void *ctx)
{
	char str[24];
	node_t *n;

	(void)ctx;

	wsio_host_mac_to_str(mac, str, sizeof(str));

	pthread_mutex_lock(&g.node_lock);
	n = node_get(mac);
	if (n)
	{
		n->station = joined;
		n->last_seen = time(NULL);
	}
	pthread_mutex_unlock(&g.node_lock);

	logf_(joined ? "JOIN" : "LEFT", "%s %s the root", str, joined ? "associated to" : "left");
}

static void on_event (const wsio_host_event_t *ev, void *ctx)
{
	static const char *const tx_status[] = { "acked", "no ACK", "unconfirmed", "dropped" };
	char mac[24];

	(void)ctx;

	wsio_host_mac_to_str(ev->mac, mac, sizeof(mac));

	switch (ev->type)
	{
		case WSIO_HOST_EV_BOOT:
			logf_("EVT", "target booted (reason 0x%X)", ev->arg);
			break;
		case WSIO_HOST_EV_ROOT_UP:
			logf_("EVT", "root up on %s%s", mac, ev->arg ? " (restored by fast connect)" : "");
			break;
		case WSIO_HOST_EV_ROOT_FAIL:
			logf_("EVT", "root start FAILED");
			break;
		case WSIO_HOST_EV_SEND_DONE:
			if (ev->id)
				logf_("EVT", "send done %s %d B (id %u)", mac, ev->arg, ev->id);
			else
				logf_("EVT", "send done %s %d B", mac, ev->arg);
			break;
		case WSIO_HOST_EV_SEND_ERROR:
			logf_("EVT", "send FAILED %s: %s", mac, ev->text ? ev->text : "?");
			break;
		case WSIO_HOST_EV_TX_RESULT:
			logf_("EVT", "tx result %s id %u: %s", mac, ev->id,
					(ev->arg >= 0 && ev->arg < 4) ? tx_status[ev->arg] : "?");
			break;
		case WSIO_HOST_EV_RX_DROP:
			logf_("EVT", "the target dropped received frames: %d so far", ev->arg);
			break;
		case WSIO_HOST_EV_PING:
			logf_("EVT", "ping %s seq %u: %d ms", mac, ev->id, ev->arg);
			break;
		case WSIO_HOST_EV_PING_DONE:
			logf_("EVT", "ping %s done: %u sent, %d received, avg %u ms",
					mac, ev->id, ev->arg, ev->rtt);
			break;
		case WSIO_HOST_EV_TREE_FAIL:
			logf_("EVT", "tree query could not be sent");
			break;
		case WSIO_HOST_EV_URC:
			/* as the command's own reply lines: "[AT  ] +WSIONODE:..." */
			logf_("AT", "%s", ev->text ? ev->text : "");
			break;
	}
}

/**********************************************************************************************/

/* one frame from the console: log it, send it */
static void send_frame (const uint8_t *mac, const uint8_t *data, int len)
{
	char str[24], text[256], hex[HEX_MAX_LEN];

	if (mac)
		wsio_host_mac_to_str(mac, str, sizeof(str));
	else
		snprintf(str, sizeof(str), "all");

	sc_describe_tx(data, len, text, sizeof(text));
	logf_("TX", "%s %d B  %s", str, len, text);
	if (g.show_hex)
	{
		hex_str(data, len, hex, sizeof(hex));
		logf_("TX", "%s       %s", str, hex);
	}

	if (wsio_host_send(mac, data, len) != 0)
		LOG_ERR("the target refused the frame to %s (is the root up?)", str);
}

static void at_line (const char *text, void *ctx)
{
	(void)ctx;
	logf_("AT", "%s", text);
}

static void cmd_help (void)
{
	static const char *const help[] =
	{
		"commands (<node>: all | a MAC | the number of a 'list' line):",
		"  light <node> on|off      switch a node's light (CTRL SET), answered with an ACK",
		"  get <node>               a node's light state (CTRL GET), answered with an ACK",
		"  report <node>            ask for a full status report (LINKSTAT) now",
		"  send <node> <text>       send text as is",
		"  sendhex <node> <hex>     send bytes, e.g. 05 02 00 01 00",
		"  sendp <proto> <node> <hex>  bytes under another WSIO protocol (AT+WSIOSENDP)",
		"  proto <proto>|off        also take that protocol's frames ([RXP] lines)",
		"  list                     the nodes heard of, with their last state",
		"  tree                     the root's node table (AT+WSIOTREE?)",
		"  query                    have every node report to the root's table (AT+WSIOTREE)",
		"  ping <node> [count]      tree echo",
		"  status | stats           the root (AT+WSIO?) | the counters (AT+WSIOSTAT?)",
		"  txres on|off             per-frame TX results",
		"  hex on|off               also log the bytes of every frame",
		"  at <command>             a raw AT command, e.g. at AT+WSOFTAP?",
		"  wait <sec>               pause (scripts)",
		"  quit",
	};
	unsigned int i;

	for (i = 0 ; i < sizeof(help) / sizeof(help[0]) ; i++)
		logf_("HELP", "%s", help[i]);
}

static void cmd_list (void)
{
	time_t now = time(NULL);
	char mac[24];
	int i, k = 0;

	pthread_mutex_lock(&g.node_lock);
	for (i = 0 ; i < NODE_MAX ; i++)
	{
		node_t *n = &g.node[i];
		char hop[12] = "-", rssi[12] = "-";

		if (!n->used)
			continue;

		wsio_host_mac_to_str(n->mac, mac, sizeof(mac));
		if (n->hop >= 0)
		{
			snprintf(hop, sizeof(hop), "%d", n->hop);
			snprintf(rssi, sizeof(rssi), "%d", n->rssi);
		}

		logf_("LIST", "%2d %s hop %-2s rssi %-4s light %-3s frames %-5u seen %lds ago%s",
				++k, mac, hop, rssi, n->light < 0 ? "?" : (n->light ? "on" : "off"),
				n->rx_frames, (long)(now - n->last_seen), n->station ? " (station)" : "");
	}
	pthread_mutex_unlock(&g.node_lock);

	if (!k)
		logf_("LIST", "no node heard of yet");
}

static void cmd_tree (void)
{
	static wsio_host_node_t nodes[NODE_MAX];
	char mac[24], parent[24];
	int n, i;

	n = wsio_host_nodes(nodes, NODE_MAX);
	if (n < 0)
	{
		LOG_ERR("AT+WSIOTREE? failed (is the root up?)");
		return;
	}

	for (i = 0 ; i < n ; i++)
	{
		wsio_host_mac_to_str(nodes[i].mac, mac, sizeof(mac));
		wsio_host_mac_to_str(nodes[i].parent, parent, sizeof(parent));
		logf_("TREE", "%s hop %d parent %s rssi %d children %d age %u ms",
				mac, nodes[i].hop, parent, nodes[i].rssi, nodes[i].children, nodes[i].age_ms);
	}
	logf_("TREE", "%d node(s)", n);
}

static void cmd_status (void)
{
	wsio_host_status_t st;

	if (wsio_host_status(&st) != 0)
	{
		LOG_ERR("AT+WSIO? failed");
		return;
	}

	logf_("STAT", "wsio %s, root %s, softap %s%s, %d station(s) on the root",
			st.wsio_on ? "on" : "off", st.root ? "up" : "down", st.softap ? "on" : "off",
			st.restored ? " (restored by fast connect)" : "", st.stations);
}

static void cmd_stats (void)
{
	wsio_host_stats_t st;

	if (wsio_host_stats(&st) != 0)
	{
		LOG_ERR("AT+WSIOSTAT? failed");
		return;
	}

	logf_("STAT", "tx ok %u err %u | rx %u dropped %u queued %u",
			st.tx_ok, st.tx_err, st.rx_frames, st.rx_dropped, st.rx_queued);
	logf_("STAT", "tx results: acked %u, no ACK %u, unconfirmed %u, dropped %u",
			st.tx_acked, st.tx_noack, st.tx_unconfirmed, st.tx_dropped);
	logf_("STAT", "stations %u, heap free %u (min %u)", st.stations, st.heap_free, st.heap_min);
}

static int hex_decode (const char *s, uint8_t *buf, int size)
{
	int n = 0;
	unsigned int v;

	while (*s)
	{
		while (*s == ' ' || *s == ':' || *s == ',')
			s++;
		if (!*s)
			break;
		if (n >= size || sscanf(s, "%2x", &v) != 1)
			return -1;
		buf[n++] = (uint8_t)v;
		s += (s[1] && s[1] != ' ' && s[1] != ':' && s[1] != ',') ? 2 : 1;
	}

	return n;
}

/* the words of a line, up to max; the last one takes the rest of the line */
static int split (char *line, char *argv[], int max)
{
	int argc = 0;
	char *p = line;

	while (*p && argc < max)
	{
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		argv[argc++] = p;
		if (argc == max)
			break;
		while (*p && *p != ' ' && *p != '\t')
			p++;
		if (*p)
			*p++ = '\0';
	}

	return argc;
}

static void run_command (char *line)
{
	static char copy[CMD_LINE_MAX];
	char *argv[3];
	uint8_t mac[WSIO_HOST_MAC_LEN], buf[WSIO_HOST_MAX_PAYLOAD];
	int argc, who, len;

	line[strcspn(line, "\r\n")] = '\0';
	if (!line[0] || line[0] == '#')
		return;

	snprintf(copy, sizeof(copy), "%s", line);
	/* tree FOTA's chunks: one TX line each, not the command's 2 KB of hex */
	if (strncmp(copy, "sendp ", 6) != 0)
		LOG_CMD("%s", copy);

	/* the third word is the rest of the line: the text of "send" */
	argc = split(line, argv, 3);
	if (argc == 0)
		return;

	if (strcmp(argv[0], "help") == 0 || strcmp(argv[0], "?") == 0)
		cmd_help();
	else if (strcmp(argv[0], "quit") == 0 || strcmp(argv[0], "exit") == 0)
		g.stop = true;
	else if (strcmp(argv[0], "list") == 0)
		cmd_list();
	else if (strcmp(argv[0], "tree") == 0)
		cmd_tree();
	else if (strcmp(argv[0], "status") == 0)
		cmd_status();
	else if (strcmp(argv[0], "stats") == 0)
		cmd_stats();
	else if (strcmp(argv[0], "query") == 0)
	{
		int window = wsio_host_tree_query();

		if (window < 0)
			LOG_ERR("AT+WSIOTREE failed (busy, or the root is not up)");
		else
			logf_("TREE", "query sent: the answers are in after %d ms ('tree')", window);
	}
	else if ((strcmp(argv[0], "light") == 0 && argc == 3) ||
			 (strcmp(argv[0], "get") == 0 && argc == 2) ||
			 (strcmp(argv[0], "report") == 0 && argc == 2))
	{
		who = node_arg(argv[1], mac);
		if (who < 0)
		{
			LOG_ERR("no node '%s' (all, a MAC, or a 'list' number)", argv[1]);
			return;
		}

		g.seq++;
		if (argv[0][0] == 'l')
		{
			if (strcmp(argv[2], "on") != 0 && strcmp(argv[2], "off") != 0)
			{
				LOG_ERR("light <node> on|off");
				return;
			}
			len = sc_ctrl_set(buf, g.seq, strcmp(argv[2], "on") == 0);
		}
		else if (argv[0][0] == 'g')
			len = sc_ctrl_get(buf, g.seq, false);
		else if (who)
			len = sc_ctrl_get(buf, g.seq, true);
		else
			len = sc_report_all(buf, g.seq, 3000);

		send_frame(who ? mac : NULL, buf, len);
	}
	else if ((strcmp(argv[0], "send") == 0 || strcmp(argv[0], "sendhex") == 0) && argc >= 3)
	{
		who = node_arg(argv[1], mac);
		if (who < 0)
		{
			LOG_ERR("no node '%s' (all, a MAC, or a 'list' number)", argv[1]);
			return;
		}

		if (argv[0][4] == 'h')
		{
			len = hex_decode(argv[2], buf, sizeof(buf));
			if (len <= 0)
			{
				LOG_ERR("sendhex <node> <hex bytes>");
				return;
			}
		}
		else
		{
			len = strlen(argv[2]);
			if (len > (int)sizeof(buf))
				len = sizeof(buf);
			memcpy(buf, argv[2], len);
		}

		send_frame(who ? mac : NULL, buf, len);
	}
	else if (strcmp(argv[0], "sendp") == 0 && argc == 3)
	{
		/* sendp <proto> <node> <hex>: the third word is "<node> <hex>" */
		char *rest = argv[2], *hex;
		unsigned long proto = strtoul(argv[1], NULL, 0);
		char str[24];

		hex = rest + strcspn(rest, " \t");
		if (*hex)
			*hex++ = '\0';
		who = node_arg(rest, mac);
		len = hex_decode(hex, buf, sizeof(buf));
		if (who < 0 || len <= 0 || proto <= 1 || proto > 0xFFFF)
		{
			LOG_ERR("sendp <proto> <node> <hex>");
			return;
		}
		if (who)
			wsio_host_mac_to_str(mac, str, sizeof(str));
		else
			snprintf(str, sizeof(str), "all");
		logf_("TX", "%s %d B  proto %lu type 0x%02x", str, len, proto, buf[0]);
		if (wsio_host_send_proto((uint16_t)proto, who ? mac : NULL, buf, len) != 0)
			LOG_ERR("the target refused the frame to %s (AT+WSIOSENDP: is the root up, "
					"is the firmware an ATCMD WSIO root?)", str);
	}
	else if (strcmp(argv[0], "proto") == 0 && argc == 2)
	{
		unsigned long proto = strcmp(argv[1], "off") == 0 ? 0 : strtoul(argv[1], NULL, 0);

		if (proto == 1 || proto > 0xFFFF || wsio_host_rx_proto((uint16_t)proto) != 0)
			LOG_ERR("AT+WSIOPROTO=%lu failed", proto);
		else
			logf_("STAT", "protocol %lu frames: %s", proto, proto ? "taken in ([RXP])" : "off");
	}
	else if (strcmp(argv[0], "ping") == 0 && argc >= 2)
	{
		if (node_arg(argv[1], mac) != 1)
		{
			LOG_ERR("ping <node> [count]: one node");
			return;
		}
		if (wsio_host_ping(mac, argc >= 3 ? atoi(argv[2]) : 5) != 0)
			LOG_ERR("AT+WSIOPING failed (busy, or the root is not up)");
	}
	else if ((strcmp(argv[0], "txres") == 0 || strcmp(argv[0], "hex") == 0) && argc == 2)
	{
		bool on = strcmp(argv[1], "on") == 0;

		if (!on && strcmp(argv[1], "off") != 0)
		{
			LOG_ERR("%s on|off", argv[0]);
			return;
		}

		if (argv[0][0] == 'h')
			g.show_hex = on;
		else if (wsio_host_tx_result(on) != 0)
			LOG_ERR("AT+WSIOTXRES failed");
	}
	else if (strcmp(argv[0], "at") == 0 && argc >= 2)
	{
		const char *at = copy + 2;

		while (*at == ' ')
			at++;
		logf_("AT", "%s", wsio_host_at(at, at_line, NULL) == 0 ? "OK" : "ERROR");
	}
	else if (strcmp(argv[0], "wait") == 0 && argc == 2)
	{
		int ms = (int)(atof(argv[1]) * 1000);

		while (ms > 0 && !g.stop)
		{
			usleep(100 * 1000);
			ms -= 100;
		}
	}
	else
		LOG_ERR("unknown command (help)");
}

/**********************************************************************************************/

/*
 * One command line from stdin, read with read(2): select() sees what is in
 * the descriptor only, and stdio's fgets() would keep the lines after the
 * first of a burst (a script through a FIFO) in its
 * buffer until more input came. 1: a line in line, 0: none yet, -1: EOF.
 */
static char s_in_buf[2 * CMD_LINE_MAX];
static int s_in_fill;

/* the first line of s_in_buf (or all of it) into line; its length taken */
static int take_cmd_line (char *line, int size, int n)
{
	int k = n < size - 1 ? n : size - 1;	/* longer than a command: cut */

	memcpy(line, s_in_buf, k);
	line[k] = '\0';
	memmove(s_in_buf, s_in_buf + n, s_in_fill - n);
	s_in_fill -= n;
	return 1;
}

/* a complete line already read: no select() wait for it */
static bool cmd_line_pending (void)
{
	return memchr(s_in_buf, '\n', s_in_fill) != NULL || s_in_fill == (int)sizeof(s_in_buf);
}

static int read_cmd_line (char *line, int size)
{
	char *nl;
	int n;

	if (!cmd_line_pending())
	{
		/* one read: select() said there is something */
		n = read(STDIN_FILENO, s_in_buf + s_in_fill, sizeof(s_in_buf) - s_in_fill);
		if (n == 0)
			return s_in_fill ? take_cmd_line(line, size, s_in_fill) : -1;
		if (n < 0)
			return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
		s_in_fill += n;
	}
	nl = memchr(s_in_buf, '\n', s_in_fill);
	if (nl)
		return take_cmd_line(line, size, (int)(nl - s_in_buf) + 1);
	if (s_in_fill == (int)sizeof(s_in_buf))
		return take_cmd_line(line, size, s_in_fill);
	return 0;	/* the rest of the line comes later */
}

static void on_signal (int sig)
{
	(void)sig;
	g.stop = true;
}

static void usage (void)
{
	printf("Usage: %s [options]\n"
		"\n"
		"Brings the WSIO tree root up (ATCMD_HSPI built with ATCMD_WSIO=y) and exchanges\n"
		"frames with the tree nodes; every frame and event is logged. Commands come from\n"
		"stdin ('help'); with stdin closed it keeps logging until Ctrl-C.\n"
		"\n"
		"Host interface:\n"
		"  -D <device>     SPI device (default /dev/spidev0.0), or the UART with -U\n"
		"  -c <hz>         SPI clock (default 20000000)\n"
		"  -E <0..3>       SPI EIRQ: 0 low, 1 high, 2 falling, 3 rising (default: polling)\n"
		"  -U              UART instead of SPI (-D /dev/ttyAMA0 -b 115200 [-f])\n"
		"  -b <baud>       UART baud rate (default 115200)\n"
		"  -f              UART RTS/CTS flow control\n"
		"Root SoftAP (the nodes' network; sample_wsio_tree defaults):\n"
		"  -n              do not start the SoftAP, use the target as it is\n"
		"  -C <country>    default US\n"
		"  -F <freq[@bw]>  MHz, default 918.0@4\n"
		"  -s <ssid>       default wsio_tree\n"
		"  -k <security>   open | wpa2-psk | wpa3-owe | wpa3-sae (default wpa3-sae)\n"
		"  -p <password>   default wsio_tree_12345678\n"
		"  -m <max sta>    default: the firmware's\n"
		"  -r <0|1>        fast connect off / on (default 1)\n"
		"Console:\n"
		"  -o <file>       append the log to a file too\n"
		"  -x              log the bytes of every frame\n"
		"  -v              log every AT line\n"
		"  -h              this help\n", APP_NAME);
}

int main (int argc, char *argv[])
{
	wsio_host_hif_t hif = { WSIO_HOST_HIF_SPI, "/dev/spidev0.0", 20000000, -1, false, false };
	wsio_host_softap_t ap = { "US", "918.0@4", "wsio_tree", "wpa3-sae", "wsio_tree_12345678", 0, 1 };
	wsio_host_cb_t cb = { on_rx, on_station, on_event, NULL, on_rx_proto };
	bool start_softap = true, uart = false, eof = false, kept = false;
	const char *log_path = NULL;
	static char line[CMD_LINE_MAX];
	char mac[24];
	int opt, ret;

	while ((opt = getopt(argc, argv, "D:c:E:Ub:fnC:F:s:k:p:m:r:o:xvh")) != -1)
	{
		switch (opt)
		{
			case 'D': hif.device = optarg; break;
			case 'c': hif.speed = strtoul(optarg, NULL, 10); break;
			case 'E': hif.spi_eirq = atoi(optarg); break;
			case 'U': uart = true; break;
			case 'b': hif.speed = strtoul(optarg, NULL, 10); break;
			case 'f': hif.uart_flowctrl = true; break;
			case 'n': start_softap = false; break;
			case 'C': ap.country = optarg; break;
			case 'F': ap.freq = optarg; break;
			case 's': ap.ssid = optarg; break;
			case 'k': ap.security = optarg; break;
			case 'p': ap.password = optarg; break;
			case 'm': ap.max_sta = atoi(optarg); break;
			case 'r': ap.fast_connect = atoi(optarg) ? 1 : 0; break;
			case 'o': log_path = optarg; break;
			case 'x': g.show_hex = true; break;
			case 'v': hif.at_log = true; break;
			case 'h': usage(); return 0;
			default: usage(); return 1;
		}
	}

	if (uart)
	{
		hif.type = WSIO_HOST_HIF_UART;
		if (strcmp(hif.device, "/dev/spidev0.0") == 0)
			hif.device = "/dev/ttyAMA0";
		if (hif.speed == 20000000)
			hif.speed = 115200;
	}

	pthread_mutex_init(&g.log_lock, NULL);
	pthread_mutex_init(&g.node_lock, NULL);

	if (log_path && !(g.log_file = fopen(log_path, "a")))
	{
		fprintf(stderr, "%s: %s\n", log_path, strerror(errno));
		return 1;
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	LOG_SYS("%s %s, %s %s", APP_NAME, APP_VERSION, uart ? "UART" : "SPI", hif.device);

	ret = wsio_host_open(&hif, &cb);
	if (ret != 0)
	{
		LOG_ERR("cannot open %s (%s)", hif.device, strerror(-ret));
		return 1;
	}

	if (wsio_host_wait_ready(15000) != 0)
	{
		LOG_ERR("the target does not answer AT");
		wsio_host_close();
		return 1;
	}

	if (wsio_host_macaddr(mac, sizeof(mac)) == 0)
		LOG_SYS("target %s", mac);

	if (start_softap)
	{
		LOG_SYS("root SoftAP: \"%s\" %s %s MHz %s", ap.ssid, ap.security, ap.freq, ap.country);
		if (wsio_host_root_start(&ap, &kept) != 0)
		{
			LOG_ERR("the root did not come up (ATCMD built with ATCMD_WSIO=y? the network?)");
			wsio_host_close();
			return 1;
		}
		if (kept)
			LOG_SYS("the SoftAP was running already: kept as it is");
		cmd_status();
	}
	else
		cmd_status();

	LOG_SYS("ready: type 'help'");

	while (!g.stop)
	{
		fd_set fds;
		struct timeval tv = { 0, 200 * 1000 };

		if (!wsio_host_alive())
		{
			LOG_ERR("the link to the target is gone");
			break;
		}

		if (eof)
		{
			usleep(200 * 1000);
			continue;
		}

		if (!cmd_line_pending())
		{
			FD_ZERO(&fds);
			FD_SET(STDIN_FILENO, &fds);
			if (select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv) <= 0)
				continue;
		}

		ret = read_cmd_line(line, sizeof(line));
		if (ret < 0)
		{
			eof = true;
			LOG_SYS("stdin closed: logging only, Ctrl-C to quit");
			continue;
		}
		if (ret > 0)
			run_command(line);
	}

	LOG_SYS("bye");
	wsio_host_close();

	if (g.log_file)
		fclose(g.log_file);

	return 0;
}
