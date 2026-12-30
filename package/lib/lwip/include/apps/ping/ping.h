#ifndef __PING_H__
#define __PING_H__

#ifdef __cplusplus
extern "C" {
#endif

#include "lwip/arch.h"
#include "lwip/ip_addr.h"
#include "arch/sys_arch.h"

/* PING_DEBUG: Disable debugging for PING.*/
#define PING_DEBUG     LWIP_DBG_ON
#define PING6_DEBUG     LWIP_DBG_OFF

/** ping delay - in milliseconds */
#ifndef PING_DELAY_DEFAULT
#define PING_DELAY_UNIT     1000  /* ms */
#define PING_DELAY_DEFAULT     1 * PING_DELAY_UNIT
#endif

#ifndef PING_DATA_SIZE
#define PING_DATA_SIZE     32
#endif

/* IPv4 total length minus the minimum IP and ICMP Echo headers. */
#define PING_MAX_DATA_SIZE     65507U

/* Keep the existing IPv6 limit and its static transmit buffer size. */
#define PING6_MAX_DATA_SIZE    1472U

#define PING_COUNT_DEFAULT     5

typedef struct _ping_parm ping_parm_t;
struct _ping_parm
{
	u32_t packet_size;
	u32_t interval;
	u32_t target_count;
	u32_t time;
	u32_t count;
	u32_t success;
	u32_t total_delay;
	u32_t time_delay;
	u16_t seq_num;
	u16_t id;
	volatile u8_t force_stop;
	u8_t stop_on_success;
	sys_thread_t ping_thread;
	ip_addr_t addr;
	ping_parm_t* next;
	/* The target as typed when it is a hostname, else empty. addr stays
	 * "any" until ping_host_thread() has resolved it. */
	char hostname[DNS_MAX_NAME_LENGTH];
};

void ping_thread(void *arg);
void ping6_thread(void *arg);
void ping_host_thread(void *arg);

#ifdef __cplusplus
}
#endif

#endif /* __PING_H__ */
