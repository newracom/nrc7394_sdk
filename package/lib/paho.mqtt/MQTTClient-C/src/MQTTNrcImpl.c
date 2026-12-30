/*
 * MIT License
 *
 * Copyright (c) 2020 Newracom, Inc.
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

#include "MQTTNrcImpl.h"

#if defined(NRC_MQTT_TLS_RECOVERY)
#include "lwip/priv/sockets_priv.h"
#include "lwip/api.h"
#include "lwip/priv/tcp_priv.h"
#include "nrc_ps_type.h"
#include "mbedtls/platform_util.h"
#endif

#include <stdbool.h>

#include "lwip/opt.h"
#include "lwip/netif.h"
#include "lwip/tcpip.h"
#include "lwip/sys.h"
#include "lwip/netdb.h"

#if LWIP_SOCKET
#include "lwip/sockets.h"
#endif

#include "system.h"

#if defined( SUPPORT_MBEDTLS )
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/ssl_ciphersuites.h"
//#include "mbedtls/certs.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/debug.h"
#if defined(CONFIG_NRC_PLATFORM_ENTROPY)
#include "mbedtls/platform_util.h"
#include "nrc_drbg.h"
#endif
#endif

#include "nrc_sdk.h"

#if defined( SUPPORT_MBEDTLS )
typedef struct {
	mbedtls_ssl_context ssl_ctx;        /* mbedtls ssl context */
	mbedtls_net_context net_ctx;        /* Fill in socket id */
	mbedtls_ssl_config ssl_conf;        /* SSL configuration */
	mbedtls_x509_crt cacert;
	mbedtls_x509_crt clicert;
	mbedtls_pk_context pkey;
	mbedtls_entropy_context entropy;
	mbedtls_ctr_drbg_context ctr_drbg;
} mqtt_ssl_t;

#if defined(NRC_TLS_FAST_PROFILE)
/* Prefer the lowest-cost PFS suites accepted by AWS IoT Core. Keep RSA and
 * ECDSA server-auth fallbacks so the profile is not tied to one server cert. */
static const int mqtt_tls_ciphersuites[] = {
	MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
	MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
	MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
	MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
	0
};

#if MBEDTLS_VERSION_MAJOR >= 3
/* IANA NamedGroup 23 is secp256r1. */
static const uint16_t mqtt_tls_groups[] = { 23u, 0u };
#else
static const mbedtls_ecp_group_id mqtt_tls_curves[] = {
	MBEDTLS_ECP_DP_SECP256R1,
	MBEDTLS_ECP_DP_NONE
};
#endif
#endif
#endif

int ThreadStart(Thread* thread, void (*fn)(void*), void* arg)
{
	int rc = 0;
	uint16_t usTaskStackSize = MQTT_TASK_STACK_SIZE;
	UBaseType_t uxTaskPriority = uxTaskPriorityGet(NULL); /* set the priority as the same as the calling task*/

	if (thread == NULL || fn == NULL || thread->task != NULL)
		return pdFAIL;

	thread->stop_requested = pdFALSE;
	thread->stopped = pdFALSE;
	rc = xTaskCreate(fn,    /* The function that implements the task. */
		"MQTTTask",         /* Just a text name for the task to aid debugging. */
		usTaskStackSize,    /* The stack size is defined in FreeRTOSIPConfig.h. */
		arg,                /* The task parameter, not used in this case. */
		uxTaskPriority,     /* The priority assigned to the task is defined in FreeRTOSConfig.h. */
		&thread->task);     /* The task handle is not used. */

	return rc;
}

void MutexInit(Mutex* mutex)
{
	mutex->sem = xSemaphoreCreateMutex();
}

void MutexDestroy(Mutex* mutex)
{
	if (mutex != NULL && mutex->sem != NULL) {
		vSemaphoreDelete(mutex->sem);
		mutex->sem = NULL;
	}
}

int MutexLock(Mutex* mutex)
{
	return xSemaphoreTake(mutex->sem, portMAX_DELAY);
}

int MutexUnlock(Mutex* mutex)
{
	return xSemaphoreGive(mutex->sem);
}

void TimerCountdownMS(Timer* timer, unsigned int timeout_ms)
{
	timer->xTicksToWait = timeout_ms / portTICK_PERIOD_MS; /* convert milliseconds to ticks */
	vTaskSetTimeOutState(&timer->xTimeOut); /* Record the time at which this function was entered. */
}

void TimerCountdown(Timer* timer, unsigned int timeout)
{
	TimerCountdownMS(timer, timeout * 1000);
}

int TimerLeftMS(Timer* timer)
{
	xTaskCheckForTimeOut(&timer->xTimeOut, &timer->xTicksToWait); /* updates xTicksToWait to the number left */
	return (timer->xTicksToWait < 0) ? 0 : (timer->xTicksToWait * portTICK_PERIOD_MS);
}

