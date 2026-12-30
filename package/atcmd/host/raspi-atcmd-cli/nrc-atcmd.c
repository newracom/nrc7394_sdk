/*
 * MIT License
 *
 * Copyright (c) 2022 Newracom, Inc.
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

#include "raspi-hif.h"
#include "nrc-atcmd.h"

#define atcmd_log(fmt, ...)			if (g_atcmd_info.log) log_info(fmt, ##__VA_ARGS__)

#define atcmd_log_send(fmt, ...)	atcmd_log("SEND: " fmt, ##__VA_ARGS__)
#define atcmd_log_recv(fmt, ...)	atcmd_log("RECV: " fmt, ##__VA_ARGS__)
#define atcmd_log_data(fmt, ...)	atcmd_log("DATA: " fmt, ##__VA_ARGS__)

/**********************************************************************************************/

static struct
{
	bool log;
	bool ready;

	struct
	{
		uint32_t send;
		uint32_t recv;

		bool print_send;
		bool print_recv;
	} data;

	struct
	{
		int val; /* -1: error, 0: ok, 1: don't care */

		pthread_mutex_t mutex;
		pthread_cond_t cond;
	} ret;

	struct
	{
		atcmd_boot_cb_t boot;
		atcmd_info_cb_t info;
		atcmd_event_cb_t event;
		atcmd_rxd_cb_t rxd;
	} cb;
} g_atcmd_info =
{
	.log = true,
	.ready = false,
	
	.data =
	{
		.send = 0,
		.recv = 0,
		.print_send = false,
		.print_recv = false,
	},

	.ret =
	{
		.val = ATCMD_RET_NONE,
		.mutex = PTHREAD_MUTEX_INITIALIZER,
		.cond  = PTHREAD_COND_INITIALIZER,
	},

	.cb =
	{
		.boot = NULL,
		.info = NULL,
		.event = NULL,
		.rxd = NULL,
	}
};

char *nrc_atcmd_param_to_str (const char *param, char *str, int len)
{
	int param_len;

	if (!param || !str || !len)
		return NULL;

	param_len = strlen(param);

	if (param_len <= 2 || (param_len - 2) > (len - 1))
		return NULL;

	if (param[0] != '"' && param[param_len - 1] != '"')
		return NULL;

	memcpy(str, &param[1], param_len - 2);
	str[param_len - 2] = '\0';

	return str;
}

static void nrc_atcmd_print_data (char *data, int len)
{
	const int line_bytes = 16;
	char buf[((3 * 16) + 1) + (16 + 1)];
	char *hex = &buf[0];
	char *ascii = &buf[(3 * 16) + 1];
	int i;

	memset(buf, 0, sizeof(buf));

	for (i = 0 ; i < len ; i++)
	{
		sprintf(hex + (3 * (i % line_bytes)), "%02X ", data[i]);

		if (data[i] >= 0x20 && data[i] <= 0x7E)
			sprintf(ascii + (i % line_bytes), "%c", data[i]);
		else
			sprintf(ascii + (i % line_bytes), ".");

		if ((i % line_bytes) == (line_bytes - 1))
		{
			atcmd_log_data("%s %s\n", hex, ascii);
			memset(buf, 0, sizeof(buf));
		}
	}
		
	if (((i - 1) % line_bytes) < (line_bytes - 1))
	{
		for (i %= line_bytes ; i < line_bytes ; i++)
			sprintf(hex + (3 * (i % line_bytes)), "   ");

		atcmd_log_data("%s %s\n", hex, ascii);
	}
}

bool nrc_atcmd_get_ready (void)
{
	return g_atcmd_info.ready;
}

void nrc_atcmd_set_ready (bool ready)
{
	g_atcmd_info.ready = ready;
}

static void nrc_atcmd_init_return (enum ATCMD_RET_TYPE ret)
{
	pthread_mutex_lock(&g_atcmd_info.ret.mutex);

	g_atcmd_info.ret.val = ret;

	pthread_mutex_unlock(&g_atcmd_info.ret.mutex);
}

static int nrc_atcmd_get_return (void)
{
	int ret;

	pthread_mutex_lock(&g_atcmd_info.ret.mutex);

	ret = g_atcmd_info.ret.val;

	pthread_mutex_unlock(&g_atcmd_info.ret.mutex);

	return ret;
}

static void nrc_atcmd_set_return (int ret)
{
	pthread_mutex_lock(&g_atcmd_info.ret.mutex);

	g_atcmd_info.ret.val = ret;

	pthread_cond_signal(&g_atcmd_info.ret.cond);
	pthread_mutex_unlock(&g_atcmd_info.ret.mutex);
}

/*
 * How long a command without a timeout of its own waits for OK / ERROR, in
 * seconds; 0 (the default) waits for ever, as this CLI always did. A daemon
 * (a gateway) sets one: a target that stops answering must not hang it.
 */
static int g_atcmd_timeout_sec = 0;

/* the reply wait runs on CLOCK_MONOTONIC: a step of the wall clock (NTP on
 * a Pi that booted without one) must not stretch or cut a timeout */
__attribute__((constructor)) static void nrc_atcmd_init_cond (void)
{
	pthread_condattr_t attr;

	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_destroy(&g_atcmd_info.ret.cond);
	pthread_cond_init(&g_atcmd_info.ret.cond, &attr);
	pthread_condattr_destroy(&attr);
}

