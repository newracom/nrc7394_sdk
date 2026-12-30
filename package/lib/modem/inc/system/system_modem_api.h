#ifndef	__SYSTEM_MODEM_API_H__
#define __SYSTEM_MODEM_API_H__

#include <stdbool.h>
#include "nrc-wim-types.h"
#include "system_type.h"
#include "lmac_type.h"
#include "lmac_ps_common.h"
#include "lmac_common.h"
#include "util_byte_stream.h"
#if defined (BOOT_LOADER) || (INCLUDE_RF_NRC7292RFE) || (LMAC_TEST)
#if defined(NRC7394)
#include "hal_sflash_legacy.h"
#else
#include "hal_sflash.h"
#endif
#else
#include "hal_sflash.h"
#endif

#define MAX_TI_NUM	255
#define MAX_TI_SLOT	127

#if defined (INCLUDE_STANDALONE) && defined (INCLUDE_FAST_CONNECT)
/* Fast-Connect storage regions
 * If INCLUDE_LITTLEFS_FC is defined, we do not use raw SF regions.
 * Otherwise, use legacy SF_DEVICE_INFO / SF_CORE_DUMP mapping. */
//use SF_DEVICE_INFO/SF_CORE_DUMP in flash for fast connect (TBD: change region?)
#define FAST_CONNECT_STA_REGION SF_USER_CONFIG_4
#define FAST_CONNECT_STA_REGION_SIZE (SF_SECTOR_SIZE * 2)/* 8KB */
#define FAST_CONNECT_AP_REGION SF_CORE_DUMP
#define FAST_CONNECT_AP_REGION_SIZE (SF_SECTOR_SIZE * 3) /* 12KB */
#define FAST_CONNECT_IP_REGION (FAST_CONNECT_AP_REGION + FAST_CONNECT_AP_REGION_SIZE)
#define FAST_CONNECT_IP_REGION_SIZE SF_SECTOR_SIZE /* 4KB */
#endif

struct edca_param {
	uint8_t aifsn;
	uint8_t acm;
	uint8_t aci;
	uint16_t cw_min;
	uint16_t cw_max;
	uint16_t txop_limit;
} __attribute__((packed));

struct cipher_def {
	//enum CipherType type;
	int				type;
	enum key_type	key_type;
	uint8_t 		key_id;
	uint32_t		key[MAX_KEY_ID][MAX_KEY_LEN];
	uint8_t 		addr[6];		//< MAC Address
	uint16_t		aid;
	uint8_t 		disable_hwmic;
#if defined(INCLUDE_7393_7394_WORKAROUND)
	uint16_t		hw_index;
#endif
};

struct key_item {
	bool valid;
	int vif_id;
	struct cipher_def key_info;
	struct key_item *next;
};

struct channel_def {
	uint16_t freq;
	uint8_t ch_index;
	uint8_t cca_type;
	enum ch_width band;
	int offset;
	int primary_loc;
	bool _1m_dup;
	bool en_dup_1mhz;
	bool en_1mhz_c_resp;
};

struct nrc_tx_stats {
	uint32_t mcs;
	uint32_t bw;
	uint32_t gi;
};

enum efuse_lot_ver {
	lot_TT = 0, /* "000" */
	lot_SS = 3, /* "011" */
	lot_FF = 4, /* "100" */
	lot_NA = 1 /* N/A */
};

typedef struct _auth_ctrl_t{
	uint8_t T_SLOT;
	uint8_t TI_MIN;
	uint8_t TI_MAX;
} auth_ctrl_t;

/* A vendor specific IE heard in a beacon, as given to the vendor IE event handler */
typedef struct {
	uint32_t vie_len;		// length of vie_data in bytes (the IE's length field)
	const char* vie_data;	// the IE's content: OUI(3) + subcmd(1) + data(vie_len - 4)
	uint8_t bssid[6];		// BSSID of the AP that sent the beacon
	uint16_t s1g_freq;		// center frequency of the channel the beacon was received on, in 100 kHz (9060: 906.0 MHz)
	uint8_t security;		// security of that AP, from the beacon's RSN element (tWIFI_SECURITY)
	int8_t rssi;			// RSSI of the beacon that carried this vendor IE, in dBm
	int8_t snr;				// SNR of the same beacon, in dB
	uint8_t ssid_len;		// length of ssid in bytes; 0 when the beacon carries no SSID element
	char* ssid;				// SSID of that AP, NUL terminated; NULL when ssid_len is 0
	uint32_t tsf;			// lower 32 bits of the AP's 64-bit TSF: the Timestamp field of the same beacon, in microseconds
} vendor_ie_bcn_t;

typedef struct {
	uint8_t bw;	//bandwidth
	uint16_t s1g_freq; //s1g freq
	uint16_t s1g_ch_idx; //s1g ch index
	uint16_t cca; //cca count
} opt_ch_results;

#if defined(INCLUDE_SCAN_MODE)
/* scan type (normal vs fast) */
enum {
	SCAN_TYPE_NORMAL = 0,
	SCAN_TYPE_FAST,
	SCAN_TYPE_FAST_TO_NORMAL,
	SCAN_TYPE_MAX,
};

/* scan mode (active vs passive) */
enum {
	SCAN_MODE_ACTIVE = 0,
	SCAN_MODE_PASSIVE,
	SCAN_MODE_MAX,
};
#endif

#if defined (INCLUDE_AMPDU_AUTO_TX)
enum {
	LMAC_AMPDU_TX_OFF	= 0,
	LMAC_AMPDU_TX_ON	= 1,
};
#endif

enum {
	IGNORE_BROADCAST_SSID_DISABLE = 0,
	IGNORE_BROADCAST_SSID_ENABLE_EMPTY = 1,
	IGNORE_BROADCAST_SSID_ENABLE_CLEAR	= 2,
	IGNORE_BROADCAST_SSID_ENABLE_NO_HIDDEN_SSID	= 3,
};

enum {
	TX_SUP_START_FOREVER = 2,
	TX_SUP_START_DURATION = 6,
	TX_SUP_STOP=7,
};

uint32_t system_modem_api_get_dl_hif_length(struct _SYS_BUF *packet);
uint32_t system_modem_api_get_tx_space();
uint32_t system_modem_api_get_rx_space();
void 	 system_modem_api_get_capabilities(struct wim_cap_param* param);

