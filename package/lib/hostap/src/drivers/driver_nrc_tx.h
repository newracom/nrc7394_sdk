/*
 * Copyright (c) 2016-2021 Newracom, Inc.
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

#ifndef _DRIVER_NRC_TX_H_
#define _DRIVER_NRC_TX_H_

struct nrc_wpa_if;
struct nrc_wpa_sta;
struct nrc_wpa_key;
#if defined (INCLUDE_AMPDU_AUTO_TX)
typedef struct auto_agg_tx_conf_info {
	uint8_t		on : 1;
	uint8_t		max_agg_num : 5;
} tAUTO_AGG_TX_CONF;

void nrc_show_auto_aggr_tx(uint8_t vif_id);
int nrc_set_auto_aggr_tx(uint8_t vif_id, uint8_t tid, uint8_t max_agg_num);
void nrc_set_auto_aggr_tx_all(uint8_t vif_id);
void nrc_restore_auto_aggr_tx(uint8_t vif_id);
uint8_t nrc_auto_aggr_tx_max(uint8_t vif_id, uint8_t ac);

#endif

struct bu_info {
	uint16_t len;
	uint16_t age;
	uint8_t *buf;
	int (*tx_cb)(SYS_BUF*);
	struct dl_list node;
};

struct bu_queue {
	/* Absolute time (ms, same clock as bu_info.age) at which the oldest
	 * buffered unit ages out. 0 means nothing is pending, i.e. this queue
	 * is skipped by the SoftAP-wide sweep timer. */
	uint32_t			expire;
	struct dl_list			list;
};

int nrc_transmit_from_8023(uint8_t vif_id,uint8_t *frame, const uint16_t len);
int nrc_transmit(struct nrc_wpa_if* intf, uint8_t *frm, const uint16_t len);
int nrc_transmit_pmf(struct nrc_wpa_if* intf, uint8_t *frm, const uint16_t len,
		const uint16_t data_len, struct nrc_wpa_key *wpa_key);
int nrc_transmit_from_8023_mb(uint8_t vif_id, uint8_t **frames, uint16_t len[], int n_frames);
int nrc_raw_transmit(struct nrc_wpa_if* intf, uint8_t *frm, const uint16_t len,
				const int ac);
int nrc_send_deauth(struct nrc_wpa_if *intf, const uint8_t *addr, uint16_t reason_code, bool report_status);
int nrc_send_disassoc(struct nrc_wpa_if *intf, const uint8_t *addr, uint16_t reason_code, bool report_status);
#if defined(INCLUDE_SA_QUERY_TEST_INJECT)
int nrc_send_forged_unprot_deauth(int vif, const uint8_t *peer,
				uint16_t reason_code, bool disassoc);
#endif
int nrc_send_action(int vif, uint8_t *addr, uint8_t *payload, uint16_t payload_len);
int nrc_send_action_tx_status(int vif, const uint8_t *dst, const uint8_t *src,
		const uint8_t *bssid, const uint8_t *payload, uint16_t payload_len, uint32_t wait,
		bool *acked);
int nrc_add_sec_hdr(struct nrc_wpa_key *key, uint8_t *pos);
int nrc_send_addba_req(int vif, int tid, uint8_t* addr);
int nrc_send_delba_req(int vif, int tid, uint8_t* addr);
void nrc_bu_queue_init(struct nrc_wpa_if* intf, struct nrc_wpa_sta *sta);
void nrc_bu_queue_deinit(struct nrc_wpa_if* intf, struct nrc_wpa_sta *sta);
void nrc_set_ps_state(struct nrc_wpa_sta *sta, bool pm);

#if defined(INCLUDE_WSIO_PORT) && defined(INCLUDE_SOFT_AP_PS_SUPPORT)
/* SoftAP: a unicast with no route, once to every 4-address station; returns
 * the number of stations sent to, or a negative TX code (driver_nrc_tx.c) */
int nrc_transmit_from_8023_flood(uint8_t vif_id, uint8_t **frames, uint16_t len[], int n_frames,
				 int max_copies);
/* nrc_transmit_from_8023_mb() whose unicast TX result goes to the WSIO port
 * under wsio_tag (0: none); txf NRC_WSIO_PORT_TXF_* (driver_nrc_wsio_port.h),
 * this frame only */
int nrc_transmit_from_8023_tag(uint8_t vif_id, uint8_t **frames, uint16_t len[], int n_frames,
			       uint16_t wsio_tag, uint8_t txf);
#endif

#endif // _DRIVER_NRC_TX_H_
