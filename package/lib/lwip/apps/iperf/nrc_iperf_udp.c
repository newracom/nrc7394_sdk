/*
 * MIT License
 *
 * Copyright (c) 2021 Newracom, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 */

#include <string.h>
#include <stdbool.h>
#include "util_trace.h"

#include "nrc_iperf.h"
#include "nrc_iperf_tcp.h"

struct udp_client_data {
	iperf_opt_t *option;
	struct udp_client_data *next;
	int32_t base;		/* the client's first id: 0 (iperf 2.0.x) or 1 */
	bool reported;		/* FIN answered; kept a while for FIN retransmits */
	bool hdr16;		/* 16 B UDP header (iperf 2.0.10+): the report goes at 16, else 12 */
};

#define MAX_REPORT_LOG_SIZE 512
/* iperf2 clients retransmit FIN for 2 s (2.0.x: 10 x 250 ms) until the report comes */
#define IPERF_UDP_FIN_LINGER	3.0

char iperf_udp_server_report_log[MAX_REPORT_LOG_SIZE];
size_t iperf_udp_server_report_offset;

extern void sys_arch_msleep(u32_t delay_ms);
extern bool wpa_driver_get_associate_status(uint8_t vif);

#if !defined(DISABLE_IPERF_APP)
#if defined(LWIP_IPERF) && (LWIP_IPERF == 1)

static void iperf_udp_client_init_payload (iperf_udp_datagram_t *datagram, int32_t datagram_size)
{
	char *payload;
	int payload_size;
	int i, j;

	payload = (char *)&datagram->client_header;

	if (ntohl(datagram->client_header.flags) & IPERF_FLAG_HDR_VER1)
		payload += IPERF_CLIENT_HDR1_SIZE;
	else
		payload += IPERF_CLIENT_HDR0_SIZE;

	payload_size = datagram_size - (payload - (char *)datagram);

	for (i = 0, j = 0 ; i < payload_size ; i++)
	{
		payload[i] = '0' + j;

		if (++j == 10)
			j = 0;
	}
}

static void iperf_udp_client_init_datagram (iperf_opt_t * option,
											iperf_udp_datagram_t *datagram)
{
	bool client_header_ver1 = false;
	int32_t amount = option->mAmountInBytes ? (int32_t)option->mAmount :
											  -(int32_t)option->mAmount;

	datagram->id = htonl(0);
	datagram->tv_sec = htonl(0);
	datagram->tv_usec = htonl(0);

	datagram->client_header.flags = htonl(client_header_ver1 ? IPERF_FLAG_HDR_VER1 : 0);
	datagram->client_header.numThreads = htonl(1);
	datagram->client_header.mPort = htonl(option->mPort);
	datagram->client_header.bufferlen = htonl(0);
	datagram->client_header.mWindowSize = htonl(0);
	datagram->client_header.mAmount = htonl(amount);
	if (client_header_ver1)
	{
		datagram->client_header.mRate = htonl(IPERF_DEFAULT_UDP_RATE);
		datagram->client_header.mUDPRateUnits = htonl(0);
		datagram->client_header.mRealTime = htonl(0);
	}

	iperf_udp_client_init_payload(datagram, option->mBufLen);
}

static void iperf_udp_client_report(iperf_opt_t *option)
{
	iperf_time_t start_time = 0;
	iperf_time_t end_time = option->client_info.end_time - option->client_info.start_time;
	iperf_time_t interval = end_time;

	uint64_t byte = option->client_info.send_byte;
	uint32_t bps = byte_to_bps(interval, byte);

	float byte_disp = 0.0f, bps_disp = 0.0f;
	char byte_unit_str[8];
	char bps_unit_str[8];
	char link_info[80];
	char format = option->mFormat;

	iperf_format_output(byte, bps, format,
					&byte_disp, &bps_disp,
					byte_unit_str, sizeof(byte_unit_str),
					bps_unit_str, sizeof(bps_unit_str));

	iperf_format_wireless_link(&option->addr, link_info, sizeof(link_info));

	nrc_iperf_spin_lock();
	CPA("\n[iperf UDP Client Report for server %s%s]\n",
	    ipaddr_ntoa(&option->addr), link_info);
	CPA("  Interval          Transfer      Bandwidth\n");
	CPA("  %4.1f - %4.1f sec  %7.2f %6s  %7.2f %6s\n",
	     start_time, end_time, byte_disp, byte_unit_str, bps_disp, bps_unit_str);
	CPA("  sent : %llu datagrams\n", option->client_info.datagram_cnt);
	nrc_iperf_spin_unlock();
}

