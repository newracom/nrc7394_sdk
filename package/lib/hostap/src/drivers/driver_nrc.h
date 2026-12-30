/*
 * Copyright (c) 2016-2021 Newracom, Inc.
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#ifndef _DRIVER_NRC_H_
#define _DRIVER_NRC_H_

#include <stdbool.h>
#include "system_common.h"
#include "driver.h"
#include "driver_nrc_tx.h"
#include "nrc-wim-types.h"
#include "config_ssid.h"

struct wpa_supplicant;
struct nrc_wpa;
struct nrc_wpa_if;

bool nrc_handle_assoc_comeback(struct nrc_wpa_if *intf,
			       union wpa_event_data *data);
bool nrc_assoc_reject_retrying(struct nrc_wpa_if *intf);

//#define NRC_MAC_TEST_SELF_SCAN

#define NRC_WPA_NUM_INTERFACES			(2)
#define NRC_WPA_INTERFACE_NAME_0		("wlan0")
#define NRC_WPA_INTERFACE_NAME_1		("wlan1")

#if defined(INCLUDE_AP_MANY_STA)
/* One 4-address route per MAC reachable behind an associated STA. A relay
 * tier brings its whole subtree with it, so the ceiling has to sit above the
 * number of nodes, not the number of children: 255 is short of a 200-node
 * tree whose relays carry the leaves. */
#define NRC_WPA_ROUTE_MAX				512
#else
#define NRC_WPA_ROUTE_MAX				255
#endif

#if defined(MAX_STA)
#define NRC_WPA_SOFTAP_MAX_STA			MAX_STA
#else
#define NRC_WPA_SOFTAP_MAX_STA			(1024)
#endif /* !defined(MAX_STA) */
#define NRC_WPA_NUM_BEACON_MISS_ALLOWED	(20)
#define NRC_WPA_MIN_DURATION_BEACON_MISS_ALLOWED 	(3)	// In second
#define NRC_WPA_MAX_KEY_LEN 			(32)
#define NRC_WPA_MAX_KEY_INDEX 			(6)

#define _FC(T,ST)	IEEE80211_FC( WLAN_FC_TYPE_##T , WLAN_FC_STYPE_##ST )

#define ETH_P_AARP			(0x80F3)
#define ETH_P_IPX			(0x8137)
#define ETH_P_802_3_MIN		(0x0600)
#define HLEN_8023	(sizeof(struct ieee8023_hdr))

#define WLAN_BA_ADDBA_REQUEST		0	/* ADDBA request */
#define WLAN_BA_ADDBA_RESPONSE		1	/* ADDBA response */
#define WLAN_BA_DELBA				2	/* DELBA request */

#define WLAN_BA_NO_AMSDU			0
#define WLAN_BA_AMSDU				1
#define WLAN_BA_POLICY_IMM_BA		1
#define WLAN_BA_MAX_BUF				16
#define WLAN_REASON_END_BA 			37

#define WLAN_ACTION_S1G_TWT_SETUP			6
#define WLAN_ACTION_S1G_TWT_TEARDOWN		7
#define WLAN_ACTION_S1G_TWT_INFO			11

#define NRC_WPA_BD_HEADER_LENGTH	16
#define NRC_WPA_BD_MAX_DATA_LENGTH	546

extern uint8_t g_standalone_addr[6];

#define WLAN_CCMP_MIC_LEN	8
#define WLAN_BIP_MIC_LEN	8
#define WLAN_CCMP_KEY_LEN_BIT	128
#define WLAN_BIP_KEY_LEN_BIT	128

#define NRC_WPA_BUFFER_ALLOC_TRY (30)

#define NRC_BCMC_LOOP_DROP_TIME (3) // 3 seconds

enum ccmp_key_index {
	WLAN_KEY_PTK =0,
	WLAN_KEY_GTK_1 =1,
	WLAN_KEY_GTK_2 =2,
	WLAN_KEY_GTK_3 =3,
	WLAN_KEY_IGTK_4 =4,
	WLAN_KEY_IGTK_5 =5,
};

enum block_ack_state {
	BLOCK_ACK_INVALID	= 0, //0
	BLOCK_ACK_TX		= BIT(0), //1
	BLOCK_ACK_RX		= BIT(1), //2
};

