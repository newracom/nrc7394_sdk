#ifndef UMAC_SCAN_SPREAD_H
#define UMAC_SCAN_SPREAD_H

/*
 * Active-scan spread, scanner side. The pure parts - channel order rotation, the
 * probe offset draw and the tries transitions - live here, free of MAC
 * headers, so they can be built on a host for tests (as presp_prob()).
 */
#include <stdint.h>
#include <stdbool.h>
#include "umac_presp_policy.h"	/* tries IE layout, PRESP_TRIES_MAX */

/*
 * Default per-channel dwell of a spread (active) scan, by channel width. The
 * probe goes out at U(0, d/2) after the channel switch and the responder
 * waits U(0, D_r), D_r = d/2 - 20 ms (presp_reply_window_ms()), so the reply
 * has to fit in the rest of the dwell. The switch itself takes ~5 ms
 * (umac_scan_set_channel()) before the offset timer is armed:
 *   1 MHz: 150 + 130 + 8 (150 B MCS10) = 288 <= 300 - 5   (7 ms spare)
 *   2 MHz: 125 + 105 + 2 (MCS0)        = 232 <= 250 - 5   (13 ms spare)
 *   4 MHz: 100 +  80 + 2 (MCS0)        = 182 <= 200 - 5   (13 ms spare)
 * A shorter dwell than these (a request's active_dwell_ms or
 * umac_scan_spread_set_dwell()) cuts the tail of the responders' window.
 */
#define SCAN_SPREAD_DWELL_1M_MS		300
#define SCAN_SPREAD_DWELL_2M_MS		250
#define SCAN_SPREAD_DWELL_4M_MS		200
#define SCAN_SPREAD_DWELL_MIN_MS	20
#define SCAN_SPREAD_DWELL_MAX_MS	2000

/* a request's spread flags (struct scan_spread_req.flags) */
#define SCAN_SPREAD_F_ON		0x01	/* rotate, offset, active dwell, tries IE */
#define SCAN_SPREAD_F_NO_PROBE_OFFSET	0x02	/* with ON: the probe as a channel starts */

/* One scan request's spread parameters, consumed by the next scan start. */
struct scan_spread_req {
	uint32_t	start_delay_ms;		/* one-shot delay before the first channel */
	uint16_t	active_dwell_ms;	/* 0: the table above by channel width */
	/* scanned first, the rest rotates (0: none). The scan list's unit
	 * (non-S1G MHz): the supplicant sorts a freq= list in its own channel
	 * order, so "the first entry" is not the caller's first. */
	uint16_t	pin_freq;
	uint8_t		flags;			/* SCAN_SPREAD_F_* */
	uint8_t		ssid_len;		/* the scan this request is for (0: any) */
	uint8_t		ssid[32];
};

/* Move pin to ch[0], the others keep their order. false: pin not in ch. */
static inline bool scan_spread_pin(uint16_t *ch, uint8_t n, uint16_t pin)
{
	uint8_t i;

	if (!pin)
		return false;
	for (i = 0; i < n && ch[i] != pin; i++)
		;
	if (i == n)
		return false;
	for (; i > 0; i--)
		ch[i] = ch[i - 1];
	ch[0] = pin;
	return true;
}

/*
 * Start of the rotated channel order: the scan visits list[(r + i) % n]. With
 * pin_first, list[0] stays first and the rest rotates: r in [1, n-1] (r = 1
 * is the order as requested), else r in [0, n-1].
 */
static inline uint8_t scan_spread_rot_start(uint32_t rnd, uint8_t n, bool pin_first)
{
	if (pin_first)
		return n > 2 ? (uint8_t)(1 + rnd % (n - 1)) : (n > 1 ? 1 : 0);
	return n > 1 ? (uint8_t)(rnd % n) : 0;
}

static inline void scan_spread_reverse(uint16_t *a, uint8_t lo, uint8_t hi)
{
	while (lo < hi) {
		uint16_t t = a[lo];

		a[lo++] = a[hi];
		a[hi--] = t;
	}
}

/* Rotate ch[0..n-1] in place so that ch[start] comes first (start from
 * scan_spread_rot_start(); with pin_first ch[0] stays and ch[start] follows). */
static inline void scan_spread_rotate(uint16_t *ch, uint8_t n, uint8_t start, bool pin_first)
{
	uint8_t base = pin_first ? 1 : 0;

	if (n < base + 2 || start <= base || start >= n)
		return;
	/* rotate ch[base..n-1] left by start - base: three reversals */
	scan_spread_reverse(ch, base, start - 1);
	scan_spread_reverse(ch, start, n - 1);
	scan_spread_reverse(ch, base, n - 1);
}

/* Probe offset after the channel switch: U(0, dwell/2) ms. */
static inline uint32_t scan_spread_offset_ms(uint32_t rnd, uint32_t dwell_ms)
{
	return rnd % (dwell_ms / 2 + 1);
}

/*
 * tries: consecutive spread scans that sent a probe for the SSID and heard
 * no probe response of it. A response (any time) or an association resets
 * it; a scan that sent nothing leaves it.
 */
static inline uint8_t scan_tries_after_scan(uint8_t tries, bool probe_sent, bool resp_seen)
{
	if (resp_seen)
		return 0;
	if (!probe_sent)
		return tries;
	return tries < PRESP_TRIES_MAX ? (uint8_t)(tries + 1) : PRESP_TRIES_MAX;
}

#endif /* UMAC_SCAN_SPREAD_H */
