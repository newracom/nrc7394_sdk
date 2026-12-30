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
 * sample_wsio_tree test build: FOTA over WSIO (multi_role_fota.h has the
 * frames, docs/wsio.md the procedure). Both ends are the
 * SDK's Canopy module now: a node runs its receiver (api_canopy_fota.c)
 * with this build's hooks, the root its sender and loader
 * (api_canopy_fota_tx.c, INCLUDE_CANOPY_FOTA_TX), which needs
 * nothing of this build - "smartconn fota ..." is "canopy fota ..." - and
 * which the EPD, the summary and the console's mute poll here.
 */

#include "nrc_sdk.h"
#include "api_canopy.h"
#include "util_cmd.h"
#if defined(SMART_CONNECTION_ENABLE)
#include "api_smart_conn.h"
#endif

#include "multi_role_wsio_app_i.h"
#include "multi_role_collector.h"
#include "multi_role_fwid.h"
#include "multi_role_fota.h"

#define FOTA_TAG		TAG "fota: "

static int s_role = -1;

/* ==== node: the SDK's receiver (api_canopy_fota.c), this build's hooks */

/* the uplink's report / the EPD: the state changed (the canopy_fota task) */
static void n_hook_state(uint8_t st, uint8_t pct)
{
	(void)pct;
	/* the root sees it at once (a full report), the EPD in a few s */
	if (st != NRC_CANOPY_FOTA_RECEIVING)
		multi_role_report_kick();
	multi_role_epd_kick();
}

/* the result: the LINKSTAT's field 14 (multi_role_report.c) */
static void n_hook_result(bool ok, uint16_t session, uint8_t pct, uint8_t reason)
{
	uint8_t st, p;

	nrc_canopy_fota_get(&st, &p);
	multi_role_report_fota_event(ok ? MR_EVENT_FOTA_COMPLETE : MR_EVENT_FOTA_FAILED, session,
				     pct, reason, st);
}

/* right before the install (the reboot follows): what the new image's
 * clean boot must keep */
static void n_hook_before_install(void)
{
	multi_role_link_cnt_flush();
#if defined(SMART_CONNECTION_ENABLE) && defined(WSIO_TEST_CMDS) && WSIO_TEST_CMDS
	/* root only (CTRL ROOTJOIN): the new image finds its parent by the
	 * tree's rules, not by a fast connect to the root */
	if (smart_connection_test_root_only_on() && !nrc_wifi_remove_fast_connect_sta())
		nrc_usr_print(FOTA_TAG "root only: fast connect record not erased\n");
#endif
}

static const nrc_canopy_fota_hooks_t s_node_hooks = {
	.fw_id = multi_role_fw_id,
	.state = n_hook_state,
	.result = n_hook_result,
	.apply = NULL,			/* the root's delay as it is */
	.before_install = n_hook_before_install,
};

bool multi_role_fota_roam_held(void)
{
	return nrc_canopy_fota_roam_held();
}

void multi_role_fota_get(uint8_t *st, uint8_t *pct)
{
	nrc_canopy_fota_get(st, pct);
}

/* ==== root: the SDK's sender, polled ======================================== */

nrc_err_t multi_role_fota_init(int role)
{
	s_role = role;
	if (MR_WSIO_IS_ROOT(role)) {
#if defined(INCLUDE_CANOPY_FOTA_TX)
		/* the state, the task and the queue come with the first command */
		return nrc_canopy_fota_tx_start();
#else
		return NRC_SUCCESS;	/* no sender in this build */
#endif
	}
	/* a node: the SDK's receiver (its task, queue, the protocol and the
	 * relay slot's protocol) with this build's hooks */
	return nrc_canopy_fota_node_start(&s_node_hooks);
}

#if defined(INCLUDE_CANOPY_FOTA_TX)
static bool root_tx(void)
{
	return MR_WSIO_IS_ROOT(s_role);
}
#else
static bool root_tx(void)
{
	return false;
}
#endif

uint8_t multi_role_fota_image_fw(void)
{
#if defined(INCLUDE_CANOPY_FOTA_TX)
	const char *id;

	if (root_tx() && nrc_canopy_fota_tx_image(&id, NULL, NULL) && id[0])
		return multi_role_col_fw_index(id);
#endif
	return 0;
}

uint8_t multi_role_fota_target_fw(void)
{
#if defined(INCLUDE_CANOPY_FOTA_TX)
	if (root_tx() && nrc_canopy_fota_tx_image(NULL, NULL, NULL))
		return multi_role_fota_image_fw();
#endif
	return multi_role_col_fw_index(multi_role_fw_id());
}

