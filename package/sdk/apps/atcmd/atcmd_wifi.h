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

#ifndef __NRC_ATCMD_WIFI_H__
#define __NRC_ATCMD_WIFI_H__
/**********************************************************************************************/

#include "wifi_api.h"
#if defined(SUPPORT_LWIP)
#include "lwip_ping.h"
#endif


/*
 * String Length
 */
#define ATCMD_WIFI_MACADDR_LEN			17
#define ATCMD_WIFI_COUNTRY_LEN			2
#define ATCMD_WIFI_BSSID_LEN			ATCMD_WIFI_MACADDR_LEN

#define ATCMD_WIFI_SSID_LEN_MIN			1
#define ATCMD_WIFI_SSID_LEN_MAX			32

#define ATCMD_WIFI_SECURITY_LEN_MIN		4
#define ATCMD_WIFI_SECURITY_LEN_MAX		8

#define ATCMD_WIFI_PASSWORD_LEN_MIN		8
#define ATCMD_WIFI_PASSWORD_LEN_MAX		64

#define ATCMD_WIFI_HOSTNAME_LEN_MAX		32

#define ATCMD_WIFI_IPADDR_LEN_MIN		ATCMD_IPADDR_LEN_MIN
#define ATCMD_WIFI_IPADDR_LEN_MAX		ATCMD_IPADDR_LEN_MAX

#define ATCMD_WIFI_SCAN_FLAGS_LEN_MAX	128


/*
 * Default Settings
 */
/* #define ATCMD_WIFI_INIT_COUNTRY				"US" */

#define ATCMD_WIFI_INIT_TXPOWER_TYPE			TX_POWER_AUTO

#define ATCMD_WIFI_INIT_CCA_SCAN_DWELL_TIME		100 /* msec */

#define ATCMD_WIFI_INIT_SSID					"halow"
#define ATCMD_WIFI_INIT_BSSID					"00:00:00:00:00:00"
#define ATCMD_WIFI_INIT_SECURITY				"open"
#define ATCMD_WIFI_INIT_PASSWORD				""
#define ATCMD_WIFI_INIT_SAE_PWE					2 /* 0:hunting-and-pecking, 1:hash-to-element, 2:both */

#define ATCMD_WIFI_INIT_PING_INTERVAL			1000
#define ATCMD_WIFI_INIT_PING_COUNT				5
#define ATCMD_WIFI_INIT_PING_SIZE				64

#define ATCMD_WIFI_BSS_MAX_IDLE_PERIOD_MIN		1
#define ATCMD_WIFI_BSS_MAX_IDLE_PERIOD_MAX		65535
#define ATCMD_WIFI_BSS_MAX_IDLE_RETRY_MAX		100
#if defined(CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_S)
/* the many-station profile's SoftAP default (softap_many_sta_profile.mk),
 * applied at each AT+WSOFTAP start; AT+WBSSMAXIDLE overrides it */
#define ATCMD_WIFI_BSS_MAX_IDLE_RETRY_MIN		1
#define ATCMD_WIFI_INIT_BSS_MAX_IDLE_PERIOD		CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_S
#define ATCMD_WIFI_INIT_BSS_MAX_IDLE_RETRY		CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_RETRY
#if CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_S > ATCMD_WIFI_BSS_MAX_IDLE_PERIOD_MAX || \
	CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_RETRY < ATCMD_WIFI_BSS_MAX_IDLE_RETRY_MIN || \
	CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_RETRY > ATCMD_WIFI_BSS_MAX_IDLE_RETRY_MAX
#error "SOFTAP_BSS_MAX_IDLE_S / _RETRY out of the AT+WBSSMAXIDLE range"
#endif
#else
#define ATCMD_WIFI_BSS_MAX_IDLE_RETRY_MIN		3
#define ATCMD_WIFI_INIT_BSS_MAX_IDLE_PERIOD		0
#define ATCMD_WIFI_INIT_BSS_MAX_IDLE_RETRY		ATCMD_WIFI_BSS_MAX_IDLE_RETRY_MIN
#endif

#define ATCMD_WIFI_SOFTAP_BI_MIN				15
#define ATCMD_WIFI_SOFTAP_BI_MAX				65535
#define ATCMD_WIFI_SOFTAP_BI_INIT				100


