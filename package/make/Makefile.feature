#// --------------------------------------------------
#// FEATURE CONFIG
#// --------------------------------------------------
ifeq ($(CONFIG_S1G_HOOK), y)
DEFINE += -DINCLUDE_S1G_HOOK -DINCLUDE_S1G_CONFIG
endif # CONFIG_S1G_HOOK

ifeq ($(CONFIG_S1G_HOOK_BYPASS), y)
DEFINE += -DINCLUDE_S1G_HOOK_BYPASS
endif # CONFIG_S1G_HOOK_BYPASS

ifeq ($(CONFIG_UMAC_PRESP), y)
DEFINE += -DINCLUDE_UMAC_PRESP
endif # CONFIG_UMAC_PRESP

# Per-STA sequence number tracking (SN_INFO in STAINFO): every build, as in
# v1.3 (the code had no switch there).
DEFINE += -DINCLUDE_SN

ifeq ($(CONFIG_MODEM_RECOVERY), y)
DEFINE += -DINCLUDE_MODEM_RECOVERY
#DEFINE += -DINCLUDE_OPTIMAL_CMD_SET
endif # CONFIG_MODEM_RECOVERY

ifeq ($(CONFIG_NEW_CHANNEL_CTX), y)
DEFINE += -DINCLUDE_NEW_CHANNEL_CTX
endif # CONFIG_NEW_CHANNEL_CTX

ifeq ($(CONFIG_APPLY_TX_GAIN_1_5_WITH_TXLO_TXIMG_CAL), y)
DEFINE	+= -DTX_GAIN_1_5_WITH_TXLO_TXIMG_CAL
endif # CONFIG_APPLY_TX_GAIN_1_5_WITH_TXLO_TXIMG_CAL

ifeq ($(CONFIG_USE_TEMP_SENSOR), y)
DEFINE	+= -DUSE_TEMP_SENSOR
endif # CONFIG_USE_TEMP_SENSOR

ifeq ($(CONFIG_USE_EEPROM), y)
DEFINE	+= -DUSE_EEPROM
endif # CONFIG_USE_EEPROM

ifeq ($(CONFIG_KR_MIC_SCAN), y)
DEFINE += -DINCLUDE_MIC_SCAN
endif # CONFIG_MIC_SCAN

ifeq ($(CONFIG_DUTYCYCLE), y)
DEFINE += -DINCLUDE_DUTYCYCLE
DEFINE += -DINCLUDE_DUTY_CYCLE_CHECK
endif # CONFIG_DUTYCYCLE

ifeq ($(CONFIG_SILEX), y)
DEFINE += -DINCLUDE_SILEX
DEFINE += -DINCLUDE_GPIO_SILEX
endif # CONFIG_SILEX

ifeq ($(CONFIG_UCODE), y)
DEFINE += -DINCLUDE_UCODE
endif # CONFIG_UCODE

#ifeq ($(CONFIG_BOOT_NONCE_IE), y)
DEFINE += -DINCLUDE_BOOT_NONCE_IE
#endif # CONFIG_BOOT_NONCE_IE

ifeq ($(CONFIG_TWT), y)
DEFINE += -DINCLUDE_TWT_SUPPORT

ifeq ($(CONFIG_TWT_NDP_PAGING), y)
DEFINE += -DINCLUDE_TWT_NDP_PAGING
endif # CONFIG_TWT_NDP_PAGING

ifeq ($(CONFIG_MODEM_PS_HALT), y)
DEFINE += -DINCLUDE_MODEM_PS_HALT
endif # CONFIG_MODEM_PS_HALT

endif # CONFIG_TWT

ifeq ($(CONFIG_RAW), y)
DEFINE += -DINCLUDE_RAW_SUPPORT
endif # CONFIG_RAW

ifeq ($(CONFIG_CONVERT_NON_QOSDATA), y)
DEFINE += -DINCLUDE_CONVERT_NON_QOSDATA
endif # CONFIG_CONVERT_NON_QOSDATA

ifeq ($(CONFIG_H2E), y)
DEFINE += -DINCLUDE_H2E_SUPPORT
endif # CONFIG_H2E

ifeq ($(CONFIG_WTS), y)
DEFINE += -DUMAC_CONFIG_WTS
endif # CONFIG_WTS

ifeq ($(CONFIG_SW_OFFLOAD_NDP_CTRL), y)
DEFINE += -DINCLUDE_SW_OFFLOAD_NDP_CTRL
endif #CONFIG_SW_OFFLOAD_NDP_CTRL

ifeq ($(CONFIG_BG_SCAN), y)
DEFINE	+= -DCONFIG_BG_SCAN
endif # CONFIG_BG_SCAN

ifeq ($(CONFIG_PS_NONPOLL), y)
DEFINE += -DINCLUDE_PS_NONPOLL
endif # CONFIG_PS_NONPOLL

ifeq ($(CONFIG_PMF_SWENC),y)
DEFINE += -DINCLUDE_PMF_SWENC
endif # CONFIG_PMF_SWENC

