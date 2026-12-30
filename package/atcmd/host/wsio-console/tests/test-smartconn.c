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
 * The sample nodes' messages (smartconn.c) against frames as the nodes send
 * them: no hardware.
 *
 *   make test
 */

#include <stdio.h>
#include <string.h>

#include "smartconn.h"

static int failures;

static void check (const char *what, int ok)
{
	printf("  %-46s %s\n", what, ok ? "ok" : "FAIL");
	if (!ok)
		failures++;
}

int main (void)
{
	/* a node's LINKSTAT: mac, parent, hop 1, rssi -39, ver 1.1.0, one
	 * candidate, then field 15 (light on) */
	static const uint8_t linkstat[] =
	{
		0x03,
		0x0a, 0x06, 0xbc, 0x10, 0x2f, 0xde, 0x4b, 0x98,
		0x12, 0x06, 0x88, 0x57, 0x1d, 0xf1, 0xe1, 0x76,
		0x18, 0x01,
		0x20, 0x4d,
		0x2a, 0x06, 0x08, 0x01, 0x10, 0x01, 0x18, 0x00,
		0x32, 0x0c, 0x0a, 0x06, 0x88, 0x57, 0x1d, 0xf1, 0xe1, 0x76, 0x10, 0x4d, 0x18, 0x00,
		0x78, 0x01,
	};
	static const uint8_t ack[] = { 0x05, 0x81, 0x01, 0x02, 0x00 };
	static const uint8_t reboot[] = { 0x06, 0x01, 0x00, 0x00, 0x00, 0x2a, 0x00 };
	static const uint8_t text[] = "hello";
	static const uint8_t bin[] = { 0x10, 0x00, 0xff };
	static const uint8_t broken[] = { 0x03, 0x0a, 0x10, 0x01 };
	uint8_t buf[SC_FRAME_MAX];
	char out[256];
	sc_info_t info;
	int n;

	printf("\nbuilding\n\n");

	n = sc_ctrl_set(buf, 0x0102, true);
	check("CTRL SET on", n == 5 && memcmp(buf, "\x05\x01\x01\x02\x01", 5) == 0);
	n = sc_ctrl_get(buf, 3, false);
	check("CTRL GET", n == 5 && memcmp(buf, "\x05\x02\x00\x03\x00", 5) == 0);
	n = sc_ctrl_get(buf, 4, true);
	check("CTRL GET report", n == 5 && buf[4] == SC_CTRL_F_REPORT);
	n = sc_report_all(buf, 5, 3000);
	check("report request to all (no ack, spread)",
			n == 7 && buf[4] == (SC_CTRL_F_REPORT | SC_CTRL_F_NOACK) && buf[5] == 0x0b && buf[6] == 0xb8);

	printf("\ndecoding\n\n");

	sc_describe(linkstat, sizeof(linkstat), &info, out, sizeof(out));
	printf("  %s\n", out);
	check("LINKSTAT", info.linkstat && info.type == SC_T_LINKSTAT);
	check("hop, rssi", info.hop == 1 && info.rssi == -39);
	check("parent", info.parent_valid && info.parent[5] == 0x76);
	check("version, candidates", info.ver_valid && info.ver[0] == 1 && info.ver[1] == 1 &&
			info.ver[2] == 0 && info.candidates == 1);
	check("light (field 15)", info.light == 1);

	sc_describe(ack, sizeof(ack), &info, out, sizeof(out));
	printf("  %s\n", out);
	check("CTRL ACK seq and light", info.ack && info.seq == 0x0102 && info.light == 0);

	sc_describe(reboot, sizeof(reboot), &info, out, sizeof(out));
	printf("  %s\n", out);
	check("EVENT REBOOT", info.reboot && info.boots == 42);

	sc_describe(text, sizeof(text) - 1, &info, out, sizeof(out));
	check("text payload", strcmp(out, "\"hello\"") == 0);

	sc_describe(bin, sizeof(bin), &info, out, sizeof(out));
	check("binary payload as hex", strcmp(out, "10 00 ff") == 0);

	sc_describe(broken, sizeof(broken), &info, out, sizeof(out));
	check("a truncated LINKSTAT is not taken as one", !info.linkstat);

	sc_describe_tx((const uint8_t *)"\x05\x01\x00\x07\x01", 5, out, sizeof(out));
	check("TX in words", strcmp(out, "CTRL SET light on seq 7") == 0);

	printf("\n%s\n\n", failures ? "FAILED" : "all checks passed");

	return failures ? 1 : 0;
}