#define system_modem_api_get_channel_width()		lmac_get_ch_bw()
#define system_modem_api_get_prim_ch_loc(x)		lmac_get_prim_ch_loc(x)
#define system_modem_api_set_mac_address(x, y)		lmac_set_mac_address(x, y)
#define system_modem_api_get_mac_address(x)		lmac_get_mac_address(x)
#define system_modem_api_get_bssid(x)			lmac_get_bssid(x)
#define system_modem_api_get_enable_bssid(x)	lmac_get_enable_bssid(x)
#define system_modem_api_mode_bssid(x, y)		lmac_mode_bssid(x, y)
#define system_modem_api_set_aid(x, y)			lmac_set_aid(x, y)
#define system_modem_api_get_aid(x)			lmac_get_aid(x)
#define system_modem_api_set_mode(x, y)			lmac_set_mode(x, y)
#define system_modem_api_is_ap(x)			lmac_is_ap(x)
#define system_modem_api_is_sta(x)			lmac_is_sta(x)
#define system_modem_api_is_mesh(x)			lmac_is_mesh(x)
#define system_modem_api_is_mesh_ap(x)			lmac_is_mesh_ap(x)
#define system_modem_api_is_relay()			lmac_is_relay()
#define system_modem_api_is_concurrent()		lmac_is_concurrent()
#define system_modem_api_is_rev()			lmac_is_rev()
#define system_modem_api_get_mesh_vif_id()		lmac_get_mesh_vif_id()
#define system_modem_api_set_cca_ignore(x)		lmac_set_cca_ignore(x)
#define system_modem_api_get_cca_ignore()		lmac_get_cca_ignore()
#define system_modem_api_set_cipher_ignore(x, y)	lmac_set_cipher_ignore(x, y)
#define system_modem_api_set_promiscuous_mode(x, y)	lmac_set_promiscuous_mode(x, y)
#define system_modem_api_ps_set_bss_max_idle(x, y)	lmac_ps_set_bss_maxidle(x, y)
#define system_modem_api_set_ba_state(x, y, z)		lmac_ps_set_ba_state(x, y, z)
#define system_modem_api_ps_get_ret_recovered()		lmac_ps_get_ret_recovered()
#define system_modem_api_ps_get_ret_valid()		lmac_ps_get_ret_validity()
#define system_modem_api_ps_set_pmk(x, y)		lmac_ps_set_pmk(x, y)
#define system_modem_api_ps_get_pmk(x)			lmac_ps_get_pmk(x)
#define system_modem_api_ps_set_security(x)		lmac_ps_set_security(x)
#define system_modem_api_ps_set_akm(x)			lmac_ps_set_akm(x)
#define system_modem_api_ps_set_sae_pwe(x)			lmac_ps_set_sae_pwe(x)
#define system_modem_api_ps_set_key_tsc(x, y)		lmac_ps_set_key_tsc(x, y)
#define system_modem_api_ps_set_ip_mode(x)		lmac_ps_set_ip_mode(x)
#define system_api_set_promiscuous_mode(x)		lmac_set_promiscuous_mode(0, x)
#define system_api_get_bypass_beacon(x)			lmac_get_bypass_beacon_mode(x)
#define system_api_set_bypass_beacon(x)			lmac_set_bypass_beacon_mode(0, x)
#define system_modem_api_get_rate_control(x)		lmac_get_rate_control(x)
#if defined(INCLUDE_TWT_SUPPORT)
#define system_modem_api_set_twt_service_period(x, y)	lmac_set_twt_service_period(y)
#define system_modem_api_set_twt_wake_interval(x, y)	lmac_set_twt_wake_interval(y)
#define system_modem_api_get_twt_service_period()	lmac_get_twt_service_period()
#define system_modem_api_get_twt_wake_interval()	lmac_get_twt_wake_interval()
#endif /* defined(INCLUDE_TWT_SUPPORT) */
#if defined(NRC7393) || defined(NRC7394)
#define system_modem_api_enable_mac_address(x, y)	lmac_set_enable_mac_addr(x, y)
#else
#define system_modem_api_enable_mac_address(x, y)	0 // TODO
#endif /* defined(NRC7393) */
#define system_modem_api_add_key(x, y, z)		lmac_sec_add_key(x, y, z)
#define system_modem_api_set_basic_rate(x, y)		lmac_set_basic_rate(x, y)
#define system_modem_api_set_tsf_timer(x, y, z)		lmac_set_tsf_timer(x, y, z)
#define system_modem_api_get_tsf_low(x)				lmac_get_tsf_l(x)
#define system_modem_api_get_tsf_high(x)			lmac_get_tsf_h(x)
#define system_modem_api_set_response_ind(x, y)		lmac_set_response_ind(x, y)
#define system_modem_api_get_response_ind(x)		lmac_get_response_ind(x)
#define system_modem_api_set_aggregation(x, y)		lmac_set_aggregation(x, y)
#define system_modem_api_set_aggregation_ap_by_macaddr(x, y, z, a)	lmac_set_aggregation_ap(x, y, z, a, 0)
#define system_modem_api_set_aggregation_ap_by_aid(x, y, z, a)		lmac_set_aggregation_ap(x, y, z, NULL, a)
#define system_modem_api_get_aggregation(x)				lmac_get_aggregation(x)
#define system_modem_api_get_aggregation_ap_by_macaddr(x, y, z)		lmac_get_aggregation_ap(x, y, z, 0)
#define system_modem_api_get_aggregation_ap_by_aid(x, y, z)		lmac_get_aggregation_ap(x, y, NULL, z)
#define system_modem_api_support_lbt()		lmac_support_lbt()

#define system_modem_api_set_user_timeout(x,y)	lmac_ps_set_usr_timer(x, y)
#define system_modem_api_set_dyn_ps_timeout(x,y)	lmac_dyn_ps_set_timeout(x, y)
#define system_modem_api_support_modem_sleep()	lmac_ps_get_modem_sleep_support()
#define system_modem_api_stop_modemsleep()	lmac_ps_modemsleep_stop()
#define system_modem_api_go_sleep_alone(x, y)	lmac_ps_go_sleep_alone(x, y)
#define system_modem_api_wait_for_ack(x)	lmac_ps_wait_for_ack(x)
#define system_modem_api_wait_for_ack_sp(x, y)	lmac_ps_wait_for_ack_sp(x, y)
#define system_modem_api_clear_ack()	lmac_ps_clear_ack()

#define system_modem_api_ps_set_ret_short_beacon_interval(x)		lmac_ps_set_short_bcn_interval(x)
#define system_modem_api_ps_set_ret_beacon_interval(x)		lmac_ps_set_bcn_interval(x)

#define system_modem_api_set_beacon_mcs(x,y)	lmac_bcn_mcs_set(x,y)
#define system_modem_api_get_beacon_mcs(x)		lmac_bcn_mcs_get(x)
#define system_modem_api_set_beacon_1m(x,y)		lmac_bcn_1m_set(x,y)
#define system_modem_api_get_beacon_1m(x)		lmac_bcn_1m_get(x)
#define system_modem_api_set_manual_mcs(x, y)		lmac_set_manual_mcs(x, y)
#define system_modem_api_get_manual_mcs(x)		lmac_get_manual_mcs(x)
#define system_modem_api_set_tx_min_mcs(x)		lmac_set_tx_min_mcs(x)
#define system_modem_api_get_tx_min_mcs()		lmac_get_tx_min_mcs()

void     system_modem_api_set_ssid(int vif_id , uint8_t *ssid , uint8_t ssid_len);
void     system_modem_api_set_dtim_period(int vif_id, uint8_t period);
uint8_t  system_modem_api_get_dtim_period(int vif_id);
void     system_modem_api_enable_beacon(int vif_id, bool enable);
void     system_modem_api_set_beacon_suppress(int vif_id, bool suppress);
bool     system_modem_api_get_beacon_suppress(int vif_id);
uint16_t system_modem_api_get_beacon_skipped(int vif_id);
void     system_modem_api_update_beacon(int vif_id, uint8_t* ,uint16_t );
void     system_modem_api_set_beacon_interval(int vif_id, uint16_t beacon_interval);
uint16_t system_modem_api_get_beacon_interval(int vif_id);
void     system_modem_api_ap_enable_short_beacon(int vif_id, bool enable, bool fota);
void     system_modem_api_set_scan_random_delay(bool enable);
bool     system_modem_api_get_scan_random_delay(void);
/* The active-scan spread request of the next scan start, as the SDK hands
 * it over (the UMAC's own: umac_scan_spread.h); NULL disarms. */
struct system_scan_spread {
	uint32_t start_delay_ms;
	uint16_t active_dwell_ms;	/* 0: the dwell table */
	uint16_t pin_freq;		/* S1G, 100 kHz; 0: none */
	bool spread;			/* rotation, offset, active dwell, tries IE */
	uint8_t ssid_len;		/* the scan it is for (0: any) */
	const uint8_t *ssid;
	bool no_probe_offset;		/* with spread: the probe as the channel starts */
};
void     system_modem_api_scan_spread_arm(const struct system_scan_spread *req);
uint32_t system_modem_api_rand(void);
void     system_modem_api_rand_seed(uint32_t salt);
bool     system_modem_api_set_active_scan_dwell(uint8_t bw_mhz, uint16_t ms);
uint16_t system_modem_api_get_active_scan_dwell(uint8_t bw_mhz);
uint8_t  system_modem_api_scan_get_tries(void);
void     system_modem_api_scan_reset_tries(void);
void     system_modem_api_scan_set_tries_ie(const uint8_t *oui, uint8_t type);
/* the longest boot / rejoin jitter the UMAC may add to a spread scan's start
 * now (umac_scan.c umac_scan_event_jitter()): a caller's wait covers it */
