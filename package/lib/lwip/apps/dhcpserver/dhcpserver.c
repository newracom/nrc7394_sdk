// Copyright 2018 Espressif Systems (Shanghai) PTE LTD
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at

//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.


#include "lwip/inet.h"
#include "lwip/err.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "lwip/mem.h"
#include "lwip/dns.h"
#include "dhcpserver.h"
#include "lwip/etharp.h"
#include "lwip/sys.h"
#include "lwip/timeouts.h"
#include "lwip/tcpip.h"

#include "netif/wlif.h"
#include "nrc_lwip.h"

#if LWIP_IPV4 && LWIP_DHCPS /* don't build if not configured for use in makefile */

#define DHCPS_DEBUG_DATA	0
#define STATIC_ARP_ENTRY_ENABLE

#if !defined(NRC_DHCP_SERVER_UNICAST_RESPONSE)
#define NRC_DHCP_SERVER_UNICAST_RESPONSE 1
#endif

extern struct netif* nrc_netif[MAX_IF];    /* global variable containing MAC Config*/

static const u32_t magic_cookie   = 0x63538263;
static struct udp_pcb* pcb_dhcps = NULL;
static ip_addr_t broadcast_dhcps;
static ip4_addr_t server_address;
static ip4_addr_t client_address;//added
static ip4_addr_t client_address_plus;

static struct dhcps_lease dhcps_lease;
static list_node* plist = NULL;
static u8_t offer = 0xFF;
static bool renew = false;
#ifndef DHCPS_LEASE_TIME_DEF
#define DHCPS_LEASE_TIME_DEF	(120)
#endif
u32_t dhcps_lease_time = DHCPS_LEASE_TIME_DEF;  //minute

static struct netif *softap_if = NULL; // SOFTAP_IF network interface

/******************************************************************************
 * FunctionName : node_insert_to_list
 * Description  : insert the node to the list
 * Parameters   : phead -- the head node of the list
 *                pinsert -- the insert node of the list
 * Returns      : none
*******************************************************************************/
void node_insert_to_list(list_node** phead, list_node* pinsert)
{
	list_node* plist = NULL;
	struct dhcps_pool* pdhcps_pool = NULL;
	struct dhcps_pool* pdhcps_node = NULL;

	if (*phead == NULL) {
		*phead = pinsert;
	} else {
		plist = *phead;
		pdhcps_node = pinsert->pnode;
		pdhcps_pool = plist->pnode;

		if (pdhcps_node->ip.addr < pdhcps_pool->ip.addr) {
			pinsert->pnext = plist;
			*phead = pinsert;
		} else {
			while (plist->pnext != NULL) {
				pdhcps_pool = plist->pnext->pnode;

				if (pdhcps_node->ip.addr < pdhcps_pool->ip.addr) {
					pinsert->pnext = plist->pnext;
					plist->pnext = pinsert;
					break;
				}
				plist = plist->pnext;
			}

			if (plist->pnext == NULL) {
				plist->pnext = pinsert;
			}
		}
	}
#ifdef STATIC_ARP_ENTRY_ENABLE
	struct dhcps_pool* current_node = (struct dhcps_pool*)pinsert->pnode;
	if (current_node) {
		etharp_add_static_entry(&current_node->ip, (struct eth_addr*)current_node->mac);
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE,
			("Added static ARP entry: IP = %s, MAC = %02X:%02X:%02X:%02X:%02X:%02X\n",
				ip4addr_ntoa(&current_node->ip),
				current_node->mac[0], current_node->mac[1], current_node->mac[2],
				current_node->mac[3], current_node->mac[4], current_node->mac[5]));
	}
#endif
}

/******************************************************************************
 * FunctionName : node_remove_from_list
 * Description  : remove the node from list
 * Parameters   : phead -- the head node of the list
 *                pdelete -- the remove node of the list
 * Returns      : none
*******************************************************************************/
void node_remove_from_list(list_node** phead, list_node* pdelete)
{
	list_node* plist = NULL;

	plist = *phead;

	if (plist == NULL) {
		*phead = NULL;
	} else {
		if (plist == pdelete) {
			*phead = plist->pnext;
			pdelete->pnext = NULL;
		} else {
			while (plist != NULL) {
				if (plist->pnext == pdelete) {
					plist->pnext = pdelete->pnext;
					pdelete->pnext = NULL;
					break;
				}
				plist = plist->pnext;
			}
		}
	}
#ifdef STATIC_ARP_ENTRY_ENABLE
	struct dhcps_pool* current_node = (struct dhcps_pool*)pdelete->pnode;
	if (current_node) {
		etharp_remove_static_entry(&current_node->ip);
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE,
			("Removed static ARP entry: IP = %s\n", ip4addr_ntoa(&current_node->ip)));
	}
#endif /* STATIC_ARP_ENTRY_ENABLE */
}

list_node* dhcps_add_client(u32_t ip, u8_t *mac, u32_t lease_time)
{
	list_node *pnode = NULL;
	ip4_addr_t addr_tmp;
	struct dhcps_pool* client = (struct dhcps_pool*)mem_malloc(sizeof(struct dhcps_pool));

	if (client == NULL) {
		return NULL;
	}

	for (pnode = plist; pnode != NULL; pnode = pnode->pnext) {
		struct dhcps_pool* existing = pnode->pnode;

		if (existing->ip.addr == ip && memcmp(existing->mac, mac, 6) != 0) {
			/* JIRA#IS-1140: never lease one address twice - that includes
			 * duplicates a fast connect record restores from an older run. */
			CPA("[dhcps] ip %"U16_F".%"U16_F".%"U16_F".%"U16_F
				" already leased to " MACSTR ", not leased to " MACSTR "\n",
				ip4_addr1_16(&existing->ip), ip4_addr2_16(&existing->ip),
				ip4_addr3_16(&existing->ip), ip4_addr4_16(&existing->ip),
				MAC2STR(existing->mac), MAC2STR(mac));
			mem_free(client);
			return NULL;
		}
	}
	pnode = NULL;

	client->ip.addr = ip;
	memcpy(client->mac, mac, sizeof(client->mac));
	client->lease_timer = lease_time;

	pnode = (list_node*)mem_malloc(sizeof(list_node));
	if (pnode == NULL) {
		mem_free(client);
		return NULL;
	}
	pnode->pnode = client;
	pnode->pnext = NULL;
	node_insert_to_list(&plist, pnode);

	return pnode;
}

void dhcps_remove_client(list_node* pnode)
{
	struct dhcps_pool* client = NULL;

	if (!pnode) {
		return;
	}
	node_remove_from_list(&plist, pnode);

	client = pnode->pnode;
	if (client) {
		mem_free(pnode->pnode);
		pnode->pnode = NULL;
	}
	mem_free(pnode);
}

/******************************************************************************
 * FunctionName : add_msg_type
 * Description  : add TYPE option of DHCP message
 * Parameters   : optptr -- the addr of DHCP message option
 * Returns      : the addr of DHCP message option
*******************************************************************************/
static u8_t* add_msg_type(u8_t* optptr, u8_t type)
{

	*optptr++ = DHCP_OPTION_MSG_TYPE;
	*optptr++ = 1;
	*optptr++ = type;
	return optptr;
}