char TimerIsExpired(Timer* timer)
{
	return xTaskCheckForTimeOut(&timer->xTimeOut, &timer->xTicksToWait) == pdTRUE;
}

void TimerInit(Timer* timer)
{
	timer->xTicksToWait = 0;
	memset(&timer->xTimeOut, '\0', sizeof(timer->xTimeOut));
}

int nrc_sock_read(Network* n, unsigned char* buffer, int len, int timeout_ms)
{
	int rc = 0;
	int recvlen = 0;
	int ret = -1;
	fd_set fdset;
	struct timeval tv;

	FD_ZERO(&fdset);
	FD_SET(n->my_socket, &fdset);

	tv.tv_sec = timeout_ms / 1000;
	tv.tv_usec = (timeout_ms % 1000) * 1000;

	ret = select(n->my_socket + 1, &fdset, NULL, NULL, &tv);

	if (ret < 0) {
		return -10;
	} else if (ret == 0) {
		/* timeout */
		return ret;
	} else if (ret == 1) {
		do {
			rc = recv(n->my_socket, buffer + recvlen, len - recvlen, 0);
			if (rc > 0) {
				recvlen += rc;
			} else {
				return -30;
			}
		} while (recvlen < len);
	}
	return recvlen;
}

int nrc_sock_write(Network* n, unsigned char* buffer, int len, int timeout_ms)
{
	int rc = 0;
	int ret = -1;
	fd_set fdset;
	struct timeval tv;

	FD_ZERO(&fdset);
	FD_SET(n->my_socket, &fdset);

	tv.tv_sec = timeout_ms / 1000;
	tv.tv_usec = (timeout_ms % 1000) * 1000;

	ret = select(n->my_socket + 1, NULL, &fdset, NULL, &tv);

	if (ret < 0) {
		/* error */
		return -1;
	} else if (ret == 0) {
		/* timeout */
		return ret;
	} else if (ret == 1) {
		rc = write(n->my_socket, buffer, len);
	}

	return rc;
}

void NetworkInit(Network* n)
{
	n->my_socket = -1;
	n->mqttread = nrc_sock_read;
	n->mqttwrite = nrc_sock_write;
#if defined(INCLUDE_MQTT_RECOVERY)
	n->recovered = false;
#endif
}

int NetworkConnect(Network* n, char* addr, int port)
{
	struct sockaddr_in address;
	int rc = -1;
	struct addrinfo *result = NULL;
	struct addrinfo hints = {0, AF_UNSPEC, SOCK_STREAM, IPPROTO_TCP, 0, NULL, NULL, NULL};

	if ((rc = getaddrinfo(addr, NULL, &hints, &result)) == 0) {
		struct addrinfo *res = result;
		/* prefer ip4 addresses */
		while (res) {
			if (res->ai_family == AF_INET) {
				result = res;
				break;
			}
			res = res->ai_next;
		}

		if (result->ai_family == AF_INET) {
			address.sin_port = htons(port);
			address.sin_family = AF_INET;
			address.sin_addr = ((struct sockaddr_in *)(result->ai_addr))->sin_addr;
#if !defined(INCLUDE_MEASURE_AIRTIME)
			nrc_usr_print("[%s]ip address found: %s port %d\n",
				__func__, inet_ntoa(address.sin_addr), ntohs(address.sin_port));
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
		} else {
			rc = -1;
		}
		freeaddrinfo(result);
	}

	/* create client socket */
	if (rc == 0) {
		int opval = 1;
#if defined(INCLUDE_MQTT_RECOVERY)
		int conn_socket[MEMP_NUM_NETCONN];

		if (lwip_get_sockfd_array(SOCK_STREAM, conn_socket, NULL, (struct sockaddr *)&address) > 0) {
			n->my_socket = conn_socket[0];
			n->recovered = true;
			nrc_usr_print("[%s] Socket(%d) recovered\n", __func__, n->my_socket);
			nrc_usr_print("     ip address: %s port %d\n",
				inet_ntoa(address.sin_addr), ntohs(address.sin_port));
			return rc;
		} else {
			nrc_usr_print("[%s] Fail to recover Socket(%d)\n", __func__, n->my_socket);
			nrc_usr_print("     ip address: %s port %d\n",
				inet_ntoa(address.sin_addr), ntohs(address.sin_port));
		}
#endif /* defined(INCLUDE_MQTT_RECOVERY) */

		//n->my_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		n->my_socket = socket(AF_INET, SOCK_STREAM, 0);
		if (n->my_socket < 0) {
			nrc_usr_print("[%s]Socket is not found: %d\n", __func__,
				n->my_socket);
			return -1;
		}
		/* connect remote servers*/
		rc = connect(n->my_socket, (struct sockaddr *)&address, sizeof(address));
		if (rc < 0) {
			if (n->my_socket >= 0) {
				nrc_usr_print("Shutting down and close socket %d\n",n->my_socket);
				shutdown(n->my_socket, SHUT_RDWR);
				close(n->my_socket);
			}
			nrc_usr_print("[%s] error: mqtt socket connect fail: rc=%d\n", __func__, rc);
			return -2;
		}

		setsockopt(n->my_socket, IPPROTO_TCP, TCP_NODELAY, &opval, sizeof(opval));
	}

	return rc;
}

