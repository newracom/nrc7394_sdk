# The many-station SoftAP (CONFIG_AP_MANY_STA, docs/wsio.md "Build knobs"):
# what a SoftAP serving up to MAX_STA stations (MAX_STA = 210 with HEAP_SIZE
# = 460000 in sample_wsio_tree's .config, 452888 in the ATCMD root's, or on
# the make command line) wants from the hostapd port, the driver and the
# per-station RAM. Nothing here is WSIO's. An application does not include
# this file: its .config sets CONFIG_AP_MANY_STA = y (sample_wsio,
# sample_wsio_tree, the ATCMD WSIO root; make/libModemManySTA.mk), or make
# CONFIG_AP_MANY_STA=y adds it to any build, and the platform makefile
# (make/Makefile.nrc7394.standalone, .sdk.release) reads it after the
# application's .config. make/Makefile.feature,
# lib/hostap/wpa_supplicant/FreeRTOS.config and the platform makefile read
# these after it. A make command line variable still wins over any of them.
#
# Derived from CONFIG_AP_MANY_STA itself (make/Makefile.feature has the
# details): the NRC hostapd changes CONFIG_NRC_LEAN_AP (per-station RAM diet
# and defaults, no per-station HT/VHT/HE capability copies) and
# CONFIG_NRC_GTK_REKEY_PACE_MS (a group rekey round sends the stations' Group
# M1 one every GTK_REKEY_PACE_MS, 50 ms, 0: all at once, instead of ~150 from
# one loop, which ran the root's heap out); the driver's CCMP RX replay check
# (INCLUDE_CCMP_REPLAY_CHECK); its many-station behaviour (INCLUDE_AP_MANY_STA:
# BSS max idle expiry in bursts with recheck and orphan removal, 512-entry
# 4-address route table, no per-station connect log, the run-time settings of
# driver_nrc_softap.c); the SoftAP fast connect record on the heap, not in the
# retention, with the journal below (INCLUDE_FC_AP_HEAP_RECORD; acts with
# CONFIG_FAST_CONNECT). Also derived from it: no DPP (Wi-Fi Easy Connect) and no hostapd/wpa_supplicant testing hooks
# (CONFIG_TESTING_OPTIONS, a HaLow certification aid; FreeRTOS.config): 80 B
# less heap per associated station (hostapd sta_info 228 -> 164 B,
# wpa_state_machine 536 -> 520 B) and ~158 KB less text. The STA fixes that
# came with it before (CONFIG_NRC_PMF_FIX, INCLUDE_STA_REJOIN_FIX) are in
# every build (make/Makefile.nrc7394.standalone).

# [APDIAG] diagnostic lines of a many-station SoftAP and the stale-pointer
# guards around them (hostapd wpa_auth / sta_info / eloop, the driver's
# PTK and BSS max idle lines, the LMAC RX drop counts and "show rxdrop"):
# INCLUDE_AP_MANY_STA_DIAG. Without it (n) the code is the vendor's. Level 2
# adds the IRQ masking probe (CONFIG_NRC_IRQOFF_PROBE, below).
CONFIG_AP_MANY_STA_DIAG ?= y
ifneq ($(filter y 2,$(CONFIG_AP_MANY_STA_DIAG)),)
DEFINE += -DINCLUDE_AP_MANY_STA_DIAG
endif

# Per-STA RAM diet: no SW (de)fragmentation, no per-STA signal history, no TX
# A-MPDU.
CONFIG_DEFRAG = n
CONFIG_DYNAMIC_FRAG = n
CONFIG_STA_SIG_INFO = n
CONFIG_AMPDU_AUTO_TX = n

# Rate control of every SoftAP the application starts (NRC_AP_RATE_CONTROL,
# make AP_RATE_CONTROL=<0|1>): off, so the UMAC allocates no PER_NODE (109 B)
# per associated station; TX uses the fixed MCS of the config. The application
# applies it to its SoftAP config (sample_wsio_tree/wsio/wifi_relay_service.c).
AP_RATE_CONTROL ?= 0
DEFINE += -DNRC_AP_RATE_CONTROL=$(AP_RATE_CONTROL)

