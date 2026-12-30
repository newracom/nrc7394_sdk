#ifndef SYSTEM_RECOVERY_H
#define SYSTEM_RECOVERY_H

#if !defined (UCODE)
#include "umac_info.h"
#else
/* S1G Capa Info: the ucode's copy of umac/umac_info.h's S1G_CAPA, which it cannot include. It sizes
 * recovery_sta_config_t, so it sizes ap_recovery_t in struct retention_info: keep it equal to
 * umac_info.h's, member for member (tool/check_abi_define_sync.py --probe compares the two). */
typedef struct _S1G_CAPA {
	uint8_t s1g_long_support:1;
	uint8_t pv1_frame_support:1;
	uint8_t nontim_support:1;
	uint8_t twtoption_activated:1;
	uint8_t ampdu_support:1;
	uint8_t ndp_pspoll_support:1;
	uint8_t shortgi_1mhz_support:1;
	uint8_t shortgi_2mhz_support:1;
	uint8_t shortgi_4mhz_support:1;
	uint8_t s1g_1mctrlresppreamble_support:1;
	uint8_t traveling_pilot_support:1;
	uint8_t maximum_mpdu_length:1;
	uint8_t maximum_ampdu_length_exp: 2;
	uint8_t supported_ch_width: 2;
	uint8_t color:3;
	uint8_t minimum_mpdu_start_spacing: 3;
#if defined(INCLUDE_AUTH_CONTROL)
	uint8_t centralized_auth_control: 1;
	uint8_t distributed_auth_control: 1;
#else
	uint8_t reserved2: 2;
#endif
	uint8_t rawoperation_support:1;
	uint8_t twtgrouping_support:1;
	uint8_t reserved3: 6;
	uint8_t rx_s1gmcs_map:8;
#if defined(INCLUDE_TPC_BY_NORMAL_ACK)
	uint8_t tpc:1;
	uint8_t tpc_reserved:7;
#endif
} __attribute__((packed)) S1G_CAPA;
#endif

#define MAX_RECOVERY_STA	MAX_STA
#define PMKSA_CACHE_RECOVERY
#define GTK_REKEY_RECOVERY

/*
 * Record generations, stamped into every record written (ap_recovery_t
 * fc_gen, ret_stainfo fc_gen). A record of another generation is erased at
 * boot, never restored: the LittleFS region outlives a reflash, and a size
 * check alone does not catch a firmware that gives the same bytes another
 * meaning. Bump with such a change. 0 is every record from before the field.
 *  AP 1: TX PN of each PTK and of the GTK, GTK key index, MFP, relay, bi_offset
 *  STA 1: key TSCs restored FC_PN_MARGIN ahead, PMF of the link (ap_info.pmf)
 */
#define FC_AP_RECORD_GEN	1
#define FC_STA_RECORD_GEN	1

/*
 * TX packet number high-water mark. A restored key is the key the peer
 * still holds, so its CCMP PN must not restart below what already went out
 * with it (nonce reuse with the same TK; a receiver with a replay check -
 * INCLUDE_CCMP_REPLAY_CHECK, every WSIO build - drops the frames). A record
 * keeps each key's TX PN as last captured and the restore programs that +
 * FC_PN_MARGIN. The capture stays within FC_PN_MARGIN of the live PN; a
 * quiet link does not move its PN, so its mark stays ahead without a write.
 *  - STA record: the retention keeps the sum of the key TSCs it last
 *    captured (fc_pn_sum). Once the live TSCs' sum is FC_PN_CHECKPOINT past
 *    it (each CCMP frame moves a TSC: the supplicant's, the LMAC's and the
 *    ucode's), the record is written again: a debounce period later, or
 *    at the next deep-sleep request if the station sleeps first
 *    (fc_sta_owed, system_modem_api_fc_sleep_flush()), or at the next wake
 *    if a sleep cut it (system_modem_api_fc_wake_flush()). Both survive a
 *    deep-sleep wake, so a station that sends a few frames a wake still
 *    reaches the checkpoint; a wake below it writes nothing. The test runs
 *    when the supplicant numbers a frame: with INCLUDE_DYNAMIC_FRAG the
 *    LMAC renumbers fragments from the same TSC, so on an awake station
 *    the air PN can run ahead of the supplicant's count by the extra
 *    fragments: the checkpoint comes that much late, out of the margin's
 *    other half (a link that splits every frame in two uses all of it;
 *    not handled here). Writes that keep failing back off; a record
 *    whose margin is used up is erased (system_modem_api.c
 *    FC_STA_WRITE_RETRY).
 *  - SoftAP record (a SoftAP does not deep-sleep): captured again every
 *    FC_PN_CHECKPOINT CCMP frames sent (all keys, both vifs).
 * The other FC_PN_MARGIN - FC_PN_CHECKPOINT frames cover what goes out
 * between the checkpoint and its write.
 */