ifeq ($(CONFIG_RUNRAM),y)
DEFINE += -DINCLUDE_RUNRAM
endif # CONFIG_RUNRAM

ifeq ($(CONFIG_SET_WIM_BY_WQ),y)
DEFINE += -DINCLUDE_SET_WIM_BY_WQ
endif # CONFIG_SET_WIM_BY_WQ

ifeq ($(CONFIG_DL_TRANSMIT_BY_WQ),y)
DEFINE += -DINCLUDE_DL_TRANSMIT_BY_WQ
endif # CONFIG_DL_TRANSMIT_BY_WQ

ifeq ($(CONFIG_STA_SIG_INFO),y)
DEFINE += -DINCLUDE_STA_SIG_INFO
endif # CONFIG_STA_SIG_INFO

ifeq ($(CONFIG_WPS_PS_HOOK),y)
DEFINE += -DINCLUDE_WPS_PS_HOOK
endif # CONFIG_WPS_PS_HOOK

ifeq ($(CONFIG_NEW_TASK_ARCH),y)
DEFINE += -DINCLUDE_NEW_TASK_ARCH
DEFINE += -DINCLUDE_NO_USE_LMAC_SEM
ifeq ($(CONFIG_WDT),y)
DEFINE += -DINCLUDE_WDT
#DEFINE += -DINCLUDE_WDT_INT
endif # CONFIG_WDT
endif # CONFIG_NEW_TASK_ARCH

ifeq ($(CONFIG_AVOID_FRAG_ATTACK),y)
DEFINE += -DINCLUDE_AVOID_FRAG_ATTACK
#DEFINE += -DINCLUDE_AVOID_FRAG_ATTACK_TEST
endif # CONFIG_AVOID_FRAG_ATTACK

ifeq ($(CONFIG_STA_CSA_SUPPORT),y)
DEFINE += -DINCLUDE_STA_CSA_SUPPORT
# A STA not associated (a join in progress, detached with its BSSID set) that
# hears its BSS announce a channel switch does not move the radio with it, as
# an associated one does: it keeps the channel as a hint for the
# application's next scans (nrc_wifi_get_csa_hint(), umac_s1g_ie_manager.c).
# Off at run time (default; nrc_wifi_sta_set_csa_hint(), Smart Connection
# turns it on while it runs): the radio moves at the count's end, the
# application not told. Built with Smart Connection's extensions
# (CONFIG_SMART_CONN = 2), and in every build of a platform that builds the
# hooks always (nrc7394: INCLUDE_WIFI_API_EXT in DEFINE before this file,
# make/Makefile.nrc7394.standalone / .sdk.release). Its code:
# umac_s1g_csa_hint.c (make/Makefile.feature.modem, with the S1G hook).
ifeq ($(strip $(CONFIG_S1G_HOOK)),y)
ifneq ($(filter 2,$(strip $(CONFIG_SMART_CONN)))$(filter -DINCLUDE_WIFI_API_EXT,$(DEFINE)),)
DEFINE += -DINCLUDE_STA_CSA_HINT
endif
endif
endif # CONFIG_STA_CSA_SUPPORT
ifeq ($(strip $(CONFIG_SMART_CONN)),2)
ifneq ($(strip $(CONFIG_STA_CSA_SUPPORT))$(strip $(CONFIG_S1G_HOOK)),yy)
$(error CONFIG_SMART_CONN=2 (its channel switch hint) needs CONFIG_STA_CSA_SUPPORT=y and CONFIG_S1G_HOOK=y)
endif
endif

ifeq ($(CONFIG_WOWLAN_PATTERN),y)
DEFINE += -DINCLUDE_WOWLAN_PATTERN
endif # CONFIG_WOWLAN_PATTERN

ifeq ($(CONFIG_DYNAMIC_FRAG),y)
DEFINE += -DINCLUDE_DYNAMIC_FRAG
#Fragmented MPDU has no-linked buffer to save buffer
DEFINE += -DINCLUDE_DYNAMIC_FRAG_NO_LINKED
#Wait for buffer alloc with rety
#DEFINE += -DINCLUDE_DYNAMIC_FRAG_RETRY_ALLOC
endif # CONFIG_FRAGMENT_FRAME

ifeq ($(CONFIG_DEFRAG),y)
DEFINE += -DINCLUDE_DEFRAG
#DEFINE += -DINCLUDE_DEFRAG_CHECK_PN
endif # CONFIG_DEFRAG

ifeq ($(CONFIG_MULTI_STA_RC),y)
DEFINE += -DINCLUDE_MULTI_STA_RC
endif # CONFIG_MULTI_STA_RC

ifeq ($(CONFIG_SUPPORT_IBSS),y)
DEFINE += -DINCLUDE_IBSS
endif # CONFIG_SUPPORT_IBSS

ifeq ($(CONFIG_RF_KILL),y)
DEFINE += -DINCLUDE_RF_KILL
DEFINE += -DINCLUDE_RF_KILL_IDLE
endif # CONFIG_RF_KILL

