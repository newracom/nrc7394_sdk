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
 * Test builds only (make WSIO_TEST_CMDS=1): AT+WSIOTEST.
 * Layer: Wi-Fi test functions and the SoftAP's own state; the L2's counters.
 * The root of a WSIO tree over AT: atcmd_wsio.c, atcmd_wsio_i.h.
 */

#include "atcmd.h"

#if defined(CONFIG_ATCMD_WSIO)

#include "atcmd_wsio_i.h"
#include "api_wsio.h"

#if defined(WSIO_TEST_CMDS) && WSIO_TEST_CMDS
/*
 * Test builds only (make WSIO_TEST_CMDS=1), the bench's GTK rekey tools:
 * AT+WSIOTEST="REKEY": a group rekey round of the root's SoftAP now (the
 * next one the rekey interval later). AT+WSIOTEST="REKEYPERIOD",<s>: the
 * rekey period from now, s >= 60 (0: 86400 s, the CCMP floor the SoftAP
 * started with), +WSIOTEST:"REKEYPERIOD",<s>. AT+WSIOTEST="STA",<mac>: one station,
 * +WSIOTEST:"STA","<hostapd: flags, key state machines>",
 * +WSIOTEST:"STA","<driver: PS, buffered units, last data RX>",
 * +WSIOTEST:"TX",<wsio tx err>,<wsio tx noack> (the vif's counters: there
 * is no per-station one).
 */
static int _atcmd_wsio_test_set (int argc, char *argv[])
{
	char op[16];
	uint8_t peer[6];
	char line[256], *drv;
	nrc_wsio_stats_t st;

	if (argc == 0)
	{
		ATCMD_MSG_HELP("AT+WSIOTEST=\"REKEY\"|\"REKEYPERIOD\",<s>|\"STA\",\"<macaddr>\" (test)");
		return ATCMD_SUCCESS;
	}
	if (!atcmd_param_to_str(argv[0], op, sizeof(op)))
		return ATCMD_ERROR_INVAL;

	if (strcmp(op, "REKEY") == 0 && argc == 1)
	{
		if (!atcmd_wifi_softap_active())
			return ATCMD_ERROR_NOTSUPP;
		_atcmd_wsio_info("test: GTK rekey now");
		return nrc_wifi_test_softap_rekey_gtk(vif_id_ap) == WIFI_SUCCESS ?
				ATCMD_SUCCESS : ATCMD_ERROR_FAIL;
	}
	if (strcmp(op, "REKEYPERIOD") == 0 && argc == 2)
	{
		int32_t sec;

		if (atcmd_param_to_int32(argv[1], &sec) != 0 || sec < 0 || (sec && sec < 60))
			return ATCMD_ERROR_INVAL;
		if (!atcmd_wifi_softap_active())
			return ATCMD_ERROR_NOTSUPP;
		if (nrc_wifi_softap_set_group_rekey_period(vif_id_ap, (uint32_t)sec) != WIFI_SUCCESS)
			return ATCMD_ERROR_FAIL;
		ATCMD_MSG_INFO("WSIOTEST", "\"REKEYPERIOD\",%ld", (long)(sec ? sec : 86400));
		return ATCMD_SUCCESS;
	}
	if (strcmp(op, "STA") == 0 && argc == 2)
	{
		if (!_atcmd_wsio_parse_mac(argv[1], peer))
			return ATCMD_ERROR_INVAL;
		if (!atcmd_wifi_softap_active())
			return ATCMD_ERROR_NOTSUPP;
		if (nrc_wifi_test_softap_sta_diag(vif_id_ap, peer, line, sizeof(line)) != WIFI_SUCCESS)
			return ATCMD_ERROR_FAIL;
		/* an AT line holds ATCMD_MSG_LEN_MAX: one a part */
		drv = strstr(line, " | ");
		if (drv)
		{
			*drv = '\0';
			drv += 3;
		}
		nrc_wsio_get_stats(&st);
		ATCMD_MSG_INFO("WSIOTEST", "\"STA\",\"%s\"", line);
		ATCMD_MSG_INFO("WSIOTEST", "\"STA\",\"%s\"", drv ? drv : "-");
		ATCMD_MSG_INFO("WSIOTEST", "\"TX\",%u,%u", (unsigned)st.tx_err, (unsigned)st.tx_noack);
		return ATCMD_SUCCESS;
	}
	return ATCMD_ERROR_INVAL;
}

atcmd_info_t g_atcmd_wsio_test =
{
	.list.next = NULL,
	.list.prev = NULL,

	.group = ATCMD_GROUP_WSIO,

	.cmd = "TEST",
	.id = ATCMD_WSIO_TEST,

	.handler[ATCMD_HANDLER_RUN] = NULL,
	.handler[ATCMD_HANDLER_GET] = NULL,
	.handler[ATCMD_HANDLER_SET] = _atcmd_wsio_test_set,
};
#endif

#endif /* #if defined(CONFIG_ATCMD_WSIO) */