static void iperf_udp_client_report_from_server(iperf_server_header_t *header, char format)
{
	iperf_time_t time = ntohl(header->stop_sec) + (ntohl(header->stop_usec) / 1000000.0);
	uint64_t byte = ((uint64_t)ntohl(header->total_len1) << 32) |
						ntohl(header->total_len2);
	int32_t datagrams = ntohl(header->datagrams);
	int32_t errors = ntohl(header->error_cnt);
	iperf_time_t jitter = ntohl(header->jitter1) + (ntohl(header->jitter2) / 1000000.0);

	uint32_t bps = byte_to_bps(time, byte);

	float byte_disp = 0.0f, bps_disp = 0.0f;
	char byte_unit_str[8];
	char bps_unit_str[8];

	iperf_format_output(byte, bps, format,
					&byte_disp, &bps_disp,
					byte_unit_str, sizeof(byte_unit_str),
					bps_unit_str, sizeof(bps_unit_str));

	nrc_iperf_spin_lock();
	CPA("\n  Server Report:\n");
	CPA("  %4.1f - %4.1f sec  %7.2f %6s  %7.2f %6s  %.3f ms  %ld/%ld (%.2f%%)\n",
	     0.0, time,
	     byte_disp, byte_unit_str,
	     bps_disp, bps_unit_str,
	     jitter * 1000.0,
	     errors, datagrams,
	     datagrams > 0 ? ((double)errors * 100.0 / datagrams) : 0.0);
	nrc_iperf_spin_unlock();
}

static int iperf_await_server_fin_packet(iperf_opt_t *option,
											iperf_udp_datagram_t *datagram,
											uint32_t datagram_len,
											const struct sockaddr *to,
											socklen_t tolen)
{
	int rc;
	fd_set readSet;
	struct timeval timeout;
	int ack_success = 0;
	int count = 20;
	int mySocket = option->mSock;
	iperf_udp_datagram_t *buf = NULL;
	struct sockaddr_storage from;
	socklen_t fromlen;

	buf = (iperf_udp_datagram_t *)mem_malloc(IPERF_DEFAULT_DATA_BUF_LEN);
	if (!buf){
		return 0;
	}

	while (--count >= 0) {
		FD_ZERO(&readSet);
		FD_SET(mySocket, &readSet);
		timeout.tv_sec  = 0;
		timeout.tv_usec = 100000; // 100 milliseconds
		rc = select(mySocket + 1, &readSet, NULL, NULL, &timeout);
		if (rc == 0) {
			if (iperf_send(mySocket, (const char *)datagram, datagram_len,
							to, tolen) < 0)
				break;
			continue;
		}
		if (rc < 0) {
			if (errno == EINTR)
				continue;
			break;
		}

		fromlen = sizeof(from);
		rc = recvfrom(mySocket, (char *)buf, IPERF_DEFAULT_DATA_BUF_LEN, 0,
					  (struct sockaddr *)&from, &fromlen);
		if (rc < (IPERF_UDP_DATAGRAM_HDR_SIZE + IPERF_SERVER_HDR0_SIZE))
			continue;

		ack_success = 1;
		break;
	}
	if (!ack_success) {
		CPA("Not received server fin packet\n");
	} else {
		/* the report at 12 (an older server) or 16 (2.0.10+, id2) */
		iperf_server_header_t *sh = (iperf_server_header_t *)&buf->server_header;
		if (!(ntohl(sh->flags) & IPERF_FLAG_HDR_VER1) &&
			rc >= 16 + IPERF_SERVER_HDR0_SIZE)
			sh = (iperf_server_header_t *)((char *)buf + 16);
		iperf_udp_client_report_from_server(sh, option->mFormat);
	}

	mem_free(buf);
	return ack_success;
}