# SAE admission of every SoftAP the application starts (fresh, restarted, or
# restored from the fast connect record: each BSS starts from these), for
# hundreds of stations that join at once (a reset or a reflash of the AP).
#  SOFTAP_SAE_ANTI_CLOGGING_THRESHOLD  SAE sessions open in parallel before
#      hostapd asks for an anti-clogging token instead of doing the commit's
#      ECC work (0 asks for a token on every commit). Empty: hostapd's
#      default (100). 200: no token round trip - with 10 the 200-node field
#      saw hundreds of STA_DISCONNECT / LEFT a session (10-15, G3b ~600 LEFT
#      at 20 min, G3c with 200: 19) for no faster joins; the open sessions'
#      cap below bounds them instead (SOFTAP_SAE_PENDING_MAX < this).
#      CONFIG_NRC_SAE_ANTI_CLOGGING_THRESHOLD, lib/hostap/src/ap/ap_config.c;
#      nrc_wifi_softap_set_sae_anti_clogging() still changes it at run time.
#  SOFTAP_SAE_QUEUE_MAX  SAE commits in hostapd's commit queue, at most (a
#      new one over it is dropped unanswered): hostapd's own size - 15/16,
#      or max_num_sta (<= MAX_STA) with INCLUDE_SAE_COMMIT_REUSE - when
#      smaller, else this. The root works the queue one commit at a time
#      (~1.3 s of ECC each, INCLUDE_ECP_FAST), so the last commit in it is
#      answered QUEUE_MAX x 1.3 s after it came in. Keep that inside the
#      station's SAE timeout (CONFIG_SME_SAE_AUTH_TIMEOUT, 8 s, or
#      nrc_wifi_set_sae_auth_timeout()): QUEUE_MAX x 1.3 s <= timeout -
#      change the two together. A commit answered after the
#      station gave up is ECC for nothing unless the station resends the
#      same one (commit reuse); when it starts a fresh SAE
#      instead, the root restarts and does the ECC again, and the delay it
#      adds pushes more stations past their timeout. On a 200-node root
#      (pending cap 24): 32 (~42 s) - 405 commits, 69 restarts, 9
#      nodes left in a PMKSA-caching retry loop, 191 online at 20 min; 8
#      (~10 s) - 305 commits, 53 restarts, 1 node, 200 online at 12.6 min.
#      6 (~7.8 s, inside the 8 s default): 20 nodes at 1 MHz - with 8 the 6th to 8th answers came 8.7 / 10.0 / 10.8 s after
#      the commits, past every station's timeout. The SoftAP's max_num_sta
#      is never below 6, so this is the queue size.
#      0: hostapd's own size. CONFIG_NRC_SAE_QUEUE_MAX.
SOFTAP_SAE_ANTI_CLOGGING_THRESHOLD ?= 200
SOFTAP_SAE_QUEUE_MAX ?= 6
ifneq ($(SOFTAP_SAE_QUEUE_MAX),0)
DEFINE += -DCONFIG_NRC_SAE_QUEUE_MAX=$(SOFTAP_SAE_QUEUE_MAX)
endif
ifneq ($(SOFTAP_SAE_ANTI_CLOGGING_THRESHOLD),)
DEFINE += -DCONFIG_NRC_SAE_ANTI_CLOGGING_THRESHOLD=$(SOFTAP_SAE_ANTI_CLOGGING_THRESHOLD)
endif

