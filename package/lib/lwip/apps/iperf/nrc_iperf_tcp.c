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
#include "os.h"
#include "lwip/if_api.h"
#include "nrc_iperf.h"
#include "nrc_iperf_tcp.h"

#include "util_trace.h"

struct client_data {
	iperf_opt_t *option;
	iperf_opt_t *server_option;
	TaskHandle_t task_handle;
	struct client_data *next;
};

#define TCP_SND_RECV_TIMEOUT 15 /* in sec */
#define TCP_SND_RECV_RETRY_MAX 4 /* Timeout retry max */
#define TCP_SERVER_RECV_POLL_SEC 1
#define TCP_CLIENT_STOP_WAIT_MS 5000

static struct client_data *client_list = NULL;

#if !defined(DISABLE_IPERF_APP)
#if defined(LWIP_IPERF) && (LWIP_IPERF == 1)

extern void sys_arch_msleep(u32_t delay_ms);
extern bool wpa_driver_get_associate_status(uint8_t vif);

static void iperf_tcp_client_report(iperf_opt_t *option)
{
	iperf_time_t start_time = 0.0;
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
	CPA("\n[iperf TCP Client Report for server %s%s]\n",
		ipaddr_ntoa(&option->addr), link_info);
	CPA("     Interval        Transfer      Bandwidth\n");
	CPA("  %4.1f - %4.1f sec  %7.2f %6s  %7.2f %6s\n",
	     start_time, end_time, byte_disp, byte_unit_str, bps_disp, bps_unit_str);
	nrc_iperf_spin_unlock();
}

static void iperf_tcp_client_init_payload (iperf_tcp_datagram_t *datagram, int32_t datagram_size)
{
	char *payload;
	int payload_size;
	int i, j;

	payload = (char *)datagram + IPERF_CLIENT_HDR0_SIZE;
	payload_size = datagram_size - IPERF_CLIENT_HDR0_SIZE;

	for (i = 0, j = 0 ; i < payload_size ; i++) {
		payload[i] = '0' + j;
		if (++j == 10)
			j = 0;
	}
}

static void iperf_tcp_client_init_datagram (iperf_opt_t * option, iperf_tcp_datagram_t *datagram)
{
	int32_t amount = option->mAmountInBytes ? (int32_t)option->mAmount :
											  -(int32_t)option->mAmount;

	datagram->client_header.flags = htonl(0);
	datagram->client_header.numThreads = htonl(1);
	datagram->client_header.mPort = htonl(option->mPort);
	datagram->client_header.bufferlen = htonl(0);
	datagram->client_header.mWindowSize = htonl(0);
	datagram->client_header.mAmount = htonl(amount);
	iperf_tcp_client_init_payload(datagram, option->mBufLen);
}

#define MAX_IPERF_TCP_CLIENT_RETRY 20

void iperf_tcp_client(void *pvParameters)
{
	int sock = -1;
	int ret;
	int flag;
	int tosval;
	uint8_t vif = 0;
	iperf_time_t start_time, now, duration;
	struct timeval tv;
	struct sockaddr_storage to, bind;
	int count = 0;
	int err_retry = 0;
	char *buffer = NULL;
	iperf_tcp_datagram_t *datagram = NULL;
	iperf_opt_t * option  = pvParameters;
	TaskHandle_t task_handle = option->task_handle;
	bool transfer_started = false;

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

		sock = socket(AF_INET, SOCK_STREAM, 0);
		if (sock < 0) {
			CPA("create socket failed!\n");
			goto exit;
		}

		bind4->sin_len = sizeof(struct sockaddr_in);
		bind4->sin_family = AF_INET;
		bind4->sin_port = htons(0);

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

		to4->sin_len = sizeof(struct sockaddr_in);
		to4->sin_family = AF_INET;
		to4->sin_port = htons(option->mPort);
		inet_addr_from_ip4addr(&to4->sin_addr, ip_2_ip4(&option->addr));
	}