ATTR_NC __attribute__((optimize("O3"))) void iperf_udp_client(void *pvParameters)
{
	int sock = -1;
	int ret;
	iperf_time_t start_time, now, duration;
	struct sockaddr_storage to;
	struct sockaddr_storage bind;
	int tosval;
	uint8_t vif = 0;
	uint32_t packet_count = 0;
	iperf_udp_datagram_t *datagram = NULL;
	iperf_opt_t * option  = pvParameters;
	TaskHandle_t task_handle = option->task_handle;
	bool final_sent = false;

	int alloc_size = (option->mBufLen < IPERF_DEFAULT_DATA_BUF_LEN) ? IPERF_DEFAULT_DATA_BUF_LEN : option->mBufLen;
	const int multisend_num = 3;
	int multisend;

#if DEBUG_IPERF_TASK_HANDLE
	nrc_iperf_spin_lock();
	CPA("%s Start [handle:%d]\n", __func__, task_handle);
	nrc_iperf_spin_unlock();
#endif

#if LWIP_IPV6
	if(IP_IS_V6(&option->addr) && !ip6_addr_isipv4mappedipv6(ip_2_ip6(&option->addr))) {
		CPA("[%s] Unsupported IPV6\n", __func__);
		goto task_exit;
	}
#endif /* LWIP_IPV6 */

	if(nrc_iperf_task_list_add(option) < 0){
		goto task_exit;
	}

	#if LWIP_IPV4
			if(IP_IS_V4(&option->addr)) {
				struct sockaddr_in *to4 = (struct sockaddr_in*)&to;
				struct sockaddr_in *bind4 = (struct sockaddr_in*)&bind;

				memset(&to, 0, sizeof(to));
				memset(&bind, 0, sizeof(bind));

			sock = socket(AF_INET, SOCK_DGRAM, 0);
			if (sock < 0) {
				CPA("create socket failed!\n");
				goto exit;
			}

			bind4->sin_len	  = sizeof(struct sockaddr_in);
			bind4->sin_family = AF_INET;
			bind4->sin_port   = htons(0);

			if (!ip_addr_isany(&option->bindAddr)) {
				inet_addr_from_ip4addr(&bind4->sin_addr, ip_2_ip4(&option->bindAddr));
			} else {
				bind4->sin_addr.s_addr = htonl(INADDR_ANY);
			}

			if (bind(sock, (struct sockaddr*)&bind, sizeof(struct sockaddr_in)) < 0) {
				int err = errno;
				CPA("[%s] bind(%d) returned error: %d.\n", __func__, sock, -err);
				goto exit;
			}

			to4->sin_len	= sizeof(struct sockaddr_in);
			to4->sin_family = AF_INET;
			to4->sin_port	= htons(option->mPort);
			inet_addr_from_ip4addr(&to4->sin_addr, ip_2_ip4(&option->addr));
		}
#endif /* LWIP_IPV4 */

	tosval = (int)option->mTOS;
	ret = setsockopt(sock, IPPROTO_IP, IP_TOS, (void *) &tosval, sizeof(tosval));
	if (ret == -1) {
		CPA("Set socket IP_TOS option failed!\n");
		goto exit;
	}

	datagram = (iperf_udp_datagram_t *)mem_malloc(alloc_size);
	if (!datagram){
		goto exit;
	}
	memset(datagram, 0, alloc_size);

	iperf_udp_client_init_datagram(option, datagram);

	nrc_iperf_spin_lock();
	CPA("------------------------------------------------------------\n");
	CPA("Client connecting to %s, UDP port %d\n",
		ipaddr_ntoa(&option->addr), option->mPort);
	if (option->mAmountInBytes) {
		CPA("Sending %lu bytes with up to %lu byte datagrams\n",
			(unsigned long)option->mAmount, (unsigned long)option->mBufLen);
	} else {
		CPA("Sending %lu byte datagrams, Duration %4.1f sec\n",
			(unsigned long)option->mBufLen, option->mAmount / 100.0);
	}
	CPA("------------------------------------------------------------\n");
	nrc_iperf_spin_unlock();

	iperf_get_time(&start_time);
	duration = option->mAmountInBytes ? 0.0 : (option->mAmount / 100.0);

	option->mSock = sock;
	option->client_info.start_time = start_time;
	option->client_info.duration= duration;

	vif = wifi_get_vif_id(&option->addr);

	if (option->mInterval > 0) {
		if (xTaskCreate(nrc_iperf_periodic_report, "iperf_udp_client_report", 1024,
				(void *) option, LWIP_IPERF_TASK_PRIORITY,
				&option->client_info.periodic_report_task) != pdPASS) {
			option->client_info.periodic_report_task = NULL;
			CPA("%s periodic report task creation failed\n", __func__);
		}
	}

	while (1)
	{
		iperf_get_time(&now);

		if (wpa_driver_get_associate_status(vif)== false){
			option->client_info.end_time = now;
			CPA("Wi-Fi connection lost\n");
			break;
		}

		if (option->mForceStop ||
			(!option->mAmountInBytes && iperf_time_expried(start_time, duration)) ||
			(option->mAmountInBytes &&
			 option->client_info.send_byte >= option->mAmount)) {
			int32_t last_id = packet_count ? ~(int32_t)(packet_count - 1) : -1;

			option->client_info.end_time = now;
			if (packet_count == 0)
				break;

			datagram->id = htonl(last_id);
			datagram->tv_sec = htonl((uint32_t)now);
			datagram->tv_usec = htonl((uint32_t)((now - (uint32_t)now) * 1000000));
			if(iperf_send(sock, (const char *)datagram, option->mBufLen,
				 (struct sockaddr*)&to, sizeof(struct sockaddr_in)) == -1) {
				CPA("[%s] iperf udp server report fail\n", __func__);
			} else {
				final_sent = true;
			}

			break;
		}else{
			for (multisend = 0; multisend < multisend_num; multisend++) {
				uint32_t send_len = option->mBufLen;

				if (option->mAmountInBytes) {
					uint64_t remaining = option->mAmount - option->client_info.send_byte;

					if (remaining == 0)
						break;
					if (remaining <= send_len) {
						send_len = (uint32_t)remaining;
					} else if ((remaining - send_len) < IPERF_UDP_DATAGRAM_HDR_SIZE) {
						send_len -= IPERF_UDP_DATAGRAM_HDR_SIZE -
									(uint32_t)(remaining - send_len);
					}
				}

				if ((packet_count == 0 && send_len < IPERF_UDP_CLIENT_HDR0_SIZE) ||
					(packet_count > 0 && send_len < IPERF_UDP_DATAGRAM_HDR_SIZE)) {
					CPA("%s cannot represent requested byte count with %lu byte datagrams\n",
						__func__, (unsigned long)option->mBufLen);
					option->mForceStop = true;
					break;
				}

				iperf_get_time(&now);
				datagram->id = htonl(packet_count);
				datagram->tv_sec = htonl((uint32_t)now);
				datagram->tv_usec = htonl((uint32_t)((now - (uint32_t)now) * 1000000));
				if (iperf_send(sock, (const char *)datagram, send_len,
						(struct sockaddr*)&to, sizeof(struct sockaddr_in)) < 0) {
					CPA("%s UDP send failed: %s\n", __func__, strerror(errno));
					option->mForceStop = true;
					break;
				}

				option->client_info.datagram_cnt++;
				option->client_info.send_byte += send_len;
				packet_count++;

				if (option->mAmountInBytes &&
					option->client_info.send_byte >= option->mAmount)
					break;
			}

			if (option->mAppRate > 0) {
				iperf_time_t after_send;
				double expected_ms;
				double elapsed_ms;

				iperf_get_time(&after_send);
				expected_ms = ((double)option->client_info.send_byte * 8.0 * 1000.0) /
							  option->mAppRate;
				elapsed_ms = (after_send - start_time) * 1000.0;
				if (expected_ms - elapsed_ms >= 1.0)
					sys_arch_msleep((uint32_t)(expected_ms - elapsed_ms));
			}
		}
	}

	if(option->client_info.periodic_report_task) {
		sys_arch_msleep(100);
		xTaskNotifyGive(option->client_info.periodic_report_task);
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	}

	iperf_udp_client_report(option);

	if (final_sent && wpa_driver_get_associate_status(vif) == true &&
		!ip4_addr_ismulticast(ip_2_ip4(&option->addr))) {
		iperf_await_server_fin_packet(option, datagram, option->mBufLen,
			(struct sockaddr *)&to, sizeof(struct sockaddr_in));
	}

exit:
	nrc_iperf_task_list_del(option);
	if(datagram) mem_free(datagram);
	if(sock!=-1) {
		shutdown(sock, SHUT_RDWR);
		closesocket(sock);
	}

task_exit:
	iperf_option_free(option);
#if DEBUG_IPERF_TASK_HANDLE
	nrc_iperf_spin_lock();
	CPA("%s END [handle:%d]\n", __func__, task_handle);
	nrc_iperf_spin_unlock();
#endif
	vTaskDelete(NULL);
}

