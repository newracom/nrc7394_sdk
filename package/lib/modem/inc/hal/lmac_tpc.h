#ifndef HAL_LMAC_TPC_H
#define HAL_LMAC_TPC_H

/* ========================= Types ========================= */
typedef enum {
	TPC_STATE_NONE = 0,
	TPC_STATE_INIT,
	TPC_STATE_WAIT,
	TPC_STATE_READY,
	TPC_STATE_SET
} tpc_state_t;

typedef enum {
	TPC_DEBUG_NONE = 0,
	TPC_DEBUG_PWR1,	//1
	TPC_DEBUG_MCS1,	//2
	TPC_DEBUG_PWR2,	//3
	TPC_DEBUG_ERR,	//4
	TPC_DEBUG_SM,	//5
	TPC_DEBUG_ALL,	//6
} tpc_debug_t;

/* ========================= Config ========================= */
typedef struct {
	int		tx_min_dbm;
	int		tx_max_dbm;

	int		guard_db;
	int		drop_cap_db;		/* cap for drop (e.g., 10) */
	int		drop_bias_db;		/* +0 bias */

	/* Retry adjustments */
	int		step_up_db;		/* +3dB on retry>0 */
	int		step_down_db;		/* -1dB when stable */

	/* Thresholds */
	int		retry_limit;		/* HIGH RETRY: retry > retry_limit */
	uint8_t		down_ok_n;		/* N consecutive retry > 2 to go down */
#if defined(INCLUDE_TPC_THROTTLE)
	uint32_t	proc_min_us;		/* min gap between clean tx_done runs at floor */
#endif
	uint8_t		freeze_n;		/* block down for N TX_DONE after any UP */

	/* Repeat-failure gating before resetting to INIT */
	uint8_t		no_ack_reset_k;		/* NO ACK repeat K -> INIT */
	uint8_t		high_retry_reset_k;	/* HIGH RETRY repeat K -> INIT */

	uint8_t		target_mcs;		/* Target MCS: apply TPC when tx_mcs <= taregt_mcs */
	uint8_t		low_mcs_reset_k;	/* LOW MCS repeat K -> INIT */

	uint8_t		step_up_retry;

#if defined(INCLUDE_TPC_FEEDBACK_BY_COUNT)
	/* Periodic SNR refresh: trigger soft INIT after N tx_done in SET state */
	uint16_t	refresh_n;		/* 0 = disable */
#endif
} tpc_cfg_t;

/* ========================= State Machine Context ========================= */
typedef struct {
	tpc_state_t	state;

	/* Current applied TX power */
	int	current_txp_dbm;

	/* Candidate computed at WAIT->READY */
	bool	candidate_valid;
	int	candidate_txp_dbm;

	/* ACK/SNR bookkeeping */
	bool	ack_seen_in_wait;	/* to detect NO ACK when TX_DONE occurs */
	int	last_snr_db;

	/* Tracking counters */
	uint8_t	ok_streak;		/* consecutive retry==0 */
#if defined(INCLUDE_TPC_THROTTLE)
	uint32_t	last_proc_tsf;		/* throttle timestamp (TSF us) */
#endif
	uint8_t	freeze_down;		/* prevents down */

	/* Repeat-failure counters */
	uint8_t	no_ack_streak;
	uint8_t	high_retry_streak;

#if defined(INCLUDE_TPC_FEEDBACK_BY_COUNT)
	/* tx_done counter for periodic SNR refresh in SET state */
	uint16_t refresh_cnt;
#endif
} tpc_sm_t;