# The SoftAP's heap under a join storm (10-16: 200 restored stations, ~85
# nodes in SAE at once; the root's free heap went 47 KB -> 960 B, driver
# events failed to allocate, no SAE completed until a reset). An SAE commit
# that waits for wpa_supplicant holds ~370 B (event, frame copy, timeout)
# and nothing bounded how many waited; an open SAE session (hostapd,
# Committed or Confirmed) holds its EC context (~1 KB); every station that
# joins by SAE (not restored) keeps a PMKSA entry (124 B).
#  SOFTAP_SAE_PENDING_MAX    SAE commits waiting in the driver's event queue,
#      and open SAE sessions in hostapd, at most: a new commit over either is
#      dropped unanswered before it takes heap or ECC work (the station
#      retries after its timeout). 24: ~9 KB of queued commits, ~24 KB of
#      sessions at most - over 10 times what the root completes in a minute
#      (~1.5-1.8 joins). It is the heap guard of a join storm, not a rate
#      knob (SOFTAP_SAE_QUEUE_MAX sets the ECC backlog), so keep it near
#      twice that queue. The open sessions fragment the heap: B on the
#      200-node root (10-21/22, queue 8) - with no cap free heap fell to
#      1.8 KB and ~175 of 201 were online at 20 min; with 24 the free heap
#      held 8-21 KB but its largest block went to 384-448 B late in the
#      join, every (Re)Association Response (~1.2 KB buffer) of a PMKSA
#      caching rejoin failed and 1-26 nodes stayed in that loop (174-200
#      online at 20 min); with 16 - 201 of 201 at 12.6 min twice, 8.4-10 KB
#      at the lowest. 0: no cap. CONFIG_NRC_SAE_PENDING_MAX.
#  SOFTAP_SAE_MIN_FREE_HEAP  bytes: with less free heap than this a new SAE
#      commit is dropped (when it comes in, and when it comes out of the
#      queue): the heap goes to the joins in progress and to the stations
#      already there. 8192: a root of 204 stations all joined by SAE has
#      ~21 KB free at rest and fell to 10.8 KB while its last joins went
#      through (10-16), so 12 KB would have refused joins below a full 210;
#      8 KB is still several commits' ECC work (~1.4 KB each with the
#      queued commit). 0: no floor.
#      CONFIG_NRC_SAE_MIN_FREE_HEAP.
#      One console line per 10 s counts the drops of both.
#  SOFTAP_FC_RESTORE_REAP_S  s: a station the fast connect record restored is
#      expired (an idle expiry: deauth, removed, the record's slot freed) when
#      nothing came from it in this long after the restore - its node left
#      or rebooted into a new join, and the entry holds a station slot and
#      its heap meanwhile. Only where every live station is sure to send
#      within it: a WSIO root asks every child to answer right after a
#      restore (route refresh), a live node is heard in seconds - 240 in
#      the 210-station base (make/Makefile.nrc7394.base). 0 (off) otherwise: a power-save station may sleep
#      longer than any such bound. CONFIG_NRC_FC_RESTORE_REAP_S (driver_nrc.c;
#      needs CONFIG_AP_MANY_STA, driver_nrc.h stops the build without it).
#  SOFTAP_SAE_MIN_FREE_BLOCK  bytes: the same for the largest free piece of
#      the heap (xPortGetLargestFreeBlockSize()). 200 SAE joins left the
#      root ~16 KB free with no 4 KB in one piece (11-07): the total floor
#      passed while every wpa_cli reply buffer and (Re)Association Response
#      (~1.2 KB) failed. 1536: one such response and a commit's queue entry.
#      A heap the stations present keep in pieces would hold it shut for
#      good: with no commit waiting and none let in for 10 s, one goes in
#      under it (the refusal line counts them, "escapes"). A field value is
#      to be set from the [APDIAG] assoc lines' "block". 0: no floor.
#      CONFIG_NRC_SAE_MIN_FREE_BLOCK.
#  SOFTAP_PMKSA_MAX  PMKSA cache entries of a SoftAP (hostapd
#      pmksa_cache_auth.c, CONFIG_NRC_LEAN_AP): each SAE join keeps one (~160 B
#      with its block) for 12 h, ~30 KB for 210. A station whose entry is
#      gone rejoins by SAE instead of PMKSA caching (an INVALID_PMKID round
#      trip, then the SAE work). A full cache drops a departed station's
#      entry first, then the oldest of a station still associated - its
#      next rejoin is by SAE. Never under SOFTAP_SAE_PENDING_MAX (the build
#      stops; the run-time setting refuses it): a join in progress keeps
#      its entry. 64: ~10 KB. 0: MAX_STA, as before.
#      CONFIG_NRC_PMKSA_AUTH_MAX.
#  All of these but the build switches are also run-time settings
#  (nrc_wifi_softap_set_many_sta(), sdk/api/api_wifi.h).
SOFTAP_SAE_PENDING_MAX ?= 16
SOFTAP_SAE_MIN_FREE_HEAP ?= 8192
SOFTAP_SAE_MIN_FREE_BLOCK ?= 1536
SOFTAP_FC_RESTORE_REAP_S ?= 0
SOFTAP_PMKSA_MAX ?= 64
ifneq ($(SOFTAP_SAE_PENDING_MAX),0)
DEFINE += -DCONFIG_NRC_SAE_PENDING_MAX=$(SOFTAP_SAE_PENDING_MAX)
endif
ifneq ($(SOFTAP_SAE_MIN_FREE_HEAP),0)
DEFINE += -DCONFIG_NRC_SAE_MIN_FREE_HEAP=$(SOFTAP_SAE_MIN_FREE_HEAP)
endif
ifneq ($(SOFTAP_SAE_MIN_FREE_BLOCK),0)
DEFINE += -DCONFIG_NRC_SAE_MIN_FREE_BLOCK=$(SOFTAP_SAE_MIN_FREE_BLOCK)
endif
ifneq ($(SOFTAP_SAE_PENDING_MAX)$(SOFTAP_SAE_MIN_FREE_HEAP)$(SOFTAP_SAE_MIN_FREE_BLOCK),000)
DEFINE += -DCONFIG_NRC_SAE_ADMISSION
endif
ifneq ($(SOFTAP_PMKSA_MAX),0)
DEFINE += -DCONFIG_NRC_PMKSA_AUTH_MAX=$(SOFTAP_PMKSA_MAX)
endif
ifneq ($(SOFTAP_FC_RESTORE_REAP_S),0)
DEFINE += -DCONFIG_NRC_FC_RESTORE_REAP_S=$(SOFTAP_FC_RESTORE_REAP_S)
endif

