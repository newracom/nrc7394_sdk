/* DCS decision engine — portable core (no FW deps).
 * RAW-quieted symmetric measurement over all channels (operating one
 * included), top-M turn schedule, ambient-based C1.
 * Spec: nrc_dcs_design v8 §5. Integer-only (busy x0.1%). */
#ifndef __DCS_ENGINE_H__
#define __DCS_ENGINE_H__

#include <stdint.h>
#include <stdbool.h>

#define DCS_MAX_CAND   26

typedef struct {
	uint16_t s1g_freq;      /* x10 (e.g. 9125) */
	uint16_t proxy_freq;    /* mac80211 MHz */
	uint16_t ewma;          /* busy x10, 0..1000 */
	uint8_t  n_samples;     /* completed blocks (saturating) */
	uint8_t  fail_cnt;
	uint8_t  suspend_rounds;
	uint16_t acc;           /* block accumulator (busy sum) */
	uint8_t  acc_n;         /* slices accumulated */
} dcs_chan_t;

typedef enum {
	DCS_DISABLED, DCS_MONITOR, DCS_VERIFY, DCS_WAIT_SWITCH, DCS_HOLDDOWN
} dcs_state_t;

typedef struct {
	uint8_t  alpha;         /* 30 */
	uint16_t thresh;        /* 100 = 10.0%p */
	uint16_t cur_bad_min;   /* 100 = 10.0% (floor/margin over ambient) */
	uint8_t  streak_need;   /* 10 */
	uint8_t  verify_need;   /* 2: consecutive verify passes required */
	uint16_t holddown_s;    /* 60 */
	uint8_t  monitor_only;  /* 0 */
	uint8_t  slices;        /* block = slices x dwell (10 -> 300 ms) */
	uint8_t  vslices;       /* verify block reads (4 x 3 dwell = 360 ms) */
	uint8_t  topm_m;        /* top group size (8), 0 = full rotation */
	uint8_t  topm_min;      /* top-M active when n_cand >= this (10) */
	uint8_t  alpha_low;     /* EWMA weight for a low-group visit (0=alpha) */
	uint8_t  topm_low;      /* low-group visits per turn (1) */
} dcs_params_t;

struct dcs_ctx;

typedef struct {
	/* raise DCS_SWITCH_REQ (chmgrd->hostapd in product; simulated in sim) */
	void (*emit_switch)(struct dcs_ctx *ctx, uint8_t idx);
	/* optional log hook (may be NULL) */
	void (*log)(struct dcs_ctx *ctx, const char *fmt, ...);
} dcs_ops_t;

typedef struct dcs_ctx {
	dcs_state_t state;
	dcs_chan_t  cand[DCS_MAX_CAND];
	uint8_t     n_cand;
	uint8_t     cur_idx;           /* S_cur = cand[cur_idx].ewma (symmetric) */
	uint16_t    c1_eff;            /* effective C1 = max(cfg, ambient + cfg) */
	uint8_t     streak;
	uint8_t     verify_target;
	uint8_t     verify_pass_cnt;   /* consecutive verify passes so far */
	bool        verify_cur_due;    /* verify: measure current channel this step */
	uint16_t    v_acc;             /* verify block accumulator */
	uint8_t     v_n;
	uint32_t    holddown_until;    /* seconds (engine time) */
	uint32_t    now_s;             /* engine time, fed by caller */
	uint8_t     meas_since_eval;   /* reads this turn (blocks double eval) */
	/* top-M turn schedule */
	uint8_t     sched[DCS_MAX_CAND];
	uint8_t     sched_n, sched_i;
	uint8_t     low_rr;            /* low-group round-robin cursor */
	uint32_t    top_mask;          /* this turn's top group (bit per cand) */
	bool        pick_low;          /* last pick was a low-group visit */
	dcs_params_t p;
	const dcs_ops_t *ops;
	/* stats (visibility) */
	uint32_t    n_switch, n_veto, n_eval;
} dcs_ctx_t;

void dcs_init(dcs_ctx_t *ctx, const dcs_ops_t *ops,
              const uint16_t *s1g_freq_x10, const uint16_t *proxy_mhz,
              uint8_t n_cand, uint8_t cur_idx, const dcs_params_t *p);

/* which candidate the next excursion should measure (handles VERIFY);
 * returns 0xFF if none eligible */
uint8_t dcs_pick_next(dcs_ctx_t *ctx);

/* excursion result for candidate idx (ok=false -> measurement failure) */
void dcs_on_ocs_result(dcs_ctx_t *ctx, uint8_t idx, uint16_t busy_x10, bool ok);

/* CH_SWITCH completion / failure */
void dcs_on_switch_done(dcs_ctx_t *ctx, uint8_t new_idx);
void dcs_on_switch_fail(dcs_ctx_t *ctx);

/* advance engine clock (call once per simulated/real second) */
void dcs_second_tick(dcs_ctx_t *ctx);

/* ---- boot ACS (initial channel pick, cold boot only) ---- */
/* score: M-pass average busy (x0.1 %), n entries. Returns the start
 * channel index. Rule: argmin; ties (within 0.5 %p) spread by
 * bssid_hash. */
uint8_t dcs_boot_select(const uint16_t *score, uint8_t n, uint32_t bssid_hash);

/* seed candidate EWMAs from boot-ACS scores (n_samples=2: eligible
 * immediately) */
void dcs_seed(dcs_ctx_t *ctx, const uint16_t *score);
void dcs_reprofile(dcs_ctx_t *ctx, const dcs_params_t *p);

#endif
