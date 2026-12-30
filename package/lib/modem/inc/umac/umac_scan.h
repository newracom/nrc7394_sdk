#ifndef UMAC_SCAN_H
#define UMAC_SCAN_H

#include "nrc-wim-types.h"

#define UMAC_SCAN_CONFIG_MAX_PROBEREQ_LEN    512
#define UMAC_SCAN_CONFIG_INTERVAL           (100) // 100 ms

typedef struct _scan_ssid {
	uint8_t ssid[IEEE80211_MAX_SSID_LEN];
	uint8_t ssid_len;
} scan_ssid_t;

typedef struct _scan_info {
	uint8_t			vif_id;
	struct _SYS_BUF*	probereq;
	uint16_t		probereq_len;
	void			(*scan_done_cb)(int,bool);
	uint8_t			n_bssids;

	uint8_t			n_channels;
	int8_t			curr_channel_index;
	uint16_t		scan_channel[WIM_MAX_SCAN_CHANNEL];

	uint8_t			n_ssids;
	int8_t			curr_ssid_index;
	scan_ssid_t		scan_ssid[WIM_MAX_SCAN_SSID];

	uint8_t			bssid[6];
	uint16_t		return_channel;
	uint8_t			*pos_dsparam_ie;
	uint32_t		flags;
	uint8_t			*ies;
	uint8_t			ies_len;
	bool			bg_scan;
} scan_info;

void	umac_scan_init( void (*cb)(int,bool) );
void	umac_scan_deinit(void);
bool	umac_scan_set_param(int vif_id, struct wim_scan_param* param);
void	umac_scan_set_probereq_ie(uint16_t len , uint8_t* ie);
uint8_t* umac_scan_get_probereq_ie_buffer(uint16_t len);
void	umac_scan_start();
void	umac_scan_stop();
void umac_scan_report_rejected(int vif_id);
int32_t umac_scan_done(bool auth_ctrl);
void	umac_scan_set_return_channel(uint16_t channel);
void	umac_scan_set_channel(uint16_t channel);
bool	umac_scan_check_bg_supported(void);
void	umac_scan_probe();
bool	umac_scan_check_ch();
bool	umac_scan_relay_off_home(void);
bool	umac_scan_change_dwell_time(int vif_id, uint32_t time);
uint32_t umac_scan_set_dwell_time(uint32_t dwell_ms);
uint32_t umac_scan_get_dwell_time(void);
void    umac_set_scan_random_delay(bool enable);
bool    umac_get_scan_random_delay(void);

/* active-scan spread (umac_scan_spread.h) */
struct scan_spread_req;
void	umac_scan_spread_arm(const struct scan_spread_req *req);
/* While an active spread scan runs, another BSS's short beacon is dropped
 * (umac_scan.c). long_call: its one caller runs from RAM
 * (handle_sta_rx_s1gbeacon()). */
bool	umac_scan_spread_drop_short_beacon(struct _SYS_BUF *buf, int8_t vif_id)
	__attribute__((long_call));
uint16_t umac_scan_spread_get_dwell(uint8_t bw);
bool	umac_scan_spread_set_dwell(uint8_t bw, uint16_t ms);
/* long_call: its one caller runs from RAM (handle_sta_rx_s1gproberes());
 * a load + blx there instead of a linker veneer, also in RAM */
void	umac_scan_tries_presp_rx(const uint8_t *ies) __attribute__((long_call));
uint8_t	umac_scan_tries_get(void);
void	umac_scan_tries_reset(void);
/* the STA vif authorized (true) / its association lost (false): the event
 * the next spread scan's jitter belongs to, tries */
void	umac_scan_spread_link(bool up);
uint32_t umac_scan_event_jitter_max_ms(void);
/* the tries IE's OUI (3 bytes) and type, the application's; NULL: none (no
 * IE sent or read) */
void	umac_scan_set_tries_ie(const uint8_t *oui, uint8_t type);
bool	umac_scan_is_tries_ie(const uint8_t *oui_type);
/* the device's spread settings (nrc_wifi_scan_set_spread()); all 0: the
 * default, nothing kept */
struct scan_spread_cfg {
	bool		on;
	bool		no_tries_ie;	/* spread scans carry no tries IE */
	uint16_t	n;
	uint16_t	d_boot_s;
	uint16_t	d_rejoin_s;
};
bool	umac_scan_spread_set_cfg(const struct scan_spread_cfg *cfg);
void	umac_scan_spread_get_cfg(struct scan_spread_cfg *cfg);
#if defined(INCLUDE_SCAN_MODE)
void	umac_scan_change_period(uint32_t multiply);
#endif
#define UMAC_SCAN_MAC_HDR_LEN   24
#define UMAC_SCAN_EID_SSID      0

/* umac scan ssid */
void umac_scan_ssid_init (void);
void umac_scan_ssid_cur_info (uint8_t **ssid, uint8_t *ssid_len);
bool umac_scan_ssid_has_next (void);
void umac_scan_ssid_go_next (void);

#endif /* UMAC_SCAN_H */
