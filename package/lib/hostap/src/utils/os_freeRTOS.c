/*
 * wpa_supplicant/hostapd / Empty OS specific functions
 * Copyright (c) 2005-2006, Jouni Malinen <j@w1.fi>
 *
 * This software may be distributed under the terms of the BSD license.
 * See README for more details.
 *
 * This file can be used as a starting point when adding a new OS target. The
 * functions here do not really work as-is since they are just empty or only
 * return an error value. os_internal.c can be used as another starting point
 * or reference since it has example implementation of many of these functions.
 */

#include "includes.h"
#include "os.h"
#include <FreeRTOS.h>
#include <timers.h>
#include "system_common.h"
#include "system_modem_api.h"
#if defined(CONFIG_NRC_PLATFORM_ENTROPY)
#include "nrc_drbg.h"
#endif

extern void *pvPortMalloc2( size_t xWantedSize, uint32_t extra );

void os_sleep(os_time_t sec, os_time_t usec)
{
	vTaskDelay(pdMS_TO_TICKS(sec * 1000 + (usec+1) / 1000));
}

/*
 * Uptime in milliseconds that keeps counting across the 32-bit tick wrap
 * (2^32 ticks, 49.7 days at 1 kHz). The kernel's overflow count supplies the
 * upper 32 bits. The tick interrupt is masked while both counters are read so
 * they come from the same tick. The FROM_ISR mask is used instead of
 * taskENTER_CRITICAL() so that a caller in an ISR or inside a
 * system_irq_save() section does not get interrupts unmasked on return.
 */
static uint64_t os_uptime_ms(void)
{
	TimeOut_t now;
	UBaseType_t mask;
	uint64_t ticks;

	mask = portSET_INTERRUPT_MASK_FROM_ISR();
	vTaskInternalSetTimeOutState(&now);
	portCLEAR_INTERRUPT_MASK_FROM_ISR(mask);

	ticks = ((uint64_t)(uint32_t)now.xOverflowCount << 32) |
		(uint32_t)now.xTimeOnEntering;

	return ticks * (1000 / configTICK_RATE_HZ);
}

int os_get_time(struct os_time *t)
{
	uint64_t ms = os_uptime_ms();
	uint64_t sec = ms / 1000;

	/* At ms = 998 -> sec = 0, usec = 998000 */
	t->sec = (os_time_t)sec;
	t->usec = (os_time_t)(ms - sec * 1000) * 1000;

	return 0;
}

void * os_memdup(const void *src, size_t len)
{
	void *r = NULL;
	register size_t result = 0;
#if defined(INCLUDE_BUF_TRACKER)
#if (__arm__)
	__asm volatile ("MOV %0, LR\n" : "=r" (result) );
#endif
#endif

	r= pvPortMalloc2(len, result);

	if (r && src)
		os_memcpy(r, src, len);
	return r;
}


int os_get_reltime(struct os_reltime *t)
{
	/* os_get_time() already returns monotonic uptime that survives the
	 * tick wrap, so eloop timeouts and age checks can use it directly. */
	struct os_time cur;
	os_get_time(&cur);
	t->sec = cur.sec;
	t->usec = cur.usec;
	return 0;
}

int os_mktime(int year, int month, int day, int hour, int min, int sec,
	      os_time_t *t)
{
	return -1;
}

int os_gmtime(os_time_t t, struct os_tm *tm)
{
	return -1;
}

int os_daemonize(const char *pid_file)
{
	return -1;
}

void os_daemonize_terminate(const char *pid_file)
{
}

int os_get_random(unsigned char *buf, size_t len)
{
#if defined(CONFIG_NRC_PLATFORM_ENTROPY)
	/* Keys and nonces come from here: platform DRBG, or fail. */
	size_t off, n;

	for (off = 0; off < len; off += n) {
		n = len - off > NRC_DRBG_MAX_REQUEST ?
			NRC_DRBG_MAX_REQUEST : len - off;
		if (nrc_drbg_get(buf + off, n) != NRC_DRBG_SUCCESS) {
			os_memset(buf, 0, len);
			return -1;
		}
	}
#else
	int i;
	for (i = 0 ;i < len; i++)
		buf[i] = os_random();
#endif
	return 0;
}

unsigned long os_random(void)
{
#if defined (NRC7291_SDK_DUAL_CM0) || defined (NRC7291_SDK_DUAL_CM3)
	return 0;
#else
	return lmac_get_tsf_l(0);
#endif
}

char * os_rel2abs_path(const char *rel_path)
{
	return NULL; /* strdup(rel_path) can be used here */
}