/*
 * RSSI
 */
#define ATCMD_WIFI_RSSI_MIN		-128
#define ATCMD_WIFI_RSSI_MAX		0


/*
 * TX Power
 */
#define ATCMD_WIFI_TXPOWER_MIN		WIFI_TX_POWER_MIN
#define ATCMD_WIFI_TXPOWER_MAX		WIFI_TX_POWER_MAX


/*
 * Task
 */
#define ATCMD_WIFI_DHCP_TASK_PRIORITY			ATCMD_TASK_PRIORITY
#define ATCMD_WIFI_DHCP_TASK_STACK_SIZE			((4 * 1024) / sizeof(StackType_t))

/**********************************************************************************************/

enum ATCMD_WIFI_SECURITY
{
	ATCMD_WIFI_SEC_OPEN = 0,
	ATCMD_WIFI_SEC_PSK,
	ATCMD_WIFI_SEC_OWE,
	ATCMD_WIFI_SEC_SAE,

	ATCMD_WIFI_SEC_MAX
};

enum ATCMD_WIFI_EVENT
{
	ATCMD_WIFI_EVT_SCAN_DONE = 0,
	ATCMD_WIFI_EVT_CONNECT_SUCCESS,
	ATCMD_WIFI_EVT_DISCONNECT,

	ATCMD_WIFI_EVT_STA_CONNECT,
	ATCMD_WIFI_EVT_STA_DISCONNECT,

	ATCMD_WIFI_EVT_MAX
};

enum ATCMD_DHCPC_EVENT
{
	ATCMD_DHCPC_EVT_RELEASE = 0,
	ATCMD_DHCPC_EVT_RENEW,

	ATCMD_DHCPC_EVT_MAX,
};

/**********************************************************************************************/

typedef uint8_t atcmd_wifi_power_t;
typedef uint32_t atcmd_wifi_event_t;

typedef wifi_channel_t atcmd_wifi_channel_t;
typedef wifi_channels_t atcmd_wifi_channels_t;

typedef char atcmd_wifi_country_t[ATCMD_WIFI_COUNTRY_LEN + 1];
typedef char atcmd_wifi_macaddr_t[ATCMD_WIFI_MACADDR_LEN + 1];
typedef char atcmd_wifi_bssid_t[ATCMD_WIFI_BSSID_LEN + 1];
typedef char atcmd_wifi_ssid_t[ATCMD_WIFI_SSID_LEN_MAX + 1];
typedef char atcmd_wifi_security_t[ATCMD_WIFI_SECURITY_LEN_MAX + 1];
typedef char atcmd_wifi_password_t[ATCMD_WIFI_PASSWORD_LEN_MAX + 1];
typedef char atcmd_wifi_hostname_t[ATCMD_WIFI_HOSTNAME_LEN_MAX + 1];
typedef char atcmd_wifi_ipaddr_t[ATCMD_WIFI_IPADDR_LEN_MAX + 1];

typedef struct
{
	enum TX_POWER_TYPE type;
	atcmd_wifi_power_t val;	
} atcmd_wifi_txpower_t;

typedef struct
{
#define ATCMD_WIFI_SCAN_SET_PARAM_MAX	15
#define ATCMD_WIFI_SCAN_FREQ_LIST_MAX	WIFI_CHANNEL_NUM_MAX

	bool scanning;
	SCAN_RESULTS results;
} atcmd_wifi_scan_t;

typedef struct
{
	bool scanning;
	int short_interval;
	int long_interval;
	int signal_threshold;
} atcmd_wifi_bgscan_t;

typedef struct
{
	bool recovery;
	bool connected;
	bool connecting;
	bool disconnecting;
	bool ndp_preq;

	atcmd_wifi_ssid_t ssid;
	atcmd_wifi_bssid_t bssid;
	atcmd_wifi_security_t security;
	atcmd_wifi_password_t password;
} atcmd_wifi_connect_t;

#if defined(SUPPORT_LWIP)
typedef struct
{
#ifdef CONFIG_ATCMD_IPV6
	_lwip_ping_params_t params[2];
#else
	_lwip_ping_params_t params[1];
#endif
} atcmd_wifi_ping_t;
#endif /* SUPPORT_LWIP */

