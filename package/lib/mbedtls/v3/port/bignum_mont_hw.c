/*
 *  Montgomery multiplication on 512-bit hardware products
 *
 *  Copyright (c) 2026 Newracom Inc. All rights reserved.
 *  SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-or-later
 */
/* NRC radix-2^512 Montgomery multiplication.
 * Operand-dependent arithmetic uses fixed bounds; callback timing still needs
 * target validation. Preserve the original RSA/exponentiation protections.
 */
#include "bignum_mont_hw.h"
#include <string.h>

void nrc_mont_clear(nrc_mont_ctx *ctx)
{
	volatile unsigned char *p = (volatile unsigned char *)ctx;
	size_t i;
	for (i = 0; i < sizeof(*ctx); i++)
		p[i] = 0;
}

int nrc_mont_prepare(nrc_mont_ctx *ctx, const uint32_t *n, size_t words,
	nrc_mul512_fn multiply, void *multiply_ctx)
{
	uint32_t inverse[16] = {0}, correction[16], product[32];
	uint32_t x = 1;
	size_t i, width;
	uint64_t carry, value;
	if (!ctx || !n || !multiply || (words != 16 && words != 32 && words != 64) || !(n[0] & 1u))
		return NRC_MONT_INVALID;
	nrc_mont_clear(ctx);
	memcpy(ctx->modulus, n, words * sizeof(*n));
	ctx->multiply = multiply;
	ctx->multiply_ctx = multiply_ctx;
	/* Newton lift: x <- x*(2-n*x), doubling the correct bits each round. */
	for (i = 0; i < 5; i++)
		x *= 2u - n[0] * x;
	inverse[0] = x;
	for (width = 2; width <= 16; width *= 2) {
		if (multiply(multiply_ctx, product, ctx->modulus, inverse))
			goto failed;
		memset(correction, 0, sizeof(correction));
		carry = 3; /* ~product + 3 == 2 - product (mod 2^(32*width)). */
		for (i = 0; i < width; i++) {
			value = (uint64_t)(~product[i]) + carry;
			correction[i] = (uint32_t)value;
			carry = value >> 32;
		}
		if (multiply(multiply_ctx, product, inverse, correction))
			goto failed;
		memcpy(inverse, product, width * sizeof(*inverse));
	}
	carry = 1;
	for (i = 0; i < 16; i++) {
		value = (uint64_t)(~inverse[i]) + carry;
		ctx->negative_inverse[i] = (uint32_t)value;
		carry = value >> 32;
	}
	ctx->words = words;
	/* Setup temporaries can contain private modulus-derived values. */
	for (i = 0; i < 16; i++) {
		((volatile uint32_t *)inverse)[i] = 0;
		((volatile uint32_t *)correction)[i] = 0;
	}
	for (i = 0; i < 32; i++)
		((volatile uint32_t *)product)[i] = 0;
	return NRC_MONT_OK;
failed:
	nrc_mont_clear(ctx);
	for (i = 0; i < 16; i++) {
		((volatile uint32_t *)inverse)[i] = 0;
		((volatile uint32_t *)correction)[i] = 0;
	}
	for (i = 0; i < 32; i++)
		((volatile uint32_t *)product)[i] = 0;
	return NRC_MONT_HW_FAILED;
}

static void add_product(uint32_t *t, size_t total, size_t offset, const uint32_t *p)
{
	size_t j;
	uint64_t value, carry = 0;
	for (j = 0; j < 32; j++) {
		value = (uint64_t)t[offset + j] + p[j] + carry;
		t[offset + j] = (uint32_t)value;
		carry = value >> 32;
	}
	/* Fixed carry propagation bounds; no early exit depending on operand. */
	for (j = offset + 32; j < total; j++) {
		value = (uint64_t)t[j] + carry;
		t[j] = (uint32_t)value;
		carry = value >> 32;
	}
}

int nrc_mont_multiply(const nrc_mont_ctx *ctx, uint32_t *x, const uint32_t *a,
	const uint32_t *b, size_t b_words, nrc_mont_scratch *s)
{
	size_t n, i, j, count;
	uint64_t diff, borrow = 0;
	uint32_t mask;
	if (!ctx || !x || !a || !b || !s || !ctx->multiply ||
	    (ctx->words != 16 && ctx->words != 32 && ctx->words != 64) ||
	    !b_words || b_words > ctx->words)
		return NRC_MONT_INVALID;
	n = ctx->words;
	memset(s->t, 0, (2 * n + 1) * sizeof(*s->t));
	for (i = 0; i < n; i += 16) {
		for (j = 0; j < n; j += 16) {
			count = b_words > j ? b_words - j : 0;
			if (count > 16)
				count = 16;
			memset(s->padded_b, 0, sizeof(s->padded_b));
			if (count)
				memcpy(s->padded_b, b + j, count * sizeof(*b));
			if (ctx->multiply(ctx->multiply_ctx, s->product, a + i, s->padded_b))
				return NRC_MONT_HW_FAILED;
			add_product(s->t, 2 * n + 1, i + j, s->product);
		}
	}
	/* q = low512(T_i * -N^-1), then T += q*N*2^(32*i).
	 * Each round cancels the next 512 low bits exactly. */
	for (i = 0; i < n; i += 16) {
		if (ctx->multiply(ctx->multiply_ctx, s->product, s->t + i, ctx->negative_inverse))
			return NRC_MONT_HW_FAILED;
		memcpy(s->quotient, s->product, sizeof(s->quotient));
		for (j = 0; j < n; j += 16) {
			if (ctx->multiply(ctx->multiply_ctx, s->product, s->quotient, ctx->modulus + j))
				return NRC_MONT_HW_FAILED;
			add_product(s->t, 2 * n + 1, i + j, s->product);
		}
	}
	/* For canonical inputs T/R < 2*N. Subtract once and select without
	 * an operand-dependent branch, accounting for the top carry word. */
	for (i = 0; i < n; i++) {
		diff = (uint64_t)s->t[n + i] - ctx->modulus[i] - borrow;
		s->result[i] = (uint32_t)diff;
		borrow = diff >> 63;
	}
	mask = 0u - (s->t[2 * n] | (1u ^ (uint32_t)borrow));
	for (i = 0; i < n; i++)
		x[i] = (s->result[i] & mask) | (s->t[n + i] & ~mask);
	return NRC_MONT_OK;
}
