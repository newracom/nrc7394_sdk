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
 * sample_wsio_tree test build: the EPD status display (EPD BASE board,
 * 2.66" black/white/red, the vendor's epd_status_display.c pins and
 * lib/e_paper driver). The vendor's display code needs lwIP (netif, IP
 * address); this is its WSIO replacement, and also provides the vendor
 * main's update_home_mode_display() (sample_smart_conn.c, cold boot).
 *
 * Screens (296 x 152, landscape):
 *   boot    at once, before Wi-Fi starts (multi_role_config_init()): the
 *           board number, the role from NVS and BOOTING, firmware, SSID,
 *           the uplink MAC (its last 3 bytes large); also what a board whose
 *           role never came up shows
 *   header  the board number, large (multi_role_board_no()); the role; the
 *           link state (HOP n, large, when connected / SEARCHING / SERVING on
 *           the root); FOTA
 *   body    connected: firmware, SSID / uptime, own STA MAC, parent BSSID /
 *           RSSI, roams / reconnects (this boot / total) / boot count;
 *           searching: firmware, MAC, seconds since the
 *           loss, the last parent, boot count / uptime; root: firmware, SSID,
 *           MAC, stations / tree nodes, boot count / uptime
 *
 * Refresh policy (e-paper wear, a full refresh takes ~15 s): one task,
 * "mr_epd", never the MAC RX task. It draws the boot screen first; the
 * first screen of the role (as soon as the role runs, at the latest after
 * MR_EPD_ROLE_WAIT_MS) is skipped when it would show the boot screen
 * again. Then once a second it builds what it would
 * show; a change of the state (role, link, parent, hop, FOTA state, the find
 * mark, the board number) is drawn once it has held MR_EPD_SETTLE_MS and at
 * least MR_EPD_MIN_GAP_MS after the last refresh; anything else (RSSI by
 * MR_EPD_RSSI_STEP dB, FOTA percent by 10, counts, roams / reconnects,
 * seconds since the loss)
 * at most every MR_EPD_PERIOD_MS; uptime alone every MR_EPD_STALE_MS.
 */

#include "nrc_sdk.h"
#include "api_wsio.h"
#include "FreeRTOS.h"
#include "task.h"

#include "multi_role_wsio_app_i.h"
#include "multi_role_collector.h"
#include "multi_role_fwid.h"
#include "multi_role_fota.h"
#include "multi_role_config.h"	/* get_system_type(): the role before it runs */
#include "wifi_config.h"	/* STR_SSID (wifi_user_config.h) */

#if defined(SUPPORT_EPAPER)
#include "e_paper.h"
#include "build_ver.h"
#include "sample_smart_conn_version.h"
#endif

#if defined(SUPPORT_EPAPER)

/* EPD BASE (NRC7394): the vendor's pins (epd_status_display.c) */
#define EPD_BUSY_PIN		12
#define EPD_RST_PIN_NO		13
#define EPD_DC_PIN_NO		14
#define EPD_CS_PIN_NO		20
#define EPD_SCL_PIN		11
#define EPD_SDA_PIN		10
#define EPD_PWR_PIN		30

#define MR_EPD_TASK_STACK	768	/* words */
#define MR_EPD_TICK_MS		1000
#define MR_EPD_SETTLE_MS	5000
#define MR_EPD_MIN_GAP_MS	5000
#define MR_EPD_PERIOD_MS	60000
#define MR_EPD_STALE_MS		(10 * 60000)
#define MR_EPD_RSSI_STEP	3
#define MR_EPD_FIND_MS		(10 * 60000)
/* the root draws only with this much heap left besides the planes */
#define MR_EPD_ROOT_RESERVE	(24 * 1024)
/* the role is known shortly after boot; draw anyway after this */
#define MR_EPD_ROLE_WAIT_MS	30000
/* the boot screen waits this long at most for the vendor main's role read */
#define MR_EPD_BOOT_ROLE_MS	2000

#define W			296	/* landscape (rotate 270) */
#define H			152

