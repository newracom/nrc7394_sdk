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
 * sample_wsio_tree root: the console's host interface, "wsioh" - what a
 * host (Canopy, sdk/apps/atcmd/host/nrc-canopy, adapter cli) needs
 * on top of the console's own "wsio tree|info|nctrl|ping|cfg": the console
 * twins of the ATCMD root's generic WSIO primitives (docs/atcmd_wsio.md).
 * The host builds every frame itself - the application's CTRL, the Node
 * FOTA's INFO / CHUNK / END / APPLY, the reliable broadcast envelope - the
 * way it does for an ATCMD root; this file only carries them.
 *
 *   wsioh on | off         a host attached (AT+WSIORXMODE=1's place): from
 *                          "on" to "off" (or a reboot, or HOST_IDLE_MS
 *                          without a line from the host) the console UART's
 *                          RX callback is this file's (no echo; whole lines
 *                          up to HOST_LINE_MAX), the "@W" lines below go out
 *   wsioh stat             +WSIO?'s twin and this file's counters
 *   wsioh proto [<p>|0]    AT+WSIOPROTO: that protocol's frames to the host
 *                          too (0x0002 or 0x0101..0xFFFF; one at a time)
 *   wsioh txres [0|1]      AT+WSIOTXRES: a TX result per frame sent
 *   wsioh bcmc [0|1]       AT+WSIOBCMC: a group frame as one unicast copy
 *                          per station (1) or one group frame (0)
 *   wsioh bcmcmcs [<mcs>]  AT+WBCMCMCS: the SoftAP's group MCS (-1, 0..7, 10)
 *   wsioh bcbuf [0|1]      AT+WBCMCBUF: the SoftAP's DTIM buffering of group
 *                          frames
 *
 * Lines from the host while it is attached:
 *   "@S <seq> <proto> <mac|all> <crc32> <base64>"   one frame (AT+WSIOSENDP,
 *        AT+WSIOSEND for proto 0x0100): <crc32> zlib CRC-32, 8 hex digits, of
 *        "<seq> <proto> <mac|all> " (the tokens as sent) followed by the
 *        decoded payload (1..NRC_WSIO_MAX_PAYLOAD bytes) - a character lost
 *        in any of them is a CRC error, never a frame to another protocol
 *        or node
 *        -> "@W ok <seq> <id>" (id 0 without txres), "@W err <seq> <why>"
 *           (proto, mac, tx <rc>), or "@W err - <why>" for a line it could
 *           not trust (format, decode, crc, long): the line in flight
 *   any other line: a console command, run as typed (its "OK" / "ERROR: ..."
 *        ends its answer)
 * The host sends a line only after the previous one's answer (two line
 * slots: a third line is dropped).
 *
 * Lines to the host (each one print, never while no host is attached),
 * "@W <text> *<crc32>": <crc32> zlib CRC-32 of <text>, 8 hex digits. The
 * console's print buffer is shared by every task without a lock: a line
 * printed while another task prints can come out with the other line's
 * tail in it; the CRC makes such a line one the host drops, never one it
 * reads wrong data from. <text>:
 *   "rx <proto> <mac> <len> <hex>"   a frame of the application's
 *        protocol (the types this application serves) or of "proto"'s
 *        (+WSIORXD / +WSIORXP); "rxlong <proto> <mac> <len>": one longer
 *        than HOST_RX_MAX, not carried
 *   "txres <mac> <id> <st>"          +WSIOEVENT:"TX_RESULT" (0 acked,
 *        1 no ACK, 2 unconfirmed, 3 dropped)
 *   "ok ...", "err ...", "on <ver> <line max>", "off", "stat ...",
 *   "<knob> <value>"
 *
 * A host that went away without "off" (Canopy stopped, the cable pulled):
 * after HOST_IDLE_MS without a complete line from it the interface does
 * what "off" does and says so in one console line; a host that comes back
 * sends "wsioh on" again (Canopy sends a line at least every 30 s while
 * attached: its table read every 10 s, a keep-alive otherwise).
 *
 * Throughput: the console UART is 115200 8N1 without flow control (11,520
 * B/s): a 1 KiB FOTA chunk (1,031 B frame) is 1,375 base64 characters;
 * bench 11-23: 0.169 s a line to its answer, ~4 min a full pass of a
 * 1.2 MB image.
 *
 * RAM: none while no host ever attached (a few counters). The first "on"
 * takes the two line slots (2 x 2,180 B), the decode buffer (1,495 B) and
 * the "@W rx" line buffer (1,008 B): ~6.9 KB, and a task (HOST_TASK_STACK
 * words, 4 KB) with its TCB and queue (~0.3 KB), ~11.2 KB from the heap in
 * all, kept until the next boot; frames waiting in the queue take their
 * copies on top (HOST_Q_BYTES at most).
 * Threads: the line slots fill in the console UART's RX callback (ISR or
 * its RX task); every "@W" line is printed and every host line run on the
 * "wsio_host" task alone. The frames' callbacks (the MAC RX task's, the
 * mr_wsio task's for the application's frames) and the system task's TX
 * result callback only copy and queue (HOST_Q_DEPTH / HOST_Q_BYTES, the
 * rest dropped and counted in "stat"): the console UART never holds the
 * application's task. While a host is attached the status collector's
 * per-event console lines and the periodic summary line are left out (the
 * host reads the frames; "smartconn status" / "sum" still answer): they
 * were printed at the same moment as the frame's "@W rx" and came out
 * mixed with it.
 *
 * Protocol 0x0002 on a root is the console's own FOTA sender's ("wsio
 * fota"): "proto 2" takes it over while no session of that sender runs,
 * and gives it back to that sender when released ("proto 0", "off";
 * nrc_canopy_fota_tx_start() takes it again, as any "canopy fota" command does).
 */

#include <stdarg.h>
#include <stdio.h>

#include "nrc_sdk.h"
#include "api_canopy.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "util_cmd.h"

#include "multi_role_wsio_app_i.h"
#include "multi_role_wsio_host.h"

#define HTAG			"[MR] host: "

#define HOST_PROTO_VER		2	/* 2: the "@W" lines' CRC, the "@S" CRC's header */
/* a line: "@S" + seq + proto + "all"/MAC + CRC-32 + the base64 of the
 * longest payload (4 * ceil(1495 / 3) = 1996) */
#define HOST_LINE_MAX		2176
#define HOST_RX_MAX		480	/* a frame to the host: its "@W" line in one print (< 1 KB) */
#define HOST_W_LINE		(2 * HOST_RX_MAX + 48)	/* "rx <proto> <mac> <len> <hex>" */
#define HOST_Q_DEPTH		32
#define HOST_Q_BYTES		12288	/* frames queued for the host, at most */
/* no complete line from the host this long: "off" (Canopy sends one at
 * least every 30 s while attached) */
#define HOST_IDLE_MS		120000
#define HOST_TASK_STACK		1024	/* words: the console commands it runs */

enum { SL_FILL, SL_WORK };
enum { EV_LINE, EV_RX, EV_TXRES };

struct host_slot {
	volatile uint8_t st;
	bool lng;
	uint16_t len;
	char buf[HOST_LINE_MAX];
};

struct host_mem {
	struct host_slot slot[2];
	uint8_t frame[NRC_WSIO_MAX_PAYLOAD];
	char line[HOST_W_LINE];			/* "@W rx" (the wsio_host task's) */
};

struct host_qi {
	uint8_t kind;
	uint8_t slot;
	void *p;
};

struct host_rx {
	uint8_t mac[6];
	uint16_t proto;
	uint16_t len;
	uint8_t data[];
};

struct host_tx {
	uint8_t mac[6];
	uint16_t id;
	uint8_t st;
};

static struct {
	volatile bool on;
	bool txres;
	uint16_t proto;			/* "proto"'s, 0 none */
	uint16_t tx_id;
	uint8_t fill;			/* the slot the RX callback fills */
	bool skip;			/* a line being dropped: up to its end */
	uint32_t last_ms;		/* the host's last complete line */
	struct host_mem *m;		/* heap, from the first "on" */
	void (*cli_prev)(char);		/* the console's RX callback before "on" */
	QueueHandle_t q;
	TaskHandle_t task;
	uint32_t q_bytes;
	uint32_t rx, rx_drop, rx_long, tx_ok, tx_err, ln_drop, ln_long;
} s_h;

extern void (*g_cli_callback)(char);	/* hal_uart.c: the console's RX callback */

/* zlib's CRC-32 (the host's zlib.crc32(data, crc)): crc 0 to start, the
 * last result to go on */
static uint32_t host_crc32(uint32_t crc, const void *buf, size_t n)
{
	const uint8_t *p = buf;
	uint32_t c = ~crc;
	int k;

	while (n--) {
		c ^= *p++;
		for (k = 0; k < 8; k++)
			c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1;
	}
	return ~c;
}

/* one "@W <text> *<crc32>" line, <text> already formatted */
static void host_w_text(const char *text)
{
	nrc_usr_print("@W %s *%08lx\n", text, (unsigned long)host_crc32(0, text, strlen(text)));
}

/* one short "@W" line (the answers, a TX result) */
static void host_w(const char *fmt, ...)
{
	char b[192];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	host_w_text(b);
}

/* ---- the console UART's RX callback (ISR or the UART's RX task) ---------- */

static inline bool host_in_isr(void)
{
	uint32_t ipsr;

	__asm volatile("mrs %0, ipsr" : "=r"(ipsr));
	return (ipsr & 0x1FF) != 0;
}

static void host_slot_free(struct host_slot *sl)
{
	sl->len = 0;
	sl->lng = false;
	sl->st = SL_FILL;		/* last: the RX callback reads it first */
}

static void host_uart_rx(char c)
{
	struct host_slot *sl;
	struct host_qi qi;
	BaseType_t woken = pdFALSE;
	bool queued;

	if (!s_h.on) {
		/* the host went off while another reader (the FOTA loader)
		 * had the console: give it back on the first character */
		if (s_h.cli_prev) {
			g_cli_callback = s_h.cli_prev;
			s_h.cli_prev(c);
		}
		return;
	}
	if (c == '\n')
		return;
	if (s_h.skip) {
		/* the rest of a dropped line: never run as a line of its own */
		if (c == '\r')
			s_h.skip = false;
		return;
	}
	sl = &s_h.m->slot[s_h.fill];
	if (sl->st != SL_FILL) {
		s_h.ln_drop++;		/* the host did not wait for an answer */
		s_h.skip = c != '\r';
		return;
	}
	if (c != '\r') {
		if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E)
			return;
		if (sl->len < HOST_LINE_MAX - 1)
			sl->buf[sl->len++] = c;
		else
			sl->lng = true;
		return;
	}
	if (!sl->len && !sl->lng)
		return;
	sl->buf[sl->len] = '\0';
	sl->st = SL_WORK;
	qi.kind = EV_LINE;
	qi.slot = s_h.fill;
	qi.p = NULL;
	if (host_in_isr())
		queued = xQueueSendFromISR(s_h.q, &qi, &woken) == pdTRUE;
	else
		queued = xQueueSend(s_h.q, &qi, 0) == pdTRUE;
	if (!queued) {
		s_h.ln_drop++;
		host_slot_free(sl);	/* lost: the host times out and sends it again */
		return;
	}
	s_h.fill ^= 1;
	if (woken)
		portYIELD_FROM_ISR(woken);
}