ifeq ($(CONFIG_BCAST_FOTA_AP),y)
DEFINE += -DINCLUDE_BCAST_FOTA_AP_SUPPORT
endif # CONFIG_BCAST_FOTA_AP

ifeq ($(CONFIG_BCAST_FOTA_STA),y)
DEFINE += -DINCLUDE_BCAST_FOTA_STA_SUPPORT
endif # CONFIG_BCAST_FOTA_STA

ifeq ($(CONFIG_MEASURE_AIRTIME),y)
DEFINE += -DINCLUDE_MEASURE_AIRTIME
endif # CONFIG_MEASURE_AIRTIME

ifeq ($(CONFIG_MEASURE_AIRTIME_NONESL),y)
DEFINE += -DINCLUDE_MEASURE_AIRTIME_NONESL
endif # CONFIG_MEASURE_AIRTIME_NONESL

ifeq ($(CONFIG_PS_DEBUG_ALWAYSONMEM),y)
DEFINE += -DINCLUDE_PS_DEBUG_ALWAYSONMEM
endif # CONFIG_PS_DEBUG_ALWAYSONMEM

ifeq ($(CONFIG_AUTH_CONTROL),y)
DEFINE += -DINCLUDE_AUTH_CONTROL
DEFINE += -DINCLUDE_WLAN_STABLE_CONN
ifeq ($(CONFIG_AUTH_CONTROL_PS),y)
DEFINE += -DINCLUDE_AUTH_CONTROL_PS
# INCLUDE_AUTH_CONTROL_DEFER: a STA's auth control
# delay up to the PS threshold waits as the supplicant's eloop timer
# (sme.c sme_nrc_auth_defer()) instead of the LMAC holding the supplicant's
# task, so a STA next to a SoftAP (a relay) takes the delay too. Off at
# run time (default; nrc_wifi_set_auth_control_defer(), Smart Connection
# turns it on while it runs): the LMAC holds the task, a concurrent STA takes
# no delay. Built with Smart Connection's extensions (CONFIG_SMART_CONN = 2),
# and in every build of a platform that builds the hooks always (nrc7394,
# see INCLUDE_STA_CSA_HINT above).
ifneq ($(filter 2,$(CONFIG_SMART_CONN))$(filter -DINCLUDE_WIFI_API_EXT,$(DEFINE)),)
DEFINE += -DINCLUDE_AUTH_CONTROL_DEFER
endif
endif # CONFIG_AUTH_CONTROL_PS
endif # CONFIG_AUTH_CONTROL

ifeq ($(CONFIG_SCAN_MODE),y)
DEFINE += -DINCLUDE_SCAN_MODE
#DEFINE += -DINCLUDE_SCAN_MODE_PHASE2
endif # CONFIG_SCAN_MODE

ifeq ($(CONFIG_DMA_COPY),y)
DEFINE += -DINCLUDE_GDMA_COPY
endif #CONFIG_DMA_COPY

ifeq ($(CONFIG_CONVERT_BLOCK_ACK),y)
DEFINE += -DINCLUDE_CONVERT_BLOCK_ACK
endif #CONFIG_CONVERT_BLOCK_ACK

ifeq ($(CONFIG_NEW_V_SNPRINTF_SUPPORT),y)
DEFINE += -DNEW_V_SNPRINTF_SUPPORT
endif #CONFIG_NEW_V_SNPRINTF_SUPPORT

ifeq ($(CONFIG_REMOTECMD),y)
DEFINE += -DINCLUDE_VENDOR_REMOTECMD
endif # CONFIG_REMOTECMD

ifeq ($(CONFIG_SOFT_AP),y)
DEFINE += -DINCLUDE_SOFT_AP
endif # CONFIG_SOFT_AP

ifeq ($(CONFIG_SOFT_AP_PS_SUPPORT),y)
DEFINE += -DINCLUDE_SOFT_AP_PS_SUPPORT
endif # CONFIG_SOFT_AP_PS_SUPPORT

ifeq ($(CONFIG_RTC_ALWAYS_ON),y)
DEFINE += -DINCLUDE_RTC_ALWAYS_ON
endif # CONFIG_RTC_ALWAYS_ON

ifeq ($(CONFIG_NRC7392_UCODE_TEST),y)
DEFINE += -DINCLUDE_NRC7392_UCODE_TEST
endif # CONFIG_NRC7392_UCODE_TEST

# Aggregation state per STA (AMPDU_INFO in STAINFO): every build, as SN.
DEFINE += -DINCLUDE_AGG

ifeq ($(CONFIG_MANUAL_AGG_NUM),y)
DEFINE += -DINCLUDE_MANUAL_AGG_NUM
endif # CONFIG_MANUAL_AGG_NUM

ifeq ($(CONFIG_AMPDU_AUTO_TX),y)
#On SAM, automatically trigger to send ADDBA.
DEFINE += -DINCLUDE_AMPDU_AUTO_TX
endif #CONFIG_AMPDU_AUTO_TX