int nrc_atcmd_set_timeout (int sec)
{
	int prev = g_atcmd_timeout_sec;

	g_atcmd_timeout_sec = (sec > 0) ? sec : 0;

	return prev;
}

static void nrc_atcmd_wait_return (char *cmd)
{
	static bool fw_update = false;
	int timeout = g_atcmd_timeout_sec;
	struct timespec abstime;
	bool timed_out = false;
	int ret = 0;

	if (strcmp(cmd, "ATZ\r\n") == 0)
	{
		nrc_atcmd_set_ready(false);

		/*
		 * ATZ command is used to reset the module, so host application should
		 * wait for a longer time to receive the response from the module. 
		 * The default timeout is 5 seconds, but it will be set to 20 seconds 
		 * for firmware update.
		 */
		timeout = fw_update ? 20 : 5;
		fw_update = false;

		log_info("WAIT: timeout %d sec\n", timeout);
	}
	else if (strcmp(cmd, "AT+FWUPDATE\r\n") == 0)
		fw_update = true;
	else if (strlen(cmd) > 8 && memcmp(cmd, "AT+UART=", 8) == 0)
		timeout = 1;
	else if (strlen(cmd) > 14 && memcmp(cmd, "AT+WDEEPSLEEP=", 14) == 0)
		nrc_atcmd_set_ready(false);

	if (timeout > 0)
	{
		clock_gettime(CLOCK_MONOTONIC, &abstime);
		abstime.tv_sec += timeout;
	}

	pthread_mutex_lock(&g_atcmd_info.ret.mutex);

	/*
	 * Wait on the value, not on the signal alone: a reply the receive thread
	 * took before this thread got here has already signalled (and nobody
	 * was waiting), and a spurious wakeup is no reply.
	 */
	while (g_atcmd_info.ret.val == ATCMD_RET_WAIT)
	{
		if (timeout == 0)
			ret = pthread_cond_wait(&g_atcmd_info.ret.cond, &g_atcmd_info.ret.mutex);
		else
			ret = pthread_cond_timedwait(&g_atcmd_info.ret.cond, &g_atcmd_info.ret.mutex, &abstime);

		if (ret == ETIMEDOUT)
		{
			/* a reply that came in with the timeout still counts */
			if (g_atcmd_info.ret.val == ATCMD_RET_WAIT)
			{
				g_atcmd_info.ret.val = ATCMD_RET_TIMEOUT;
				timed_out = true;
			}
			break;
		}

		if (ret != 0)
			break;
	}

	pthread_mutex_unlock(&g_atcmd_info.ret.mutex);

	switch (ret)
	{
		case 0:
			break;

		case EPERM:
		case EINVAL:
			log_error("%s\n", strerror(ret));
			break;

		case ETIMEDOUT:
			if (timed_out)
				log_info("NO RETURN (%d sec)\n", timeout);
			break;

		default:
			log_error("%swait\n", timeout > 0 ? "timed" : "");
	}
}

int nrc_atcmd_send (char *buf, int len)
{
	int retry;
	int ret;
	int i;

	for (retry = 0, i = 0 ; i < len ; i += ret)
	{
		ret = raspi_hif_write(buf + i, len - i);

		if (ret < 0)
		{
			if (ret == -EAGAIN)
				ret = 0;
			else
			{
				log_error("raspi_hif_write, %s\n", strerror(-ret));
				return ret;
			}
		}

		if (ret == 0)
		{
			retry++;
			usleep(1000);
		}
	}

/*	if (retry > 0)
		atcmd_log_send("retry=%d\n", retry); */

	return len;
}

int nrc_atcmd_send_cmd (const char *fmt, ...)
{
	va_list ap;
	char name[20 + 1] = { '\0', };
	char cmd[ATCMD_MSG_LEN_MAX + 1];
	int len;
	int ret;

	va_start(ap, fmt);

	len = vsnprintf(cmd, ATCMD_MSG_LEN_MAX, fmt, ap);
	if (len < (ATCMD_MSG_LEN_MIN - 2) || len > (ATCMD_MSG_LEN_MAX - 2))
	{
		log_error("Invalid command length (%d)\n", len);
		return -1;
	}

	va_end(ap);

	if (memcmp(cmd, "AT", 2) != 0)
		return -1;

	if (cmd[2] == '+')
	{
		int i;

		for (i = 0 ; i < 20 && cmd[3 + i] != '\0' ; i++)
		{
			name[i] = cmd[3 + i];

			if (name[i] == '?' || name[i] == '=')
				break;
		}

		name[i] = '\0';
	}

	len += snprintf(cmd + len, sizeof(cmd) - len, "\r\n");

	nrc_atcmd_init_return(ATCMD_RET_WAIT);

	ret = nrc_atcmd_send(cmd, len);
	if (ret < 0)
		return -1;

	atcmd_log_send("%s", cmd);

	nrc_atcmd_wait_return(cmd);

	ret = nrc_atcmd_get_return();

	nrc_atcmd_init_return(ATCMD_RET_NONE);

	return ret;
}