/* what a screen shows (compared field by field) */
struct epd_view {
	int8_t role;		/* NRC_WSIO_ROLE_*, -1 not started (the boot screen) */
	int8_t sys_role;	/* not started: the role it starts in (system_role_t) */
	uint8_t conn;		/* 0 searching, 1 connected (root: 1) */
	uint8_t find;
	uint8_t fota_st, fota_pct;
	uint8_t parent[6];
	uint8_t mac[6];
	int8_t hop, rssi;
	uint16_t board;
	uint16_t sta, nodes_ok, nodes;
	uint32_t lost_s;	/* searching: seconds since the loss */
	char fota[14];		/* the header's FOTA line (multi_role_fota_epd()) */
	multi_role_link_cnt_t lc;	/* relay / leaf: roams, reconnects */
};

static struct {
	bool started;
	bool init_ok;
	volatile bool kick;
	volatile int8_t find_req;	/* -1 none, 0 off, 1 on (console / CTRL) */
	bool find;
	uint32_t find_ms;
	struct epd_view shown;		/* the last screen drawn */
	bool any;			/* ... there is one (of the role) */
	bool boot_shown;		/* shown is the boot screen */
	struct epd_view cand;		/* a changed state, waiting to settle */
	uint32_t cand_ms;
	uint32_t last_ms;		/* the last refresh ended */
	uint32_t refreshes, fails;
	/* the link, for the searching screen */
	bool was_conn;
	uint32_t lost_ms;
	uint8_t last_parent[6];
	bool has_last_parent;
} s_epd;

static struct EPD_IO_PINS s_pins;
/* The two planes (2 x 5,624 B) are heap, for the length of a refresh only:
 * the image has no RAM left for them statically (.buffer_pool takes what
 * .bss leaves), and the root's heap is scarce only with 200 stations - a
 * refresh that finds no memory is retried at the next tick. */
#define EPD_PLANE		(EPD_2IN66B_HEIGHT * EPD_2IN66B_WIDTH / 8)
static UBYTE *s_black, *s_red;

/* ---- drawing ----------------------------------------------------------- */

/* one character of font scaled by s (the board number) */
static void draw_char_scaled(UWORD x, UWORD y, char c, sFONT *f, int s, UWORD color)
{
	uint32_t bpr = f->Width / 8 + (f->Width % 8 ? 1 : 0);
	const unsigned char *p;
	UWORD row, col;
	int dx, dy;

	if (c < ' ' || c > '~')
		c = '?';
	p = &f->table[(uint32_t)(c - ' ') * f->Height * bpr];
	for (row = 0; row < f->Height; row++) {
		for (col = 0; col < f->Width; col++) {
			if (!(p[row * bpr + col / 8] & (0x80 >> (col % 8))))
				continue;
			for (dy = 0; dy < s; dy++)
				for (dx = 0; dx < s; dx++) {
					UWORD px = (UWORD)(x + col * s + dx), py = (UWORD)(y + row * s + dy);

					if (px < W && py < H)
						Paint_SetPixel(px, py, color);
				}
		}
	}
}

static void draw_big(UWORD x, UWORD y, const char *s, int scale, UWORD color)
{
	for (; *s; s++, x = (UWORD)(x + Font24.Width * scale))
		draw_char_scaled(x, y, *s, &Font24, scale, color);
}

static void txt(UWORD x, UWORD y, const char *s, bool red)
{
	Paint_SelectImage(red ? s_red : s_black);
	Paint_DrawString_EN(x, y, s, &Font16, BLACK, WHITE);
}

/* one Font16 row from x=4: l, and r flush right when both fit (more than
 * EPD_COLS characters would wrap onto the next row) */
#define EPD_COLS		26
static void row(UWORD y, const char *l, const char *r)
{
	char b[EPD_COLS + 1];
	size_t nl = strlen(l), nr = r ? strlen(r) : 0;

	if (nr && nl + 1 + nr <= EPD_COLS)
		snprintf(b, sizeof(b), "%s%*s", l, (int)(EPD_COLS - nl), r);
	else
		snprintf(b, sizeof(b), "%s", l);
	txt(4, y, b, false);
}

