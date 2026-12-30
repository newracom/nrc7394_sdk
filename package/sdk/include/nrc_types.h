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

#ifndef __NRC_TYPES_H__
#define __NRC_TYPES_H__

// Type Definition
typedef signed char                 int8_t;
typedef unsigned char               uint8_t;
typedef signed short                int16_t;
typedef unsigned short              uint16_t;
typedef signed long                 int32_t;
typedef unsigned long               uint32_t;
typedef signed long long            int64_t;
typedef unsigned long long          uint64_t;

typedef int8_t s8;
typedef uint8_t u8;
typedef int16_t s16;
typedef uint16_t u16;
typedef int32_t s32;
typedef unsigned int u32;
typedef int64_t s64;
typedef uint64_t u64;

#define MAX_SCAN_RESULTS				(30)
#define MAX_SSID_LENGTH					(32)
#define MAX_BSSID_LENGTH				(17)
#define MAX_CC_LENGTH					(3)
#define MAX_STATIC_IP_LENGTH			(48)
#define MAX_PW_LENGTH					(64)
#define MAX_PMK_LENGTH                  (64)
#define MAX_MAC_ADDR					(17)

#ifdef MAX_STA
#define MAX_STA_CONN_NUM				MAX_STA
#else
#define MAX_STA_CONN_NUM				10
#endif

typedef enum {
	NRC_SUCCESS = 0,
	NRC_FAIL = -1,
	NRC_ERR_TWT_NO_AGREEMENT = -2	/* TWT started, no agreement yet */
} nrc_err_t;

/** @brief Wi-Fi state */
typedef enum {
	WIFI_STATE_UNKNOWN = -1,

	WIFI_STATE_INIT = 0,
	WIFI_STATE_CONNECTED,
	WIFI_STATE_DISCONNECTED,
	WIFI_STATE_TRY_CONNECT,
	WIFI_STATE_TRY_DISCONNECT,
	WIFI_STATE_SOFTAP_CONFIGURED,
	WIFI_STATE_SOFTAP_TRY_START,
	WIFI_STATE_SOFTAP_START,
	WIFI_STATE_DHCPS_START,

	WIFI_STATE_MAX,
} tWIFI_STATE_ID;

/** @brief Wi-Fi event type */
typedef enum {
	WIFI_EVT_SCAN = 0,
	WIFI_EVT_SCAN_DONE,
	WIFI_EVT_CONNECT_SUCCESS,
	WIFI_EVT_DISCONNECT,
	WIFI_EVT_AP_STARTED,
	WIFI_EVT_VENDOR_IE,
	WIFI_EVT_AP_STA_CONNECTED,
	WIFI_EVT_AP_STA_DISCONNECTED,
	WIFI_EVT_ASSOC_REJECT,
	WIFI_EVT_BEACON,
	WIFI_EVT_CONNECT_ABORT,
	WIFI_EVT_AUTH_REJECT,
	WIFI_EVT_AUTH_REJECT_MAX_STA,
	/* the management frame events (data types below): last, so v1.3's ids
	 * above never move */
	WIFI_EVT_VENDOR_ACTION,
	WIFI_EVT_AP_AUTH_RX,
	WIFI_EVT_CHANNEL_SWITCH,

	WIFI_EVT_MAX,
} tWIFI_EVENT_ID;

/*
 * WIFI_EVT_CHANNEL_SWITCH: an associated STA vif followed its AP's channel
 * switch announcement - the radio, and a SoftAP on it, is on the new
 * channel, still associated. Reported once after the move, with the STA
 * vif's id, from the event manager's thread (a callback that has more to do
 * than note it hands it to its own task). The fast connect records take the
 * new channel by themselves (nrc_wifi_fast_connect_channel_switched()).
 */
typedef struct {
	uint16_t freq;		/* the new channel, S1G, 100 kHz (as a scan list's) */
	uint8_t bw;		/* MHz */
} nrc_wifi_ch_switch_t;

/*
 * WIFI_EVT_VENDOR_ACTION: a broadcast or unicast Public Action frame
 * (category 4) of action Vendor Specific (9) with the OUI and OUI type the
 * application registered (nrc_wifi_set_vendor_action_rx(); none by default),
 * heard on any vif. The driver keeps it from hostapd / wpa_supplicant.
 * Reported with the id of the vif that heard it, rx_vif too (a relay hears
 * a broadcast on both, once per vif). The data is valid during the callback
 * only.
 */