int NetworkDisconnect(Network* n)
{
	int sock = n->my_socket;

	shutdown(sock, SHUT_RDWR);
	close(sock);

	return 0;
}

#if defined( SUPPORT_MBEDTLS )
#if !defined(CONFIG_NRC_PLATFORM_ENTROPY)
u32_t mqtt_avRandom()
{
	return (((u32_t)rand() << 16) + rand());
}
#endif

static int mqtt_ssl_random(void *p_rng, unsigned char *output, size_t output_len)
{
#if defined(CONFIG_NRC_PLATFORM_ENTROPY)
	unsigned char *start = output;
	size_t remaining = output_len;

	(void)p_rng;
	if (output == NULL && output_len != 0u)
		return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;

	while (remaining > 0u) {
		size_t chunk = remaining > NRC_DRBG_MAX_REQUEST ?
			NRC_DRBG_MAX_REQUEST : remaining;

		if (nrc_drbg_get(output, chunk) != NRC_DRBG_SUCCESS) {
			mbedtls_platform_zeroize(start, output_len);
			return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
		}
		output += chunk;
		remaining -= chunk;
	}
#else
	uint32_t rnglen = output_len;
	uint8_t   rngoffset = 0;

	(void)p_rng;
	while (rnglen > 0) {
		*(output + rngoffset) = (unsigned char)mqtt_avRandom() ;
		rngoffset++;
		rnglen--;
	}
#endif
	return 0;
}

static void mqtt_ssl_debug( void *ctx, int level, const char *file, int line, const char *str )
{
	nrc_usr_print("[%s:%d] %s\n", file, line, str);
}

int mqtt_real_confirm(int verify_result)
{
#define VERIFY_ITEM(Result, Item, ErrMsg) \
	do { \
		if (((Result) & (Item)) != 0) { \
			nrc_usr_print(ErrMsg); \
		} \
	} while (0)

	nrc_usr_print("certificate verification result: 0x%02x\n", verify_result);
	VERIFY_ITEM(verify_result, MBEDTLS_X509_BADCERT_EXPIRED, " ! fail ! server certificate has expired\n");
	VERIFY_ITEM(verify_result, MBEDTLS_X509_BADCERT_REVOKED, " ! fail ! server certificate has been revoked\n");
	VERIFY_ITEM(verify_result, MBEDTLS_X509_BADCERT_CN_MISMATCH, " ! fail ! CN mismatch\n");
	VERIFY_ITEM(verify_result, MBEDTLS_X509_BADCERT_NOT_TRUSTED, " ! fail ! self-signed or not signed by a trusted CA\n");

	return 0;
}

#if !defined( RELEASE )
static int ssl_parse_crt(mbedtls_x509_crt *crt)
{
	char buf[1024];
	mbedtls_x509_crt *local_crt = crt;
	int i = 0;
	while (local_crt) {
		nrc_usr_print("\n########## %d\n", i);
		mbedtls_x509_crt_info(buf, sizeof(buf) - 1, "", local_crt);
		char str[512];
		const char *start, *cur;
		start = buf;
		for (cur = buf; *cur != '\0'; cur++) {
			if (*cur == '\n') {
				size_t len = cur - start + 1;
				if (len > 511) {
					len = 511;
				}
				memcpy(str, start, len);
				str[len] = '\0';
				start = cur + 1;
				nrc_usr_print("- %s", str);
			}
		}
		nrc_usr_print("crt content:%d!\n####################\n", strlen(buf));
		local_crt = local_crt->next;
		i++;
	}
	return i;
}
#endif

