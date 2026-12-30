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
 * sample_smart_conn WSIO build: a relay's or leaf's link status reports
 * to the root - their payloads. When they go is the tree service's
 * (api_wsio_tree.h "the application's reports and commands"): when the root asks,
 * and in the periodic mode every MR_WSIO_REPORT_PERIOD_MS +/-
 * MR_WSIO_REPORT_JITTER_PCT. The position - the attach, a parent or hop
 * that moved, the poll mode's heartbeat after MR_WSIO_HEARTBEAT_MS without
 * a request (multi_role_wsio_app_i.h) - is the tree service's own report,
 * the root's table its end; nothing else goes by itself either - the boot
 * (count, NVS "sc_boots", one write per boot; reset cause; firmware) and the
 * test build's last FOTA result are LINKSTAT fields the host polls
 * (WSIO_LINKSTAT_ON_REQUEST; 0, as before: a LINKSTAT for those too, once
 * per boot in this node's slot of the report spread (report_spread_ms)
 * after the attach an EVENT REBOOT, the FOTA event). The answers to the
 * CTRL diagnostics stay events. The uplink's roam / reconnect
 * counters (multi_role_wsio_app_i.h) go with every report, with the
 * report's number. The payloads are built on the mr_wsio task (the tree
 * service's tick runs there). No echo of the root after an attach any more
 * (the auto echo, up to 15 tries 2 s apart): in a whole tree's power-loss
 * recovery its answers were the most of the root's downlink (624 of the
 * frames waiting for its empty TX pool) - the report's ACK says the root
 * took us; "smartconn ping" / "wsio ping" ask for one.
 */

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "semphr.h"
#if defined(SUPPORT_NVS_FLASH)
#include "nvs.h"
#endif

#include "link_status.pb.h"
#include "link_status_push_client.h"
#include "multi_role_wsio_app_i.h"
#include "multi_role_fwid.h"
#include "multi_role_fota.h"

/* the tree service's report of an attach waits for ours (its position rides
 * our envelope: one frame per attach); 0: both go (before W1) */
#define WSIO_REPORT_MERGE	1

/* a LINKSTAT on request only (the root's poll, the periodic mode): the
 * position is the tree's report; 0: on an attach, a change and the heartbeat
 * too */
#define WSIO_LINKSTAT_ON_REQUEST	1

/* NVS: this node's boot count (EVENT REBOOT; a clean boot keeps it) */
#define NVS_SC_BOOTS		MR_NVS_BOOTS

/* NVS (u32 each): the uplink counters' totals over the earlier boots; written
 * this long after a change and at most once per gap (flash wear) */
#define NVS_SC_ROAMS		"sc_roams"
#define NVS_SC_RECONN		"sc_recon"
#define MR_LINKCNT_NVS_DELAY_MS	60000
#define MR_LINKCNT_NVS_GAP_MS	60000

static struct {
	uint32_t boots;		/* NVS boot count, 0: not known */
	link_status_t last;	/* last snapshot (console) */
} s_rep;

/* rep_reboot()'s line printed */
static bool s_reboot_logged;

/* this boot's number: NVS "sc_boots" + 1, saved back; 0 without NVS. Once
 * per boot: a node's EVENT REBOOT, the root's CTRL seq base (multi_role_wsio_app.c). */
static uint32_t s_boots;	/* this boot's number, once counted */

uint32_t multi_role_boot_count(void)
{
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h = 0;
	uint32_t n = 0;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK) {
		if (h)
			nvs_close(h);
		return 0;
	}
	if (nvs_get_u32(h, NVS_SC_BOOTS, &n) != NVS_OK)
		n = 0;
	n++;
	if (nvs_set_u32(h, NVS_SC_BOOTS, n) != NVS_OK || nvs_commit(h) != NVS_OK)
		n = 0;
	nvs_close(h);
	s_boots = n;
	return n;
#else
	return 0;
#endif
}

uint32_t multi_role_boot_count_saved(void)
{
	uint32_t n = 0;
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h = 0;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) == NVS_OK &&
	    nvs_get_u32(h, NVS_SC_BOOTS, &n) != NVS_OK)
		n = 0;
	if (h)
		nvs_close(h);
#endif
	return n;
}

/* ---- uplink counters (multi_role_wsio_app_i.h) ------------------------------ */