#endif /* LWIP_IPV4 */

	nrc_iperf_spin_lock();
	CPA("Client connecting to %s, TCP port %d\n", ipaddr_ntoa(&option->addr), option->mPort);
	if(option->mSendInterval > 0)
		CPA("send interval %d ms\n", option->mSendInterval);
	nrc_iperf_spin_unlock();

	/* connect to TCP Server */
	while(1){
		ret = connect(sock, (const struct sockaddr*)&to, sizeof(struct sockaddr_in));
		if (ret == -1) {
			if(count == MAX_IPERF_TCP_CLIENT_RETRY){
				CPA("Connect to iperf server failed!\n");
				goto exit;
			}
			count++;
			sys_arch_msleep(1000);
			CPA("Retrying to connect to iperf server [%d]\n", count);
		} else {
			count = 0;
			break;
		}
	}

	if(option->mNodelay == true) {
		flag = 1;
		ret = setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (void *) &flag, sizeof(int));
		if (ret == -1) {
			CPA("Set socket TCP_NODELAY option failed!\n");
			goto exit;
		}
	}

	tosval = (int)option->mTOS;
	ret = setsockopt(sock, IPPROTO_IP, IP_TOS, (void *) &tosval, sizeof(tosval));
	if (ret == -1) {
		CPA("Set socket IP_TOS option failed!\n");
		goto exit;
	}

	tv.tv_sec = TCP_SND_RECV_TIMEOUT;
	tv.tv_usec = 0;
	ret = setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
	if (ret < 0) {
		CPA("Set socket SO_SNDTIMEO option failed!\n");
	}
	ret = setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
	if (ret < 0) {
		CPA("Set socket SO_RCVTIMEO option failed!\n");
	}

	/* Keep the reusable payload out of the TCP packet heap. */
	buffer = os_malloc(option->mBufLen);
	if (!buffer) {
		CPA("%s data buffer allocation failed (%lu bytes)\n",
			__func__, (unsigned long)option->mBufLen);
		goto exit;
	}
	datagram = (iperf_tcp_datagram_t *)buffer;
	memset(datagram, 0, option->mBufLen);
	iperf_tcp_client_init_datagram(option, datagram);

	iperf_get_time(&start_time);
	duration = option->mAmountInBytes ? 0.0 : (option->mAmount / 100.0);

	option->mSock = sock;
	option->client_info.start_time = start_time;
	option->client_info.duration = duration;
	transfer_started = true;

	vif = wifi_get_vif_id(&option->addr);

	if (option->mInterval > 0) {
		if (xTaskCreate(nrc_iperf_periodic_report, "iperf_tcp_client_report", 1024,
				(void *) option, LWIP_IPERF_TASK_PRIORITY,
				&option->client_info.periodic_report_task) != pdPASS) {
			option->client_info.periodic_report_task = NULL;
			CPA("%s periodic report task creation failed\n", __func__);
		}
	}

	while (1) {
		iperf_get_time(&now);

		if(wpa_driver_get_associate_status(vif) == false) {
			CPA("Wi-Fi connection lost\n");
			option->client_info.end_time = now;
			break;
		}

		if ((!option->mAmountInBytes && iperf_time_expried(start_time, duration)) ||
			(option->mAmountInBytes &&
			 option->client_info.send_byte >= option->mAmount)) {
			option->client_info.end_time = now;
			break;
		}

		if(option->mForceStop)  {
			option->client_info.end_time = now;
			CPA("%s stopped by request\n", __func__);
			break;
		}

		uint32_t send_len = option->mBufLen;
		if (option->mAmountInBytes) {
			uint64_t remaining = option->mAmount - option->client_info.send_byte;
			if (remaining < send_len)
				send_len = (uint32_t)remaining;
		}

		ret = send(sock, datagram, send_len, 0);
		if(ret > 0) {
			option->client_info.send_byte += ret;
			err_retry = 0;
			if(option->mSendInterval > 0)
				sys_arch_msleep(option->mSendInterval);
		} else if(ret == 0) {
			option->mForceStop = 1;
		} else {
			int err = errno;
			if (err == EINTR) {
				continue;
			} else if (err == EAGAIN || err == EWOULDBLOCK) {
				if(err_retry++ < TCP_SND_RECV_RETRY_MAX) {
					sys_arch_msleep(100);
				} else {
					option->mForceStop = 1;
				}
			} else {
				option->mForceStop = 1;
			}
		}
	}

exit:
	nrc_iperf_task_list_del(option);
	if (buffer)
		os_free(buffer);

	if(sock != -1) {
		shutdown(sock, SHUT_RDWR);
		closesocket(sock);
	}

task_exit:
	if(option->client_info.periodic_report_task) {
		sys_arch_msleep(100);
		xTaskNotifyGive(option->client_info.periodic_report_task);
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	}
	if (transfer_started)
		iperf_tcp_client_report(option);
	iperf_option_free(option);
#if DEBUG_IPERF_TASK_HANDLE
	nrc_iperf_spin_lock();
	CPA("%s END [handle:%d]\n", __func__, task_handle);
	nrc_iperf_spin_unlock();