/* ---- frames and TX results to the host (other tasks: copy and queue) ---- */

static void host_post(uint8_t kind, void *p, uint16_t bytes)
{
	struct host_qi qi = { kind, 0, p };

	if (xQueueSend(s_h.q, &qi, 0) != pdTRUE) {
		portENTER_CRITICAL();
		s_h.q_bytes -= bytes;
		s_h.rx_drop++;
		portEXIT_CRITICAL();
		vPortFree(p);
	}
}

static void host_post_rx(const uint8_t *sa, uint16_t proto, const uint8_t *payload, uint16_t len)
{
	uint16_t n = len <= HOST_RX_MAX ? len : 0;
	struct host_rx *r;
	bool full;

	if (!s_h.on)
		return;
	portENTER_CRITICAL();
	full = s_h.q_bytes + n > HOST_Q_BYTES;
	if (full)
		s_h.rx_drop++;
	else
		s_h.q_bytes += n;
	portEXIT_CRITICAL();
	if (full)
		return;
	r = pvPortMalloc(sizeof(*r) + n);
	if (!r) {
		portENTER_CRITICAL();
		s_h.q_bytes -= n;
		s_h.rx_drop++;
		portEXIT_CRITICAL();
		return;
	}
	memcpy(r->mac, sa, 6);
	r->proto = proto;
	r->len = len;
	if (n)
		memcpy(r->data, payload, n);
	host_post(EV_RX, r, n);
}

