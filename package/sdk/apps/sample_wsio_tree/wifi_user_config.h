/* The root's SSID: every node's uplink joins it. */
#define STR_SSID "wsio_tree"
/* The SSID of a relay's SoftAP. Not defined (the default): a relay runs the
 * SSID its uplink joined - one network, Smart Connection builds a multi-hop
 * tree. Defined: a name of its own - no node picks a relay (Smart Connection
 * drops a neighbour of another SSID), every node joins the root directly
 * while the relay SoftAPs and the tree service still run. */
/* #define NRC_WIFI_RELAY_SSID "wsio_tree_r" */
#define COUNTRY_CODE "US"
#define NRC_WIFI_SECURE WIFI_SEC_WPA3_SAE
#define NRC_WIFI_PASSWORD "wsio_tree_12345678"
#define NRC_WIFI_CHANNEL 9180
/* The root's SoftAP channel. A node's first join after a clean boot (no fast
 * connect record: new NVS, "fc clear", Canopy's clean, provisioning) scans
 * every channel of COUNTRY_CODE, a fast connect boot this one; joined, a node
 * stays on its tree's channel (a tree-lost round searches every channel).
 * Defined to 1: the clean boot's first join scans NRC_WIFI_CHANNEL only too
 * (a one-channel test; NVS wsio_scanpin, console "wsioscan", over it). */
/* #define WSIO_NODE_SCAN_PIN 1 */
/* Fast connect (power-loss recovery): on in this sample (the SDK's common
 * default, wifi_common/wifi_config.h, is 0). On, a node that reboots
 * restores its uplink (and a relay its SoftAP with its children) from flash
 * instead of joining again; the records take the flash's user-data area.
 * To turn it off: define it to 0 here (the build's value). The NVS key
 * fast_connect (0 off, 1 on) overrides it per node, but the clean boot of a
 * new image and Canopy's clean erase that key. The console's "set fc off"
 * turns it off and erases the records but changes neither the key nor this
 * define: the node's next join or boot turns it on again. */
#define NRC_WIFI_FAST_CONNECT 1
#define NRC_AP_SET_CHANNEL_BW 4
#define NRC_WIFI_BCN_INTERVAL 4000
#define NRC_WIFI_SCAN_MODE WIFI_SCAN_MODE_PASSIVE
#define NRC_WIFI_AUTH_CONTROL WIFI_ENABLE_AUTH_CONTROL
/* The node's rates: the uplink (STA vif) with rate control - a weak parent
 * (an FC-restored one far away) still takes its frames at a lower rate; the
 * SoftAPs without (softap_many_sta_profile.mk AP_RATE_CONTROL=0, applied to
 * the AP vif only: wsio/wifi_relay_service.c softap_diet()), at the fixed
 * MCS 0 of the channel's width (NRC_WIFI_MCS_DEFAULT). NVS wifi_rc / wifi_mcs
 * over them, which the root's node control "mcs" sets (AT+CANOPYNCTRL op 3,
 * "canopy nctrl"; "mcs N" fixes the uplink's too). The SoftAP beacons: MCS 0 at
 * 1 MHz on the primary (WSIO_BEACON_MCS, 10: MCS 10). */
#define NRC_WIFI_RATE_CONTROL 1
#define NRC_WIFI_MCS_DEFAULT 0
#define WSIO_BEACON_MCS 0
#define NRC_WIFI_PS_MODE_DEFAULT 0
#define NRC_WIFI_PS_SLEEP_TIME_DEFAULT 0xFFFFFFFF
#define IDLE_TIMEOUT_TO_PS (10*60*1000)
/* the node steps' log tag (wsio/wsio_node.c) */
#define WSIO_NODE_TAG "[MR] "
/* The tree's behaviour settings - beacon-loss time, keep-alive, the relay
 * beacon interval and stretch, the SoftAPs' BSS max idle, the reports, the
 * discovery, ... - are not here: they are the SDK's (api_wsio_tree.h
 * nrc_wsio_tree_cfg_t, Smart Connection's smart_connection_cfg_t; docs/wsio.md
 * "Settings"), set at run time by nrc_wsio_tree_cfg_set(), "wsio cfg" or
 * AT+WSIOCFG. Their names of before here still set them (deprecated). */
/* Distributed auth control (802.11ah DAC), every SoftAP of the node (the
 * beacon element) and its STA (honours a parent's: a STA with it off ignores
 * the element, and one with it on joins an AP without it at once). A STA
 * waits (r + 1) x BI x scale - (now mod BI x scale) + r_slot x slot before
 * its first Authentication, r in [0, TI), r_slot in [0, BI x scale / slot):
 * at BI 4000 TU, TI_MIN 24, scale 1: 0..102 s (TI_MAX 32 after an unanswered
 * one: up to 135 s) - the ATCMD root's (softap_many_sta_profile.mk). The SDK's
 * SoftAP values (100/8/16/10) are sized for a 100 TU beacon. With
 * INCLUDE_AUTH_CONTROL_DEFER (this build) the STA waits the delay whatever
 * the PS threshold - awake with 0, a fast connect boot's rejoins included;
 * the threshold only sends a delay over it to sleep instead: 200 s, over any
 * delay at BI 4000. Without DEFER a threshold of 0 means no delay at all.
 * nrc_wifi_connect() holds its timeout while the first Authentication is
 * delayed. The interval
 * is the build's (.config SOFTAP_AUTH_CONTROL_TI_MIN / _MAX: 8 / 12 here,
 * 0..33 s, a tree whose nodes spread their discovery). */
#define NRC_WIFI_AUTH_CONTROL_SLOT 100
#if defined(CONFIG_NRC_SOFTAP_AUTH_CONTROL_TI_MIN)
#define NRC_WIFI_AUTH_CONTROL_TI_MIN CONFIG_NRC_SOFTAP_AUTH_CONTROL_TI_MIN
#define NRC_WIFI_AUTH_CONTROL_TI_MAX CONFIG_NRC_SOFTAP_AUTH_CONTROL_TI_MAX
#else
#define NRC_WIFI_AUTH_CONTROL_TI_MIN 24
#define NRC_WIFI_AUTH_CONTROL_TI_MAX 32
#endif
#define NRC_WIFI_AUTH_CONTROL_SCALE 1
#define NRC_WIFI_AUTH_CONTROL_PS_THRESHOLD 200000
#if defined(SUPPORT_LWIP)
/* The dual build (make CONFIG_LWIP=y): the root's SoftAP address, its DHCP
 * server's subnet (multi_role_wsio.c ip_root_start(); the pool: the next
 * DHCPS_MAX_LEASE addresses, .config); NVS wlan0_ip / wlan0_netmask /
 * wlan0_gateway over them (sample_smart_conn's). Relays and leaves take their
 * uplink's address by DHCP (NVS ip_mode 0 and their own wlan0_ip: static). */
#define NRC_STATIC_IP "192.168.200.1"
#define NRC_NETMASK "255.255.255.0"
#define NRC_GATEWAY "192.168.200.1"
#endif