#ifdef CONFIG_ATCMD_SOFTAP
typedef struct
{
	bool active;
	bool dhcp_server;

	uint16_t channel_bw;
	uint16_t channel_freq;

	struct
	{
		uint8_t system;
		uint8_t current;
	} max_num_sta;

	struct
	{
		uint16_t period;
		uint8_t retry;
	} bss_max_idle;

#define ATCMD_WIFI_SSID_FULL	WIFI_IGNORE_BROADCAST_SSID_FULL
#define ATCMD_WIFI_SSID_EMPTY	WIFI_IGNORE_BROADCAST_SSID_EMPTY
#define ATCMD_WIFI_SSID_CLEAR	WIFI_IGNORE_BROADCAST_SSID_CLEAR

	int ssid_type;
	atcmd_wifi_ssid_t ssid;
	atcmd_wifi_security_t security;
	atcmd_wifi_password_t password;
} atcmd_wifi_softap_t;
#endif

typedef struct
{
#define ATCMD_WIFI_CCA_SCAN_DWELL_TIME_DEFAULT	ATCMD_WIFI_INIT_CCA_SCAN_DWELL_TIME
#define ATCMD_WIFI_CCA_SCAN_DWELL_TIME_MAX		60000

	uint8_t pref_bw;
	uint8_t optimal_ch;
	uint16_t dwell_time; /* msec */
	cca_scan_results_t results;
} atcmd_wifi_cca_scan_t;

typedef struct
{
	SemaphoreHandle_t lock;

	atcmd_wifi_event_t event;

	atcmd_wifi_country_t country;
	atcmd_wifi_channels_t supported_channels;
	atcmd_wifi_txpower_t txpower;
	atcmd_wifi_cca_scan_t cca_scan;
	
	atcmd_wifi_scan_t scan;
	atcmd_wifi_bgscan_t bgscan;
	atcmd_wifi_connect_t connect;
#if defined(SUPPORT_LWIP)
	atcmd_wifi_ping_t ping;
#endif
#ifdef CONFIG_ATCMD_SOFTAP
	atcmd_wifi_softap_t softap;
#endif

	union
	{
		int sae_pwe[4];

		struct
		{
			int sae_pwe_sta;
			int sae_pwe_ap;
			int sae_pwe_relay_sta;
			int sae_pwe_relay_ap;
		};
	};

	atcmd_wifi_hostname_t hostname;
} atcmd_wifi_info_t;

/* Kept over a deep sleep (atcmd_retinfo_t).
 * DNS servers at the time deep sleep started. The system retention cannot
 * hold 0.0.0.0 (lmac_ps_set_dns_server() skips it), so they are kept here. */
#define ATCMD_WIFI_RETINFO_DNS_MAGIC	0x444E5331 /* "DNS1" */

typedef struct
{
	uint32_t dns_magic;
	uint32_t dns[2];

	/* AT+WTWT: what the host asked for */
#define ATCMD_WIFI_TWT_INTERVAL_MAX		4294966 /* msec: the firmware's limit, UINT32_MAX us */

	uint32_t twt_interval; /* msec, 0: TWT off */
	uint8_t twt_flow_type; /* 0: announced, 1: unannounced */
} atcmd_wifi_retinfo_t;

/**********************************************************************************************/

#define ATCMD_WIFI_LOCK()				ASSERT(atcmd_wifi_lock())
#define ATCMD_WIFI_UNLOCK()				ASSERT(atcmd_wifi_unlock())

#define ATCMD_MSG_WEVENT(fmt, ...)		ATCMD_MSG_EVENT("WEVENT", fmt, ##__VA_ARGS__)

extern int atcmd_wifi_enable (void);
extern void atcmd_wifi_disable (void);

extern bool atcmd_wifi_lock (void);
extern bool atcmd_wifi_unlock (void);

extern int atcmd_wifi_deep_sleep_send_event (int wake_reason);

extern bool atcmd_wifi_softap_active (void);

/* fast connect armed before a STA join / a SoftAP start (AT+WFASTCONN) */
extern void atcmd_wifi_fast_connect_arm (void);

#if defined(CONFIG_ATCMD_WSIO) || defined(INCLUDE_FAST_CONNECT)
extern void atcmd_wifi_softap_restored (const char *ssid, const char *security,
		const char *password, uint8_t max_num_sta);
