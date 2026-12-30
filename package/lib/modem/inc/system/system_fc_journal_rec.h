/*
 * The fast connect records as journal keys (system_fc_journal.h): the SoftAP
 * record (ap_recovery_t) and the IP record (ip_recovery_t). Kept apart from
 * system_modem_api.c so that a host test drives the same mapping.
 *
 * Keys, in commit order: each station of the SoftAP record without its TX
 * PN (a slot without a station is zero), the stations' TX PNs
 * FCJ_PN_PER_KEY a key (a PN capture, the boot's PN base, changes them all:
 * 14 entries instead of 200), the IP record in FCJ_PAYLOAD pieces, the
 * SoftAP record's header last, num_sta left out (counted from the stations
 * at the read). A SoftAP record is read only with its header: one whose
 * first commit a reset cut is not one.
 *
 * The includer provides, before including this file (after
 * system_fc_journal.h):
 *  static ap_recovery_t *fcj_rec_ap(void);  the SoftAP record, NULL: zero
 *  static uint8_t *fcj_rec_ip(void);         the IP record
 */
#ifndef SYSTEM_FC_JOURNAL_REC_H
#define SYSTEM_FC_JOURNAL_REC_H

#define FCJ_MIN(a, b)		((a) < (b) ? (a) : (b))
#define FCJ_STA_SIZE		offsetof(recovery_sta_config_t, tx_pn)
#define FCJ_HDR_SIZE		offsetof(ap_recovery_t, sta)
#define FCJ_IP_SIZE		sizeof(ip_recovery_t)
#define FCJ_PN_PER_KEY		(FCJ_PAYLOAD / sizeof(uint64_t))
#define FCJ_N_PN		((MAX_RECOVERY_STA + FCJ_PN_PER_KEY - 1) / FCJ_PN_PER_KEY)
#define FCJ_N_IP		((FCJ_IP_SIZE + FCJ_PAYLOAD - 1) / FCJ_PAYLOAD)
#define FCJ_N_HDR		((FCJ_HDR_SIZE + FCJ_PAYLOAD - 1) / FCJ_PAYLOAD)
#define FCJ_K_PN		MAX_RECOVERY_STA
#define FCJ_K_IP		(FCJ_K_PN + FCJ_N_PN)
#define FCJ_K_HDR		(FCJ_K_IP + FCJ_N_IP)
#define FCJ_NKEYS		(FCJ_K_HDR + FCJ_N_HDR)
/* the fewest blocks the keys fit in (fcj_reclaim: nkeys < (nblk - 2) * EPB) */
#define FCJ_MIN_BLOCKS		(FCJ_NKEYS / FCJ_EPB + 3)

_Static_assert(FCJ_STA_SIZE + sizeof(uint64_t) == sizeof(recovery_sta_config_t),
	       "fast connect journal: tx_pn is the last of a station");
_Static_assert(FCJ_STA_SIZE <= FCJ_PAYLOAD, "fast connect journal: a station in an entry");
_Static_assert(offsetof(ap_recovery_t, num_sta) + sizeof(uint16_t) <= FCJ_PAYLOAD,
	       "fast connect journal: num_sta in the first header key");

static uint8_t fcj_key_len(uint16_t key)
{
	uint32_t off;

	if (key < FCJ_K_PN)
		return FCJ_STA_SIZE;
	if (key < FCJ_K_IP) {
		off = (key - FCJ_K_PN) * FCJ_PN_PER_KEY;
		return (uint8_t)(FCJ_MIN(FCJ_PN_PER_KEY, MAX_RECOVERY_STA - off) * sizeof(uint64_t));
	}
	if (key < FCJ_K_HDR) {
		off = (key - FCJ_K_IP) * FCJ_PAYLOAD;
		return (uint8_t)FCJ_MIN(FCJ_PAYLOAD, FCJ_IP_SIZE - off);
	}
	off = (key - FCJ_K_HDR) * FCJ_PAYLOAD;
	return (uint8_t)FCJ_MIN(FCJ_PAYLOAD, FCJ_HDR_SIZE - off);
}

