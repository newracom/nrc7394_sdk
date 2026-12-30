#ifndef UMAC_PRESP_POLICY_H
#define UMAC_PRESP_POLICY_H

/*
 * Probe response offload policy (active-scan spread, AP side).
 * Kept free of MAC headers so presp_prob() can be built on a host for tests.
 */
#include <stdint.h>
#include <stdbool.h>

enum presp_mode {
	PRESP_MODE_LEGACY = 0,	/* pre-policy behaviour, unchanged */
	PRESP_MODE_ALWAYS = 1,	/* answer every accepted probe at once */
	PRESP_MODE_PROB   = 2,	/* directed at once, broadcast with p(tries) */
	PRESP_MODE_DIRECTED = 3,	/* directed at once, no broadcast reply */
	PRESP_MODE_MAX
};

struct presp_policy {
	uint8_t		mode;		/* enum presp_mode */
	uint8_t		k;		/* target responders per broadcast probe */
	uint16_t	n;		/* responders in range, 0 = unknown (p = 1) */
	uint8_t		growth;		/* p multiplier per unanswered round, >= 1 */
	uint8_t		t_full;		/* tries >= t_full -> p = 1, 0 = rule off */
	uint8_t		rate_cap;	/* broadcast responses per second, 0 = no cap */
	uint8_t		ssid_filter;	/* 1: no reply to a probe naming another SSID */
};

/* tries IE in a probe request: EID 221, len 5, OUI(3), type, tries(1); the
 * OUI and type are the application's (umac_scan_set_tries_ie()) */
#define PRESP_TRIES_IE_LEN		5
#define PRESP_TRIES_MAX			15

#define PRESP_PROB_ONE			65536u	/* Q16 fixed point 1.0 */

/* p = min(1, k/n * growth^tries) in Q16; n == 0 or tries >= t_full -> 1 */
static inline uint32_t presp_prob(uint16_t k, uint16_t n, uint8_t growth,
				  uint8_t tries, uint8_t t_full)
{
	uint32_t p;
	uint8_t i;

	if (n == 0 || (t_full && tries >= t_full))
		return PRESP_PROB_ONE;

	if (growth < 1)
		growth = 1;

	p = (uint32_t)(((uint64_t)k << 16) / n);
	/* p < 2^16 before each step and growth <= 255, so no overflow */
	for (i = 0; i < tries && p < PRESP_PROB_ONE; i++)
		p *= growth;

	return (p > PRESP_PROB_ONE) ? PRESP_PROB_ONE : p;
}

#endif /* UMAC_PRESP_POLICY_H */