/******************************************************************************
 * FunctionName : add_offer_options
 * Description  : add OFFER option of DHCP message
 * Parameters   : optptr -- the addr of DHCP message option
 * Returns      : the addr of DHCP message option
*******************************************************************************/
static u8_t* add_offer_options(u8_t* optptr)
{
	ip4_addr_t ipadd;

	ipadd.addr = *((u32_t*) &server_address);

#ifdef USE_CLASS_B_NET
	*optptr++ = DHCP_OPTION_SUBNET_MASK;
	*optptr++ = 4;  //length
	*optptr++ = 255;
	*optptr++ = 240;
	*optptr++ = 0;
	*optptr++ = 0;
#else
	*optptr++ = DHCP_OPTION_SUBNET_MASK;
	*optptr++ = 4;
	*optptr++ = 255;
	*optptr++ = 255;
	*optptr++ = 255;
	*optptr++ = 0;
#endif

	*optptr++ = DHCP_OPTION_LEASE_TIME;
	*optptr++ = 4;
	*optptr++ = ((DHCPS_LEASE_TIMER * 60) >> 24) & 0xFF;
	*optptr++ = ((DHCPS_LEASE_TIMER * 60) >> 16) & 0xFF;
	*optptr++ = ((DHCPS_LEASE_TIMER * 60) >> 8) & 0xFF;
	*optptr++ = ((DHCPS_LEASE_TIMER * 60) >> 0) & 0xFF;

	*optptr++ = DHCP_OPTION_SERVER_ID;
	*optptr++ = 4;
	*optptr++ = ip4_addr1(&ipadd);
	*optptr++ = ip4_addr2(&ipadd);
	*optptr++ = ip4_addr3(&ipadd);
	*optptr++ = ip4_addr4(&ipadd);

	if (dhcps_router_enabled(offer)) {
		struct ip_info if_ip;
		bzero(&if_ip, sizeof(struct ip_info));
		if_ip.ip = softap_if->ip_addr;
		if_ip.netmask = softap_if->netmask;
		if_ip.gw = softap_if->gw;

		*optptr++ = DHCP_OPTION_ROUTER;
		*optptr++ = 4;
		*optptr++ = ip4_addr1(ip_2_ip4(&if_ip.gw));
		*optptr++ = ip4_addr2(ip_2_ip4(&if_ip.gw));
		*optptr++ = ip4_addr3(ip_2_ip4(&if_ip.gw));
		*optptr++ = ip4_addr4(ip_2_ip4(&if_ip.gw));
	}

#ifdef USE_DNS
	if (softap_if && softap_if->name[0] == 'e' && softap_if->name[1] == 't') {
		const ip_addr_t *dns[2] = { dns_getserver(0), dns_getserver(1) };
		u8_t dns_count = 0;

		for (size_t i = 0; i < LWIP_ARRAYSIZE(dns); i++) {
			if (dns[i] && IP_IS_V4(dns[i]) && !ip_addr_isany(dns[i])) {
				dns_count++;
			}
		}

		if (dns_count > 0) {
			*optptr++ = DHCP_OPTION_DNS_SERVER;
			*optptr++ = dns_count * 4;

			for (size_t i = 0; i < LWIP_ARRAYSIZE(dns); i++) {
				if (dns[i] && IP_IS_V4(dns[i]) && !ip_addr_isany(dns[i])) {
					const ip4_addr_t *dns4 = ip_2_ip4(dns[i]);

					*optptr++ = ip4_addr1(dns4);
					*optptr++ = ip4_addr2(dns4);
					*optptr++ = ip4_addr3(dns4);
					*optptr++ = ip4_addr4(dns4);
				}
			}
		}
	} else {
		*optptr++ = DHCP_OPTION_DNS_SERVER;
		*optptr++ = 4;
		*optptr++ = ip4_addr1(&ipadd);
		*optptr++ = ip4_addr2(&ipadd);
		*optptr++ = ip4_addr3(&ipadd);
		*optptr++ = ip4_addr4(&ipadd);
	}
#endif

#ifdef CLASS_B_NET
	*optptr++ = DHCP_OPTION_BROADCAST_ADDRESS;
	*optptr++ = 4;
	*optptr++ = ip4_addr1(&ipadd);
	*optptr++ = 255;
	*optptr++ = 255;
	*optptr++ = 255;
#else
	*optptr++ = DHCP_OPTION_BROADCAST_ADDRESS;
	*optptr++ = 4;
	*optptr++ = ip4_addr1(&ipadd);
	*optptr++ = ip4_addr2(&ipadd);
	*optptr++ = ip4_addr3(&ipadd);
	*optptr++ = 255;
#endif

	*optptr++ = DHCP_OPTION_INTERFACE_MTU;
	*optptr++ = 2;
#ifdef CLASS_B_NET
	*optptr++ = 0x05;
	*optptr++ = 0xdc;
#else
#ifdef NRC_LWIP
	/* 1500Bytes: Linux STA follows this MTU when tansmitting frame */
	*optptr++ = 0x05;
	*optptr++ = 0xdc;
#else
	/* 576Bytes */
	*optptr++ = 0x02;
	*optptr++ = 0x40;
#endif
#endif

	*optptr++ = DHCP_OPTION_PERFORM_ROUTER_DISCOVERY;
	*optptr++ = 1;
	*optptr++ = 0x00;

	*optptr++ = 43;
	*optptr++ = 6;

	*optptr++ = 0x01;
	*optptr++ = 4;
	*optptr++ = 0x00;
	*optptr++ = 0x00;
	*optptr++ = 0x00;
	*optptr++ = 0x02;

	return optptr;
}

/******************************************************************************
 * FunctionName : add_end
 * Description  : add end option of DHCP message
 * Parameters   : optptr -- the addr of DHCP message option
 * Returns      : the addr of DHCP message option
*******************************************************************************/
static u8_t* add_end(u8_t* optptr)
{
	*optptr++ = DHCP_OPTION_END;
	return optptr;
}

/******************************************************************************
 * FunctionName : create_msg
 * Description  : create response message
 * Parameters   : m -- DHCP message info
 * Returns      : none
*******************************************************************************/
static void create_msg(struct dhcps_msg* m)
{
	ip4_addr_t client;

	client.addr = *((uint32_t*) &client_address);

	m->op = DHCP_REPLY;
	m->htype = DHCP_HTYPE_ETHERNET;
	m->hlen = 6;
	m->hops = 0;
	m->secs = 0;
#if defined(NRC_DHCP_SERVER_UNICAST_RESPONSE) && (NRC_DHCP_SERVER_UNICAST_RESPONSE == 1) && (LWIP_IPV6 == 0)
	m->flags = (m->unicast == 1) ? htons(BOOTP_UNICAST) : htons(BOOTP_BROADCAST);
#else
	m->flags = htons(BOOTP_BROADCAST);
#endif

	memcpy((char*) m->yiaddr, (char*) &client.addr, sizeof(m->yiaddr));

	memset((char*) m->ciaddr, 0, sizeof(m->ciaddr));
	memset((char*) m->siaddr, 0, sizeof(m->siaddr));
	memset((char*) m->giaddr, 0, sizeof(m->giaddr));
	memset((char*) m->sname, 0, sizeof(m->sname));
	memset((char*) m->file, 0, sizeof(m->file));

	memset((char*) m->options, 0, sizeof(m->options));

	u32_t magic_cookie1 = magic_cookie;
	memcpy((char*) m->options, &magic_cookie1, sizeof(magic_cookie1));
}