#define WIFI_VENDOR_ACTION_BODY_MAX	64	/* longer ones are not reported */

typedef struct {
	uint8_t sa[6];
	int8_t rssi;		/* dBm, of this frame */
	uint8_t rx_vif;
	uint16_t len;		/* body bytes */
	uint16_t sn;		/* the frame's 802.11 sequence number (a group
				 * Action from the driver carries 0: the LMAC keeps a
				 * group frame's own, nrc_send_action_tx_status() none) */
	uint8_t body[];		/* from the category byte on */
} nrc_wifi_vendor_action_t;

/*
 * WIFI_EVT_AP_AUTH_RX: a SoftAP received an Authentication frame, reported
 * before hostapd handles it (the events keep the frames' order). Reported
 * with the SoftAP's vif id. Only while asked for
 * (nrc_wifi_set_ap_auth_events()): none by default.
 */
typedef struct {
	uint8_t vif;
	uint8_t sa[6];
	uint8_t sae_commit;	/* auth_alg SAE and transaction 1 */
	uint16_t auth_alg;
	uint16_t auth_transaction;
} nrc_wifi_ap_auth_rx_t;

/** @brief Network address status */
typedef enum {
	NET_ADDR_NOT_SET = 0,
	NET_ADDR_DHCP_STARTED,
	NET_ADDR_SET,
} tNET_ADDR_STATUS;

typedef void (*event_callback_fn)(int vif, tWIFI_EVENT_ID event, int data_len, void *data);

typedef struct event_callback_list {
	event_callback_fn fn;
	struct event_callback_list* next;
}event_callback_list_t;

/** @brief Wi-Fi security mode */
typedef enum {
	WIFI_SEC_OPEN = 0,
	WIFI_SEC_WPA2,
	WIFI_SEC_WPA3_OWE,
	WIFI_SEC_WPA3_SAE,
	WIFI_SEC_DPP,
	WIFI_SEC_MAX,
} tWIFI_SECURITY;

/** @brief Wi-Fi sae_pwe */
typedef enum {
	WIFI_SAE_PWE_HAP = 0, //hunting-and-pecking loop only
	WIFI_SAE_PWE_H2E,	//hash-to-element only
	WIFI_SAE_PWE_BOTH, //both hunting-and-pecking loop and hash-to-element enabled
	WIFI_SAE_PWE_MAX,
} tWIFI_SAE_PWE;

/** @brief Wi-Fi EAP type */
typedef enum {
	WIFI_EAP_NONE = 0,
	WIFI_EAP_TLS,
	WIFI_EAP_TTLS,	/* TTLS-MSCHAPv2 */
	WIFI_EAP_PEAP,	/* PEAPv0-MSCHAPv2 */

	WIFI_EAP_MAX,
} tWIFI_EAP;

/** @brief Wi-Fi API operation status	*/
typedef enum {
	WIFI_SUCCESS			= 0,
	WIFI_NOMEM				= -1,
	WIFI_BUSY				= -2,
	WIFI_ABORTED			= -3,
	WIFI_NOOP				= -4,

	WIFI_INVALID			= -5,
	WIFI_INVALID_STATE		= (WIFI_INVALID - 1),

	WIFI_TIMEOUT			= -10,
	WIFI_TIMEOUT_DHCP		= (WIFI_TIMEOUT - 1),

	WIFI_FAIL 				= -15,
	WIFI_FAIL_INIT 			= (WIFI_FAIL - 1),
	WIFI_FAIL_CONNECT		= (WIFI_FAIL - 2),
	WIFI_FAIL_DHCP			= (WIFI_FAIL - 3),
	WIFI_FAIL_SET_IP		= (WIFI_FAIL - 5),
	WIFI_FAIL_SOFTAP		= (WIFI_FAIL - 6),
	WIFI_FAIL_SOFTAP_NOSTA		= (WIFI_FAIL - 7),
	WIFI_FAIL_ASSOC_REJECT		= (WIFI_FAIL - 8),
	WIFI_FAIL_AUTH_REJECT		= (WIFI_FAIL - 9),
	WIFI_FAIL_AUTH_REJECT_DENIED_NO_MORE_STAS	= (WIFI_FAIL - 10),
}tWIFI_STATUS;

/** @brief IP mode	*/
typedef enum {
	WIFI_STATIC_IP= 0,
	WIFI_DYNAMIC_IP
}tWIFI_IP_MODE;