static struct {
	volatile uint32_t roam, rc;	/* this boot (node task) */
	bool attached;			/* this boot's first attach is behind */
	bool roamed;			/* a ROAM: its PARENT event follows */
	uint32_t roam_nvs, rc_nvs;	/* the totals NVS held at boot */
	uint32_t roam_saved, rc_saved;	/* this boot's counts as written */
	bool dirty, wrote;
	uint32_t dirty_ms, write_ms;
	SemaphoreHandle_t lock;		/* the NVS write: mr_wsio task, a flush's caller */
	multi_role_link_loss_t loss;	/* this boot (node task) */
} s_lc;

void multi_role_link_cnt_event(nrc_wsio_tree_event_t ev, const nrc_wsio_tree_evt_info_t *info)
{
	switch (ev) {
	case NRC_WSIO_TREE_EVT_ROAM:
		s_lc.roam++;
		s_lc.roamed = true;
		break;
	case NRC_WSIO_TREE_EVT_PARENT:
		/* not an attach: the hop moved, or the parent did in place (a roam) */
		if (!info->attach && !s_lc.roamed)
			break;
		if (s_lc.attached)
			s_lc.rc++;
		s_lc.attached = true;
		s_lc.roamed = false;
		break;
	case NRC_WSIO_TREE_EVT_DETACHED:
		s_lc.loss.loss++;
		if (!info->reason)
			s_lc.loss.silent++;
		s_lc.loss.last_reason = info->reason;
		s_lc.loss.last_s = nrc_wsio_now_ms() / 1000;
		s_lc.loss.has_last = true;
		break;
	default:
		break;
	}
}

void multi_role_link_loss_get(multi_role_link_loss_t *l)
{
	*l = s_lc.loss;
}

void multi_role_link_cnt_get(multi_role_link_cnt_t *c)
{
	c->roam_b = s_lc.roam;
	c->rc_b = s_lc.rc;
	c->roam_t = s_lc.roam_nvs + c->roam_b;
	c->rc_t = s_lc.rc_nvs + c->rc_b;
}

#if defined(SUPPORT_NVS_FLASH)
/* under s_lc.lock */
static void lc_write(uint32_t now)
{
	uint32_t r = s_lc.roam, c = s_lc.rc;
	nvs_handle_t h = 0;
	bool ok = false;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) == NVS_OK)
		ok = nvs_set_u32(h, NVS_SC_ROAMS, s_lc.roam_nvs + r) == NVS_OK &&
		     nvs_set_u32(h, NVS_SC_RECONN, s_lc.rc_nvs + c) == NVS_OK &&
		     nvs_commit(h) == NVS_OK;
	if (h)
		nvs_close(h);
	/* a failure is tried again after the gap */
	s_lc.wrote = true;
	s_lc.write_ms = now;
	if (ok) {
		s_lc.roam_saved = r;
		s_lc.rc_saved = c;
		s_lc.dirty = false;
	}
}
#endif

/* mr_wsio task */
static void lc_tick(uint32_t now)
{
#if defined(SUPPORT_NVS_FLASH)
	if (!s_lc.lock || (s_lc.roam == s_lc.roam_saved && s_lc.rc == s_lc.rc_saved))
		return;
	if (!s_lc.dirty) {
		s_lc.dirty = true;
		s_lc.dirty_ms = now;
	}
	if (now - s_lc.dirty_ms < MR_LINKCNT_NVS_DELAY_MS ||
	    (s_lc.wrote && now - s_lc.write_ms < MR_LINKCNT_NVS_GAP_MS))
		return;
	xSemaphoreTake(s_lc.lock, portMAX_DELAY);
	if (s_lc.roam != s_lc.roam_saved || s_lc.rc != s_lc.rc_saved)
		lc_write(now);
	xSemaphoreGive(s_lc.lock);
#else
	(void)now;
#endif
}

void multi_role_link_cnt_flush(void)
{
#if defined(SUPPORT_NVS_FLASH)
	if (!s_lc.lock)
		return;
	xSemaphoreTake(s_lc.lock, portMAX_DELAY);
	if (s_lc.roam != s_lc.roam_saved || s_lc.rc != s_lc.rc_saved)
		lc_write(nrc_wsio_now_ms());
	xSemaphoreGive(s_lc.lock);
#endif
}

static void lc_init(void)
{
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h = 0;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) == NVS_OK) {
		if (nvs_get_u32(h, NVS_SC_ROAMS, &s_lc.roam_nvs) != NVS_OK)
			s_lc.roam_nvs = 0;
		if (nvs_get_u32(h, NVS_SC_RECONN, &s_lc.rc_nvs) != NVS_OK)
			s_lc.rc_nvs = 0;
	}
	if (h)
		nvs_close(h);
	s_lc.lock = xSemaphoreCreateMutex();