#if defined(INCLUDE_TPC_STATS)
/* ========================= Phase 1+2 Stats ========================= */
/* Reasons INIT was (re)entered */
typedef enum {
	TPC_INIT_REASON_INITIAL = 0,	/* lmac_tpc_sm_init() */
	TPC_INIT_REASON_NO_ACK,		/* RESET:no_ack */
	TPC_INIT_REASON_HIGH_RETRY,	/* RESET:high_retry */
#if defined(INCLUDE_TPC_FEEDBACK_BY_COUNT)
	TPC_INIT_REASON_REFRESH,	/* SET refresh_n tx_dones -> soft INIT */
#endif
	TPC_INIT_REASON_WAIT_NO_ACK,	/* WAIT->INIT by !ack_seen_in_wait */
	TPC_INIT_REASON_MAX
} tpc_init_reason_t;

/* Reasons _lmac_tpc_apply_txp[_max]() was called */
typedef enum {
	TPC_APPLY_REASON_CAND = 0,	/* SET:candidate, retry<=step_up_retry */
	TPC_APPLY_REASON_CAND_UP,	/* SET:candidate + step_up due to retry */
	TPC_APPLY_REASON_RETRY_UP,	/* SET:retry_only_up (no candidate) */
	TPC_APPLY_REASON_STABLE_DOWN,	/* SET:stable_down */
	TPC_APPLY_REASON_LOW_MCS,	/* LOW MCS apply_max */
	TPC_APPLY_REASON_RESET_NO_ACK,	/* RESET:no_ack apply_max */
	TPC_APPLY_REASON_RESET_HRETRY,	/* RESET:high_retry apply_max */
	TPC_APPLY_REASON_STABLE_KEEP,	/* SET:stable_keep */
	TPC_APPLY_REASON_MAX
} tpc_apply_reason_t;

typedef struct {
	/* --- Phase 1 --- */
	/* state machine */
	uint32_t state_enter_cnt[5];		/* indexed by tpc_state_t (0=NONE..4=SET) */
	uint32_t init_reason_cnt[TPC_INIT_REASON_MAX];

	/* tx_done */
	uint32_t txdone_cnt;			/* total tx_done events seen by SM */
	uint32_t retry_hist[5];			/* retry: 0,1,2,3,4+ */
	uint32_t no_ack_cnt;

	/* SNR feedback (normal BA) */
	uint32_t snr_sample_cnt;
	int32_t  snr_sum_db;
	int8_t   snr_min_db;
	int8_t   snr_max_db;
	int8_t   snr_last_db;

	/* --- Phase 2 — TX power tracking --- */
	/* Sampled once per tx_done in SET state. Applied = MIN(current_txp_dbm,
	 * BD[mcs]) so saving reflects actual emitted power (HW caps at BD). */
	uint32_t txp_n;
	int32_t  txp_sum_dbm;
	int8_t   txp_min;
	int8_t   txp_max;
	int8_t   txp_last;
	uint32_t txp_hist[31];			/* idx = dBm 0..30 */
	uint32_t floor_hit;			/* applied == tx_min_dbm */
	uint32_t ceil_hit;			/* applied == tx_max_dbm */
	int32_t  saving_sum_dbm;		/* Σ (BD[mcs] - applied) when applied < BD */

	/* Per-apply event counters */
	uint32_t apply_total;
	uint32_t apply_reason_cnt[TPC_APPLY_REASON_MAX];
} tpc_stats_t;
#endif /* INCLUDE_TPC_STATS */

void lmac_tpc_sm_init(int vif_id);
void lmac_tpc_sm_deinit();
bool lmac_tpc_sm_set_tpc_min_pwr(int vif_id, int min);
bool lmac_tpc_sm_on_tx_start_null(int vif_id, uint8_t mcs, uint8_t bw);
void lmac_tpc_sm_on_rx_ack_snr(int vif_id, int snr_db);
void lmac_tpc_sm_on_tx_done(int vif_id, uint8_t retry_count, bool no_ack, uint8_t mcs, bool robust);
#if defined(INCLUDE_TPC_STATS)
void lmac_tpc_stats_on_frame_done(uint8_t retry, bool no_ack);
#endif
void lmac_tpc_sm_on_set_ready(int cur_pwr);
void lmac_tpc_sm_on_set_dbug(uint8_t level);

#endif /* HAL_LMAC_TPC_H */

