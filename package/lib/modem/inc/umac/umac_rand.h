#ifndef UMAC_RAND_H
#define UMAC_RAND_H

#include <stdint.h>

/*
 * The MAC's generator of the random delays and choices that must differ from
 * node to node (the active-scan spread, the probe response spread; the SDK's
 * nrc_wifi_rand()). Seeded at the first draw from both interfaces' MACs, the
 * RTC and the TSF, and stirred with the TSF at every draw: nodes powered up
 * together do not draw related sequences. Any context once seeded.
 */
uint32_t umac_rand(void);
/* the caller's own variation (a boot counter, say) mixed in; task context */
void umac_rand_seed(uint32_t salt);

#endif /* UMAC_RAND_H */