# Distributed auth control (DAC) the SoftAP advertises by default, so a crowd
# that joins at once (a reset, a power return) spreads its first
# Authentications over time instead of racing into the SAE queue: a station
# waits a random 0..(TI x slot) after the beacon, longer after each failure.
#  SOFTAP_AUTH_CONTROL        1 on, 0 off (as before)
#  SOFTAP_AUTH_CONTROL_SLOT   slot, TU
#  SOFTAP_AUTH_CONTROL_TI_MIN / _TI_MAX   the interval, beacon intervals
#  SOFTAP_AUTH_CONTROL_SCALE  1 or 10 (BI x scale)
#  (a WSIO tree whose nodes spread their discovery - the probes are spread
#  already - can take 8 / 12: 0..33 s at BI 4000 TU, up to 49 s after
#  failures; at run time AT+WAUTHCTRL, "set auth_ctrl on ...")
# The values are the 200-node tree's (beacon interval 4000 TU: a first
# Authentication 0..102 s after the beacon, up to 135 s after failures; its
# nodes give their SAE 20 s). An application at another beacon interval sets
# its own. CONFIG_NRC_SOFTAP_AUTH_CONTROL_*: wifi_common/wifi_config.h makes
# it NRC_WIFI_AUTH_CONTROL's default (an application's wifi_user_config.h
# still wins; wifi_start_softap_with_vif() applies it), the ATCMD WSIO root
# applies it at each SoftAP start (AT+WSOFTAP, a restart, a fast connect
# restore). At run time "set auth_ctrl off" (console) turns it off until the
# next start.
SOFTAP_AUTH_CONTROL ?= 1
SOFTAP_AUTH_CONTROL_SLOT ?= 100
SOFTAP_AUTH_CONTROL_TI_MIN ?= 24
SOFTAP_AUTH_CONTROL_TI_MAX ?= 32
SOFTAP_AUTH_CONTROL_SCALE ?= 1
ifeq ($(SOFTAP_AUTH_CONTROL),1)
DEFINE += -DCONFIG_NRC_SOFTAP_AUTH_CONTROL_SLOT=$(SOFTAP_AUTH_CONTROL_SLOT)
DEFINE += -DCONFIG_NRC_SOFTAP_AUTH_CONTROL_TI_MIN=$(SOFTAP_AUTH_CONTROL_TI_MIN)
DEFINE += -DCONFIG_NRC_SOFTAP_AUTH_CONTROL_TI_MAX=$(SOFTAP_AUTH_CONTROL_TI_MAX)
DEFINE += -DCONFIG_NRC_SOFTAP_AUTH_CONTROL_SCALE=$(SOFTAP_AUTH_CONTROL_SCALE)
endif