int mqtt_ssl_read_all(Network *n, unsigned char *buffer, int len, int timeout_ms)
{
	size_t readLen = 0;
	int ret = -1;
	mqtt_ssl_t *ssl;
	Timer timer;
	bool use_timeout = timeout_ms > 0;

	if (!n || !buffer || len <= 0)
		return -1;
	ssl = (mqtt_ssl_t *)(n->my_socket);
	if (!ssl)
		return -1;

	if (use_timeout) {
		TimerInit(&timer);
		TimerCountdownMS(&timer, (unsigned int)timeout_ms);
	}

	mbedtls_ssl_conf_read_timeout(&ssl->ssl_conf, timeout_ms);
	while (readLen < len) {
		ret = mbedtls_ssl_read(&ssl->ssl_ctx, (unsigned char *)(buffer + readLen), (len - readLen));
		if (ret > 0) {
			readLen += ret;
		} else if (ret == 0) {
			nrc_usr_print("[MQTT] TLS peer closed connection read=%u/%d\n",
			              (unsigned)readLen, len);
			return -2; // eof
		} else if (ret == MBEDTLS_ERR_SSL_TIMEOUT) {
			if (readLen == 0)
				return 0;
			nrc_usr_print("[MQTT] TLS read timeout after partial packet read=%u/%d\n",
			              (unsigned)readLen, len);
			return -1;
		} else if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
		           ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
			if (use_timeout && TimerIsExpired(&timer)) {
				if (readLen == 0)
					return 0;
				nrc_usr_print("[MQTT] TLS read poll expired after partial packet "
				              "read=%u/%d\n", (unsigned)readLen, len);
				return -1;
			}
			vTaskDelay(pdMS_TO_TICKS(1));
		} else {
			if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
				nrc_usr_print("[MQTT] TLS peer close notify read=%u/%d\n",
				              (unsigned)readLen, len);
				return -2;
			}
			nrc_usr_print("[MQTT] TLS read failed rc=%d (-0x%04x) read=%u/%d\n",
			              ret, (unsigned)(-ret), (unsigned)readLen, len);
			return -1; //Connnection error
		}
	}
	return readLen;
}

int mqtt_ssl_write_all(Network *n, unsigned char *buffer, int len, int timeout_ms)
{
	size_t writtenLen = 0;
	int ret = -1;

	while (writtenLen < len) {
		ret = mbedtls_ssl_write((mbedtls_ssl_context*)(n->my_socket), (unsigned char *)(buffer + writtenLen), (len - writtenLen));
		if (ret > 0) {
			writtenLen += ret;
			continue;
		} else if (ret == 0) {
			return writtenLen;
		} else {
			return -1; //Connnection error
		}
	}
	return writtenLen;
}

#define MQTT_TLS_HANDSHAKE_POLL_MS 10u

static int mqtt_ssl_handshake(mqtt_ssl_t *ssl, unsigned int timeout_ms)
{
	Timer timer;
	int ret;
	int block_ret;
	bool use_timeout = timeout_ms > 0u;
#if defined(NRC_TLS_TIMING)
	TickType_t start_tick;
	uint32_t want_read_count = 0u;
	uint32_t want_write_count = 0u;
#endif

	if (!ssl)
		return MBEDTLS_ERR_NET_SOCKET_FAILED;

#if defined(NRC_TLS_TIMING)
	start_tick = xTaskGetTickCount();
#endif

	if (use_timeout) {
		if (mbedtls_net_set_nonblock(&ssl->net_ctx) != 0)
			return MBEDTLS_ERR_NET_SOCKET_FAILED;
		/* f_recv_timeout takes precedence and blocks forever when its timeout is 0. */
		mbedtls_ssl_set_bio(&ssl->ssl_ctx, &ssl->net_ctx, mbedtls_net_send,
		                    mbedtls_net_recv, NULL);
		TimerInit(&timer);
		TimerCountdownMS(&timer, timeout_ms);
	}

	for (;;) {
		ret = mbedtls_ssl_handshake(&ssl->ssl_ctx);
		if (ret == 0)
			break;
		if (ret != MBEDTLS_ERR_SSL_WANT_READ &&
		    ret != MBEDTLS_ERR_SSL_WANT_WRITE)
			break;
#if defined(NRC_TLS_TIMING)
		if (ret == MBEDTLS_ERR_SSL_WANT_READ)
			want_read_count++;
		else
			want_write_count++;
#endif
		if (use_timeout && TimerIsExpired(&timer)) {
			ret = MBEDTLS_ERR_SSL_TIMEOUT;
			break;
		}
		if (use_timeout)
			vTaskDelay(pdMS_TO_TICKS(MQTT_TLS_HANDSHAKE_POLL_MS));
	}

	if (use_timeout) {
		block_ret = mbedtls_net_set_block(&ssl->net_ctx);
		mbedtls_ssl_set_bio(&ssl->ssl_ctx, &ssl->net_ctx, mbedtls_net_send,
		                    mbedtls_net_recv, mbedtls_net_recv_timeout);
		if (ret == 0 && block_ret != 0)
			ret = MBEDTLS_ERR_NET_SOCKET_FAILED;
	}

#if defined(NRC_TLS_TIMING)
	nrc_usr_print("[TLS][MQTT] handshake_ms=%u want_read=%u want_write=%u\n",
	              (unsigned)((xTaskGetTickCount() - start_tick) *
	                         portTICK_PERIOD_MS),
	              (unsigned)want_read_count,
	              (unsigned)want_write_count);
#endif

	return ret;
}

