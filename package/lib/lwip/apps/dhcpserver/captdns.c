/*
 * ----------------------------------------------------------------------------
 * "THE BEER-WARE LICENSE" (Revision 42):
 * Jeroen Domburg <jeroen@spritesmods.com> wrote this file. As long as you retain
 * this notice you can do whatever you want with this stuff. If we meet some day,
 * and you think this stuff is worth it, you can buy me a beer in return.
 * ----------------------------------------------------------------------------
 */


/*
This is a 'captive portal' DNS server: it basically replies with a fixed IP (in this case:
the one of the SoftAP interface of this ESP module) for any and all DNS queries. This can
be used to send mobile phones, tablets etc which connect to the ESP in AP mode directly to
the internal webserver.
*/


#include "nrc_lwip.h"
#include "captdns.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "lwip/sockets.h"
#include "lwip/err.h"

#if LWIP_DHCPS && LWIP_DNS

static int sockFd = -1;
static TaskHandle_t captdnsInit_task_handle = NULL;
/* Interface the DNS socket is bound to; captdnsInit() may move it (e.g. the
 * DHCP server restarted on the bridge after WLAN0). */
static struct netif * volatile captdns_netif = NULL;

static int captdns_bind_netif(int fd, struct netif *netif)
{
	struct ifreq iface;

	memset(&iface, 0, sizeof(iface));
	snprintf(iface.ifr_name, sizeof(iface.ifr_name), "%c%c%d",
			netif->name[0], netif->name[1], netif->num);
	if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface)) < 0) {
		LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE,
				("captdns failed to bind to %s!\n", iface.ifr_name));
		return -1;
	}
	return 0;
}

#define DNS_LEN 512

typedef struct __attribute__((packed))DnsHeader{
	uint16_t id;
	uint8_t flags;
	uint8_t rcode;
	uint16_t qdcount;
	uint16_t ancount;
	uint16_t nscount;
	uint16_t arcount;
} DnsHeader;


typedef struct __attribute__((packed))DnsLabel{
	uint8_t len;
	uint8_t data;
} DnsLabel;


typedef struct __attribute__((packed))DnsQuestionFooter{
	//before: label
	uint16_t type;
	uint16_t class;
} DnsQuestionFooter;


typedef struct __attribute__((packed))DnsResourceFooter{
	//before: label
	uint16_t type;
	uint16_t class;
	uint32_t ttl;
	uint16_t rdlength;
	//after: rdata
} DnsResourceFooter;

typedef struct __attribute__((packed))DnsUriHdr{
	uint16_t prio;
	uint16_t weight;
} DnsUriHdr;


#define FLAG_QR (1<<7)
#define FLAG_AA (1<<2)
#define FLAG_TC (1<<1)
#define FLAG_RD (1<<0)

#define QTYPE_A  1
#define QTYPE_NS 2
#define QTYPE_CNAME 5
#define QTYPE_SOA 6
#define QTYPE_WKS 11
#define QTYPE_PTR 12
#define QTYPE_HINFO 13
#define QTYPE_MINFO 14
#define QTYPE_MX 15
#define QTYPE_TXT 16
#define QTYPE_URI 256

#define QCLASS_IN 1
#define QCLASS_ANY 255
#define QCLASS_URI 256


//Function to put unaligned 16-bit network values
static void setn16(void *pp, int16_t n) {
	char *p=pp;
	*p++=(n>>8);
	*p++=(n&0xff);
}

//Function to put unaligned 32-bit network values
static void setn32(void *pp, int32_t n) {
	char *p=pp;
	*p++=(n>>24)&0xff;
	*p++=(n>>16)&0xff;
	*p++=(n>>8)&0xff;
	*p++=(n&0xff);
}

static uint16_t my_ntohs(uint16_t *in) {
	char *p=(char*)in;
	return ((p[0]<<8)&0xff00)|(p[1]&0xff);
}


//A name that follows more compression pointers than this is dropped. A
//pointer may only point backwards in a valid packet, so a real name needs
//far fewer; the limit ends a pointer loop (e.g. a pointer to itself).
#define DNS_MAX_PTR_JUMPS 16

//Parses a label into a C-string containing a dotted
//Returns pointer to start of next fields in packet, or NULL when the name is
//malformed, leaves the packet or does not fit in res
static char* labelToStr(char *packet, char *labelPtr, int packetSz, char *res, int resMaxLen) {
	int i=0, k;
	int jumps=0;
	char *endPtr=NULL;
	while (1) {
		uint8_t len;
		//the length byte itself must be inside the packet
		if ((labelPtr-packet)>=packetSz) return NULL;
		len=(uint8_t)*labelPtr;
		if (len==0) break;
		if ((len&0xC0)==0) {
			labelPtr++; //skip past length
			if ((labelPtr-packet)+len>packetSz) return NULL;
			//separator, label and the terminating zero must fit
			if (i+(i!=0)+len>=resMaxLen) return NULL;
			//Add separator period if there already is data in res
			if (i!=0) res[i++]='.';
			//Copy label to res
			for (k=0; k<len; k++) res[i++]=*labelPtr++;
		} else if ((len&0xC0)==0xC0) {
			//Compressed label pointer
			if ((labelPtr-packet)+1>=packetSz) return NULL;
			if (++jumps>DNS_MAX_PTR_JUMPS) return NULL;
			//the fields after the name follow the first pointer
			if (endPtr==NULL) endPtr=labelPtr+2;
			int offset=((len&0x3F)<<8)|(uint8_t)labelPtr[1];
			//Check if offset points to somewhere outside of the packet
			if (offset>=packetSz) return NULL;
			labelPtr=&packet[offset];
		} else {
			//0x40 and 0x80 label types are not supported
			return NULL;
		}
	}
	res[i]=0; //zero-terminate
	if (endPtr==NULL) endPtr=labelPtr+1;
	return endPtr;
}


