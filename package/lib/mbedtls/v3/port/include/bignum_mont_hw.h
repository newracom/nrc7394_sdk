/* NRC multi-precision Montgomery backend. */
#ifndef NRC_BIGNUM_MONT_HW_H
#define NRC_BIGNUM_MONT_HW_H
#include <stddef.h>
#include <stdint.h>

#define NRC_MONT_MAX_WORDS 64u
#define NRC_MONT_BLOCK_WORDS 16u
#define NRC_MONT_OK 0
#define NRC_MONT_INVALID -1
#define NRC_MONT_HW_FAILED -2

/* Full 512 x 512 -> 1024-bit product. Inputs/outputs use little-endian words.
 * The callback owns serialization and must finish/abort before returning. */
typedef int (*nrc_mul512_fn)(void *, uint32_t[32], const uint32_t[16], const uint32_t[16]);
typedef struct {
	uint32_t modulus[NRC_MONT_MAX_WORDS];
	uint32_t negative_inverse[NRC_MONT_BLOCK_WORDS];
	size_t words;
	nrc_mul512_fn multiply;
	void *multiply_ctx;
} nrc_mont_ctx;
typedef struct {
	uint32_t t[2u * NRC_MONT_MAX_WORDS + 1u];
	uint32_t product[32], quotient[16], padded_b[16];
	uint32_t result[NRC_MONT_MAX_WORDS];
} nrc_mont_scratch;

/* words is 16, 32 or 64, modulus odd; setup cost is per modulus. */
int nrc_mont_prepare(nrc_mont_ctx *, const uint32_t *, size_t, nrc_mul512_fn, void *);
/* Canonical A/B (< modulus); B has 1..words words. X may alias A or B.
 * On failure X and inputs remain unchanged. Scratch must not overlap inputs.
 * Computes A*B*2^(-32*words) mod modulus. No heap allocation. */
int nrc_mont_multiply(const nrc_mont_ctx *, uint32_t *, const uint32_t *,
	const uint32_t *, size_t, nrc_mont_scratch *);
void nrc_mont_clear(nrc_mont_ctx *);

#endif
