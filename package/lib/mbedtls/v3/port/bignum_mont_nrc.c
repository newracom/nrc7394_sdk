/*
 *  NRC7394 Montgomery backend for the bignum port
 *
 *  Copyright (c) 2026 Newracom Inc. All rights reserved.
 *  SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-or-later
 */
/* NRC7394 Montgomery backend. All BN port users must use the
 * same recursive session lock, including the complete ECP ready/start/done
 * sequence. Interrupts remain enabled between individual 512-bit products. */
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <string.h>
#include "drv_sec.h"
#include "mbedtls/platform.h"
#include "mbedtls/platform_util.h"
#include "bignum_mont_hw.h"
#include "bignum_mont_nrc.h"

static int nrc_bn_mul512_exclusive(void *unused, uint32_t out[32],
	const uint32_t a[16], const uint32_t b[16])
{
	int ret = NRC_MONT_HW_FAILED;
	(void)unused;
	taskENTER_CRITICAL();
	if (bignum_is_busy())
		goto done;
	if (bignum_clear_op(BIGNUM_OPA_CLR | BIGNUM_OPB_CLR | BIGNUM_OPN_CLR) ||
	    bignum_opA32(a, 0, 16) || bignum_opB32(b, 0, 16) ||
	    bignum_configure(BIGNUM_MODE_MUL) || bignum_start())
		goto abort;
	if (!bignum_is_done())
		goto abort;
	if (bignum_get32_result(out, 32))
		goto abort;
	ret = NRC_MONT_OK;
	goto done;
abort:
	bignum_abort();
done:
	taskEXIT_CRITICAL();
	return ret;
}

static StaticSemaphore_t bn_mutex_storage;
static SemaphoreHandle_t bn_mutex;
struct nrc_mont_session {
	nrc_mont_ctx ctx;
	nrc_mont_scratch scratch;
	const uint32_t *modulus;
	TaskHandle_t owner;
	struct nrc_mont_session *previous;
};
static struct nrc_mont_session *active;
#if defined(INCLUDE_ECP_FAST)
static TaskHandle_t bn_owner;
static UBaseType_t bn_depth;
#endif

int nrc_bn_session_lock(void)
{
	/* Before the scheduler starts, existing BN calls have exclusive access. */
	if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED)
		return 0;
#if defined(INCLUDE_ECP_FAST)
	/* Owner re-entry skips the mutex; only the owner writes bn_owner. */
	if (bn_owner == xTaskGetCurrentTaskHandle()) {
		bn_depth++;
		return 1;
	}
#endif
	/* Initialization is allocation-free and cannot race another task. */
	taskENTER_CRITICAL();
	if (!bn_mutex)
		bn_mutex = xSemaphoreCreateRecursiveMutexStatic(&bn_mutex_storage);
	taskEXIT_CRITICAL();
	configASSERT(bn_mutex);
	BaseType_t taken = xSemaphoreTakeRecursive(bn_mutex, portMAX_DELAY);
	configASSERT(taken == pdTRUE);
#if defined(INCLUDE_ECP_FAST)
	bn_owner = xTaskGetCurrentTaskHandle();
	bn_depth = 1;
#endif
	return taken == pdTRUE;
}

void nrc_bn_session_unlock(int *locked)
{
	if (*locked) {
#if defined(INCLUDE_ECP_FAST)
		if (--bn_depth != 0) {
			*locked = 0;
			return;
		}
		bn_owner = NULL;
#endif
		BaseType_t given = xSemaphoreGiveRecursive(bn_mutex);
		configASSERT(given == pdTRUE);
		*locked = 0;
	}
}

struct nrc_mont_session *nrc_mont_session_begin(const uint32_t *n, size_t words)
{
	struct nrc_mont_session *s;
	int locked;
	if ((words != 32 && words != 64) || !(n[0] & 1) ||
	    xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED)
		return NULL;
	s = mbedtls_calloc(1, sizeof(*s));
	if (!s)
		return NULL; /* Original software exponentiation remains available. */
	locked = nrc_bn_session_lock();
	if (!locked) {
		mbedtls_free(s);
		return NULL;
	}
	if (nrc_mont_prepare(&s->ctx, n, words, nrc_bn_mul512_exclusive, NULL)) {
		mbedtls_platform_zeroize(s, sizeof(*s));
		mbedtls_free(s);
		nrc_bn_session_unlock(&locked);
		return NULL;
	}
	s->modulus = n;
	s->owner = xTaskGetCurrentTaskHandle();
	s->previous = active;
	active = s;
	return s;
}

void nrc_mont_session_end(struct nrc_mont_session **session)
{
	struct nrc_mont_session *s = *session;
	int locked = 1;
	if (!s)
		return;
	active = s->previous;
	/* Overwrite the operand/result registers before releasing ownership. */
	memset(s->scratch.padded_b, 0, sizeof(s->scratch.padded_b));
	(void)nrc_bn_mul512_exclusive(NULL, s->scratch.product,
		s->scratch.padded_b, s->scratch.padded_b);
	/* The cached modulus may be a private RSA prime. Never retain it. */
	mbedtls_platform_zeroize(s, sizeof(*s));
	mbedtls_free(s);
	*session = NULL;
	nrc_bn_session_unlock(&locked);
}

int nrc_mont_try(uint32_t *x, const uint32_t *a, const uint32_t *b,
	size_t b_words, const uint32_t *n, size_t words)
{
	NRC_BN_SESSION_GUARD();
	if (!nrc_bn_guard)
		return 0;
	struct nrc_mont_session *s = active;
	if (!s || s->owner != xTaskGetCurrentTaskHandle() ||
	    s->modulus != n || s->ctx.words != words)
		return 0;
	if (nrc_mont_multiply(&s->ctx, x, a, b, b_words, &s->scratch)) {
		return 0; /* X and all inputs are intact, so software can retry. */
	}
	return 1;
}