int nrc_atcmd_send_data (char *data, int len)
{
	if (nrc_atcmd_send(data, len) < 0)
		return -1;

	atcmd_log_send("DATA %d\n", len);
	if (g_atcmd_info.data.print_send)
		nrc_atcmd_print_data(data, len);

	g_atcmd_info.data.send += len;

	return 0;
}

static atcmd_rxd_t *nrc_atcmd_alloc_rxd (enum ATCMD_DATA_TYPE type)
{
	atcmd_rxd_t *rxd;

	rxd = malloc(sizeof(atcmd_rxd_t));
	if (!rxd)
		log_error("%s\n", strerror(errno));		
	else
	{
		memset(rxd, 0, sizeof(atcmd_rxd_t));

		switch (type)
		{
			case ATCMD_DATA_WSIO:
				strcpy(rxd->wsio.src_mac, "00:00:00:00:00:00");
				break;

			case ATCMD_DATA_SOCKET:
				rxd->id = -1;
				strcpy(rxd->remote_addr, "0.0.0.0");
				rxd->verbose = false;
				break;

			case ATCMD_DATA_SFUSER:
			case ATCMD_DATA_SFSYSUSER:
				break;

			default:
				free(rxd);
				return NULL;
		}

		rxd->type = type;
	}

	return rxd;
}

static int nrc_atcmd_recv_boot (char *msg, int len)
{
	bool event = true;
	int reason = 0;

	if (!msg || !len)
		return -EINVAL;

	if (memcmp(msg, "+BOOT:", 6) != 0)
		return -EINVAL;
	else
	{
		msg += 6;
		len -= 6;
	}

	if (strstr(msg, "POR"))
		reason |= ATCMD_BOOT_POR;
	
	if (strstr(msg, "WDT"))
		reason |= ATCMD_BOOT_WDT;
	
	if (strstr(msg, "PMC"))
		reason |= ATCMD_BOOT_PMC;
	
	if (strstr(msg, "HSPI"))
		reason |= ATCMD_BOOT_HSPI;

/*	log_debug("BOOT: ready=%d ret=%d reason=0x%X (%s)\n", 
			nrc_atcmd_get_ready(), nrc_atcmd_get_return(), reason, msg); */

	if (!nrc_atcmd_get_ready())
	{
		nrc_atcmd_set_ready(true);
		nrc_atcmd_set_return(ATCMD_RET_NONE);
	}
	else if (nrc_atcmd_get_return() == ATCMD_RET_WAIT)
		event = false;
	
/*	log_debug("BOOT: ready=%d ret=%d event=%d\n", 
			nrc_atcmd_get_ready(), nrc_atcmd_get_return(), event); */

	if (g_atcmd_info.cb.boot)
		g_atcmd_info.cb.boot(reason, event);

	return 0;
}

/* the fields of one +<cmd>: line the callback gets: +WSIONODE has 13 (the
 * tree's), 23 on a root built with the Canopy module (its 10 after); past
 * this many the rest stays in the last field (argc never counts past the
 * array) */
#define ATCMD_INFO_ARGV_MAX	32

static int nrc_atcmd_recv_info (char *msg, int len)
{
	char *cmd;
	char *argv[ATCMD_INFO_ARGV_MAX];
	int argc;
	int i;

	if (!msg || !len)
		return -1;

	cmd = msg + 1;

	msg = strchr(msg, ':');
	if (!msg)
		return -1;

	*msg = '\0';

	argv[0] = ++msg;
	argc = 1;

	len -= (1 + strlen(cmd) + 1); /* +<cmd>: */

	/* argc counted every field but only 10 fit: the callback read past the
	 * array for a longer line (a node's +WSIONODE answer printed with
	 * pieces of other strings, non-UTF-8 bytes on the host's stdout) */
	for (i = 0 ; i < len && argc < ATCMD_INFO_ARGV_MAX ; i++)
	{
		if (msg[i] == ',')
		{
			msg[i] = '\0';
			argv[argc++] = &msg[i + 1];
		}
	}

	if (g_atcmd_info.cb.info)
		g_atcmd_info.cb.info(cmd, argc, argv);

	return 0;
}