/******************************************************************************
 * FunctionName : send_offer
 * Description  : DHCP message OFFER Response
 * Parameters   : m -- DHCP message info
 * Returns      : none
*******************************************************************************/
static void send_offer(struct dhcps_msg* m)
{
	u8_t* end;
	struct pbuf* p, *q;
	u8_t* data;
	u16_t cnt = 0;
	u16_t i;
	err_t SendOffer_err_t;
	ip_addr_t dest_addr = broadcast_dhcps;

	create_msg(m);

	end = add_msg_type(&m->options[4], DHCPOFFER);
	end = add_offer_options(end);
	end = add_end(end);

	p = pbuf_alloc(PBUF_TRANSPORT, sizeof(struct dhcps_msg), PBUF_RAM);

	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("udhcp: send_offer>>p->ref = %d\n", p->ref));

	if (p != NULL) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_offer>>pbuf_alloc succeed\n"));
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_offer>>p->tot_len = %d\n", p->tot_len));
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_offer>>p->len = %d\n", p->len));

		q = p;

		while (q != NULL) {
			data = (u8_t*)q->payload;

			for (i = 0; i < q->len; i++) {
				data[i] = ((u8_t*) m)[cnt++];
#if DHCPS_DEBUG_DATA
				LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("%02x ", data[i]));
				if ((i + 1) % 16 == 0) {
					LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("\n"));
				}
#endif
			}

			q = q->next;
		}
#if defined(NRC_DHCP_SERVER_UNICAST_RESPONSE) && (NRC_DHCP_SERVER_UNICAST_RESPONSE == 1) && (LWIP_IPV6 == 0)
		const ip4_addr_t *unused_ipaddr;
		struct eth_addr *unused_ethaddr;

		if (m->unicast) {
			dest_addr = m->dest_ip;
			if (!etharp_find_addr(softap_if, &dest_addr, &unused_ethaddr, &unused_ipaddr)) {
				struct eth_addr eth_addr;
				LWIP_DEBUGF(DHCPS_DEBUG, ("dhcps: ARP entry not found, adding static entry\n"));
				memcpy(eth_addr.addr, m->dest_mac, sizeof(eth_addr.addr));
				etharp_add_static_entry(&dest_addr, &eth_addr);
			}
		}
#endif
	} else {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_offer>>pbuf_alloc failed\n"));
		return;
	}

	SendOffer_err_t = udp_sendto_if(pcb_dhcps, p, &dest_addr, DHCPS_CLIENT_PORT, softap_if);
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_offer>>udp_sendto_if result %x\n", SendOffer_err_t));

	if (p->ref != 0) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("udhcp: send_offer>>free pbuf\n"));
		pbuf_free(p);
	}
}

/******************************************************************************
 * FunctionName : send_nak
 * Description  : DHCP message NACK Response
 * Parameters   : m -- DHCP message info
 * Returns      : none
*******************************************************************************/
static void send_nak(struct dhcps_msg* m)
{
	u8_t* end;
	struct pbuf* p, *q;
	u8_t* data;
	u16_t cnt = 0;
	u16_t i;
	err_t SendNak_err_t;
	ip_addr_t dest_addr = broadcast_dhcps;

	create_msg(m);

	end = add_msg_type(&m->options[4], DHCPNAK);
	end = add_end(end);

	p = pbuf_alloc(PBUF_TRANSPORT, sizeof(struct dhcps_msg), PBUF_RAM);
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("udhcp: send_nak>>p->ref = %d\n", p->ref));

	if (p != NULL) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_nak>>pbuf_alloc succeed\n"));
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_nak>>p->tot_len = %d\n", p->tot_len));
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_nak>>p->len = %d\n", p->len));
		q = p;

		while (q != NULL) {
			data = (u8_t*)q->payload;

			for (i = 0; i < q->len; i++) {
				data[i] = ((u8_t*) m)[cnt++];
#if DHCPS_DEBUG_DATA
				LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("%02x ", data[i]));
				if ((i + 1) % 16 == 0) {
					LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("\n"));
				}
#endif
			}
			q = q->next;
		}
#if defined(NRC_DHCP_SERVER_UNICAST_RESPONSE) && (NRC_DHCP_SERVER_UNICAST_RESPONSE == 1) && (LWIP_IPV6 == 0)
		if (m->unicast) {
			dest_addr = m->dest_ip;
		}
#endif
	} else {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_nak>>pbuf_alloc failed\n"));
		return;
	}

	SendNak_err_t = udp_sendto_if(pcb_dhcps, p, &dest_addr, DHCPS_CLIENT_PORT, softap_if);
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_nak>>udp_sendto_if result %x\n", SendNak_err_t));

	if (p->ref != 0) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("udhcp: send_nak>>free pbuf\n"));
		pbuf_free(p);
	}
}

/******************************************************************************
 * FunctionName : send_ack
 * Description  : DHCP message ACK Response
 * Parameters   : m -- DHCP message info
 * Returns      : none
*******************************************************************************/
static void send_ack(struct dhcps_msg* m)
{
	u8_t* end;
	struct pbuf* p, *q;
	u8_t* data;
	u16_t cnt = 0;
	u16_t i;
	err_t SendAck_err_t;
	ip_addr_t dest_addr = broadcast_dhcps;

	create_msg(m);

	end = add_msg_type(&m->options[4], DHCPACK);
	end = add_offer_options(end);
	end = add_end(end);

	p = pbuf_alloc(PBUF_TRANSPORT, sizeof(struct dhcps_msg), PBUF_RAM);
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("udhcp: send_ack>>p->ref = %d\n", p->ref));

	if (p != NULL) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_ack>>pbuf_alloc succeed\n"));
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_ack>>p->tot_len = %d\n", p->tot_len));
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_ack>>p->len = %d\n", p->len));

		q = p;

		while (q != NULL) {
			data = (u8_t*)q->payload;

			for (i = 0; i < q->len; i++) {
				data[i] = ((u8_t*) m)[cnt++];
#if DHCPS_DEBUG_DATA
				LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("%02x ", data[i]));
				if ((i + 1) % 16 == 0) {
					LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("\n"));
				}
#endif
			}
			q = q->next;
		}
#if defined(NRC_DHCP_SERVER_UNICAST_RESPONSE) && (NRC_DHCP_SERVER_UNICAST_RESPONSE == 1) && (LWIP_IPV6 == 0)
		if (m->unicast) {
			dest_addr = m->dest_ip;
		}