uint32_t system_modem_api_scan_event_jitter_max_ms(void);
#if defined(INCLUDE_STANDALONE)
/* the radio moved to the channel a channel switch announcement named
 * (lmac_common.c LME_CSA): fast connect records, WIFI_EVT_CHANNEL_SWITCH.
 * long_call: its caller runs from RAM - a load + blx, no veneer there */
void     system_modem_api_csa_done(void) __attribute__((long_call));
#endif
#if defined(INCLUDE_STA_CSA_HINT)
/* the channel a BSS announced a switch to while the STA vif was not
 * associated (umac_s1g_ie_manager.c), while the hint lasts: its non-S1G
 * frequency and bandwidth (MHz, 0: not known). false: none */
bool     system_modem_api_get_csa_hint(uint16_t *nons1g_freq, uint8_t *bw_mhz);
/* the hint (and the radio staying) on; off by default: v1.3's move */
void     system_modem_api_set_csa_hint(bool on);
#endif
#if defined(INCLUDE_STA_CSA_SUPPORT)
/* the STA vif, associated, counting down its uplink's channel switch
 * announcement: true until the move (or the count's limit) */
bool     system_modem_api_csa_pending(int8_t vif_id);
#endif
/* the device's active-scan spread settings (nrc_wifi_scan_set_spread()) */
struct system_scan_spread_cfg {
	bool on;
	bool tries_ie;
	uint16_t n;
	uint16_t d_boot_s;
	uint16_t d_rejoin_s;
};
bool     system_modem_api_scan_set_spread_cfg(const struct system_scan_spread_cfg *cfg);
void     system_modem_api_scan_get_spread_cfg(struct system_scan_spread_cfg *cfg);
void     system_modem_api_ap_set_short_beacon_interval(int vif_id, uint16_t short_beacon_interval);
uint16_t system_modem_api_ap_get_short_beacon_interval(int vif_id);
void     system_modem_api_set_tim_flag(uint8_t vif_id);
void     system_modem_api_set_be_cwmin(int vif_id, uint16_t cw_min);
void     system_modem_api_set_bssid(int vif_id, uint8_t *bssid);
void     system_modem_api_enable_bssid(int vif_id, bool enable);
void     system_modem_api_set_edca_param(int vif_id, struct edca_param* edca);

#if defined (INCLUDE_IBSS)
bool     system_modem_api_is_ibss(int vif_id);
#endif

bool     system_modem_api_set_erp_param(int vif_id, struct wim_erp_param* p);
int      system_modem_api_get_cipher_icv_length(int type);
bool     system_modem_api_sec_set_enable_key(int vif_id, bool enable);
bool     system_modem_api_sec_get_enable_key   (int vif_id);
bool     system_modem_api_set_channel(int vif_id, uint32_t ch_freq);
void     system_modem_api_restore_sta_prim_loc(int vif_id);

#if defined(INCLUDE_NEW_CHANNEL_CTX)
bool     system_modem_api_set_channel_ps(int vif_id, struct ret_chinfo ch_info);
#endif /* defined(INCLUDE_NEW_CHANNEL_CTX) */

bool     system_modem_api_set_channel_width(int vif_id, uint8_t chan_width, uint8_t prim_loc);
int8_t   system_modem_api_get_gi(int vif_id);
bool     system_modem_api_set_gi(int vif_id, uint8_t type);
void     system_modem_api_set_short_gi(int vif_id, uint8_t short_gi, bool gi_auto_flag);
bool     system_modem_api_get_short_gi(int vif_id, GenericMacHeader *mqh);
void     system_modem_api_set_rate_control(int vif_id, bool enable);
void     system_modem_api_set_rc_mode (uint8_t vif_id, uint8_t mode);
void     system_api_get_supported_channels(uint16_t **chs, int *n_ch);
void     system_modem_api_set_txgain(uint32_t txgain);
void     system_modem_api_set_rxgain(uint32_t rxgain);
uint16_t system_modem_api_get_frequency(struct _SYS_BUF *packet);
int      system_modem_api_get_rssi(struct _SYS_BUF *packet);
uint16_t system_modem_api_get_current_channel_number();
uint8_t  system_modem_api_mac80211_frequency_to_channel(uint32_t frequency);
uint32_t system_modem_api_channel_to_mac80211_frequency(uint8_t channel);
bool     system_modem_api_set_cs_time(uint16_t value);
uint16_t system_modem_api_get_cs_time(void);
bool     system_modem_api_set_tx_pause_time(uint32_t value);
uint32_t system_modem_api_get_tx_pause_time(void);
bool     system_modem_api_set_tx_time(uint16_t cs_time, uint32_t pause_time);
bool     system_modem_api_get_duty_cycle(uint32_t *window, uint32_t *duration, uint32_t *margin);
bool     system_modem_api_enable_duty_cycle(uint32_t window, uint32_t duration, uint32_t margin);
bool     system_modem_api_disable_duty_cycle(void);
bool     system_modem_api_tx_available_duty_cycle(uint32_t *time_us);

/* Beacon Monitor milestone configuration */
bool     system_modem_api_beacon_monitor_configure_milestones(int vif_id, bool enable, uint8_t pct1, uint8_t pct2, uint8_t pct3);
bool     system_modem_api_set_cca_threshold(int vif_id, int cca_threshold);
int      system_modem_api_get_cca_threshold(int vif_id);

int8_t   system_modem_api_get_ignore_broadcast_ssid_type(void);
uint16_t system_api_get_version(void);
bool     system_modem_api_get_ndp_preq_support(void);
uint16_t system_modem_api_get_avail_system_memory(uint8_t pool_id);
uint16_t system_modem_api_get_total_system_memory(uint8_t pool_id);

#if defined(NRC7394)
uint16_t system_api_get_chip_rev_num(void);
#endif

uint8_t	 system_api_get_xtal_status(void);
void system_api_set_sub_xtal_bypass_check(bool checked);
bool system_api_get_sub_xtal_bypass_check(void);
uint32_t system_api_get_align(void);
uint32_t system_api_get_buffer_length(void);
bool 	 system_api_get_rssi(int vif_id , int8_t* rssi_avg , int8_t* rssi_last);
bool 	 system_api_get_data_rssi(int vif_id , int8_t* rssi_avg, int8_t* rssi_last);
int 	 system_api_get_bitrate(int vif_id, uint8_t *addr, bool is_tx);
#if defined(INCLUDE_MANUAL_CONT_TX_SUPPORT)
bool system_api_get_rssi_wo_conn(int vif_id, int8_t* rssi);
bool system_api_get_rssi_avg_wo_conn(int vif_id , int8_t* rssi_avg);
bool system_api_get_snr_wo_conn(int vif_id, uint8_t* snr);
bool system_api_get_snr_avg_wo_conn(int vif_id , uint8_t* snr_avg);
void system_api_set_rssi_wo_conn(int vif_id , int8_t rssi_avg, uint8_t snr);
bool system_api_get_enable_rssi_snr_wo_conn(void);
void system_api_set_enable_rssi_snr_wo_conn(bool enable);
#endif

#if defined (INCLUDE_AMPDU_AUTO_TX)
void system_modem_tx_ampdu_control(int vif_id, uint8_t control, uint8_t *addr, uint8_t tid);
#endif

bool system_modem_api_set_mcs(uint8_t mcs);
uint8_t system_modem_api_get_tx_mcs(int vif_id);
uint8_t system_modem_api_get_rx_mcs(int vif_id);