#define FC_PN_MARGIN		(1ULL << 20)
#define FC_PN_CHECKPOINT	((uint32_t)(FC_PN_MARGIN / 2))
/* The SoftAP record's EAPOL-Key replay counter and GMK counter are saved at
 * a handshake's end; a handshake cut by the reset may have used a few more.
 * The restore moves both past what can have been used. */
#define FC_REPLAY_MARGIN	64
#define FC_NONCE_MARGIN		(1UL << 20)
/*
 * A group rekey handshake's end saves the station's replay counter only once
 * it is CONFIG_NRC_FC_REPLAY_SAVE_STEP past the record's
 * (softap_many_sta_profile.mk SOFTAP_FC_REPLAY_SAVE_STEP): the restore's
 * FC_REPLAY_MARGIN still covers what a record that far behind misses, plus
 * a round's retries. Without it a rekey round edits every station's entry,
 * a journal write of ~150 entries and its reclaims (13 s of flash work on
 * the 200-node root). Not defined: saved at every handshake, as before.
 */
#if defined(CONFIG_NRC_FC_REPLAY_SAVE_STEP) && \
	(CONFIG_NRC_FC_REPLAY_SAVE_STEP > FC_REPLAY_MARGIN / 2)
#error "CONFIG_NRC_FC_REPLAY_SAVE_STEP must stay within half of FC_REPLAY_MARGIN"
#endif

/*
 * A relay whose uplink record is not restorable still restores its SoftAP:
 * its stations keep their association and the relay advertises hop -1 until
 * its uplink is back (v1.3 restores such a SoftAP as well). 0 refuses it:
 * the application starts the SoftAP once the uplink is up.
 * 1 where the library has the AID-path Smart Connection, which advertises
 * that hop -1 (INCLUDE_SMART_CONN, CONFIG_SMART_CONN = 2,
 * smart_connection_advertise_orphan()); 0 in every other build. Both SDK
 * package base libraries (65- and 210-station) are built with it, so it is 1
 * there: an application on them that does not run Smart Connection gets 1 too.
 */
#if defined(INCLUDE_SMART_CONN)
#define FC_ORPHAN_AP_RESTORE	1
#else
#define FC_ORPHAN_AP_RESTORE	0
#endif

/* Departures held into one record write (an idle expiry burst): the write
 * goes out this long after the last one, at most FC_AP_HOLD_MAX_MS after
 * the first (system_modem_api_hold_fc_ap) */
#define FC_AP_DEPART_HOLD_MS	3000
#define FC_AP_HOLD_MAX_MS	60000
/* every record edit (re)starts this one-shot timer: one flash write a burst */
#define FC_WRITE_DEBOUNCE_MS	1000