enum {
	VEVENT_VENDOR_IE_CMD_0 = 0x0,
	VEVENT_VENDOR_IE_CMD_1 = 0x1,
	VEVENT_VENDOR_IE_CMD_2 = 0x2,
	VEVENT_VENDOR_IE_CMD_3 = 0x3,
	VEVENT_VENDOR_IE_CMD_4 = 0x4,
	VEVENT_VENDOR_IE_REMOTE_CMD = 0x5,
	VEVENT_VENDOR_IE_BCAST_FOTA_INFO = 0x7,
	VEVENT_VENDOR_IE_BCAST_FOTA_1 = 0x8,
	VEVENT_VENDOR_IE_BCAST_FOTA_2 = 0x9,
	VEVENT_VENDOR_IE_BCAST_FOTA_3 = 0xA,
	VEVENT_VENDOR_IE_BCAST_FOTA_4 = 0xB,
	VEVENT_VENDOR_IE_UTC = 0x1B,
};

#define MAX_TID 8

#if defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_REORDER )
struct tid_ampdu_rx {
	SemaphoreHandle_t reorder_lock;
//	u64 reorder_buf_filtered;
#ifdef INCLUDE_SIMPLE_REORDER_QUEUE
	struct nrc_wpa_rx_data ** reorder_buf;
#else
	struct nrxb_head *reorder_buf;
#endif
	uint32_t *reorder_time;
	void * sta;						// due to build error of nrc_wpa_sta
	//struct timer_list reorder_timer;
	//TimerHandle_t session_timer;
	TimerHandle_t reorder_timer;
	uint32_t last_rx;
	u16 head_seq_num;
	u16 stored_mpdu_num;
	u16 ssn;
	u16 buf_size;
	u16 timeout;
	u8 tid;
	// timer task's priority;
	u8 tmr_tsk_priority;
	u8 tmr_tsk_prio_changed; //timer priority changed
	u8 auto_seq:1,
	   removed:1,
	   started:1;
};
#endif //#if defined (INCLUDE_EARLY_FREE_SYSRXBUF)


#if defined (INCLUDE_AMPDU_AUTO_TX)
struct tid_ampdu_tx {
	uint32_t state;
	uint16_t timeout; //timeout: session timeout value to be filled in ADDBA requests
	uint8_t dialog_token;
	uint8_t tid;
};
#endif

struct sta_ampdu_mlme {
#if defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_REORDER ) || defined (INCLUDE_AMPDU_AUTO_TX)

#if	defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_REORDER )
	SemaphoreHandle_t mtx;
	/* rx */
#ifdef INCLUDE_STATIC_REORDER_INFO
	struct tid_ampdu_rx tid_rx[MAX_TID];
#else
	struct tid_ampdu_rx *tid_rx[MAX_TID];
#endif
	uint8_t tid_rx_token[MAX_TID];
	uint32_t tid_rx_timer_expired[MAX_TID];
	uint32_t tid_rx_stop_requested[MAX_TID];
	uint32_t tid_rx_manage_offl[MAX_TID];
	uint32_t agg_session_valid[MAX_TID];
	uint32_t unexpected_agg[MAX_TID];
#endif //defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_REORDER )

	/* tx */
#if defined (INCLUDE_AMPDU_AUTO_TX)
	struct tid_ampdu_tx *tid_tx[MAX_TID];
	uint32_t last_addba_req_time[MAX_TID];
	uint8_t addba_req_num[MAX_TID];
	uint8_t dialog_token_allocator;
#endif

#endif //defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_REORDER ) || defined (INCLUDE_AMPDU_AUTO_AGGR_TX)
};

#if defined(INCLUDE_CCMP_REPLAY_CHECK)
/* CCMP RX replay tracker of one key (driver_nrc_rx.c): the highest PN
 * accepted, little endian like the CCMP header, and a bitmap of the 64 PNs
 * at and below it (bit n = pn - n seen). One per PTK, in its key; three per
 * vif for GTK ids 1..3, in nrc_wpa_bss (a relay's AP and STA vifs use the
 * same ids). 16 B. Per key, not per TID (802.11-2016 12.5.3.4.4 lets a
 * receiver keep one replay counter per TID): a peer sending on several
 * ACs at once interleaves its PNs, which the window absorbs; widen it or
 * index by TID if mixed-AC drops are observed. */
struct rx_replay {
	uint8_t                 pn[6];
	uint8_t                 valid;
	uint8_t                 rsv;
	uint64_t                win;
};
#endif

#if defined(INCLUDE_SOFT_AP_PS_SUPPORT)
struct nrc_wpa_key {
	bool                    is_set[NRC_WPA_MAX_KEY_INDEX];
	uint8_t                 reserved:2;
	uint8_t                 cipher;        /* WIM Cipher */
	uint8_t                 addr[ETH_ALEN];
	uint8_t                 key[NRC_WPA_MAX_KEY_LEN];
	uint16_t                ix;            /* Key Index */
	uint16_t                key_len;
#if defined(INCLUDE_STA_REJOIN_FIX)
	uint16_t                hw_aid;        /* AID it went into the HW with */
#endif
	uint64_t                tsc;           /* key transmit sequence counter */
#if defined(INCLUDE_CCMP_REPLAY_CHECK)
	struct rx_replay        rx_pn;         /* PTK RX replay tracker */
#endif
} __attribute__ ((packed));

