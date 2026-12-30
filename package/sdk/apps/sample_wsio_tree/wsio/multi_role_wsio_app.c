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
 * sample_smart_conn WSIO build: the application layer (multi_role_wsio_app.h) - its RX and
 * its task.
 *
 * One task ("mr_wsio") owns everything the layer does. The RX handlers it
 * gives the transport (multi_role_wsio_comm.c, MAC RX task) only copy a frame into a
 * queue; the tx-done and
 * delivery-fail callbacks (system / RX task) and the echo done callback
 * (tree task) only count or set a flag. The task
 *   - on the root: hands LINKSTAT reports and EVENTs to the status
 *     collector (multi_role_collector.c; printed by multi_role_collector_print.c) and ticks its node
 *     states once a second;
 *   - on a relay or leaf: runs the link status reporter (multi_role_report.c)
 *     and the CTRL output (multi_role_ctrl.c);
 *   - on the root also: the CTRL command runner (multi_role_ctrl.c) and, after a
 *     boot whose SoftAP fast connect restored with its stations, one
 *     broadcast report request (the table fills in seconds, not a period).
 * Console: "smartconn status|ping|report|ctrl|log|role" (multi_role_wsio_cli.c).
 */

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "multi_role_wsio_app_i.h"
#include "multi_role_collector.h"
#include "multi_role_fwid.h"
#include "multi_role_fota.h"
#include "multi_role_wsio_host.h"

#define MR_WSIO_RXQ_DEPTH		8
#define MR_WSIO_TASK_STACK	1024		/* words */
#define MR_WSIO_TICK_MS		1000
#define MR_WSIO_ROOT_TICK_MS	100

struct mr_rx_item {
	uint8_t sa[6];
	uint8_t bcast;		/* went to every node (multi_role_wsio_comm_peer_broadcast()) */
	uint16_t len;
	uint8_t buf[MR_WSIO_RX_MAX];
};

int multi_role_wsio_role = -1;
int multi_role_wsio_sta_vif = -1;
struct multi_role_wsio_stat multi_role_wsio_stat;

static QueueHandle_t s_rxq;
static bool s_started;	/* multi_role_wsio_start() went all the way */
static struct mr_rx_item s_stage;	/* MAC RX task only */
static struct mr_rx_item s_item;	/* mr_wsio task only */
static bool s_rx_bcast;			/* mr_wsio task: the CTRL in its handler went to every node */
static int s_refill_sta;		/* root: stations a fast connect restore kept */
static uint32_t s_refill_ms;		/* ... the report request goes then at the latest */
static uint16_t s_refill_seq;		/* ... its seq, once sent: the repeat is due ... */
static uint32_t s_refill_rep_ms;	/* ... then */

bool multi_role_wsio_rx_broadcast(void)
{
	return s_rx_bcast;
}

/* ---- callbacks (other tasks) ---------------------------------------------- */

/* MAC RX task (the transport's server_input_handlers): copy and hand over,
 * nothing else; the queue item keeps the type byte in front */
static void mr_rx(uint8_t type, const char *body, size_t n)
{
	const uint8_t *sa = multi_role_wsio_comm_peer();

	if (!s_rxq || !sa)
		return;
	if (1 + n > MR_WSIO_RX_MAX) {
		multi_role_wsio_stat.rx_long++;
		return;
	}
	memcpy(s_stage.sa, sa, 6);
	s_stage.bcast = multi_role_wsio_comm_peer_broadcast();
	s_stage.len = (uint16_t)(1 + n);
	s_stage.buf[0] = type;
	memcpy(s_stage.buf + 1, body, n);
	if (xQueueSend(s_rxq, &s_stage, 0) != pdTRUE) {
		multi_role_wsio_stat.rx_qdrop++;
		/* A CTRL is not taken: an acked one comes again (api_wsio.h
		 * nrc_wsio_rx_refuse(); a plain one is lost as before). On the
		 * root a CTRL is a node's ACK, which goes plain
		 * (api_wsio_tree_app.c ctrl_ack_send()): lost, the node does
		 * not send it again. Not a LINKSTAT or an event: those are
		 * acked and dropped as ever, so a root whose task stalls never
		 * leaves its nodes without an ACK (their uplink dead, a rejoin
		 * storm). */
		if (type == MR_WSIO_T_CTRL)
			nrc_wsio_rx_refuse();
	}
}