/** @brief Tx Power type	*/
typedef enum {
	WIFI_TXPOWER_AUTO= 0,
	WIFI_TXPOWER_LIMIT,
	WIFI_TXPOWER_FIXED
}tWIFI_TXPOWER_TYPE;

/** @brief Wi-Fi country code 	*/
typedef enum {
	WIFI_CC_UNKNOWN = -1,

	WIFI_CC_US = 0,
	WIFI_CC_JP,
	WIFI_CC_K1,
	WIFI_CC_T8, // Deprecated. Don't use this.
	WIFI_CC_EU = 4,
	WIFI_CC_CN, // Deprecated. Don't use this.
	WIFI_CC_NZ,
	WIFI_CC_AU,
	WIFI_CC_K2,
	WIFI_CC_S8, // Deprecated. Don't use this.
	WIFI_CC_S9, // Deprecated. Don't use this.
	WIFI_CC_T9, // Deprecated. Don't use this.
	WIFI_CC_TW = 12,
	WIFI_CC_SG,

	WIFI_CC_MAX
}tWIFI_COUNTRY_CODE;

/** @brief Wi-Fi bandwidth 	*/
typedef enum {
	WIFI_1M = 1,
	WIFI_2M = 2,
	WIFI_4M = 4
}tWIFI_BANDWIDTH;

/** @brief Wi-Fi device mode 	*/
typedef enum {
	WIFI_MODE_STATION = 0,
	WIFI_MODE_AP,

	WIFI_MODE_MAX
}tWIFI_DEVICE_MODE;

typedef enum {
	WIFI_NETWORK_MODE_BRIDGE = 0,
	WIFI_NETWORK_MODE_NAT,

	WIFI_NETWORK_MODE_MAX
}tWIFI_NETWORK_MODE;

/** @brief Wi-Fi STA state 	*/
typedef enum {
	WIFI_STA_INVALID = 0xFF,
	WIFI_STA_AUTH = 0,
	WIFI_STA_ASSOC = 1,
} tWIFI_STA_STATE;

/** @brief Wi-Fi TID (Traffic Identifier) */
typedef enum {
	WIFI_TID_BE,
	WIFI_TID_BK,
	WIFI_TID_VI,
	WIFI_TID_VO,
} tWIFI_TID;

/** @brief Wi-Fi Guard interval type */
typedef enum {
	WIFI_GI_UNKNOWN = -1,
	WIFI_GI_LONG,
	WIFI_GI_SHORT,
} tWIFI_GI;

/** @brief Wi-Fi ignore broadcast SSID */
typedef enum {
	WIFI_IGNORE_BROADCAST_SSID_FULL,
	WIFI_IGNORE_BROADCAST_SSID_EMPTY,
	WIFI_IGNORE_BROADCAST_SSID_CLEAR,
} tWIFI_IGNORE_BROADCAST_SSID;

/** @brief Wi-Fi scan mode */
typedef enum {
	WIFI_SCAN_MODE_ACTIVE,
	WIFI_SCAN_MODE_PASSIVE,
} tWIFI_SCAN_MODE;

typedef struct {
	int vif_id;
	uint32_t timeout_ms;
	const char *ssid;
	const uint16_t *freq_list;
	uint8_t num_freq;
} SCAN_CONFIG;

#define SCAN_CONFIG_INIT(vif) (SCAN_CONFIG){ \
	.vif_id = (vif), \
	.timeout_ms = 0, \
	.ssid = NULL, \
	.freq_list = NULL, \
	.num_freq = 0 \
}