#endif
	} else {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_ack>>pbuf_alloc failed\n"));
		return;
	}

	SendAck_err_t = udp_sendto_if(pcb_dhcps, p, &dest_addr, DHCPS_CLIENT_PORT, softap_if);
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: send_ack>>udp_sendto_if result %x\n", SendAck_err_t));

	if (p->ref != 0) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("udhcp: send_ack>>free pbuf\n"));
		pbuf_free(p);
	}
}

/******************************************************************************
 * FunctionName : parse_options
 * Description  : parse DHCP message options
 * Parameters   : optptr -- DHCP message option info
 *                len -- DHCP message option length
 * Returns      : none
*******************************************************************************/
static u8_t parse_options(u8_t* optptr, s16_t len)
{
	ip4_addr_t client;
	bool is_dhcp_parse_end = false;
	struct dhcps_state s;

	client.addr = *((uint32_t*) &client_address);

	u8_t* end = optptr + len;
	u16_t type = 0;

	s.state = DHCPS_STATE_IDLE;

	while (optptr < end) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: (s16_t)*optptr = %d\n", (s16_t)*optptr));

		/* RFC 2132 3.1: pad is a single byte without a length, and may sit
		 * between options. Same walk as dhcps_find_option(). */
		if (*optptr == 0) {
			optptr++;
			continue;
		}
		/* an option running past the message ends the walk */
		if (*optptr != DHCP_OPTION_END &&
			(optptr + 1 >= end || optptr + 2 + optptr[1] > end))
			break;

		switch ((s16_t) *optptr) {

			case DHCP_OPTION_MSG_TYPE:	//53
				if (optptr[1] >= 1)
					type = *(optptr + 2);
				break;

			case DHCP_OPTION_REQ_IPADDR://50
				if (optptr[1] == 4 &&
					memcmp((char*) &client.addr, (char*) optptr + 2, 4) == 0) {
					LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: DHCP_OPTION_REQ_IPADDR = 0 ok\n"));
					s.state = DHCPS_STATE_ACK;
				} else {
					LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: DHCP_OPTION_REQ_IPADDR != 0 err\n"));
					s.state = DHCPS_STATE_NAK;
				}

				break;

				case DHCP_OPTION_END: {
					is_dhcp_parse_end = true;
				}
				break;
		}

		if (is_dhcp_parse_end) {
			break;
		}

		optptr += optptr[1] + 2;
	}

	switch (type) {

		case DHCPDISCOVER://1
			s.state = DHCPS_STATE_OFFER;
			LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: DHCPD_STATE_OFFER\n"));
			break;

		case DHCPREQUEST://3
			if (!(s.state == DHCPS_STATE_ACK || s.state == DHCPS_STATE_NAK)) {
				if (renew == true) {
					s.state = DHCPS_STATE_ACK;
				} else {
					s.state = DHCPS_STATE_NAK;
				}

				LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: DHCPD_STATE_NAK\n"));
			}

			break;

		case DHCPDECLINE://4
			s.state = DHCPS_STATE_IDLE;
			LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: DHCPD_STATE_IDLE\n"));
			break;

		case DHCPRELEASE://7
			s.state = DHCPS_STATE_RELEASE;
			LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: DHCPD_STATE_IDLE\n"));
			break;
	}
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: return s.state = %d\n", s.state));

	return s.state;
}

/*
 * JIRA#IS-1140: the lease table lives in RAM only. After a server reboot the
 * clients restored by fast connect keep their addresses, so handing out the
 * pool from its start duplicates them. Before giving a new client an address,
 * skip the ones known to be used by someone else and ARP-probe a candidate
 * nobody has been seen with. The server retries held offers after the ARP
 * reply window, without waiting for the client's next DISCOVER retransmit.
 */
#define DHCPS_PROBE_WAIT_MS		500
#define DHCPS_PROBE_VALID_MS	10000

typedef bool (*dhcps_offer_retry_fn)(struct dhcps_msg *msg, uint16_t len);

/* Retry ARP-held DISCOVERs on the TCP/IP thread, without waiting for clients'
 * exponential DHCP retransmission. One probe remains shared by candidate IP. */
#define DHCPS_PENDING_MAX 32
#define DHCPS_OFFER_RETRY_MS 500
#define DHCPS_PENDING_MAX_MS 30000

struct dhcps_pending_offer {
	struct dhcps_pending_offer *next;
	struct dhcps_msg msg;
	dhcps_offer_retry_fn retry;
	uint16_t len;
	u32_t started;
};

static struct dhcps_pending_offer *pending_offers;
static unsigned int pending_offer_count;
static bool pending_offer_timer;

static void dhcps_retry_offers(void *arg)
{
	(void)arg;
	pending_offer_timer = false;
	while (pending_offers) {
		struct dhcps_pending_offer *offer = pending_offers;
		if (sys_now() - offer->started < DHCPS_PENDING_MAX_MS &&
			!offer->retry(&offer->msg, offer->len))
			break;
		pending_offers = offer->next;
		pending_offer_count--;
		mem_free(offer);
	}
	if (pending_offers) {
		pending_offer_timer = true;
		sys_timeout(DHCPS_OFFER_RETRY_MS, dhcps_retry_offers, NULL);
	}
}

static bool dhcps_defer_offer(struct dhcps_msg *msg, uint16_t len, dhcps_offer_retry_fn retry)
{
	struct dhcps_pending_offer **tail = &pending_offers;
	struct dhcps_pending_offer *offer;
	if (!retry || len > sizeof(msg->options) - 4)
		return false;
	while (*tail && memcmp((*tail)->msg.chaddr, msg->chaddr, 6))
		tail = &(*tail)->next;
	offer = *tail;
	if (!offer) {
		if (pending_offer_count >= DHCPS_PENDING_MAX)
			return false;
		offer = mem_malloc(sizeof(*offer));
		if (!offer)
			return false;
		memset(offer, 0, sizeof(*offer));
		offer->started = sys_now();
		*tail = offer;
		pending_offer_count++;
	}
	/* Keep the newest xid/options, without extending an existing probe wait. */
	memcpy(&offer->msg, msg, 240 + len);
	offer->msg.unicast = (msg->flags & PP_HTONS(0x8000)) == 0;
	offer->len = len;
	offer->retry = retry;
	if (!pending_offer_timer) {
		pending_offer_timer = true;
		sys_timeout(DHCPS_OFFER_RETRY_MS, dhcps_retry_offers, NULL);
	}
	return true;
}

static void dhcps_cancel_offer(const uint8_t *mac)
{
	struct dhcps_pending_offer **link = &pending_offers;
	while (*link) {
		struct dhcps_pending_offer *offer = *link;
		if (memcmp(offer->msg.chaddr, mac, 6) == 0) {
			*link = offer->next;
			pending_offer_count--;
			mem_free(offer);
			break;
		}
		link = &offer->next;
	}
	if (!pending_offers && pending_offer_timer) {
		sys_untimeout(dhcps_retry_offers, NULL);
		pending_offer_timer = false;
	}
}