#endif
}

uint32_t multi_role_boots(void)
{
	return s_boots;
}

/* ---- the report spread (nrc_wsio_tree_cfg_t report_spread_ms) ------------- */

/* the spread and the slot are the tree service's (its event report goes
 * after the slot; this report, acked with its tag, spares it) */
uint32_t multi_role_report_period_ms(void)
{
	nrc_wsio_tree_cfg_t c;

	nrc_wsio_tree_cfg_get(&c);
	return (uint32_t)c.report_period_s * 1000u;
}

uint32_t multi_role_heartbeat_ms(void)
{
	nrc_wsio_tree_cfg_t c;

	nrc_wsio_tree_cfg_get(&c);
	return (uint32_t)c.heartbeat_s * 1000u;
}

static void spread_init(void)
{
	/* the tree's setting (nrc_wsio_tree_node_start() applied it) */
	uint16_t ms = nrc_wsio_tree_get_report_spread_ms();
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t nh = 0;
	uint16_t v;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &nh) == NVS_OK &&
	    nvs_get_u16(nh, MR_NVS_REPORT_SPREAD, &v) == NVS_OK && v <= MR_WSIO_REPORT_SPREAD_MAX_MS)
		ms = v;
	if (nh)
		nvs_close(nh);
#endif
	nrc_wsio_tree_set_report_spread_ms(ms);
}

uint32_t multi_role_report_slot_ms(void)
{
	return nrc_wsio_tree_report_slot_ms();
}

uint16_t multi_role_report_spread(void)
{
	return nrc_wsio_tree_get_report_spread_ms();
}

bool multi_role_report_spread_set(uint16_t ms)
{
	bool ok = false;

	nrc_wsio_tree_set_report_spread_ms(ms);
#if defined(SUPPORT_NVS_FLASH)
	{
		nvs_handle_t h = 0;

		if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) == NVS_OK)
			ok = nvs_set_u16(h, MR_NVS_REPORT_SPREAD, ms) == NVS_OK && nvs_commit(h) == NVS_OK;
		if (h)
			nvs_close(h);
	}
#else
	ok = true;	/* RAM only: nothing to save to */
#endif
	return ok;
}

/* ---- the report mode (multi_role_wsio_app.h MR_RMODE_*: the wire's) ------- */

/* the mode a node boots in (the build's, NVS MR_NVS_RMODE over it; CTRL
 * RCFG), and the heartbeat setting at the start (a periodic schedule sets
 * the tree service's to 0) */
static uint8_t s_rcfg_mode;
static uint16_t s_hb_s;

static uint8_t mode_to_tree(uint8_t mode)
{
	return mode == MR_RMODE_POLL ? NRC_WSIO_TREE_RMODE_POLL : NRC_WSIO_TREE_RMODE_PERIODIC;
}

/* the schedule of a mode (multi_role_wsio_app_i.h): the tree settings'
 * period, periodic with the fallback, poll with the heartbeat */
static void report_schedule(uint8_t mode)
{
	bool per = mode == MR_RMODE_PERIODIC;

	nrc_wsio_tree_set_report_period(MR_WSIO_REPORT_PERIOD_MS, MR_WSIO_REPORT_JITTER_PCT,
					per ? MR_WSIO_POLL_FALLBACK_MS : 0);
	nrc_wsio_tree_set_heartbeat(per ? 0 : s_hb_s);
	nrc_wsio_tree_set_report_mode(mode_to_tree(mode));
}

static uint8_t rcfg_boot_mode(void)
{
	uint8_t mode = WSIO_REPORT_PERIODIC ? MR_RMODE_PERIODIC : MR_RMODE_POLL;
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h = 0;
	uint8_t v;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) == NVS_OK &&
	    nvs_get_u8(h, MR_NVS_RMODE, &v) == NVS_OK && (v == MR_RMODE_PERIODIC || v == MR_RMODE_POLL))
		mode = v;
	if (h)
		nvs_close(h);
#endif
	return mode;
}

static bool rcfg_save_mode(uint8_t mode)
{
	bool ok = false;
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h = 0;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) == NVS_OK)
		ok = nvs_set_u8(h, MR_NVS_RMODE, mode) == NVS_OK && nvs_commit(h) == NVS_OK;
	if (h)
		nvs_close(h);
#else
	(void)mode;
#endif
	return ok;
}