static struct udp_client_data *udp_new_client(struct udp_client_data **list, iperf_opt_t *option)
{
	struct udp_client_data *udp_c_data = NULL;

	udp_c_data = (struct udp_client_data *) mem_malloc(sizeof(struct udp_client_data));
	if (!udp_c_data) {
		CPA("[%s] new client malloc failed\n", __func__);
		return NULL;
	}

	memset(udp_c_data, 0, sizeof(struct udp_client_data));

	udp_c_data->option = (iperf_opt_t *) mem_malloc(sizeof(iperf_opt_t));
	if(!udp_c_data->option) {
		CPA("[%s] option malloc failed\n", __func__);
		mem_free(udp_c_data);
		return NULL;
	}
	memcpy(udp_c_data->option, option, sizeof(iperf_opt_t));
	udp_c_data->next = *list;
	*list = udp_c_data;

	if (option->mInterval > 0) {
		if (xTaskCreate(nrc_iperf_periodic_report, "iperf_udp_server_report", 1024,
				(void *) udp_c_data->option, LWIP_IPERF_TASK_PRIORITY,
				&udp_c_data->option->server_info.periodic_report_task) != pdPASS) {
			udp_c_data->option->server_info.periodic_report_task = NULL;
			CPA("%s periodic report task creation failed\n", __func__);
		}
	}
	return udp_c_data;
}

ATTR_NC __attribute__((optimize("O3"))) static struct udp_client_data *find_matching_client(struct udp_client_data *list, iperf_opt_t *option)
{
	struct udp_client_data *client;
	struct udp_client_data *next_client;

	for (client = list; client; client = next_client) {
		next_client = client->next;
		struct sockaddr_in *from_in_client = (struct sockaddr_in *) &client->option->server_info.clientaddr;
		struct sockaddr_in *from = (struct sockaddr_in *) &option->server_info.clientaddr;
		if ((from_in_client->sin_addr.s_addr == from->sin_addr.s_addr)
			&& (from_in_client->sin_port == from->sin_port)) {
			return client;
		}
	}
	return NULL;
}

void iperf_udp_server_results_print(void)
{
	CPA("%s", iperf_udp_server_report_log);
}

/* datagrams the client sent up to the last one seen (from its first id on) */
static int32_t udp_client_total(struct udp_client_data *client)
{
	return client->option->server_info.datagram_seq - client->base;
}