/* the mr_wsio task: the application's frames, copied and queued like
 * "proto"'s - never printed here (the console UART would hold the
 * application's task for the line's time, ~30 ms a LINKSTAT) */
void multi_role_wsio_host_app_rx(const uint8_t *sa, const uint8_t *payload, uint16_t len)
{
	host_post_rx(sa, MR_WSIO_PROTO, payload, len);
}

bool multi_role_wsio_host_attached(void)
{
	return s_h.on;
}

/* MAC RX task: "proto"'s frames */
static void host_proto_rx(int vif_id, const uint8_t *sa, const uint8_t *da, uint16_t proto,
			  const uint8_t *payload, uint16_t len, void *ctx)
{
	(void)vif_id;
	(void)da;
	(void)ctx;
	host_post_rx(sa, proto, payload, len);
}

/* system task: a frame's TX result */
static void host_tx_status(int vif_id, const uint8_t *da, uint32_t cookie,
			   nrc_wsio_tx_status_t st, void *ctx)
{
	struct host_tx *t;

	(void)vif_id;
	(void)ctx;
	if (!s_h.on)
		return;
	t = pvPortMalloc(sizeof(*t));
	if (!t) {
		portENTER_CRITICAL();
		s_h.rx_drop++;
		portEXIT_CRITICAL();
		return;
	}
	memcpy(t->mac, da, 6);
	t->id = (uint16_t)cookie;
	t->st = (uint8_t)st;
	host_post(EV_TXRES, t, 0);
}