static void mr_rx_linkstat(char *body, size_t n)
{
	mr_rx(MR_WSIO_T_LINKSTAT, body, n);
}

static void mr_rx_ctrl(char *body, size_t n)
{
	mr_rx(MR_WSIO_T_CTRL, body, n);
}

static void mr_rx_event(char *body, size_t n)
{
	mr_rx(MR_WSIO_T_EVENT, body, n);
}

/* the ports this layer serves (multi_role_wsio_comm.h); off: the handlers go */
static nrc_err_t mr_wsio_serve(bool on)
{
	if (start_udp_server(MR_WSIO_PORT_LINKSTAT, on ? mr_rx_linkstat : NULL) != NRC_SUCCESS ||
	    start_udp_server(MR_WSIO_PORT_CTRL, on ? mr_rx_ctrl : NULL) != NRC_SUCCESS ||
	    start_udp_server(MR_WSIO_PORT_EVENT, on ? mr_rx_event : NULL) != NRC_SUCCESS)
		return NRC_FAIL;
	return NRC_SUCCESS;
}

/* system task: the TX status of every frame this app sends (a report is
 * loss tolerant, nothing is resent: counted only) */
void multi_role_wsio_tx_count(int vif_id, const uint8_t *da, uint32_t cookie,
			      nrc_wsio_tx_status_t st, void *ctx)
{
	(void)vif_id;
	(void)da;
	(void)cookie;
	(void)ctx;
	if (st == NRC_WSIO_TX_ACKED)
		multi_role_wsio_stat.tx_acked++;
	else if (st == NRC_WSIO_TX_NOACK || st == NRC_WSIO_TX_DROPPED)
		multi_role_wsio_stat.tx_noack++;	/* not delivered either way */
	else
		multi_role_wsio_stat.tx_nostatus++;
}

/* a relay on the way could not forward one of our frames (the tree service
 * logs it; tree FOTA, docs/sample_smart_conn_l2.md "Open", would retry on it) */
static void mr_delivery_fail(const uint8_t *relay, const uint8_t *dst, uint16_t proto,
			     uint8_t reason)
{
	(void)relay;
	(void)reason;
	(void)dst;
	/* counted; a root's CTRL job takes it from the tree service itself */
	if (proto == MR_WSIO_PROTO)
		multi_role_wsio_stat.dfail++;
}

/* ---- task ------------------------------------------------------------------ */