ifeq ($(CONFIG_AMPDU_REORDER),y)
#Copy frame located in system rx buffer to heap
#and free the system rx buffer early before data/mgmt_rx()
#This is to improve Rx Tput and AMPUDU Reordering
DEFINE += -DINCLUDE_EARLY_FREE_SYSRXBUF
DEFINE += -DINCLUDE_AMPDU_REORDER
DEFINE += -DINCLUDE_SIMPLE_REORDER_QUEUE
#DEFINE += -DINCLUDE_STATIC_REORDER_INFO
endif #CONFIG_AMPDU_REORDER

ifeq ($(CONFIG_SOFTAP_OWE),y)
DEFINE += -DINCLUDE_SOFTAP_OWE
endif

ifeq ($(CONFIG_PS_SCHEDULE),y)
DEFINE += -DINCLUDE_PS_SCHEDULE
endif # CONFIG_PS_SCHEDULE

ifeq ($(CONFIG_LEGACY_ACK),y)
DEFINE += -DINCLUDE_LEGACY_ACK
endif # CONFIG_LEGACY_ACK

ifeq ($(CONFIG_BEACON_BYPASS),y)
DEFINE += -DINCLUDE_BEACON_BYPASS
endif

ifeq ($(CONFIG_RF_BLOCKER),y)
DEFINE += -DINCLUDE_RF_BLOCKER
endif # CONFIG_RF_BLOCKER

ifeq ($(CONFIG_TSF_SYNC_VENDOR_IE),y)
DEFINE += -DINCLUDE_TSF_SYNC_VENDOR_IE
endif # CONFIG_TSF_SYNC_VENDOR_IE

ifeq ($(CONFIG_TSF_SYNC_PROBE_REQ),y)
DEFINE += -DINCLUDE_TSF_SYNC_PROBE_REQ
endif # CONFIG_TSF_SYNC_PROBE_REQ

ifeq ($(CONFIG_7393_7394_WORKAROUND),y)
DEFINE += -DINCLUDE_7393_7394_WORKAROUND
endif # CONFIG_7393_7394_WORKAROUND

ifeq ($(CONFIG_MODEM_SLEEP),y)
DEFINE += -DINCLUDE_MODEM_SLEEP
endif # CONIFG_MODEM_SLEEP

ifeq ($(CONFIG_SFLASH_DP),y)
DEFINE += -DINCLUDE_SFLASH_DP
endif # CONFIG_SFLASH_DP

ifeq ($(CONFIG_SFLASH_PAGE_PROG),y)
DEFINE += -DINCLUDE_SF_PAGE_PROG
endif # CONFIG_SFLASH_PAGE_PROG

ifeq ($(CONFIG_EXT_RAM),y)
DEFINE += -DINCLUDE_EXT_RAM
endif # CONFIG_EXT_RAM

ifeq ($(CONFIG_MATCH_OP_BW_PREQ_PRSP),y)
DEFINE += -DMATCH_OP_BW_PREQ_PRSP
endif # CONFIG_MATCH_OP_BW_PREQ_PRSP

ifeq ($(CONFIG_4M_OP_2M_PR_NO_1M),y)
DEFINE += -DINCLUDE_4M_OP_2M_PR_NO_1M
endif # CONFIG_4M_OP_2M_PR_NO_1M

ifeq ($(CONFIG_MANUAL_CONT_TX_SUPPORT),y)
DEFINE += -DINCLUDE_MANUAL_CONT_TX_SUPPORT
endif # CONFIG_MANUAL_CONT_TX_SUPPORT

ifeq ($(CONFIG_STA_SUPPORT_8M),y)
DEFINE += -DINCLUDE_STA_SUPPORT_8M
endif # CONFIG_STA_SUPPORT_8M

ifeq ($(CONFIG_RF_RECOVERY_BY_BCM),y)
DEFINE += -DINCLUDE_RF_RECOVERY_BY_BCM
endif # CONFIG_RF_RECOVERY_BY_BCM

ifeq ($(CONFIG_RTC_DYNAMIC_PS),y)
DEFINE += -DINCLUDE_RTC_DYNAMIC_PS
endif # CONFIG_RTC_DYNAMIC_PS

ifeq ($(CONFIG_RXGAIN_CONTROL),y)
DEFINE += -DINCLUDE_RXGAIN_CONTROL
endif #CONFIG_RXGAIN_CONTROL

ifeq ($(CONFIG_ADAPTIVE_GI),y)
DEFINE += -DINCLUDE_ADAPTIVE_GI
endif #CONFIG_ADAPTIVE_GI

ifeq ($(CONFIG_UCODE_TX),y)
DEFINE += -DINCLUDE_UCODE_TX
endif # CONFIG_UCODE_TX

ifeq ($(CONFIG_BCMC_RX),y)
DEFINE += -DINCLUDE_BCMC_RX
endif # CONFIG_BCMC_RX