static void fmt_mac(char *o, size_t n, const uint8_t *m)
{
	snprintf(o, n, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static void fmt_dur(char *o, size_t n, uint32_t s)
{
	if (s >= 86400)
		snprintf(o, n, "%ud%02uh", (unsigned)(s / 86400), (unsigned)(s % 86400 / 3600));
	else if (s >= 3600)
		snprintf(o, n, "%uh%02um", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
	else
		snprintf(o, n, "%um%02us", (unsigned)(s / 60), (unsigned)(s % 60));
}

static const char *role_name(int role)
{
	switch (role) {
	case WSIO_ROLE_SOFTAP:  return "ROOT";
	case WSIO_ROLE_RELAY:   return "RELAY";
	case WSIO_ROLE_STATION: return "STATION";
	default:                    return "BOOT";
	}
}

/* the role a board starts in, for the boot screen */
static const char *sys_role_name(int r)
{
	switch (r) {
	case ROLE_SOFTAP:  return "ROOT";
	case ROLE_RELAY:   return "RELAY";
	case ROLE_STATION: return "STATION";
	default:           return "BOOT";
	}
}

/* the boot screen: what identifies the board before its role runs */
static void paint_boot(const struct epd_view *v)
{
	char b[40], m[18];

	if (v->board)
		snprintf(b, sizeof(b), "%u", v->board);
	else
		snprintf(b, sizeof(b), "--");
	Paint_SelectImage(v->find ? s_red : s_black);
	draw_big(4, 4, b, strlen(b) > 4 ? 1 : 2, BLACK);
	txt(150, 4, sys_role_name(v->sys_role), v->find);
	txt(150, 22, "BOOTING", true);
	txt(150, 40, v->fota, false);
	Paint_SelectImage(s_black);
	Paint_DrawLine(0, 58, W - 1, 58, BLACK, DOT_PIXEL_1X1, LINE_STYLE_SOLID);
	snprintf(b, sizeof(b), "FW %s", multi_role_fw_id());
	txt(4, 62, b, false);
	txt(4, 80, "SSID " STR_SSID, false);
	fmt_mac(m, sizeof(m), v->mac);
	snprintf(b, sizeof(b), "ME %s", m);
	txt(4, 98, b, false);
	/* the MAC's last 3 bytes, large: what a label on the board shows */
	snprintf(b, sizeof(b), "%02X%02X%02X", v->mac[3], v->mac[4], v->mac[5]);
	Paint_SelectImage(s_black);
	draw_big(4, 116, b, 1, BLACK);
}

static void paint(const struct epd_view *v)
{
	char b[40], d[16];
	uint32_t up = nrc_wsio_now_ms() / 1000;

	Paint_SelectImage(s_red);
	Paint_Clear(WHITE);
	Paint_SelectImage(s_black);
	Paint_Clear(WHITE);
	if (v->role < 0) {
		paint_boot(v);
		return;
	}

	/* header: the board number, large */
	if (v->board)
		snprintf(b, sizeof(b), "%u", v->board);
	else
		snprintf(b, sizeof(b), "--");
	Paint_SelectImage(v->find ? s_red : s_black);
	draw_big(4, 4, b, strlen(b) > 4 ? 1 : 2, BLACK);	/* 5 digits: 1x, clear of x=150 */

	/* header, right: role, link, FOTA; a connected relay / leaf shows its
	 * hop instead of CONNECTED, large (Font24, 17 x 24: 3-18, 19-42, 42-57) */
	snprintf(b, sizeof(b), "%s%s", role_name(v->role), v->find ? " FIND" : "");
	if (v->role != WSIO_ROLE_SOFTAP && v->conn) {
		txt(150, 3, b, v->find);
		if (v->hop >= 0)
			snprintf(b, sizeof(b), "HOP %d", v->hop);
		else
			snprintf(b, sizeof(b), "HOP ?");
		Paint_SelectImage(s_black);
		draw_big(150, 19, b, 1, BLACK);
		txt(150, 42, v->fota, false);
	} else {
		txt(150, 4, b, v->find);
		if (v->role == WSIO_ROLE_SOFTAP)
			txt(150, 22, "SERVING", false);
		else
			txt(150, 22, "SEARCHING", true);
		txt(150, 40, v->fota, false);
	}
	Paint_SelectImage(s_black);
	Paint_DrawLine(0, 58, W - 1, 58, BLACK, DOT_PIXEL_1X1, LINE_STYLE_SOLID);
	if (v->find) {
		Paint_SelectImage(s_red);
		Paint_DrawRectangle(0, 0, W - 1, H - 1, BLACK, DOT_PIXEL_3X3, DRAW_FILL_EMPTY);
	}

	/* body */
	snprintf(b, sizeof(b), "FW %s", multi_role_fw_id());
	txt(4, 62, b, false);
	fmt_dur(d, sizeof(d), up);
	if (v->role == WSIO_ROLE_SOFTAP) {
		char m[18];

		txt(4, 80, "SSID " STR_SSID, false);
		fmt_mac(m, sizeof(m), v->mac);
		snprintf(b, sizeof(b), "ME %s", m);
		txt(4, 98, b, false);
		snprintf(b, sizeof(b), "sta %u nodes %u/%u", v->sta, v->nodes_ok, v->nodes);
		txt(4, 116, b, false);
	} else if (v->conn) {
		/* the hop is the header's; the parent's RSSI follows it, the
		 * uptime the SSID, the boot count the counters */
		char m[18], r[24];

		snprintf(r, sizeof(r), "up %s", d);
		row(80, "SSID " STR_SSID, r);
		fmt_mac(m, sizeof(m), v->mac);
		snprintf(b, sizeof(b), "ME %s", m);
		row(98, b, NULL);
		fmt_mac(m, sizeof(m), v->parent);
		snprintf(b, sizeof(b), "UP %s", m);
		snprintf(r, sizeof(r), "%ddBm", v->rssi);
		if (strlen(b) + 1 + strlen(r) > EPD_COLS)
			snprintf(r, sizeof(r), "%d", v->rssi);
		row(116, b, r);
		snprintf(b, sizeof(b), "roam %u/%u  rc %u/%u", (unsigned)v->lc.roam_b,
			 (unsigned)v->lc.roam_t, (unsigned)v->lc.rc_b, (unsigned)v->lc.rc_t);
		snprintf(r, sizeof(r), "b%u", (unsigned)multi_role_boots());
		row(134, b, r);
		return;
	} else {
		char m[18];

		fmt_mac(m, sizeof(m), v->mac);
		snprintf(b, sizeof(b), "ME %s", m);
		txt(4, 80, b, false);
		snprintf(b, sizeof(b), "searching... %u s", (unsigned)v->lost_s);
		txt(4, 98, b, true);
		if (s_epd.has_last_parent) {
			fmt_mac(m, sizeof(m), s_epd.last_parent);
			snprintf(b, sizeof(b), "last %s", m);
		} else {
			snprintf(b, sizeof(b), "last -");
		}
		txt(4, 116, b, false);
	}
	snprintf(b, sizeof(b), "boot %u  up %s", (unsigned)multi_role_boots(), d);
	txt(4, 134, b, false);
}

/* the panel: power and wake it, send both planes, sleep and power it down */
static int epd_show(const struct epd_view *v)
{
	int rc = 0;

	/* the root keeps a reserve: the planes are not worth its 200-station
	 * heap (a refresh holds them ~15 s) */
	if ((v->role == WSIO_ROLE_SOFTAP || (v->role < 0 && v->sys_role == ROLE_SOFTAP)) &&
	    xPortGetFreeHeapSize() < 2 * EPD_PLANE + MR_EPD_ROOT_RESERVE)
		return -2;
	s_black = pvPortMalloc(EPD_PLANE);
	s_red = pvPortMalloc(EPD_PLANE);
	if (!s_black || !s_red) {
		rc = -2;
		goto out;
	}
	Paint_NewImage(s_red, EPD_2IN66B_WIDTH, EPD_2IN66B_HEIGHT, 270, WHITE);
	Paint_NewImage(s_black, EPD_2IN66B_WIDTH, EPD_2IN66B_HEIGHT, 270, WHITE);
	if (NRC_EPD_IO_Enable(&s_pins) != 0) {
		rc = -1;
		goto out;
	}
	(void)EPD_2IN66B_BusyTimedOut();
	if (!s_epd.init_ok) {
		int ir = EPD_2IN66B_Init();

		if (EPD_2IN66B_BusyTimedOut())
			ir = -3;
		if (ir != 0) {
			NRC_EPD_IO_Disable();
			rc = ir == -3 ? -3 : -1;
			goto out;
		}
		s_epd.init_ok = true;
	} else {
		EPD_2IN66B_Wakeup();
	}
	paint(v);
	EPD_2IN66B_Display(s_black, s_red);
	/* BUSY never dropped (every board takes this path at boot now): the
	 * refresh is given up, the next one starts with an Init */
	if (EPD_2IN66B_BusyTimedOut()) {
		s_epd.init_ok = false;
		rc = -3;
	}
	EPD_2IN66B_Sleep();
	DEV_Delay_ms(1000);
	NRC_EPD_IO_Disable();
out:
	if (s_black)
		vPortFree(s_black);
	if (s_red)
		vPortFree(s_red);
	s_black = s_red = NULL;
	return rc;
}

/* ---- what to show ------------------------------------------------------- */

static void view_build(struct epd_view *v, uint32_t now)
{
	memset(v, 0, sizeof(*v));
	v->role = (int8_t)multi_role_wsio_role;
	v->board = multi_role_board_no();
	v->find = s_epd.find;
	v->fota_st = multi_role_fota_epd(v->fota, sizeof(v->fota), &v->fota_pct);
	if (v->role < 0) {
		/* the boot screen: the MAC its uplink (the root: its SoftAP) will
		 * use; before Wi-Fi starts the driver's interface may not be up,
		 * the LMAC's address is */
		int vif = get_system_type() == ROLE_RELAY ? WSIO_ROLE_RELAY_STA_VIF :
			  WSIO_ROLE_LEAF_STA_VIF;
		char s[18];

		v->sys_role = (int8_t)get_system_type();
		if (nrc_wsio_get_mac(vif, v->mac) != NRC_SUCCESS &&
		    (nrc_wifi_get_mac_address(vif, s) != WIFI_SUCCESS ||
		     !nrc_wsio_mac_parse(s, v->mac)))
			memset(v->mac, 0, sizeof(v->mac));
		return;
	}
	if (v->role == WSIO_ROLE_SOFTAP) {
		uint16_t cnt[3];

		v->conn = 1;
		(void)nrc_wsio_get_mac(WSIO_ROLE_ROOT_AP_VIF, v->mac);
		v->sta = (uint16_t)nrc_wifi_softap_get_sta_num(WSIO_ROLE_ROOT_AP_VIF);
		/* counted under the table's lock, no copy (root heap) */
		multi_role_col_counts(cnt);
		v->nodes_ok = cnt[MR_NODE_OK];
		v->nodes = (uint16_t)(cnt[MR_NODE_OK] + cnt[MR_NODE_STALE] + cnt[MR_NODE_LEFT]);
		return;
	}
	if (v->role >= 0) {
		link_status_t st;

		multi_role_link_cnt_get(&v->lc);
		if (link_status_get(&st)) {
			memcpy(v->mac, st.mac, 6);
			v->conn = st.connected == WIFI_STATE_CONNECTED;
			if (v->conn) {
				if (st.parent_valid)
					memcpy(v->parent, st.parent_mac, 6);
				v->hop = (int8_t)st.hop;
				v->rssi = (int8_t)st.rssi;
			}
		}
	}
	/* the loss: when and from which parent */
	if (v->conn) {
		s_epd.was_conn = true;
		memcpy(s_epd.last_parent, v->parent, 6);
		s_epd.has_last_parent = true;
	} else {
		if (s_epd.was_conn || !s_epd.lost_ms) {
			s_epd.was_conn = false;
			s_epd.lost_ms = now;
		}
		v->lost_s = (now - s_epd.lost_ms) / 1000;
	}
}

/* the state: a change of it is drawn once settled */
static bool state_differs(const struct epd_view *a, const struct epd_view *b)
{
	return a->role != b->role || a->sys_role != b->sys_role || a->conn != b->conn ||
	       a->find != b->find ||
	       a->fota_st != b->fota_st || a->hop != b->hop || a->board != b->board ||
	       memcmp(a->parent, b->parent, 6) != 0 || memcmp(a->mac, b->mac, 6) != 0;
}

/* what is only refreshed periodically */
static bool detail_differs(const struct epd_view *a, const struct epd_view *b)
{
	int dr = a->rssi - b->rssi, dp = a->fota_pct - b->fota_pct;

	return dr >= MR_EPD_RSSI_STEP || dr <= -MR_EPD_RSSI_STEP || dp >= 10 || dp <= -10 ||
	       a->sta != b->sta || a->nodes != b->nodes || a->nodes_ok != b->nodes_ok ||
	       a->lost_s != b->lost_s || memcmp(&a->lc, &b->lc, sizeof(a->lc)) != 0;
}

static void epd_refresh(const struct epd_view *v, const char *why)
{
	uint32_t t0 = nrc_wsio_now_ms();
	int rc = epd_show(v);

	s_epd.last_ms = nrc_wsio_now_ms();
	if (!rc) {
		s_epd.shown = *v;
		s_epd.any = true;
		s_epd.refreshes++;
	} else {
		s_epd.fails++;
	}
	nrc_usr_print(TAG "epd %s (%s, %u ms)\n", !rc ? "refreshed" :
		      rc == -2 ? "refresh: no memory" :
		      rc == -3 ? "refresh abandoned: panel BUSY > 30 s" : "refresh failed", why,
		      (unsigned)(s_epd.last_ms - t0));
}

static void epd_task(void *arg)
{
	struct epd_view v;
	uint32_t now, start = nrc_wsio_now_ms();

	(void)arg;
	/* the boot screen at once (a refresh, ~15 s): the vendor main reads the
	 * role right after it started this task */
	while (get_system_type() == ROLE_UNDEFINED &&
	       nrc_wsio_now_ms() - start < MR_EPD_BOOT_ROLE_MS)
		vTaskDelay(pdMS_TO_TICKS(100));
	if (multi_role_wsio_role < 0) {
		view_build(&v, nrc_wsio_now_ms());
		epd_refresh(&v, "boot");
		/* the role's first screen comes as before ("first") */
		s_epd.boot_shown = s_epd.any;
		s_epd.any = false;
	}
	for (;;) {
		vTaskDelay(pdMS_TO_TICKS(MR_EPD_TICK_MS));
		now = nrc_wsio_now_ms();
		if (multi_role_wsio_role < 0 && now - start < MR_EPD_ROLE_WAIT_MS)
			continue;
		if (s_epd.find_req >= 0) {
			s_epd.find = s_epd.find_req != 0;
			s_epd.find_ms = now;
			s_epd.find_req = -1;
		}
		if (s_epd.find && now - s_epd.find_ms >= MR_EPD_FIND_MS)
			s_epd.find = false;
		view_build(&v, now);
		if (s_epd.fails && now - s_epd.last_ms < MR_EPD_MIN_GAP_MS)
			continue;
		if (!s_epd.any) {
			/* still the boot screen (no role after the wait): kept */
			if (s_epd.boot_shown && !state_differs(&v, &s_epd.shown)) {
				s_epd.any = true;
				continue;
			}
			if (s_epd.boot_shown && now - s_epd.last_ms < MR_EPD_MIN_GAP_MS)
				continue;
			epd_refresh(&v, "first");
			continue;
		}
		if (now - s_epd.last_ms < MR_EPD_MIN_GAP_MS)
			continue;
		if (state_differs(&v, &s_epd.shown)) {
			/* settle: the same changed state for MR_EPD_SETTLE_MS */
			if (state_differs(&v, &s_epd.cand)) {
				s_epd.cand = v;
				s_epd.cand_ms = now;
			}
			if (now - s_epd.cand_ms >= MR_EPD_SETTLE_MS || s_epd.kick) {
				s_epd.kick = false;
				epd_refresh(&v, "state");
			}
			continue;
		}
		s_epd.cand = s_epd.shown;
		s_epd.kick = false;	/* nothing to hurry: no settle to skip later */
		if (now - s_epd.last_ms >= MR_EPD_PERIOD_MS && detail_differs(&v, &s_epd.shown)) {
			epd_refresh(&v, "period");
			continue;
		}
		if (now - s_epd.last_ms >= MR_EPD_STALE_MS)
			epd_refresh(&v, "uptime");
	}
}

void multi_role_epd_start(void)
{
	if (s_epd.started)
		return;
	s_epd.find_req = -1;
	s_pins.BUSY = EPD_BUSY_PIN;
	s_pins.RST = EPD_RST_PIN_NO;
	s_pins.DC = EPD_DC_PIN_NO;
	s_pins.CS = EPD_CS_PIN_NO;
	s_pins.SCL = EPD_SCL_PIN;
	s_pins.SDA = EPD_SDA_PIN;
	s_pins.PWR = EPD_PWR_PIN;
	if (xTaskCreate(epd_task, "mr_epd", MR_EPD_TASK_STACK, NULL, tskIDLE_PRIORITY + 1,
			NULL) != pdPASS) {
		nrc_usr_print(TAG "epd: cannot create the task\n");
		return;
	}
	s_epd.started = true;
}

void multi_role_epd_kick(void)
{
	s_epd.kick = true;
}

void multi_role_epd_find(bool on)
{
	s_epd.find_req = on ? 1 : 0;
	s_epd.kick = true;
}

void multi_role_epd_print(void)
{
	uint32_t now = nrc_wsio_now_ms();

	nrc_usr_print(TAG "epd: %s, board %u (nvs epd_no %u), refreshes %u failed %u, "
		      "last %u s ago%s\n", s_epd.started ? "running" : "not started",
		      multi_role_board_no(), multi_role_epd_no(), (unsigned)s_epd.refreshes,
		      (unsigned)s_epd.fails,
		      s_epd.any ? (unsigned)((now - s_epd.last_ms) / 1000) : 0,
		      s_epd.find ? ", find mark on" : "");
}

#else /* !SUPPORT_EPAPER */

void multi_role_epd_start(void)
{
}

void multi_role_epd_kick(void)
{
}

void multi_role_epd_find(bool on)
{
	(void)on;
}

void multi_role_epd_print(void)
{
	nrc_usr_print(TAG "epd: not in this build (CONFIG_EPAPER = n)\n");
}

#endif /* SUPPORT_EPAPER */

#if defined(SUPPORT_EPAPER)
/*
 * The vendor main's hook (sample_smart_conn.c, handle_wakeup_reason(), cold
 * boot only): the vendor draws its boot screen here. This build starts the
 * display (its boot screen first) from multi_role_config_init() instead,
 * after the clean boot check - which may reboot the board, and a reset in
 * the middle of a refresh leaves the panel half drawn - on every boot, still
 * before Wi-Fi starts; the role start calls multi_role_epd_start() again (a
 * no-op). Every role: the root's refresh holds back on a low heap
 * (epd_show()).
 */
#include "epd_status_display.h"
void update_home_mode_display(nvs_handle_t nvs_handle)
{
	(void)nvs_handle;
}
#endif
