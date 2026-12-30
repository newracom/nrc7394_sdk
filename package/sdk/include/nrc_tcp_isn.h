#ifndef NRC_TCP_ISN_H
#define NRC_TCP_ISN_H

#include <stdint.h>

uint32_t nrc_tcp_isn(const void *local_ip, uint16_t local_port,
	const void *remote_ip, uint16_t remote_port);

#endif /* NRC_TCP_ISN_H */