uint8_t system_modem_api_get_tx_power(int vif_id);
int system_modem_api_set_tx_power(int vif_id, int type, uint8_t txpwr);
int system_modem_api_get_tx_power_type(int vif_id);

bool system_modem_api_set_bd_data(int vif_id, struct wim_bd_param* p);
void system_modem_api_set_tx_power_by_channel_index(int vif_id, uint8_t ch_id);

enum efuse_lot_ver system_api_get_lot_ver(void);
void system_modem_api_set_channel_width_s1goper(int vif_id, uint8_t prim_ch_width, uint8_t prim_loc, uint8_t prim_ch_number);
bool system_modem_api_set_country_code(int vif_id, uint8_t *country_code);
void system_api_get_rf_cal(uint32_t address, uint8_t *buffer, size_t size);
uint32_t system_api_get_flash_size(void);
void system_api_set_sys_config_cal_use(uint8_t cal_use);
void system_api_set_sys_config_country_code(uint8_t *country_code);
void system_api_set_rf_cal(uint32_t address, uint8_t *buffer, size_t size);
void system_api_clear_rf_cal(uint32_t address, size_t size);
void system_api_set_user_config(uint32_t address, uint8_t *buffer, size_t size);
bool system_modem_api_get_1m_center_lo(int vif_id);
int  system_api_set_freq_bw_prim(uint32_t lo_freq_hz, bw_t rx_bw_index, bw_t tx_bw_index, int prim_1m_loc);
void system_api_set_tx_lpf(uint8_t vif_id);
bool system_modem_rx_per_with_rssi(int vif,
                                  uint32_t target_pkt,
                                  uint32_t idle_ms,
                                  uint32_t total_timeout_ms,
                                  uint32_t *out_rx_ok,
                                  int8_t *out_rssi);

#if defined(SF_WRITABLE)
void system_api_sflash_write(uint32_t address, struct _SYS_BUF *packet, size_t size);
uint16_t system_api_sflash_read(uint32_t sf_address, struct byte_stream *bs, int size);
uint32_t system_api_sflash_get_user_data_area_address(void);
uint32_t system_api_sflash_get_user_data_area_size(void);
bool system_api_sflash_erase_user_data_area(void);
bool system_api_sflash_write_user_data(uint32_t user_data_offset, uint8_t* data, uint32_t size);
bool system_api_sflash_read_user_data(uint8_t* buffer, uint32_t user_data_offset, uint32_t size);
bool system_api_sflash_write_device_info(uint8_t* data, uint32_t size);
bool system_api_sflash_read_device_info(uint8_t* data, uint32_t size);
int system_api_sflash_raw_transfer(const uint8_t *tx, uint32_t txLen,
                              uint8_t *rx, uint32_t rxLen);
#endif /* defined(SF_WRITABLE) */

uint16_t system_modem_api_get_hw_version();
bool system_modem_api_set_hw_version(uint16_t version);

void system_modem_api_update_probe_resp(uint8_t* probe, uint16_t len);
/* The probe response policy as the SDK hands it over (the UMAC's own:
 * umac_presp_policy.h, the same fields and mode values) */
#define SYSTEM_PRESP_MODE_LEGACY	0
#define SYSTEM_PRESP_MODE_ALWAYS	1
#define SYSTEM_PRESP_MODE_PROB		2
#define SYSTEM_PRESP_MODE_DIRECTED	3
struct system_presp_policy {
	uint8_t		mode;		/* SYSTEM_PRESP_MODE_* */
	uint8_t		k;
	uint16_t	n;
	uint8_t		growth;
	uint8_t		t_full;
	uint8_t		rate_cap;
	uint8_t		ssid_filter;
};
int system_modem_api_set_presp_policy(int vif_id, const struct system_presp_policy *policy);
int system_modem_api_get_presp_policy(int vif_id, struct system_presp_policy *policy);
void system_modem_api_refresh_probe_resp(const uint8_t *frame, uint16_t len);
void system_modem_api_read_signal_noise(int loc, uint32_t *signal, uint32_t *noise);
uint32_t system_modem_api_get_snr(struct _SYS_BUF *packet);
int system_modem_api_get_avg_snr(int vif_id);
uint32_t system_modem_api_get_current_snr(int loc);
uint32_t system_modem_api_get_current_snr_precise(int loc);
uint32_t system_modem_api_get_current_noise(int loc);
void system_modem_api_init_retention();
int system_modem_api_ps_set_sleep(uint8_t sleep_mode, uint64_t interval_ms);
void system_modem_api_ps_cleanup_dl_ring();
bool system_modem_api_set_listen_interval(int vif_id, uint16_t interval);
bool system_modem_api_get_listen_interval(int vif_id, uint16_t *interval, uint32_t *interval_ms);
bool system_modem_api_ps_set_user_data(void* data, uint16_t size);
bool system_modem_api_ps_get_user_data(void* data, uint16_t size);
uint16_t system_modem_api_ps_get_user_data_size(void);
#if!defined(NRC7292)
uint64_t system_modem_api_ps_get_sleep_duration(void);
#endif

bool system_modem_api_twt_get_active(void);
struct lmac_twt_sta_cfg;
struct lmac_twt_sta_status;
bool system_modem_api_twt_sta_config(const struct lmac_twt_sta_cfg *cfg);
bool system_modem_api_twt_sta_start(bool start);
bool system_modem_api_twt_sta_status(struct lmac_twt_sta_status *st);
void system_modem_api_twt_set_responder_support(bool support);
int system_modem_api_raw_enable(int vif_id, bool enable);

#if defined(INCLUDE_SCAN_MODE)
uint8_t system_modem_api_get_scan_type(void);
bool system_modem_api_set_scan_type(uint8_t type);
uint8_t system_modem_api_get_scan_mode(void);
bool system_modem_api_set_scan_mode(uint8_t mode);
uint8_t *system_modem_api_get_fast_bssid();
bool system_modem_api_set_fast_bssid(uint8_t *bssid);
bool system_modem_api_get_fast_scan_fail();
void system_modem_api_set_fast_scan_fail(bool fail);
bool system_modem_api_set_fast_scan_param(char * ssid, char* bssid, uint16_t freq, uint8_t security);
uint8_t system_modem_api_get_fast_scan_cnt();
void system_modem_api_set_fast_scan_cnt(uint8_t count);
#else
static inline uint8_t system_modem_api_get_scan_type(void) {return 0;}
static inline bool system_modem_api_set_scan_type(uint8_t type) {return true;}
static inline uint8_t system_modem_api_get_scan_mode(void) {return 0;}
static inline bool system_modem_api_set_scan_mode(uint8_t mode) {return true;}
static inline uint8_t *system_modem_api_get_fast_bssid() {return 0;}
static inline bool system_modem_api_set_fast_bssid(uint8_t *bssid) {return true;}
static inline bool system_modem_api_get_fast_scan_fail() {return true;}
static inline void system_modem_api_set_fast_scan_fail(bool fail) {return;}
static inline bool system_modem_api_set_fast_scan_param(char * ssid, char* bssid, uint16_t freq, uint8_t security) {return true;}
static inline uint8_t system_modem_api_get_fast_scan_cnt() {return 0;}
static inline void system_modem_api_set_fast_scan_cnt(uint8_t count) {return;}
#endif

#if defined (INCLUDE_STANDALONE)
int system_modem_api_sta_get_ap_info(uint8_t vif_id, void *info, uint16_t len);
uint16_t system_modem_api_ap_get_num_sta(uint8_t vif_id);
int system_modem_api_ap_get_sta_list(uint8_t vif_id, void *info, uint16_t len);
int system_modem_api_ap_get_sta_by_addr(uint8_t vif_id, uint8_t *addr, void *info, uint16_t len);
void system_modem_api_sw_reset(void);
void system_modem_api_set_rf_power(bool power_on);
/* Full modem/RF power-domain off/on (with modem-sleep style save/recovery).
 * All TX/RX including beacons stops while off; CPU keeps running. */
