/*
 * Copyright (c) 2026 Newracom, Inc.
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * WSIO port: the few driver services WSIO (sdk/api/api_wsio.c) needs, owned
 * by the driver so that WSIO includes no driver or LMAC header and never
 * touches struct nrc_wpa_if. Self-contained on purpose. INCLUDE_WSIO_PORT only.
 * What the public API already has (vif ids, own-address test, 4-address
 * framing: nrc_wifi_get_ap_vif_id(), nrc_wifi_get_sta_vif_id(),
 * nrc_wifi_is_local_mac(), nrc_wifi_set_use_4address()) WSIO takes from
 * api_wifi.h, not from here.
 */

#ifndef _DRIVER_NRC_WSIO_PORT_H_
#define _DRIVER_NRC_WSIO_PORT_H_

#include <stdint.h>
#include <stdbool.h>

/* nrc_wsio_port_tx_8023_tag() / _flood() results: the driver's TX codes
 * (lwIP err_t values) */
#define NRC_WSIO_PORT_TX_OK		0
#define NRC_WSIO_PORT_TX_ERR_MEM	(-1)	/* TX buffer pool full */
#define NRC_WSIO_PORT_TX_ERR_CONN	(-11)	/* DA unknown on a SoftAP vif */
#define NRC_WSIO_PORT_TX_ERR_IF		(-12)	/* vif not associated / not running */
#define NRC_WSIO_PORT_TX_ERR_ARG	(-16)

/*
 * n fragments of one 802.3 frame, copied into one TX buffer; the driver
 * edits the header in place and restores it.
 *
 * Per-frame TX result. nrc_wsio_port_tx_8023_tag() with tag != 0: after a
 * NRC_WSIO_PORT_TX_OK, exactly one tx_done(tag, status) follows, on the
 * system task (the LMAC reports the buffer from its free path):
 *   ACKED / NOACK   a unicast the LMAC sent: the next hop's MAC ACK, or none
 *                   within the retry limit (one hop only, not end to end);
 *   NO_STATUS       a group frame, a frame held for a dozing station (BU
 *                   queue), or no free tracking slot;
 *   DROPPED         a unicast the LMAC gave up before its retry limit
 *                   without a MAC ACK: a queue flush (the link was lost),
 *                   its station removed (LMAC_TXBUF_F_NO_ACK).
 * No tx_done follows a call that did not return TX_OK.
 */
#define NRC_WSIO_PORT_TX_ACKED		0
#define NRC_WSIO_PORT_TX_NOACK		1
#define NRC_WSIO_PORT_TX_NO_STATUS	2
#define NRC_WSIO_PORT_TX_DROPPED	3
/* results waiting for the system task; one more is lost (the API's tracked
 * frames, NRC_WSIO_TX_TRACK, must fit - api_wsio.c asserts it) */
#define NRC_WSIO_PORT_TX_RING		32	/* power of two, at most 128 */
typedef void (*nrc_wsio_port_tx_done_t)(uint16_t tag, int status);
/* One hook; installed once at start-up. */
void nrc_wsio_port_set_tx_done(nrc_wsio_port_tx_done_t fn);
/* txf NRC_WSIO_PORT_TXF_*. GROUP: a group frame on a SoftAP goes once as a
 * group frame (the 3-address + 4-address pair, no ACK) even when the SoftAP
 * sends group frames as per-station copies (nrc_set_4address_bcmc_as_uni());
 * this frame only, the setting is not touched. Ignored for unicast. UNI: the
 * other way round, one unicast copy per 4-address station (MAC ACK, retries)
 * even when the setting is off (a caller sets one of the two). NOWAIT:
 * one TX buffer try, no sleep for one (NRC_WSIO_PORT_TX_ERR_MEM instead) -
 * a sender on a task that must not block (the timer service). */
#define NRC_WSIO_PORT_TXF_GROUP		0x01
#define NRC_WSIO_PORT_TXF_UNI		0x02
#define NRC_WSIO_PORT_TXF_NOWAIT	0x04
int nrc_wsio_port_tx_8023_tag(int vif, uint8_t **frames, uint16_t *lens, int n, uint16_t tag,
			      uint8_t txf);