/*
 * The SoftAP record of a many-station SoftAP (softap_many_sta_profile.mk,
 * SOFTAP_FC_WRITE_QUIET_MS / SOFTAP_FC_WRITE_MAX_MS): written once its edits
 * stop for CONFIG_NRC_FC_WRITE_QUIET_MS, at the latest
 * CONFIG_NRC_FC_WRITE_MAX_MS after the first edit it does not have yet.
 * Each write erases and programs ~25 KB (200 stations) of flash with the
 * IRQs masked (ROM nrc_sf_erase/nrc_sf_write), so a join burst, whose
 * associations, keys and departures are seconds apart, no longer writes
 * after each of them. Without the profile: FC_WRITE_DEBOUNCE_MS as before.
 */
#if defined(CONFIG_NRC_FC_WRITE_QUIET_MS)
uint32_t system_modem_api_fc_ap_edit_ticks(void);
bool system_modem_api_fc_ap_write_timed(void);
#define FC_AP_EDIT_TICKS()	system_modem_api_fc_ap_edit_ticks()
#define FC_AP_WRITE()		system_modem_api_fc_ap_write_timed()
#else
#define FC_AP_EDIT_TICKS()	pdMS_TO_TICKS(FC_WRITE_DEBOUNCE_MS)
#define FC_AP_WRITE()		system_modem_api_write_fc_ap(false)
#endif

/*
 * The SoftAP and IP records of a many-station SoftAP in the fast connect
 * journal (softap_many_sta_profile.mk SOFTAP_FC_JOURNAL_BLOCKS,
 * system/system_fc_journal.h) instead of ap.dat/ip.dat: a write programs
 * the pieces that changed (a station, a group of PNs, of IP peers, the
 * header), ~128 B each, not the 25 KB file. An IP record edit is written
 * with the SoftAP record (FC_AP_EDIT_TICKS). A record in ap.dat/ip.dat (an
 * older firmware's) is still read until the journal has one. Without the
 * profile: the LittleFS files as before. The profile defines
 * CONFIG_NRC_FC_JOURNAL_BLOCKS with what the journal needs: the write
 * schedule (CONFIG_NRC_FC_WRITE_QUIET_MS), the split flash program and the
 * record on the heap (INCLUDE_FC_AP_HEAP_RECORD).
 */
#if defined(CONFIG_NRC_FC_JOURNAL_BLOCKS)
bool system_modem_api_fcj_write_ap(bool remove);
bool system_modem_api_fcj_write_ip(bool remove);
bool system_modem_api_fcj_read(const char *file, uint32_t file_size, int role,
			       uint8_t *data, uint32_t size);
void system_modem_api_fcj_give_up(void *lfs);
#define FC_AP_REC_WRITE(remove)		system_modem_api_fcj_write_ap(remove)
#define FC_IP_REC_WRITE(remove)		system_modem_api_fcj_write_ip(remove)
#define FC_REC_READ(f, fs, r, d, s)	system_modem_api_fcj_read(f, fs, r, d, s)
#define FC_AP_GIVE_UP(lfs)		system_modem_api_fcj_give_up(lfs)
#else
#define FC_AP_REC_WRITE(remove)		system_modem_api_write_fc_common_lfs(FC_ROLE_AP, remove)
#define FC_IP_REC_WRITE(remove)		system_modem_api_write_fc_common_lfs(FC_ROLE_IP, remove)
#define FC_REC_READ(f, fs, r, d, s)	system_modem_api_read_fc_common_lfs(f, fs, r, d, s)
#define FC_AP_GIVE_UP(lfs)		fc_remove_file_tx(lfs, FC_AP_FILE)
#endif
#if defined(CONFIG_NRC_FC_JOURNAL_BLOCKS) && defined(INCLUDE_FAST_CONNECT) && \
	!(defined(CONFIG_NRC_FC_WRITE_QUIET_MS) && defined(CONFIG_NRC_FLASH_SPLIT_PROG) && \
	  defined(INCLUDE_FC_AP_HEAP_RECORD) && defined(SUPPORT_LFS))
/* asked for (softap_many_sta_profile.mk) but a piece the journal needs is
 * missing: stop here, not at the link or at run time */