static void dhcps_clear_pending_offers(void)
{
	sys_untimeout(dhcps_retry_offers, NULL);
	pending_offer_timer = false;
	while (pending_offers) {
		struct dhcps_pending_offer *offer = pending_offers;
		pending_offers = offer->next;
		mem_free(offer);
	}
	pending_offer_count = 0;
}
static ip4_addr_t probe_ip;
static u32_t probe_time;

static u8_t *dhcps_find_option(struct dhcps_msg *m, u16_t len, u8_t code)
{
	u8_t *opt = &m->options[4];
	u8_t *end = &m->options[4] + len;

	while (opt + 1 < end && *opt != DHCP_OPTION_END) {
		if (*opt == 0) {	/* pad */
			opt++;
			continue;
		}
		if (opt + 2 + opt[1] > end)
			break;
		if (*opt == code)
			return opt;
		opt += opt[1] + 2;
	}
	return NULL;
}

/* 1: known on the network, 0: unknown; *other: known and owned by another MAC.
 * With strict, any host answering for it in the ARP table counts as another
 * owner: an address held twice shows only one of its owners there. */
static int dhcps_ip_known(const ip4_addr_t *ip, const u8_t *mac, bool strict, bool *other)
{
	list_node *n;
	struct eth_addr *eth = NULL;
	const ip4_addr_t *ipret = NULL;

	*other = false;
	if (ip->addr == server_address.addr) {
		*other = true;
		return 1;
	}
	for (n = plist; n != NULL; n = n->pnext) {
		struct dhcps_pool *pool = n->pnode;

		if (pool->ip.addr == ip->addr) {
			*other = memcmp(pool->mac, mac, 6) != 0;
			return 1;
		}
	}
	if (softap_if && etharp_find_addr(softap_if, ip, &eth, &ipret) >= 0 && eth) {
		*other = strict || memcmp(eth->addr, mac, 6) != 0;
		return 1;
	}
	return 0;
}

#define DHCPS_PICK_OK		1	/* client_address is free for this client */
#define DHCPS_PICK_SILENT	0	/* no reply (probing, or nothing to hand out) */
#define DHCPS_PICK_NAK		(-1)	/* refuse without creating a lease */

/* Choose client_address for a client without a lease */
static s8_t dhcps_pick_free_ip(struct dhcps_msg *m, u16_t len)
{
	u32_t start = lwip_ntohl(dhcps_lease.start_ip.addr);
	u32_t end = lwip_ntohl(dhcps_lease.end_ip.addr);
	u8_t *opt = dhcps_find_option(m, len, DHCP_OPTION_MSG_TYPE);
	u8_t type = (opt && opt[1] >= 1) ? opt[2] : 0;
	u8_t *req_opt = dhcps_find_option(m, len, DHCP_OPTION_REQ_IPADDR);
	ip4_addr_t req;
	u32_t h, i;
	bool other;

	/* renew / init-reboot of an address we lost track of: keep it if free */
	req.addr = 0;
	if (req_opt && req_opt[1] == 4)
		memcpy(&req.addr, req_opt + 2, 4);
	else if (type == DHCPREQUEST)
		memcpy(&req.addr, m->ciaddr, 4);
	h = lwip_ntohl(req.addr);
	if (req.addr && h >= start && h <= end) {
		dhcps_ip_known(&req, m->chaddr, false, &other);
		if (!other) {
			client_address.addr = req.addr;
			if (type == DHCPREQUEST && !req_opt)
				renew = true;
			return DHCPS_PICK_OK;
		}
		CPA("[dhcps] %s in use by another host, refused to " MACSTR "\n",
			ip4addr_ntoa(&req), MAC2STR(m->chaddr));
	}

	/* a REQUEST for an address it cannot have: NAK so it starts over with a
	 * DISCOVER, instead of acking whatever the pool pointer happens to be */
	if (type == DHCPREQUEST)
		return DHCPS_PICK_NAK;
	if (type != DHCPDISCOVER)
		return DHCPS_PICK_SILENT;

	h = lwip_ntohl(client_address.addr);
	if (h < start || h > end)
		h = start;
	for (i = 0; i <= end - start; i++) {
		ip4_addr_t cand;

		cand.addr = lwip_htonl(h);
		if (!dhcps_ip_known(&cand, m->chaddr, true, &other)) {
			u32_t age = sys_now() - probe_time;

			client_address.addr = cand.addr;
			/* ARP tests the candidate IP, not the requesting MAC. Sharing the
			 * result prevents concurrent clients from restarting this timer. */
			if (probe_ip.addr == cand.addr &&
				age < DHCPS_PROBE_VALID_MS) {
				/* probed already: offer once the reply window has passed */
				return age >= DHCPS_PROBE_WAIT_MS ? DHCPS_PICK_OK : DHCPS_PICK_SILENT;
			}
			probe_ip.addr = cand.addr;
			probe_time = sys_now();
			etharp_request(softap_if, &cand);
			return DHCPS_PICK_SILENT;
		}
		if (!other) {
			client_address.addr = cand.addr;
			return DHCPS_PICK_OK;
		}
		CPA("[dhcps] %s in use by another host, not offered to " MACSTR "\n",
			ip4addr_ntoa(&cand), MAC2STR(m->chaddr));
		h = (h >= end) ? start : h + 1;
	}
	/* pool exhausted: never hand out an address someone else holds */
	return DHCPS_PICK_SILENT;
}