bool system_modem_api_set_modem_power(bool power_on);
bool system_modem_api_get_modem_power(void);
#endif

bool system_modem_api_powersave_set_sleep(uint8_t sleep_mode,\
		uint64_t nontim_sleep_ms,uint32_t idle_timout_ms, uint32_t tim_sleep_ms, bool sleep_alone);
bool system_modem_api_ps_resume_deep_sleep();
bool system_modem_api_ps_set_gpio_wakeup_pin(bool check_debounce, int pin_number, bool active_high);
#if defined(NRC7394)
bool system_modem_api_ps_set_gpio_wakeup_pin2(bool check_debounce, int pin_number, bool active_high);
#endif
bool system_modem_api_ps_set_wakeup_source(uint8_t wakeup_source);
bool system_modem_api_ps_get_wakeup_source(uint8_t *wakeup_source);
void system_modem_api_ps_set_gpio_direction(uint32_t bitmask);
void system_modem_api_ps_set_gpio_out(uint32_t bitmask);
void system_modem_api_ps_set_gpio_pullup(uint32_t bitmask);
void system_modem_api_ps_set_gpio_preserve(uint32_t bitmask);
bool system_modem_api_ps_wakeup_reason(uint8_t *reason);
bool system_modem_api_ps_add_schedule(uint32_t timeout, bool net_init, void*  func);
bool system_modem_api_ps_add_gpio_callback(bool net_init, void*  func);
bool system_modem_api_ps_start_schedule(void);
#if defined (INCLUDE_PS_SCHEDULE)
void system_modem_api_run_retention_schedule();
void system_modem_api_ps_check_network_init(bool* net_init, bool* ps_callback);
void system_modem_api_ps_schedule_resume_for_timeout();
#else
static inline void system_modem_api_run_retention_schedule() {return;}
static inline void system_modem_api_ps_check_network_init(bool* net_init, bool* ps_callback) {return;}
static inline void system_modem_api_ps_schedule_resume_for_timeout() {return;}
#endif
int system_modem_api_ps_event_user_get(int event);
int system_modem_api_ps_event_user_clear(int   event);

/* KR -MIC Scan */
void system_modem_api_get_mic_scan(bool *enable);
void system_modem_api_set_mic_scan(bool enable);
void system_modem_api_get_mic_scan_move(bool *enable);
void system_modem_api_set_mic_scan_move(bool enable);
void system_modem_api_clear_mic_detect_count(void);
uint32_t system_modem_api_get_mic_detect_count(void);

/* Beacon Monitor (aka CQM) */
void system_modem_api_enable_bmt(int vif_id, bool enable);
void system_modem_api_set_bmt_threshold(int vif_id, uint32_t loss_count);
uint32_t system_modem_api_get_bmt_threshold(int vif_id);

void system_modem_api_update_probe_req(int vif_id, uint8_t* ven_ie, uint16_t len);
void system_modem_api_update_probe_rsp(int vif_id, uint8_t* ven_ie, uint16_t len);
void system_modem_api_update_assoc_req(int vif_id, uint8_t* ven_ie, uint16_t len);

bool system_modem_api_set_support_ch_width(uint8_t sup_ch_width);
bool system_modem_api_save_hw_key(int vif_id, struct cipher_def *key_info);
bool system_modem_api_flush_hw_key(void);
void system_modem_api_del_hw_key(int vif_id, const uint8_t *addr, struct cipher_def *key_info);
bool system_modem_api_remove_hw_key(const uint8_t *addr, struct cipher_def *key);
bool system_modem_api_del_key(int vif_id, struct cipher_def *key_info);
bool system_modem_api_del_key_all(int vif_id);

#if defined(INCLUDE_MANUAL_CONT_TX_SUPPORT)
bool system_modem_api_test_set_cont_tx_config(uint8_t vif_id, const char* bw, uint8_t mcs,
											uint8_t txpwr, uint8_t type, uint32_t interval);
bool system_modem_api_test_set_channel_freq_bw(uint8_t vif_id, uint32_t freq_100k, const char* bw);
void system_modem_api_test_set_packet_cnt(int packet_cnt);
int system_modem_api_test_get_packet_cnt(void);
void system_modem_api_test_cont_tx_start(void);
void system_modem_api_test_cont_tx_stop(uint8_t vif_id);
int system_modem_api_test_get_rx_count(void);
void system_modem_api_test_clear_rx_count(void);
bool system_modem_api_set_cont_tx(bool enable, uint32_t freq_100k, const char* bw, uint8_t mcs,
											uint8_t txpwr, uint8_t type, uint32_t interval);
bool system_modem_api_set_sine_tx(bool enable, uint32_t freq_100k, const char* bw, uint8_t txpwr);
#endif

bool system_modem_api_get_rx_data_count(uint32_t *n_ok, uint32_t *b_ok, 
											uint32_t *n_nok, uint32_t *b_nok);
bool system_modem_api_get_tx_data_count(uint32_t *n_ok, uint32_t *b_ok, 
											uint32_t *n_rtx, uint32_t *b_rtx);
bool system_modem_api_clear_rx_count(void);
bool system_modem_api_clear_tx_count(void);

bool system_modem_api_get_preferred_country(char* cc);

bool system_modem_api_is_boot_reason_sw_reset();

void system_modem_api_set_relay_time_sync(bool enable);
bool system_modem_api_get_relay_time_sync();

void system_modem_api_set_bcmc_buffering(bool enable);
bool system_modem_api_get_bcmc_buffering();

void system_modem_api_set_null_data_mcs(int mcs);
int system_modem_api_get_null_data_mcs();
bool system_modem_api_send_null_data(bool pm, int mcs);

void system_modem_api_set_bi_offset(uint16_t offset);
uint16_t system_modem_api_get_bi_offset();

#if defined (INCLUDE_STANDALONE)
bool system_modem_api_disable_null_data_pm0(bool disable);
#endif

#if defined (INCLUDE_STANDALONE)
#if defined (INCLUDE_FAST_CONNECT)
uint32_t system_modem_api_get_fc_buffer(uint8_t **data);
uint32_t system_modem_api_get_fc_sta_buffer(uint8_t **data);
uint32_t system_modem_api_get_fc_ap_buffer(uint8_t **data);
uint32_t system_modem_api_get_fc_ip_buffer(uint8_t **data);
bool system_modem_api_set_fc(bool value);
int nrc_get_nvs_fast_connect(void);	/* weak in nrc_ps_api.c, app overrides */
bool system_modem_api_get_fc(void);
bool system_modem_api_write_fc_sta(bool remove);
void system_modem_api_rearm_fc(void);
bool system_modem_api_write_fc_ap(bool remove);
bool system_modem_api_write_fc_ip(bool remove);
bool system_modem_api_write_fc(void);
bool system_modem_api_read_fc_sta(uint8_t *data, uint32_t size);
bool system_modem_api_read_fc_ap(uint8_t *data, uint32_t size);
bool system_modem_api_read_fc_ip(uint8_t *data, uint32_t size);
bool system_modem_api_read_fc(void);
/* the firmware's own erases of one record: no-ops for the flash (true) while
 * fast connect is not in use (system_modem_api_fc_in_use()) */
bool system_modem_api_remove_fc_sta(void);
/* a STA record against an SSID, a tWIFI_SECURITY, an SAE password (NULL / < 0: not checked): true if another network */
struct retention_info;
bool system_modem_api_fc_net_other(const struct retention_info *rec, const uint8_t *ssid, int sec, const char *pw);
bool system_modem_api_remove_fc_ap(void);
bool system_modem_api_remove_fc_ip(void);
/* the explicit erase of all records (a clean, "fc clear", a disable:
 * system_modem_api_set_fc(false)): erased from the flash also while fast
 * connect is not in use (its LittleFS volume mounted for it, mount only,
 * never formatted); false: an erase failed, or the volume did not mount and
 * the records were not checked - when the STA record may be left, the
 * internal do-not-restore mark is set (NVS "fc_norestore", nvs_fc_norestore.h):
 * a caller that erases NVS after a false must keep that key */