struct nrc_wpa_route {
	uint8_t                 addr[ETH_ALEN];
	uint32_t                ts;
	struct dl_list          list;
};

struct nrc_max_idle {
	uint8_t                 timeout_retry;
	uint16_t                period;        // usf
	uint32_t                timeout_time;  // sf second
#if defined(INCLUDE_AP_MANY_STA_DIAG)
	uint32_t                last_rx_s;     /* diag: uptime s + 1 of the last data RX, 0 none since join */
#endif
} __attribute__ ((packed));

enum POWER_STATE {
	POWER_STATE_AWAKE = 0,
	POWER_STATE_SLEEP = 1
};

#define SET_BA_STATE(sta, tid, state) \
	((sta)->block_ack = ((sta)->block_ack & ~((state) << ((tid) << 1))) | ((state) << ((tid) << 1)))
#define CLEAR_BA_STATE(sta, tid, state) ((sta)->block_ack &= ~(state << ((tid) << 1)))
#define GET_BA_STATE(sta, tid) (((sta)->block_ack >> ((tid) << 1)) & 3)

/* the restore reap (softap_many_sta_profile.mk SOFTAP_FC_RESTORE_REAP_S) is
 * the many-station SoftAP's idle path: without it the setting does nothing */
#if defined(CONFIG_NRC_FC_RESTORE_REAP_S) && !defined(INCLUDE_AP_MANY_STA)
#error "CONFIG_NRC_FC_RESTORE_REAP_S needs INCLUDE_AP_MANY_STA (CONFIG_AP_MANY_STA=y), or SOFTAP_FC_RESTORE_REAP_S=0"
#endif

struct nrc_wpa_sta {
	struct dl_list          route_list;	   /* only use softAP */
#if defined(INCLUDE_SOFT_AP_PS_SUPPORT)
	struct bu_queue         bq;
#endif
	bool                    qos;
	bool                    use_4addr;
	uint8_t                 state:3;
	enum POWER_STATE        ps:1;
	uint8_t                 mfp:1;         /* PMF negotiated (nrc_peer_pmf()) */
#if defined(INCLUDE_AP_MANY_STA) && defined(CONFIG_NRC_FC_RESTORE_REAP_S)
	uint8_t                 restore_quiet:1; /* restored, not heard since (softap_fc_restore_reap()) */
#else
	uint8_t                 reserved:1;
#endif
#if defined(INCLUDE_AP_MANY_STA)
	uint8_t                 idle_orphan:2; /* expiries it outlived (softap idle) */
#endif
	uint8_t                 addr[ETH_ALEN];
	uint16_t                block_ack;
	uint16_t                aid;
#if defined (INCLUDE_SOFT_AP)
	uint16_t                listen_interval;
#endif
	struct nrc_max_idle     max_idle;
	struct nrc_wpa_key      key;
#if defined (INCLUDE_AMPDU_REORDER) || defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_AUTO_TX)
	struct sta_ampdu_mlme   ampdu_mlme;
#endif
} __attribute__ ((packed));
#else
struct nrc_wpa_key {
	uint64_t tsc;	/* key transmit sequence counter */
	uint16_t ix;	/* Key Index */
#if defined(INCLUDE_STA_REJOIN_FIX)
	uint16_t hw_aid;	/* AID it went into the HW with */
#endif
	uint8_t cipher; /* WIM Cipher */
	uint8_t addr[ETH_ALEN];
	uint8_t key[NRC_WPA_MAX_KEY_LEN];
	uint16_t key_len;
	bool is_set[NRC_WPA_MAX_KEY_INDEX];
#if defined(INCLUDE_CCMP_REPLAY_CHECK)
	struct rx_replay rx_pn;	/* PTK RX replay tracker */
#endif
};

struct nrc_wpa_route {
	struct dl_list 			list;
	bool 				used;
  	uint32_t 				ts;
	uint8_t 				addr[6];
};

struct nrc_max_idle {
	uint16_t period;		// usf
	uint32_t timeout_time;	// sf second

	uint8_t timeout_retry;
#if defined(INCLUDE_AP_MANY_STA_DIAG)
	uint32_t last_rx_s;	/* diag: uptime s + 1 of the last data RX, 0 none since join */
#endif
};

struct nrc_wpa_sta {
	struct nrc_wpa_key		key;
	uint8_t 				addr[6];

