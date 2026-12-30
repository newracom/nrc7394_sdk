#ifndef __UTIL_TX_SUPPRESS_H__
#define __UTIL_TX_SUPPRESS_H__

#include "system.h"

enum voter_id {
    TX_SUPPRESS_VOTER_MIC,
    TX_SUPPRESS_VOTER_LBT,
    TX_SUPPRESS_VOTER_TWT,
    TX_SUPPRESS_VOTER_RAW,
    TX_SUPPRESS_VOTER_SELF_CONFIG,
    TX_SUPPRESS_VOTER_MANUAL,
    TX_SUPPRESS_VOTER_MAX
};

int util_tx_suppress(enum voter_id id, uint32_t duration);
int util_tx_suppress_mask(enum voter_id id, uint32_t mask, uint32_t duration);
void util_tx_suppress_print(void);
bool util_tx_suppress_active(void);
bool util_tx_suppress_voter_active(enum voter_id id);
bool util_tx_suppress_others_active(enum voter_id id);

#endif   /* __UTIL_TX_SUPPRESS_H__ */