# BSS max idle of the SoftAP the application starts by default (its own
# setting, an AT command or NVS still wins): a station not heard for
# SOFTAP_BSS_MAX_IDLE_S x SOFTAP_BSS_MAX_IDLE_RETRY is deauthenticated
# (reason 4) and leaves the fast connect record, so a dead one frees its
# station slot, its per-STA heap and its AID. A live one never expires: an
# associated STA keeps alive from the value the AP advertises. Without it a
# dead station holds them for good (hostapd's own inactivity timer is a no-op
# in this port). 0: no default, the application's (0 = never expire).
# CONFIG_NRC_SOFTAP_BSS_MAX_IDLE_S / _RETRY; the WSIO root
# (sample_wsio_tree/wsio/wsio_node.c) and the ATCMD SoftAP (AT+WBSSMAXIDLE) start
# from them.
SOFTAP_BSS_MAX_IDLE_S ?= 300
SOFTAP_BSS_MAX_IDLE_RETRY ?= 3
ifneq ($(SOFTAP_BSS_MAX_IDLE_S),0)
DEFINE += -DCONFIG_NRC_SOFTAP_BSS_MAX_IDLE_S=$(SOFTAP_BSS_MAX_IDLE_S)
DEFINE += -DCONFIG_NRC_SOFTAP_BSS_MAX_IDLE_RETRY=$(SOFTAP_BSS_MAX_IDLE_RETRY)
endif

