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
 * The tree settings: AT+WSIOCFG.
 * Layer: the tree service (api_wsio_tree.h) only.
 * The root of a WSIO tree over AT: atcmd_wsio.c, atcmd_wsio_i.h.
 */

#include "atcmd.h"

#if defined(CONFIG_ATCMD_WSIO)

#include "atcmd_wsio_i.h"
#include "api_wsio_tree.h"

/**********************************************************************************************/

/*
 * The tree's settings by name (api_wsio_tree.h nrc_wsio_tree_cfg_t and Smart
 * Connection's smart_connection_cfg_t, one key table: docs/wsio.md
 * "Settings"), the root's keys only (scope root or both): a node's is
 * neither listed nor taken. A write is saved (NVS), the boot takes it back.
 *
 * AT+WSIOCFG?: every one, +WSIOCFG:"<key>",<value>,<1 at once|0 at the next
 * start>
 */

/* ERROR with its +WSIOCFG:<code>: 1 not a key or not a value of it, 3 a
 * node's key, 4 set but not saved (NVS), 5 no heap */
static int _atcmd_wsio_cfg_rc (int rc)
{
	switch (rc)
	{
		case NRC_WSIO_TREE_CFG_OK:
			return ATCMD_SUCCESS;
		case NRC_WSIO_TREE_CFG_ERR_SCOPE:
			return ATCMD_ERROR_FAIL;
		case NRC_WSIO_TREE_CFG_ERR_NVS:
			return ATCMD_ERROR_TIMEOUT;
		case NRC_WSIO_TREE_CFG_ERR_NOMEM:
			return ATCMD_ERROR_NOMEM;
		default:
			return ATCMD_ERROR_INVAL;
	}
}

/* AT+WSIOCFG="save"|"load"|"reset": +WSIOCFG:"<op>",<keys>; -1 not one */
static int _atcmd_wsio_cfg_op (const char *op)
{
	int n;

	if (strcmp(op, "save") == 0)
		n = nrc_wsio_tree_cfg_save(NRC_WSIO_TREE_CFG_ROOT);
	else if (strcmp(op, "load") == 0)
		n = nrc_wsio_tree_cfg_load();
	else if (strcmp(op, "reset") == 0)
		n = nrc_wsio_tree_cfg_reset(NRC_WSIO_TREE_CFG_ROOT);
	else
		return -1;

	if (n < 0)
		return _atcmd_wsio_cfg_rc(n);

	ATCMD_MSG_INFO("WSIOCFG", "\"%s\",%d", op, n);

	return ATCMD_SUCCESS;
}

static void _atcmd_wsio_cfg_print (const char *key, const char *val, int live)
{
	/* a number as it is, the OUI quoted */
	bool num = val[strspn(val, "-0123456789")] == '\0';

	if (live < 0 && num)
		ATCMD_MSG_INFO("WSIOCFG", "\"%s\",%s", key, val);
	else if (live < 0)
		ATCMD_MSG_INFO("WSIOCFG", "\"%s\",\"%s\"", key, val);
	else if (num)
		ATCMD_MSG_INFO("WSIOCFG", "\"%s\",%s,%d", key, val, live);
	else
		ATCMD_MSG_INFO("WSIOCFG", "\"%s\",\"%s\",%d", key, val, live);
}

static int _atcmd_wsio_cfg_get (int argc, char *argv[])
{
	nrc_wsio_tree_cfg_key_info_t ki;
	char val[16];
	int i;

	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	for (i = 0 ; nrc_wsio_tree_cfg_key_info(i, &ki) ; i++)
	{
		if (NRC_WSIO_TREE_CFG_IN_SCOPE(ki.scope, NRC_WSIO_TREE_CFG_ROOT) &&
				nrc_wsio_tree_cfg_key_get(i, NULL, val, sizeof(val), NULL))
			_atcmd_wsio_cfg_print(ki.key, val, ki.live ? 1 : 0);
	}

	return ATCMD_SUCCESS;
}

/*
 * AT+WSIOCFG="<key>",<value>: one setting (a number; oui "12:34:56"; on/off
 * or 1/0 for a switch). AT+WSIOCFG="<key>": its value, as the query's line.
 * AT+WSIOCFG=?: the root's keys, one line each,
 * +WSIOCFG:"<key>",<type>,<min>,<max>,"<scope>","<desc>".
 * AT+WSIOCFG="save": every root key in force saved; "load": the saved ones
 * in force now; "reset": the saved ones erased, the root's keys back to
 * their defaults.
 */
static int _atcmd_wsio_cfg_set (int argc, char *argv[])
{
	char key[32], val[16];
	char line[ATCMD_MSG_LEN_MAX];
	int i, rc;

	switch (argc)
	{
		case 0:
			ATCMD_MSG_HELP("AT+WSIOCFG=\"<key>\"[,<value>]|\"save\"|\"load\"|\"reset\"");
			for (i = 0 ; nrc_wsio_tree_cfg_help_line(i, line, sizeof(line)) ; i++)
			{
				nrc_wsio_tree_cfg_key_info_t ki;

				if (nrc_wsio_tree_cfg_key_info(i, &ki) &&
						NRC_WSIO_TREE_CFG_IN_SCOPE(ki.scope, NRC_WSIO_TREE_CFG_ROOT))
					ATCMD_MSG_INFO("WSIOCFG", "%s", line);
			}
			return ATCMD_SUCCESS;

		case 1:
		case 2:
			if (!atcmd_param_to_str(argv[0], key, sizeof(key)))
				return ATCMD_ERROR_INVAL;
			if (argc == 1 && (rc = _atcmd_wsio_cfg_op(key)) >= 0)
				return rc;
			if (argc == 2)
			{
				/* quoted or not */
				if (!atcmd_param_to_str(argv[1], val, sizeof(val)) &&
				    snprintf(val, sizeof(val), "%s", argv[1]) >= (int)sizeof(val))
					return ATCMD_ERROR_INVAL;
				rc = nrc_wsio_tree_cfg_write(NRC_WSIO_TREE_CFG_ROOT, key, val);
				if (rc != NRC_WSIO_TREE_CFG_OK)
					return _atcmd_wsio_cfg_rc(rc);
			}
			rc = nrc_wsio_tree_cfg_read(NRC_WSIO_TREE_CFG_ROOT, key, val, sizeof(val));
			if (rc != NRC_WSIO_TREE_CFG_OK)
				return _atcmd_wsio_cfg_rc(rc);
			if (argc == 1)
				_atcmd_wsio_cfg_print(key, val, -1);
			return ATCMD_SUCCESS;

		default:
			return ATCMD_ERROR_INVAL;
	}
}

atcmd_info_t g_atcmd_wsio_cfg =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "CFG",
	.id = ATCMD_WSIO_CFG,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = _atcmd_wsio_cfg_get,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_cfg_set,
};

#endif /* #if defined(CONFIG_ATCMD_WSIO) */