static int nrc_atcmd_recv_event (char *msg, int len, bool wsio)
{
	const char *name[ATCMD_EVENT_NUM] =
	{
		[ATCMD_BEVENT_FWBINDL_IDLE] = "FWBINDL_IDLE",
		[ATCMD_BEVENT_FWBINDL_DROP] = "FWBINDL_DROP",
		[ATCMD_BEVENT_FWBINDL_FAIL] = "FWBINDL_FAIL",
		[ATCMD_BEVENT_FWBINDL_DONE] = "FWBINDL_DONE",

		[ATCMD_BEVENT_SFUSER_IDLE] = "SFUSER_IDLE",
		[ATCMD_BEVENT_SFUSER_DROP] = "SFUSER_DROP",
		[ATCMD_BEVENT_SFUSER_FAIL] = "SFUSER_FAIL",
		[ATCMD_BEVENT_SFUSER_DONE] = "SFUSER_DONE",

		/* Wi-Fi Events */
		[ATCMD_WEVENT_CONNECT_SUCCESS] = "CONNECT_SUCCESS",
		[ATCMD_WEVENT_DISCONNECT] = "DISCONNECT",

		[ATCMD_WEVENT_STA_CONNECT] = "STA_CONNECT",
		[ATCMD_WEVENT_STA_DISCONNECT] = "STA_DISCONNECT",

		[ATCMD_WEVENT_DHCP_START] = "DHCP_START",
		[ATCMD_WEVENT_DHCP_STOP] = "DHCP_STOP",
		[ATCMD_WEVENT_DHCP_BUSY] = "DHCP_BUSY",
		[ATCMD_WEVENT_DHCP_FAIL] = "DHCP_FAIL",
		[ATCMD_WEVENT_DHCP_SUCCESS] = "DHCP_SUCCESS",
		[ATCMD_WEVENT_DHCP_TIMEOUT] = "DHCP_TIMEOUT",

		[ATCMD_WEVENT_FOTA_VERSION] = "FOTA_VERSION",
		[ATCMD_WEVENT_FOTA_BINARY] = "FOTA_BINARY",
		[ATCMD_WEVENT_FOTA_DOWNLOAD] = "FOTA_DOWNLOAD",
		[ATCMD_WEVENT_FOTA_UPDATE] = "FOTA_UPDATE",
		[ATCMD_WEVENT_FOTA_FAIL] = "FOTA_FAIL",

		[ATCMD_WEVENT_DEEPSLEEP_WAKEUP] = "DEEPSLEEP_WAKEUP",

		/* Socket Events */
		[ATCMD_SEVENT_CONNECT] = "CONNECT",
		[ATCMD_SEVENT_CLOSE] = "CLOSE",
		[ATCMD_SEVENT_SEND_IDLE] = "SEND_IDLE",
		[ATCMD_SEVENT_SEND_DROP] = "SEND_DROP",
		[ATCMD_SEVENT_SEND_EXIT] = "SEND_EXIT",
		[ATCMD_SEVENT_SEND_ERROR] = "SEND_ERROR",
		[ATCMD_SEVENT_RECV_READY] = "RECV_READY",
		[ATCMD_SEVENT_RECV_ERROR] = "RECV_ERROR",

		/* WSIO Events */
		[ATCMD_WSIOEVENT_ROOT_UP] = "ROOT_UP",
		[ATCMD_WSIOEVENT_ROOT_FAIL] = "ROOT_FAIL",
		[ATCMD_WSIOEVENT_SEND_DONE] = "SEND_DONE",
		[ATCMD_WSIOEVENT_SEND_IDLE] = "SEND_IDLE",
		[ATCMD_WSIOEVENT_SEND_DROP] = "SEND_DROP",
		[ATCMD_WSIOEVENT_SEND_EXIT] = "SEND_EXIT",
		[ATCMD_WSIOEVENT_SEND_ERROR] = "SEND_ERROR",
		[ATCMD_WSIOEVENT_TX_RESULT] = "TX_RESULT",
		[ATCMD_WSIOEVENT_RX_DROP] = "RX_DROP",
		[ATCMD_WSIOEVENT_PING_DONE] = "PING_DONE",
		[ATCMD_WSIOEVENT_TREE_FAIL] = "TREE_FAIL",
		[ATCMD_WSIOEVENT_BC_DONE] = "BC_DONE",
	};
	/* +WSIOEVENT shares names with +SEVENT (SEND_DROP, ...): each prefix
	 * looks in its own range */
	int start = wsio ? ATCMD_WSIOEVENT_START : ATCMD_EVENT_START;
	int end = wsio ? ATCMD_EVENT_END : ATCMD_WSIOEVENT_START;
	int prefix = wsio ? 11 : 8;
	char *argv[ATCMD_INFO_ARGV_MAX];
	int argc;
	int event;
	int i;

	if (!msg || len < prefix)
		return -1;

	msg += prefix;
	len -= prefix;

	argv[0] = msg;
	argc = 1;

	/* as nrc_atcmd_recv_info(): argc never counts past the array */
	for (i = 0 ; i < len && argc < ATCMD_INFO_ARGV_MAX ; i++)
	{
		if (msg[i] == ',')
		{
			msg[i] = '\0';
			argv[argc++] = &msg[i + 1];
		}
	}

	nrc_atcmd_param_to_str(argv[0], argv[0], strlen(argv[0]));

	for (event = start ; event < end ; event++)
	{
		if (strcmp(argv[0], "TCP_ERROR") == 0)
			strcpy(argv[0], "RECV_ERROR");

		if (strcmp(argv[0], name[event]) == 0)
		{
			if (event == ATCMD_WEVENT_DEEPSLEEP_WAKEUP)
			{
				nrc_atcmd_set_ready(true);

				nrc_atcmd_set_return(ATCMD_RET_NONE);
			} 

			if (g_atcmd_info.cb.event)
				g_atcmd_info.cb.event(event, argc - 1, argv + 1);

			break;
		}
	}

	return 0;
}