void mqtt_ssl_disconnect(Network *n)
{
	mqtt_ssl_t *ssl = (mqtt_ssl_t *)(n->my_socket);
	if (ssl == NULL)
		return;

	mbedtls_ssl_close_notify(&ssl->ssl_ctx);
	mbedtls_net_free(&ssl->net_ctx);
#if defined(MBEDTLS_X509_CRT_PARSE_C)
	mbedtls_x509_crt_free( &ssl->cacert);
	if ((ssl->pkey).MBEDTLS_PRIVATE(pk_info) != NULL) {
		mbedtls_x509_crt_free(&ssl->clicert);
		mbedtls_pk_free(&ssl->pkey);
	}
#endif
	mbedtls_ssl_free(&ssl->ssl_ctx);
	mbedtls_ssl_config_free(&ssl->ssl_conf);
	mbedtls_ctr_drbg_free(&ssl->ctr_drbg);
	mbedtls_entropy_free(&ssl->entropy);
}

#if defined(NRC_MQTT_TLS_RECOVERY)
#define NRC_TLS_RETENTION_MAGIC 0x43545332u

static ATTR_RETENTION_INFO struct {
	uint32_t magic;
	size_t len;
	int fd;
	struct sockaddr_in local;
	struct sockaddr_in peer;
	unsigned char data[2304];
} tls_snapshot;

void NetworkClearTLSRetention(void)
{
	mbedtls_platform_zeroize(&tls_snapshot, sizeof(tls_snapshot));
}

static bool snapshot_socket_names(int fd, struct sockaddr_in *local,
		struct sockaddr_in *peer)
{
	socklen_t local_len = sizeof(*local);
	socklen_t peer_len = sizeof(*peer);

	return lwip_getsockname(fd, (struct sockaddr *)local, &local_len) == 0 &&
	       lwip_getpeername(fd, (struct sockaddr *)peer, &peer_len) == 0 &&
	       local_len == sizeof(*local) && peer_len == sizeof(*peer) &&
	       local->sin_family == AF_INET && peer->sin_family == AF_INET;
}

void NetworkPrepareTLSRetention(Network *network)
{
	NetworkClearTLSRetention();
	mqtt_ssl_t *ssl = (mqtt_ssl_t *)network->my_socket;
	if (!ssl || ssl->net_ctx.fd < 0 || network->mqttread != mqtt_ssl_read_all ||
	    mbedtls_ssl_get_verify_result(&ssl->ssl_ctx) != 0)
		return;

	tls_snapshot.fd = ssl->net_ctx.fd;
	size_t len = 0;
	int rc = MBEDTLS_ERR_SSL_BAD_INPUT_DATA;
	if (snapshot_socket_names(ssl->net_ctx.fd, &tls_snapshot.local,
	                          &tls_snapshot.peer))
		rc = mbedtls_ssl_context_save_stream(&ssl->ssl_ctx, tls_snapshot.data,
		                            sizeof(tls_snapshot.data), &len);

	if (rc == 0)
		tls_snapshot.len = len;
	else
		NetworkClearTLSRetention();
	nrc_usr_print("[TLS-RETENTION] prepared=%u rc=%d\n",
	              (unsigned)tls_snapshot.len, rc);
}

void NetworkCommitTLSRetention(int saved)
{
	if (!tls_snapshot.len)
		return;

	struct lwip_sock *sock = lwip_socket_dbg_get_socket(tls_snapshot.fd);
	if (saved <= 0 || !sock || !sock->conn ||
	    NETCONNTYPE_GROUP(sock->conn->type) != NETCONN_TCP)
		goto discard;

	struct tcp_pcb *pcb = sock->conn->pcb.tcp;
	if (!pcb || pcb->state != ESTABLISHED || pcb->unacked || pcb->unsent ||
	    sock->lastdata.pbuf || sock->rcvevent)
		goto discard;
#if TCP_QUEUE_OOSEQ
	if (pcb->ooseq)
		goto discard;
#endif
	tls_snapshot.magic = NRC_TLS_RETENTION_MAGIC;
	return;

discard:
	NetworkClearTLSRetention();
}

