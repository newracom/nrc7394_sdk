/*
 * NRC: hostapd's many-station SoftAP settings at run time
 * (sdk/apps/wifi_common/softap_many_sta_profile.mk: each starts from its build
 * value and exists only with it; driver_nrc_softap.c nrc_softap_tune_*() and
 * nrc_wifi_softap_set_many_sta() reach them). Free of hostapd's struct
 * headers. Global: every SoftAP of the device.
 */
#ifndef NRC_AP_TUNE_H
#define NRC_AP_TUNE_H

#if defined(CONFIG_NRC_SAE_QUEUE_MAX) && defined(CONFIG_SAE)
/* SAE commits in hostapd's commit queue (0: hostapd's own size) */
unsigned int hostapd_nrc_sae_queue_max(void);
void hostapd_nrc_set_sae_queue_max(unsigned int n);
#endif

#if defined(CONFIG_NRC_SAE_PENDING_MAX) && defined(CONFIG_SAE)
/* open SAE sessions, and SAE commits waiting in the driver (0: no cap) */
unsigned int hostapd_nrc_sae_pending_max(void);
void hostapd_nrc_set_sae_pending_max(unsigned int n);
#endif

#ifdef CONFIG_NRC_GTK_REKEY_PACE_MS
/* ms between two stations' Group M1 of a rekey round */
unsigned int wpa_auth_nrc_gtk_rekey_pace_ms(void);
void wpa_auth_nrc_set_gtk_rekey_pace_ms(unsigned int ms);
#endif

/* the PMKSA cache's least limit: never under the open SAE sessions' cap - a
 * full cache drops its oldest entry, and with fewer entries than the joins
 * in progress that could be the PMK a join is about to use */
#if defined(CONFIG_NRC_SAE_PENDING_MAX) && CONFIG_NRC_SAE_PENDING_MAX > 0
#define NRC_PMKSA_AUTH_MIN	CONFIG_NRC_SAE_PENDING_MAX
#else
#define NRC_PMKSA_AUTH_MIN	16
#endif

#if defined(CONFIG_NRC_LEAN_AP) && defined(MAX_STA)
/* PMKSA cache entries of a SoftAP (NRC_PMKSA_AUTH_MIN..MAX_STA), and of all
 * of them now */
int pmksa_cache_auth_max_entries(void);
int pmksa_cache_auth_set_max_entries(int n);
int pmksa_cache_auth_total(void);
#endif

#endif /* NRC_AP_TUNE_H */
