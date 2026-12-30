/*
 *  Modular inversion for prime moduli on the NRC7394 HW multiplier
 *
 *  Copyright (c) 2026 Newracom Inc. All rights reserved.
 *  SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-or-later
 */
/*
 * Mbed TLS 3.6.5 replaced the ECP/ECDSA inversions with the constant-time
 * mbedtls_mpi_gcd_modinv_odd(), which is about 2x slower than the old
 * binary extended Euclid on the Cortex-M3. For a prime modulus P the
 * inverse is also A^(P-2) mod P (Fermat). With a fixed 4-bit window the
 * sequence of products depends only on P, which is public, and every
 * product goes to the HW multiplier through mbedtls_mpi_mul_mpi_mod_mpi().
 *
 * The result is checked (A * X == 1 mod P). When P is not prime, A has no
 * inverse, or P does not fit the HW (more than 16 limbs), the function
 * returns MBEDTLS_ERR_MPI_NOT_ACCEPTABLE and leaves X untouched, so the
 * caller can use its usual inversion instead.
 */
#include "config-nrc-basic.h"

#if defined(MBEDTLS_BIGNUM_C) && defined(INCLUDE_HW_SECURITY_ACC_BN) && \
    defined(INCLUDE_HW_SECURITY_ACC_BN_MUL_MOD)

#include "mbedtls/bignum.h"
#include "mbedtls/error.h"
#include "bignum_mont_nrc.h"

#define INV_WIN_BITS   4
#define INV_WIN_SIZE   (1 << INV_WIN_BITS)
#define INV_MAX_LIMBS  16 /* HW multiplier operand size */

static size_t used_limbs(const mbedtls_mpi *X)
{
    size_t n = X->n;

    while (n > 0 && X->p[n - 1] == 0) {
        n--;
    }
    return n;
}

int mbedtls_mpi_inv_mod_prime_hw(mbedtls_mpi *X, const mbedtls_mpi *A, const mbedtls_mpi *P)
{
    int ret;
    mbedtls_mpi W[INV_WIN_SIZE], T, R, E;
    size_t i, nbits, pos;
    unsigned int d;
    int started = 0;

    if (P->s < 0 || used_limbs(P) > INV_MAX_LIMBS || mbedtls_mpi_get_bit(P, 0) == 0 ||
        mbedtls_mpi_cmp_int(P, 3) < 0) {
        return MBEDTLS_ERR_MPI_NOT_ACCEPTABLE;
    }

    /* Hold the HW BN session for the whole exponentiation. */
    NRC_BN_SESSION_GUARD();

    for (i = 0; i < INV_WIN_SIZE; i++) {
        mbedtls_mpi_init(&W[i]);
    }
    mbedtls_mpi_init(&T); mbedtls_mpi_init(&R); mbedtls_mpi_init(&E);

    /* T = A mod P, E = P - 2 (public) */
    MBEDTLS_MPI_CHK(mbedtls_mpi_mod_mpi(&T, A, P));
    MBEDTLS_MPI_CHK(mbedtls_mpi_sub_int(&E, P, 2));

    /* W[i] = T^i for i = 1..15 */
    MBEDTLS_MPI_CHK(mbedtls_mpi_copy(&W[1], &T));
    for (i = 2; i < INV_WIN_SIZE; i++) {
        MBEDTLS_MPI_CHK(mbedtls_mpi_mul_mpi_mod_mpi(&W[i], &W[i - 1], &T, P));
    }

    /* Left-to-right fixed window over the bits of E. Branches depend on E
     * only; the top window holds the top bit of E, so it is not zero. */
    nbits = mbedtls_mpi_bitlen(&E);
    pos = ((nbits + INV_WIN_BITS - 1) / INV_WIN_BITS) * INV_WIN_BITS;
    for (;;) {
        pos -= INV_WIN_BITS;
        d = 0;
        for (i = INV_WIN_BITS; i > 0; i--) {
            d = (d << 1) | (unsigned int) mbedtls_mpi_get_bit(&E, pos + i - 1);
        }
        if (!started) {
            MBEDTLS_MPI_CHK(mbedtls_mpi_copy(&R, &W[d]));
            started = 1;
        } else {
            for (i = 0; i < INV_WIN_BITS; i++) {
                MBEDTLS_MPI_CHK(mbedtls_mpi_mul_mpi_mod_mpi(&R, &R, &R, P));
            }
            if (d != 0) {
                MBEDTLS_MPI_CHK(mbedtls_mpi_mul_mpi_mod_mpi(&R, &R, &W[d], P));
            }
        }
        if (pos == 0) {
            break;
        }
    }

    /* Check A * R == 1 (mod P); on failure leave X as it was. */
    MBEDTLS_MPI_CHK(mbedtls_mpi_mul_mpi_mod_mpi(&E, &R, &T, P));
    if (mbedtls_mpi_cmp_int(&E, 1) != 0) {
        ret = MBEDTLS_ERR_MPI_NOT_ACCEPTABLE;
        goto cleanup;
    }
    MBEDTLS_MPI_CHK(mbedtls_mpi_copy(X, &R));

cleanup:
    for (i = 0; i < INV_WIN_SIZE; i++) {
        mbedtls_mpi_free(&W[i]);
    }
    mbedtls_mpi_free(&T); mbedtls_mpi_free(&R); mbedtls_mpi_free(&E);
    return ret;
}

#endif /* MBEDTLS_BIGNUM_C && INCLUDE_HW_SECURITY_ACC_BN && INCLUDE_HW_SECURITY_ACC_BN_MUL_MOD */