/******************************************************************************
 * FunctionName : parse_msg
 * Description  : parse DHCP message from netif
 * Parameters   : m -- DHCP message info
 *                len -- DHCP message length
 * Returns      : DHCP message type
*******************************************************************************/
static s16_t parse_msg(struct dhcps_msg* m, u16_t len)
{
	u32_t lease_timer = (dhcps_lease_time * 60) / DHCPS_COARSE_TIMER_SECS;

	if (memcmp((char*)m->options,
	&magic_cookie,
	sizeof(magic_cookie)) == 0) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: len = %d\n", len));

		ip4_addr_t addr_tmp;

		struct dhcps_pool* pdhcps_pool = NULL;
		list_node* pnode = NULL;
		list_node* pback_node = NULL;
		ip4_addr_t first_address;
		bool flag = false;

		first_address.addr = dhcps_lease.start_ip.addr;
		client_address.addr = client_address_plus.addr;
		renew = false;

		if (plist != NULL) {
			for (pback_node = plist; pback_node != NULL; pback_node = pback_node->pnext) {
				pdhcps_pool = pback_node->pnode;

				if (memcmp(pdhcps_pool->mac, m->chaddr, sizeof(pdhcps_pool->mac)) == 0) {
					if (memcmp(&pdhcps_pool->ip.addr, m->ciaddr, sizeof(pdhcps_pool->ip.addr)) == 0) {
						renew = true;
					}

					client_address.addr = pdhcps_pool->ip.addr;
					pdhcps_pool->lease_timer = lease_timer;
					pnode = pback_node;
					goto POOL_CHECK;
				} else if (pdhcps_pool->ip.addr == client_address_plus.addr) {
					addr_tmp.addr = htonl(client_address_plus.addr);
					addr_tmp.addr++;
					client_address_plus.addr = htonl(addr_tmp.addr);
					client_address.addr = client_address_plus.addr;
				}

				if (flag == false) { // search the fisrt unused ip
					if (first_address.addr < pdhcps_pool->ip.addr) {
						flag = true;
					} else {
						addr_tmp.addr = htonl(first_address.addr);
						addr_tmp.addr++;
						first_address.addr = htonl(addr_tmp.addr);
					}
				}
			}
		} else {
			client_address.addr = dhcps_lease.start_ip.addr;
		}

		if (client_address_plus.addr > dhcps_lease.end_ip.addr) {
			client_address.addr = first_address.addr;
		}
		{
			s8_t pick = dhcps_pick_free_ip(m, len);
			if (pick == DHCPS_PICK_SILENT)
				return 0;	/* retry after the ARP reply window */
			if (pick == DHCPS_PICK_NAK) {
#if defined(NRC_DHCP_SERVER_UNICAST_RESPONSE) && (NRC_DHCP_SERVER_UNICAST_RESPONSE == 1) && (LWIP_IPV6 == 0)
				m->unicast = 0;	/* no address to unicast to: broadcast */
#endif
				return DHCPS_STATE_NAK;
			}
		}

		if (client_address.addr > dhcps_lease.end_ip.addr) {
			client_address_plus.addr = dhcps_lease.start_ip.addr;
			pdhcps_pool = NULL;
			pnode = NULL;
		} else {
			pnode = dhcps_add_client(client_address.addr, m->chaddr, lease_timer);
			if (pnode) {
				if (client_address.addr == dhcps_lease.end_ip.addr) {
					client_address_plus.addr = dhcps_lease.start_ip.addr;
				} else {
					addr_tmp.addr = htonl(client_address.addr);
					addr_tmp.addr++;
					client_address_plus.addr = htonl(addr_tmp.addr);
				}
			}
			else {
				return 0;	/* no lease (taken, or out of memory): do not answer */
			}
		}

		POOL_CHECK:

		if ((client_address.addr > dhcps_lease.end_ip.addr) ){//|| (ip_addr_isany(&client_address))) {
			dhcps_remove_client(pnode);
			return 4;
		}

		s16_t ret = parse_options(&m->options[4], len);;

		if (ret == DHCPS_STATE_RELEASE) {
			memset(&client_address, 0x0, sizeof(client_address));
		}
#if defined(NRC_DHCP_SERVER_UNICAST_RESPONSE) && (NRC_DHCP_SERVER_UNICAST_RESPONSE == 1) && (LWIP_IPV6 == 0)
		ip_addr_copy(m->dest_ip, client_address);
		memcpy(m->dest_mac, m->chaddr, 6);
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: dest_ip: %s, dest_mac: ", ipaddr_ntoa(&m->dest_ip)));
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("%02x:%02x:%02x:%02x:%02x:%02x\n",
			m->dest_mac[0], m->dest_mac[1], m->dest_mac[2],
			m->dest_mac[3], m->dest_mac[4], m->dest_mac[5]));
#endif
#if 0
		if (wifi_softap_set_station_info(m->chaddr, &client_address) == false) {
			return 0;
		}
#endif
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: xid changed\n"));
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: client_address.addr = %x\n", client_address.addr));
		return ret;
	}

	return 0;
}

/******************************************************************************
 * FunctionName : handle_dhcp
 * Description  : If an incoming DHCP message is in response to us, then trigger the state machine
 * Parameters   : arg -- arg user supplied argument (udp_pcb.recv_arg)
 * 				  pcb -- the udp_pcb which received data
 * 			      p -- the packet buffer that was received
 * 				  addr -- the remote IP address from which the packet was received
 * 				  port -- the remote port from which the packet was received
 * Returns      : none
*******************************************************************************/
static bool dhcps_retry_offer(struct dhcps_msg *msg, uint16_t len)
{
	s16_t state = parse_msg(msg, len);
	if (state == DHCPS_STATE_OFFER)
		send_offer(msg);
	return state != 0;
}

/* BOOTP fixed fields (236 B) and the magic cookie */
#define DHCPS_MSG_MIN_LEN	(DHCP_MSG_LEN + 4)
/* Up to the end of options[]. The fields after it are the server's own, and
 * their size depends on LWIP_IPV6, so not sizeof(struct dhcps_msg). */
#define DHCPS_MSG_MAX_LEN	(DHCP_MSG_LEN + sizeof(((struct dhcps_msg *)0)->options))

static void handle_dhcp(void* arg,
                        struct udp_pcb* pcb,
                        struct pbuf* p,
                        const ip_addr_t* addr,
                        u16_t port)
{
	struct dhcps_msg* pmsg_dhcps = NULL;
	u16_t len;
	u16_t opt_len;
	s16_t state = 0;

	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: handle_dhcp-> receive a packet\n"));

	if (p == NULL) {
		return;
	}

	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: handle_dhcp-> p->tot_len = %d\n", p->tot_len));

	/* JIRA#MACSW-1398: a message without the magic cookie is not DHCP, and
	 * its option length would go negative */
	if (p->tot_len < DHCPS_MSG_MIN_LEN) {
		pbuf_free(p);
		return;
	}

	pmsg_dhcps = (struct dhcps_msg*)mem_malloc(sizeof(struct dhcps_msg));

	if (NULL == pmsg_dhcps) {
		pbuf_free(p);
		return;
	}

	/* JIRA#MACSW-1398: copy the whole pbuf chain, but never past options[].
	 * The options a server needs come first; the rest of a longer message
	 * is not read (usually padding after END). */
	len = LWIP_MIN(p->tot_len, DHCPS_MSG_MAX_LEN);
	if (pbuf_copy_partial(p, pmsg_dhcps, len, 0) != len) {
		goto out;
	}
	opt_len = len - DHCPS_MSG_MIN_LEN;
#if DHCPS_DEBUG_DATA
	{
		u16_t i;
		for (i = 0; i < len; i++) {
			LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("%02x ", ((u8_t*)pmsg_dhcps)[i]));
			if ((i + 1) % 16 == 0) {
				LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("\n"));
			}
		}
	}
#endif
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: handle_dhcp-> parse_msg(p)\n"));
#if defined(NRC_DHCP_SERVER_UNICAST_RESPONSE) && (NRC_DHCP_SERVER_UNICAST_RESPONSE == 1) && (LWIP_IPV6 == 0)
	pmsg_dhcps->unicast = ((pmsg_dhcps->flags & PP_HTONS(0x8000)) == 0);