uint16_t multi_role_fota_session(void)
{
	uint16_t session = 0;
	uint8_t res, pct, reason;

	if (MR_WSIO_IS_ROOT(s_role)) {
#if defined(INCLUDE_CANOPY_FOTA_TX)
		return nrc_canopy_fota_tx_session();
#else
		return 0;
#endif
	}
	/* a node: the session of this boot's last result (the SDK's) */
	return nrc_canopy_fota_result(&session, &res, &pct, &reason) ? session : 0;
}

bool multi_role_fota_persisted(uint16_t *session, uint16_t *applied, uint16_t *targets,
			       uint16_t *missing)
{
#if defined(INCLUDE_CANOPY_FOTA_TX)
	if (root_tx())
		return nrc_canopy_fota_tx_persisted(session, applied, targets, missing);
#else
	(void)session;
	(void)applied;
	(void)targets;
	(void)missing;
#endif
	return false;
}

bool multi_role_fota_tally(uint16_t *targets, uint16_t *applied, uint16_t *missing,
			   uint16_t *acked)
{
#if defined(INCLUDE_CANOPY_FOTA_TX)
	nrc_canopy_fota_tx_tally_t t;

	if (root_tx()) {
		nrc_canopy_fota_tx_tally(&t);
		*targets = t.targets;
		*applied = t.applied;
		*missing = t.missing;
		*acked = t.acked;
		return true;
	}
#endif
	*targets = *applied = *missing = *acked = 0;
	return false;
}

bool multi_role_fota_loading(void)
{
#if defined(INCLUDE_CANOPY_FOTA_TX)
	return root_tx() && nrc_canopy_fota_tx_activity() == NRC_CANOPY_FOTA_TX_ACT_LOAD;
#else
	return false;
#endif
}

uint8_t multi_role_fota_epd(char *o, size_t n, uint8_t *pct)
{
	uint8_t st;

	*pct = 0;
	if (MR_WSIO_IS_ROOT(s_role)) {
#if defined(INCLUDE_CANOPY_FOTA_TX)
		switch (nrc_canopy_fota_tx_activity()) {
		case NRC_CANOPY_FOTA_TX_ACT_SEND:
			snprintf(o, n, "FOTA send");
			return 0x12;
		case NRC_CANOPY_FOTA_TX_ACT_LOAD:
			snprintf(o, n, "FOTA load");
			return 0x13;
		case NRC_CANOPY_FOTA_TX_ACT_INSTALL:
			snprintf(o, n, "FOTA apply");
			return 0x14;
		case NRC_CANOPY_FOTA_TX_ACT_IMAGE:
			snprintf(o, n, "FOTA image");
			return 0x11;
		default:
			break;
		}
#endif
		snprintf(o, n, "FOTA -");
		return 0;
	}
	multi_role_fota_get(&st, pct);
	switch (st) {
	case MR_FOTA_RECEIVING:
		if (nrc_canopy_fota_erasing())
			snprintf(o, n, "FOTA erase");
		else
			snprintf(o, n, "FOTA rx %u%%", *pct);
		break;
	case MR_FOTA_COMPLETE:
		snprintf(o, n, "FOTA ready");
		break;
	case MR_FOTA_APPLIED:
		snprintf(o, n, "FOTA apply");
		break;
	case MR_FOTA_FAILED:
		snprintf(o, n, "FOTA fail");
		break;
	case MR_FOTA_SAME:
		snprintf(o, n, "FOTA same");
		break;
	default:
		snprintf(o, n, "FOTA -");
		break;
	}
	return st;
}

/* ---- console ----------------------------------------------------------- */

/* "smartconn fota ...": the SDK's "canopy fota ..." on the root (the PC
 * loader sends this one) */
int multi_role_fota_cli(int argc, char *argv[])
{
	const char *sub = argc > 2 ? argv[2] : "status";

	if (multi_role_wsio_role < 0) {
		nrc_usr_print(TAG "not started\n");
		return CMD_RET_FAILURE;
	}
	if (!MR_WSIO_IS_ROOT(multi_role_wsio_role)) {
		if (strcmp(sub, "status")) {
			nrc_usr_print(FOTA_TAG "the root's commands; a node has: smartconn fota [status]\n");
			return CMD_RET_FAILURE;
		}
		nrc_canopy_fota_print();
		return CMD_RET_SUCCESS;
	}
	/* the SDK's root sender: in every Canopy build but the ATCMD root's */
	return nrc_canopy_fota_tx_cli(argc - 2, argv + 2) == NRC_SUCCESS ? CMD_RET_SUCCESS :
	       CMD_RET_FAILURE;
}
