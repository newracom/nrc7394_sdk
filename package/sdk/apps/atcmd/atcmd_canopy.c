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
 * The Canopy module's AT commands, a group of their own (AT+CANOPY...):
 * AT+CANOPYNCTRL, AT+CANOPYPARENT, and the module's fields in a node's
 * +WSIONODE answer. A build without the module (CONFIG_CANOPY=n) has none of
 * them: no command, the answer ends at the tree's fields. They act through
 * the WSIO root (atcmd_wsio.c, atcmd_wsio_i.h), registered after its group
 * and only with it (atcmd_core.c). Command reference: docs/atcmd_wsio.md
 * "Canopy commands".
 */

#include "atcmd.h"

#if defined(CONFIG_ATCMD_WSIO) && defined(INCLUDE_CANOPY)

#include "atcmd_wsio_i.h"
#include "api_canopy.h"

/**********************************************************************************************/

/*
 * A node's +WSIONODE past the tree's fields (atcmd_wsio_i.h
 * _atcmd_wsio_node_ext()):
 *   ,<fota state>,<fota pct>,<fota session>,<fota result>,<fota reason>,
 *   <ctrl op>,<ctrl result>,<caps>,<pin>,"<pin bssid>"
 * the Canopy bytes of any node's answer, the module or not
 * (nrc_canopy_node_info()). caps the node's capabilities
 * (NRC_CANOPY_NODE_CAP_*: 1 the Canopy module, 2 its FOTA receiver, 4 the
 * parent control), 255 unknown (a node older than them). pin the parent
 * control's state (NRC_CANOPY_NODE_PARENT_*: 1 pinned to pin bssid, 2 a once
 * pending, 4 the asked parent refused by the node's path rules at the roam),
 * 255 unknown (an older node). Each came after the fields before it, so a
 * host that reads 20 or 21 fields reads them as before.
 */
int _atcmd_wsio_node_ext (const nrc_wsio_tree_node_info_t *i, char *buf, int len)
{
	nrc_canopy_node_info_t c;
	int n;

	if (len <= 0)
		return 0;
	nrc_canopy_node_info(i, &c);

	n = snprintf(buf, len, ",%u,%u,%u,%u,%u,%u,%u,%u,%u," MAC_FMT,
			c.fota_state, c.fota_pct, c.fota_session, c.fota_res, c.fota_reason,
			c.ctrl_op, c.ctrl_res, c.caps_known ? c.caps : 255,
			c.pin_known ? c.pin_flags : 255, MAC_ARG(c.pin_bssid));
	if (n < 0)
		return 0;

	return n < len ? n : len - 1;
}

/**********************************************************************************************/

/*
 * AT+CANOPYNCTRL="<mac>",<op>[,<arg>]: a node control
 * (nrc_canopy_node_ctrl()): op 1 a reboot (arg: the delay in s, 0: 1..3 s) /
 * 2 the clean procedure (arg 1: without the reboot) / 3 its MCS (arg 0..7
 * or 10: rate control off and that MCS, 255: rate control on; kept over a
 * reboot only if the node's application keeps it, as sample_wsio_tree does
 * in its NVS; the answer's tx mcs is the setting taken). OK at once; the node's
 * answer is its +WSIONODE (atcmd_wsio_tree.c), the ctrl fields the control's
 * acknowledgement; none within a few seconds: not reached (the host's
 * timeout). The arguments are checked before the root is. The node's
 * plain info is the tree's: AT+WSIOTREE="<mac>".
 */
static int _atcmd_canopy_nctrl_set (int argc, char *argv[])
{
	uint8_t peer[6];
	int16_t op = 0, arg = 0;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+CANOPYNCTRL=\"<mac>\",<op>[,<arg>] (op 1 reboot, 2 clean, 3 mcs)");
			return ATCMD_SUCCESS;

		case 3:
			if (atcmd_param_to_int16(argv[2], &arg) != 0 || arg < 0 || arg > 255)
				return ATCMD_ERROR_INVAL;
			/* fall through */
		case 2:
			break;

		default:
			return ATCMD_ERROR_INVAL;
	}

	if (atcmd_param_to_int16(argv[1], &op) != 0 || op < NRC_CANOPY_NCTRL_REBOOT ||
			op > NRC_CANOPY_NCTRL_MCS)
		return ATCMD_ERROR_INVAL;
	if (op == NRC_CANOPY_NCTRL_MCS &&
			(argc < 3 || !nrc_canopy_nctrl_mcs_valid((uint8_t)arg)))
		return ATCMD_ERROR_INVAL;

	if (!_atcmd_wsio_parse_mac(argv[0], peer))
		return ATCMD_ERROR_INVAL;

	if (!_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;

	return nrc_canopy_node_ctrl(peer, (uint8_t)op, (uint8_t)arg, _atcmd_wsio_node_info) ==
		NRC_SUCCESS ? ATCMD_SUCCESS : ATCMD_ERROR_BUSY;
}

