/* Channel manager - boot ACS + DCS arming (JIRA#MACSW-703, design v8) */
#ifndef __UMAC_CHMGR_H__
#define __UMAC_CHMGR_H__

#include "system_common.h"

enum chmgr_mode  { CHMGR_OFF = 0, CHMGR_AUTO = 1, CHMGR_MONITOR = 2 };
enum chmgr_state { CHMGR_DISABLED = 0, CHMGR_ARMED = 1, CHMGR_RUNNING = 2 };

#define CHMGR_MAX_CAND  26
#define CHMGR_MAX_EXCL  8
#define CHMGR_PROFILE_KEEP 0xFF  /* omitted: keep current */

extern uint8_t g_cm_log;         /* runtime measurement log gate */

/* sweep (self_config reuse) + pick + score retention; state -> ARMED */
int chmgr_arm(uint8_t mode, uint8_t profile, const char *cc, int pref_bw,
              int dwell_ms, const uint16_t *excl, uint8_t n_excl);
int chmgr_status_str(char *buf, int buf_len);
void chmgr_relay_rx(const uint8_t *mac);  /* RX: 4-addr frame from our STA */
int chmgr_status_param_str(char *buf, int buf_len);  /* profile params */
void chmgr_status_print(void);   /* UART console */
/* WIM hooks: AP beacon on/off -> DCS start/stop; channel set -> switch done */
void chmgr_on_beacon_enable(int vif_id, bool enable);
void chmgr_on_channel_set(uint16_t s1g_freq);
/* WDT recovery: restore the armed config from retention (no sweep) */
void chmgr_wdt_recover(void);
uint8_t chmgr_get_mode(void);
uint8_t chmgr_get_state(void);
uint16_t chmgr_get_pick_nons1g_ch(void);
#if defined(INCLUDE_STANDALONE)
uint16_t chmgr_get_pick_s1g(void);   /* picked S1G freq x10 (boot ACS) */
uint8_t  chmgr_get_pick_bw(void);    /* picked channel bw in MHz (1/2/4) */
#endif

#endif /* __UMAC_CHMGR_H__ */
