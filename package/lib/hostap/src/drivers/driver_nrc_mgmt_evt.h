/*
 * Copyright (c) 2026 Newracom, Inc.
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

/*
 * Management frames for the application (nrc_types.h WIFI_EVT_VENDOR_ACTION,
 * WIFI_EVT_AP_AUTH_RX; api_wifi.h nrc_wifi_set_vendor_action_rx() /
 * _set_ap_auth_events()) and a STA's channel switch its AP announced
 * (WIFI_EVT_CHANNEL_SWITCH): a Wi-Fi feature of its own, in the builds with
 * INCLUDE_WIFI_MGMT_EVT (on with CONFIG_WSIO or Smart Connection's
 * extensions, CONFIG_SMART_CONN = 2). The two frame events are off
 * until the application asks for them: the driver then hands every frame
 * on as before. The channel switch is always reported.
 */

#ifndef _DRIVER_NRC_MGMT_EVT_H_
#define _DRIVER_NRC_MGMT_EVT_H_

#include <stdint.h>
#include <stdbool.h>

/*
 * Queued to the supplicant's eloop and reported from there. An Action: true
 * when it is the registered vendor action (Public, Vendor Specific, the OUI
 * and type of nrc_mgmt_evt_set_vendor_action()) and taken - not for
 * hostapd / wpa_supplicant then; none registered: false for every frame. A
 * SoftAP's Authentication while the auth events are on: reported before
 * hostapd handles it, false (hostapd takes it as before). MAC RX task.
 */
struct nrc_wpa_if;
struct ieee80211_mgmt;
bool nrc_mgmt_evt_rx(struct nrc_wpa_if *intf, const struct ieee80211_mgmt *mgmt, uint16_t len,
		     int8_t rssi);
/* the vendor action to take (OUI 3 bytes and OUI type; NULL: none, the
 * default) */
void nrc_mgmt_evt_set_vendor_action(const uint8_t *oui, uint8_t type);
/* WIFI_EVT_AP_AUTH_RX on (off by default: no event, hostapd as before) */
void nrc_mgmt_evt_set_auth_events(bool on);
/* WIFI_EVT_CHANNEL_SWITCH: STA vif vif followed its AP's channel switch
 * announcement to freq (S1G, 100 kHz) / bw (MHz); queued like the frames'
 * (the LMAC task, system_modem_api_csa_done()). Only while on (off by
 * default: no event) */
void nrc_mgmt_evt_set_ch_switch(bool on);
void nrc_mgmt_evt_ch_switch(int vif, uint16_t freq, uint8_t bw);

#endif /* _DRIVER_NRC_MGMT_EVT_H_ */