/* report a tag now (a tag the caller sent another way, a flood) */
void nrc_wsio_port_tx_report(uint16_t tag, int status);
/* report NO_STATUS for every tracked frame whose buffer has not come back
 * within 5 s (call about once a second; binds do it too) */
void nrc_wsio_port_tx_reap(void);

/* Driver side (driver_nrc_tx.c): the frame of buffer is the tagged one -
 * false when there is no slot (NO_STATUS reported then; the caller drops
 * the buffer's callback). tx_status_cb is the buffer's SYS_HDR m_cb. */
struct _SYS_BUF;
bool nrc_wsio_port_tx_bind(struct _SYS_BUF *buffer, uint16_t tag);
int nrc_wsio_port_tx_status_cb(struct _SYS_BUF *buffer);

/* SoftAP vif, unicast DA it has no route for (_tx_8023() said ERR_CONN):
 * the same frame once to every 4-address station but the one the SA is
 * behind, at most max_copies copies, never sleeping for a TX buffer.
 * Returns the number of stations it went to (0 = none), or a negative TX
 * code if no send succeeded. */
int nrc_wsio_port_tx_8023_flood(int vif, uint8_t **frames, uint16_t *lens, int n, int max_copies);

/* The vif exists and *mac is its address. */
bool nrc_wsio_port_get_mac(int vif, uint8_t mac[6]);
/* The vif exists and is a SoftAP. */
bool nrc_wsio_port_if_is_ap(int vif);
/* The vif exists and is an associated station. */
bool nrc_wsio_port_if_associated(int vif);
/* An associated station vif: *bssid is its parent's BSSID. */
bool nrc_wsio_port_get_bssid(int vif, uint8_t bssid[6]);
/* mac is a station of our SoftAP, or routed behind one (4-address routes). */
bool nrc_wsio_port_find_sta(const uint8_t *mac);

/* Statistics epoch, bumped by "wsio stats clear" (nrc_wsio_clear_stats()):
 * driver-side counters zero themselves when it changed. */
uint32_t nrc_wsio_port_stats_epoch(void);
void nrc_wsio_port_stats_epoch_bump(void);

/*
 * RX hook: every received data frame, as 802.3, before lwIP. Return 1 if
 * the hook owns the frame (lwIP does not get it), 0 if not. MAC RX task;
 * the frame is only valid during the call. One hook; NULL removes it.
 */
typedef int (*nrc_wsio_port_rx_hook_t)(int vif, bool is_ap, uint8_t *frame, uint16_t len);
void nrc_wsio_port_set_rx_hook(nrc_wsio_port_rx_hook_t hook);

/*
 * The WSIO port is active: WSIO registered its RX hook (nrc_wsio_init()),
 * and it goes off again when the hook is removed (NULL). Until then the
 * port's driver behaviours that would act by themselves stay as in a build
 * without the port (v1.3): a SoftAP's 3-address group copy goes as Data, not
 * QoS Data (driver_nrc_tx.c nrc_prepare_send_frame()); the data TX path
 * returns ERR_OK as v1.3, not the unicast ERR_CONN / ERR_MEM results nor
 * ERR_MEM for a group frame no copy of which went out
 * (nrc_transmit_data_via()); a unicast from the parent whose SA the relay
 * routes downward drops that route only as v1.3 does, with bcmc_as_uni on
 * (driver_nrc_rx.c nrc_wpa_sta_process()).
 */
bool nrc_wsio_port_active(void);

/* Driver side (driver_nrc_rx.c): offer a frame to the hook. */
struct nrc_wpa_if;
int nrc_wsio_port_rx(struct nrc_wpa_if *intf, uint8_t *frame, uint16_t len);

/*
 * Driver side, right before nrc_wsio_port_rx(): the frame's 802.11
 * transmitter (A2, which the 802.3 SA does not tell on a relayed group
 * frame), RSSI and MCS (0xff = unknown). The hook reads them back with
 * _get() during the call only (false outside it, or when nothing was
 * recorded). MAC RX task, one frame at a time.
 */
void nrc_wsio_port_rx_meta(const uint8_t *a2, int8_t rssi, uint8_t mcs);
bool nrc_wsio_port_rx_meta_get(uint8_t ta[6], int8_t *rssi, uint8_t *mcs);

#endif /* _DRIVER_NRC_WSIO_PORT_H_ */