	/* only use softAP */
	struct dl_list 			route_list;
	bool					use_4addr;
	bool					mfp;	/* PMF negotiated (nrc_peer_pmf()) */
#if defined(INCLUDE_AP_MANY_STA)
	uint8_t					idle_orphan;	/* expiries it outlived (softap idle) */
#if defined(CONFIG_NRC_FC_RESTORE_REAP_S)
	uint8_t					restore_quiet;	/* restored, not heard since (softap_fc_restore_reap()) */
#endif
#endif

	uint16_t				aid;
	uint8_t 				state;
	bool					qos;
	uint16_t 				last_mgmt_stype;
	struct nrc_max_idle		max_idle;
	enum block_ack_state 	block_ack[MAX_TID];
#if defined (INCLUDE_AMPDU_REORDER) || defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_AUTO_TX)
	struct sta_ampdu_mlme   ampdu_mlme;
#endif
#if defined (INCLUDE_SOFT_AP)
	uint16_t				listen_interval;
#endif
};
#endif

struct nrc_wpa_signal_info {
	bool 					enabled;
	int8_t					rssi_last;
	int8_t 					rssi_threshold;
	int8_t					rssi_hysteresis;
};

struct nrc_wpa_bss {
	uint8_t					bssid[6];
	uint8_t					ssid[32];
	uint8_t					ssid_len;
	struct nrc_wpa_key		broadcast_key[2];
#if defined(INCLUDE_CCMP_REPLAY_CHECK)
	struct rx_replay		gtk_rx_pn[3];	/* GTK ids 1..3 */
#endif
	uint16_t 				beacon_int;
	uint16_t 				freq;
	struct os_time 			last_beacon_update;
	bool 					authorized_1x;
	struct os_time 			last_tx_time;
	bool					qos;
	struct nrc_wpa_signal_info	signal_info;
};

struct nrc_wpa_if {
	int	vif_id;
	int sta_type;
	char if_name[6];
	uint8_t addr[6];
	void *wpa_supp_ctx;
	bool associated;
	bool is_ap;
	bool pending_rx_mgmt;
	bool set_rekey_offload;
	struct nrc_wpa_sta sta;
	struct nrc_wpa_bss bss;
	struct nrc_scan_info* 	scan;
	struct nrc_wpa	*global;
	struct nrc_wpa_sta *ap_sta[NRC_WPA_SOFTAP_MAX_STA];
	int num_ap_sta;
	uint32_t bss_max_idle;
#if defined(INCLUDE_AP_MANY_STA)
	uint16_t num_route_list;	/* counts up to NRC_WPA_ROUTE_MAX (512) */
#else
	uint8_t	num_route_list;
#endif
	bool auth_wdt_suspended;
	uint32_t key_mgmt;
	struct dl_list roc_list;
	TimerHandle_t roc_timer;
#if defined(INCLUDE_WIFI_API_EXT)
	bool scan_bssid_on;		/* STA: its scans probe scan_bssid */
	uint8_t scan_bssid[ETH_ALEN];	/* (nrc_wifi_set_join_probe_bssid()) */
#endif
	/* its network's SSID (set_network ssid, wpas_recovery()): a STA learns
	 * the auth control of its own network's APs (nrc_drv_is_net_ssid()) */
	uint8_t net_ssid_len;
	uint8_t net_ssid[MAX_SSID_LEN];
};

struct nrc_wpa {
	struct wpa_supplicant	*wpa_s;
	struct nrc_wpa_if 	*intf[NRC_WPA_NUM_INTERFACES];
};

#if defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_REORDER )
/* Control Block for Rx flow */
struct nrc_rx_data_cb{
	u8 vif_id;
	u8 error_mic;           //For michael_mic_verify()
	u8 center_freq;         //For nrc_wpa_scan_sta_rx(), nrc_wap_mgmt_ap_rx(),nrc_wpa_eapol()
#if defined(INCLUDE_CCMP_REPLAY_CHECK)
	u8 error_key;           //For nrc_replay_rx_check()
#endif
};
#endif

struct nrc_wpa_rx_data {
#if defined (INCLUDE_EARLY_FREE_SYSRXBUF) || defined (INCLUDE_AMPDU_REORDER )
	struct nrc_wpa_rx_data		*next;
	struct nrc_wpa_rx_data		*prev;
    struct nrc_rx_data_cb	     cb;
#endif
	struct nrc_wpa_if* intf;
	struct nrc_wpa_sta* sta;
	LMAC_RXHDR *rxh;
	RXINFO	*rxi;
	uint16_t len;
	union {
		uint8_t *frame;
		struct ieee80211_mgmt *mgmt;
		struct ieee80211_hdr *hdr;
	} u;
	bool is_8023;
	uint16_t offset_8023;
	SYS_BUF* buf;
	uint32_t ref_time;
};