uint8_t multi_role_report_rcfg(uint8_t mode, uint16_t period_s, uint8_t nbr, const char *by,
			       uint8_t *mode_out, uint16_t *period_out, uint8_t *nbr_out)
{
	uint16_t old_s = (uint16_t)(MR_WSIO_REPORT_PERIOD_MS / 1000);
	uint8_t old = multi_role_report_mode(), old_nbr = nrc_wsio_tree_nbr_n(),
		res = MR_RCFG_RES_OK;
	char v[8];

	if ((mode != MR_RCFG_QUERY && mode != MR_RMODE_PERIODIC && mode != MR_RMODE_POLL) ||
	    (period_s && (period_s < MR_RCFG_PERIOD_MIN_S || period_s > MR_RCFG_PERIOD_MAX_S)) ||
	    (nbr != MR_RCFG_NBR_KEEP && nbr > NRC_WSIO_TREE_NBR_MAX)) {
		res = MR_RCFG_RES_RANGE;
	} else if (mode != MR_RCFG_QUERY || period_s || nbr != MR_RCFG_NBR_KEEP) {
		if (period_s) {
			snprintf(v, sizeof(v), "%u", period_s);
			if (nrc_wsio_tree_cfg_write(NRC_WSIO_TREE_CFG_NODE, "report_period_s", v) !=
			    NRC_WSIO_TREE_CFG_OK)
				res = MR_RCFG_RES_NVS;
		}
		/* live: the next report and info answer */
		if (nbr != MR_RCFG_NBR_KEEP) {
			snprintf(v, sizeof(v), "%u", nbr);
			if (nrc_wsio_tree_cfg_write(NRC_WSIO_TREE_CFG_NODE, "nbr_n", v) != NRC_WSIO_TREE_CFG_OK)
				res = MR_RCFG_RES_NVS;
		}
		if (mode != MR_RCFG_QUERY) {
			s_rcfg_mode = mode;
			if (!rcfg_save_mode(mode))
				res = MR_RCFG_RES_NVS;
		}
		report_schedule(s_rcfg_mode);
	}
	*mode_out = multi_role_report_mode();
	*period_out = (uint16_t)(MR_WSIO_REPORT_PERIOD_MS / 1000);
	*nbr_out = nrc_wsio_tree_nbr_n();
	nrc_usr_print(TAG "report settings from %s: %s %u s nbr %u -> %s %u s nbr %u%s\n", by,
		      old == MR_RMODE_POLL ? "poll" : "periodic", old_s, old_nbr,
		      *mode_out == MR_RMODE_POLL ? "poll" : "periodic", *period_out, *nbr_out,
		      res == MR_RCFG_RES_RANGE ? " (refused: out of range)" :
		      res == MR_RCFG_RES_NVS ? " (not saved)" :
		      mode == MR_RCFG_QUERY && !period_s && nbr == MR_RCFG_NBR_KEEP ? " (asked)" :
		      " (saved)");
	return res;
}

uint8_t multi_role_report_mode(void)
{
	return nrc_wsio_tree_get_report_mode() == NRC_WSIO_TREE_RMODE_POLL ? MR_RMODE_POLL :
	       MR_RMODE_PERIODIC;
}

void multi_role_report_set_mode(uint8_t mode, const char *by)
{
	uint8_t old = multi_role_report_mode();

	nrc_wsio_tree_set_report_mode(mode_to_tree(mode));
	nrc_usr_print(TAG "report mode %s -> %s (ctrl from %s)%s\n",
		      old == MR_RMODE_POLL ? "poll" : "periodic",
		      mode == MR_RMODE_POLL ? "poll" : "periodic", by,
		      mode != MR_RMODE_POLL ? "" : s_rcfg_mode == MR_RMODE_PERIODIC ?
		      ", periodic again after 5 periods without a request" :
		      MR_WSIO_HEARTBEAT_MS ? ", a heartbeat after a quiet heartbeat period" : "");
}

void multi_role_report_polled(void)
{
	nrc_wsio_tree_report_polled();
}

void multi_role_report_kick(void)
{
	nrc_wsio_tree_report_request(0);
}

uint32_t multi_role_report_refill(uint32_t spread_ms)
{
	return nrc_wsio_tree_report_request(spread_ms ? spread_ms : 1);
}

/* where a report goes: the root as the tree service knows it, or the parent
 * when that is the root (hop 1) and the tree has not told us yet */
bool multi_role_report_dest(uint8_t da[6])
{
	return nrc_wsio_tree_report_dest(da);
}