bool system_modem_api_remove_fc(void);
/* the STA link went (WIM REMOVE): its record is erased and fast connect
 * disarmed until the next STA link is authorized, which re-arms it
 * (system_modem_api_fc_sta_link_up()) - not after a user disable */
bool system_modem_api_remove_fc_sta_link(void);
void system_modem_api_fc_sta_link_up(void);
bool system_modem_api_fc_sta_channel_live(void);	/* its first step (at the end of the .c) */
/* a STA link was authorized: fast connect armed again if the application
 * enabled it and has not disabled it since (whatever erased the record) */
void system_modem_api_rearm_fc(void);
/* no record written until the next boot (an erase still is): an application
 * that erased them and runs on keeps them erased */
void system_modem_api_seal_fc(void);
bool system_modem_api_fc_sealed(void);
/* the radio followed a channel switch announcement: the records take the
 * channel it is on now (a debounced write) */
void system_modem_api_fc_channel_switched(void);
int nrc_get_nvs_fast_connect(void);	/* weak in nrc_ps_api.c, the application overrides */
/* the internal "do not restore" mark: nrc_get/set_nvs_fc_norestore(),
 * lib/nvs_flash/include/nvs_fc_norestore.h (system_modem_api.c includes it) */
/*
 * Fast connect is off unless the user wants it: wanted = the application's
 * nrc_get_nvs_fast_connect() returns 1 (the NVS key 1, or the key absent and
 * the application's own define on; -1 / 0: off). Nothing of fast connect
 * runs for an application that never wants it: no boot read, no restore, no
 * arm before a join, no flash access (its records, its storage) - except an
 * explicit erase of the records (system_modem_api_remove_fc()).
 */
bool system_modem_api_fc_wanted(void);
/* the boot (POR / SW reset / WDT): wanted now - the records may be read; not
 * wanted - the retention's fast connect state is cleared, nothing is read */
bool system_modem_api_fc_boot_wanted(void);
void system_modem_api_fc_boot_unwanted(void);
/* fast connect was wanted or armed this boot (or is armed now, a deep-sleep
 * wake): its records and their storage may be touched (otherwise only by an
 * explicit erase, system_modem_api_remove_fc()) */
bool system_modem_api_fc_in_use(void);
/* A power-on or software reset that cleared the retention and then restored
 * a fast connect record (nrc_ps_init()): a cold boot for the application,
 * also when the restore turned the boot into a PMC one
 * (system_modem_api_ps_wakeup_reason()) */
bool system_modem_api_fc_cold_boot(void);
void system_modem_api_fc_set_cold_boot(void);
/* fast connect can be on: LittleFS in the image and a USER_DATA region of
 * 64 KB or more in the flash map (its records live in LittleFS there) */
bool system_modem_api_fc_supported(void);
/* fast connect in use: the USER_DATA region is LittleFS's until the next boot */
bool system_modem_api_fc_owns_user_data(void);
void system_modem_api_set_recovered_by_fc(int8_t vif_id, bool value);
bool system_modem_api_get_recovered_by_fc(int8_t vif_id);
/* the vif's STA link is gone (WIM REMOVE): a restored one is "lost" since */
void system_modem_api_fc_link_removed(int8_t vif_id);
/* this boot restored the vif and the restored link has gone since; bssid
 * (may be NULL) gets the BSSID it was restored to */
bool system_modem_api_get_fc_link_lost(int8_t vif_id, uint8_t *bssid);
/* the S1G frequency and bandwidth (MHz) of the link this boot restored,
 * up or lost since */
bool system_modem_api_get_fc_channel(int8_t vif_id, uint16_t *s1g_freq, uint8_t *bw);
/*
 * Debounced record writes: an edit (re)starts a FC_WRITE_DEBOUNCE_MS one-shot
 * timer, so a burst of edits costs one flash write. A departure is the one
 * edit system_modem_api_hold_fc_ap() holds back (an idle expiry burst: one
 * write FC_AP_DEPART_HOLD_MS after the last, at most FC_AP_HOLD_MAX_MS after
 * the first). Before the scheduler runs, a deferred write is made at once.
 * flush: a pending write goes out now (an intentional reset).
 */
bool system_modem_api_write_fc_ap_deferred(void);
bool system_modem_api_write_fc_ap_departure(void);
void system_modem_api_hold_fc_ap(uint32_t ms);
bool system_modem_api_flush_fc_ap(void);
bool system_modem_api_write_fc_sta_deferred(void);
bool system_modem_api_flush_fc_sta(void);
/* the records' debounced writes wait (a root's own firmware update owns the
 * flash; at most an hour); resume: what waits is written at once */
void system_modem_api_fc_write_suspend(void);
bool system_modem_api_fc_write_resume(void);
/* the boot restored the STA record (TSCs FC_PN_MARGIN ahead): saved as the
 * new base at once */
bool system_modem_api_fc_sta_restored(void);
/* a CCMP frame of the STA link was numbered: the STA record's TX PN
 * checkpoint (system_recovery.h FC_PN_MARGIN) */
void system_modem_api_fc_sta_pn_tx(void);
/* a deep sleep is requested: a STA record write still owed is made now */
void system_modem_api_fc_sleep_flush(void);
/* a deep-sleep wake (before the scheduler): a write a sleep cut is made */
void system_modem_api_fc_wake_flush(void);
/* the retention's DNS servers changed: the STA record takes them */
void system_modem_api_fc_sta_dns_set(void);
/* the restore probe (driver_nrc_fc_xip.c) whose answer the first sleep
 * after a power-on restore waits for is due in ms (plus the answer's time:
 * system_modem_api_fc_sleep_hold()); arm: at the restore, else only later */
void system_modem_api_fc_probe_due(int8_t vif_id, uint32_t ms, bool arm);
/* a sleep that keeps the link is asked for: false - do not sleep (the
 * restored link went during the hold, or the task may not wait) */
