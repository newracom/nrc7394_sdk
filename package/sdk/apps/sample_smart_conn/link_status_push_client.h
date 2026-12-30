#ifndef __LINK_STATUS_PUSH_CLIENT_TASK_H__
#define __LINK_STATUS_PUSH_CLIENT_TASK_H__

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Start Link status push client task
 *
 * - Creates a FreeRTOS task
 * - Sends link_status JSON to the configured server
 *
 * Requirements:
 * - lwIP sockets initialized
 * - Network interface is up
 */
void link_status_push_client_start(void);

#include <stddef.h>
#include "link_status.h"

/* where the status goes: the root's SoftAP address and port of the lwIP
 * build; the WSIO build's transport (multi_role_wsio_comm.c) maps both to the tree
 * root and the link status type */
#define UDP_STATUS_SERVER_IP_STR        "192.168.200.1"
#define UDP_STATUS_SERVER_PORT          5000

/*
 * The payload for a sender other than the task above (the WSIO build has no
 * UDP task: wsio/multi_role_report.c sends it). Builds the status of st into out (the
 * LinkStatus protobuf with USE_NANOPB, else JSON); full = with the Smart
 * Connection candidate list and blacklist (a report on a change), else the
 * required fields and the version only (the periodic report). 0 = ok.
 */
int link_status_payload_build(const link_status_t *st, bool full,
			      uint8_t *out, size_t out_sz, uint32_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* __LINK_STATUS_PUSH_CLIENT_TASK_H__ */