/* wsio_node.h: a relay's first SoftAP start (node task) waits for the
 * first report of the uplink - the reboot event goes with it (on request:
 * the attach's turn in its slot, the reboot event; the tree's report places
 * the relay); why not, for
 * its log: no root to send to, or a send that failed (its retry waits). A
 * report held for its slot is not waited for. */
int wsio_node_app_report_state(void)
{
	switch (nrc_wsio_tree_report_first_state()) {
	case NRC_WSIO_TREE_FIRST_OUT:		return WSIO_NODE_REPORT_OUT;
	case NRC_WSIO_TREE_FIRST_SLOT:		return WSIO_NODE_REPORT_SLOT;
	case NRC_WSIO_TREE_FIRST_NO_DEST:	return WSIO_NODE_REPORT_NO_DEST;
	case NRC_WSIO_TREE_FIRST_SEND_ERR:	return WSIO_NODE_REPORT_SEND_ERR;
	default:				return WSIO_NODE_REPORT_PENDING;
	}
}

/* ---- the payloads (the tree service's payload callback, mr_wsio task) ----- */

/* a varint field of the ones the shared .proto does not declare
 * (multi_role_wsio_app.h): key and value as "optional uint32" encodes them */
static uint32_t pb_put_varint(uint8_t *b, uint32_t v)
{
	uint32_t n = 0;

	do {
		b[n] = (uint8_t)(v & 0x7f);
		v >>= 7;
		if (v)
			b[n] |= 0x80;
		n++;
	} while (v);
	return n;
}

static uint32_t pb_put_u32(uint8_t *b, uint32_t field, uint32_t v)
{
	uint32_t n = pb_put_varint(b, field << 3);

	return n + pb_put_varint(b + n, v);
}

static uint32_t sat16(uint32_t v)
{
	return v > 0xFFFF ? 0xFFFF : v;
}

/* test build: the last FOTA result of the canopy_fota task (kind 0: none) - the
 * LINKSTAT's field 14, and the event's slot (a newer one replaces one not
 * sent yet) without WSIO_LINKSTAT_ON_REQUEST */
static struct {
	uint8_t kind, pct, reason, st;
	uint16_t session;
} s_fev;

/* the report number and the uplink counters (fields 23..28, 2 B keys): at
 * most 30 B, the period (29) 4; the test build's fields (multi_role_wsio_app.h,
 * 14, 16..): at most 4 + 5 + 7 + 4 + 7 + 5 + 26 + 5 = 63 B. With the CTRL
 * field's 2, 1 + 368 + 2 + 97 = 468 B fits the root's RX copy. */
#define MR_LS_EXT_MAX		97
_Static_assert(1 + smartconn_LinkStatus_size + 2 + MR_LS_EXT_MAX <= MR_WSIO_RX_MAX,
	       "a full LINKSTAT must fit the root's RX copy");
_Static_assert(smartconn_LinkStatus_size + 2 + MR_LS_EXT_MAX <= NRC_WSIO_TREE_PAYLOAD_MAX,
	       "a full LINKSTAT must fit the tree service's payload");
/* a brief one (field 1-5: at most 8 + 8 + 11 + 6 + 20 B) with the neighbors
 * (field 30, 2 B key + 1 B length) */
#define MR_LS_BRIEF_MAX		53
_Static_assert(1 + MR_LS_BRIEF_MAX + 2 + MR_LS_EXT_MAX + 3 + NRC_WSIO_TREE_NBR_BLOCK_MAX <=
	       MR_WSIO_RX_MAX, "a periodic LINKSTAT must fit the root's RX copy");
_Static_assert((MR_LS_FIELD_NBR << 3 | 2) >= 0x80 && (MR_LS_FIELD_NBR << 3 | 2) < 0x4000,
	       "field 30's key is 2 B");