/*
 * AT+CANOPYPARENT="<node mac>","<parent bssid>",<mode>: the node's parent
 * (api_canopy.h NRC_CANOPY_NCTRL_PARENT), mode 0 once (one roam there,
 * then the usual rules), 1 pin (kept there, saved in the node's NVS), 2 unpin
 * (the bssid not read). OK at once; the node's answer is +WSIONODE:, its
 * ctrl op 4 and ctrl result 0 taken (an unheard parent: probed, dropped later
 * if silent) / 1 refused, its pin fields the state after it; none within a few
 * seconds: not reached. The move itself shows in the tree (the node's
 * parent).
 */
static int _atcmd_canopy_parent_set (int argc, char *argv[])
{
	uint8_t peer[6], bssid[6];
	int16_t mode;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+CANOPYPARENT=\"<mac>\",\"<parent bssid>\",<mode> (0 once, 1 pin, 2 unpin)");
			return ATCMD_SUCCESS;

		case 3:
			if (atcmd_param_to_int16(argv[2], &mode) != 0 || mode < 0 ||
					mode > NRC_CANOPY_NCTRL_PARENT_UNPIN)
				return ATCMD_ERROR_INVAL;
			if (!_atcmd_wsio_parse_mac(argv[0], peer))
				return ATCMD_ERROR_INVAL;
			if (!_atcmd_wsio_parse_mac(argv[1], bssid))
			{
				if (mode != NRC_CANOPY_NCTRL_PARENT_UNPIN)
					return ATCMD_ERROR_INVAL;
				memset(bssid, 0, sizeof(bssid));
			}
			else if (mode != NRC_CANOPY_NCTRL_PARENT_UNPIN &&
					((bssid[0] & 0x01) || !memcmp(bssid, "\0\0\0\0\0\0", 6)))
				return ATCMD_ERROR_INVAL;
			break;

		default:
			return ATCMD_ERROR_INVAL;
	}

	if (!_atcmd_wsio_root_running())
		return ATCMD_ERROR_FAIL;

	return nrc_canopy_node_parent(peer, bssid, (uint8_t)mode, _atcmd_wsio_node_info) ==
		NRC_SUCCESS ? ATCMD_SUCCESS : ATCMD_ERROR_BUSY;
}

/**********************************************************************************************/

/*
 * The group and its commands are registered as heap copies of these
 * templates (flash): an atcmd_group_t / atcmd_info_t is 32 B of static RAM,
 * which a 200-station root does not have (atcmd_wsio.c
 * g_atcmd_info_wsio_heap); the copies go with the group.
 */
static const atcmd_group_t g_atcmd_group_canopy =
{
	.name = "CANOPY",
	.id = ATCMD_GROUP_CANOPY,

	.cmd_prefix = "CANOPY",
	.cmd_prefix_size = 6,
};

static const atcmd_info_t g_atcmd_info_canopy[] =
{
	{
		.group = ATCMD_GROUP_CANOPY,
		.cmd = "NCTRL",
		.id = ATCMD_CANOPY_NCTRL,
		.handler[ATCMD_HANDLER_SET] = _atcmd_canopy_nctrl_set,
	},
	{
		.group = ATCMD_GROUP_CANOPY,
		.cmd = "PARENT",
		.id = ATCMD_CANOPY_PARENT,
		.handler[ATCMD_HANDLER_SET] = _atcmd_canopy_parent_set,
	},
};

#define ATCMD_CANOPY_CMDS	(int)(sizeof(g_atcmd_info_canopy) / sizeof(g_atcmd_info_canopy[0]))

void atcmd_canopy_disable (void)
{
	atcmd_group_t *group = atcmd_group_search(ATCMD_GROUP_CANOPY);
	atcmd_info_t *info;
	int i;

	if (!group)
		return;

	for (i = 0 ; i < ATCMD_CANOPY_CMDS ; i++)
	{
		info = atcmd_info_search(group, (enum ATCMD_ID)g_atcmd_info_canopy[i].id);
		if (info)
		{
			atcmd_info_unregister(ATCMD_GROUP_CANOPY, (enum ATCMD_ID)info->id);
			_atcmd_free(info);
		}
	}

	atcmd_group_unregister(ATCMD_GROUP_CANOPY);
	_atcmd_free(group);
}

/*
 * After the WSIO group (atcmd_core.c): the module joined to the tree service
 * (nrc_canopy_start(): before the root's nrc_wsio_tree_node_start(); again
 * is harmless), then its commands. The command parser tries the groups last
 * registered first: AT+CANOPY... has a prefix of its own.
 */
int atcmd_canopy_enable (void)
{
	atcmd_group_t *group;
	int i;

	nrc_canopy_start();

	group = _atcmd_malloc(sizeof(atcmd_group_t));
	if (!group)
		return -1;
	*group = g_atcmd_group_canopy;
	if (atcmd_group_register(group) != 0)
	{
		_atcmd_free(group);
		return -1;
	}

	for (i = 0 ; i < ATCMD_CANOPY_CMDS ; i++)
	{
		atcmd_info_t *info = _atcmd_malloc(sizeof(atcmd_info_t));

		if (!info)
			goto fail;
		*info = g_atcmd_info_canopy[i];
		if (atcmd_info_register(ATCMD_GROUP_CANOPY, info) != 0)
		{
			_atcmd_free(info);
			goto fail;
		}
	}

	atcmd_info_print(group);

	return 0;

fail:
	/* unregistering one that is not registered is harmless */
	atcmd_canopy_disable();
	return -1;
}

#endif