struct nrc_wpa_rx_event {
	uint8_t *frame;
	uint16_t len;
	uint16_t freq;
	void* pv;
	uint16_t subtype;
	uint32_t ref_time;
};

struct nrc_wpa_roc {
	struct dl_list node;
	uint32_t freq;
	uint32_t duration;
	uint32_t start_time;
};

struct nrc_wpa_log_event {
	char *msg;
	uint16_t len;
	int level;
};

enum nrc_driver_event_type {
	NRC_DRIVER_EVENT_SUPP           = BIT(0),
	NRC_DRIVER_EVENT_APP            = BIT(1),
#if defined(INCLUDE_AP_MANY_STA)
	/* SoftAP idle expiry (EVENT_DEAUTH): the deauth frame goes out where the
	 * event is delivered, so only with it and before the keys are removed */
	NRC_DRIVER_EVENT_IDLE_EXPIRY    = BIT(2),
#endif
	NRC_DRIVER_EVENT_ALL            = 0xFF
};

struct nrc_driver_event {
	uint8_t mask;
	uint8_t type;
	struct nrc_wpa_if *intf;
	void *addr;
	void *frame;
	size_t addr_len;
	size_t frame_len;
	union wpa_event_data data;
#if defined(CONFIG_NRC_SAE_ADMISSION)
	/* a SoftAP's SAE commit, counted in the event queue (driver_nrc.c) */
	uint8_t sae_commit;
#endif
} STRUCT_PACKED;

/*
 * The SoftAP's SAE admission (CONFIG_NRC_SAE_ADMISSION, the many-station
 * SoftAP profile): nrc_driver_event() refuses an SAE commit before it takes
 * heap (nrc_sae_admission_drop()), marks and counts the events it queues
 * (nrc_sae_queue_mark(), nrc_sae_queued(): the value it returns), and the
 * handler drops a commit when it comes out (nrc_sae_dequeue_drop()). The
 * calls on every event are in driver_nrc.c (RAM), a commit's own work in
 * driver_nrc_softap.c (XIP). Without it: never, and 0.
 */
#if defined(CONFIG_NRC_SAE_ADMISSION) && defined(INCLUDE_SOFT_AP)
extern uint32_t nrc_sae_queued_n;
bool nrc_sae_is_commit(struct nrc_wpa_if *intf, const struct nrc_driver_event *event);
void nrc_sae_queue_mark(struct nrc_wpa_if *intf, struct nrc_driver_event *event,
			struct nrc_driver_event *devent);
int nrc_sae_queued(const struct nrc_driver_event *event);
bool nrc_sae_admission_refuse(struct nrc_wpa_if *intf, struct nrc_driver_event *event);
bool nrc_sae_dequeue_refuse(const struct nrc_driver_event *event);
/*
 * The SoftAP's SAE commits since boot, every SoftAP vif's: in - every one
 * that came in, refused or queued; lost - the ones that went unanswered for
 * lack of room (refused here, hostapd's open session cap, its commit queue
 * full). The auth control adaptation's input (api_softap_dac.c).
 */
void nrc_softap_sae_counts(uint32_t *in, uint32_t *lost);

static inline bool nrc_sae_admission_drop(struct nrc_wpa_if *intf,
					  struct nrc_driver_event *event)
{
	return nrc_sae_is_commit(intf, event) && nrc_sae_admission_refuse(intf, event);
}

static inline bool nrc_sae_dequeue_drop(struct nrc_wpa_if *intf,
					const struct nrc_driver_event *event)
{
	(void)intf;
	return event->sae_commit && nrc_sae_dequeue_refuse(event);
}
#else
static inline bool nrc_sae_admission_drop(struct nrc_wpa_if *intf,
					  struct nrc_driver_event *event)
{
	(void)intf;
	(void)event;
	return false;
}

static inline int nrc_sae_queued(const struct nrc_driver_event *event)
{
	(void)event;
	return 0;
}
#endif

/*
 * NRC: a many-station SoftAP's settings at run time
 * (softap_many_sta_profile.mk; driver_nrc_softap.c, hostapd's in
 * ../ap/nrc_ap_tune.h). Each starts from its build value and exists only
 * with it; global, every SoftAP vif's. nrc_softap_tune_get(): the value, -1
 * not in this build. nrc_softap_tune_set(): 0, -1 not in this build or out
 * of its range (nrc_softap_tune_check() the same without setting).
 */