static uint32_t rep_put_ext(uint8_t *b)
{
	const char *fw = multi_role_fw_id();
	nrc_wsio_tree_report_stats_t rs;
	multi_role_link_cnt_t lc;
	uint32_t n = 0, len = (uint32_t)strlen(fw);
	uint8_t fst, fpct, fkind, freason;
	uint16_t fses;

	/* the number this report gets if its send succeeds */
	nrc_wsio_tree_get_report_stats(&rs);
	n += pb_put_u32(b + n, MR_LS_FIELD_SENT, rs.sent + 1);
	multi_role_link_cnt_get(&lc);
	n += pb_put_u32(b + n, MR_LS_FIELD_ROAM_B, sat16(lc.roam_b));
	n += pb_put_u32(b + n, MR_LS_FIELD_ROAM_T, sat16(lc.roam_t));
	n += pb_put_u32(b + n, MR_LS_FIELD_RC_B, sat16(lc.rc_b));
	n += pb_put_u32(b + n, MR_LS_FIELD_RC_T, sat16(lc.rc_t));
	n += pb_put_u32(b + n, MR_LS_FIELD_RMODE, multi_role_report_mode());
	n += pb_put_u32(b + n, MR_LS_FIELD_RPERIOD, MR_WSIO_REPORT_PERIOD_MS / 1000);
	/* the test build's (multi_role_wsio_app.h) */
	multi_role_fota_get(&fst, &fpct);
	n += pb_put_u32(b + n, MR_LS_FIELD_FOTA, (uint32_t)fst | (uint32_t)fpct << 8);
	taskENTER_CRITICAL();
	fkind = s_fev.kind;
	fses = s_fev.session;
	freason = s_fev.reason;
	taskEXIT_CRITICAL();
	/* 1 B key, at most 3 B: < 2^20 */
	if (fkind)
		n += pb_put_u32(b + n, MR_LS_FIELD_FOTA_RES, (uint32_t)fses |
				(uint32_t)(fkind == MR_EVENT_FOTA_FAILED) << 16 |
				(uint32_t)(freason & 0x7) << 17);
	n += pb_put_u32(b + n, MR_LS_FIELD_BOOTS, s_rep.boots);
	n += pb_put_u32(b + n, MR_LS_FIELD_RST, multi_role_reset_reason());
	n += pb_put_u32(b + n, MR_LS_FIELD_UPTIME, nrc_wsio_now_ms() / 1000);
	n += pb_put_u32(b + n, MR_LS_FIELD_BOARD, multi_role_board_no());
	n += pb_put_u32(b + n, MR_LS_FIELD_HEAP, (uint32_t)(xPortGetMinimumEverFreeHeapSize() / 1024));
	n += pb_put_varint(b + n, MR_LS_FIELD_FW << 3 | 2);	/* wire type 2, bytes */
	n += pb_put_varint(b + n, len);
	memcpy(b + n, fw, len);
	return n + len;
}

/* a LINKSTAT (periodic: brief), as the vendor's status server reads it */
static uint16_t rep_linkstat(uint8_t *buf, uint16_t max, bool full)
{
	link_status_t st;
	uint32_t n = 0;

	if (max < smartconn_LinkStatus_size + 2 + MR_LS_EXT_MAX || !link_status_get(&st))
		return 0;
	s_rep.last = st;
	if (link_status_payload_build(&st, full, buf, smartconn_LinkStatus_size, &n) != 0)
		return 0;
	/* the CTRL output's state: field MR_LS_FIELD_CTRL, varint (multi_role_wsio_app.h) */
	buf[n++] = (uint8_t)(MR_LS_FIELD_CTRL << 3);
	buf[n++] = multi_role_ctrl_state();
	n += rep_put_ext(buf + n);
	/* the periodic report: the neighbors, no scores (a full one has them in
	 * field 6); 2 B key, 1 B length */
	if (!full && n + 3 + NRC_WSIO_TREE_NBR_BLOCK_MAX <= max) {
		uint16_t l = nrc_wsio_tree_nbr_block(buf + n + 3, NRC_WSIO_TREE_NBR_BLOCK_MAX, st.mac,
						     nrc_wsio_tree_nbr_n(), false);

		if (l > 1) {
			pb_put_varint(buf + n, MR_LS_FIELD_NBR << 3 | 2);
			buf[n + 2] = (uint8_t)l;
			n += 3 + l;
		}
	}
	return (uint16_t)n;
}

/* EVENT REBOOT, once per boot (built again for every try of it: its line
 * once - the tree service logs each send) */
static uint16_t rep_reboot(uint8_t *b)
{
	const char *fw = multi_role_fw_id();
	size_t l = strlen(fw);
	uint8_t idl = (uint8_t)(l < MR_FWID_MAX - 1 ? l : MR_FWID_MAX - 1);

	b[0] = MR_EVENT_REBOOT;
	b[1] = (uint8_t)(s_rep.boots >> 24);
	b[2] = (uint8_t)(s_rep.boots >> 16);
	b[3] = (uint8_t)(s_rep.boots >> 8);
	b[4] = (uint8_t)s_rep.boots;
	b[5] = multi_role_reset_reason();	/* test build: the PMC boot reason bits */
	/* test build: the identity booted (the root attributes an applied FOTA) */
	b[MR_EVENT_LEN] = idl;
	memcpy(b + MR_EVENT_LEN + 1, fw, idl);
	if (!s_reboot_logged) {
		s_reboot_logged = true;
		nrc_usr_print(TAG "reboot event: boot %u, fw %s\n", (unsigned)s_rep.boots, fw);
	}
	return (uint16_t)(MR_EVENT_LEN + 1 + idl);
}