/* what the key holds now */
static void fcj_key_get(uint16_t key, uint8_t *c)
{
	ap_recovery_t *ap = fcj_rec_ap();
	uint8_t len = fcj_key_len(key);

	memset(c, 0, len);
	if (key < FCJ_K_PN) {
		if (ap && ap->sta[key].aid)
			memcpy(c, &ap->sta[key], FCJ_STA_SIZE);
	} else if (key < FCJ_K_IP) {
		uint32_t first = (key - FCJ_K_PN) * FCJ_PN_PER_KEY;

		for (uint32_t i = 0; ap && i < len / sizeof(uint64_t); i++) {
			if (ap->sta[first + i].aid)
				memcpy(c + i * sizeof(uint64_t), &ap->sta[first + i].tx_pn,
				       sizeof(uint64_t));
		}
	} else if (key < FCJ_K_HDR) {
		memcpy(c, fcj_rec_ip() + (key - FCJ_K_IP) * FCJ_PAYLOAD, len);
	} else if (ap) {
		uint32_t off = (key - FCJ_K_HDR) * FCJ_PAYLOAD;

		memcpy(c, (uint8_t *)ap + off, len);
		if (off == 0)
			memset(c + offsetof(ap_recovery_t, num_sta), 0, sizeof(uint16_t));
	}
}

/* the SoftAP record as the journal has it; false: none (no header) */
static bool fcj_read_ap(struct fcj *j, ap_recovery_t *ap)
{
	uint8_t c[FCJ_PAYLOAD];
	bool hdr = false;

	for (uint16_t k = FCJ_K_HDR; k < FCJ_NKEYS; k++)
		hdr |= fcj_nonzero(j, k);
	if (!hdr)
		return false;
	memset(ap, 0, sizeof(*ap));
	for (uint16_t k = FCJ_K_HDR; k < FCJ_NKEYS; k++) {
		fcj_get(j, k, c);
		memcpy((uint8_t *)ap + (k - FCJ_K_HDR) * FCJ_PAYLOAD, c, fcj_key_len(k));
	}
	for (uint16_t k = 0; k < FCJ_K_PN; k++) {
		if (fcj_get(j, k, c) > 0)
			memcpy(&ap->sta[k], c, FCJ_STA_SIZE);
	}
	for (uint16_t k = FCJ_K_PN; k < FCJ_K_IP; k++) {
		uint32_t first = (k - FCJ_K_PN) * FCJ_PN_PER_KEY;

		fcj_get(j, k, c);
		for (uint32_t i = 0; i < fcj_key_len(k) / sizeof(uint64_t); i++)
			memcpy(&ap->sta[first + i].tx_pn, c + i * sizeof(uint64_t),
			       sizeof(uint64_t));
	}
	ap->num_sta = 0;
	for (int i = 0; i < MAX_RECOVERY_STA; i++) {
		if (ap->sta[i].aid)
			ap->num_sta++;
	}
	return true;
}

/* an IP key with a byte set */
static bool fcj_ip_nonzero(struct fcj *j)
{
	for (uint16_t k = FCJ_K_IP; k < FCJ_K_HDR; k++) {
		if (fcj_nonzero(j, k))
			return true;
	}
	return false;
}

/* the IP record as the journal has it into ip: 1 a byte set, 0 all zero
 * (no entry, or zero ones: ip zeroed) */
static int fcj_read_ip(struct fcj *j, uint8_t *ip)
{
	uint8_t c[FCJ_PAYLOAD];
	bool any = fcj_ip_nonzero(j);

	if (!any) {
		memset(ip, 0, FCJ_IP_SIZE);
		return 0;
	}
	for (uint16_t k = FCJ_K_IP; k < FCJ_K_HDR; k++) {
		fcj_get(j, k, c);
		memcpy(ip + (k - FCJ_K_IP) * FCJ_PAYLOAD, c, fcj_key_len(k));
	}
	return 1;
}

#endif /* SYSTEM_FC_JOURNAL_REC_H */