enum nrc_softap_tune_id {
	NRC_SOFTAP_TUNE_SAE_QUEUE_MAX,		/* 0 (hostapd's own) .. MAX_STA */
	NRC_SOFTAP_TUNE_SAE_PENDING_MAX,	/* 0 (no cap) .. MAX_STA */
	NRC_SOFTAP_TUNE_SAE_MIN_FREE_HEAP,	/* bytes, 0 (no floor) .. 65535 */
	NRC_SOFTAP_TUNE_SAE_MIN_FREE_BLOCK,	/* bytes, 0 (no floor) .. 16384 */
	NRC_SOFTAP_TUNE_FC_RESTORE_REAP_S,	/* s, 0 (off) .. 65535 */
	NRC_SOFTAP_TUNE_GTK_REKEY_PACE_MS,	/* ms, 0 .. 10000 */
	NRC_SOFTAP_TUNE_PMKSA_MAX,		/* 1 .. MAX_STA */
	NRC_SOFTAP_TUNE_NUM
};
int32_t nrc_softap_tune_get(int id);
int nrc_softap_tune_check(int id, int32_t v);
int nrc_softap_tune_set(int id, int32_t v);

/* driver_nrc_xip.c, from flash: nrc_driver_event()'s wait for heap (true:
 * there is event_size now; false: the event is to be dropped), and its
 * drops since boot */
bool nrc_driver_event_heap_wait(int type, bool local_disconnect, uint32_t event_size);
uint32_t nrc_driver_event_heap_drops(void);
/* driver_nrc_xip.c: the SAE exchange on the console - a SoftAP's SAE
 * Authentication TX result (the callback for nrc_transmit(), NULL for any
 * other frame) and a STA's SAE Authentication RX */
int (*nrc_auth_tx_cb(struct nrc_wpa_if *intf, const uint8_t *frm))(SYS_BUF *);
bool nrc_auth_sta_rx_drop(struct nrc_wpa_if *intf, const struct ieee80211_mgmt *mgmt);
void nrc_auth_tx_init(void);
bool nrc_drv_is_net_ssid(int vif_id, const uint8_t *ssid, uint8_t len);

#if defined(INCLUDE_CCMP_REPLAY_CHECK)
/* a frame dropped for error_key (driver_nrc_xip.c, from flash) */
void nrc_key_err_log(int vif_id, const uint8_t *frame, int len, int hdrlen);
#endif

/* Raised from 45 to 63 to accommodate the 18 US Op35/Op36 extended channels
 * (12 BW_2M + 6 BW_4M) that are included as regular entries in the US BDF
 * and read by wpa_driver_nrc_set_supp_ch_list().
 */
#define NRC_DRIVER_BD_MAX_CH_LIST		63
struct wpa_bd_supp_param {
	uint8_t num_ch;
	uint8_t s1g_ch_index[NRC_DRIVER_BD_MAX_CH_LIST];
	uint16_t nons1g_ch_freq[NRC_DRIVER_BD_MAX_CH_LIST];
};

struct nrc_wpa_bdf {
	uint8_t	ver_major;
	uint8_t	ver_minor;
	uint16_t total_len;

	uint16_t num_data_groups;
	uint16_t reserved[4];
	uint16_t checksum_data;

	uint8_t data[];
};

struct nrc_app_event {
	int8_t vif_id;
	int8_t event_id;
	uint8_t *addr;
	bool add;
};

SYS_BUF * alloc_sys_buf_try(int hif_len, int nTry);

struct nrc_wpa_if *wpa_driver_get_interface(int vif);
struct nrc_wpa_sta* nrc_wpa_find_sta(struct nrc_wpa_if *intf,
						const uint8_t addr[ETH_ALEN],
						bool enabled);
int nrc_wpa_find_sta_idx(struct nrc_wpa_if *intf,
						const uint8_t addr[ETH_ALEN],
						bool enabled);
struct nrc_wpa_key *nrc_wpa_get_key_by_key_idx(struct nrc_wpa_if *intf,
						int key_idx);
struct nrc_wpa_key *nrc_wpa_get_key_by_addr(struct nrc_wpa_if *intf,
						const uint8_t *addr);
uint16_t nrc_wpa_find_aid(int vif_id, const uint8_t* addr, bool enabled);
bool nrc_update_route_by_aid(int vif_id, uint16_t aid, uint8_t* addr);
void wpa_driver_sta_sta_add(struct nrc_wpa_if* intf);
bool wpa_driver_get_associate_status(uint8_t vif);
void wpa_driver_sta_sta_remove(struct nrc_wpa_if* intf);
#if defined(INCLUDE_WIFI_API_EXT)
/* last deauth/disassoc the vif's AP sent it (driver_nrc_rx.c); false: none */
bool wpa_driver_get_deauth_rx(int vif, uint8_t *bssid, uint16_t *reason,
			      uint32_t *tick, uint32_t *seq);
