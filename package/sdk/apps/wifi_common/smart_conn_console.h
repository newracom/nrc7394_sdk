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

#ifndef __SMART_CONN_CONSOLE_H__
#define __SMART_CONN_CONSOLE_H__

#include <stdbool.h>
#include <stdint.h>
#include "api_smart_conn.h"

/*
 * The parsers of the Smart Connection console (smart_conn_console.c), for
 * the application's own console commands as well (wsio_console.c).
 */

/* A whole decimal number in lo..hi: no trailing characters, nothing out of
 * range (atoi() took "abc" as 0). */
bool sc_console_parse_long(const char *s, long lo, long hi, long *out);

/* A MAC address "xx:xx:xx:xx:xx:xx" (1 or 2 hex digits each), whole. */
bool sc_console_parse_mac(const char *s, uint8_t mac[6]);

/* what a console or remote sig_min may be set to (a typo like -30 refused):
 * Smart Connection's one range (api_smart_conn.h) */
#define SC_CONSOLE_SIG_MIN_LO	SC_TUNING_SIG_MIN_LO
#define SC_CONSOLE_SIG_MIN_HI	SC_TUNING_SIG_MIN_HI

/* Smart Connection's tuning in NVS (scsigmin, scsigmargin, scdead, scfind
 * saved it) applied before start_smart_connection(p): sig_min / sig_margin
 * over p's, the dead-band, the find pass dwell */
void sc_console_tuning_load(smart_connection_param_t *p);

#endif /* __SMART_CONN_CONSOLE_H__ */