#endif

	state = parse_msg(pmsg_dhcps, opt_len);
	if (state != 0) {
		dhcps_cancel_offer(pmsg_dhcps->chaddr);
	} else {
		u8_t *type = dhcps_find_option(pmsg_dhcps, opt_len, DHCP_OPTION_MSG_TYPE);
		if (type && type[1] >= 1 && type[2] == DHCPDISCOVER)
			dhcps_defer_offer(pmsg_dhcps, opt_len, dhcps_retry_offer);
	}
	switch (state) {

		case DHCPS_STATE_OFFER:
			LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: handle_dhcp-> DHCPD_STATE_OFFER\n"));
			send_offer(pmsg_dhcps);
			break;

		case DHCPS_STATE_ACK://3
			LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: handle_dhcp-> DHCPD_STATE_ACK\n"));
			send_ack(pmsg_dhcps);
			break;

		case DHCPS_STATE_NAK://4
			LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: handle_dhcp-> DHCPD_STATE_NAK\n"));
			send_nak(pmsg_dhcps);
			break;

		default :
			break;
	}
out:
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps: handle_dhcp-> pbuf_free(p)\n"));

	pbuf_free(p);
	mem_free(pmsg_dhcps);
	pmsg_dhcps = NULL;
}

/******************************************************************************
 * FunctionName : wifi_softap_init_dhcps_lease
 * Description  : init ip lease from start to end for station
 * Parameters   : ip -- The current ip addr
 * Returns      : none
*******************************************************************************/
static void wifi_softap_init_dhcps_lease(u32_t ip)
{
	u32_t softap_ip = 0, local_ip = 0;
	u32_t start_ip = 0;
	u32_t end_ip = 0;

	if (dhcps_lease.enable == true) {
		softap_ip = htonl(ip);
		start_ip = htonl(dhcps_lease.start_ip.addr);
		end_ip = htonl(dhcps_lease.end_ip.addr);

		/*config ip information can't contain local ip*/
		if ((start_ip <= softap_ip) && (softap_ip <= end_ip)) {
			dhcps_lease.enable = false;
		} else {
			/*config ip information must be in the same segment as the local ip*/
			softap_ip >>= 8;

			if (((start_ip >> 8 != softap_ip) || (end_ip >> 8 != softap_ip))
			|| (end_ip - start_ip > DHCPS_MAX_LEASE)) {
				dhcps_lease.enable = false;
			}
		}
	}

	if (dhcps_lease.enable == false) {
		local_ip = softap_ip = htonl(ip);
		softap_ip &= 0xFFFFFF00;
		local_ip &= 0xFF;

		if (local_ip >= 0x80) {
			local_ip -= DHCPS_MAX_LEASE;
		} else {
			local_ip ++;
		}

		bzero(&dhcps_lease, sizeof(dhcps_lease));
		dhcps_lease.start_ip.addr = softap_ip | local_ip;
		dhcps_lease.end_ip.addr = softap_ip | (local_ip + DHCPS_MAX_LEASE - 1);
		dhcps_lease.start_ip.addr = htonl(dhcps_lease.start_ip.addr);
		dhcps_lease.end_ip.addr = htonl(dhcps_lease.end_ip.addr);
	}

}

/******************************************************************************
 * FunctionName : dhcps_start
 * Description  : start dhcp server function
 * Parameters   : netif -- The current netif addr
 *              : info  -- The current ip info
 * Returns      : none
*******************************************************************************/
void dhcps_start(struct ip_info* info, struct netif *net_if)
{
	int locked = sys_core_lock();

	if (net_if->dhcps_pcb != NULL) {
		udp_remove(net_if->dhcps_pcb);
	}

	pcb_dhcps = udp_new();

	if (pcb_dhcps == NULL || info == NULL) {
		LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps_start(): could not obtain pcb\n"));
	}

	net_if->dhcps_pcb = pcb_dhcps;

	IP_ADDR4(&broadcast_dhcps, 255, 255, 255, 255);

	server_address.addr = ip_2_ip4(&info->ip)->addr;
	wifi_softap_init_dhcps_lease(server_address.addr);
	client_address_plus.addr = dhcps_lease.start_ip.addr;
	udp_bind(pcb_dhcps, IP_ADDR_ANY, DHCPS_SERVER_PORT);
	udp_bind_netif(pcb_dhcps, net_if);
	udp_recv(pcb_dhcps, handle_dhcp, NULL);
	LWIP_DEBUGF(DHCPS_DEBUG | LWIP_DBG_TRACE, ("dhcps:dhcps_start->udp_recv function Set a receive callback handle_dhcp for UDP_PCB pcb_dhcps\n"));

	softap_if = net_if;
	sys_core_unlock(locked);
}

/******************************************************************************
 * FunctionName : dhcps_stop
 * Description  : stop dhcp server function
 * Parameters   : netif -- The current netif addr
 * Returns      : none
*******************************************************************************/
void dhcps_stop(void)
{
	bool locked = false;

	/*
	 * Called from application tasks: take the core lock so the OFFER retry
	 * timer and the DHCP RX callback (tcpip thread) cannot run while the
	 * pending offers, the PCB and the client list are torn down. The lock
	 * is not recursive: skip it when the caller already holds it (e.g. a
	 * stop issued from an lwIP callback).
	 */
#if LWIP_TCPIP_CORE_LOCKING
	if (xSemaphoreGetMutexHolder(lock_tcpip_core.mut) !=
			xTaskGetCurrentTaskHandle()) {
		LOCK_TCPIP_CORE();
		locked = true;
	}
#endif
	dhcps_clear_pending_offers();
	ip4_addr_set_zero(&probe_ip);	/* no probe result across a restart */
	udp_disconnect(pcb_dhcps);

	if (softap_if->dhcps_pcb != NULL) {
		udp_remove(softap_if->dhcps_pcb);
		softap_if->dhcps_pcb = NULL;
	}

	while (plist) {
		list_node *n = plist;
		dhcps_remove_client(n);
	}
	softap_if = NULL;
	if (locked)
		UNLOCK_TCPIP_CORE();
}

bool wifi_softap_set_dhcps_lease(struct dhcps_lease* please)
{
	struct ip_info info;
	u32_t softap_ip = 0;
	u32_t start_ip = 0;
	u32_t end_ip = 0;
	int softap_if_id =0;

	u8_t opmode = wifi_get_opmode();

	if (opmode == WIFI_STATION_MODE || opmode == WIFI_NULL_MODE) {
		return false;
	}

	if (please == NULL || wifi_softap_dhcps_status() == DHCP_STARTED) {
		return false;
	}

	if (please->enable) {
		bzero(&info, sizeof(struct ip_info));
		wifi_get_ip_info(softap_if_id, &info);
		softap_ip = htonl(ip_2_ip4(&info.ip)->addr);
		start_ip = htonl(please->start_ip.addr);
		end_ip = htonl(please->end_ip.addr);

		/*config ip information can't contain local ip*/
		if ((start_ip <= softap_ip) && (softap_ip <= end_ip)) {
			return false;
		}

		/*config ip information must be in the same segment as the local ip*/
		softap_ip >>= 8;

		if ((start_ip >> 8 != softap_ip)|| (end_ip >> 8 != softap_ip)) {
			return false;
		}

		if (end_ip - start_ip > DHCPS_MAX_LEASE) {
			return false;
		}
		bzero(&dhcps_lease, sizeof(dhcps_lease));
		dhcps_lease.start_ip.addr = please->start_ip.addr;
		dhcps_lease.end_ip.addr = please->end_ip.addr;
	}

	dhcps_lease.enable = please->enable;
	return true;
}