/* ---- the wsio_host task -------------------------------------------------- */

static const char s_hx[] = "0123456789abcdef";

/* "@W rx <proto> <mac> <len> <hex> *<crc32>" into line (HOST_W_LINE), printed */
static void host_w_rx(char *line, uint16_t proto, const uint8_t *mac, const uint8_t *b,
		      uint16_t len)
{
	char m[18];
	char *h;
	uint16_t i;

	nrc_wsio_mac_str(mac, m);
	if (len > HOST_RX_MAX) {
		s_h.rx_long++;
		host_w("rxlong %u %s %u", proto, m, len);
		return;
	}
	h = line + snprintf(line, HOST_W_LINE, "rx %u %s %u ", proto, m, len);
	for (i = 0; i < len; i++) {
		h[2 * i] = s_hx[b[i] >> 4];
		h[2 * i + 1] = s_hx[b[i] & 0x0F];
	}
	h[2 * len] = '\0';
	s_h.rx++;
	host_w_text(line);
}

static void host_print_rx(const struct host_rx *r)
{
	host_w_rx(s_h.m->line, r->proto, r->mac, r->data, r->len);
}

static int host_b64v(char c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	if (c == '+')
		return 62;
	if (c == '/')
		return 63;
	return -1;
}

/* standard base64 with its padding -> the byte count, -1 not one / too long */
static int host_b64_decode(const char *s, uint8_t *out, int max)
{
	size_t n = strlen(s), i;
	int o = 0, v[4], k, pad;

	if (!n || n % 4)
		return -1;
	for (i = 0; i < n; i += 4) {
		pad = 0;
		for (k = 0; k < 4; k++) {
			if (s[i + k] == '=' && i + 4 == n && k >= 2) {
				v[k] = 0;
				pad++;
			} else if (pad || (v[k] = host_b64v(s[i + k])) < 0) {
				return -1;
			}
		}
		if (o + 3 - pad > max)
			return -1;
		out[o++] = (uint8_t)(v[0] << 2 | v[1] >> 4);
		if (pad < 2)
			out[o++] = (uint8_t)(v[1] << 4 | v[2] >> 2);
		if (pad < 1)
			out[o++] = (uint8_t)(v[2] << 6 | v[3]);
	}
	return o;
}