/*
 * nrc_wifi_scan_ex2()'s: v1.3's SCAN_CONFIG (base, as nrc_wifi_scan_ex()
 * takes it) and what the SDK's services add.
 * Fill it from SCAN_CONFIG_EXT_INIT(): every field 0 / NULL = the scan as
 * nrc_wifi_scan_ex() does it.
 *
 * bssid: "xx:xx:xx:xx:xx:xx": the probe request goes to that BSS (unicast,
 * retried until ACKed) instead of broadcast, so only it answers. NULL:
 * broadcast.
 *
 * Active-scan spread, all 0 = the scan as before. start_delay_ms: the scan
 * starts this much later, once; a spread scan that opens a power-up /
 * rejoin event waits the UMAC's jitter on top (nrc_wifi_scan_set_spread(),
 * base.timeout_ms covers it).
 * spread NRC_SCAN_SPREAD_ON, on an active scan: the channel order starts at
 * a random index, each probe goes out at U(0, d/2) after the switch,
 * d = active_dwell_ms (0: nrc_wifi_set_active_scan_dwell()'s table,
 * 300/250/200 ms at 1/2/4 MHz), and a broadcast scan for one SSID (ssid
 * set, bssid NULL) carries the tries IE (nrc_wifi_scan_get_tries()).
 * pin_freq (S1G, 100 kHz like freq_list; 0: none): scanned first, the rest
 * rotates - the position in freq_list says nothing, the supplicant sorts it
 * in its own channel order. A passive scan ignores spread and keeps its
 * dwell. While the start waits the MAC is not scanning.
 * NRC_SCAN_SPREAD_NO_PROBE_OFFSET with it: the probe at once on each
 * channel (below).
 * cancel: polled while the call waits (also during start_delay_ms); once
 * true the scan is aborted and the call returns WIFI_ABORTED.
 */
typedef struct {
	SCAN_CONFIG base;
	const char *bssid;
	uint32_t start_delay_ms;
	uint16_t active_dwell_ms;
	uint16_t pin_freq;
	uint8_t spread;
	volatile const bool *cancel;
} SCAN_CONFIG_EXT;

#define SCAN_CONFIG_EXT_INIT(vif) (SCAN_CONFIG_EXT){ \
	.base = SCAN_CONFIG_INIT(vif), \
	.bssid = NULL, \
	.start_delay_ms = 0, \
	.active_dwell_ms = 0, \
	.pin_freq = 0, \
	.spread = 0, \
	.cancel = NULL \
}

/* SCAN_CONFIG_EXT.spread */
#define NRC_SCAN_SPREAD_ON		0x01
/* with NRC_SCAN_SPREAD_ON: no probe offset - each channel's probe goes
 * as the scan enters it (the event jitter, the rotation, the dwell and the
 * tries IE as before). A short-dwell pass that looks for a known parent:
 * the start of a crowd is spread by the jitter, an offset of up to half
 * the dwell only leaves less of it for the answer. Default off. */
#define NRC_SCAN_SPREAD_NO_PROBE_OFFSET	0x02

/** @brief scan item */
typedef union {
	char *items[5];
	struct {
		char *bssid;
		char *freq;
		char *sig_level;
		char *flags;
		char *ssid;
		tWIFI_SECURITY security;
		tWIFI_BANDWIDTH bandwidth;
	};
} SCAN_RESULT;

/** @brief scan list */
typedef struct {
	int n_result;
	SCAN_RESULT result[MAX_SCAN_RESULTS];
} SCAN_RESULTS;

/** @brief ap info for STA */
typedef struct {
	uint8_t bssid[6];
	uint8_t ssid[32];	/* ssid_len bytes: NUL-terminated only when shorter than 32 (print with %.*s) */
	uint8_t ssid_len;
	uint8_t cc[2];
	uint16_t ch;
	uint16_t freq;
	tWIFI_BANDWIDTH bw;
	tWIFI_SECURITY security;
} AP_INFO;

/** @brief sta info for AP */
typedef struct {
	tWIFI_STA_STATE state;
	int8_t rssi;
	uint8_t snr;
	uint8_t tx_mcs;
	uint8_t rx_mcs;
	uint16_t aid;
	uint8_t addr[6];
} STA_INFO;

typedef struct {
	uint16_t total_num;
	STA_INFO sta[MAX_STA_CONN_NUM];
} STA_LIST;

typedef struct {
	uint8_t bw;	//bandwidth
	uint16_t s1g_freq; //s1g freq
	uint16_t s1g_ch_idx; //s1g ch index
	uint16_t cca; //cca count
} OPT_CH_RESULTS;

typedef struct {
	uint8_t major;
	uint8_t minor;
	uint8_t patch;
} VERSION_T;

/** @brief Wi-Fi auth control */
typedef enum {
	WIFI_DISABLE_AUTH_CONTROL,
	WIFI_ENABLE_AUTH_CONTROL,
} tWIFI_AUTH_CONTROL;

/** @brief Wi-Fi auth control */
typedef enum {
	WIFI_DISABLE_FAST_CONNECT,
	WIFI_ENABLE_FAST_CONNECT,
} tWIFI_FAST_CONNECT;


typedef void (*intr_handler_fn)(int vector);

#endif /* __NRC_TYPES_H__ */