/******************************************************************************
 * FunctionName : wifi_softap_get_dhcps_lease
 * Description  : get the lease information of DHCP server
 * Parameters   : please -- Additional argument to get the lease information,
 * 							Little-Endian.
 * Returns      : true or false
*******************************************************************************/
bool wifi_softap_get_dhcps_lease(struct dhcps_lease* please)
{
	u8_t opmode = wifi_get_opmode();

	if (opmode == WIFI_STATION_MODE || opmode == WIFI_NULL_MODE) {
		return false;
	}

	if (NULL == please) {
		return false;
	}

	if (dhcps_lease.enable == false) {
		if (wifi_softap_dhcps_status() == DHCP_STOPPED) {
			return false;
		}
	}

	please->start_ip.addr = dhcps_lease.start_ip.addr;
	please->end_ip.addr = dhcps_lease.end_ip.addr;
	return true;
}

/******************************************************************************
 * FunctionName : kill_oldest_dhcps_pool
 * Description  : remove the oldest node from list
 * Parameters   : none
 * Returns      : none
*******************************************************************************/
static void kill_oldest_dhcps_pool(void)
{
	list_node* p = NULL;
	list_node* minp = NULL;
	struct dhcps_pool* pdhcps_pool = NULL, *pmin_pool = NULL;
	p = plist;
	minp = p;

	while (p != NULL) {
		pdhcps_pool = p->pnode;
		pmin_pool = minp->pnode;

		if (pdhcps_pool->lease_timer < pmin_pool->lease_timer) {
			minp = p;
		}

		p = p->pnext;
	}

	dhcps_remove_client(minp);
}

/******************************************************************************
 * FunctionName : dhcps_coarse_tmr
 * Description  : the lease time count
 * Parameters   : none
 * Returns      : none
*******************************************************************************/
void dhcps_coarse_tmr(void)
{
	u8_t num_dhcps_pool = 0;
	list_node* pback_node = NULL;
	list_node* pnode = NULL;
	struct dhcps_pool* pdhcps_pool = NULL;
	pnode = plist;

	while (pnode != NULL) {
		pdhcps_pool = pnode->pnode;
		pdhcps_pool->lease_timer --;

		if (pdhcps_pool->lease_timer == 0) {
			pback_node = pnode;
			pnode = pback_node->pnext;
			dhcps_remove_client(pback_node);
		} else {
			pnode = pnode ->pnext;
			num_dhcps_pool ++;
		}
	}

	if (num_dhcps_pool >= MAX_STATION_NUM) {
		kill_oldest_dhcps_pool();
	}
}

bool wifi_softap_set_dhcps_offer_option(u8_t level, void* optarg)
{
	bool offer_flag = true;

	if (optarg == NULL && wifi_softap_dhcps_status() == false) {
		return false;
	}

	if (level <= OFFER_START || level >= OFFER_END) {
		return false;
	}

	switch (level) {
		case OFFER_ROUTER:
			offer = (*(u8_t*)optarg) & 0x01;
			offer_flag = true;
			break;

		default :
			offer_flag = false;
			break;
	}

	return offer_flag;
}

bool wifi_softap_set_dhcps_lease_time(u32_t minute)
{
	u8_t opmode = wifi_get_opmode();

	if (opmode == WIFI_STATION_MODE || opmode == WIFI_NULL_MODE) {
		return false;
	}

	if (wifi_softap_dhcps_status() == DHCP_STARTED) {
		return false;
	}

	if (minute == 0) {
		return false;
	}

	dhcps_lease_time = minute;
	return true;
}

bool wifi_softap_reset_dhcps_lease_time(void)
{
	u8_t opmode = wifi_get_opmode();

	if (opmode == WIFI_STATION_MODE || opmode == WIFI_NULL_MODE) {
		return false;
	}

	if (wifi_softap_dhcps_status() == DHCP_STARTED) {
		return false;
	}

	dhcps_lease_time = DHCPS_LEASE_TIME_DEF;
	return true;
	}

u32_t wifi_softap_get_dhcps_lease_time(void) // minute
{
	return dhcps_lease_time;
}

bool dhcps_get_ip (u8_t *mac, ip4_addr_t *ip)
{
	struct dhcps_pool *pdhcps_pool = NULL;
	list_node *pnode = plist;

	while (pnode != NULL) {
		pdhcps_pool = pnode->pnode;
		if (memcmp(pdhcps_pool->mac, mac, 6) == 0) {
			memcpy(ip, &pdhcps_pool->ip, sizeof(ip4_addr_t));
			return true;
		}

		pnode = pnode->pnext;
	}

	return false;
}

bool dhcps_get_mac (const ip4_addr_t *ip, u8_t *mac)
{
	struct dhcps_pool *pdhcps_pool = NULL;
	list_node *pnode = plist;

	while (pnode != NULL) {
		pdhcps_pool = pnode->pnode;
		if (memcmp(&pdhcps_pool->ip, ip, sizeof(ip4_addr_t)) == 0) {
			memcpy(mac, pdhcps_pool->mac, 6);
			return true;
		}

		pnode = pnode->pnext;
	}

	return false;
}

int dhcps_status(void)
{
	u8_t num_dhcps_pool = 0;
	list_node* pback_node = NULL;
	list_node* pnode = NULL;
	struct dhcps_pool* pdhcps_pool = NULL;
	pnode = plist;
	CPA("\n-------------------------- DHCP Server Status ------------------------------\n");
	CPA(" DHCP Server:%s   \tInterface:%d\n",
	  wifi_softap_dhcps_status()== DHCP_STARTED ? "On":"Off", (dhcps_get_interface())->num);
	CPA(" Lease Time:%d(min)\tMax Lease Number:%d\n", dhcps_lease_time, DHCPS_MAX_LEASE);
	while (pnode != NULL) {
		pdhcps_pool = pnode->pnode;
		CPA("[%2d] MAC address : " MACSTR "\t", num_dhcps_pool, MAC2STR(pdhcps_pool->mac));
		CPA("ip address : %"U16_F".%"U16_F".%"U16_F".%"U16_F"\n",
			ip4_addr1_16(&pdhcps_pool->ip), ip4_addr2_16(&pdhcps_pool->ip),
			ip4_addr3_16(&pdhcps_pool->ip), ip4_addr4_16(&pdhcps_pool->ip));

		pnode = pnode ->pnext;
		num_dhcps_pool ++;
	}
	CPA("----------------------------------------------------------------------------\n");

	return 0;
}

list_node* dhcps_get_list(void)
{
	return plist;
}

struct netif *dhcps_get_interface(void)
{
	return softap_if;
}

#endif