#endif
int wpas_l2_packet_filter(uint8_t *buffer, int len);
void wpa_driver_clear_key_all(struct nrc_wpa_if *intf);
#if defined(INCLUDE_CCMP_REPLAY_CHECK)
/* CCMP RX replay check (driver_nrc_rx.c). A tracker starts over with every
 * install/remove of its key: the PTK one with its key, a GTK one from the
 * RSC of the key message (rsc NULL or zero = unknown, first frame seeds). */
void nrc_replay_key_reset(struct nrc_wpa_key *key);
void nrc_replay_gtk_reset(struct nrc_wpa_if *intf, int key_idx,
			  const uint8_t *rsc, size_t rsc_len);
void nrc_replay_gtk_reset_all(struct nrc_wpa_if *intf);
#endif
void wpa_local_deauth_event(struct nrc_wpa_if *intf, const uint8_t *addr);
void wpa_driver_nrc_tx_status(struct nrc_wpa_if* intf, const u8* data,
				size_t data_len, int ack);
int nrc_send_deauthenticate(struct nrc_wpa_if *intf, const uint8_t *a1,
				const uint8_t *a2, const uint8_t *a3, uint16_t reason_code);
int nrc_get_sec_hdr_len(struct nrc_wpa_key *key);
void nrc_start_keep_alive(struct nrc_wpa_if* intf);
void nrc_send_keep_alive(struct nrc_wpa_if* intf);
#if defined(INCLUDE_FAST_CONNECT)
/* after a fast connect restore: Nulls to draw a stale AP's deauth (driver_nrc_fc_xip.c) */
void nrc_fc_probe_start(struct nrc_wpa_if *intf);
#endif
void run_wim_set_bssid(int vif_id, uint8_t* bssid);
int nrc_usf_to_interval(uint16_t usf);
uint16_t nrc_interval_to_usf(int interval);
void refresh_bss_max_idle(struct nrc_wpa_sta* sta);
int softap_bss_max_idle_start_timer(void);
void softap_bss_max_idle_stop_timer(void);
void softap_bss_max_idle_add_sta(struct nrc_wpa_if* intf, const u8 *addr);
#if defined(CONFIG_NRC_FC_RESTORE_REAP_S) && defined(INCLUDE_AP_MANY_STA)
/* the fast connect restore's stations not heard since: expired (driver_nrc.c) */
void softap_fc_restore_reap(struct nrc_wpa_if *intf);
#endif
void softap_bss_max_idle_remove_sta(struct nrc_wpa_if* intf, const u8 *addr);
// Helper functions
static inline bool is_wep(uint8_t cipher)
{
	return (cipher == WIM_CIPHER_TYPE_WEP40 || cipher == WIM_CIPHER_TYPE_WEP104);
}

static inline bool is_key_wep(struct nrc_wpa_key *key)
{
	return (key && is_wep(key->cipher));
}

static inline bool is_ccmp(uint8_t cipher)
{
	return (cipher == WIM_CIPHER_TYPE_CCMP || cipher == WIM_CIPHER_TYPE_CCMP_256);
}

static inline bool is_key_ccmp(struct nrc_wpa_key *key)
{
	return (key && is_ccmp(key->cipher));
}

/*
 * NRC: 802.11w with this peer - PMF negotiated (sta->mfp: hostapd's
 * WLAN_STA_MFP through sta_add on a SoftAP, the association's MFP on a
 * station vif) and a PTK in place. Unlike is_pmf() (SAE/OWE BSS) it covers
 * WPA2-PSK(-SHA256) with PMF as well. Before the PTK neither side can
 * protect anything.
 */
static inline bool nrc_peer_pmf(struct nrc_wpa_sta *sta)
{
	return sta && sta->mfp && is_key_ccmp(&sta->key) && sta->key.is_set[WLAN_KEY_PTK];
}

static inline bool is_pmf(struct nrc_wpa_if *intf, struct ieee80211_hdr *hdr)
{
	if ((WLAN_FC_GET_TYPE(hdr->frame_control) == WLAN_FC_TYPE_MGMT) &&
		(intf->key_mgmt == WPA_KEY_MGMT_SAE || intf->key_mgmt == WPA_KEY_MGMT_OWE)) {
		return true;
	}
	return false;
}