static void iperf_udp_server_report(struct udp_client_data *client)
{
	int32_t total = udp_client_total(client);
	iperf_time_t start_time = 0;
	iperf_time_t stop_time = client->option->server_info.stop_time - client->option->server_info.start_time;
	iperf_time_t interval = stop_time;

	uint64_t byte = client->option->server_info.recv_byte;
	uint32_t bps = byte_to_bps(interval, byte);

	float byte_disp = 0.0f, bps_disp = 0.0f;
	char byte_unit_str[8];
	char bps_unit_str[8];
	char format = client->option->mFormat;

	iperf_format_output(byte, bps, format,
					&byte_disp, &bps_disp,
					byte_unit_str, sizeof(byte_unit_str),
					bps_unit_str, sizeof(bps_unit_str));

	struct sockaddr_in *from = (struct sockaddr_in*)&client->option->server_info.clientaddr;
	char link_info[80];
	ip_addr_t client_addr;
	ip4_addr_t client_ip;

	client_ip.addr = from->sin_addr.s_addr;
	ip_addr_copy_from_ip4(client_addr, client_ip);
	iperf_format_wireless_link(&client_addr, link_info, sizeof(link_info));

	nrc_iperf_spin_lock();
	iperf_reset_report_log(iperf_udp_server_report_log, &iperf_udp_server_report_offset);

	iperf_report_log_append(iperf_udp_server_report_log, &iperf_udp_server_report_offset, MAX_REPORT_LOG_SIZE,
			"\n[iperf UDP Server Report for %s:%d%s]\n",
	     inet_ntoa(from->sin_addr), ntohs(from->sin_port), link_info);

	iperf_report_log_append(iperf_udp_server_report_log, &iperf_udp_server_report_offset, MAX_REPORT_LOG_SIZE,
			"  %4.1f - %4.1f sec  %7.2f %6s  %7.2f %6s  %6.3f ms  %4ld/%5ld (%.2g%%)",
		start_time, stop_time,
		byte_disp, byte_unit_str,
		bps_disp, bps_unit_str,
		client->option->server_info.jitter * 1000,
		client->option->server_info.error_cnt,
		total,
		(double)(client->option->server_info.error_cnt * 100.0) / (total > 0 ? total : 1));

	if (client->option->server_info.outoforder_cnt > 0)
		iperf_report_log_append(iperf_udp_server_report_log, &iperf_udp_server_report_offset, MAX_REPORT_LOG_SIZE,
				"\t OUT_OF_ORDER(%ld)\n", client->option->server_info.outoforder_cnt);
	else
		iperf_report_log_append(iperf_udp_server_report_log, &iperf_udp_server_report_offset, MAX_REPORT_LOG_SIZE,"\n");

	iperf_udp_server_results_print();
	nrc_iperf_spin_unlock();
}


/* the flow is over: stop its interval reports, print its result */
static void udp_client_finish(struct udp_client_data *client)
{
	if (client->reported)
		return;
	client->reported = true;
	if(client->option->server_info.periodic_report_task) {
		sys_arch_msleep(100);
		xTaskNotifyGive(client->option->server_info.periodic_report_task);
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		client->option->server_info.periodic_report_task = NULL;
	}
	if (client->option->server_info.start)
		iperf_udp_server_report(client);
}

ATTR_NC __attribute__((optimize("O3"))) static void udp_free_client(struct udp_client_data **list, struct udp_client_data *client)
{
	struct udp_client_data *tmp;

	if (!client) {
		return;
	}

	if (client == *list) {
		*list = client->next;
	} else {
		for (tmp = *list; tmp && tmp->next != client; tmp = tmp->next);
		if (!tmp)
			return;
		tmp->next = client->next;
	}

	udp_client_finish(client);
	mem_free(client->option);
	mem_free(client);
}


static void iperf_udp_server_init_payload (iperf_udp_datagram_t *datagram)
{
	char *payload;
	int payload_size;
	int i, j;

	payload = (char *)&datagram->server_header;

	if (datagram->server_header.flags & htonl(IPERF_FLAG_HDR_VER1))
		payload += IPERF_SERVER_HDR1_SIZE;
	else
		payload += IPERF_SERVER_HDR0_SIZE;

	payload_size = payload - (char *)datagram;

	for (i = 0, j = 0 ; i < payload_size ; i++)
	{
		payload[i] = '0' + j;

		if (++j == 10)
			j = 0;
	}
}