bool system_modem_api_fc_sleep_hold(void);
/* system_modem_api.c internal (defined at the end of the file) */
void fc_sta_mark_dirty(void);
bool fc_sta_write_lfs(bool remove);
bool fc_sta_write_wanted(void);
bool fc_ip_write_lfs(bool remove);
#if defined(INCLUDE_FC_AP_HEAP_RECORD)
/* INCLUDE_FC_AP_HEAP_RECORD: the SoftAP record is on the heap, made at the SoftAP start */
void system_modem_api_fc_ap_arm(void);
#endif
#else
static inline uint32_t system_modem_api_get_fc_buffer(uint8_t **data) {return 0;}
static inline uint32_t system_modem_api_get_fc_sta_buffer(uint8_t **data) {return 0;}
static inline uint32_t system_modem_api_get_fc_ap_buffer(uint8_t **data) {return 0;}
static inline uint32_t system_modem_api_get_fc_ip_buffer(uint8_t **data) {return 0;}
static inline bool system_modem_api_set_fc(bool value) {return false;}
static inline bool system_modem_api_get_fc(void) {return false;}
static inline bool system_modem_api_write_fc_sta(bool remove) {return false;}
static inline bool system_modem_api_write_fc_ap(bool remove) {return false;}
static inline bool system_modem_api_write_fc_ip(bool remove) {return false;}
static inline bool system_modem_api_write_fc(void) {return false;}
static inline bool system_modem_api_read_fc_sta(uint8_t *data, uint32_t size) {return false;}
static inline bool system_modem_api_read_fc_ap(uint8_t *data, uint32_t size) {return false;}
static inline bool system_modem_api_read_fc_ip(uint8_t *data, uint32_t size) {return false;}
static inline bool system_modem_api_read_fc(void) {return false;}
static inline bool system_modem_api_remove_fc_sta(void) {return false;}
struct retention_info;
static inline bool system_modem_api_fc_net_other(const struct retention_info *rec, const uint8_t *ssid, int sec, const char *pw) {return false;}
static inline bool system_modem_api_remove_fc_ap(void) {return false;}
static inline bool system_modem_api_remove_fc_ip(void) {return false;}
static inline bool system_modem_api_remove_fc(void) {return false;}
static inline bool system_modem_api_remove_fc_sta_link(void) {return false;}
static inline void system_modem_api_fc_sta_link_up(void) {return;}
static inline void system_modem_api_rearm_fc(void) {return;}
static inline void system_modem_api_seal_fc(void) {return;}
static inline bool system_modem_api_fc_sealed(void) {return false;}
static inline void system_modem_api_fc_channel_switched(void) {return;}
static inline bool system_modem_api_fc_wanted(void) {return false;}
static inline bool system_modem_api_fc_in_use(void) {return false;}
static inline bool system_modem_api_fc_cold_boot(void) {return false;}
static inline bool system_modem_api_fc_supported(void) {return false;}
static inline bool system_modem_api_fc_owns_user_data(void) {return false;}
static inline void system_modem_api_set_recovered_by_fc(int8_t vif_id, bool value) {return;}
static inline bool system_modem_api_get_recovered_by_fc(int8_t vif_id) {return false;}
static inline void system_modem_api_fc_link_removed(int8_t vif_id) {return;}
static inline bool system_modem_api_get_fc_link_lost(int8_t vif_id, uint8_t *bssid) {return false;}
static inline bool system_modem_api_get_fc_channel(int8_t vif_id, uint16_t *s1g_freq, uint8_t *bw) {return false;}
static inline bool system_modem_api_write_fc_ap_deferred(void) {return false;}
static inline bool system_modem_api_write_fc_ap_departure(void) {return false;}
static inline void system_modem_api_hold_fc_ap(uint32_t ms) {return;}
static inline bool system_modem_api_flush_fc_ap(void) {return true;}
static inline bool system_modem_api_write_fc_sta_deferred(void) {return false;}
static inline bool system_modem_api_flush_fc_sta(void) {return true;}
static inline void system_modem_api_fc_write_suspend(void) {return;}
static inline bool system_modem_api_fc_write_resume(void) {return true;}
static inline bool system_modem_api_fc_sta_restored(void) {return true;}
static inline void system_modem_api_fc_sta_pn_tx(void) {return;}
static inline void system_modem_api_fc_sleep_flush(void) {return;}
static inline void system_modem_api_fc_wake_flush(void) {return;}
static inline void system_modem_api_fc_sta_dns_set(void) {return;}
#endif //INCLUDE_FAST_CONNECT
/*
 * nrc_wifi_recovery() (api_wifi.c): a fast connect power-on restore with DHCP
 * renews the lease at once (cond: the condition without fast connect, which
 * builds without it keep as it is). These name lwIP's struct dhcp and the
 * API layer's WIFI_DYNAMIC_IP / ctrl_iface_recovery_t: they are expanded
 * only in api_wifi.c, which has both; kept here with the other fast connect
 * hooks so that api_wifi.c changes no line.
 *
 * FC_RESTORE_DHCP_TIMERS: the stored lease's timers as lwIP has them at its
 * T1 (the restore counts the lease from T1: the time the device was off is
 * not known): rebind T2 - T1 and expiry T0 - T1 minutes from now, the
 * renew due now. FC_RESTORE_DHCP_RETRY, after that renew: if no ACK has
 * come by lwIP's next coarse tick (60 s period), dhcp_t1_timeout() renews
 * again and then retries at half the time left to T2, as for any renew;
 * the ACK (dhcp_bind()) sets every timer anew. Without them a lost REQUEST
 * or ACK was never sent again (this lwIP retries RENEWING only from T1's
 * timer) and the stored T2 could come after the lease's end.
 * Empty without fast connect.
 */
#if defined(INCLUDE_FAST_CONNECT)
#define FC_RESTORE_DHCP_RENEW(cond, vif_id, rconf)	((cond) || \
	(system_modem_api_get_recovered_by_fc(vif_id) && (rconf)->ip_mode == WIFI_DYNAMIC_IP))
#define FC_RESTORE_DHCP_TIMERS(dhcp, vif_id, rconf) { \
	if (system_modem_api_get_recovered_by_fc(vif_id) && (rconf)->ip_mode == WIFI_DYNAMIC_IP) { \
		(dhcp)->lease_used = (dhcp)->t1_timeout; \
		(dhcp)->t2_rebind_time = (dhcp)->t2_timeout > (dhcp)->t1_timeout ? \
			(u16_t)((dhcp)->t2_timeout - (dhcp)->t1_timeout) : 0; \
	} }
#define FC_RESTORE_DHCP_RETRY(dhcp, vif_id, rconf) { \
	if (system_modem_api_get_recovered_by_fc(vif_id) && (rconf)->ip_mode == WIFI_DYNAMIC_IP && \
	    (dhcp)->state == DHCP_STATE_RENEWING && !(dhcp)->t1_renew_time) \
		(dhcp)->t1_renew_time = 1; }
#else
#define FC_RESTORE_DHCP_RENEW(cond, vif_id, rconf)	(cond)
#define FC_RESTORE_DHCP_TIMERS(dhcp, vif_id, rconf)
#define FC_RESTORE_DHCP_RETRY(dhcp, vif_id, rconf)
#endif
/* system_modem_api_powersave_set_sleep(): a sleep that keeps the link waits
 * after a fast connect power-on restore (system_modem_api_fc_sleep_hold());
 * gated as that function (this block is inside INCLUDE_STANDALONE as well) */
#if defined(INCLUDE_STANDALONE) && defined(INCLUDE_FAST_CONNECT)
#define FC_SLEEP_HOLD(sleep_alone)	{ \
	if (!(sleep_alone) && !system_modem_api_fc_sleep_hold()) \
		return false; }
#else
#define FC_SLEEP_HOLD(sleep_alone)
#endif
/* bytes kept from the UTC vendor IE, from its OUI on (nrc_get_utc_time()) */
#define SYSTEM_UTC_TIME_LEN	24
void system_modem_api_set_utc_time(uint8_t* utc);
bool system_modem_api_get_utc_time(uint8_t* utc);
int system_modem_api_set_static_ip(int vif_id);
void system_modem_api_set_jtag(bool enable);
bool system_modem_api_set_scan_period(int vif_id, uint32_t time);
/* per-channel scan dwell, ms: set returns the previous one (0: nothing set) */
uint32_t system_modem_api_set_scan_dwell(uint32_t dwell_ms);
uint32_t system_modem_api_get_scan_dwell(void);
bool system_modem_api_get_optimal_channel(int pref_bw, int dwell_time, opt_ch_results *out, int *out_cap,
								uint16_t *freq_list, size_t freq_num);
bool system_modem_api_start_chmgr(uint8_t profile, const char *cc, int pref_bw,
								int dwell_ms, uint16_t *picked_ch, uint8_t *picked_bw);
#endif//INCLUDE_STANDALONE
bool system_modem_api_set_frag_threshold(int vif_id, int32_t threshold);

#if defined(INCLUDE_AUTH_CONTROL)
void system_modem_api_set_enable_auth_control(int vif_id, bool enable);
bool system_modem_api_get_enable_auth_control(int vif_id);
bool system_modem_api_set_auth_control_param(uint8_t slot, uint8_t ti_min, uint8_t ti_max, uint8_t ti_curr);
bool system_modem_api_get_auth_control_param(auth_ctrl_t  *auth_ctrl);
/* what the SoftAP advertises, its setting (the getter's) kept: the auth
 * control adaptation (api_softap_dac.c) */
