/*
 * raspi-atcmd-cli's message assembly (nrc_atcmd_recv()): the target's lines
 * as the info callback gets them, no hardware.
 *
 * The ATCMD target's 128-byte message buffer turns the LF of a line of 125
 * characters into a NUL: "...\r" NUL, then the next message at once. Both
 * used to run into one message past the host's 128 bytes and be dropped.
 *
 *   make test
 */

#include <stdio.h>
#include <string.h>

#include "nrc-atcmd.h"

static char got[8][600];
static int ngot;

static int on_info (const char *cmd, int argc, char *argv[])
{
	int n = 0, i;

	if (ngot >= 8)
		return 0;
	n = snprintf(got[ngot], sizeof(got[0]), "+%s:", cmd);
	for (i = 0 ; i < argc ; i++)
		n += snprintf(got[ngot] + n, sizeof(got[0]) - n, "%s%s", i ? "," : "", argv[i]);
	ngot++;
	return 0;
}

static int fails;

static void check (const char *what, int want_n, const char *want0, const char *want1)
{
	int ok = ngot == want_n && (!want0 || strcmp(got[0], want0) == 0) &&
		(!want1 || strcmp(got[1], want1) == 0);

	printf("%s %s (%d line(s))\n", ok ? "PASS" : "FAIL", what, ngot);
	if (!ok)
	{
		int i;

		for (i = 0 ; i < ngot ; i++)
			printf("   got[%d] %s\n", i, got[i]);
		fails++;
	}
	ngot = 0;
}

int main (void)
{
	/* 125 characters: a hop-2 node's answer (its path makes it that long) */
	const char *a = "+WSIONODE:\"88:57:1D:F1:E0:F1\",2,\"8A:57:1D:F1:E0:F0\",-61,1,3600,41984,7,"
		"\"3.17\",1,12,16,\"1.3.7-rc1.c72-62f79d8\",0,0,0,0,0,0,0,3";
	const char *b = "+WSIONODE:\"88:57:1D:F1:E0:F2\",1,\"8A:57:1D:F1:E0:F0\",-50,0,90,30720,7,"
		"\"4\",1,3,16,\"1.3.7-rc1.c72-62f79d8\",0,0,0,0,0,0,0,3";
	char buf[1024];
	int n;

	if (strlen(a) != 125)
	{
		printf("FAIL the test line is %zu characters, not 125\n", strlen(a));
		return 1;
	}
	nrc_atcmd_register_callback(ATCMD_CB_INFO, on_info);

	/* the target's cut line: CR, NUL, the next line at once */
	n = sprintf(buf, "%s\r", a);
	buf[n++] = '\0';
	n += sprintf(buf + n, "%s\r\n", b);
	nrc_atcmd_recv(buf, n);
	check("CR NUL then the next line", 2, a, b);

	/* the same, split over two reads */
	nrc_atcmd_recv(buf, 70);
	nrc_atcmd_recv(buf + 70, n - 70);
	check("... over two reads", 2, a, b);

	/* a lone CR, the next line at once (a target sending strlen bytes) */
	n = sprintf(buf, "%s\r%s\r\n", a, b);
	nrc_atcmd_recv(buf, n);
	check("lone CR then the next line", 2, a, b);

	/* a NUL without the CR (a longer line cut: its end lost) */
	n = sprintf(buf, "%s", a);
	buf[n++] = '\0';
	n += sprintf(buf + n, "%s\r\n", b);
	nrc_atcmd_recv(buf, n);
	check("NUL then the next line", 2, a, b);

	/* ordinary lines are as before; OK ends a command */
	n = sprintf(buf, "%s\r\n%s\r\nOK\r\n", a, b);
	nrc_atcmd_recv(buf, n);
	check("CR LF lines", 2, a, b);

	/* a line longer than the target's 128 bytes (a target with a larger buffer) */
	n = sprintf(buf, "+WSIOTREE:%0200d\r\n", 7);
	nrc_atcmd_recv(buf, n);
	check("a 210-byte line", 1, NULL, NULL);

	printf("%s\n", fails ? "FAILED" : "OK");
	return fails ? 1 : 0;
}