static atcmd_rxd_t *nrc_atcmd_recv_rxd (char *msg)
{
	atcmd_rxd_t *rxd = NULL;
	char *argv[4];
	int argc;
	int i;

	if (!msg)
		return NULL;

	rxd = nrc_atcmd_alloc_rxd(ATCMD_DATA_SOCKET);
	if (!rxd)
		return NULL;

	if (memcmp(msg, "+RXD:", 5) != 0)
		goto invalid_rxd;

	msg += 5;

	for (argv[0] = msg, argc = 1 ; *msg != '\0' ; msg++)
	{
		if (argc > 4)
			goto invalid_rxd;

		if (*msg == ',')
		{
			*msg = '\0';
			argv[argc++] = msg + 1;
		}
	}

	if (argc != 2 && argc != 4)
		goto invalid_rxd;

	rxd->verbose = argc == 4 ? true : false;

	for (i = 0 ; i < argc ; i++)
	{
		switch (i)
		{
			case 0:
				rxd->id = atoi(argv[i]);
				if (rxd->id < 0)
					goto invalid_rxd;
				break;

			case 1:
				rxd->length = atoi(argv[i]);
				if (rxd->length < 0)
					goto invalid_rxd;
				break;

			case 2:
			{
				int ip_len = strlen(argv[i]);

				if (ip_len	< ATCMD_IPADDR_LEN_MIN || ip_len > ATCMD_IPADDR_LEN_MAX)
					goto invalid_rxd;

				strcpy(rxd->remote_addr, argv[i]);
				break;
			}

			case 3:
				rxd->remote_port = atoi(argv[i]);
				if (rxd->remote_port < 0)
					goto invalid_rxd;
		}
	}

/*	if (rxd->verbose)
		log_debug("rxd_msg_rxd: socket, id=%d len=%d remote=%s,%d\n",
				rxd->id, rxd->len, rxd->remote_addr, rxd->remote_port);
	else
		log_debug("rxd_msg_info: socket, id=%d len=%d\n", rxd->id, rxd->len); */

	return rxd;

invalid_rxd:

	free(rxd);

	return NULL;
}

/*
 * +WSIORXD:<len>,"<mac>" and, with AT+WSIOPROTO,
 * +WSIORXP:<proto>,<len>,"<mac>" - the data follows either the same way
 */
static atcmd_rxd_t *nrc_atcmd_recv_rxd_wsio (char *msg)
{
	atcmd_rxd_t *rxd = NULL;
	char *argv[3];
	int argc, want, a = 0;
	int i;

	if (!msg)
		return NULL;

	rxd = nrc_atcmd_alloc_rxd(ATCMD_DATA_WSIO);
	if (!rxd)
		return NULL;

	if (memcmp(msg, "+WSIORXD:", 9) == 0)
		want = 2;
	else if (memcmp(msg, "+WSIORXP:", 9) == 0)
		want = 3;
	else
		goto invalid_rxd_wsio;

	msg += 9;

	for (i = 0, argc = 0 ; msg[i] ; i++)
	{
		if (i == 0 || msg[i] == ',')
		{
			if (argc == want)
				goto invalid_rxd_wsio;

			argv[argc++] = msg + (i ? i + 1 : 0);

			if (i)
				msg[i] = '\0';
		}
	}

	if (argc != want)
		goto invalid_rxd_wsio;

	if (want == 3)
	{
		rxd->wsio.proto = atoi(argv[a++]);
		if (rxd->wsio.proto <= 0 || rxd->wsio.proto > 0xFFFF)
			goto invalid_rxd_wsio;
	}

	rxd->length = atoi(argv[a]);
	if (rxd->length < 0)
		goto invalid_rxd_wsio;

	if (!nrc_atcmd_param_to_str(argv[a + 1], rxd->wsio.src_mac, sizeof(rxd->wsio.src_mac)))
		goto invalid_rxd_wsio;

	if (strlen(rxd->wsio.src_mac) != ATCMD_MACADDR_LEN)
		goto invalid_rxd_wsio;

	return rxd;

invalid_rxd_wsio:

	free(rxd);

	return NULL;
}

static atcmd_rxd_t *nrc_atcmd_recv_rxd_sfuser (char *msg)
{
	atcmd_rxd_t *rxd = NULL;
	char *argv[2];
	int argc;

	if (!msg)
		return NULL;

	rxd = nrc_atcmd_alloc_rxd(ATCMD_DATA_SFUSER);
	if (!rxd)
		return NULL;

	if (memcmp(msg, "+RXD_SFUSER:", 12) != 0)
		goto invalid_rxd_sfuser;

	msg += 12;

	for (argv[0] = msg, argc = 1 ; *msg != '\0' ; msg++)
	{
		if (argc > 2)
			goto invalid_rxd_sfuser;

		if (*msg == ',')
		{
			*msg = '\0';
			argv[argc++] = msg + 1;
		}
	}

	if (argc != 2)
		goto invalid_rxd_sfuser;

	rxd->offset = atoi(argv[0]);
	if (rxd->offset < 0)
		goto invalid_rxd_sfuser;

	rxd->length = atoi(argv[1]);
	if (rxd->length < 0)
		goto invalid_rxd_sfuser;

/*	log_debug("rxd_msg_info: sf_user, offset=%d length=%d\n", rxd->offset, rxd->length); */

	return rxd;

invalid_rxd_sfuser:

	free(rxd);

	return NULL;
}