bool system_modem_api_set_softap_auth_control_ti(int vif_id, uint8_t ti_min, uint8_t ti_max);
void system_modem_api_get_softap_auth_control_ti(uint8_t *ti_min, uint8_t *ti_max);
bool system_modem_api_get_distributed_auth_control(int vif_id);
bool system_modem_api_set_auth_control_scale(uint8_t scale);
bool system_modem_api_get_auth_control_scale(uint8_t *scale);
bool system_modem_api_reset_auth_current_ti(void);
bool system_modem_api_set_auth_current_ti(void);
/* the next backoff (a failed authentication's, set_auth_current_ti()) is
 * skipped: the join was ended locally (its own timeout, a disconnect) - the
 * AP never refused it. false: a new join, the backoff as before */
void system_modem_api_auth_control_no_backoff(bool on);
/* vif's Authentication frames go without the auth control delay while on
 * (one join: nrc_wifi_connect_ex(), NRC_WIFI_CONNECT_F_NO_AUTH_CONTROL) */
void system_modem_api_auth_control_skip_delay(int vif_id, bool on);
bool system_modem_api_auth_control_delay_on(int vif_id);
bool system_modem_api_get_auth_current_ti(uint8_t *ti);
bool system_modem_api_get_auth_control_bo_cnt(uint8_t *cnt);
bool system_modem_api_set_auth_control_bo_cnt(uint8_t cnt);
bool system_modem_api_set_auth_control_ps(uint32_t threshold_ms);
uint32_t system_modem_api_get_auth_control_ps(void);
bool system_modem_api_set_auth_control(int vif_id, uint8_t *bssid);
bool system_modem_api_set_auth_control_start_auth_rtc(uint64_t time);
bool system_modem_api_get_auth_control_start_auth_rtc(uint64_t *time);
bool system_modem_api_set_auth_control_retry_cnt(uint8_t count);
bool system_modem_api_get_auth_control_retry_cnt(uint8_t *count);
bool system_modem_api_set_auth_control_msg_cnt(uint32_t count);
bool system_modem_api_get_auth_control_msg_cnt(uint32_t *count);
uint32_t system_modem_api_get_auth_delay(int vif_id);
#if defined(INCLUDE_AUTH_CONTROL_PS) && defined(INCLUDE_AUTH_CONTROL_DEFER)
/* the delay as the supplicant's timer (sme.c sme_nrc_auth_defer()), a
 * relay's STA too; off by default: the LMAC's, as v1.3 */
void system_modem_api_set_auth_control_defer(bool on);
/* read inline: nrc_scan_done() runs from RAM (no veneer to a flash getter) */
extern bool system_modem_api_auth_defer;
static inline bool system_modem_api_auth_control_defer_on(void)
{
	return system_modem_api_auth_defer;
}
#endif
void system_modem_api_get_auth_control_last_delay(uint32_t *start_ms, uint32_t *delay_ms);
/* a delay waited elsewhere (the supplicant's eloop timer), as the last one */
void system_modem_api_set_auth_control_last_delay(uint32_t start_ms, uint32_t delay_ms);
bool system_modem_api_set_auth_control_precomputed_delay(uint32_t delay_ms);
uint32_t system_modem_api_get_auth_control_precomputed_delay(void);
void system_modem_api_ps_go_sleep_alone(uint8_t mode, uint64_t duration);
#else
static inline void system_modem_api_set_enable_auth_control(int vif_id, bool enable) {}
static inline bool system_modem_api_get_enable_auth_control(int vif_id) {return false;}
static inline bool system_modem_api_set_auth_control_param(uint8_t slot, uint8_t ti_min, uint8_t ti_max, uint8_t ti_curr) {return false;}
static inline bool system_modem_api_get_auth_control_param(auth_ctrl_t  *auth_ctrl)      {return false;}
static inline bool system_modem_api_set_softap_auth_control_ti(int vif_id, uint8_t ti_min, uint8_t ti_max) {return false;}
static inline void system_modem_api_get_softap_auth_control_ti(uint8_t *ti_min, uint8_t *ti_max)
{ *ti_min = 0; *ti_max = 0; }
static inline bool system_modem_api_get_distributed_auth_control(int vif_id) {return false;}
static inline bool system_modem_api_set_auth_control_scale(uint8_t scale) {return false;}
static inline bool system_modem_api_get_auth_control_scale(uint8_t *scale) {return false;}
static inline bool system_modem_api_reset_auth_current_ti() {return false;}
static inline bool system_modem_api_set_auth_current_ti() {return false;}
static inline void system_modem_api_auth_control_no_backoff(bool on) {(void)on;}
static inline void system_modem_api_auth_control_skip_delay(int vif_id, bool on) {(void)vif_id; (void)on;}
static inline bool system_modem_api_get_auth_current_ti(uint8_t *ti) {return false;}
static inline bool system_modem_api_set_auth_control(int vif_id, uint8_t *bssid) {return false;}
static inline bool system_modem_api_set_auth_control_retry_cnt(uint8_t count) {return false;}
static inline bool system_modem_api_get_auth_control_retry_cnt(uint8_t *count) {return false;}
static inline bool system_modem_api_set_auth_control_msg_cnt(uint32_t count) {return false;}
static inline bool system_modem_api_get_auth_control_msg_cnt(uint32_t *count) {return false;}
static inline bool system_modem_api_set_auth_control_bo_cnt(uint8_t cnt) {return false;}
static inline void system_modem_api_get_auth_control_last_delay(uint32_t *start_ms, uint32_t *delay_ms)
{ *start_ms = 0; *delay_ms = 0; }
#endif /* INCLUDE_AUTH_CONTROL */

/* Retry block limit (black list management) */
#if defined(INCLUDE_MANAGE_BLACKLIST)
bool system_modem_api_set_retry_block_limit(int vif_id, uint8_t limit);
bool system_modem_api_get_retry_block_limit(int vif_id, uint8_t *limit);
#else
static inline bool system_modem_api_set_retry_block_limit(int vif_id, uint8_t limit) {return false;}
static inline bool system_modem_api_get_retry_block_limit(int vif_id, uint8_t *limit) {return false;}
#endif /* INCLUDE_MANAGE_BLACKLIST */

#if defined(INCLUDE_STANDALONE)
void system_modem_api_ap_set_ssid_match_probing(bool enable);
bool system_modem_api_ap_get_ssid_match_probing(void);
void system_modem_api_ap_set_loc_1m_prim_ch(uint8_t loc);
uint8_t system_modem_api_ap_get_loc_1m_prim_ch();
void system_modem_api_set_bw_4m_2m_prim_loc(int8_t loc);
int8_t system_modem_api_get_bw_4m_2m_prim_loc(void);
#endif

#if !defined(NRC7292)
void system_modem_api_set_dns(uint32_t addr1, uint32_t addr2);
#endif

bool system_modem_api_get_tpc(int vif_id);
bool system_modem_api_set_tpc(int vif_id, bool value);
bool system_modem_api_set_tpc_min_pwr(int vif_id, int min);

/*
 * The WDT alive monitor's report where the build leaves it to run time
 * (system_common.h WDT_MON_STACK_DUMP 2, the 65-station base): the stack
 * history (default, v1.3's) or, after system_wdt_mon_one_line(true), one line.
 * The WSIO tree service asks for the line when it starts. A build with the
 * report fixed (0: the 210-station base; 1) has nothing to switch.
 */
#if defined(WDT_MON_STACK_DUMP) && (WDT_MON_STACK_DUMP == 2)
void system_wdt_mon_one_line(bool on);
#else
#define system_wdt_mon_one_line(on)	do { (void)(on); } while (0)
#endif

#endif //__SYSTEM_MODEM_API_H__