#endif
	vTaskDelete(NULL);
}

static void iperf_tcp_server_report(struct client_data *client)
{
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

	char peer_addr[INET_ADDRSTRLEN] = {0};
	char link_info[80];
	struct sockaddr_in *peer =
		(struct sockaddr_in *)&client->option->server_info.clientaddr;
	ip_addr_t client_addr;
	ip4_addr_t client_ip;

	client_ip.addr = peer->sin_addr.s_addr;
	ip_addr_copy_from_ip4(client_addr, client_ip);
	iperf_format_wireless_link(&client_addr, link_info, sizeof(link_info));

	nrc_iperf_spin_lock();
	CPA("\n[iperf TCP Server Report for client %s%s]\n",
			inet_ntop(AF_INET, &peer->sin_addr, peer_addr, INET_ADDRSTRLEN),
			link_info);
	CPA("[%3d]  %4.1f - %4.1f sec  %7.2f %6s  %7.2f %6s\n",
			client->option->server_info.client_sock,
			start_time, stop_time,
			byte_disp, byte_unit_str,
			bps_disp, bps_unit_str);
	nrc_iperf_spin_unlock();
}

static void tcp_unlink_client(struct client_data *client)
{
	struct client_data *tmp;

	nrc_iperf_spin_lock();
	if (client == client_list) {
		client_list = client_list->next;
	} else {
		for (tmp = client_list; tmp && tmp->next != client; tmp = tmp->next);
		if (tmp)
			tmp->next = client->next;
	}
	nrc_iperf_spin_unlock();
}

ATTR_NC __attribute__((optimize("O3"))) static void tcp_free_client(struct client_data *client)
{
	if (!client) {
		return;
	}
	tcp_unlink_client(client);

	shutdown(client->option->server_info.client_sock, SHUT_RDWR);
	close(client->option->server_info.client_sock);

	if(client->option->server_info.periodic_report_task) {
		sys_arch_msleep(100);
		xTaskNotifyGive(client->option->server_info.periodic_report_task);
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	}

	iperf_tcp_server_report(client);
	mem_free(client->option);
	mem_free(client);
	vTaskDelete(NULL);
}

ATTR_NC __attribute__((optimize("O3"))) static void tcp_process_input(void *pvParameters)
{
	struct client_data *client = (struct client_data *) pvParameters;
	iperf_opt_t *option = client->option;
	int received = 0;
	char buffer[IPERF_DEFAULT_DATA_BUF_LEN];
	iperf_time_t now;
	iperf_get_time(&now);
	option->server_info.start_time = now;
	option->server_info.recv_byte = 0;
	bool exit_flag = false;
	TaskHandle_t task_handle = xTaskGetCurrentTaskHandle();
	iperf_tcp_datagram_t client_header;
	size_t client_header_len = 0;

	client->task_handle = task_handle;
	option->task_handle = task_handle;
	if (option->mInterval > 0) {
		if (xTaskCreate(nrc_iperf_periodic_report, "iperf_tcp_server_report", 1024,
				(void *) option, LWIP_IPERF_TASK_PRIORITY,
				&option->server_info.periodic_report_task) != pdPASS) {
			option->server_info.periodic_report_task = NULL;
			CPA("%s periodic report task creation failed\n", __func__);
		}
	}

#if DEBUG_IPERF_TASK_HANDLE
	nrc_iperf_spin_lock();
	CPA("%s Start [handle:%d]\n", __func__, task_handle);
	nrc_iperf_spin_unlock();
#endif

	while (1) {
		if (option->mForceStop)
			break;

		received = recv(option->server_info.client_sock, buffer, IPERF_DEFAULT_DATA_BUF_LEN, 0);
		if(received > 0){
			if (!option->server_info.start) {
				size_t copy_len = IPERF_CLIENT_HDR0_SIZE - client_header_len;

				if (copy_len > (size_t)received)
					copy_len = received;
				memcpy((uint8_t *)&client_header + client_header_len, buffer, copy_len);
				client_header_len += copy_len;

				if (client_header_len == IPERF_CLIENT_HDR0_SIZE) {
					int32_t amount = ntohl(client_header.client_header.mAmount);

					if (amount >= 0)
						option->server_info.send_byte = amount;
					else
						option->server_info.send_time = -amount / 100.0;

					option->server_info.start = true;
				}
			}
			option->server_info.recv_byte += received;
		} else if (received == 0) {
			CPA("%s Connection closed by the peer.\n", __func__);
			break;
		} else {
			int err = errno;
			if (err == EINTR) {
				continue;
			} else if (err == EAGAIN || err == EWOULDBLOCK) {
				continue;
			} else {
				CPA("recv failed with error: %s\n", strerror(err));
				exit_flag = true;
				break;
			}
		}

		iperf_get_time(&now);
		option->server_info.stop_time = now;
		if (option->server_info.send_time) {
			if ((option->server_info.stop_time - option->server_info.start_time) >= option->server_info.send_time + 1) {
				exit_flag = true;
			}
		}

		if (option->server_info.send_byte) {
			if (option->server_info.recv_byte >= option->server_info.send_byte) {
				exit_flag = true;
			}
		}

		if(exit_flag)
			break;
	}

	iperf_get_time(&option->server_info.stop_time);
	tcp_free_client(client);
}