static void rx_handle(const struct mr_rx_item *it)
{
	uint8_t type = it->buf[0];

	if (type < sizeof(multi_role_wsio_stat.rx_type) / sizeof(multi_role_wsio_stat.rx_type[0]))
		multi_role_wsio_stat.rx_type[type]++;
	/* the root's host, when one is attached ("wsioh on"): the frame as it
	 * came, copied for it to decode (multi_role_wsio_host.c) */
	multi_role_wsio_host_app_rx(it->sa, it->buf, it->len);
	switch (type) {
	case MR_WSIO_T_LINKSTAT:
		if (!MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
			multi_role_wsio_stat.rx_not_root++;
			break;
		}
		multi_role_col_linkstat(it->sa, it->buf + 1, (uint16_t)(it->len - 1));
		break;
	case MR_WSIO_T_CTRL:
		/* the tree service: copies, ACKs, a root's job; then
		 * multi_role_ctrl.c's handler */
		if (it->len < 1 + MR_CTRL_LEN)
			multi_role_wsio_stat.rx_unknown++;
		else {
			s_rx_bcast = it->bcast;
			nrc_wsio_tree_ctrl_input(it->sa, it->buf + 1, (uint16_t)(it->len - 1));
			s_rx_bcast = false;
		}
		break;
	case MR_WSIO_T_EVENT:
		if (!MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
			multi_role_wsio_stat.rx_not_root++;
			break;
		}
		if (it->len < 1 + MR_EVENT_LEN) {
			multi_role_wsio_stat.rx_unknown++;
			break;
		}
		if (it->buf[1] == MR_EVENT_REBOOT) {
			/* test build: the identity it booted after the 6 bytes */
			char fw[MR_FWID_MAX] = "";
			uint16_t idl = it->len >= 1 + MR_EVENT_LEN + 1 ? it->buf[1 + MR_EVENT_LEN] : 0;

			if (idl && it->len >= 1 + MR_EVENT_LEN + 1 + idl) {
				if (idl >= sizeof(fw))
					idl = sizeof(fw) - 1;
				memcpy(fw, it->buf + 1 + MR_EVENT_LEN + 1, idl);
				fw[idl] = '\0';
			}
			multi_role_col_reboot(it->sa, (uint32_t)it->buf[2] << 24 |
					      (uint32_t)it->buf[3] << 16 | (uint32_t)it->buf[4] << 8 |
					      it->buf[5], it->buf[6], fw);
		} else if (it->buf[1] == MR_EVENT_FOTA_COMPLETE ||
			   it->buf[1] == MR_EVENT_FOTA_FAILED) {
			multi_role_col_fota_event(it->sa, it->buf[1],
						  (uint16_t)(it->buf[2] << 8 | it->buf[3]), it->buf[4],
						  it->buf[5], it->buf[6]);
		} else if (it->buf[1] == MR_EVENT_SCINFO || it->buf[1] == MR_EVENT_SIG ||
			   it->buf[1] == MR_EVENT_STAT || it->buf[1] == MR_EVENT_CFG) {
			/* test build: the answer to a CTRL diagnostic / CFG */
			multi_role_col_diag(it->sa, it->buf + 1, (uint16_t)(it->len - 1));
		} else {
			multi_role_wsio_stat.rx_unknown++;
		}
		break;
	/* not served (docs/sample_smart_conn_l2.md, "Open"): DIR (directory),
	 * FOTA (tree FOTA), TIME - the transport drops them */
	default:
		multi_role_wsio_stat.rx_unknown++;
		break;
	}
}

uint32_t multi_role_wsio_sum_ms = MR_WSIO_SUM_PERIOD_MS;

static void mr_wsio_task(void *arg)
{
	uint32_t col_ms = 0, sum_ms = nrc_wsio_now_ms(), now, wait;

	(void)arg;
	wait = 0;
	for (;;) {
		uint32_t t;

		if (xQueueReceive(s_rxq, &s_item, pdMS_TO_TICKS(wait)) == pdTRUE)
			rx_handle(&s_item);
		/* The tree service's reports and CTRL (api_wsio_tree.h, "the
		 * application's reports and commands") run on this task: its
		 * tick after every frame taken in, and again by the deadline it
		 * returns (a report's slot, a request, an event; a running CTRL
		 * job's 20 ms) - not rounded to our own tick. */
		t = nrc_wsio_tree_app_tick();
		now = nrc_wsio_now_ms();
		if (MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
			/* The root ticks faster: a console command starts within
			 * one tick, and a running one sends its frames 50 ms apart. */
			wait = t < MR_WSIO_ROOT_TICK_MS ? t : MR_WSIO_ROOT_TICK_MS;
			/* once per boot, at the first tick the tree service
			 * is on (it starts before us), then once repeated */
			if (s_refill_sta > 0 && (nrc_wsio_tree_is_enabled() ||
						 (int32_t)(now - s_refill_ms) >= 0)) {
				s_refill_seq = multi_role_ctrl_refill(s_refill_sta, 0);
				s_refill_rep_ms = now + MR_WSIO_REFILL_REPEAT_MS;
				s_refill_sta = 0;
			} else if (s_refill_seq && (int32_t)(now - s_refill_rep_ms) >= 0) {
				multi_role_ctrl_refill(0, s_refill_seq);
				s_refill_seq = 0;
			}
			/* node states: once a second, however busy the queue */
			if (now - col_ms >= MR_WSIO_TICK_MS) {
				col_ms = now;
				multi_role_col_tick(now);
			}
			/* test build: the periodic summary line for a PC logger */
			if (multi_role_wsio_sum_ms && now - sum_ms >= multi_role_wsio_sum_ms &&
			    !multi_role_fota_loading() && !multi_role_wsio_host_attached()) {
				sum_ms = now;
				multi_role_col_print_sum_line();
			}
			continue;
		}
		wait = t < MR_WSIO_TICK_MS ? t : MR_WSIO_TICK_MS;
		multi_role_report_tick(now);
	}
}

