#ifndef __WIFI_SERVICE_H__
#define __WIFI_SERVICE_H__

#include "nrc_sdk.h"
#include "wifi_config.h"
#include "wifi_config_setup.h"

/* user can override SSID for relay AP using below NVS key */
#define NVS_RELAY_SSID "relay_ssid"
/* user can override bridge ip/netmask/gateway using below NVS keys if static ip is used */
#define NVS_BRIDGE_IP "br_ip"
#define NVS_BRIDGE_NETMASK "br_netmask"
#define NVS_BRIDGE_GATEWAY "br_gateway"

#define AP_INTERFACE 0
#define STA_INTERFACE 1

nrc_err_t relay_start_softap(WIFI_CONFIG *param);
/*
 * relay_connect_to_ap(): the uplink's first join, then the bridge port and its
 * IP. With the AID-path Smart Connection (make CONFIG_SMART_CONN = 2) Smart
 * Connection made the join before the call (multi_role_config.c
 * sc_uplink_start()): it goes on from the association, as from one fast
 * connect restored. A macro here, not code in wifi_relay_service.c: v1.3's
 * build (y) compiles that file as it was.
 */
#if defined(SMART_CONNECTION_ENABLE) && defined(INCLUDE_SMART_CONN)
#define RELAY_UPLINK_JOINED()	(nrc_wifi_get_state(STA_INTERFACE) == WIFI_STATE_CONNECTED)
#else
#define RELAY_UPLINK_JOINED()	0
#endif
nrc_err_t relay_connect_to_ap(WIFI_CONFIG *param);
uint8_t relay_get_scan_ap_count(void);

nrc_err_t nrc_add_bridge();
nrc_err_t nrc_add_bridge_interfaces();
nrc_err_t nrc_bridge_dhcpc_start();
nrc_err_t nrc_bridge_set_ip(char *ipaddr, char *netmask, char *gateway);
#endif