static char *host_tok(char **p)
{
	char *s = *p, *t;

	while (*s == ' ')
		s++;
	if (!*s)
		return NULL;
	t = s;
	while (*s && *s != ' ')
		s++;
	if (*s)
		*s++ = '\0';
	*p = s;
	return t;
}

/* "@S <seq> <proto> <mac|all> <crc32> <base64>": one frame */
static void host_send(char *args)
{
	static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	char *p = args, *t_seq, *t_proto, *t_mac, *t_crc, *t_b64, *e;
	unsigned long seq, proto, crc;
	uint32_t c;
	uint8_t da[6];
	uint16_t id = 0;
	int n = 0, vif, rc;
	const char *why = NULL;

	t_seq = host_tok(&p);
	t_proto = host_tok(&p);
	t_mac = host_tok(&p);
	t_crc = host_tok(&p);
	t_b64 = host_tok(&p);
	if (!t_seq || !t_b64 || host_tok(&p) || strlen(t_crc) != 8) {
		host_w("err - format");
		return;
	}
	crc = strtoul(t_crc, &e, 16);
	if (*e) {
		host_w("err - format");
		return;
	}
	n = host_b64_decode(t_b64, s_h.m->frame, NRC_WSIO_MAX_PAYLOAD);
	if (n < 1) {
		host_w("err - decode");
		return;
	}
	/* the CRC covers the header tokens as sent and the payload: nothing of
	 * the line is used before it checks (the seq of a damaged line is not
	 * trusted either: "-" answers the line in flight) */
	c = host_crc32(0, t_seq, strlen(t_seq));
	c = host_crc32(c, " ", 1);
	c = host_crc32(c, t_proto, strlen(t_proto));
	c = host_crc32(c, " ", 1);
	c = host_crc32(c, t_mac, strlen(t_mac));
	c = host_crc32(c, " ", 1);
	if (host_crc32(c, s_h.m->frame, (size_t)n) != (uint32_t)crc) {
		host_w("err - crc");
		return;
	}
	seq = strtoul(t_seq, &e, 10);
	if (*e) {
		host_w("err - format");
		return;
	}
	proto = strtoul(t_proto, &e, 0);
	if (*e || !proto || proto == NRC_WSIO_PROTO_TREE || proto > 0xFFFF)
		why = "proto";
	else if (!strcmp(t_mac, "all"))
		memcpy(da, bcast, 6);
	else if (!nrc_wsio_mac_parse(t_mac, da))
		why = "mac";
	if (why) {
		host_w("err %lu %s", seq, why);
		return;
	}
	vif = nrc_wsio_route_vif(da);
	if (vif < 0) {
		rc = NRC_WSIO_ERR_NOLINK;
	} else if (s_h.txres) {
		uint16_t next = ++s_h.tx_id ? s_h.tx_id : ++s_h.tx_id;

		rc = nrc_wsio_send_ex(vif, da, (uint16_t)proto, s_h.m->frame, (uint16_t)n,
				      host_tx_status, NULL, next);
		if (rc > 0) {
			id = next;
			rc = NRC_WSIO_OK;
		}
	} else {
		rc = nrc_wsio_send(vif, da, (uint16_t)proto, s_h.m->frame, (uint16_t)n);
	}
	if (rc != NRC_WSIO_OK) {
		s_h.tx_err++;
		host_w("err %lu tx %d", seq, -rc);
		return;
	}
	s_h.tx_ok++;
	host_w("ok %lu %u", seq, id);
}