#endif
#if defined(CONFIG_ATCMD_WSIO)
extern void atcmd_wifi_softap_max_num_sta_sync (uint8_t max_num_sta);
#if defined(CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_S)
extern void atcmd_wifi_softap_bss_max_idle (uint16_t *period, uint8_t *retry);
#endif
#endif

/* fast connect: a STA link up at a boot that is not a deep-sleep wake is
 * taken over at init (_atcmd_wifi_init()), announced after the boot event
 * (_atcmd_boot_done()), and an AT+WCONN to it answers OK
 * (_atcmd_wifi_connect()); empty without fast connect */
#if defined(INCLUDE_FAST_CONNECT)
extern void atcmd_wifi_fastconn_sta_adopt (void);
extern void atcmd_wifi_fastconn_sta_event (void);
extern bool atcmd_wifi_fastconn_sta_match (const char *bssid, const char *ssid,
		const char *security, bool event_poll);
#define ATCMD_WIFI_FASTCONN_STA_ADOPT()			atcmd_wifi_fastconn_sta_adopt();
#define ATCMD_WIFI_FASTCONN_STA_EVENT(wakeup) \
	{ if (!(wakeup)) atcmd_wifi_fastconn_sta_event(); }
#define ATCMD_WIFI_FASTCONN_STA_MATCH(bssid, ssid, security, event_poll) \
	if (atcmd_wifi_fastconn_sta_match(bssid, ssid, security, event_poll)) \
		return ATCMD_SUCCESS;
#else
#define ATCMD_WIFI_FASTCONN_STA_ADOPT()
#define ATCMD_WIFI_FASTCONN_STA_EVENT(wakeup)
#define ATCMD_WIFI_FASTCONN_STA_MATCH(bssid, ssid, security, event_poll)
#endif

/* wifi_api_start_dhcp_client(), AT+WDHCP: its address reset goes through
 * the static-IP hook, which records the link's IP mode as static (the
 * DHCP hook is not called with CONFIG_ATCMD_FAST_RECOVERY), and a fast
 * connect restore then set the lease's address as a static one: no DHCP
 * client, no renewal. With fast connect the mode is recorded as DHCP
 * after that reset, before the lease, so the record written at the bind
 * carries it; empty without fast connect */
#if defined(INCLUDE_FAST_CONNECT)
extern void atcmd_wifi_fastconn_ip_mode_dhcp (void);
#define ATCMD_WIFI_FASTCONN_IP_MODE_DHCP()		atcmd_wifi_fastconn_ip_mode_dhcp();
#else
#define ATCMD_WIFI_FASTCONN_IP_MODE_DHCP()
#endif

/* A SoftAP fast connect restored, taken over at init (_atcmd_wifi_init()):
 * the WSIO root's (atcmd_wsio.c), or with fast connect elsewhere
 * atcmd_wifi_fastconn_softap_adopt(); undefined without either */
#if defined(CONFIG_ATCMD_SOFTAP) && defined(CONFIG_ATCMD_WSIO)
#define ATCMD_WIFI_SOFTAP_RESTORED(vif_id) \
	(nrc_wifi_get_state(vif_id) == WIFI_STATE_SOFTAP_START && \
	 nrc_wifi_get_recovered_by_fast_connect(vif_id) && atcmd_wsio_softap_restored(vif_id))
#elif defined(CONFIG_ATCMD_SOFTAP) && defined(INCLUDE_FAST_CONNECT)
extern bool atcmd_wifi_fastconn_softap_adopt (int vif_id);
#define ATCMD_WIFI_SOFTAP_RESTORED(vif_id)		atcmd_wifi_fastconn_softap_adopt(vif_id)
#endif
/* ... and, before the init returns: a relay's STA uplink, restored too, is
 * taken over as well (the WSIO root has no uplink: nothing) */
#if defined(CONFIG_ATCMD_WSIO)
#define ATCMD_WIFI_SOFTAP_RESTORED_STA()
#else
#define ATCMD_WIFI_SOFTAP_RESTORED_STA()		ATCMD_WIFI_FASTCONN_STA_ADOPT()
#endif

/**********************************************************************************************/
#endif /* #ifndef __NRC_ATCMD_WIFI_H__ */

