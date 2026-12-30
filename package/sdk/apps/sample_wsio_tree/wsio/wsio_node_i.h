/*
 * MIT License
 *
 * Copyright (c) 2026 Newracom, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * A WSIO tree node's steps (wsio_node.h): what their files share. Not for
 * other modules: wsio_node.h is the interface.
 *   wsio_node.c           the node's start (its Wi-Fi config, the tree's L2
 *                         settings), the uplink STA vif, the wait for the
 *                         uplink and its drop, provisioning's stop
 *   multi_role_config.c   the settings: NVS, the tree channel and timing,
 *                         fast connect's network and role check, the
 *                         discovery, wifi_user_config.h's deprecated names
 *   wifi_relay_service.c  the SoftAPs: the root's, a relay's for Smart
 *                         Connection (start, restart, move, stop), a relay
 *                         SoftAP fast connect restored, its children's deauth
 *   sc_config.c           Smart Connection's parameters, the network and
 *                         first join it gets, its start
 */

#ifndef __WSIO_NODE_I_H__
#define __WSIO_NODE_I_H__

#include "nrc_sdk.h"
#include "wifi_config.h"	/* NRC_WIFI_CHANNEL, WSIO_NODE_TAG (wifi_user_config.h) */
#include "wifi_config_setup.h"
#include "wifi_connect_common.h"
#include "wsio_node.h"

#if defined(INCLUDE_WSIO)
#include "api_wsio_tree.h"

#if !defined(INCLUDE_WIFI_API_EXT)
#error "a WSIO node needs the Wi-Fi API additions (INCLUDE_WIFI_API_EXT; WSIO turns it on)"
#endif

/* the tag the application logs these lines with (its wifi_user_config.h) */
#ifndef WSIO_NODE_TAG
#define WSIO_NODE_TAG NRC_WSIO_TREE_NODE_TAG_DEFAULT
#endif
#define TAG WSIO_NODE_TAG

/*
 * The SSID of every relay SoftAP of this node (wifi_user_config.h):
 *  - NRC_WIFI_RELAY_SSID, a name of its own: the stations join STR_SSID, so
 *    no station picks a relay (the first join takes STR_SSID, Smart
 *    Connection drops a neighbour of another SSID) and every node attaches
 *    to the root, while the relays' SoftAPs, the tree service and the relay
 *    code paths still run;
 *  - no NRC_WIFI_RELAY_SSID (the default): the SSID the uplink joined, one
 *    network - Smart Connection builds a multi-hop tree.
 */
#if defined(NRC_WIFI_RELAY_SSID)
#define WSIO_RELAY_SSID_OWN 1
#endif

/* the node (wsio_node_init(); wsio_node.c) */
struct wsio_node_state {
	WIFI_CONFIG *wcfg;
	int8_t role;
	uint16_t ap_freq;		/* the relay SoftAP's channel; 0: never started */
	uint16_t report_wait_ms;	/* wsio_node_relay_report_wait_set() */
	bool ap_up;			/* the relay SoftAP runs */
	bool ap_check;			/* a restored relay SoftAP not checked yet */
	bool report_due;		/* the first start waits for the first report */
	bool reprovision;		/* stopped for provisioning: the next start scans every channel */
	uint8_t bmt;			/* the uplink's beacon-loss beacons set (0: off) */
};
extern struct wsio_node_state s_node;

#define STA_VIF()	wsio_role_sta_vif(s_node.role)
#define AP_VIF()	wsio_role_ap_vif(s_node.role)

/* multi_role_config.c */
bool nvs_key_set(const char *key, bool u8);
void pin_tree_channel(WIFI_CONFIG *cfg);
void node_scan_list(WIFI_CONFIG *cfg, bool reprovision);
void tree_timing_config(WIFI_CONFIG *cfg);
#if defined(INCLUDE_FAST_CONNECT)
void fast_connect_role_check(int role);
#endif
void disc_apply(void);

/* wifi_relay_service.c */
void softap_stop(int vif);
void relay_children_deauth(int ap);

#endif /* INCLUDE_WSIO */
#endif /* __WSIO_NODE_I_H__ */