/* a start that failed half way: everything it made goes, so a later call
 * starts over (instead of finding s_rxq and returning success) */
static void mr_wsio_start_undo(void)
{
	/* the console reads "not started" again (multi_role_wsio_cli.c) */
	multi_role_wsio_role = -1;
	multi_role_wsio_sta_vif = -1;
	(void)mr_wsio_serve(false);
	nrc_wsio_tree_set_delivery_fail_cb(NULL);
	if (s_rxq) {
		vQueueDelete(s_rxq);
		s_rxq = NULL;
	}
	multi_role_col_deinit();
}

/*
 * The root's tree table age limit is this application's policy, tied to its
 * own traffic: every node reports at least each MR_WSIO_REPORT_GAP_MS (a
 * periodic build's LINKSTAT period, a poll build's heartbeat - the tree's
 * report with the report merge), so one not heard
 * for the collector's stale limit (2.2 of it: 132 s periodic, 22 min poll)
 * is gone from the tree table too - the root's SoftAP never expires a child (BSS max idle 0, the
 * node leaves ageing off), so "left by=tree" comes before "by=age".
 * Only when nothing set a limit (a SoftAP-derived "auto" stays); "wsio age
 * <s>|auto|0" overrides it at run time.
 */
static void mr_wsio_tree_age(void)
{
	if (nrc_wsio_tree_get_age())
		return;
	if (!multi_role_col_stale_ms()) {
		nrc_usr_print(TAG "tree age limit off (no report bound: poll, no heartbeat)\n");
		return;
	}
	nrc_wsio_tree_set_age(multi_role_col_stale_ms() / 1000);
	nrc_usr_print(TAG "tree age limit %u s (2.2 report gaps)\n",
		      (unsigned)nrc_wsio_tree_get_age());
}

