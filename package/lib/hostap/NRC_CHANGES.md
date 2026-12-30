# NRC changes to hostap

Every NRC change to the upstream hostapd / wpa_supplicant sources is gated by
a `CONFIG_NRC_*` macro and every hunk carries an `NRC:` marker
(`git grep -n "NRC:" lib/hostap/src lib/hostap/wpa_supplicant`).
`make/Makefile.feature` defines the macros and has the list.

| Macro | Set by | Purpose |
|---|---|---|
| `CONFIG_NRC_STA_DIET` | every build | `struct sta_info` without the members of what the port never builds (VLAN, RADIUS, accounting, proxy ARP, WPS, P2P, HS 2.0, WEP, RSN preauth); `struct wpa_ptk` arrays sized for the AKMs built |
| `CONFIG_NRC_SAE_FIX` | every build | SoftAP SAE (`ieee802_11.c`): its commit buffer sized to the group's prime instead of `SAE_COMMIT_MAX_LEN`; a new commit while Committed restarts SAE (no reuse of our commit / PWE) and a failed confirm clears the SAE state, so a retry (with `INCLUDE_SAE_COMMIT_REUSE`, the same commit) gets a fresh exchange |
| `CONFIG_NRC_LEAN_AP` | `CONFIG_AP_MANY_STA` | per-station RAM diet and defaults of a many-station SoftAP (SAE data freed, PMKSA cache at `MAX_STA`, STA hash 64, ...), no per-station HT/VHT/HE capability copies (was `CONFIG_NRC_NO_STA_HT` too) |
| `CONFIG_NRC_PMF_FIX` | every nrc7394 build (a bug fix: `make/Makefile.nrc7394.standalone`, `.sdk.release`) | association comeback on status 30 for every PMF association |
| `CONFIG_NRC_SAE_RETRANS` | `CONFIG_SMART_CONN = 2` (Smart Connection's extensions) | a STA's SAE commit / confirm sent again while the AP's answer is out (`sme.c`; run time `nrc_wifi_set_sae_retransmit()`) |
| `CONFIG_NRC_GTK_REKEY_PACE_MS` | `CONFIG_AP_MANY_STA` (`GTK_REKEY_PACE_MS`, 50; 0 off) | GTK rekey pacing (`wpa_auth.c`, `wpa_auth_i.h`): a group rekey round marks the stations and one eloop timeout per authenticator sends their Group M1 one every that many ms, not all from one loop; a timeout not registered stalls the round (one station stepped) until the next state machine step registers it again |
| `CONFIG_NRC_SAE_ANTI_CLOGGING_THRESHOLD`, `CONFIG_NRC_SAE_QUEUE_MAX`, `CONFIG_NRC_SAE_PENDING_MAX` | `softap_many_sta_profile.mk` (`SOFTAP_SAE_*`) | SAE admission of a many-station SoftAP: the BSS default anti-clogging threshold, the commit queue's size at most, a new session's commit dropped while that many are open |

Files: `src/ap/` ctrl_iface_ap.c, drv_callbacks.c, hostapd.h, ieee802_11.[ch],
ieee802_11_ht.c, ieee802_11_shared.c, ieee802_1x.c, pmksa_cache_auth.[ch],
sta_info.[ch], tkip_countermeasures.c, wmm.c, wpa_auth.c, wpa_auth_glue.c,
wpa_auth_i.h;
`src/common/` wpa_common.[ch]; `src/drivers/driver.h`; `wpa_supplicant/`
ctrl_iface.c, sme.c, wpa_supplicant.c, wpa_supplicant_i.h.

NRC's own files in the tree are not upstream and are not listed: the driver
(`src/drivers/driver_nrc*`, platform `INCLUDE_*` names), the FreeRTOS port
(`src/utils/os_freeRTOS.c`, `wpa_supplicant/main_freeRTOS.c`) and the build
config (`wpa_supplicant/FreeRTOS.config`: no DPP / testing with
`CONFIG_AP_MANY_STA`).
