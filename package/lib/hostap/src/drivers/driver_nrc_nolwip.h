/*
 * Stand-ins for the lwIP port helpers, used when the image is built without an
 * IP stack (CONFIG_LWIP = n).
 *
 * A WSIO-only build carries application data in 802.11 frames and never brings
 * a netif up, so every one of these answers "there is no interface": local MAC
 * lookups fail, IP settings are ignored, and received 802.3 frames are dropped
 * by the caller instead of being handed to a stack.
 */

#ifndef __DRIVER_NRC_NOLWIP_H__
#define __DRIVER_NRC_NOLWIP_H__

#include <stdint.h>
#include <stdbool.h>

/*
 * nrc_lwip.h pulls these in for everyone who includes it; keep that true for
 * the build without it, since the callers use them for reasons unrelated to IP.
 */
#include "system.h"
#include "system_recovery.h"
#include "system_modem_api.h"

/*
 * The 802.3 entry points report their result with lwIP's error codes, so the
 * same values are kept here for a build without it.
 */
typedef int8_t err_t;

#define ERR_OK			0
#define ERR_MEM			-1
#define ERR_BUF			-2
#define ERR_TIMEOUT		-3
#define ERR_RTE			-4
#define ERR_INPROGRESS	-5
#define ERR_VAL			-6
#define ERR_WOULDBLOCK	-7
#define ERR_USE			-8
#define ERR_ALREADY		-9
#define ERR_ISCONN		-10
#define ERR_CONN		-11
#define ERR_IF			-12
#define ERR_ABRT		-13
#define ERR_RST			-14
#define ERR_CLSD		-15
#define ERR_ARG			-16

/*
 * The TX path reads the ToS byte out of an IPv4 packet to pick a QoS class.
 * lwIP normally declares this header; the layout is the one on the wire.
 */
struct ip_hdr {
	uint8_t  _v_hl;
	uint8_t  _tos;
	uint16_t _len;
	uint16_t _id;
	uint16_t _offset;
	uint8_t  _ttl;
	uint8_t  _proto;
	uint16_t _chksum;
	uint32_t src;
	uint32_t dest;
} __attribute__((packed));

#if defined(INCLUDE_WSIO_PORT)
/*
 * A build without lwIP still has to know its own MACs without a netif table
 * (every nrc7394 build has INCLUDE_WSIO_PORT, a WSIO relay or not):
 * driver_nrc_wsio_port.c matches the vifs' addresses. Its callers: the
 * 4-address RX path drops the echo of a group frame it sent up by its SA,
 * the 802.3 conversion drops a data frame whose SA is one of ours
 * (driver_nrc_rx.c), and a 4-address STA adds no route entry for its own
 * SA (driver_nrc_tx.c).
 */
int nrc_is_local_mac(uint8_t *addr);
#else
/* No netif exists, so no address is ever one of ours. */
static inline int nrc_is_local_mac(uint8_t *addr)
{
	(void)addr;
	return -1;
}
#endif

static inline void reset_ip_address(int vif_id)
{
	(void)vif_id;
}

static inline bool wifi_set_ip_info(uint8_t vif_id, void *ip_info)
{
	(void)vif_id; (void)ip_info;
	return false;
}

static inline bool wifi_set_dns_server(void *dns1, void *dns2)
{
	(void)dns1; (void)dns2;
	return false;
}

#if defined(CONFIG_IPV6)
static inline void wifi_nd6_restart_netif(int vif_id)
{
	(void)vif_id;
}
#endif

#endif /* __DRIVER_NRC_NOLWIP_H__ */