nrc_err_t multi_role_wsio_start(int role, int sta_vif)
{
	/* the tree service's channel: the frames this application has always
	 * sent - its protocol, the nrc_udp_comm type byte in front
	 * (multi_role_wsio_comm.h), CTRL's ACK op */
	static const nrc_wsio_tree_app_chan_t chan = {
		.proto = MR_WSIO_PROTO,
		.kind_report = MR_WSIO_T_LINKSTAT,
		.kind_event = MR_WSIO_T_EVENT,
		.kind_ctrl = MR_WSIO_T_CTRL,
		.ctrl_ack_op = MR_CTRL_OP_ACK,
		.tx_cb = multi_role_wsio_tx_count,
		.log_tag = TAG,
	};
	uint8_t m[6] = {0};

	if (s_started)
		return NRC_SUCCESS;
	multi_role_wsio_role = role;
	multi_role_wsio_sta_vif = sta_vif;
	if (nrc_wsio_tree_set_app_channel(&chan) != NRC_SUCCESS) {
		nrc_usr_print(TAG "no memory for the tree service's reports and CTRL\n");
		mr_wsio_start_undo();
		return NRC_FAIL;
	}
	multi_role_ctrl_init();
	if (MR_WSIO_IS_ROOT(role)) {
		multi_role_col_print_init();
		if (multi_role_col_init(MR_WSIO_STATUS_MAX, MR_WSIO_REPORT_GAP_MS) != NRC_SUCCESS) {
			nrc_usr_print(TAG "no memory for the status table (%u entries)\n",
				      (unsigned)MR_WSIO_STATUS_MAX);
			mr_wsio_start_undo();
			return NRC_FAIL;
		}
		/* the console lines; an ATCMD root would install its event sink */
		multi_role_col_set_sink(multi_role_col_print_event);
		/* CTRL seqs of this boot: boots x 256 (multi_role_ctrl_seed()) */
		multi_role_ctrl_seed(multi_role_boot_count());
		/* a SoftAP fast connect brought back with its stations: the
		 * nodes stayed attached and report at their own pace (up to a
		 * period); ask them once (multi_role_ctrl_refill()) */
		if (nrc_wsio_tree_softap_restored(WSIO_ROLE_ROOT_AP_VIF)) {
			s_refill_sta = nrc_wifi_softap_get_sta_num(WSIO_ROLE_ROOT_AP_VIF);
			s_refill_ms = nrc_wsio_now_ms() + MR_WSIO_REFILL_DELAY_MS;
		}
	} else {
		if (nrc_wsio_get_mac(sta_vif, m) != NRC_SUCCESS)
			memset(m, 0, sizeof(m));
		multi_role_report_init(m);
	}
	/* the tree service's node info carries this build's identity (a root's
	 * host reads it without this application's LINKSTAT) */
	nrc_wsio_tree_set_identity(multi_role_fw_id(), multi_role_boots());
	s_rxq = xQueueCreate(MR_WSIO_RXQ_DEPTH, sizeof(struct mr_rx_item));
	if (!s_rxq) {
		nrc_usr_print(TAG "no memory for the rx queue\n");
		mr_wsio_start_undo();
		return NRC_FAIL;
	}
	/* TX status: per send (multi_role_wsio_tx_count, the CTRL job's own),
	 * the fallback tx-done callback stays free for another user */
	nrc_wsio_tree_set_delivery_fail_cb(mr_delivery_fail);
	if (mr_wsio_serve(true) != NRC_SUCCESS) {
		nrc_usr_print(TAG "cannot register proto 0x%04x\n", MR_WSIO_PROTO);
		mr_wsio_start_undo();
		return NRC_FAIL;
	}
	if (xTaskCreate(mr_wsio_task, "mr_wsio", MR_WSIO_TASK_STACK, NULL, USER_APP_TASK_PRIORITY,
			NULL) != pdPASS) {
		nrc_usr_print(TAG "cannot create the mr_wsio task\n");
		mr_wsio_start_undo();
		return NRC_FAIL;
	}
	s_started = true;
	/* test build: the EPD status display (every role; the root's refresh
	 * keeps MR_EPD_ROOT_RESERVE of heap for its stations), FOTA over WSIO */
	multi_role_epd_start();
	if (multi_role_fota_init(role) != NRC_SUCCESS)
		nrc_usr_print(TAG "fota: not started\n");
	if (MR_WSIO_IS_ROOT(role)) {
		nrc_usr_print(TAG "status collector up (proto 0x%04x, %u entries)\n",
			      MR_WSIO_PROTO, (unsigned)multi_role_col_cap());
		mr_wsio_tree_age();
	} else {
		if (multi_role_report_mode() == MR_RMODE_PERIODIC)
			nrc_usr_print(TAG "link status reports to the root every %u s (+/-%u%%) "
				      "and on a change, vif %d\n", MR_WSIO_REPORT_PERIOD_MS / 1000,
				      MR_WSIO_REPORT_JITTER_PCT, sta_vif);
		else
			nrc_usr_print(TAG "link status reports to the root when asked, on an attach "
				      "or a change, heartbeat after %u s quiet (0: none), vif %d\n",
				      (unsigned)(MR_WSIO_HEARTBEAT_MS / 1000), sta_vif);
	}
	return NRC_SUCCESS;
}

void multi_role_wsio_uplink_event(nrc_wsio_tree_event_t ev, const nrc_wsio_tree_evt_info_t *info)
{
	/* The reporter sees a new parent or hop by itself within a tick
	 * (multi_role_report_tick()); the event only names it. A re-registration with
	 * the root's directory (docs/sample_smart_conn_l2.md, "Open") would go
	 * here (root change / uplink re-attach). On the node task
	 * (multi_role_wsio.c). */
	char a[18], b[18];

	multi_role_link_cnt_event(ev, info);
	if (ev == NRC_WSIO_TREE_EVT_ROAM) {
		nrc_wsio_mac_str(info->old, a);
		nrc_wsio_mac_str(info->bssid, b);
		nrc_usr_print(TAG "uplink roamed %s -> %s\n", a, b);
	}
}