#error "CONFIG_NRC_FC_JOURNAL_BLOCKS needs CONFIG_NRC_FC_WRITE_QUIET_MS, CONFIG_NRC_FLASH_SPLIT_PROG, INCLUDE_FC_AP_HEAP_RECORD and SUPPORT_LFS"
#endif

typedef struct
{
	char country[3];
	char password[64];
	uint8_t sae_pwe;
	uint8_t max_num_sta;
	uint8_t ignore_broadcast_ssid;
	uint8_t dtim_period;
	uint8_t bssid[6];
	uint8_t ssid[32];
	uint8_t group_counter[32];
	uint8_t gtk[16];
	uint8_t gmk[32];
	uint16_t auth_alg;
	uint16_t nons1g_freq;
	uint16_t beacon_int;
	uint32_t key_mgmt;
	uint8_t gn;		/* key index the GTK is used with (1 or 2) */
} __attribute__((packed)) recovery_wpa_config_t;

typedef struct {
	uint8_t ndp_preq     : 1;
	uint8_t rate_control : 1;
	uint8_t auth_control : 1;
	uint8_t use_4addr    : 1;
	uint8_t short_beacon : 1;
	uint8_t reserved     : 1;
	uint8_t gi           : 2;
	uint8_t txpwr        : 6;
	uint8_t txpwr_type   : 2;
	uint8_t mcs          : 4;
	uint8_t reserved2    : 4;
	int8_t cca_threshold;
	uint8_t auth_ctrl_slot;
	uint8_t auth_ctrl_min;
	uint8_t auth_ctrl_max;
	uint8_t auth_ctrl_scale;
	uint16_t bss_max_idle_period;
	uint16_t bss_max_idle_retry;
	uint16_t lbt_cs_time;
	uint32_t lbt_pause_time;
	uint32_t lbt_resume_time;
	uint16_t duty_margin;
	uint32_t duty_window;
	uint32_t duty_max_token;
	uint16_t bi_offset;	/* relay beacon period stretch (system_modem_api_set_bi_offset):
				 * the beacon timer takes it at the SoftAP start only */
} __attribute__((packed)) recovery_mac_config_t;

typedef struct
{
	uint8_t use_4addr    : 1;	/* learned from the station's frames */
	uint8_t mfp          : 1;	/* PMF negotiated (hostapd WLAN_STA_MFP) */
	uint8_t reserved     : 6;
	uint8_t addr[6];
	uint8_t kck[16];
	uint8_t kek[16];
	uint8_t tk[16];
#ifdef PMKSA_CACHE_RECOVERY
	uint8_t pmkid[16];
	uint8_t pmk[32];
#endif /* PMKSA_CACHE_RECOVERY */
#ifdef GTK_REKEY_RECOVERY
	uint8_t replay_counter[8];
#endif /* GTK_REKEY_RECOVERY */
	uint16_t aid;
	S1G_CAPA s1g_capability;
	uint64_t tx_pn;		/* PTK TX PN as last captured (FC_PN_MARGIN) */
} __attribute__((packed)) recovery_sta_config_t;

typedef struct
{
	uint8_t valid        : 1;
	uint8_t fast_connect : 1;
	uint8_t vif_id       : 2;
	uint8_t in_recovery  : 1;
	uint8_t bridge       : 2;
	uint8_t relay        : 1;	/* saved with a STA uplink next to it */
	uint8_t fc_gen;			/* FC_AP_RECORD_GEN */
	uint16_t num_sta;
	uint64_t gtk_tx_pn;		/* GTK TX PN as last captured, outside wpa:
					 * that one is rewritten whole by each save */
	recovery_wpa_config_t wpa;
	recovery_mac_config_t mac;
	recovery_sta_config_t sta[MAX_RECOVERY_STA];	/* sta[aid - 1] */
} __attribute__((packed)) ap_recovery_t;