# Fast connect record writes of the SoftAP (CONFIG_FAST_CONNECT). Each write
# of the record (~25 KB for 200 stations) erases and programs flash with the
# IRQs masked (the ROM flash routines), tens to hundreds of ms per 4 KB
# block: LMAC RX, the tick and every task stop meanwhile. A crowd joining
# edits the record every few seconds (association, PTK, departure), and each
# edit used to cost a write one second later (FC_WRITE_DEBOUNCE_MS).
#  SOFTAP_FC_WRITE_QUIET_MS  the record is written once its edits stop for
#      this long ...
#  SOFTAP_FC_WRITE_MAX_MS    ... or this long after the first edit it lacks,
#      whichever comes first. What a reset loses is at most the edits of
#      this window: a station that joined (or rejoined, new PTK) within it
#      joins again after the reset instead of being restored.
#      Empty QUIET: the 1 s debounce as before. CONFIG_NRC_FC_WRITE_QUIET_MS,
#      CONFIG_NRC_FC_WRITE_MAX_MS, system/system_recovery.h; one console
#      line ([FCW]) every 30 s (system_modem_api.c FC_STATS_PERIOD_S) counts
#      the writes, their longest and summed duration, and every LittleFS
#      erase/program with the longest one (CONFIG_NRC_FLASH_SPLIT_PROG,
#      lib/littlefs/port).
#  SOFTAP_FC_JOURNAL_BLOCKS  the SoftAP and IP records in a journal of this
#      many 4 KB blocks (LittleFS files fcj00.., system/system_fc_journal.h)
#      instead of ap.dat/ip.dat: a write programs ~128 B for each station,
#      group of PNs or IP peers, header piece that changed, not the whole
#      record (the ROM programs ~0.55 ms a byte with the IRQs masked: 14.7 s
#      for the 25 KB file), and an IP record edit is written with the SoftAP
#      record. 250 keys (210 stations) need at least 11 blocks
#      (FCJ_MIN_BLOCKS; 200 stations: 239 keys, 10 blocks); more blocks,
#      fewer copies when the log turns over (16: ~200 ms a rejoin and 0.45 s
#      the longest write with the log full, 12: ~340 ms and ~1 s). A journal
#      of another block count on flash is grown (or kept) to this one. A
#      record in ap.dat/ip.dat (an older firmware's) is read until the
#      journal has one, and removed by the first full write. 0: the files
#      as before. With the journal the write is cheap enough for QUIET 1 s /
#      MAX 5 s, what a reset loses. The journal brings what it needs: the
#      write schedule (an empty QUIET is 1000 with it), the split flash
#      program, and the record on the heap (INCLUDE_FC_AP_HEAP_RECORD, above:
#      with the journal only); it acts with CONFIG_FAST_CONNECT, whose
#      records are LittleFS's.
#      CONFIG_NRC_FC_JOURNAL_BLOCKS (system/system_recovery.h).
#      Each flash program goes out in calls of 32 B at most, its 0xff bytes
#      skipped (lib/littlefs/port, LFS_PORT_PROG_PIECE): ~18 ms of IRQ
#      masking at most, as an erase.
#  SOFTAP_FC_REPLAY_SAVE_STEP  a group rekey's end saves a station's
#      EAPOL-Key replay counter only once it is this far past the record's
#      (the restore adds FC_REPLAY_MARGIN, 64: at most 32 here). Saved at
#      every rekey, ~150 stations changed their entries at once - a journal
#      write of ~20 KB and its reclaims, the 13 s [FCW] max of the 200-node
#      root's 24 h rekey. 0: saved at every handshake, as before.
#      CONFIG_NRC_FC_REPLAY_SAVE_STEP (system/system_recovery.h).
#  CONFIG_AP_MANY_STA_DIAG=2  with the [FCW] line, one ([IRQOFF]) with the
#      longest IRQ masking of system_irq_save/restore and the code address
#      that masked (CONFIG_NRC_IRQOFF_PROBE, system/system_freertos.h). A
#      diagnosis aid: a call in every system_irq_save/restore, ~1.5 KB more
#      RAM code (INCLUDE_RUNRAM) - lower HEAP_SIZE to link it.
SOFTAP_FC_JOURNAL_BLOCKS ?= 16
ifneq ($(SOFTAP_FC_JOURNAL_BLOCKS),0)
SOFTAP_FC_WRITE_QUIET_MS ?= 1000
SOFTAP_FC_WRITE_MAX_MS ?= 5000
else
SOFTAP_FC_WRITE_QUIET_MS ?= 5000
SOFTAP_FC_WRITE_MAX_MS ?= 30000
endif
SOFTAP_FC_REPLAY_SAVE_STEP ?= 32
ifneq ($(SOFTAP_FC_REPLAY_SAVE_STEP),0)
DEFINE += -DCONFIG_NRC_FC_REPLAY_SAVE_STEP=$(SOFTAP_FC_REPLAY_SAVE_STEP)
endif
# the schedule in force: the journal's always has one
FC_WRITE_QUIET_MS := $(SOFTAP_FC_WRITE_QUIET_MS)
ifneq ($(SOFTAP_FC_JOURNAL_BLOCKS),0)
FC_WRITE_QUIET_MS := $(or $(FC_WRITE_QUIET_MS),1000)
DEFINE += -DCONFIG_NRC_FC_JOURNAL_BLOCKS=$(SOFTAP_FC_JOURNAL_BLOCKS)
endif
ifneq ($(FC_WRITE_QUIET_MS),)
DEFINE += -DCONFIG_NRC_FC_WRITE_QUIET_MS=$(FC_WRITE_QUIET_MS)
DEFINE += -DCONFIG_NRC_FC_WRITE_MAX_MS=$(SOFTAP_FC_WRITE_MAX_MS)
DEFINE += -DCONFIG_NRC_FLASH_SPLIT_PROG
endif
ifeq ($(CONFIG_AP_MANY_STA_DIAG),2)
DEFINE += -DCONFIG_NRC_IRQOFF_PROBE
endif