ifeq ($(CONFIG_BCMC_RX_FILTER),y)
DEFINE += -DINCLUDE_BCMC_RX_FILTER
endif # CONFIG_BCMC_RX_FILTER

ifeq ($(CONFIG_TCP_KEEPALIVE),y)
DEFINE += -DINCLUDE_TCP_KEEPALIVE
endif # CONFIG_TCP_KEEPALIVE

ifeq ($(CONFIG_MANAGE_BLACKLIST),y)
DEFINE += -DINCLUDE_MANAGE_BLACKLIST
endif # CONFIG_MANAGE_BLACKLIST

ifeq ($(CONFIG_SUPPORT_AP_SCAN),y)
DEFINE += -DINCLUDE_SUPPORT_AP_SCAN
endif # CONFIG_SUPPORT_AP_SCAN

ifeq ($(CONFIG_RTS_TXPWR_WA),y)
DEFINE += -DINCLUDE_RTS_TXPWR_WORKAROUND
endif # CONFIG_RTS_TXPWR_WA

ifeq ($(CONFIG_FAST_CONNECT),y)
DEFINE += -DINCLUDE_FAST_CONNECT
endif # CONFIG_FAST_CONNECT

# WSIO: L2 raw frame TX/RX API (sdk/api/wsio/api_wsio.c). Works with or without lwIP.
# Default n (Makefile.nrc7394.standalone); a sample whose own sources choose
# their WSIO variant sets it (sample_wsio_tree / sample_wsio Makefile). On
# nrc7394 the WSIO SDK itself is in both base builds whatever it says
# (make/Makefile.nrc7394.base). It is the L2 transport only: how a
# SoftAP or STA behaves is set by the options below, never by this switch.
# The tree service on it (CONFIG_WSIO_TREE, INCLUDE_WSIO_TREE) and Canopy
# (CONFIG_CANOPY): sdk/api/module.mk.
ifeq ($(CONFIG_WSIO),y)
DEFINE += -DINCLUDE_WSIO
# INCLUDE_WSIO also means the WSIO SDK (sdk/api/wsio/api_wsio*.c, sdk/api/module.mk)
# is in the image: Smart Connection feeds the tree service through it
# (api_smart_conn.c "tree service port") where the tree is built.
ifeq ($(filter -DINCLUDE_WSIO_PORT,$(DEFINE)),)
DEFINE += -DINCLUDE_WSIO_PORT
endif
# INCLUDE_WSIO_PORT: the library side of WSIO - the driver / LMAC hooks
# (lib/hostap/src/drivers/driver_nrc_wsio_port.{c,h}, driver_nrc_tx.c,
# driver_nrc_rx.c, driver_nrc_xip.c, hal/lmac_queue_manager.h) and
# sdk/core/nrc_user_app.c's per-application user task stack. Defined
# with INCLUDE_WSIO here, and in every build by a platform that builds the
# hooks always (nrc7394: make/Makefile.nrc7394.standalone / .sdk.release);
# off at run time until WSIO registers (nrc_wsio_port_active()).
# INCLUDE_WSIO keeps the application / module meaning ("this image has WSIO").
endif # CONFIG_WSIO

# Wi-Fi API additions (INCLUDE_WIFI_API_EXT; not a switch of its own: on with
# CONFIG_WSIO or CONFIG_SMART_CONN = 2 here, and in every build of a platform
# that builds the hooks always - nrc7394, make/Makefile.nrc7394.standalone /
# .sdk.release, where the public headers declare them unconditionally):
# SCAN_CONFIG_EXT.bssid (a directed scan for one BSS, nrc_wifi_scan_ex2()), nrc_wifi_get_last_deauth_rx()
# / WIFI_DEAUTH_RX (the driver notes the last deauth/disassoc per vif),
# wifi_common's nrc_wifi_get_net_config(), and Smart Connection's boot listen:
# during a roam scan window (nrc_wifi_sta_set_filter_beacon_scan on) a STA
# that has never been associated forwards every Smart Connection vendor IE to
# the application, which filters by SSID itself (driver_nrc_rx.c; without it
# v1.3's SSID/security filter compares against an empty SSID and forwards
# none). Passive: nothing a SoftAP or STA does changes with them (the boot
# listen is a run-time switch, off by default: nrc_wifi_sta_set_boot_listen()).
ifneq ($(filter y,$(CONFIG_WSIO))$(filter 2,$(CONFIG_SMART_CONN)),)
ifeq ($(filter -DINCLUDE_WIFI_API_EXT,$(DEFINE)),)
DEFINE += -DINCLUDE_WIFI_API_EXT
endif
endif

