#ifndef NRC_ENTROPY_H
#define NRC_ENTROPY_H

#include <stdint.h>

#define NRC_PLATFORM_ENTROPY_SIZE 32u

enum nrc_entropy_result {
	NRC_ENTROPY_SUCCESS = 0,
	NRC_ENTROPY_INVALID = -1,
	NRC_ENTROPY_SOURCE_FAILED = -2,
	NRC_ENTROPY_HEALTH_FAILED = -3,
	NRC_ENTROPY_CONDITION_FAILED = -4,
};

struct nrc_entropy_health_stats {
	uint16_t rct_max;
	uint16_t apt_max;
};

int nrc_platform_entropy_get(uint8_t output[NRC_PLATFORM_ENTROPY_SIZE],
	struct nrc_entropy_health_stats *stats);

#if defined(CONFIG_IS1090_RAW_ENTROPY_DIAG)
int nrc_platform_entropy_self_test(void);
#endif

#endif /* NRC_ENTROPY_H */
