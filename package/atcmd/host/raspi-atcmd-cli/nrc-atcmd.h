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

#ifndef __NRC_ATCMD_H__
#define __NRC_ATCMD_H__
/**********************************************************************************************/

#include "common.h"

/**********************************************************************************************/

#define ATCMD_MSG_LEN_MIN		4			/* 'AT\r\n' */
#define ATCMD_MSG_LEN_MAX		(1 * 128)
/* a message from the target: room past the target's own 128 B, so that a
 * target built with a larger message buffer is not cut here */
#define ATCMD_RECV_MSG_LEN_MAX	(4 * 128)

#define ATCMD_DATA_LEN_MAX		(4 * 1024) 	/* f/w atcmd.h ATCMD_DATA_LEN_MAX */

#define ATCMD_IPADDR_LEN_MIN	STR_IP6ADDR_LEN_MIN
#define ATCMD_IPADDR_LEN_MAX	STR_IP6ADDR_LEN_MAX

/**********************************************************************************************/

enum ATCMD_BOOT_REASON
{
	ATCMD_BOOT_POR = (1 << 0),
	ATCMD_BOOT_WDT = (1 << 1),
	ATCMD_BOOT_PMC = (1 << 2),
	ATCMD_BOOT_HSPI = (1 << 3)
};

enum ATCMD_RET_TYPE
{
	ATCMD_RET_TIMEOUT = -2,
	ATCMD_RET_ERROR = -1,
	ATCMD_RET_OK = 0,
	ATCMD_RET_WAIT,
	ATCMD_RET_NONE
};

enum ATCMD_EVENT
{
	ATCMD_EVENT_START = 0,

	ATCMD_BEVENT_FWBINDL_IDLE = ATCMD_EVENT_START,
	ATCMD_BEVENT_FWBINDL_DROP,
	ATCMD_BEVENT_FWBINDL_FAIL,
	ATCMD_BEVENT_FWBINDL_DONE,

	ATCMD_BEVENT_SFUSER_IDLE,
	ATCMD_BEVENT_SFUSER_DROP,
	ATCMD_BEVENT_SFUSER_FAIL,
	ATCMD_BEVENT_SFUSER_DONE,

	/* Wi-Fi Events */
	ATCMD_WEVENT_CONNECT_SUCCESS,
	ATCMD_WEVENT_DISCONNECT,

	ATCMD_WEVENT_STA_CONNECT,
	ATCMD_WEVENT_STA_DISCONNECT,

	ATCMD_WEVENT_DHCP_START,
	ATCMD_WEVENT_DHCP_STOP,
	ATCMD_WEVENT_DHCP_BUSY,
	ATCMD_WEVENT_DHCP_FAIL,
	ATCMD_WEVENT_DHCP_SUCCESS,
	ATCMD_WEVENT_DHCP_TIMEOUT,

	ATCMD_WEVENT_FOTA_VERSION,
	ATCMD_WEVENT_FOTA_BINARY,
	ATCMD_WEVENT_FOTA_DOWNLOAD,
	ATCMD_WEVENT_FOTA_UPDATE,
	ATCMD_WEVENT_FOTA_FAIL,

	ATCMD_WEVENT_DEEPSLEEP_WAKEUP,

	/* Socket Events */
	ATCMD_SEVENT_CONNECT,
	ATCMD_SEVENT_CLOSE,
	ATCMD_SEVENT_SEND_IDLE,
	ATCMD_SEVENT_SEND_DROP,
	ATCMD_SEVENT_SEND_EXIT,
	ATCMD_SEVENT_SEND_ERROR,
	ATCMD_SEVENT_RECV_READY,
	ATCMD_SEVENT_RECV_ERROR,