# The many-station SoftAP: one switch, CONFIG_AP_MANY_STA. Default off (every
# build runs the stock hostapd and driver); an application's .config sets
# CONFIG_AP_MANY_STA = y (sample_wsio, sample_wsio_tree, the ATCMD WSIO root),
# or make CONFIG_AP_MANY_STA=y for any application. The platform makefile then
# reads sdk/apps/wifi_common/softap_many_sta_profile.mk (its settings and
# run-time defaults); the defines it derives are below (CONFIG_NRC_LEAN_AP,
# CONFIG_NRC_GTK_REKEY_PACE_MS, INCLUDE_CCMP_REPLAY_CHECK, INCLUDE_AP_MANY_STA,
# INCLUDE_FC_AP_HEAP_RECORD), and hostap without DPP / testing
# (FreeRTOS.config). The STA fixes CONFIG_NRC_PMF_FIX
# and INCLUDE_STA_REJOIN_FIX are in every nrc7394 build (below).
#
# NRC changes to third-party hostap: macro -> purpose. Every change NRC made
# to the upstream hostapd / wpa_supplicant sources (lib/hostap/src,
# lib/hostap/wpa_supplicant) is gated by one of these macros and every hunk
# carries an "NRC:" marker - the list to check at an upstream merge
# (lib/hostap/NRC_CHANGES.md has the files):
#  CONFIG_NRC_STA_DIET  every build: per-station struct diet - the struct
#                       sta_info members of what this port never builds
#                       (VLAN, RADIUS, accounting, proxy ARP, WPS, P2P,
#                       HS 2.0, WEP, RSN preauth) and the struct wpa_ptk
#                       arrays sized for the AKMs built (KEK 32 B without
#                       FILS, no KCK2/KEK2 without FT, no KDK without
#                       PASN/FILS/FT; wpa_pmk_to_ptk() refuses an AKM whose
#                       keys would not fit).
#  CONFIG_NRC_SAE_FIX   every build: SoftAP SAE fixes (ieee802_11.c) - the
#                       own commit's buffer sized to the group's prime, not
#                       SAE_COMMIT_MAX_LEN (1,793 B, a fragmented heap
#                       failed it); a new commit while Committed and a
#                       failed confirm restart SAE, so a peer that retries
#                       (with INCLUDE_SAE_COMMIT_REUSE, the same commit) is
#                       not answered from the failed exchange again.
#  CONFIG_NRC_LEAN_AP   CONFIG_AP_MANY_STA: per-station RAM diet and defaults:
#                       STA hash 64 buckets, 16 supported rates, no
#                       per-station copy of the Extended Capabilities /
#                       Supported Operating Classes IEs (only the ctrl_iface
#                       STA dump reads them), no per-channel WMM regulatory
#                       rules (driver_nrc reports none), SAE scratch data
#                       freed at association and the rest at authorization,
#                       the EAPOL-Key MIC copy freed after the handshake,
#                       PMKSA cache capped at MAX_STA (a departed station's
#                       entry goes first), station sae_groups {19}, no
#                       station-side SAE PT for an AP-mode network,
#                       "SET max_num_sta" applied to a running SoftAP, no
#                       per-station HT/VHT/HE capability copies (S1G
#                       stations carry none; the UMAC's legacy HT IE would
#                       cost 26 B + heap per station).
#  CONFIG_NRC_PMF_FIX   every nrc7394 build (a bug fix, no switch):
#                       association comeback on status 30 (wpa_supplicant
#                       2.11 behaviour): a PMF rejoin after a reboot; the
#                       driver keeps the BSSID across that reject.
#  CONFIG_NRC_SAE_RETRANS  CONFIG_SMART_CONN = 2 (Smart Connection's extensions),
#                       every nrc7394 build (make/Makefile.nrc7394.standalone
#                       / .sdk.release): a STA's SAE commit / confirm sent
#                       again while the AP's answer is out (sme.c; run time
#                       nrc_wifi_set_sae_retransmit(), off by default, on
#                       while Smart Connection runs).
#  CONFIG_NRC_GTK_REKEY_PACE_MS  CONFIG_AP_MANY_STA (GTK_REKEY_PACE_MS,
#                       default 50; 0 off): a group rekey round sends the
#                       stations' Group M1 one every that many ms
#                       (wpa_auth.c, one eloop timeout per authenticator)
#                       instead of all from one loop - ~150 at once ran a
#                       root's heap out.
# Not macros of the upstream sources: no DPP / no CONFIG_TESTING_OPTIONS
# (lib/hostap/wpa_supplicant/FreeRTOS.config, the NRC build config; with
# CONFIG_AP_MANY_STA) and the NRC driver
# (lib/hostap/src/drivers/driver_nrc*, NRC code), which keeps the platform's
# INCLUDE_* names: INCLUDE_CCMP_REPLAY_CHECK, INCLUDE_AP_MANY_STA,
# INCLUDE_FC_AP_HEAP_RECORD (CONFIG_AP_MANY_STA), INCLUDE_STA_REJOIN_FIX
# (every nrc7394 build), below.
# CONFIG_NRC_STA_DIET and CONFIG_NRC_SAE_FIX are markers of NRC changes that
# every build has, not switches.
#
# The STA bug fixes CONFIG_NRC_PMF_FIX and INCLUDE_STA_REJOIN_FIX (below) have
# no switch: make/Makefile.nrc7394.standalone and .sdk.release (the source
# tree, the libraries, the package) put them in DEFINE before this file. The
# other platforms reading this file (nrc7394 cspi / lmactest, nrc7292,
# nrc5291, nrc4791), which this tree does not build, keep the rule they had:
# with CONFIG_AP_MANY_STA or CONFIG_WSIO.
DEFINE += -DCONFIG_NRC_STA_DIET
DEFINE += -DCONFIG_NRC_SAE_FIX
ifeq ($(CONFIG_SMART_CONN),2)
ifeq ($(filter -DCONFIG_NRC_SAE_RETRANS,$(DEFINE)),)
DEFINE += -DCONFIG_NRC_SAE_RETRANS
endif
endif
ifeq ($(filter -DCONFIG_NRC_PMF_FIX,$(DEFINE)),)
ifneq ($(filter y,$(CONFIG_AP_MANY_STA) $(CONFIG_WSIO)),)
DEFINE += -DCONFIG_NRC_PMF_FIX
endif
endif
# CONFIG_AP_MANY_STA:
#  - CONFIG_NRC_LEAN_AP, CONFIG_NRC_GTK_REKEY_PACE_MS (GTK_REKEY_PACE_MS, 50
#    ms by default, 0 off) above;
#  - INCLUDE_CCMP_REPLAY_CHECK: CCMP RX replay check in the driver
#    (driver_nrc_rx.c): a protected frame whose PN was already seen for its
#    key is dropped, as is one the HW found no key for. It changes driver
#    struct layouts (driver_nrc.h), so it is set here for every source of the
#    image, never per app. Run time: "set replay_check on|off|show|clear".
#  - INCLUDE_AP_MANY_STA, driver behaviour for a SoftAP with many stations:
#  - BSS max idle expiry (driver_nrc.c softap_bss_timer_callback()): at most
#    8 expiries a 1 s tick (a whole BSS falling idle at once is spread over
#    ticks), an expired station still in the table expires again every 10 s,
#    after 3 of those the driver removes a station hostapd no longer holds;
#    the deauth frame goes out in the supplicant task with the AP-side PMKSA
#    flush (NRC_DRIVER_EVENT_IDLE_EXPIRY). Without it: the original timer.
#  - 4-address route table of 512 entries (NRC_WPA_ROUTE_MAX; 255), 16-bit
#    route/child counts.
#  - wifi_common/wifi_connect_common.c: no log line and no STA_INFO query per
#    station connect/disconnect;
#    and the many-station SoftAP's run-time settings (driver_nrc_softap.c,
#    driver_nrc.h nrc_softap_tune_*(); make/Makefile.nrc7394.standalone).
#  - INCLUDE_FC_AP_HEAP_RECORD, with the fast connect journal
#    (SOFTAP_FC_JOURNAL_BLOCKS, not 0; softap_many_sta_profile.mk; acts with
#    CONFIG_FAST_CONNECT): the SoftAP fast connect record lives on the heap,
#    allocated when a SoftAP starts or a record is found at boot, instead of
#    in the retention (RETENTION_INFO cannot hold a 200-station record; such
#    a SoftAP never deep-sleeps), and a failed record write is retried 5
#    times. Changes struct retention_info (no ap_recovery).
ifeq ($(CONFIG_AP_MANY_STA),y)
DEFINE += -DCONFIG_NRC_LEAN_AP
GTK_REKEY_PACE_MS ?= 50
ifneq ($(GTK_REKEY_PACE_MS),0)
DEFINE += -DCONFIG_NRC_GTK_REKEY_PACE_MS=$(GTK_REKEY_PACE_MS)
endif
DEFINE += -DINCLUDE_CCMP_REPLAY_CHECK
DEFINE += -DINCLUDE_AP_MANY_STA
ifneq ($(SOFTAP_FC_JOURNAL_BLOCKS),0)
DEFINE += -DINCLUDE_FC_AP_HEAP_RECORD
endif
endif
# The 65-station base with fast connect (make/Makefile.nrc7394.base
# NRC_BASE_FC_AP_HEAP_RECORD; a package application gets it from the
# library's .config): the SoftAP record on the heap too, without the journal
ifeq ($(NRC_BASE_FC_AP_HEAP_RECORD),y)
ifeq ($(filter -DINCLUDE_FC_AP_HEAP_RECORD,$(DEFINE)),)
DEFINE += -DINCLUDE_FC_AP_HEAP_RECORD
endif
endif
# INCLUDE_STA_REJOIN_FIX (every nrc7394 build, see CONFIG_NRC_PMF_FIX above),
# a STA that joins its AP again (a re-parent, a rejoin with another AID):
#  - a HW key is disabled with the AID it was set with (nrc_wpa_key.hw_aid),
#    not the link's AID now: a STA vif's deauthenticate clears the AID before
#    the supplicant takes the keys out, and a stale PTK left under the AP's
#    address breaks decryption after a rejoin with another AID.
#  - the peer AP's GTKs leave the HW by their slot when the link goes or the
#    vif is re-typed (umac_wim_manager.c sta_remove_hw_keys(), umac_info.c;
#    with INCLUDE_7393_7394_WORKAROUND), "show key_slots".
#  - a deauth for "IE in 4-way differs" drops the fast-scan entry
#    (INCLUDE_SCAN_MODE): the next join hears the AP.
ifeq ($(filter -DINCLUDE_STA_REJOIN_FIX,$(DEFINE)),)
ifneq ($(filter y,$(CONFIG_AP_MANY_STA) $(CONFIG_WSIO)),)
DEFINE += -DINCLUDE_STA_REJOIN_FIX
endif
endif

