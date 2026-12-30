#ifndef NRC_DRBG_H
#define NRC_DRBG_H

#include <stddef.h>
#include <stdint.h>

#define NRC_DRBG_MAX_REQUEST       1024u
#define NRC_DRBG_RESEED_INTERVAL   4096u

enum nrc_drbg_result {
	NRC_DRBG_SUCCESS = 0,
	NRC_DRBG_INVALID = -1,
	NRC_DRBG_CONTEXT_INVALID = -2,
	NRC_DRBG_LOCK_FAILED = -3,
	NRC_DRBG_ENTROPY_FAILED = -4,
	NRC_DRBG_GENERATE_FAILED = -5,
};

/* These APIs are task-context only and may block while collecting entropy. */
int nrc_drbg_init(void);
int nrc_drbg_get(uint8_t *output, size_t output_len);
int nrc_drbg_reseed(void);

#endif /* NRC_DRBG_H */
