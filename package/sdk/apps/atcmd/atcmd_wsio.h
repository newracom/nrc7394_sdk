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

#ifndef __NRC_ATCMD_WSIO_H__
#define __NRC_ATCMD_WSIO_H__
/**********************************************************************************************/

#if defined(CONFIG_ATCMD_WSIO)

/*
 * The root of a WSIO tree over AT (make ATCMD_WSIO=y, docs/atcmd_wsio.md).
 * AT+WSOFTAP starts the SoftAP as the tree root: the root SoftAP profile,
 * then the tree service and the Smart Connection hop 0 advertisement
 * (atcmd_wsio.c, on the tree service's node part). The host addresses the tree nodes by
 * MAC and exchanges NRC_WSIO_PROTO_APP frames with them.
 *
 *   AT+WSIO=<0|1>          WSIO on/off for the next AT+WSOFTAP (saved)
 *   AT+WSIO?               +WSIO:<on>,<role>,<ap up>,<sta up>,<restored>,<stations>
 *   AT+WSIOSEND="<mac>",<len>[,"<hex>"]
 *                          one frame: inline hex, or <len> raw bytes in data mode
 *   AT+WSIORXMODE=<0|1>    +WSIORXD format: 0 binary (default), 1 hex
 *   AT+WSIOTXRES=<0|1>     per-frame TX result events (+WSIOEVENT:"TX_RESULT")
 *   AT+WSIOTREE            query every node now: +WSIOTREE:<window ms>
 *   AT+WSIOTREE?           the node table, one +WSIOTREE line a node
 *   AT+WSIOPING="<mac>"[,<count>[,<len>]]
 *   AT+WSIOSTAT?, AT+WSIOSTAT=0
 *   AT+WFASTCONN=<0|1|2>, AT+WFASTCONN?
 *   tree FOTA from the host, docs/atcmd_wsio.md):
 *   AT+WSIOSENDP=<proto>,"<mac>",<len>[,"<hex>"]
 *                          AT+WSIOSEND under another protocol (not 0x0000 / 0x0001)
 *   AT+WSIOPROTO=<proto>   also take that protocol's frames (0: none): +WSIORXP
 *   AT+WSIOBCMC=<0|1>      a group frame to the SoftAP: 1 one unicast copy per
 *                          station (the driver's default), 0 one group frame
 *                          (what each root start sets, ATCMD_WSIO_BCMC_AS_UNI)
 *
 * A received frame:
 *   binary : +WSIORXD:<len>,"<src mac>" CR LF, then <len> raw bytes
 *   hex    : +WSIORXD:<len>,"<src mac>","<hex>" CR LF
 * ... of the AT+WSIOPROTO protocol: +WSIORXP:<proto>,<len>,"<src mac>" and the
 * same (<proto> decimal)
 */

#define ATCMD_MSG_WSIO_EVENT(fmt, ...)	ATCMD_MSG_EVENT("WSIOEVENT", fmt, ##__VA_ARGS__)

extern int atcmd_wsio_enable (void);
extern void atcmd_wsio_start (void);
extern void atcmd_wsio_disable (void);

extern bool atcmd_wsio_on (void);

/* AT+WSIOSEND data mode (atcmd_core.c) */
extern int atcmd_wsio_send_data (const uint8_t *da, uint16_t proto, char *buf, int len);
extern void atcmd_wsio_send_event_idle (const uint8_t *da, uint32_t done, uint32_t drop, uint32_t wait);
extern void atcmd_wsio_send_event_drop (const uint8_t *da, uint32_t drop);
extern void atcmd_wsio_send_event_exit (const uint8_t *da, uint32_t done, uint32_t drop);

/* the SoftAP of AT+WSOFTAP (atcmd_wifi.c, wifi_api.c) */
extern void atcmd_wsio_softap_conf (int vif_id);
extern void atcmd_wsio_softap_started (int vif_id, const char *ssid, const char *security,
										const char *password);
extern bool atcmd_wsio_softap_restored (int vif_id);
extern uint8_t atcmd_wsio_max_num_sta_ceiling (void);
extern void atcmd_wsio_max_num_sta_set (uint8_t max_num_sta);
extern bool atcmd_wsio_fast_connect_restored (void);

/*
 * A root firmware update session (AT+WSIOFWUP, BEGIN to APPLY / ABORT / its
 * idle expiry) owns the flash: atcmd_core.c answers ATCMD_ERROR_BUSY to a
 * command (not a query) that writes it - argv[0] without "AT+".
 */
extern bool atcmd_wsio_fwup_refuses (const char *cmd);

#else
static inline bool atcmd_wsio_fwup_refuses (const char *cmd) { return false; }
#endif /* #if defined(CONFIG_ATCMD_WSIO) */

/**********************************************************************************************/
#endif /* #ifndef __NRC_ATCMD_WSIO_H__ */