static void host_line(struct host_slot *sl)
{
	char *line = sl->buf;

	s_h.last_ms = nrc_wsio_now_ms();
	if (sl->lng) {
		s_h.ln_long++;
		host_w("err - long");
	} else if (line[0] == '@' && line[1] == 'S' && line[2] == ' ') {
		host_send(line + 3);
	} else if (line[0] == '@' || strlen(line) >= NRC_MAX_CMDLINE_SIZE) {
		/* an "@S" line that lost a character of its prefix on the UART:
		 * no console command starts with '@' or is this long (util_cmd
		 * would answer "Command too long", which a host reads as a reset
		 * it did not see) - the host sends the line again */
		host_w("err - format");
	} else if (line[0]) {
		/* a console command, as the console runs it (its own
		 * "OK" / "ERROR: <cmd>" line ends it) */
		(void)util_cmd_run_command(line);
	}
	portENTER_CRITICAL();
	host_slot_free(sl);
	portEXIT_CRITICAL();
}

static int host_off(void);

static void host_task(void *arg)
{
	struct host_qi qi;

	(void)arg;
	for (;;) {
		/* the host gone without "off": the console back to a person (checked
		 * every turn - a busy tree keeps the queue from ever timing out) */
		if (s_h.on && nrc_wsio_now_ms() - s_h.last_ms >= HOST_IDLE_MS) {
			nrc_usr_print(HTAG "no line from the host for %u s: off "
				      "(the console echoes again; a host sends \"wsioh on\")\n",
				      (unsigned)(HOST_IDLE_MS / 1000));
			(void)host_off();
		}
		if (xQueueReceive(s_h.q, &qi, pdMS_TO_TICKS(1000)) != pdTRUE)
			continue;
		if (qi.kind == EV_LINE) {
			host_line(&s_h.m->slot[qi.slot]);
		} else if (qi.kind == EV_RX) {
			struct host_rx *r = qi.p;
			uint16_t n = r->len <= HOST_RX_MAX ? r->len : 0;

			if (s_h.on)
				host_print_rx(r);
			vPortFree(r);
			portENTER_CRITICAL();
			s_h.q_bytes -= n;
			portEXIT_CRITICAL();
		} else {
			struct host_tx *t = qi.p;
			char m[18];

			if (s_h.on) {
				nrc_wsio_mac_str(t->mac, m);
				host_w("txres %s %u %u", m, t->id, t->st);
			}
			vPortFree(t);
		}
	}
}

/* ---- the console command ------------------------------------------------- */

#if defined(INCLUDE_CANOPY_FOTA_TX)
/* the console's own FOTA sender is in a session, an apply, a load or the
 * root's install: protocol 0x0002 stays its own */
static bool host_fota_tx_busy(void)
{
	uint8_t a = nrc_canopy_fota_tx_activity();

	return a == NRC_CANOPY_FOTA_TX_ACT_SEND || a == NRC_CANOPY_FOTA_TX_ACT_LOAD ||
	       a == NRC_CANOPY_FOTA_TX_ACT_INSTALL;
}
#else
static bool host_fota_tx_busy(void)
{
	return false;
}
#endif

static void host_proto_release(void)
{
	if (!s_h.proto)
		return;
	nrc_wsio_register(s_h.proto, NULL, NULL);
#if defined(INCLUDE_CANOPY_FOTA_TX)
	/* back to the console's own "canopy fota" sender */
	if (s_h.proto == NRC_CANOPY_PROTO_FOTA && nrc_canopy_fota_tx_start() == NRC_SUCCESS)
		nrc_usr_print(HTAG "protocol 0x0002 back to the console's \"canopy fota\"\n");
#endif
	s_h.proto = 0;
}