//Converts a dotted hostname to the weird label form dns uses.
//Returns NULL when it does not fit in maxLen bytes
static char *strToLabel(char *str, char *label, int maxLen) {
	char *len=label; //ptr to len byte
	char *p=label+1; //ptr to next label byte to be written
	//one length byte per label, the label bytes and the terminating zero
	if (maxLen<2 || strlen(str)>(size_t)(maxLen-2)) return NULL;
	if (*str==0) {
		*label=0;	//the root name is a single zero byte
		return label+1;
	}
	while (1) {
		if (*str=='.' || *str==0) {
			*len=((p-len)-1);	//write len of label bit
			len=p;				//pos of len for next part
			p++;				//data ptr is one past len
			if (*str==0) break;	//done
			str++;
		} else {
			*p++=*str++;	//copy byte
		}
	}
	*len=0;
	return p; //ptr to first free byte in resp
}


//Bytes left after rend in reply, which must be the array itself
#define DNS_REPLY_ROOM(reply, rend) ((int)(sizeof(reply)-((rend)-(reply))))

//Receive a DNS packet and maybe send a response back
 void captdnsRecv(struct netif *netif, struct sockaddr_in *premote_addr, char *pusrdata, unsigned short length) {
	char buff[DNS_LEN];
	char reply[DNS_LEN];
	int i;
	char *rend=&reply[length];
	char *p=pusrdata;
	DnsHeader *hdr=(DnsHeader*)p;
	DnsHeader *rhdr=(DnsHeader*)&reply[0];
	p+=sizeof(DnsHeader);
	LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("DNS packet: id 0x%X flags 0x%X rcode 0x%X qcnt %d ancnt %d\
		nscount %d arcount %d len %d\n", my_ntohs(&hdr->id), hdr->flags, hdr->rcode, my_ntohs(&hdr->qdcount),\
		my_ntohs(&hdr->ancount), my_ntohs(&hdr->nscount), my_ntohs(&hdr->arcount), length));

	//Some sanity checks:
	if (length>DNS_LEN) return; 								//Packet is longer than DNS implementation allows
	if (length<sizeof(DnsHeader)) return; 						//Packet is too short
	if (hdr->ancount || hdr->nscount || hdr->arcount) return;	//this is a reply, don't know what to do with it
	if (hdr->flags&FLAG_TC) return;								//truncated, can't use this
	//Reply is basically the request plus the needed data
	memcpy(reply, pusrdata, length);
	rhdr->flags|=FLAG_QR;
	for (i=0; i<my_ntohs(&hdr->qdcount); i++) {
		//Grab the labels in the q string
		p=labelToStr(pusrdata, p, length, buff, sizeof(buff));
		if (p==NULL) return;
		if ((p-pusrdata)+(int)sizeof(DnsQuestionFooter)>length) return;	//type and class are not in the packet
		DnsQuestionFooter *qf=(DnsQuestionFooter*)p;
		p+=sizeof(DnsQuestionFooter);
		LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("DNS: Q (type 0x%X class 0x%X) for %s\n",\
			my_ntohs(&qf->type), my_ntohs(&qf->class), buff));

		if (my_ntohs(&qf->type)==QTYPE_A) {
			//They want to know the IPv4 address of something.
			//Build the response.
			rend=strToLabel(buff, rend, DNS_REPLY_ROOM(reply, rend)); //Add the label
			if (rend==NULL) return;
			if (DNS_REPLY_ROOM(reply, rend)<(int)sizeof(DnsResourceFooter)+4) return;	//4 bytes of rdata
			DnsResourceFooter *rf=(DnsResourceFooter *)rend;
			rend+=sizeof(DnsResourceFooter);
			setn16(&rf->type, QTYPE_A);
			setn16(&rf->class, QCLASS_IN);
			setn32(&rf->ttl, 0);
			setn16(&rf->rdlength, 4); //IPv4 addr is 4 bytes;
			/* Reply with the current address of the bound interface. */
			const ip4_addr_t *addr = netif_ip4_addr(netif);
			*rend++=ip4_addr1(addr);
			*rend++=ip4_addr2(addr);
			*rend++=ip4_addr3(addr);
			*rend++=ip4_addr4(addr);
			setn16(&rhdr->ancount, my_ntohs(&rhdr->ancount)+1);
			LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("Added A rec to resp. Resp len is %d\n", (rend-reply)));
		} else if (my_ntohs(&qf->type)==QTYPE_NS) {
			//Give ns server. Basically can be whatever we want because it'll get resolved to our IP later anyway.
			rend=strToLabel(buff, rend, DNS_REPLY_ROOM(reply, rend)); //Add the label
			if (rend==NULL) return;
			if (DNS_REPLY_ROOM(reply, rend)<(int)sizeof(DnsResourceFooter)+4) return;	//4 bytes of rdata
			DnsResourceFooter *rf=(DnsResourceFooter *)rend;
			rend+=sizeof(DnsResourceFooter);
			setn16(&rf->type, QTYPE_NS);
			setn16(&rf->class, QCLASS_IN);
			setn32(&rf->ttl, 0);
			setn16(&rf->rdlength, 4);
			*rend++=2;
			*rend++='n';
			*rend++='s';
			*rend++=0;
			setn16(&rhdr->ancount, my_ntohs(&rhdr->ancount)+1);
			LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("Added NS rec to resp. Resp len is %d\n", (rend-reply)));
		} else if (my_ntohs(&qf->type)==QTYPE_URI) {
			//Give uri to us
			rend=strToLabel(buff, rend, DNS_REPLY_ROOM(reply, rend)); //Add the label
			if (rend==NULL) return;
			if (DNS_REPLY_ROOM(reply, rend)<(int)(sizeof(DnsResourceFooter)+sizeof(DnsUriHdr))+16) return;	//16 bytes of uri
			DnsResourceFooter *rf=(DnsResourceFooter *)rend;
			rend+=sizeof(DnsResourceFooter);
			DnsUriHdr *uh=(DnsUriHdr *)rend;
			rend+=sizeof(DnsUriHdr);
			setn16(&rf->type, QTYPE_URI);
			setn16(&rf->class, QCLASS_URI);
			setn32(&rf->ttl, 0);
			setn16(&rf->rdlength, 4+16);
			setn16(&uh->prio, 10);
			setn16(&uh->weight, 1);
			memcpy(rend, "http://esp.nonet", 16);
			rend+=16;
			setn16(&rhdr->ancount, my_ntohs(&rhdr->ancount)+1);
			LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("Added NS rec to resp. Resp len is %d\n", (rend-reply)));
		}
	}
	//Send the response
	sendto(sockFd,(uint8_t*)reply, rend-reply, 0, (const struct sockaddr *)premote_addr, sizeof(struct sockaddr_in));
}