static atcmd_rxd_t *nrc_atcmd_recv_rxd_sfsysuser (char *msg)
{
	atcmd_rxd_t *rxd = NULL;
	char *argv[2];
	int argc;

	if (!msg)
		return NULL;

	rxd = nrc_atcmd_alloc_rxd(ATCMD_DATA_SFSYSUSER);
	if (!rxd)
		return NULL;

	if (memcmp(msg, "+RXD_SFSYSUSER:", 15) != 0)
		goto invalid_rxd_sfsysuser;

	msg += 15;

	for (argv[0] = msg, argc = 1 ; *msg != '\0' ; msg++)
	{
		if (argc > 2)
			goto invalid_rxd_sfsysuser;

		if (*msg == ',')
		{
			*msg = '\0';
			argv[argc++] = msg + 1;
		}
	}

	if (argc != 2)
		goto invalid_rxd_sfsysuser;

	rxd->offset = atoi(argv[0]);
	if (rxd->offset < 0)
		goto invalid_rxd_sfsysuser;

	rxd->length = atoi(argv[1]);
	if (rxd->length < 0)
		goto invalid_rxd_sfsysuser;

/*	log_debug("rxd_msg_info: sf_sys_user, offset=%d length=%d\n", rxd->offset, rxd->length); */

	return rxd;
		
invalid_rxd_sfsysuser:
		
	free(rxd);
	
	return NULL;
}