/* test build: the FOTA result of the canopy_fota task (s_fev above) */
void multi_role_report_fota_event(uint8_t kind, uint16_t session, uint8_t pct, uint8_t reason,
				  uint8_t st)
{
	taskENTER_CRITICAL();
	s_fev.kind = kind;
	s_fev.session = session;
	s_fev.pct = pct;
	s_fev.reason = reason;
	s_fev.st = st;
	taskEXIT_CRITICAL();
	/* no event (WSIO_LINKSTAT_ON_REQUEST): the host reads it in the
	 * LINKSTAT (field 14) */
	nrc_usr_print(TAG "fota result: %s session %u pct %u%s%s (in the LINKSTAT)\n",
		      kind == MR_EVENT_FOTA_COMPLETE ? "complete" : "failed", (unsigned)session, pct,
		      kind == MR_EVENT_FOTA_COMPLETE ? "" : " reason ",
		      kind == MR_EVENT_FOTA_COMPLETE ? "" : multi_role_fota_fail_name(reason));
	(void)st;
}

static uint16_t rep_fota_event(uint8_t *b)
{
	taskENTER_CRITICAL();
	b[0] = s_fev.kind;
	b[1] = (uint8_t)(s_fev.session >> 8);
	b[2] = (uint8_t)s_fev.session;
	b[3] = s_fev.pct;
	b[4] = s_fev.reason;
	b[5] = s_fev.st;
	taskEXIT_CRITICAL();
	nrc_usr_print(TAG "fota event: %s session %u pct %u%s%s\n",
		      b[0] == MR_EVENT_FOTA_COMPLETE ? "complete" : "failed",
		      (unsigned)(b[1] << 8 | b[2]), b[3], b[0] == MR_EVENT_FOTA_COMPLETE ? "" :
		      " reason ", b[0] == MR_EVENT_FOTA_COMPLETE ? "" : multi_role_fota_fail_name(b[4]));
	return MR_EVENT_LEN;
}

_Static_assert(MR_EVENT_LEN + 1 + MR_FWID_MAX <= NRC_WSIO_TREE_PAYLOAD_MAX, "REBOOT too long");

static uint16_t rep_payload(uint8_t *buf, uint16_t max, uint8_t reason)
{
	switch (reason) {
	case NRC_WSIO_TREE_PL_REBOOT:
		/* on request: none (the boot is the LINKSTAT's fields 17-19, 21) */
		return WSIO_LINKSTAT_ON_REQUEST ? 0 : rep_reboot(buf);
	case NRC_WSIO_TREE_PL_EVENT | MR_TEV_FOTA:
		return rep_fota_event(buf);
	case NRC_WSIO_TREE_PL_EVENT | MR_TEV_SCINFO:
	case NRC_WSIO_TREE_PL_EVENT | MR_TEV_SIG:
	case NRC_WSIO_TREE_PL_EVENT | MR_TEV_STAT:
		return multi_role_ctrl_diag_payload((uint8_t)(reason & ~NRC_WSIO_TREE_PL_EVENT), buf,
						    max);
	case NRC_WSIO_TREE_PL_EVENT | MR_TEV_NBR:
		return multi_role_ctrl_nbr_payload(buf, max);
	case NRC_WSIO_TREE_PL_EVENT | MR_TEV_CFG:
		return multi_role_ctrl_cfg_payload(buf, max);
	case NRC_WSIO_TREE_PL_PERIODIC:
		return rep_linkstat(buf, max, false);
	default:
		return reason < NRC_WSIO_TREE_PL_EVENT ? rep_linkstat(buf, max, true) : 0;
	}
}

void multi_role_report_init(const uint8_t mac[6])
{
	(void)mac;
	s_rep.boots = multi_role_boot_count();
	lc_init();
	spread_init();
	/* the schedule (multi_role_wsio_app_i.h): the build's mode (NVS over
	 * it), the tree settings' period and heartbeat, the fallback */
	s_hb_s = (uint16_t)(MR_WSIO_HEARTBEAT_MS / 1000);
	s_rcfg_mode = rcfg_boot_mode();
	report_schedule(s_rcfg_mode);
	nrc_wsio_tree_set_report_merge(!!WSIO_REPORT_MERGE);
	nrc_wsio_tree_set_report_on_request(!!WSIO_LINKSTAT_ON_REQUEST);
	nrc_wsio_tree_set_payload_cb(rep_payload);
}