static void captdnsTask(void *pvParameters) {
	struct netif *netif;
	struct sockaddr_in server_addr;
	int ret;
	struct sockaddr_in from;
	socklen_t fromlen;
	struct ip_info ipconfig;
	char udp_msg[DNS_LEN];

	memset(&ipconfig, 0, sizeof(ipconfig));
	memset(&server_addr, 0, sizeof(server_addr));
	server_addr.sin_family = AF_INET;
	server_addr.sin_addr.s_addr = INADDR_ANY;
	server_addr.sin_port = htons(53);
	server_addr.sin_len = sizeof(server_addr);

	do {
		sockFd=socket(AF_INET, SOCK_DGRAM, 0);
		if (sockFd==-1) {
			LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("captdns_task failed to create sock!\n"));
			vTaskDelay(1000/portTICK_RATE_MS);
		}
	} while (sockFd==-1);

	/* read after sockFd is set: a later captdnsInit() rebinds it itself */
	netif = captdns_netif;
	if (netif && captdns_bind_netif(sockFd, netif) < 0) {
		close(sockFd);
		sockFd = -1;
		captdnsInit_task_handle = NULL;
		vTaskDelete(NULL);
		return;
	}

	do {
		ret=bind(sockFd, (struct sockaddr *)&server_addr, sizeof(server_addr));
		if (ret!=0) {
			LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("captdns_task failed to bind sock!\n"));
			vTaskDelay(1000/portTICK_RATE_MS);
		}
	} while (ret!=0);

	LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("CaptDNS inited.\n"));
	while(1) {
		memset(&from, 0, sizeof(from));
		fromlen=sizeof(struct sockaddr_in);
		ret=recvfrom(sockFd, (uint8_t *)udp_msg, DNS_LEN, 0,(struct sockaddr *)&from,(socklen_t *)&fromlen);
		if (ret>0) captdnsRecv(captdns_netif,&from,udp_msg,ret);
	}

	close(sockFd);
	vTaskDelete(NULL);
}


void captdnsInit(struct netif *netif) {
	if (!netif)
		return;
	LWIP_DEBUGF(DNS_DEBUG | LWIP_DBG_TRACE, ("captdnsInit\n"));
	if (captdnsInit_task_handle && captdns_netif != netif && sockFd >= 0)
		captdns_bind_netif(sockFd, netif);	/* follow the DHCP server */
	captdns_netif = netif;
	if(!captdnsInit_task_handle)
		xTaskCreate(captdnsTask, (const char *)"captdns_task", 1200, NULL, 3, &captdnsInit_task_handle);
}
#endif /* LWIP_DHCPS && LWIP_DNS*/