void nrc_atcmd_recv (char *buf, int len)
{
	enum ATCMD_MSG_TYPE
	{
		ATCMD_MSG_ERROR = -1,
		ATCMD_MSG_OK = 0,
		ATCMD_MSG_INFO,
		ATCMD_MSG_BOOT,
		ATCMD_MSG_BEVENT,
		ATCMD_MSG_WEVENT,
		ATCMD_MSG_SEVENT,
		ATCMD_MSG_WSIOEVENT,
		ATCMD_MSG_DATA_SOCKET,
		ATCMD_MSG_DATA_SFUSER,
		ATCMD_MSG_DATA_SFSYSUSER,
		ATCMD_MSG_DATA_WSIO,

		ATCMD_MSG_NONE = 255,
	};

	static struct
	{
		int type;

		int cnt;
		char buf[ATCMD_RECV_MSG_LEN_MAX + 1];
	}  msg =
	{
		.type = ATCMD_MSG_NONE,
		.cnt = 0,
		.buf = { 0, }
	};

	static struct
	{
		atcmd_rxd_t *rxd;

		int cnt;
		char buf[ATCMD_DATA_LEN_MAX + 1];		
	} data =
	{
		.rxd = NULL,
		.cnt = 0,
		.buf = { 0, }
	};
	char c;
	int i;

	for (i = 0 ; i < len ; i++)
	{
		if (data.rxd)
		{
			if (data.rxd->length > 0)
			{
				data.buf[data.cnt] = buf[i];

				if (++data.cnt == data.rxd->length)
				{
					atcmd_log_recv("DATA %d\n", data.cnt);
					if (g_atcmd_info.data.print_recv)
						nrc_atcmd_print_data(data.buf, data.cnt);

					g_atcmd_info.data.recv += data.cnt;

					if (g_atcmd_info.cb.rxd)
						g_atcmd_info.cb.rxd(data.rxd, data.buf);

					free(data.rxd);
					data.rxd = NULL;
					data.cnt = 0;
				}

				continue;
			}
			else
			{
				if (g_atcmd_info.cb.rxd)
					g_atcmd_info.cb.rxd(data.rxd, data.buf);

				free(data.rxd);
				data.rxd = NULL;
				data.cnt = 0;
			}
		}

		c = buf[i];

		/*
		 * A lone CR or a NUL ends a message too: the target's 128-byte
		 * message buffer (atcmd.h ATCMD_MSG_LEN_MAX) turns the LF of a line
		 * of 125 characters into a NUL ("...\r" NUL, then the next message
		 * at once). Without this both ran into one message past the limit
		 * and were dropped (+WSIONODE: answers of hop-2 nodes, whose path
		 * makes the line that long). The CR / LF is made up here, the
		 * byte read again in the next round.
		 */
		if (msg.type != ATCMD_MSG_NONE && msg.cnt > 0)
		{
			if (msg.buf[msg.cnt - 1] == '\r' && c != '\n')
			{
				c = '\n';
				i--;
			}
			else if (c == '\0')
			{
				c = '\r';
				i--;
			}
		}

		if (msg.cnt >= ATCMD_RECV_MSG_LEN_MAX)
		{
			msg.buf[ATCMD_RECV_MSG_LEN_MAX] = '\0';
			log_info("type: %d\n", msg.type);
			log_info("message: %d, %s\n", msg.cnt, msg.buf);

			if (msg.type != ATCMD_MSG_NONE)
				log_error("message length (%d) > %d\n", msg.cnt, ATCMD_RECV_MSG_LEN_MAX);

			msg.type = ATCMD_MSG_NONE;
			msg.cnt = 0;
		}

		msg.buf[msg.cnt++] = c;

		switch (msg.type)
		{
			case ATCMD_MSG_NONE:
				if (msg.cnt > 1)
				{
					log_error("invaid count (%d)\n", msg.cnt);
					msg.buf[0] = msg.buf[msg.cnt - 1];
					msg.cnt = 1;
				}

				switch (msg.buf[0])
				{
					case 'O':
						msg.type = ATCMD_MSG_OK;
						break;

					case 'E':
						msg.type = ATCMD_MSG_ERROR;
						break;

					case '+':
						msg.type = ATCMD_MSG_INFO;
						break;

					default:
						msg.cnt = 0;
				}

				continue;

			case ATCMD_MSG_OK:
				if (msg.cnt < 4)
					continue;
				else if (memcmp(msg.buf, "OK\r\n", msg.cnt) != 0)
				{
					msg.type = ATCMD_MSG_NONE;
					msg.cnt = 0;
					continue;
				}

				break;

			case ATCMD_MSG_ERROR:
				if (msg.cnt < 7)
					continue;
				else if (memcmp(msg.buf, "ERROR\r\n", msg.cnt) != 0)
				{
					msg.type = ATCMD_MSG_NONE;
					msg.cnt = 0;
					continue;
				}

				break;

			case ATCMD_MSG_INFO:
				if (msg.cnt == 6 && memcmp(msg.buf, "+BOOT:", msg.cnt) == 0)
				{
					msg.type = ATCMD_MSG_BOOT;
					continue;
				}
				else if (msg.cnt == 8)
				{
					if (memcmp(msg.buf, "+BEVENT:", msg.cnt) == 0)
					{			
						msg.type = ATCMD_MSG_BEVENT;
						continue;
					}
					else if (memcmp(msg.buf, "+WEVENT:", msg.cnt) == 0)
					{
						msg.type = ATCMD_MSG_WEVENT;
						continue;
					}
					else if (memcmp(msg.buf, "+SEVENT:", msg.cnt) == 0)
					{
						msg.type = ATCMD_MSG_SEVENT;
						continue;
					}
				}
				else if (msg.cnt == 5 && memcmp(msg.buf, "+RXD:", msg.cnt) == 0)
				{
					msg.type = ATCMD_MSG_DATA_SOCKET;
					continue;
				}
				else if (msg.cnt == 9 && (memcmp(msg.buf, "+WSIORXD:", msg.cnt) == 0 ||
										  memcmp(msg.buf, "+WSIORXP:", msg.cnt) == 0))
				{
					msg.type = ATCMD_MSG_DATA_WSIO;
					continue;
				}
				else if (msg.cnt == 11 && memcmp(msg.buf, "+WSIOEVENT:", msg.cnt) == 0)
				{
					msg.type = ATCMD_MSG_WSIOEVENT;
					continue;
				}
				else if (msg.cnt == 12 && memcmp(msg.buf, "+RXD_SFUSER:", msg.cnt) == 0)
				{
					msg.type = ATCMD_MSG_DATA_SFUSER;
					continue;
				}
				else if (msg.cnt == 15 && memcmp(msg.buf, "+RXD_SFSYSUSER:", msg.cnt) == 0)
				{
					msg.type = ATCMD_MSG_DATA_SFSYSUSER;
					continue;
				}
		}

		if (msg.cnt >= 2 && memcmp(&msg.buf[msg.cnt - 2], "\r\n", 2) == 0)
		{
			msg.cnt -= 2;
			msg.buf[msg.cnt] = '\0';

			atcmd_log_recv("%s\n", msg.buf);

			switch (msg.type)
			{
				case ATCMD_MSG_OK:
					nrc_atcmd_set_return(ATCMD_RET_OK);
					break;

				case ATCMD_MSG_ERROR:
					nrc_atcmd_set_return(ATCMD_RET_ERROR);
					break;

				case ATCMD_MSG_INFO:
					nrc_atcmd_recv_info(msg.buf, msg.cnt);
					break;

				case ATCMD_MSG_BOOT:
					nrc_atcmd_recv_boot(msg.buf, msg.cnt);
					break;

				case ATCMD_MSG_BEVENT:
				case ATCMD_MSG_WEVENT:
				case ATCMD_MSG_SEVENT:
					nrc_atcmd_recv_event(msg.buf, msg.cnt, false);
					break;

				case ATCMD_MSG_WSIOEVENT:
					nrc_atcmd_recv_event(msg.buf, msg.cnt, true);
					break;

				case ATCMD_MSG_DATA_SOCKET:
					data.rxd = nrc_atcmd_recv_rxd(msg.buf);
					if (!data.rxd)
						atcmd_log_recv("!!! RXD FAIL !!!\n");
					break;

				case ATCMD_MSG_DATA_WSIO:
					data.rxd = nrc_atcmd_recv_rxd_wsio(msg.buf);
					if (!data.rxd)
						atcmd_log_recv("!!! WSIORXD FAIL !!!\n");
					break;

				case ATCMD_MSG_DATA_SFUSER:
					data.rxd = nrc_atcmd_recv_rxd_sfuser(msg.buf);
					if (!data.rxd)
						atcmd_log_recv("!!! RXD_SFUSER FAIL !!!\n");
					break;

				case ATCMD_MSG_DATA_SFSYSUSER:
					data.rxd = nrc_atcmd_recv_rxd_sfsysuser(msg.buf);
					if (!data.rxd)
						atcmd_log_recv("!!! RXD_SFSYSUSER FAIL !!!\n");
					break;

				default:
					log_error("invalid message type (%d)\n", msg.type);
			}

			msg.type = ATCMD_MSG_NONE;
			msg.cnt = 0;
		}
	}
}