static void iperf_udp_server_report_to_client (struct udp_client_data *client)
{
	iperf_opt_t *option = client->option;
	const bool server_header_ver1 = true;
	iperf_time_t total_time;
	uint64_t total_len;
	iperf_udp_datagram_t *datagram = NULL;
	struct sockaddr client_addr;

	memcpy (&client_addr, &(option->server_info.clientaddr), sizeof(struct sockaddr));

	if (client_addr.sa_family != AF_INET) {
		CPA("invalid client addr\n");
		return;
	}

	datagram = (iperf_udp_datagram_t *)mem_malloc(IPERF_DEFAULT_DATA_BUF_LEN);
	if (!datagram){
		CPA("datagram malloc failed\n");
		return;
	}
	memset(datagram, 0, IPERF_DEFAULT_DATA_BUF_LEN);

	total_time = option->server_info.stop_time - option->server_info.start_time;
	total_len = option->server_info.recv_byte;

	memset(datagram, 0x0, sizeof(iperf_udp_datagram_t));

	datagram->id = htonl(option->server_info.last_id);
	datagram->server_header.flags = server_header_ver1 ? htonl(IPERF_FLAG_HDR_VER1) : 0;
	datagram->server_header.total_len1 = htonl((total_len >> 32) & 0xffffffff);
	datagram->server_header.total_len2 = htonl(total_len & 0xffffffff);
	datagram->server_header.stop_sec = htonl((int32_t)total_time);
	datagram->server_header.stop_usec = htonl((int32_t)((total_time - ntohl(datagram->server_header.stop_sec)) * 1000000));
	datagram->server_header.error_cnt = htonl(option->server_info.error_cnt) ;
	datagram->server_header.outoforder_cnt = htonl(option->server_info.outoforder_cnt);
	datagram->server_header.datagrams = htonl(udp_client_total(client));
	datagram->server_header.jitter1 = htonl((int32_t)option->server_info.jitter);
	datagram->server_header.jitter2 = htonl((int32_t)((option->server_info.jitter - ntohl(datagram->server_header.jitter1)) * 1000000));

	if (server_header_ver1)
	{
		/* -e, --enhancedreports
		 *  use enhanced reporting giving more tcp/udp and traffic information
		 */
		datagram->server_header.minTransit1 = htonl(0);
		datagram->server_header.minTransit2 = htonl(0);
		datagram->server_header.maxTransit1 = htonl(0);
		datagram->server_header.maxTransit2 = htonl(0);
		datagram->server_header.sumTransit1 = htonl(0);
		datagram->server_header.sumTransit2 = htonl(0);
		datagram->server_header.meanTransit1 = htonl(0);
		datagram->server_header.meanTransit2 = htonl(0);
		datagram->server_header.m2Transit1 = htonl(0);
		datagram->server_header.m2Transit2 = htonl(0);
		datagram->server_header.vdTransit1 = htonl(0);
		datagram->server_header.vdTransit2 = htonl(0);
		datagram->server_header.cntTransit = htonl(0);

		datagram->server_header.IPGcnt = (total_time > 0.0) ?
			htonl((uint32_t)(option->server_info.datagram_cnt / total_time)) : htonl(0);
		datagram->server_header.IPGsum = htonl(1);
	}

	iperf_udp_server_init_payload(datagram);
	/* the report where the client reads it: after its 16 B header (2.0.10+) or 12 B */
	if (client->hdr16) {
		memmove((char *)datagram + 16, &datagram->server_header, sizeof(iperf_server_header_t));
		memset((char *)datagram + 12, 0, 4);
	}
	if (iperf_send(option->mSock, (const char *)datagram,
			IPERF_DEFAULT_UDP_DATAGRAM_SIZE, &client_addr,
			sizeof(struct sockaddr_in)) < 0) {
		CPA("%s failed to send server report: %s\n", __func__, strerror(errno));
	}
	mem_free(datagram);
}

static void iperf_udp_server_measure_jitter (bool first_datagram,
												iperf_time_t tx_time, iperf_time_t rx_time,
												iperf_time_t *jitter, iperf_time_t *transit)
{
	iperf_time_t cur_transit = rx_time - tx_time;
	iperf_time_t diff_transit;

	if (first_datagram) {
		*jitter = 0;
		*transit = cur_transit;
		return;
	}

	diff_transit = cur_transit - *transit;

	if (diff_transit < 0)
		diff_transit = -diff_transit;

	*transit = cur_transit;
	*jitter += (diff_transit - *jitter) / 16.0;
}

ATTR_NC __attribute__((optimize("O3"))) static void iperf_udp_server_recv (iperf_opt_t * option, char *buf, int len)
{
	iperf_time_t now;

	iperf_get_time(&now);

	if (len >= IPERF_UDP_DATAGRAM_HDR_SIZE) {
		iperf_udp_datagram_t *datagram = (iperf_udp_datagram_t *)buf;
		int32_t id = ntohl(datagram->id);
		bool first_datagram = option->server_info.start == 0;

		if (first_datagram) {
			if (len < IPERF_UDP_CLIENT_HDR0_SIZE) {
				CPA("%s short client header: %d bytes\n", __func__, len);
				return;
			}
			int32_t amount = ntohl(datagram->client_header.mAmount);
			if (amount >= 0)
				 option->server_info.send_byte = amount;
			else
				 option->server_info.send_time = -amount / 100.; // sec

			option->server_info.start_time = now;

			option->server_info.datagram_cnt = 1;
			option->server_info.datagram_seq = id + 1;
			option->server_info.error_cnt = 0;
			option->server_info.outoforder_cnt = 0;

			option->server_info.start = 1;
			option->server_info.recv_byte = 0;
			option->server_info.jitter = 0;
			option->server_info.transit = 0;

#if LWIP_IPV4
			if(IP_IS_V4(&option->addr)) {
				struct sockaddr_in *from4 = (struct sockaddr_in*)&option->server_info.clientaddr;
				nrc_iperf_spin_lock();
				CPA("UDP server connected with %s port %d\n",
					   inet_ntoa(from4->sin_addr), ntohs(from4->sin_port));
				nrc_iperf_spin_unlock();
			}
#endif /* LWIP_IPV4 */
		} else 	{
			if (id < 0) {
				/* FIN carries the client's next id: the ids up to it not seen
				 * were lost at the end. Not a count: each FIN retransmit adds 1. */
				int32_t next_id = -id;

				option->server_info.last_id = id;
				if (next_id > option->server_info.datagram_seq) {
					option->server_info.error_cnt += next_id - option->server_info.datagram_seq;
					option->server_info.datagram_seq = next_id;
				}
				option->server_info.done = 1;
			} else {
				option->server_info.datagram_cnt++;

				if (id < option->server_info.datagram_seq) {
					/* CPA("out of order: %d -> %d\n", option->server_info.datagram_seq, id); */
					option->server_info.outoforder_cnt++;
					if(option->server_info.error_cnt>0)
						option->server_info.error_cnt--;
				} else if (id > option->server_info.datagram_seq) {
					/* CPA("lost datagrams: %d, %d -> %d\n", id - option->server_info.datagram_seq,
													option->server_info.datagram_seq, id); */
					option->server_info.error_cnt += id - option->server_info.datagram_seq;
				}
				if (id >= option->server_info.datagram_seq)
					option->server_info.datagram_seq = id + 1;
			}
		}

		if (id >= 0) {
			iperf_time_t tx_time = ntohl(datagram->tv_sec) +
									(ntohl(datagram->tv_usec) / 1000000.0);

			iperf_udp_server_measure_jitter(first_datagram, tx_time, now,
				&option->server_info.jitter, &option->server_info.transit);
			option->server_info.recv_byte += len;
		}
		option->server_info.stop_time = now;
	}
	else {
		nrc_iperf_spin_lock();
		CPA("len=%d\n", len);
		nrc_iperf_spin_unlock();
	}
}