int NetworkRestoreTLSRetention(Network *network, const char *host)
{
	if (tls_snapshot.magic != NRC_TLS_RETENTION_MAGIC ||
	    tls_snapshot.len == 0 ||
	    tls_snapshot.len > sizeof(tls_snapshot.data)) {
		NetworkClearTLSRetention();
		return -1;
	}

	int fd = tls_snapshot.fd;
	struct sockaddr_in local, peer;
	if (fd < 0 || !snapshot_socket_names(fd, &local, &peer) ||
	    local.sin_port != tls_snapshot.local.sin_port ||
	    local.sin_addr.s_addr != tls_snapshot.local.sin_addr.s_addr ||
	    peer.sin_port != tls_snapshot.peer.sin_port ||
	    peer.sin_addr.s_addr != tls_snapshot.peer.sin_addr.s_addr) {
		NetworkClearTLSRetention();
		return -1;
	}

	tls_snapshot.magic = 0;
	mqtt_ssl_t *ssl = (mqtt_ssl_t *)pvPortMalloc(sizeof(*ssl));
	if (!ssl) {
		NetworkClearTLSRetention();
		return -1;
	}

	memset(ssl, 0, sizeof(*ssl));
	mbedtls_net_init(&ssl->net_ctx);
	mbedtls_ssl_init(&ssl->ssl_ctx);
	mbedtls_ssl_config_init(&ssl->ssl_conf);
	mbedtls_x509_crt_init(&ssl->cacert);
	mbedtls_x509_crt_init(&ssl->clicert);
	mbedtls_pk_init(&ssl->pkey);
	mbedtls_entropy_init(&ssl->entropy);
	mbedtls_ctr_drbg_init(&ssl->ctr_drbg);

	int rc = mbedtls_ssl_config_defaults(&ssl->ssl_conf, MBEDTLS_SSL_IS_CLIENT,
	                                    MBEDTLS_SSL_TRANSPORT_STREAM,
	                                    MBEDTLS_SSL_PRESET_DEFAULT);
	if (!rc) {
		mbedtls_ssl_conf_rng(&ssl->ssl_conf, mqtt_ssl_random, NULL);
		rc = mbedtls_ssl_setup(&ssl->ssl_ctx, &ssl->ssl_conf);
	}
	if (!rc)
		rc = mbedtls_ssl_set_hostname(&ssl->ssl_ctx, host);
	if (!rc)
		rc = mbedtls_ssl_context_load_stream(&ssl->ssl_ctx, tls_snapshot.data,
		                             tls_snapshot.len);

	NetworkClearTLSRetention();
	if (rc) {
		nrc_usr_print("[TLS-RETENTION] restore failed rc=%d\n", rc);
		network->my_socket = (int)ssl;
		NetworkDisconnectTLS(network);
		return rc;
	}

	ssl->net_ctx.fd = fd;
	mbedtls_ssl_set_bio(&ssl->ssl_ctx, &ssl->net_ctx, mbedtls_net_send,
	                    mbedtls_net_recv, mbedtls_net_recv_timeout);
	network->my_socket = (int)ssl;
	network->mqttread = mqtt_ssl_read_all;
	network->mqttwrite = mqtt_ssl_write_all;
	network->disconnect = mqtt_ssl_disconnect;
	network->recovered = 1;
	nrc_usr_print("[TLS-RETENTION] resumed fd=%d\n", fd);
	return 0;
}
#endif

int NetworkConnectTLS(Network *n, const char *addr, int po, Certs *certs)
{
	return NetworkConnectTLSWithTimeout(n, addr, po, certs, 0u);
}

