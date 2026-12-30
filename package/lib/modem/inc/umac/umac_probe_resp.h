#ifndef UMAC_PROBE_RESP_H
#define UMAC_PROBE_RESP_H
#include "umac_presp_policy.h"
#if defined(INCLUDE_UMAC_PRESP)
#include "protocol.h"

#define UMAC_NDP_FRAME_PROBE_REQ_TYPE	7

int umac_presp_offl_process(GenericMacHeader *gmh, struct _SYS_BUF *buffer,
                            bool ndp_enable);
void umac_presp_offl_update(uint8_t* frame, uint16_t len);
void umac_presp_offl_refresh(const uint8_t *frame, uint16_t len);
void umac_presp_start();
void umac_presp_stop();
int umac_presp_set_policy(const struct presp_policy *policy);
void umac_presp_get_policy(struct presp_policy *policy);
#else
static inline int umac_presp_offl_process(GenericMacHeader *gmh,
                                    struct _SYS_BUF *buffer, bool ndp_enable)
{
    return 0;
}
static inline void umac_presp_offl_update(uint8_t* frame, uint16_t len) {}
static inline void umac_presp_offl_refresh(const uint8_t *frame, uint16_t len) {}
static inline void umac_presp_start() {}
static inline void umac_presp_stop() {}
static inline int umac_presp_set_policy(const struct presp_policy *policy)
{
    return -1;
}
static inline void umac_presp_get_policy(struct presp_policy *policy)
{
    /* every field defined, not only the mode */
    *policy = (struct presp_policy){ .mode = PRESP_MODE_LEGACY };
}

#endif /* defined(INCLUDE_UMAC_PRESP) */
#endif /* UMAC_PROBE_RESP_h */