bool nrc_cleanup_old_route(struct nrc_wpa_if* intf, uint8_t* addr);
void nrc_remove_route(struct nrc_wpa_if *intf, struct nrc_wpa_sta *sta, const uint8_t *addr);
#if defined(INCLUDE_WSIO_PORT)
bool nrc_cleanup_old_route_from_parent(struct nrc_wpa_if *intf, uint8_t *addr);
#endif
void nrc_print_route(int vif_id);
bool nrc_update_route(struct nrc_wpa_if* intf, struct nrc_wpa_sta* sta, uint8_t* addr);
struct nrc_wpa_route* nrc_sta_find_route(struct nrc_wpa_sta* sta, const uint8_t addr[ETH_ALEN]);
void nrc_route_flush_all(void);
uint16_t nrc_get_child_num(uint8_t vif_id);
uint16_t nrc_get_child_list(uint8_t vif_id, uint8_t (*bssid_list)[6], uint16_t len);
void nrc_set_use_4address(bool value);
bool nrc_get_use_4address(void);
void nrc_set_4address_bcmc_as_uni(bool value);
bool nrc_get_4address_bcmc_as_uni(void);
/* a group frame of a 4-address SoftAP always goes as the 3-address +
 * 4-address pair: no group frame is sent without its 3-address copy (the
 * rule that left it out while every station was 4-address is gone; a hop-1
 * node received fewer group frames with the 4-address frame alone) - the
 * count of nrc_wifi_get_bcmc_3addr_skipped() */
static inline uint32_t nrc_get_bcmc_3addr_skipped(int vif_id)
{
	(void)vif_id;
	return 0;
}
void nrc_set_route_timeout(uint32_t value);
uint32_t nrc_get_route_timeout(void);
void nrc_set_ap_dhcp_forward_block(bool value);
bool nrc_get_ap_dhcp_forward_block(void);
#if defined(INCLUDE_SA_QUERY_UNPROT_DISCONNECT)
void nrc_set_sa_query_unprot(bool value);
bool nrc_get_sa_query_unprot(void);
#endif
#if defined(INCLUDE_SA_QUERY_TEST_INJECT)
void nrc_set_sa_query_noresp(bool value);
bool nrc_get_sa_query_noresp(void);
#endif
void nrc_set_scan_max_interval(uint32_t interval);
uint32_t nrc_get_scan_max_interval();
bool nrc_scan_freq_usable(const char *value);
bool nrc_set_filter_beacon_scan(int vif, bool value);
bool nrc_get_filter_beacon_scan();
#if defined(INCLUDE_WIFI_API_EXT)
/* driver_nrc_rx.c: the roam scan window forwards vendor IEs of any SSID
 * while the STA has none (Smart Connection's boot listen) - while this is
 * true, false by default. Kept in driver_nrc_mgmt_evt.c (flash; the RX
 * path in RAM only reads it); nrc_mgmt_evt_set_boot_listen() */
extern bool nrc_boot_listen;
void nrc_mgmt_evt_set_boot_listen(bool on);
#endif
void nrc_set_backoff_start_count(uint32_t count);
uint32_t nrc_get_backoff_start_count();
int generateRandomBackoff(int retry_count) ;
void nrc_scan_retry_wait(int interval_s, int *sec, int *usec);
int nrc_driver_ap_retent(int vif_id);
int nrc_driver_ap_recovery(int vif_id);
#if defined(INCLUDE_FAST_CONNECT)
/* TX PN high-water mark of restored keys (FC_PN_MARGIN, system_recovery.h) */
void nrc_fc_pn_tx(bool sta_key);
uint64_t nrc_fc_ap_restored_tsc(int key_idx, const uint8_t *addr, uint64_t tsc);
void nrc_fc_ap_key_installed(int key_idx, const uint8_t *addr, uint64_t tsc);
bool nrc_fc_ap_pn_restored(void);
bool nrc_wpa_key_is_ret_sta_key(const struct nrc_wpa_key *key);
bool nrc_route_get_use_4addr_by_aid(int vif_id, uint16_t aid);
#endif
bool nrc_route_set_use_4addr_by_aid(int vif_id, uint16_t aid, bool use_4addr);

#if !defined(INCLUDE_NRC_DRIVER_EVENT)
void nrc_add_app_event(uint8_t vif_id, uint8_t e_id, uint8_t *addr);
struct nrc_app_event* nrc_get_app_event();
void nrc_init_app_event();
#endif
int nrc_driver_event(struct nrc_wpa_if *intf, struct nrc_driver_event *event, uint32_t delay_us);
void nrc_driver_notify_ch_switch(int vif_id);

/* NRC: wpa_supplicant's SAE authentication timeout, s; 0 = the build's
 * CONFIG_SME_SAE_AUTH_TIMEOUT (wpa_supplicant/sme.c, nrc_wifi_set_sae_auth_timeout()) */
extern unsigned int nrc_sme_sae_auth_timeout_s;
extern unsigned int nrc_sta_keep_alive_max_s;

#endif // _DRIVER_NRC_H_