void multi_role_report_tick(uint32_t now)
{
	lc_tick(now);
}

void multi_role_report_print(void)
{
	const link_status_t *st = &s_rep.last;
	nrc_wsio_tree_report_stats_t rs;
	multi_role_link_cnt_t lc;
	uint8_t root[6];
	char r[18], p[18];

	nrc_wsio_tree_get_report_stats(&rs);
	/* the link now (the last report's snapshot if it cannot be had) */
	(void)link_status_get(&s_rep.last);
	if (multi_role_report_dest(root))
		nrc_wsio_mac_str(root, r);
	else
		snprintf(r, sizeof(r), "unknown");
	nrc_usr_print(TAG "reporter: vif %d, root %s, reports %u (full %u brief %u), "
		      "error %u no-root %u; tx acked %u noack %u unconfirmed %u, delivery-fail %u\n",
		      multi_role_wsio_sta_vif, r, (unsigned)rs.sent, (unsigned)rs.full,
		      (unsigned)rs.brief, (unsigned)rs.err, (unsigned)rs.no_dest,
		      (unsigned)multi_role_wsio_stat.tx_acked, (unsigned)multi_role_wsio_stat.tx_noack,
		      (unsigned)multi_role_wsio_stat.tx_nostatus, (unsigned)multi_role_wsio_stat.dfail);
	nrc_usr_print(TAG "boot %u, reboot event %s; report spread %u ms, slot %u ms\n",
		      (unsigned)s_rep.boots, rs.reboot_sent ? "sent" : "pending",
		      (unsigned)multi_role_report_spread(), (unsigned)multi_role_report_slot_ms());
	multi_role_link_cnt_get(&lc);
	nrc_usr_print(TAG "uplink: roam %u (total %u), reconnect %u (total %u)%s\n",
		      (unsigned)lc.roam_b, (unsigned)lc.roam_t, (unsigned)lc.rc_b,
		      (unsigned)lc.rc_t, lc.roam_b != s_lc.roam_saved || lc.rc_b != s_lc.rc_saved ?
		      ", total not in NVS yet" : "");
	if (rs.mode == NRC_WSIO_TREE_RMODE_POLL && s_rcfg_mode == MR_RMODE_PERIODIC)
		nrc_usr_print(TAG "report mode poll: %u request(s), last %u s ago, periodic again "
			      "in %u s without one\n", (unsigned)rs.polled,
			      (unsigned)(rs.polled_ago_ms / 1000),
			      (unsigned)((MR_WSIO_POLL_FALLBACK_MS - rs.polled_ago_ms) / 1000));
	else if (rs.mode == NRC_WSIO_TREE_RMODE_POLL && MR_WSIO_HEARTBEAT_MS)
		nrc_usr_print(TAG "report mode poll: %u request(s), last %u s ago, heartbeat in "
			      "%d s without a request or report\n", (unsigned)rs.polled,
			      (unsigned)(rs.polled_ago_ms / 1000), (int)(rs.heartbeat_in_ms / 1000));
	else if (rs.mode == NRC_WSIO_TREE_RMODE_POLL)
		nrc_usr_print(TAG "report mode poll: %u request(s), last %u s ago, no heartbeat\n",
			      (unsigned)rs.polled, (unsigned)(rs.polled_ago_ms / 1000));
	else
		nrc_usr_print(TAG "report mode periodic, %u request(s) taken\n",
			      (unsigned)rs.polled);
	if (rs.sent_any && rs.mode == NRC_WSIO_TREE_RMODE_PERIODIC)
		nrc_usr_print(TAG "last report %u s ago, next in %d s\n",
			      (unsigned)(rs.last_ago_ms / 1000), (int)(rs.next_in_ms / 1000));
	else if (rs.sent_any)
		nrc_usr_print(TAG "last report %u s ago\n", (unsigned)(rs.last_ago_ms / 1000));
	if (st->connected == WIFI_STATE_CONNECTED) {
		if (st->parent_valid)
			nrc_wsio_mac_str(st->parent_mac, p);
		else
			snprintf(p, sizeof(p), "-");
		nrc_usr_print(TAG "link: connected, hop %d, parent %s, rssi %d, %d AP(s) heard\n",
			      st->hop, p, st->rssi, st->ap_count);
	} else {
		nrc_usr_print(TAG "link: not connected\n");
	}
}
