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
 * sample_smart_conn WSIO build: CTRL (type 0x05, port 5002, multi_role_wsio_app.h).
 *
 * Node (relay / leaf): one on/off output. A SET drives it and is answered
 * with an ACK; a GET is answered with the state; a GET with REPORT asks for
 * a full LINKSTAT (the root's "report now" after its fast connect restore,
 * broadcast: no ACK, the report goes after a random delay so the tree does
 * not answer at once). The output is MR_WSIO_CTRL_GPIO (multi_role_wsio_app_i.h), set up at
 * the first SET only, so a board never commanded keeps the pin as it was
 * (SWD on the EVK); the state starts off at every boot and is not saved.
 *
 * Test build, field diagnostics (SCINFO / SIGMIN / STAT, multi_role_wsio_app.h):
 * the node ACKs at once (unless NOACK), acts (SIGMIN: sig_min now and in
 * NVS) and sends its EVENT after the request's jitter, a delay picked from
 * its MAC; one request of each kind pending. The EVENT is built when it goes
 * (the values then, not at the request) and is tried MR_DIAG_TRIES times.
 *
 * Root: the commands behind "smartconn ctrl <mac|all> on|off|get", run by
 * the tree service's job (nrc_wsio_tree_ctrl_job(): one at a time, unicast
 * one by one NRC_WSIO_TREE_CTRL_GAP_MS apart, retries, "delivery fail" /
 * "no ack"). Results and the summary are status collector events
 * (multi_role_collector.c), printed by its sink.
 *
 * What is the tree service's (api_wsio_tree.h, "the application's reports and
 * commands"): a request's copies (taken once, the ACK sent again), the ACK's
 * header ([ACK][seq], the bytes after it are this file's), a node's EVENT
 * when it is due (built by the payload callback, multi_role_report.c), the
 * root's job. The wire is the same as before.
 *
 * Threads: the handlers on the mr_wsio task (nrc_wsio_tree_ctrl_input(),
 * the tree service's tick), multi_role_ctrl_start() on the console's.
 */

#include "nrc_sdk.h"
#include "api_canopy.h"
#include "FreeRTOS.h"

#if defined(SMART_CONNECTION_ENABLE)
#include "api_smart_conn.h"
#endif

#include "multi_role_wsio_app_i.h"
#include "multi_role_collector.h"
#include "multi_role_fwid.h"
#include "multi_role_fota.h"
#include "wsio_node.h"		/* wsio_node_mcs_keep() */

/* ---- node: the output ----------------------------------------------------- */

/* a copy of a request (the broadcast re-sent on every path, the root's
 * repeat, a job's next try) never reaches the handlers: the tree service
 * takes each (sender, op, seq) once and sends its ACK again */
static struct {
	bool pin_ready;
	uint8_t state;		/* 0 off, 1 on */
} s_out;

uint8_t multi_role_ctrl_state(void)
{
	return s_out.state;
}

static void out_apply(uint8_t on)
{
#if MR_WSIO_CTRL_GPIO >= 0
	if (!s_out.pin_ready) {
		NRC_GPIO_CONFIG c;

		c.gpio_pin = (NRC_GPIO_PIN)MR_WSIO_CTRL_GPIO;
		c.gpio_dir = GPIO_OUTPUT;
		c.gpio_mode = GPIO_FLOATING;
		c.gpio_alt = GPIO_FUNC;
		if (nrc_gpio_config(&c) == NRC_SUCCESS) {
			s_out.pin_ready = true;
			nrc_usr_print(TAG "ctrl output on GPIO %d\n", MR_WSIO_CTRL_GPIO);
		}
	}
	if (s_out.pin_ready)
		nrc_gpio_outputb(MR_WSIO_CTRL_GPIO, on ? 1 : 0);
#endif
	s_out.state = on ? 1 : 0;
}

/* the ACK (the tree service sends it: [ACK][seq] and these bytes): the
 * output's state */
static bool node_ack(uint8_t *ack, uint16_t *ack_len)
{
	ack[0] = s_out.state;
	*ack_len = 1;
	return true;
}

/* spread: a report request's (0: none given); set_flags: SET's optional
 * byte 4 (0: none); true: the ACK in ack */
static bool node_rx(const uint8_t *sa, uint8_t op, uint16_t seq, uint8_t arg,
		    uint32_t spread, uint8_t set_flags, uint8_t *ack, uint16_t *ack_len)
{
	char m[18];

	nrc_wsio_mac_str(sa, m);
	switch (op) {
	case MR_CTRL_OP_SET:
		/* NOACK: the broadcast form (a tree switched at once) */
		out_apply(arg ? 1 : 0);
		nrc_usr_print(TAG "ctrl %s from %s seq %u%s\n", s_out.state ? "on" : "off", m, seq,
			      (set_flags & MR_CTRL_F_NOACK) ? " (no ack)" : "");
		return (set_flags & MR_CTRL_F_NOACK) ? false : node_ack(ack, ack_len);
	case MR_CTRL_OP_FIND:
		/* test build: mark this board on its EPD (and in the log) */
		nrc_usr_print(TAG "ctrl find %s from %s seq %u%s\n", arg ? "on" : "off", m, seq,
			      arg ? "  <<<<<<<<<< FIND ME >>>>>>>>>>" : "");
		multi_role_epd_find(arg != 0);
		return node_ack(ack, ack_len);
#if defined(INCLUDE_CANOPY)
	case MR_CTRL_OP_REBOOT:
	case MR_CTRL_OP_CLEAN:
		/* test build (the Canopy module's): the ACK leaves first; a short
		 * random delay keeps a tree told "all" from rebooting in the same
		 * second */
		nrc_usr_print(TAG "ctrl %s from %s seq %u\n", op == MR_CTRL_OP_REBOOT ? "reboot" :
			      (arg & MR_CTRL_CLEAN_F_NOREBOOT) ? "clean noreboot" : "clean", m, seq);
		if (op == MR_CTRL_OP_REBOOT)
			multi_role_reboot_later("ctrl reboot",
						1000 + (nrc_wsio_now_ms() ^ sa[5]) % 2000);
		else if (arg & MR_CTRL_CLEAN_F_NOREBOOT)
			/* the ACK out first: the erase stalls the flash */
			multi_role_clean_only("ctrl clean noreboot",
					      1000 + (nrc_wsio_now_ms() ^ sa[5]) % 2000);
		else
			multi_role_clean_and_reboot("ctrl clean",
						    1000 + (nrc_wsio_now_ms() ^ sa[5]) % 2000);
		return node_ack(ack, ack_len);
#endif
	case MR_CTRL_OP_GET:
		if (arg & MR_CTRL_F_REPORT)
			multi_role_report_polled();
		if ((arg & MR_CTRL_F_REPORT) && (arg & MR_CTRL_F_NOW)) {
			/* the root's (host's) unicast poll: the report now (the
			 * tree service's tick runs right after this frame on this
			 * task) */
			multi_role_report_kick();
		} else if (arg & MR_CTRL_F_REPORT) {
			if (arg & MR_CTRL_F_NOACK) {
				uint32_t d;

				/* the broadcast request: once (its copies stay in
				 * the tree service), after a random delay */
				if (!spread)
					spread = MR_WSIO_REFILL_SPREAD_MS;
				else if (spread > MR_WSIO_REFILL_SPREAD_MAX_MS)
					spread = MR_WSIO_REFILL_SPREAD_MAX_MS;
				d = multi_role_report_refill(spread);
				nrc_usr_print(TAG "report requested by %s seq %u, in %u ms\n", m, seq,
					      (unsigned)d);
			} else {
				multi_role_report_kick();
			}
		}
		if (arg & MR_CTRL_F_NOACK)
			return false;
		nrc_usr_print(TAG "ctrl get from %s seq %u: %s\n", m, seq, s_out.state ? "on" : "off");
		return node_ack(ack, ack_len);
	default:
		multi_role_wsio_stat.rx_unknown++;
		return false;
	}
}

/* RMODE (multi_role_wsio_app.h); flags byte 4 (0: a 4-byte one) */
static bool node_rmode(const uint8_t *sa, uint8_t mode, uint8_t flags, uint8_t *ack,
		       uint16_t *ack_len)
{
	char m[18];

	if (mode != MR_RMODE_PERIODIC && mode != MR_RMODE_POLL) {
		multi_role_wsio_stat.rx_unknown++;
		return false;
	}
	nrc_wsio_mac_str(sa, m);
	multi_role_report_set_mode(mode, m);
	return (flags & MR_CTRL_F_NOACK) ? false : node_ack(ack, ack_len);
}

/* RCFG (multi_role_wsio_app.h): the report settings, then the ACK with what
 * is in force */
static bool node_rcfg(const uint8_t *sa, const uint8_t *body, uint16_t len, uint8_t *ack,
		      uint16_t *ack_len)
{
	uint8_t flags = len > 4 ? body[4] : 0, nbr = len > 7 ? body[7] : MR_RCFG_NBR_KEEP, mode, res;
	uint16_t period = len > 6 ? (uint16_t)(body[5] << 8 | body[6]) : 0;
	char m[18];

	_Static_assert(MR_CTRL_RCFG_ACK_LEN - 3 <= NRC_WSIO_TREE_CTRL_ACK_MAX, "rcfg ack");
	nrc_wsio_mac_str(sa, m);
	res = multi_role_report_rcfg(body[3], period, nbr, m, &mode, &period, &nbr);
	if (flags & MR_CTRL_F_NOACK)
		return false;
	/* [ACK][seq] (the tree service's), state, op, result, mode, period,
	 * neighbors */
	ack[0] = s_out.state;
	ack[1] = MR_CTRL_OP_RCFG;
	ack[2] = res;
	ack[3] = mode;
	ack[4] = (uint8_t)(period >> 8);
	ack[5] = (uint8_t)period;
	ack[6] = nbr;
	*ack_len = MR_CTRL_RCFG_ACK_LEN - 3;
	return true;
}

/* ---- node: the neighbors now (CTRL NBR, EVENT NBR) -------------------------- */

#define MR_NBR_TRIES		3	/* the tree service's event tries (2 s apart) */

static uint16_t s_nbr_seq;	/* the request the EVENT answers */

/* the EVENT at once (one node asked, not a tree), built when it goes */
static bool node_nbr(const uint8_t *sa, uint16_t seq, uint8_t flags, uint8_t *ack,
		     uint16_t *ack_len)
{
	char m[18];

	s_nbr_seq = seq;
	nrc_wsio_tree_report_event(MR_TEV_NBR, 0, MR_NBR_TRIES);
	nrc_wsio_mac_str(sa, m);
	nrc_usr_print(TAG "ctrl nbr from %s seq %u\n", m, seq);
	return (flags & MR_CTRL_F_NOACK) ? false : node_ack(ack, ack_len);
}

uint16_t multi_role_ctrl_nbr_payload(uint8_t *b, uint16_t max)
{
	uint8_t mac[6] = { 0 };
	uint16_t l;

	if (max < MR_EVENT_NBR_LEN + 1)
		return 0;
	b[0] = MR_EVENT_NBR;
	b[1] = (uint8_t)(s_nbr_seq >> 8);
	b[2] = (uint8_t)s_nbr_seq;
	if (multi_role_wsio_sta_vif >= 0)
		(void)nrc_wsio_get_mac(multi_role_wsio_sta_vif, mac);
	l = nrc_wsio_tree_nbr_block(b + MR_EVENT_NBR_LEN, (uint16_t)(max - MR_EVENT_NBR_LEN), mac,
				    nrc_wsio_tree_nbr_n(), true);
	/* none: n 0 (nbr_n 0, no Smart Connection) */
	if (!l)
		b[MR_EVENT_NBR_LEN] = NRC_WSIO_TREE_NBR_F_SCORE;
	return (uint16_t)(MR_EVENT_NBR_LEN + (l ? l : 1));
}

#if defined(INCLUDE_CANOPY) && defined(SMART_CONNECTION_ENABLE) && \
	defined(WSIO_TEST_CMDS) && WSIO_TEST_CMDS
/* ROOTJOIN (multi_role_wsio_app.h; the FOTA chain's): root only, then the
 * ACK (the broadcast form none) */
static bool node_rootjoin(const uint8_t *sa, uint16_t seq, const uint8_t *body, uint16_t len,
			  uint8_t *ack, uint16_t *ack_len)
{
	uint8_t flags = len > 4 ? body[4] : 0;
	int8_t floor_dbm = len > 5 ? (int8_t)body[5] : 0;
	uint32_t spread = len > 7 ? (uint32_t)(body[6] << 8 | body[7]) : 0;
	char m[18];

	nrc_wsio_mac_str(sa, m);
	nrc_usr_print(TAG "ctrl rootjoin %u min, floor %d, spread %u s from %s seq %u\n", body[3],
		      floor_dbm, (unsigned)spread, m, seq);
	smart_connection_test_root_only((uint32_t)body[3] * 60000u, floor_dbm,
					(spread ? spread : MR_ROOTJOIN_SPREAD_S) * 1000u);
	if (flags & MR_CTRL_F_NOACK)
		return false;
	/* [ACK][seq] (the tree service's), state, op, on */
	_Static_assert(MR_CTRL_ROOTJOIN_ACK_LEN - 3 <= NRC_WSIO_TREE_CTRL_ACK_MAX, "rootjoin ack");
	ack[0] = s_out.state;
	ack[1] = MR_CTRL_OP_ROOTJOIN;
	ack[2] = body[3] ? 1 : 0;
	*ack_len = MR_CTRL_ROOTJOIN_ACK_LEN - 3;
	return true;
}
#endif

#if defined(INCLUDE_CANOPY)
/* FSLOT byte 11 <-> the group MCS (multi_role_wsio_app.h); a value out of
 * range stays out of range (nrc_wsio_tree_fslot_set_ex() says RANGE) */
static int8_t fslot_mcs_from_wire(uint8_t v)
{
	if (!v)
		return NRC_WSIO_TREE_FSLOT_MCS_NONE;
	if (v == MR_FSLOT_MCS0)
		return 0;
	return v > 10 ? 11 : (int8_t)v;
}

static uint8_t fslot_mcs_to_wire(int8_t mcs)
{
	if (mcs < 0)
		return 0;
	return mcs ? (uint8_t)mcs : MR_FSLOT_MCS0;
}

/* FSLOT (multi_role_wsio_app.h): this relay's down-forward slot for the FOTA
 * protocol's group frames, then the ACK with what is in force */
static bool node_fslot(const uint8_t *sa, uint16_t seq, const uint8_t *body, uint16_t len,
		       uint8_t *ack, uint16_t *ack_len)
{
	nrc_wsio_tree_fslot_info_t fi;
	uint8_t flags;
	int8_t mcs;
	char m[18];
	int r;

	_Static_assert(MR_CTRL_FSLOT_ACK_LEN - 3 <= NRC_WSIO_TREE_CTRL_ACK_MAX, "fslot ack");
	if (len < MR_CTRL_FSLOT_LEN) {
		multi_role_wsio_stat.rx_unknown++;
		return false;
	}
	flags = len > MR_CTRL_FSLOT_LEN ? body[MR_CTRL_FSLOT_LEN] : 0;
	mcs = fslot_mcs_from_wire(len > MR_CTRL_FSLOT_LEN + 1 ? body[MR_CTRL_FSLOT_LEN + 1] : 0);
	r = nrc_wsio_tree_fslot_set_ex(body[3], body[4], body[5],
				       (uint16_t)(body[6] << 8 | body[7]),
				       (uint32_t)(body[8] << 8 | body[9]), flags, mcs);
	nrc_wsio_tree_fslot_get(&fi);
	nrc_wsio_mac_str(sa, m);
	nrc_usr_print(TAG "ctrl fslot %u/%u of %u, %u ms, ttl %u s%s%s, mcs %d from %s seq %u: "
		      "result %d, %s\n", body[3], body[4], body[5],
		      (unsigned)(body[6] << 8 | body[7]), (unsigned)(body[8] << 8 | body[9]),
		      (flags & NRC_WSIO_TREE_FSLOT_F_LEVEL) ? ", level" : "",
		      (flags & NRC_WSIO_TREE_FSLOT_F_GROUP) ? ", group" : "", mcs, m, seq, r,
		      fi.active ? "on" : "off");
	/* after [ACK][seq] (the tree service's): byte 3 of the ACK on; a level
	 * session has no k: its byte 6 says the hop the node windows by */
	ack[0] = s_out.state;
	ack[1] = MR_CTRL_OP_FSLOT;
	ack[2] = (uint8_t)r;
	if (fi.active && (fi.flags & NRC_WSIO_TREE_FSLOT_F_LEVEL)) {
		nrc_wsio_tree_lslot_info_t li;

		nrc_wsio_tree_lslot_get(&li);
		ack[3] = (uint8_t)li.hop;
	} else {
		ack[3] = fi.active ? fi.k_self : 0;
	}
	ack[4] = fi.active ? fi.k_parent : 0;
	ack[5] = fi.active ? fi.n : 0;
	ack[6] = (uint8_t)((fi.active ? fi.slot_ms : 0) >> 8);
	ack[7] = (uint8_t)(fi.active ? fi.slot_ms : 0);
	ack[8] = (uint8_t)((fi.left_s > 0xFFFF ? 0xFFFF : fi.left_s) >> 8);
	ack[9] = (uint8_t)(fi.left_s > 0xFFFF ? 0xFFFF : fi.left_s);
	ack[10] = fi.active ? fi.flags : 0;
	ack[11] = fslot_mcs_to_wire(fi.group_mcs);
	*ack_len = MR_CTRL_FSLOT_ACK_LEN - 3;
	return true;
}
#endif /* INCLUDE_CANOPY */

/* ---- node: field diagnostics (test build) ---------------------------------- */

#define MR_DIAG_KINDS		3	/* SCINFO, SIGMIN, STAT: op - MR_CTRL_OP_SCINFO */
#define MR_DIAG_TRIES		3	/* the tree service's event tries (2 s apart) */

/* the request an EVENT answers, by kind (its tree service event id is
 * MR_TEV_SCINFO + kind) */
static struct diag_slot {
	uint8_t res;		/* SIGMIN: MR_SIG_RES_* */
	bool logged;		/* its EVENT's line printed (once: a retry builds it again) */
	uint16_t seq;
} s_diag[MR_DIAG_KINDS];
_Static_assert(MR_TEV_SIG == MR_TEV_SCINFO + 1 && MR_TEV_STAT == MR_TEV_SCINFO + 2,
	       "the diagnostics' event ids follow their ops");

static const char *const s_diag_name[MR_DIAG_KINDS] = { "scinfo", "sigmin", "stat" };
static const uint8_t s_diag_kind[MR_DIAG_KINDS] = {
	MR_EVENT_SCINFO, MR_EVENT_SIG, MR_EVENT_STAT
};

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
	put16(p, (uint16_t)(v >> 16));
	put16(p + 2, (uint16_t)v);
}

static uint16_t sat16(uint32_t v)
{
	return v > 0xFFFF ? 0xFFFF : (uint16_t)v;
}

/* 0 .. jitter_s s, the node's slot: a hash of the MAC's low bytes, so the
 * nodes of a tree spread out and each answers at the same point every time */
static uint32_t diag_delay_ms(uint32_t jitter_s)
{
	uint8_t m[6];
	uint32_t h;

	if (!jitter_s || multi_role_wsio_sta_vif < 0 ||
	    nrc_wsio_get_mac(multi_role_wsio_sta_vif, m) != NRC_SUCCESS)
		return 0;
	h = ((uint32_t)m[4] << 8 | m[5]) * 2654435761u;
	return (uint32_t)((uint64_t)(h >> 16) * (jitter_s * 1000) / 0xFFFF);
}

static uint8_t diag_sigmin(int8_t v)
{
	if (v && (v < MR_SIGMIN_LO || v > MR_SIGMIN_HI))
		return MR_SIG_RES_RANGE;
	/* the console's "scsigmin" path: applied now, NVS for the next boots */
	return smart_connection_tuning_set_sig_min(v) ? MR_SIG_RES_OK : MR_SIG_RES_NVS;
}

static const char *diag_sig_res_name(uint8_t r)
{
	switch (r) {
	case MR_SIG_RES_OK:    return "ok";
	case MR_SIG_RES_RANGE: return "out of range";
	case MR_SIG_RES_NVS:   return "applied, nvs write failed";
	case MR_SIG_RES_RO:    return "not written by a broadcast";
	default:               return "no smart connection";
	}
}

/* jitter_s < 0: the request has none; its EVENT after the node's delay */
static bool node_diag(const uint8_t *sa, uint8_t op, uint16_t seq, uint8_t arg, uint8_t flags,
		      int jitter_s, uint8_t *ack, uint16_t *ack_len)
{
	uint8_t kind = (uint8_t)(op - MR_CTRL_OP_SCINFO);
	struct diag_slot *d = &s_diag[kind];
	uint32_t delay;
	char m[18];

	if (jitter_s < 0)
		jitter_s = (flags & MR_CTRL_F_NOACK) ? MR_DIAG_JITTER_S : 0;
	/* sig_min goes to one node at a time, as CFG's (s_cfg_unicast[]): a
	 * broadcast changes nothing, its SIG answer says so */
	if (op == MR_CTRL_OP_SIGMIN)
		d->res = (flags & MR_CTRL_F_NOACK) ? MR_SIG_RES_RO : diag_sigmin((int8_t)arg);
	delay = diag_delay_ms((uint32_t)jitter_s);
	d->seq = seq;
	d->logged = false;
	nrc_wsio_tree_report_event((uint8_t)(MR_TEV_SCINFO + kind), delay, MR_DIAG_TRIES);
	nrc_wsio_mac_str(sa, m);
	if (op == MR_CTRL_OP_SIGMIN)
		nrc_usr_print(TAG "ctrl sigmin %d from %s seq %u: %s, answer in %u ms\n",
			      (int8_t)arg, m, seq, diag_sig_res_name(d->res), (unsigned)delay);
	else
		nrc_usr_print(TAG "ctrl %s from %s seq %u, answer in %u ms\n", s_diag_name[kind], m,
			      seq, (unsigned)delay);
	return (flags & MR_CTRL_F_NOACK) ? false : node_ack(ack, ack_len);
}

/* the EVENT bodies (multi_role_wsio_app.h); b[0..2] are the caller's */
static uint16_t diag_scinfo(uint8_t *b)
{
#if defined(SMART_CONNECTION_ENABLE)
	smart_connection_neighbor_info_t *nb;
	smart_connection_status_t st;
	smart_connection_score_info_t si;
	struct {
		int16_t score;
		uint8_t i;
	} top[MR_SCI_CAND];
	int16_t score = MR_SCI_SCORE_NONE;
	int8_t hyst, cost, ppq = -128;
	uint8_t fl = 0;
	int n = 0, i, j, k = 0;

	smart_connection_get_status(&st);
	smart_connection_get_score_params(&hyst, &cost, NULL);
	/* the listen's neighbors for the length of the call (576 B) */
	nb = pvPortMalloc(SC_MAX_NODES * sizeof(*nb));
	if (nb)
		n = smart_connection_get_neighbor_list(nb, SC_MAX_NODES);
	if (st.link != SC_LINK_DETACHED)
		fl |= MR_SCI_F_CONNECTED;
	for (i = 0; i < n; i++) {
		const smart_connection_neighbor_info_t *e = &nb[i];
		bool parent = (fl & MR_SCI_F_CONNECTED) && !memcmp(e->bssid, st.parent, 6);
		int16_t s;

		if (parent)
			ppq = e->path_q;
		if (e->current_hop < 0)
			continue;	/* no path advertised: no score */
		s = smart_connection_path_score(smart_connection_rssi_applied(e->bssid, e->rssi),
						e->path_q, e->current_hop);
		if (parent) {
			score = s;
			continue;
		}
		/* the best MR_SCI_CAND others, highest score first */
		if (k == MR_SCI_CAND && s <= top[k - 1].score)
			continue;
		j = k < MR_SCI_CAND ? k++ : MR_SCI_CAND - 1;
		for (; j > 0 && top[j - 1].score < s; j--)
			top[j] = top[j - 1];
		top[j].score = s;
		top[j].i = (uint8_t)i;
	}
	if (smart_connection_get_score_info(&si)) {
		fl |= MR_SCI_F_DECISION;
		if (si.latest)
			fl |= MR_SCI_F_LATEST;
		if (si.move)
			fl |= MR_SCI_F_MOVE;
		/* the parent not heard in the last listen: the decision's view */
		if (score == MR_SCI_SCORE_NONE && (fl & MR_SCI_F_CONNECTED) &&
		    !memcmp(si.parent, st.parent, 6))
			score = si.cur_score;
	}
	if (multi_role_fota_roam_held())
		fl |= MR_SCI_F_HELD;
	b[3] = fl;
	b[4] = (uint8_t)st.hop;
	b[5] = (uint8_t)st.rssi;
	memcpy(b + 6, st.parent, 6);
	b[12] = (uint8_t)ppq;
	b[13] = (uint8_t)st.path_q;
	put16(b + 14, (uint16_t)score);
	b[16] = (uint8_t)smart_connection_get_sig_min();
	b[17] = smart_connection_get_sig_margin();
	b[18] = (uint8_t)hyst;
	b[19] = (uint8_t)cost;
	b[20] = (uint8_t)n;
	b[21] = !si.valid || si.age_ms / 1000 > 254 ? 255 : (uint8_t)(si.age_ms / 1000);
	b[22] = (uint8_t)k;
	for (j = 0; j < k; j++) {
		const smart_connection_neighbor_info_t *e = &nb[top[j].i];
		uint8_t *c = b + MR_EVENT_SCINFO_LEN + j * MR_EVENT_SCI_CAND_LEN;

		memcpy(c, e->bssid, 6);
		c[6] = (uint8_t)smart_connection_rssi_applied(e->bssid, e->rssi);
		c[7] = (uint8_t)e->path_q;
		c[8] = (uint8_t)e->current_hop;
		put16(c + 9, (uint16_t)top[j].score);
	}
	if (nb)
		vPortFree(nb);
	return (uint16_t)(MR_EVENT_SCINFO_LEN + k * MR_EVENT_SCI_CAND_LEN);
#else
	memset(b + 3, 0, MR_EVENT_SCINFO_LEN - 3);
	b[4] = 0xFF;		/* hop -1 */
	b[5] = b[12] = b[13] = 0x80;
	put16(b + 14, (uint16_t)MR_SCI_SCORE_NONE);
	b[21] = 255;
	return MR_EVENT_SCINFO_LEN;
#endif
}

static uint16_t diag_sig(uint8_t *b, uint8_t res)
{
	b[3] = res;
#if defined(SMART_CONNECTION_ENABLE)
	b[4] = (uint8_t)smart_connection_get_sig_min();
	b[5] = smart_connection_get_sig_margin();
#else
	b[4] = b[5] = 0;
#endif
	b[6] = smart_connection_tuning_sig_min_saved() ? 1 : 0;
	return MR_EVENT_SIG_LEN;
}

static uint16_t diag_stat(uint8_t *b)
{
	nrc_wsio_tree_fslot_info_t fi;
	multi_role_link_loss_t ll;
	multi_role_link_cnt_t lc;
	link_status_t ls;
	bool conn = link_status_get(&ls) && ls.connected == WIFI_STATE_CONNECTED;

	multi_role_link_cnt_get(&lc);
	multi_role_link_loss_get(&ll);
	b[3] = conn ? 0x01 : 0;
	put32(b + 4, nrc_wsio_now_ms() / 1000);
	put32(b + 8, (uint32_t)xPortGetFreeHeapSize());
	put32(b + 12, (uint32_t)xPortGetMinimumEverFreeHeapSize());
	put32(b + 16, multi_role_boots());
	b[20] = multi_role_reset_reason();
	b[21] = conn ? (uint8_t)ls.hop : 0xFF;
	b[22] = conn ? (uint8_t)ls.rssi : 0x80;
	put16(b + 23, sat16(lc.roam_b));
	put16(b + 25, sat16(lc.rc_b));
	put16(b + 27, sat16(ll.loss));
	put16(b + 29, sat16(ll.silent));
	put16(b + 31, ll.last_reason);
	put32(b + 33, ll.has_last ? ll.last_s : 0xFFFFFFFF);
	/* the relay down-forward slot (multi_role_wsio_app.h, byte 37..) */
	nrc_wsio_tree_fslot_get(&fi);
	b[37] = (fi.active ? MR_STAT_FS_ACTIVE : 0) |
		(fi.active && (fi.flags & NRC_WSIO_TREE_FSLOT_F_GROUP) ? MR_STAT_FS_GROUP : 0);
	put16(b + 38, sat16(fi.late_max_ms));
	put16(b + 40, sat16(fi.late_avg_ms));
	put16(b + 42, sat16(fi.dwell_max_ms));
	put16(b + 44, sat16(fi.deferred));
	put16(b + 46, sat16(fi.overflow_now));
	b[48] = fi.max_q;
	return MR_EVENT_STAT_LEN + MR_EVENT_STAT_FSLOT_LEN;
}
/* the tree service's payload of every EVENT holds it */
_Static_assert(MR_EVENT_STAT_LEN + MR_EVENT_STAT_FSLOT_LEN <= NRC_WSIO_TREE_PAYLOAD_MAX &&
	       MR_EVENT_SCINFO_LEN + MR_SCI_CAND * MR_EVENT_SCI_CAND_LEN <= NRC_WSIO_TREE_PAYLOAD_MAX,
	       "a diagnostic EVENT too long");

/* the tree service's payload callback (multi_role_report.c), when the EVENT
 * is due: built then, the values then, not at the request */
uint16_t multi_role_ctrl_diag_payload(uint8_t tev, uint8_t *b, uint16_t max)
{
	uint8_t kind = (uint8_t)(tev - MR_TEV_SCINFO);

	(void)max;
	if (kind >= MR_DIAG_KINDS)
		return 0;
	b[0] = s_diag_kind[kind];
	put16(b + 1, s_diag[kind].seq);
	/* the tree service builds it for every try and logs each send */
	if (!s_diag[kind].logged) {
		s_diag[kind].logged = true;
		nrc_usr_print(TAG "%s event seq %u\n", s_diag_name[kind], s_diag[kind].seq);
	}
	if (b[0] == MR_EVENT_SCINFO)
		return diag_scinfo(b);
	if (b[0] == MR_EVENT_SIG)
		return diag_sig(b, s_diag[kind].res);
	return diag_stat(b);
}

/* ---- node: the tree settings (CTRL CFG, EVENT CFG) -------------------------- */

#define MR_CFG_TRIES		3	/* the tree service's event tries (2 s apart) */
#define MR_CFG_ANSWER_GET	0xff	/* cfg_item(): a GET's item */

/* the keys a remote SET does not write (MR_CFG_RES_RO): each can cut the
 * node off its tree, and a node cut off is not reached again to set it back
 * ("wsio cfg" on its console still writes them) */
static const char *const s_cfg_ro[] = {
	"oui",			/* the tree's vendor IE: no parent of the tree is taken */
	"acked_uplink",		/* the tree agrees on it: no ACK, uplink dead, rejoins */
	"disc_mode",		/* 0: no parent discovery at all */
	"bi_ofs_min_tu",	/* the tree's beacon timing: a relay beyond its */
	"bi_ofs_max_tu",	/* children's beacon-loss sizing drops them */
};

/* the keys a broadcast SET does not write (MR_CFG_RES_RO): a wrong value
 * moves or drops the node, and the broadcast form has no answer to tell
 * which node took it - one node at a time (the ACK, the EVENT), so the
 * next is not sent before the last is seen back. With them fast connect on
 * the joins (MR_CFG_NV_FAST_CONNECT) */
static const char *const s_cfg_unicast[] = {
	"tree_lost_s",		/* the search of the tree, off or at once */
	"sig_min",		/* the roam floor: above every parent's, no parent */
	"sig_margin",
};
/* the keys a value of which is not written remotely: beacon-loss detection
 * off keeps the node on a parent that is gone */
#define CFG_KEY_BEACON_LOSS	"beacon_loss_min_ms"

/* the request the EVENT answers (one pending: a newer replaces it) */
static struct {
	uint16_t seq;
	uint8_t sub;		/* MR_CFG_GET / _SET */
	uint8_t n;		/* 0 with GET: every key and status id */
	bool logged;
	uint8_t id[MR_CFG_ITEMS_MAX];
	uint8_t res[MR_CFG_ITEMS_MAX];	/* SET: the result at the request */
} s_cfg_req;

static const char *cfg_res_name(uint8_t r)
{
	static const char *const n[] = { "applied", "saved for the next start", "out of range",
					 "no such key", "applied, nvs write failed", "read-only",
					 "no memory", "not available" };

	return r < sizeof(n) / sizeof(n[0]) ? n[r] : "?";
}

/* the key of id; false: none */
static bool cfg_key_of(uint8_t id, nrc_wsio_tree_cfg_key_info_t *ki)
{
	int i;

	for (i = 0; nrc_wsio_tree_cfg_key_info(i, ki); i++) {
		if (ki->id == id)
			return true;
	}
	return false;
}

static bool cfg_unicast(const char *key)
{
	unsigned i;

	for (i = 0; i < sizeof(s_cfg_unicast) / sizeof(s_cfg_unicast[0]); i++) {
		if (!strcmp(s_cfg_unicast[i], key))
			return true;
	}
	return false;
}

static bool cfg_ro(const char *key)
{
	unsigned i;

	for (i = 0; i < sizeof(s_cfg_ro) / sizeof(s_cfg_ro[0]); i++) {
		if (!strcmp(s_cfg_ro[i], key))
			return true;
	}
	return false;
}

/* a key in force (the console's text) as one number; its result */
static uint8_t cfg_key_get(const nrc_wsio_tree_cfg_key_info_t *ki, int32_t *v)
{
	unsigned o[3];
	char t[16];

	if (nrc_wsio_tree_cfg_read(NRC_WSIO_TREE_CFG_NODE, ki->key, t, sizeof(t)) !=
	    NRC_WSIO_TREE_CFG_OK)
		return MR_CFG_RES_KEY;
	if (!strcmp(ki->type, "oui"))
		*v = sscanf(t, "%2x:%2x:%2x", &o[0], &o[1], &o[2]) == 3 ?
		     (int32_t)(o[0] << 16 | o[1] << 8 | o[2]) : 0;
	else
		*v = (int32_t)strtol(t, NULL, 10);
	return ki->live ? MR_CFG_RES_LIVE : MR_CFG_RES_NEXT;
}

/* a status id now (multi_role_wsio_app.h MR_CFG_ST_*); its result */
static uint8_t cfg_status(uint8_t id, int32_t *v)
{
	int ap = wsio_role_ap_vif(multi_role_wsio_role);
	link_status_t ls;

	switch (id) {
	case MR_CFG_ST_BMT:
		*v = wsio_node_bmt();
		return MR_CFG_RES_LIVE;
	case MR_CFG_ST_PARENT_BI:
		/* the uplink's (the association's, then the parent's beacons) */
		if (multi_role_wsio_sta_vif < 0 || !link_status_get(&ls) ||
		    ls.connected != WIFI_STATE_CONNECTED)
			return MR_CFG_RES_NA;
		*v = system_modem_api_get_beacon_interval(multi_role_wsio_sta_vif);
		return *v ? MR_CFG_RES_LIVE : MR_CFG_RES_NA;
	case MR_CFG_ST_RELAY_BI:
		if (ap < 0)
			return MR_CFG_RES_NA;
		*v = system_modem_api_get_beacon_interval(ap);
		return *v ? MR_CFG_RES_LIVE : MR_CFG_RES_NA;
	case MR_CFG_ST_BCN_MAX_MS:
		*v = (int32_t)nrc_wsio_tree_bcn_period_max_ms();
		return MR_CFG_RES_LIVE;
	case MR_CFG_ST_BI_OFS_MAX:
		*v = nrc_wsio_tree_get_bi_offset_max();
		return MR_CFG_RES_LIVE;
	case MR_CFG_ST_FAST_CONNECT:
		*v = wsio_node_fast_connect() ? 1 : 0;
		return MR_CFG_RES_LIVE;
	case MR_CFG_ST_BSS_MAX_IDLE:
		if (ap < 0)
			return MR_CFG_RES_NA;
		*v = (int32_t)wsio_node_bss_max_idle();
		return MR_CFG_RES_LIVE;
	case MR_CFG_ST_PARENT_IDLE: {
		uint32_t p = 0;

		if (multi_role_wsio_sta_vif < 0 ||
		    nrc_wifi_get_bss_max_idle(multi_role_wsio_sta_vif, &p) != WIFI_SUCCESS || !p)
			return MR_CFG_RES_NA;
		*v = (int32_t)p;
		return MR_CFG_RES_LIVE;
	}
	case MR_CFG_ST_PARENT_BCN_MS: {
		uint32_t ms = 0;

#if defined(SMART_CONNECTION_ENABLE)
		if (!smart_connection_parent_beacon_age(&ms))
			return MR_CFG_RES_NA;
#else
		return MR_CFG_RES_NA;
#endif
		*v = ms > INT32_MAX ? INT32_MAX : (int32_t)ms;
		return MR_CFG_RES_LIVE;
	}
	case MR_CFG_NV_FAST_CONNECT:
	case MR_CFG_NV_MAX_NUM_STA:
		/* the saved one, the next boot's (-1: none, the build's) */
		if (!wsio_node_nv_get(id == MR_CFG_NV_FAST_CONNECT ? WSIO_NODE_NV_FAST_CONNECT :
				      WSIO_NODE_NV_MAX_NUM_STA, v))
			*v = -1;
		return MR_CFG_RES_NEXT;
	default:
		return MR_CFG_RES_KEY;
	}
}

/* a SET of the node's own settings (MR_CFG_NV_*): fast connect saved for
 * the next boot, from one node's request only (bc: the broadcast form). The
 * relay's children at most is not written remotely: 1 on every relay leaves
 * each subtree but one child without a parent at the next boot, and a node
 * without one is not reached to set it back (its console's "nvs" writes it) */
static uint8_t cfg_set_nv(uint8_t id, int32_t v, const char *by, bool bc)
{
	int rc;
	uint8_t r;

	if (id == MR_CFG_NV_MAX_NUM_STA || bc) {
		nrc_usr_print(TAG "ctrl cfg 0x%02x %ld from %s: %s\n", id, (long)v, by,
			      cfg_res_name(MR_CFG_RES_RO));
		return MR_CFG_RES_RO;
	}
	rc = wsio_node_nv_set(WSIO_NODE_NV_FAST_CONNECT, v);
	r = !rc ? MR_CFG_RES_NEXT : rc == -1 ? MR_CFG_RES_RANGE : MR_CFG_RES_NVS;
	nrc_usr_print(TAG "ctrl cfg 0x%02x %ld from %s: %s\n", id, (long)v, by, cfg_res_name(r));
	return r;
}

/* a SET item, as "wsio cfg <key> <v>" (the same write, range and NVS) but
 * for what is not written remotely (s_cfg_ro[], beacon-loss detection off)
 * or not by a broadcast (bc; s_cfg_unicast[]); its result */
static uint8_t cfg_set(uint8_t id, int32_t v, const char *by, bool bc)
{
	nrc_wsio_tree_cfg_key_info_t ki;
	char t[12];
	uint8_t r;
	int rc;

	if (id == MR_CFG_NV_FAST_CONNECT || id == MR_CFG_NV_MAX_NUM_STA)
		return cfg_set_nv(id, v, by, bc);
	if (id >= MR_CFG_ST_BASE)
		return id < MR_CFG_ST_BASE + MR_CFG_ST_N ? MR_CFG_RES_RO : MR_CFG_RES_KEY;
	if (!cfg_key_of(id, &ki))
		return MR_CFG_RES_KEY;
	if (cfg_ro(ki.key) || (bc && cfg_unicast(ki.key)) ||
	    (!v && !strcmp(ki.key, CFG_KEY_BEACON_LOSS))) {
		r = MR_CFG_RES_RO;
	} else {
		snprintf(t, sizeof(t), "%ld", (long)v);
		rc = nrc_wsio_tree_cfg_write(NRC_WSIO_TREE_CFG_NODE, ki.key, t);
		r = rc == NRC_WSIO_TREE_CFG_OK ? (ki.live ? MR_CFG_RES_LIVE : MR_CFG_RES_NEXT) :
		    rc == NRC_WSIO_TREE_CFG_ERR_VALUE ? MR_CFG_RES_RANGE :
		    rc == NRC_WSIO_TREE_CFG_ERR_NVS ? MR_CFG_RES_NVS :
		    rc == NRC_WSIO_TREE_CFG_ERR_NOMEM ? MR_CFG_RES_NOMEM : MR_CFG_RES_KEY;
	}
	nrc_usr_print(TAG "ctrl cfg %s %ld from %s: %s\n", ki.key, (long)v, by, cfg_res_name(r));
	return r;
}

/* CFG (multi_role_wsio_app.h): the SETs now, the EVENT after the jitter
 * (none for a broadcast SET), then the ACK */
static bool node_cfg(const uint8_t *sa, uint16_t seq, const uint8_t *body, uint16_t len,
		     uint8_t *ack, uint16_t *ack_len)
{
	uint8_t sub = body[3], flags = len > 4 ? body[4] : 0, req = MR_CFG_REQ_OK;
	uint16_t il = len > MR_CTRL_CFG_LEN ? (uint16_t)(len - MR_CTRL_CFG_LEN) : 0, n = 0, i;
	const uint8_t *it = body + MR_CTRL_CFG_LEN;
	bool answer;
	uint32_t delay = 0, jitter;
	char m[18];

	_Static_assert(MR_CTRL_CFG_ACK_LEN - 3 <= NRC_WSIO_TREE_CTRL_ACK_MAX, "cfg ack");
	/* a broadcast by how the frame came, not only by its flag: one sent to
	 * every node without NOACK is still not answered by every node, and
	 * does not write what goes to one node at a time */
	if (multi_role_wsio_rx_broadcast())
		flags |= MR_CTRL_F_NOACK;
	answer = sub == MR_CFG_GET || !(flags & MR_CTRL_F_NOACK);
	if (sub != MR_CFG_GET && sub != MR_CFG_SET)
		req = MR_CFG_REQ_BAD;
	else if (sub == MR_CFG_SET && (!il || il % MR_CFG_SET_ITEM_LEN))
		req = MR_CFG_REQ_BAD;
	else if (sub == MR_CFG_GET && !il && (flags & MR_CTRL_F_NOACK))
		req = MR_CFG_REQ_BAD;	/* every key from every node: one node at a time */
	else if ((n = sub == MR_CFG_SET ? il / MR_CFG_SET_ITEM_LEN : il) > MR_CFG_ITEMS_MAX)
		req = MR_CFG_REQ_TOOMANY;
	nrc_wsio_mac_str(sa, m);
	if (req == MR_CFG_REQ_OK) {
		if (answer) {
			s_cfg_req.seq = seq;
			s_cfg_req.sub = sub;
			s_cfg_req.n = (uint8_t)n;
			s_cfg_req.logged = false;
		}
		for (i = 0; i < n; i++) {
			const uint8_t *p = it + i * (sub == MR_CFG_SET ? MR_CFG_SET_ITEM_LEN : 1);
			uint8_t r = 0;

			if (sub == MR_CFG_SET)
				r = cfg_set(p[0], (int32_t)((uint32_t)p[1] << 24 | (uint32_t)p[2] << 16 |
							   (uint32_t)p[3] << 8 | p[4]), m,
					    (flags & MR_CTRL_F_NOACK) != 0);
			if (answer) {
				s_cfg_req.id[i] = p[0];
				s_cfg_req.res[i] = r;
			}
		}
		if (answer) {
			jitter = len > 5 ? body[5] : 0;
			if (!jitter && (flags & MR_CTRL_F_NOACK))
				jitter = MR_DIAG_JITTER_S;
			delay = diag_delay_ms(jitter);
			nrc_wsio_tree_report_event(MR_TEV_CFG, delay, MR_CFG_TRIES);
		}
	}
	nrc_usr_print(TAG "ctrl cfg %s, %u item(s) from %s seq %u: %s\n",
		      sub == MR_CFG_SET ? "set" : "get", n, m, seq,
		      req == MR_CFG_REQ_TOOMANY ? "refused, too many items" :
		      req == MR_CFG_REQ_BAD ? "refused, bad request" : answer ? "answer follows" :
		      "no answer (broadcast)");
	if (answer && req == MR_CFG_REQ_OK)
		nrc_usr_print(TAG "ctrl cfg answer in %u ms\n", (unsigned)delay);
	if (flags & MR_CTRL_F_NOACK)
		return false;
	/* [ACK][seq] (the tree service's), state, op, the request's result, items */
	ack[0] = s_out.state;
	ack[1] = MR_CTRL_OP_CFG;
	ack[2] = req;
	ack[3] = n > 0xFF ? 0xFF : (uint8_t)n;
	*ack_len = MR_CTRL_CFG_ACK_LEN - 3;
	return true;
}

/* one item of EVENT CFG: id, result, the value in force (set_res: the SET's
 * result, MR_CFG_ANSWER_GET a GET's) */
static void cfg_item(uint8_t *c, uint8_t id, uint8_t set_res)
{
	nrc_wsio_tree_cfg_key_info_t ki;
	int32_t v = 0;
	uint8_t r;

	if (id >= MR_CFG_ST_BASE)
		r = cfg_status(id, &v);
	else
		r = cfg_key_of(id, &ki) ? cfg_key_get(&ki, &v) : MR_CFG_RES_KEY;
	c[0] = id;
	c[1] = set_res == MR_CFG_ANSWER_GET ? r : set_res;
	put32(c + 2, (uint32_t)v);
}

uint16_t multi_role_ctrl_cfg_payload(uint8_t *b, uint16_t max)
{
	nrc_wsio_tree_cfg_key_info_t ki;
	uint8_t role = NRC_WSIO_TREE_CFG_NODE, n = 0, id;
	uint16_t l = MR_EVENT_CFG_LEN;
	int i;

	_Static_assert(MR_EVENT_CFG_LEN + MR_CFG_ITEMS_MAX * MR_EVENT_CFG_ITEM_LEN <=
		       NRC_WSIO_TREE_PAYLOAD_MAX, "EVENT CFG too long");
	if (max < MR_EVENT_CFG_LEN)
		return 0;
	b[0] = MR_EVENT_CFG;
	put16(b + 1, s_cfg_req.seq);
	b[3] = s_cfg_req.sub;
	if (s_cfg_req.n) {
		for (i = 0; i < s_cfg_req.n && l + MR_EVENT_CFG_ITEM_LEN <= max;
		     i++, l += MR_EVENT_CFG_ITEM_LEN, n++)
			cfg_item(b + l, s_cfg_req.id[i],
				 s_cfg_req.sub == MR_CFG_SET ? s_cfg_req.res[i] : MR_CFG_ANSWER_GET);
	} else {
		/* every key of the node's scope, then the status ids; what does
		 * not fit is left out (n says) */
		for (i = 0; nrc_wsio_tree_cfg_key_info(i, &ki) &&
			    l + MR_EVENT_CFG_ITEM_LEN <= max; i++) {
			if (!NRC_WSIO_TREE_CFG_IN_SCOPE(ki.scope, role))
				continue;
			cfg_item(b + l, ki.id, MR_CFG_ANSWER_GET);
			l += MR_EVENT_CFG_ITEM_LEN;
			n++;
		}
		for (id = MR_CFG_ST_BASE; id < MR_CFG_ST_BASE + MR_CFG_ST_N &&
		     l + MR_EVENT_CFG_ITEM_LEN <= max; id++, l += MR_EVENT_CFG_ITEM_LEN, n++)
			cfg_item(b + l, id, MR_CFG_ANSWER_GET);
	}
	b[4] = n;
	if (!s_cfg_req.logged) {
		s_cfg_req.logged = true;
		nrc_usr_print(TAG "cfg event seq %u, %u item(s)\n", s_cfg_req.seq, n);
	}
	return l;
}

/* ---- root: the command runner (the tree service's job) --------------------- */

/* the tree service's results, as the status collector's events */
_Static_assert(MR_CTRL_RES_ACK == NRC_WSIO_TREE_CTRL_RES_ACK &&
	       MR_CTRL_RES_NOACK == NRC_WSIO_TREE_CTRL_RES_NOACK &&
	       MR_CTRL_RES_DFAIL == NRC_WSIO_TREE_CTRL_RES_DFAIL, "CTRL results");

static void job_result(const uint8_t *mac, uint8_t op, uint8_t arg, uint8_t res, const uint8_t *ack,
		       uint16_t ack_len, uint16_t seq, uint8_t tries, uint32_t ms)
{
	/* the ACK's state byte (byte 3 of it) */
	uint8_t state = res == NRC_WSIO_TREE_CTRL_RES_ACK && ack_len && ack[0] ? 1 : 0;

	multi_role_col_ctrl_result(mac, op, arg, res, state, seq, tries, ms);
}

static void job_done(uint8_t op, uint8_t arg, uint16_t n, uint16_t ack, uint16_t noack,
		     uint16_t dfail, uint32_t ms)
{
	multi_role_col_ctrl_done(op, arg, n, ack, noack, dfail, ms);
}

void multi_role_ctrl_seed(uint32_t boots)
{
	/* A node keys its copies on (sender, seq): starting every boot at 1
	 * made a rebooted root's request look like a copy of the last one. 256
	 * seqs per boot; the uptime when NVS is out. */
	nrc_wsio_tree_ctrl_seed(boots ? (uint16_t)(boots << 8) : (uint16_t)(nrc_wsio_now_ms() << 4));
}

bool multi_role_ctrl_busy(void)
{
	return nrc_wsio_tree_ctrl_busy();
}

static int job_start(const uint8_t (*mac)[6], uint16_t n, uint8_t op, uint8_t arg, bool diag,
		     uint8_t jitter)
{
	uint8_t b[MR_CTRL_DIAG_LEN] = { op, 0, 0, arg, 0, jitter };	/* seq: the job's */

	/* diag: byte 4 0 (ACKed: the job's result), byte 5 the jitter */
	return nrc_wsio_tree_ctrl_job(mac, n, b, diag ? MR_CTRL_DIAG_LEN : MR_CTRL_LEN, job_result,
				      job_done);
}

int multi_role_ctrl_start(const uint8_t (*mac)[6], uint16_t n, uint8_t op, uint8_t arg)
{
	return job_start(mac, n, op, arg, false, 0);
}

int multi_role_ctrl_start_diag(const uint8_t (*mac)[6], uint16_t n, uint8_t op, uint8_t arg,
			       uint8_t jitter_s)
{
	return job_start(mac, n, op, arg, true, jitter_s);
}

int multi_role_ctrl_start_cfg(const uint8_t (*mac)[6], uint16_t n, uint8_t *body, uint16_t len)
{
	if (len < MR_CTRL_CFG_LEN)
		return -2;
	body[0] = MR_CTRL_OP_CFG;
	if (mac && n)
		return nrc_wsio_tree_ctrl_job(mac, n, body, len, job_result, job_done);
	/* the broadcast form: every relay sends it on, no ACK */
	body[4] |= MR_CTRL_F_NOACK;
	return nrc_wsio_tree_ctrl_broadcast(body, len, 0) ? 0 : -2;
}

uint16_t multi_role_ctrl_refill(int stations, uint16_t seq)
{
	static uint16_t spread;	/* the request's, kept for its repeat */
	uint8_t b[MR_CTRL_LEN + MR_CTRL_SPREAD_LEN];
	bool again = seq != 0;

	if (!again) {
		uint32_t s = stations > 0 ?
			(uint32_t)stations * MR_WSIO_REFILL_SPREAD_PER_STA_MS : 0;

		if (s < MR_WSIO_REFILL_SPREAD_MS)
			s = MR_WSIO_REFILL_SPREAD_MS;
		if (s > MR_WSIO_REFILL_SPREAD_MAX_MS)
			s = MR_WSIO_REFILL_SPREAD_MAX_MS;
		spread = (uint16_t)s;
	}
	b[0] = MR_CTRL_OP_GET;
	b[3] = MR_CTRL_F_REPORT | MR_CTRL_F_NOACK;
	b[MR_CTRL_LEN] = (uint8_t)(spread >> 8);
	b[MR_CTRL_LEN + 1] = (uint8_t)spread;
	/* broadcast on the SoftAP (every relay re-sends it on its own); a new
	 * seq for the first, the same for the repeat */
	seq = nrc_wsio_tree_ctrl_broadcast(b, sizeof(b), seq);
	if (again)
		nrc_usr_print(TAG "refill: report request repeated (seq %u)\n", seq);
	else
		nrc_usr_print(TAG "refill: SoftAP restored by fast connect with %d station(s); "
			      "report request to the tree (seq %u, spread %u ms)\n", stations,
			      seq, (unsigned)spread);
	return seq;
}

/* ---- both: a CTRL frame in (the tree service's handler, mr_wsio task) ------- */

/* bcf: MR_CTRL_F_NOACK when the command came to every node (ctrl_handler()),
 * added to the flags the frame has */
static bool ctrl_dispatch(const uint8_t *sa, uint8_t op, uint16_t seq, const uint8_t *body,
			  uint16_t len, uint8_t bcf, uint8_t *ack, uint16_t *ack_len)
{
	if (MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
		/* the model (the ctl column and its event); the job is the
		 * tree service's */
		if (op == MR_CTRL_OP_ACK)
			multi_role_col_ctrl_ack(sa, body[3] ? 1 : 0, seq);
		else
			multi_role_wsio_stat.rx_unknown++;
		return false;
	}
	if (!ack) {
		/* an ACK to a node */
		multi_role_wsio_stat.rx_unknown++;
		return false;
	}
	if (op == MR_CTRL_OP_RMODE)
		return node_rmode(sa, body[3], (len > MR_CTRL_LEN ? body[MR_CTRL_LEN] : 0) | bcf, ack,
				  ack_len);
	if (op == MR_CTRL_OP_RCFG)
		return node_rcfg(sa, body, len, ack, ack_len);
	if (op == MR_CTRL_OP_NBR)
		return node_nbr(sa, seq, (len > MR_CTRL_LEN ? body[MR_CTRL_LEN] : 0) | bcf, ack, ack_len);
	if (op == MR_CTRL_OP_CFG)
		return node_cfg(sa, seq, body, len, ack, ack_len);
	if (op >= MR_CTRL_OP_SCINFO && op <= MR_CTRL_OP_STAT)
		return node_diag(sa, op, seq, body[3], (len > 4 ? body[4] : 0) | bcf,
				 len > 5 ? body[5] : -1, ack, ack_len);
#if defined(INCLUDE_CANOPY)
	/* the FOTA chain's (the Canopy module's); without it unknown */
	if (op == MR_CTRL_OP_FSLOT)
		return node_fslot(sa, seq, body, len, ack, ack_len);
#if defined(SMART_CONNECTION_ENABLE) && defined(WSIO_TEST_CMDS) && WSIO_TEST_CMDS
	if (op == MR_CTRL_OP_ROOTJOIN)
		return node_rootjoin(sa, seq, body, len, ack, ack_len);
#endif
#endif
	/* GET has its flags in the argument */
	return node_rx(sa, op, seq, op == MR_CTRL_OP_GET ? body[3] | bcf : body[3],
		       len >= MR_CTRL_LEN + MR_CTRL_SPREAD_LEN ?
		       (uint32_t)(body[4] << 8 | body[5]) : 0,
		       (len > MR_CTRL_LEN ? body[MR_CTRL_LEN] : 0) | bcf, ack, ack_len);
}

/*
 * A node: a command that came to every node - group addressed or in a
 * reliable broadcast (multi_role_wsio_rx_broadcast()) - is taken as its
 * broadcast form whatever its flags say: no ACK from any op (a tree's ACKs
 * at once otherwise), and the delays of the broadcast form where an op has
 * them (a report request's spread, a diagnostic's jitter). CFG also keeps
 * what a broadcast does not write (node_cfg()).
 */
static bool ctrl_handler(const uint8_t *sa, uint8_t op, uint16_t seq, const uint8_t *body,
			 uint16_t len, uint8_t *ack, uint16_t *ack_len)
{
	uint8_t bcf = !MR_WSIO_IS_ROOT(multi_role_wsio_role) && ack &&
		      multi_role_wsio_rx_broadcast() ? MR_CTRL_F_NOACK : 0;

	if (!ctrl_dispatch(sa, op, seq, body, len, bcf, ack, ack_len))
		return false;
	if (bcf) {
		*ack_len = 0;
		return false;
	}
	return true;
}

#if defined(INCLUDE_CANOPY)
/* the tree service's node control (api_canopy.h, "Canopy module": a root's
 * host reboots / cleans a node without this application's CTRL): this
 * build's procedures, as for the CTRL above. On
 * the tree task, after the answer went out; delay_ms the node's answer
 * promised (the clean blocks the task for it, as the CTRL does mr_wsio's). */
static bool nctrl_hook(uint8_t op, uint8_t arg, uint32_t delay_ms)
{
	if (MR_WSIO_IS_ROOT(multi_role_wsio_role))
		return false;	/* the root: the SDK's default */
	if (op == NRC_CANOPY_NCTRL_MCS) {
		/* kept here, applied by the SDK's default */
		wsio_node_mcs_keep(arg);
		return false;
	}
	if (delay_ms < 100)
		delay_ms = 100;
	if (op == NRC_CANOPY_NCTRL_REBOOT)
		multi_role_reboot_later("tree nctrl reboot", delay_ms);
	else if (arg & NRC_CANOPY_NCTRL_CLEAN_F_NOREBOOT)
		multi_role_clean_only("tree nctrl clean noreboot", delay_ms);
	else
		multi_role_clean_and_reboot("tree nctrl clean", delay_ms);
	return true;
}
#endif /* INCLUDE_CANOPY */

void multi_role_ctrl_init(void)
{
	nrc_wsio_tree_set_ctrl_cb(ctrl_handler);
#if defined(INCLUDE_CANOPY)
	nrc_canopy_set_nctrl_hook(nctrl_hook);
#endif
}