ATTR_NC __attribute__((optimize("O3"))) static struct client_data *tcp_new_client(iperf_opt_t *option)
{
	socklen_t len = sizeof(struct sockaddr);
	struct client_data *c_data = NULL;
	char local_addr[INET_ADDRSTRLEN];
	char client_addr[INET_ADDRSTRLEN];
	struct sockaddr_in *peer;
	struct timeval tv;
	int flag = 1;

	if ((option->server_info.client_sock
		 = accept(option->mSock, (struct sockaddr *) &option->server_info.clientaddr, &len)) < 0) {
		return NULL;
	}

	if (setsockopt(option->server_info.client_sock, IPPROTO_TCP, TCP_NODELAY, (void *) &flag, sizeof(int)) < 0) {
		close(option->server_info.client_sock);
		option->server_info.client_sock = -1;
		return NULL;
	}

	tv.tv_sec = TCP_SND_RECV_TIMEOUT;
	tv.tv_usec = 0;
	if (setsockopt(option->server_info.client_sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv)) < 0) {
		CPA("Set socket SO_SNDTIMEO option failed!\n");
		close(option->server_info.client_sock);
		option->server_info.client_sock = -1;
		return NULL;
	}
	tv.tv_sec = TCP_SERVER_RECV_POLL_SEC;
	if (setsockopt(option->server_info.client_sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv)) < 0) {
		CPA("Set socket SO_RCVTIMEO option failed!\n");
		close(option->server_info.client_sock);
		option->server_info.client_sock = -1;
		return NULL;
	}

	c_data = (struct client_data *) mem_malloc(sizeof(struct client_data));
	if (!c_data) {
		close(option->server_info.client_sock);
		option->server_info.client_sock = -1;
		return NULL;
	}
	memset(c_data, 0, sizeof(struct client_data));

	c_data->option = (iperf_opt_t *) mem_malloc(sizeof(iperf_opt_t));
	if(!c_data->option) {
		CPA("[%s] option malloc failed\n", __func__);
		close(option->server_info.client_sock);
		option->server_info.client_sock = -1;
		mem_free(c_data);
		return NULL;
	}
	memcpy(c_data->option, option, sizeof(iperf_opt_t));
	c_data->server_option = option;
	peer = (struct sockaddr_in *)&c_data->option->server_info.clientaddr;

	nrc_iperf_spin_lock();
	c_data->next = client_list;
	client_list = c_data;
	nrc_iperf_spin_unlock();

	nrc_iperf_spin_lock();
	CPA("\n[%3d] local %s port %d connected with %s port %d\n",
	  c_data->option->server_info.client_sock,
	  inet_ntop(AF_INET, ip_2_ip4(&c_data->option->addr), local_addr, INET_ADDRSTRLEN),
	  c_data->option->mPort,
	  inet_ntop(AF_INET, &peer->sin_addr, client_addr, INET_ADDRSTRLEN),
	  ntohs(peer->sin_port));
	nrc_iperf_spin_unlock();

	return c_data;
}

static void tcp_discard_client(struct client_data *client)
{
	if (!client)
		return;

	tcp_unlink_client(client);

	if (client->option->server_info.periodic_report_task) {
		xTaskNotifyGive(client->option->server_info.periodic_report_task);
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
	}

	shutdown(client->option->server_info.client_sock, SHUT_RDWR);
	close(client->option->server_info.client_sock);
	mem_free(client->option);
	mem_free(client);
}

static int tcp_count_server_clients(iperf_opt_t *server_option)
{
	struct client_data *client;
	int count = 0;

	nrc_iperf_spin_lock();
	for (client = client_list; client; client = client->next) {
		if (client->server_option == server_option)
			count++;
	}
	nrc_iperf_spin_unlock();
	return count;
}