ifeq ($(CONFIG_FAST_RECOVERY),y)
DEFINE += -DINCLUDE_FAST_RECOVERY
endif # CONFIG_FAST_RECOVERY

ifeq ($(CONFIG_HW_KEY_REMOVE_WORKAROUND),y)
DEFINE += -DINCLUDE_HW_KEY_REMOVE_WORKAROUND
endif # CONFIG_HW_KEY_REMOVE_WORKAROUND

# INCLUDE_AP_4ADDR_EAPOL_KEEP, every build (a 4-address
# SoftAP, driver_nrc_rx.c nrc_wpa_to_8023()): a 3-address EAPOL frame from a
# station leaves the station's 4-address mode (use_4addr) as it is. EAPOL
# goes 3-address whatever the mode (driver_nrc_tx.c), and the Group M2 of a
# GTK rekey used to mark a 4-address station 3-address until its next data
# frame: every unicast to it meanwhile went 3-address (the station drops
# those) and one for a DA behind it went to the DA itself ("NO stainfo") -
# a node that only answers polls stayed unreachable for good (the 24 h
# rekey's zombies). A bug fix, no switch.
DEFINE += -DINCLUDE_AP_4ADDR_EAPOL_KEEP

ifeq ($(CONFIG_NRC_DRIVER_EVENT),y)
DEFINE += -DINCLUDE_NRC_DRIVER_EVENT
endif # CONFIG_NRC_DRIVER_EVENT