int nrc_atcmd_register_callback (int type, void *func)
{
	switch (type)
	{
		case ATCMD_CB_BOOT:
			if (!g_atcmd_info.cb.boot)
			{
				g_atcmd_info.cb.boot = func;
				return 0;
			}
			break;

		case ATCMD_CB_INFO:
			if (!g_atcmd_info.cb.info)
			{
				g_atcmd_info.cb.info = func;
				return 0;
			}
			break;

		case ATCMD_CB_EVENT:
			if (!g_atcmd_info.cb.event)
			{
				g_atcmd_info.cb.event = func;
				return 0;
			}
			break;

		case ATCMD_CB_RXD:
			if (!g_atcmd_info.cb.rxd)
			{
				g_atcmd_info.cb.rxd = func;
				return 0;
			}
	}

	return -1;
}

int nrc_atcmd_unregister_callback (int type)
{
	switch (type)
	{
		case ATCMD_CB_BOOT:
			g_atcmd_info.cb.boot = NULL;
			break;

		case ATCMD_CB_INFO:
			g_atcmd_info.cb.info = NULL;
			break;

		case ATCMD_CB_EVENT:
			g_atcmd_info.cb.event = NULL;
			break;

		case ATCMD_CB_RXD:
			g_atcmd_info.cb.rxd = NULL;
			break;

		default:
			return -1;
	}

	return 0;
}

bool nrc_atcmd_log_print (int log)
{
	if (log >= 0)
		g_atcmd_info.log = !!log;

	return g_atcmd_info.log;
}

void nrc_atcmd_data_reset (void)
{
	g_atcmd_info.data.send = 0;
	g_atcmd_info.data.recv = 0;
}

void nrc_atcmd_data_info (uint64_t *send, uint64_t *recv)
{
	if (send)
		*send = g_atcmd_info.data.send;

	if (recv)
		*recv = g_atcmd_info.data.recv;
}

int nrc_atcmd_data_print (int send, int recv)
{
	int print = 0;

	if (send >= 0)
		g_atcmd_info.data.print_send = !!send;

	if (recv >= 0)
		g_atcmd_info.data.print_recv = !!recv;

	if (g_atcmd_info.data.print_send)
		print |= (1 << 0);

	if (g_atcmd_info.data.print_recv)
		print |= (1 << 1);

	return print & 0x3;
}

static union
{
	uint8_t flags;

	struct
	{
		uint8_t idle:1;
		uint8_t drop:1;
		uint8_t fail:1;
		uint8_t done:1;
		uint8_t reserved:4;
	};
} g_atcmd_firmware_download_event =
{
	.flags = 0,
};

static int nrc_atcmd_firmware_download_event_callback (enum ATCMD_EVENT event, int argc, char *argv[])
{
	switch (event)
	{
		case ATCMD_BEVENT_FWBINDL_IDLE:
			g_atcmd_firmware_download_event.idle = 1;
			break;

		case ATCMD_BEVENT_FWBINDL_DROP:
			g_atcmd_firmware_download_event.drop = 1;
			break;

		case ATCMD_BEVENT_FWBINDL_FAIL:
			g_atcmd_firmware_download_event.fail = 1;
			break;

		case ATCMD_BEVENT_FWBINDL_DONE:
			g_atcmd_firmware_download_event.done = 1;
			break;

		default:
			return -1;
	}

	return 0;
}

int nrc_atcmd_firmware_download (char *bin_data, int bin_size, uint32_t bin_crc32, int verify)
{
	uint32_t offset;
	uint32_t length;
	int ret = -1;

	if (nrc_atcmd_register_callback (ATCMD_CB_EVENT, nrc_atcmd_firmware_download_event_callback) != 0)
		return -1;

	if (nrc_atcmd_send_cmd("AT+FWUPDATE=0") != ATCMD_RET_OK)
		goto firmware_download_done;

	if (nrc_atcmd_send_cmd("AT+FWUPDATE=%u,0x%X,%u", bin_size, bin_crc32, verify) != ATCMD_RET_OK)
		goto firmware_download_done;

	if (nrc_atcmd_send_cmd("AT+FWUPDATE?") != ATCMD_RET_OK)
		goto firmware_download_done;

	if (nrc_atcmd_send_cmd("AT+FWBINDL?") != ATCMD_RET_OK)
		goto firmware_download_done;

	for (offset = 0 ; offset < bin_size ; offset += length)
	{
		if ((bin_size - offset) >= 4096)
			length = 4096;
		else
			length = bin_size - offset;

		g_atcmd_firmware_download_event.flags = 0;

		if (nrc_atcmd_send_cmd("AT+FWBINDL=%u,%u", offset, length) != ATCMD_RET_OK)
			goto firmware_download_done;

		if (nrc_atcmd_send_data(bin_data + offset, length) != 0)
			goto firmware_download_done;

		while (g_atcmd_firmware_download_event.flags == 0)
			usleep(1000);

		if (!g_atcmd_firmware_download_event.done)
		{
			nrc_atcmd_send_cmd("AT");
			goto firmware_download_done;
		}
	}

	if (nrc_atcmd_send_cmd("AT+FWBINDL?") != ATCMD_RET_OK)
		goto firmware_download_done;

	if (nrc_atcmd_send_cmd("AT+FWUPDATE?") != ATCMD_RET_OK)
		goto firmware_download_done;

	ret = 0;

firmware_download_done:

	nrc_atcmd_unregister_callback(ATCMD_CB_EVENT);

	return ret;
}