/* 0, 0x0002 (the Node FOTA's) or an application's / a test protocol past
 * the application channel's 0x0100 - not the SDK's own */
static bool host_proto_ok(unsigned long p)
{
	return p == 0 || p == NRC_CANOPY_PROTO_FOTA ||
	       (p > NRC_WSIO_PROTO_APP && p <= 0xFFFF);
}

static bool host_start(void)
{
	if (!s_h.m) {
		s_h.m = pvPortMalloc(sizeof(*s_h.m));
		if (!s_h.m)
			return false;
		memset(s_h.m, 0, sizeof(*s_h.m));
	}
	if (!s_h.q) {
		s_h.q = xQueueCreate(HOST_Q_DEPTH, sizeof(struct host_qi));
		if (!s_h.q)
			return false;
		if (xTaskCreate(host_task, "wsio_host", HOST_TASK_STACK, NULL, USER_APP_TASK_PRIORITY,
				&s_h.task) != pdPASS) {
			vQueueDelete(s_h.q);
			s_h.q = NULL;
			return false;
		}
	}
	return true;
}

static int host_on(void)
{
	if (!s_h.on) {
		if (!host_start()) {
			host_w("err memory");
			return CMD_RET_FAILURE;
		}
		portENTER_CRITICAL();
		host_slot_free(&s_h.m->slot[0]);
		host_slot_free(&s_h.m->slot[1]);
		s_h.fill = 0;
		s_h.skip = false;
		s_h.last_ms = nrc_wsio_now_ms();
		if (g_cli_callback != host_uart_rx) {
			s_h.cli_prev = g_cli_callback;
			g_cli_callback = host_uart_rx;
		}
		s_h.on = true;
		portEXIT_CRITICAL();
	}
	host_w("on %d %d", HOST_PROTO_VER, HOST_LINE_MAX);
	return CMD_RET_SUCCESS;
}

static int host_off(void)
{
	host_proto_release();
	s_h.txres = false;
	portENTER_CRITICAL();
	s_h.on = false;
	if (g_cli_callback == host_uart_rx && s_h.cli_prev)
		g_cli_callback = s_h.cli_prev;
	portEXIT_CRITICAL();
	host_w("off");
	return CMD_RET_SUCCESS;
}

static void host_stat(void)
{
	bool root = MR_WSIO_IS_ROOT(multi_role_wsio_role);
	bool up = root && nrc_wsio_tree_is_enabled();

	/* +WSIO:<on>,<role 1 root>,<SoftAP up>,<sta up 0>,<restored>,<stations> */
	host_w("stat %d,%d,%d,0,%d,%u host %d proto %u txres %d rx %lu drop %lu long %lu "
		      "tx %lu err %lu lndrop %lu lnlong %lu stack %lu",
		      multi_role_wsio_role >= 0 ? 1 : 0, root ? 1 : 0, up ? 1 : 0,
		      up && nrc_wsio_tree_softap_restored(WSIO_ROLE_ROOT_AP_VIF) ? 1 : 0,
		      up ? (unsigned)nrc_wifi_softap_get_sta_num(WSIO_ROLE_ROOT_AP_VIF) : 0,
		      s_h.on ? 1 : 0, s_h.proto, s_h.txres ? 1 : 0, (unsigned long)s_h.rx,
		      (unsigned long)s_h.rx_drop, (unsigned long)s_h.rx_long, (unsigned long)s_h.tx_ok,
		      (unsigned long)s_h.tx_err, (unsigned long)s_h.ln_drop, (unsigned long)s_h.ln_long,
		      /* the wsio_host task's stack never used so far, words (0: no task yet) */
		      s_h.task ? (unsigned long)uxTaskGetStackHighWaterMark(s_h.task) : 0UL);
}