ifeq ($(CONFIG_SA_QUERY_UNPROT_DISCONNECT),y)
DEFINE += -DINCLUDE_SA_QUERY_UNPROT_DISCONNECT
endif # CONFIG_SA_QUERY_UNPROT_DISCONNECT

ifeq ($(CONFIG_SA_QUERY_TEST_INJECT),y)
DEFINE += -DINCLUDE_SA_QUERY_TEST_INJECT
endif # CONFIG_SA_QUERY_TEST_INJECT

ifeq ($(CONFIG_ROBUST_M4),y)
DEFINE += -DINCLUDE_ROBUST_M4
endif # CONFIG_ROBUST_M4

ifeq ($(CONFIG_TXPWR_COMPENSATE),y)
DEFINE += -DINCLUDE_COMPENSATE_TXPWR_W_TEMP
endif # CONFIG_TXPWR_COMPENSATE

ifeq ($(CONFIG_PS_SKIP_QOS_NULL_BCMC),y)
DEFINE += -DINCLUDE_PS_SKIP_QOS_NULL_BCMC
endif # CONFIG_PS_SKIP_QOS_NULL_BCMC

ifeq ($(CONFIG_CHANNEL_MANAGER),y)
DEFINE  += -DINCLUDE_CHANNEL_MANAGER
endif # CONFIG_CHANNEL_MANAGER

ifeq ($(CONFIG_MONITOR_ABNORMAL_TSF),y)
DEFINE  += -DINCLUDE_MONITOR_ABNORMAL_TSF
endif # CONFIG_MONITOR_ABNORMAL_TSF

ifeq ($(CONFIG_LO_LEAKAGE_COMP),y)
DEFINE  += -DINCLUDE_LO_LEAKAGE_COMP
endif # CONFIG_LO_LEAKAGE_COMP

ifeq ($(CONFIG_PS_POLL),y)
DEFINE += -DINCLUDE_PS_POLL
endif # CONFIG_PS_POLL

ifeq ($(CONFIG_TPC),y)
DEFINE += -DINCLUDE_TPC_BY_NORMAL_ACK
endif # CONFIG_TPC

ifeq ($(CONFIG_TPC_STATS),y)
DEFINE += -DINCLUDE_TPC_STATS
endif # CONFIG_TPC_STATS

ifeq ($(CONFIG_TPC_FEEDBACK_BY_COUNT),y)
DEFINE += -DINCLUDE_TPC_FEEDBACK_BY_COUNT
endif # CONFIG_TPC_FEEDBACK_BY_COUNT

ifeq ($(CONFIG_TPC_THROTTLE),y)
DEFINE += -DINCLUDE_TPC_THROTTLE
endif # CONFIG_TPC_THROTTLE