static bool tcp_stop_server_clients(iperf_opt_t *server_option)
{
	struct client_data *client;
	int elapsed_ms = 0;
	int count;

	nrc_iperf_spin_lock();
	for (client = client_list; client; client = client->next) {
		if (client->server_option != server_option)
			continue;

		client->option->mForceStop = true;
	}
	nrc_iperf_spin_unlock();

	while ((count = tcp_count_server_clients(server_option)) > 0 &&
			elapsed_ms < TCP_CLIENT_STOP_WAIT_MS) {
		sys_arch_msleep(10);
		elapsed_ms += 10;
	}

	if (count > 0) {
		CPA("%s timed out waiting for %d client task(s)\n", __func__, count);
		return false;
	}

	return true;
}

ATTR_NC __attribute__((optimize("O3"))) static void tcp_server_loop(iperf_opt_t *option)
{
	fd_set input_set;
	struct client_data *client;
	struct timeval timeout;

	while (!option->mForceStop) {
		int select_ret;

		FD_ZERO(&input_set);
		FD_SET(option->mSock, &input_set);
		timeout.tv_sec = 1;
		timeout.tv_usec = 0;

		select_ret = select(option->mSock + 1, &input_set, NULL, NULL, &timeout);
		if (select_ret < 0) {
			if (errno == EINTR)
				continue;
			CPA("select error: %s\n", strerror(errno));
			break;
		}
		if (select_ret == 0)
			continue;

		if (FD_ISSET(option->mSock, &input_set)) {
			if ((client = tcp_new_client(option)) != NULL) {
				if (xTaskCreate(tcp_process_input, "iperf_tcp_process_input",
								LWIP_IPERF_TASK_STACK_SIZE, (void *) client, LWIP_IPERF_TASK_PRIORITY + 1,
								&client->task_handle) == pdPASS) {
					client->option->task_handle = client->task_handle;
				} else {
					CPA("iperf TCP client task creation failed\n");
					tcp_discard_client(client);
				}
			} else {
				CPA("error new connection\n");
			}
		}
	}

	nrc_iperf_spin_lock();
	CPA("\n%s %s %s : Stopped!\n", __func__,(option->mUDP) ? "udp":"tcp",
		(option->mThreadMode == kMode_Server)?"server":"client" );
	nrc_iperf_spin_unlock();
}

static int tcp_init_server(unsigned short port, ip_addr_t *bind_addr)
{
	int sock;
	int reuse = 1;
	struct sockaddr_in server_addr;

	if ((sock = socket(PF_INET, SOCK_STREAM, IPPROTO_TCP)) < 0) {
		return -1;
	}

	memset(&server_addr, 0, sizeof(struct sockaddr_in));
	server_addr.sin_family = AF_INET;
	server_addr.sin_port = htons(port);

	if (bind_addr && !ip_addr_isany(bind_addr)) {
		inet_addr_from_ip4addr(&server_addr.sin_addr, ip_2_ip4(bind_addr));
	} else {
		server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
	}

	if (setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(int)) < 0) {
		close(sock);
		return -1;
	}

	if (bind(sock, (struct sockaddr *) &server_addr, sizeof(struct sockaddr_in)) < 0) {
		close(sock);
		return -1;
	}

	if (listen(sock, 3) < 0) {
		close(sock);
		return -1;
	}

	return sock;
}

void tcp_start_server(iperf_opt_t *option)
{
	if ((option->mSock = tcp_init_server(option->mPort, &option->bindAddr)) < 0) {
		return;
	}
	tcp_server_loop(option);
}

void iperf_tcp_server(void *pvParameters)
{
	iperf_opt_t * option  = pvParameters;
	TaskHandle_t task_handle = option->task_handle;
	bool clients_stopped = true;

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
		tcp_start_server(option);
	}
#endif /* LWIP_IPV4 */

	clients_stopped = tcp_stop_server_clients(option);

	nrc_iperf_task_list_del(option);
	shutdown(option->mSock, SHUT_RDWR);
	close(option->mSock);
	option->mSock = -1;

task_exit:
#if DEBUG_IPERF_TASK_HANDLE
	nrc_iperf_spin_lock();
	CPA("%s END [handle:%d]\n", __func__, task_handle);
	nrc_iperf_spin_unlock();
#endif
	if (clients_stopped)
		iperf_option_free(option);
	else
		CPA("%s preserving server option while client tasks exit\n", __func__);
	vTaskDelete(NULL);
}
#endif /* LWIP_IPERF */
#endif /*!defined(DISABLE_IPERF_APP) */