/* "0" / "1" -> 0 / 1, else -1 */
static int host_bit(const char *s)
{
	return !strcmp(s, "0") ? 0 : !strcmp(s, "1") ? 1 : -1;
}

static int cmd_wsioh(cmd_tbl_t *t, int argc, char *argv[])
{
	const char *sub = argc >= 2 ? argv[1] : "stat";
	const char *val = argc >= 3 ? argv[2] : NULL;
	char *e;

	(void)t;
	if (!strcmp(sub, "stat")) {
		host_stat();
		return CMD_RET_SUCCESS;
	}
	if (!strcmp(sub, "off"))
		return host_off();
	/* the rest: the root's (its SoftAP, its tree) */
	if (!MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
		host_w("err role");
		return CMD_RET_FAILURE;
	}
	if (!strcmp(sub, "on"))
		return host_on();
	if (!strcmp(sub, "proto")) {
		if (val) {
			unsigned long p = strtoul(val, &e, 0);

			if (*e || !host_proto_ok(p)) {
				host_w("err proto");
				return CMD_RET_FAILURE;
			}
			if (p != s_h.proto) {
				if (p == NRC_CANOPY_PROTO_FOTA && host_fota_tx_busy()) {
					host_w("err busy");
					return CMD_RET_FAILURE;
				}
				if (p && p != NRC_CANOPY_PROTO_FOTA && nrc_wsio_is_registered((uint16_t)p)) {
					host_w("err taken");
					return CMD_RET_FAILURE;
				}
				host_proto_release();
				if (p && nrc_wsio_register((uint16_t)p, host_proto_rx, NULL) != NRC_SUCCESS) {
					host_w("err register");
					return CMD_RET_FAILURE;
				}
				s_h.proto = (uint16_t)p;
			}
		}
		host_w("proto %u", s_h.proto);
		return CMD_RET_SUCCESS;
	}
	if (!strcmp(sub, "txres") || !strcmp(sub, "bcmc") || !strcmp(sub, "bcbuf")) {
		int b = val ? host_bit(val) : -2;

		if (b == -1) {
			host_w("err value");
			return CMD_RET_FAILURE;
		}
		if (sub[0] == 't') {
			if (b >= 0)
				s_h.txres = b == 1;
			host_w("txres %d", s_h.txres ? 1 : 0);
		} else if (sub[2] == 'm') {
			if (b >= 0)
				nrc_wifi_set_4address_bcmc_as_uni(b == 1);
			host_w("bcmc %d", nrc_wifi_get_4address_bcmc_as_uni() ? 1 : 0);
		} else {
			if (b >= 0)
				nrc_wifi_set_bcmc_buffering(b == 1);
			host_w("bcbuf %d", nrc_wifi_get_bcmc_buffering() ? 1 : 0);
		}
		return CMD_RET_SUCCESS;
	}
	if (!strcmp(sub, "bcmcmcs")) {
		int8_t mcs = -1;

		if (val) {
			long v = strtol(val, &e, 10);

			if (*e || !(v == -1 || (v >= 0 && v <= 7) || v == 10) ||
			    nrc_wifi_set_bcmc_mcs((int8_t)v) != WIFI_SUCCESS) {
				host_w("err value");
				return CMD_RET_FAILURE;
			}
		}
		nrc_wifi_get_bcmc_mcs(&mcs);
		host_w("bcmcmcs %d,%u", mcs, (unsigned)nrc_wifi_get_bcmc_3addr_skipped());
		return CMD_RET_SUCCESS;
	}
	host_w("err usage");
	return CMD_RET_USAGE;
}

CMD_MAND(wsioh,
	 cmd_wsioh,
	 "WSIO root: the console's host interface (Canopy, adapter cli): off until "
	 "a host turns it on",
	 "wsioh on|off|stat|proto [<p>|0]|txres [0|1]|bcmc [0|1]|bcmcmcs [<mcs>]|bcbuf [0|1]");