int NetworkConnectTLSWithTimeout(Network *n, const char *addr, int po,
		Certs *certs, unsigned int handshake_timeout_ms)
{
	int ret = -1;
	char port[10] = {0,};
	snprintf(port, 10, "%d", po);

	mqtt_ssl_t *ssl = (mqtt_ssl_t*)pvPortMalloc(sizeof(mqtt_ssl_t));
	if (ssl == NULL) {
		nrc_usr_print("[%s] memory malloc error.\n", __func__);
		return -10;
	}
	memset(ssl, 0, sizeof(*ssl));

	/*
	* Initialize the RNG and the session data
	*/
#if defined(MBEDTLS_DEBUG_C)
	mbedtls_debug_set_threshold(0);
#endif
	mbedtls_net_init(&ssl->net_ctx);
	mbedtls_ssl_init(&ssl->ssl_ctx);
	mbedtls_ssl_config_init(&ssl->ssl_conf);
	mbedtls_ctr_drbg_init(&ssl->ctr_drbg);
	mbedtls_entropy_init(&ssl->entropy);
#if defined(MBEDTLS_X509_CRT_PARSE_C)
	mbedtls_x509_crt_init(&ssl->cacert);
	mbedtls_x509_crt_init(&ssl->clicert);
	mbedtls_pk_init(&ssl->pkey);
#endif
	n->my_socket = (int)(ssl);

	/*
	* Initialize certificates
	*/
#if defined(MBEDTLS_X509_CRT_PARSE_C)
	nrc_usr_print("  . Loading the CA root certificate ...");
	if (certs->ca_cert != NULL) {
#if defined(MBEDTLS_CERTS_C)
		ret = mbedtls_x509_crt_parse(&ssl->cacert, (const unsigned char *)certs->ca_cert, certs->ca_cert_length);
		if (ret != 0) {
			nrc_usr_print(" failed! x509parse_crt returned -0x%04x\n\n", -ret);
			goto fail;
		}
#endif
	}
#if !defined( RELEASE )
	ssl_parse_crt(&ssl->cacert);
#endif
	nrc_usr_print(" ok (%d skipped)\n", ret);

	/*
	* Setup Client Cert/Key
	*/
	if ( certs->client_cert != NULL && certs->client_pk != NULL) {
#if defined(MBEDTLS_CERTS_C)
		nrc_usr_print("  . Loading the client certificate ...");
		ret = mbedtls_x509_crt_parse(&ssl->clicert, (const unsigned char *)certs->client_cert, certs->client_cert_length);
#else
		{
			ret = 1;
			nrc_usr_print("MBEDTLS_CERTS_C not defined.\n");
		}
#endif
		if ( ret != 0 ) {
			nrc_usr_print(" failed! mbedtls_x509_crt_parse returned -0x%x\n\n", -ret);
			goto fail;
		}
#if !defined( RELEASE )
		ssl_parse_crt(&ssl->clicert);
#endif
		nrc_usr_print(" ok\n");

#if defined(MBEDTLS_CERTS_C)
		nrc_usr_print("  . Parsing the client private key[%s] ...", certs->client_pk_pwd);

#if (MBEDTLS_VERSION_MAJOR >= 3)
#if defined(CONFIG_NRC_PLATFORM_ENTROPY)
		ret = mbedtls_pk_parse_key(&ssl->pkey,
			(const unsigned char *)certs->client_pk, certs->client_pk_length,
			(const unsigned char *)certs->client_pk_pwd, certs->client_pk_pwd_length,
			mqtt_ssl_random, NULL);
#else
		if ((ret = mbedtls_ctr_drbg_seed(&ssl->ctr_drbg, mbedtls_entropy_func,
			&ssl->entropy, NULL, 0)) != 0) {
			nrc_usr_print(" failed! mbedtls_ctr_drbg_seed returned -0x%x\n", -ret);
			goto fail;
		}

		ret = mbedtls_pk_parse_key(&ssl->pkey,
			(const unsigned char *)certs->client_pk, certs->client_pk_length,
			(const unsigned char *)certs->client_pk_pwd, certs->client_pk_pwd_length,
			mbedtls_ctr_drbg_random, &ssl->ctr_drbg);
#endif
#else
		ret = mbedtls_pk_parse_key(&ssl->pkey,
			(const unsigned char *)certs->client_pk, certs->client_pk_length,
			(const unsigned char *)certs->client_pk_pwd, certs->client_pk_pwd_length);
#endif /* (MBEDTLS_VERSION_MAJOR >= 3) */
#else
		{
			ret = 1;
			nrc_usr_print("MBEDTLS_CERTS_C not defined.\n");
		}
#endif
		if ( ret != 0 ) {
			nrc_usr_print(" failed! mbedtls_pk_parse_key returned -0x%x\n\n", -ret);
			goto fail;
		}
		nrc_usr_print(" ok\n");
	}
#endif /* MBEDTLS_X509_CRT_PARSE_C */

	/*
	* Start the connection
	*/
	nrc_usr_print("  . Connecting to tcp/%s/%s...", addr, port);
	if (0 != (ret = mbedtls_net_connect(&ssl->net_ctx, addr, port, MBEDTLS_NET_PROTO_TCP))) {
		nrc_usr_print(" failed! net_connect returned -0x%04x\n\n", -ret);
		goto fail;
	}
	nrc_usr_print(" ok\n");

	/*
	* Setup stuff
	*/
	nrc_usr_print("  . Setting up the SSL/TLS structure...");
	if ( ( ret = mbedtls_ssl_config_defaults(&ssl->ssl_conf,
				MBEDTLS_SSL_IS_CLIENT,
				MBEDTLS_SSL_TRANSPORT_STREAM,
				MBEDTLS_SSL_PRESET_DEFAULT ) ) != 0 ) {
		nrc_usr_print(" failed! mbedtls_ssl_config_defaults returned %d\n\n", ret);
		goto fail;
	}
	nrc_usr_print(" ok\n");

#if defined(NRC_TLS_FAST_PROFILE)
	mbedtls_ssl_conf_ciphersuites(&ssl->ssl_conf, mqtt_tls_ciphersuites);
#if MBEDTLS_VERSION_MAJOR >= 3
	mbedtls_ssl_conf_groups(&ssl->ssl_conf, mqtt_tls_groups);
#else
	mbedtls_ssl_conf_curves(&ssl->ssl_conf, mqtt_tls_curves);
#endif
#endif

	/*
	* OPTIONAL is not optimal for security,
	* but makes interop easier in this simplified example
	*/
	if (certs->ca_cert != NULL) {
		mbedtls_ssl_conf_authmode(&ssl->ssl_conf, MBEDTLS_SSL_VERIFY_OPTIONAL );
	} else {
		mbedtls_ssl_conf_authmode(&ssl->ssl_conf, MBEDTLS_SSL_VERIFY_NONE);
	}

#if defined(MBEDTLS_X509_CRT_PARSE_C)
	mbedtls_ssl_conf_ca_chain(&ssl->ssl_conf, &ssl->cacert, NULL);

	if ( ( ret = mbedtls_ssl_conf_own_cert(&ssl->ssl_conf, &ssl->clicert, &ssl->pkey ) ) != 0 ) {
		nrc_usr_print(" failed! mbedtls_ssl_conf_own_cert returned %d\n\n", ret);
		goto fail;
	}
#endif
	mbedtls_ssl_conf_rng(&ssl->ssl_conf, mqtt_ssl_random, NULL );
	mbedtls_ssl_conf_dbg(&ssl->ssl_conf, mqtt_ssl_debug, NULL );


	if ( ( ret = mbedtls_ssl_setup(&ssl->ssl_ctx, &ssl->ssl_conf) ) != 0 ) {
		nrc_usr_print(" failed! mbedtls_ssl_setup returned %d\n\n", ret);
		goto fail;
	}
	mbedtls_ssl_set_hostname(&ssl->ssl_ctx, addr);
	mbedtls_ssl_set_bio( &ssl->ssl_ctx, &ssl->net_ctx, mbedtls_net_send, mbedtls_net_recv, mbedtls_net_recv_timeout);

	/*
	* Handshake
	*/
	nrc_usr_print("  . Performing the SSL/TLS handshake...");
	ret = mqtt_ssl_handshake(ssl, handshake_timeout_ms);
	if (ret != 0) {
		if (ret == MBEDTLS_ERR_SSL_TIMEOUT) {
			nrc_usr_print(" failed! TLS handshake timeout after %u ms\n\n",
			              handshake_timeout_ms);
		} else {
			nrc_usr_print(" failed! mbedtls_ssl_handshake returned -0x%04x\n\n",
			              -ret);
		}
		goto fail;
	}
	nrc_usr_print(" ok\n");
	nrc_usr_print("[TLS][MQTT] protocol=%s ciphersuite=%s\n",
	              mbedtls_ssl_get_version(&ssl->ssl_ctx),
	              mbedtls_ssl_get_ciphersuite(&ssl->ssl_ctx));

#if 1
	/*
	* Verify the server certificate
	*/
	nrc_usr_print("  . Verifying peer X.509 certificate...");
	if (0 != (ret = mqtt_real_confirm(mbedtls_ssl_get_verify_result(&ssl->ssl_ctx)))) {
		nrc_usr_print(" failed! verify result not confirmed.\n\n");
		goto fail;
	}
#else
#if defined(MBEDTLS_X509_CRT_PARSE_C)
	/*
	* Verify the server certificate
	*/
	nrc_usr_print( "  . Verifying peer X.509 certificate..." );

	uint32_t flags;
	if( ( flags = mbedtls_ssl_get_verify_result(&ssl->ssl_ctx) ) != 0 )
	{
		char vrfy_buf[512];

		nrc_usr_print( " failed\n" );

		mbedtls_x509_crt_verify_info( vrfy_buf, sizeof( vrfy_buf ),
		"  ! ", flags );

		nrc_usr_print( "%s\n", vrfy_buf );
	} else {
		nrc_usr_print( " ok\n" );
	}

	if( mbedtls_ssl_get_peer_cert(&ssl->ssl_ctx) != NULL ) {
		char buf[1024];
		nrc_usr_print( "  . Peer certificate information    ...\n" );
		mbedtls_x509_crt_info( (char *) buf, sizeof( buf ) - 1, "      ",
		mbedtls_ssl_get_peer_cert(&ssl->ssl_ctx) );
		nrc_usr_print( "%s\n", buf );
	}
#endif /* MBEDTLS_X509_CRT_PARSE_C */
#endif

	n->my_socket = (int)(ssl);
	n->mqttread = mqtt_ssl_read_all;
	n->mqttwrite = mqtt_ssl_write_all;
	n->disconnect = mqtt_ssl_disconnect;

	return 0;

fail:
	NetworkDisconnectTLS(n);
	return ret;
}

int NetworkDisconnectTLS(Network* n)
{
	mqtt_ssl_t *ssl = (mqtt_ssl_t *)(n->my_socket);
	int sock = -1;

	if (!n)
		return -1;

	if (ssl != NULL) {
		sock = ssl->net_ctx.fd;

		mbedtls_ssl_close_notify(&ssl->ssl_ctx);
		if (sock >= 0) {
			shutdown(sock, SHUT_RDWR);
			close(sock);
		}

		mbedtls_ssl_free(&ssl->ssl_ctx);
		mbedtls_ssl_config_free(&ssl->ssl_conf);
		mbedtls_x509_crt_free(&ssl->cacert);
		mbedtls_x509_crt_free(&ssl->clicert);
		mbedtls_pk_free(&ssl->pkey);
		mbedtls_ctr_drbg_free(&ssl->ctr_drbg);
		mbedtls_entropy_free(&ssl->entropy);
		mbedtls_net_free(&ssl->net_ctx);
		vPortFree(ssl);
	}

	n->my_socket = 0;
	n->mqttread = NULL;
	n->mqttwrite = NULL;
	n->disconnect = NULL;

	return 0;
}
#endif