ATTR_NC __attribute__((optimize("O3"))) static void udp_free_all_clients(struct udp_client_data **list)
{
       struct udp_client_data *client = *list;
       struct udp_client_data *next;

       while(client) {
               next = client->next;
               udp_free_client(list, client);
               client = next;
       }

       *list = NULL;
}

/* A new flow may start past its first datagrams (lost while ARP resolved,
 * server started late): count those as lost, as iperf2's own server does.
 * Its header size from the client header flags at 16, as iperf2's server:
 * HEADER_SEQNO64B (2.0.10+) means a 16 B UDP header. */
/* every datagram (FIN included) carries the client header flags at 16;
 * unknown (too short) stays 12, the older layout */
static void udp_client_hdr(struct udp_client_data *client, const uint8_t *dgram, int len)
{
	uint32_t flags;

	if (len >= 20) {
		memcpy(&flags, dgram + 16, 4);
		client->hdr16 = (ntohl(flags) & IPERF_FLAG_SEQNO64B) != 0;
	}
}

static void udp_flow_begin(struct udp_client_data *client, int32_t id,
						   const uint8_t *dgram, int len)
{
	iperf_server_info_t *s = &client->option->server_info;

	udp_client_hdr(client, dgram, len);

	client->base = (id == 0 || id == 1) ? id : 1;
	if (id > client->base) {
		s->error_cnt += id - client->base;
		nrc_iperf_spin_lock();
		CPA("UDP server: first datagram id %ld, %ld earlier lost\n",
			(long)id, (long)(id - client->base));
		nrc_iperf_spin_unlock();
	}
}

/* a flow silent for --rcv-timeout (or 4 of its mean datagram gaps if longer) ended without FIN */
static iperf_time_t udp_idle_limit(iperf_opt_t *option)
{
	iperf_server_info_t *s = &option->server_info;
	iperf_time_t limit = (option->mRcvTimeout ? option->mRcvTimeout :
						  IPERF_DEFAULT_RCV_TIMEOUT_MS) / 1000.0;

	if (s->datagram_cnt > 1) {
		iperf_time_t gap = (s->stop_time - s->start_time) / (s->datagram_cnt - 1);
		if (gap * 4 > limit)
			limit = gap * 4;
	}
	return limit;
}

/* end flows whose FIN never came, drop finished ones past the FIN linger */
static void udp_server_expire(struct udp_client_data **list, iperf_time_t now)
{
	struct udp_client_data *client = *list;
	struct udp_client_data *next;

	while (client) {
		iperf_server_info_t *s = &client->option->server_info;

		next = client->next;
		if (client->reported) {
			if (now - s->stop_time > IPERF_UDP_FIN_LINGER)
				udp_free_client(list, client);
		} else if (now - s->stop_time > udp_idle_limit(client->option)) {
			struct sockaddr_in *from = (struct sockaddr_in *)&s->clientaddr;

			nrc_iperf_spin_lock();
			CPA("UDP server: no FIN from %s port %d (no datagram for %.1f s)\n",
				inet_ntoa(from->sin_addr), ntohs(from->sin_port), now - s->stop_time);
			nrc_iperf_spin_unlock();
			udp_free_client(list, client);
		}
		client = next;
	}
}

uint32_t g_delay = 0;