int os_program_init(void)
{
	return 0;
}

void os_parogram_deinit(void)
{
}

int os_setenv(const char *name, const char *value, int overwrite)
{
	return -1;
}

int os_unsetenv(const char *name)
{
	return -1;
}

char * os_readfile(const char *name, size_t *len)
{
	return NULL;
}

int os_fdatasync(FILE *stream)
{
	return 0;
}

void * __attribute__ ((noinline)) os_zalloc(size_t size)
{
	void *ptr = NULL;
	register size_t result = 0;
#if defined(INCLUDE_BUF_TRACKER)
#if (__arm__)
	__asm volatile ("MOV %0, LR\n" : "=r" (result) );
#endif
#endif

	ptr = pvPortMalloc2(size, result);
	if (ptr)
		os_memset(ptr, 0, size);
	return ptr;
}

#ifdef OS_NO_C_LIB_DEFINES
void * __attribute__ ((noinline)) os_malloc(size_t size)
{
	void* ptr = NULL;
	register size_t result = 0;
#if defined(INCLUDE_BUF_TRACKER)
#if (__arm__)
	__asm volatile ("MOV %0, LR\n" : "=r" (result) );
#endif
#endif

	ptr = pvPortMalloc2(size, result);

	return ptr;
}

void * os_realloc(void *ptr, size_t size)
{
	void *newPtr = NULL;
	register size_t result = 0;
#if defined(INCLUDE_BUF_TRACKER)
#if (__arm__)
	__asm volatile ("MOV %0, LR\n" : "=r" (result) );
#endif
#endif

	if (size == 0) {
		vPortFree(ptr);
		return NULL;
	}

	newPtr = pvPortMalloc2(size, result);
	if (newPtr) {
		if (ptr != NULL) {
			os_memcpy(newPtr, ptr, size);
			vPortFree(ptr);
		}
	}
	return newPtr;
}

void os_free(void *ptr)
{
	//system_printf("[wpa] free ptr=0x%x \n", ptr);
	vPortFree(ptr);
}

void * os_memcpy(void *dest, const void *src, size_t n)
{
	return memcpy(dest, src, n);
}

void * os_memmove(void *dest, const void *src, size_t n)
{
	return memmove(dest, src, n);
}

void * os_memset(void *s, int c, size_t n)
{
	return memset(s, c, n);
}

int os_memcmp(const void *s1, const void *s2, size_t n)
{
	return memcmp(s1, s2, n);
}

char * os_strdup(const char *s)
{
	char *dup = NULL;
	register size_t result = 0;
	size_t len;
#if defined(INCLUDE_BUF_TRACKER)
#if (__arm__)
	/* before the strlen() call overwrites LR; "memory" keeps it there */
	__asm volatile ("MOV %0, LR\n" : "=r" (result) : : "memory");
#endif
#endif

	len = strlen(s) + 1;
	dup= pvPortMalloc2(len, result);

	if (!dup)
		return NULL;

	return (char *) os_memcpy(dup, s, len);
}

size_t os_strlen(const char *s)
{
	return strlen(s);
}

int os_strcasecmp(const char *s1, const char *s2)
{
	/*
	 * Ignoring case is not required for main functionality, so just use
	 * the case sensitive version of the function.
	 */
	return os_strcmp(s1, s2);
}

int os_strncasecmp(const char *s1, const char *s2, size_t n)
{
	/*
	 * Ignoring case is not required for main functionality, so just use
	 * the case sensitive version of the function.
	 */
	return os_strncmp(s1, s2, n);
}

char * os_strchr(const char *s, int c)
{
	return strchr(s, c);
}

char * os_strrchr(const char *s, int c)
{
	return strrchr(s, c);
}

int os_strcmp(const char *s1, const char *s2)
{
	return strcmp(s1, s2);
}

int os_strncmp(const char *s1, const char *s2, size_t n)
{
	return strncmp(s1, s2, n);
}

char * os_strncpy(char *dest, const char *src, size_t n)
{
	return strncpy(dest, src, n);
}

size_t os_strlcpy(char *dest, const char *src, size_t size)
{
	return strlcpy(dest, src, size);
}

int os_memcmp_const(const void *a, const void *b, size_t len)
{
	return memcmp(a, b, len);
}

char * os_strstr(const char *haystack, const char *needle)
{
	return strstr(haystack, needle);
}

#endif /* OS_NO_C_LIB_DEFINES */

int os_exec(const char *program, const char *arg, int wait_completion)
{
	return -1;
}
