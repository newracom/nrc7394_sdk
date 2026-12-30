#ifndef NRC_BIGNUM_MONT_NRC_H
#define NRC_BIGNUM_MONT_NRC_H
#include <stddef.h>
#include <stdint.h>

#if defined(NRC7394) && defined(INCLUDE_HW_SECURITY_ACC_BN) && \
	!defined(INCLUDE_HW_SECURITY_ACC_SHA)
#define NRC_BIGNUM_MONT_HW_ENABLED

int nrc_bn_session_lock(void);
void nrc_bn_session_unlock(int *locked);
#define NRC_BN_SESSION_GUARD() \
	int nrc_bn_guard __attribute__((cleanup(nrc_bn_session_unlock))) = nrc_bn_session_lock()

struct nrc_mont_session;
struct nrc_mont_session *nrc_mont_session_begin(const uint32_t *n, size_t words);
void nrc_mont_session_end(struct nrc_mont_session **session);
int nrc_mont_try(uint32_t *x, const uint32_t *a, const uint32_t *b,
	size_t b_words, const uint32_t *n, size_t words);
#else
#define NRC_BN_SESSION_GUARD()
#endif
#endif