ATTR_NC __attribute__((optimize("O3"))) void iperf_udp_server(void *pvParameters)
{
	iperf_opt_t * option  = pvParameters;
	int sock = -1;
	int bytes_received;
	int reuse = 1;
	socklen_t sin_size;
	char *buf = NULL;
	struct sockaddr_storage server;
	struct timeval timeout, timeout_recv;
	TaskHandle_t task_handle = option->task_handle;

	/* Setup fd_set structure */
	fd_set fds;

	/* per server: only this task may end its flows (report task notifies it) */
	struct udp_client_data *clients = NULL;
	struct udp_client_data *client = NULL;

#if DEBUG_IPERF_TASK_HANDLE
	nrc_iperf_spin_lock();
	CPA("%s Start [handle:%d]\n", __func__, task_handle);
	nrc_iperf_spin_unlock();
#endif

#if LWIP_IPV6
		if(IP_IS_V6(&option->addr) && !ip6_addr_isipv4mappedipv6(ip_2_ip6(&option->addr))) {
			CPA("[%s] Unsupported IPV6\n", __func__);
			goto task_exit;
		}
#endif /* LWIP_IPV6 */

	if(nrc_iperf_task_list_add(option) < 0){
		goto task_exit;
	}

#if LWIP_IPV4
	if(IP_IS_V4(&option->addr)) {
		struct sockaddr_in *bind4 = (struct sockaddr_in*)&server;

		memset(&server, 0, sizeof(server));

		sock = socket(AF_INET, SOCK_DGRAM, 0);
		if (sock < 0) {
			CPA("create socket failed!\n");
			goto exit;
		}

		bind4->sin_len	= sizeof(*bind4);
		bind4->sin_family = AF_INET;
		bind4->sin_port = htons(option->mPort);
		if (ip_addr_isany(&option->bindAddr)) {
			bind4->sin_addr.s_addr = htonl(INADDR_ANY);
		} else {
			inet_addr_from_ip4addr(&bind4->sin_addr, ip_2_ip4(&option->bindAddr));
		}

		if (setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
			CPA("[%s] SO_REUSEADDR failed: %s\n", __func__, strerror(errno));
			goto exit;
		}

		if (bind(sock, (struct sockaddr*)&server, sizeof(*bind4)) < 0){
			int err = errno;
			CPA("[%s] bind(%d) returned error: %d.\n", __func__, sock, -err);
			goto exit;
		}
	}
#endif /* LWIP_IPV4 */

	option->mSock = sock;

	timeout.tv_sec = 2;
	timeout.tv_usec = 0;
	if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == -1) {
		CPA("setsockopt failed!!");
		goto exit;
	}
	buf = mem_malloc(IPERF_UDP_MAX_RECV_SIZE);
	if (buf == NULL) {
		CPA("No memory\n");
		goto exit;
	}
	memset(buf, 0, IPERF_UDP_MAX_RECV_SIZE);

	sin_size = sizeof(struct sockaddr_storage);
	timeout_recv.tv_sec = 0;
	timeout_recv.tv_usec = 0;

	iperf_time_t now, last_expire = 0;

	while(!option->mForceStop){
		iperf_get_time(&now);
		if (now - last_expire >= 0.5) {
			last_expire = now;
			udp_server_expire(&clients, now);
		}

		FD_ZERO(&fds);
		FD_SET(sock, &fds);

		int select_ret = select(sock + 1, &fds, NULL, NULL, &timeout_recv);
		if (select_ret == 0) {
			sys_arch_msleep(5);
			continue;
		}
		if (select_ret < 0) {
			if (errno != EINTR)
				CPA("%s select failed: %s\n", __func__, strerror(errno));
			continue;
		}

		sin_size = sizeof(struct sockaddr_storage);
		bytes_received = recvfrom(sock, buf, IPERF_UDP_MAX_RECV_SIZE, 0,
			(struct sockaddr *) &option->server_info.clientaddr, &sin_size);
		if (bytes_received < 0) {
			if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
				CPA("%s recvfrom failed: %s\n", __func__, strerror(errno));
			continue;
		}
		if (bytes_received < IPERF_UDP_DATAGRAM_HDR_SIZE) {
			CPA("%s short datagram: %d bytes\n", __func__, bytes_received);
			continue;
		}

		iperf_udp_datagram_t *datagram = (iperf_udp_datagram_t *)buf;
		int32_t id = ntohl(datagram->id);

		client = find_matching_client(clients, option);

		if (client && client->reported) {
			/* finished flow: a FIN retransmit means our report was lost */
			if (id < 0) {
				udp_client_hdr(client, (const uint8_t *)buf, bytes_received);
				iperf_udp_server_report_to_client(client);
			}
			continue;
		}
		if (!client) {
			/* a FIN without its flow is a leftover; anything else starts one */
			if (id < 0)
				continue;
			if ((client = udp_new_client(&clients, option)) == NULL) {
				CPA("[%s] failed to create new client\n", __func__);
				continue;
			}
			client->option->server_info.stop_time = now;
		}

		bool first = !client->option->server_info.start;

		iperf_udp_server_recv(client->option, buf, bytes_received);
		if (first && client->option->server_info.start)
			udp_flow_begin(client, id, (const uint8_t *)buf, bytes_received);

		if (client->option->server_info.done) {
			udp_client_hdr(client, (const uint8_t *)buf, bytes_received);
			iperf_udp_server_report_to_client(client);
			udp_client_finish(client);
		}
	}

	for (client = clients; client; client = client->next) {
		if (!client->reported && client->option->server_info.start)
			iperf_udp_server_report_to_client(client);
	}

	nrc_iperf_spin_lock();
	CPA("\n%s %s %s : Stopped!\n", __func__,(option->mUDP) ? "udp":"tcp",
		(option->mThreadMode == kMode_Server)?"server":"client" );
	nrc_iperf_spin_unlock();

	udp_free_all_clients(&clients);

exit:
	nrc_iperf_task_list_del(option);
	if(buf) mem_free(buf);
	if(sock!=-1) {
		shutdown(sock, SHUT_RDWR);
		closesocket(sock);
	}

task_exit:
	iperf_option_free(option);
	vTaskDelete(NULL);
}
#endif /* LWIP_IPERF */
#endif /*!defined(DISABLE_IPERF_APP) */