typedef struct {
	uint8_t net_id       : 2;
	uint8_t reserved     : 6;
	uint16_t aid;
	uint8_t mac[6];
	uint32_t ipaddr;
} __attribute__((packed)) recovery_peer_config_t;

typedef struct {
	uint8_t valid        : 1;
	uint8_t dhcps        : 1;
	uint8_t in_recovery  : 1;
	uint8_t net_id       : 2;
	uint8_t reserved     : 3;
	uint32_t ip_addr;
	uint32_t netmask;
	uint32_t gw;
	uint32_t lease_time;
	recovery_peer_config_t peer[MAX_RECOVERY_STA];
} __attribute__((packed)) ip_recovery_t;


ap_recovery_t *system_recovery_wifi_ap_get(void);
bool system_recovery_wifi_ap_is_valid(void);
void system_recovery_wifi_ap_set_valid(bool valid);
bool system_recovery_wifi_ap_get_in_recovery(void);
void system_recovery_wifi_ap_set_in_recovery(bool in_recovery);
void system_recovery_wifi_ap_init(void);
void system_recovery_wifi_ap_set_vif_id(int vif_id);
recovery_sta_config_t *system_recovery_wifi_ap_get_sta(int i);
recovery_sta_config_t *system_recovery_wifi_ap_set_replay_counter(
	const uint8_t *addr, uint8_t *replay_counter);
int system_recovery_wifi_ap_update_4addr(uint16_t aid, bool use_4addr);
recovery_sta_config_t *system_recovery_wifi_ap_alloc_sta(
	uint16_t aid, const uint8_t *addr);
int system_recovery_wifi_ap_free_sta(uint16_t aid);
int system_recovery_wifi_ap_get_num_sta(void);
recovery_wpa_config_t *system_recovery_wifi_ap_get_wpa(void);
recovery_mac_config_t *system_recovery_wifi_ap_get_mac(void);
void system_recovery_wifi_ap_set_bridge(int vif_id);
bool system_recovery_wifi_ap_get_bridge(int vif_id);
int system_recovery_wifi_ap_get_active_bridgeif(int vif_id);
void system_recovery_wifi_ap_print(ap_recovery_t *ap_recovery);

ip_recovery_t *system_recovery_wifi_ip_get(void);
bool system_recovery_wifi_ip_is_valid(void);
bool system_recovery_wifi_ip_get_in_recovery(void);
void system_recovery_wifi_ip_set_in_recovery(bool in_recovery);
void system_recovery_wifi_ip_init(void);
recovery_peer_config_t *system_recovery_wifi_ip_get_peer(int i);
recovery_peer_config_t *system_recovery_wifi_ip_alloc_peer(
	int net_id, uint8_t *mac, uint32_t ipaddr);
int system_recovery_wifi_ip_free_peer(uint32_t ipaddr);
recovery_peer_config_t *system_recovery_wifi_ip_alloc_route(int net_id, uint8_t *mac);
int system_recovery_wifi_ip_free_route(int net_id, uint8_t *mac, uint16_t aid);
void system_recovery_wifi_ip_print(ip_recovery_t *ip_recovery);

/* etharp: an ARP entry the IP record has already (same interface, MAC,
 * address and AID) - a deep-sleep wake re-adds its retained entries -
 * changes nothing and writes no record; none does while a failed write of
 * the record is owed (the next update retries it) */
#if defined(INCLUDE_FAST_CONNECT)
bool system_recovery_wifi_ip_peer_known(int net_id, const uint8_t *mac, uint32_t ipaddr);
bool system_modem_api_fc_ip_owed(void);
#define FC_IP_PEER_KNOWN(net_id, mac, ipaddr)	\
	(!system_modem_api_fc_ip_owed() && system_recovery_wifi_ip_peer_known(net_id, mac, ipaddr))
#else
#define FC_IP_PEER_KNOWN(net_id, mac, ipaddr)	false
#endif

#endif // SYSTEM_RECOVERY_H