	/* WSIO Events (+WSIOEVENT): names of their own, looked up apart from the others */
	ATCMD_WSIOEVENT_START,
	ATCMD_WSIOEVENT_ROOT_UP = ATCMD_WSIOEVENT_START,
	ATCMD_WSIOEVENT_ROOT_FAIL,
	ATCMD_WSIOEVENT_SEND_DONE,
	ATCMD_WSIOEVENT_SEND_IDLE,
	ATCMD_WSIOEVENT_SEND_DROP,
	ATCMD_WSIOEVENT_SEND_EXIT,
	ATCMD_WSIOEVENT_SEND_ERROR,
	ATCMD_WSIOEVENT_TX_RESULT,
	ATCMD_WSIOEVENT_RX_DROP,
	ATCMD_WSIOEVENT_PING_DONE,
	ATCMD_WSIOEVENT_TREE_FAIL,
	ATCMD_WSIOEVENT_BC_DONE,	/* <id>,<status>: an AT+WSIOBC send's end (atcmd_wsio_tx.c) */

	ATCMD_EVENT_END,
	ATCMD_EVENT_NUM = ATCMD_EVENT_END,
};

enum ATCMD_CB_TYPE
{
	ATCMD_CB_BOOT = 0,
	ATCMD_CB_INFO,
	ATCMD_CB_EVENT,
	ATCMD_CB_RXD
};

enum ATCMD_DATA_TYPE
{
	ATCMD_DATA_SOCKET = 0,
	ATCMD_DATA_FWBIN,
	ATCMD_DATA_SFUSER,
	ATCMD_DATA_SFSYSUSER,
	ATCMD_DATA_WSIO
};

#define ATCMD_MACADDR_LEN		17

typedef struct
{
	enum ATCMD_DATA_TYPE type;
	int length;

	union
	{
		struct
		{
			int id;
			char remote_addr[ATCMD_IPADDR_LEN_MAX + 1];
			int remote_port;
			bool verbose;
		}; /* socket */

		struct
		{
			int offset;
		}; /* sfuser & sfsysuser */

		struct
		{
			char src_mac[ATCMD_MACADDR_LEN + 1];
			int proto;	/* +WSIORXP's protocol; 0: +WSIORXD (the application's) */
		} wsio;
	};
} atcmd_rxd_t;

typedef int (*atcmd_boot_cb_t) (int reason, bool event);
typedef int (*atcmd_info_cb_t) (const char *cmd, int argc, char *argv[]);
typedef int (*atcmd_event_cb_t) (enum ATCMD_EVENT event, int argc, char *argv[]);
typedef void (*atcmd_rxd_cb_t) (atcmd_rxd_t *rxd, char *data);

/**********************************************************************************************/

extern char *nrc_atcmd_param_to_str (const char *param, char *str, int len);

extern bool nrc_atcmd_get_ready (void);
extern void nrc_atcmd_set_ready (bool ready);

extern int nrc_atcmd_send (char *buf, int len);
extern int nrc_atcmd_send_cmd (const char *fmt, ...);
/* seconds a command waits for its OK / ERROR before it returns
 * ATCMD_RET_TIMEOUT; 0 (the default): for ever. Returns the previous value. */
extern int nrc_atcmd_set_timeout (int sec);
extern int nrc_atcmd_send_data (char *data, int len);
extern void nrc_atcmd_recv (char *buf, int len);

extern int nrc_atcmd_register_callback (int type, void *func);
extern int nrc_atcmd_unregister_callback (int type);

extern bool nrc_atcmd_log_print (int log);
#define nrc_atcmd_log_on()		nrc_atcmd_log_print(1)
#define nrc_atcmd_log_off()		nrc_atcmd_log_print(0)
#define nrc_atcmd_log_is_on()	nrc_atcmd_log_print(-1)

extern void nrc_atcmd_data_reset (void);
extern void nrc_atcmd_data_info (uint64_t *send, uint64_t *recv);
extern int nrc_atcmd_data_print (int send, int recv);

extern int nrc_atcmd_firmware_download (char *bin_data, int bin_size, uint32_t bin_crc32, int verify);

/**********************************************************************************************/
#endif /* #ifndef __NRC_H__ */


