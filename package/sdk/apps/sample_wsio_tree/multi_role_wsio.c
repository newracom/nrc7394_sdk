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
 * sample_smart_conn, WSIO build (sample_wsio_tree): the role start the vendor
 * main (sample_smart_conn.c) calls - multi_role_config.h and
 * multi_role_status.h - in place of multi_role_config.c, wifi_relay_service.c
 * and multi_role_status.c, which need lwIP (DHCP, the bridge, static IP, the
 * DHCP server's device list).
 *
 * The roles, as a WSIO tree node - the steps are wsio/wsio_node.c's (Wi-Fi
 * config, Smart Connection's start with the node's network, the relay
 * SoftAP's ops) on the tree service's node part (api_wsio_tree.h):
 *
 *   softap  -> the tree root: SoftAP on vif 0, tree service as root, Smart
 *              Connection hop 0, the status collector (wsio/)
 *   relay   -> uplink STA on vif 1 (4-address): tree service, Smart
 *              Connection (the first join, or the link fast connect
 *              restored), link status reports (wsio/) once the uplink is
 *              up, the SoftAP on vif 0 on the uplink's channel (Smart
 *              Connection's, through the ops)
 *   station -> leaf: STA on vif 0, tree service, Smart Connection, link
 *              status reports (wsio/) once the uplink is up
 *
 * The uplink is Smart Connection's from the first join on (rejoins, roams,
 * the parent's channel switch, the relay SoftAP's moves). The node task
 * then runs the loop: the WSIO tick and its events - uplink dead (the fast
 * connect record and the link dropped, Smart Connection joins again).
 *
 * One image for every role: the vendor's NVS "system_role" (softap /
 * station / relay; "nvs set system_role <role>", then reboot), else relay, as
 * the vendor's. SSID, security, channel and beacon timing:
 * sample_wsio_tree/wifi_user_config.h.
 *
 * multi_role_system_init() runs the node on a task of its own and returns
 * once the role is up, after the application layer (wsio/: the link status
 * reporter or the status collector, CTRL, events) has started - the point
 * where the vendor's role start returns, connected.
 */

#include "nrc_sdk.h"
#include "api_wsio_tree.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "wsio_node.h"
#include "multi_role_config.h"
#include "multi_role_status.h"
#include "link_status.h"
#include "multi_role_wsio_app.h"
#include "multi_role_fwid.h"

#define TAG "[MR] "

/* the role of a node whose NVS has none, or one this build does not know:
 * a relay (uplink STA + SoftAP) - a node needs no setting to join a tree;
 * "nvs set system_role softap|station" makes it a root or a leaf */
#define WSIO_ROLE WSIO_ROLE_RELAY

/*
 * The node task: its measured need plus a margin, not the 13 KB user task
 * it ran on before (both tasks live through the role start, a root's fast
 * connect restore included; .config sizes the user task for the vendor main
 * alone). Most stack used ("show stack"): relay 848 words (3.4 KB, uplink
 * join + SoftAP start, a figure that also holds the user task's own boot
 * path), leaf 611, root 650 with a 200-station fast connect restore. 6 KB
 * leaves 2.7 KB above the relay's.
 */
#define WSIO_NODE_TASK_STACK_BYTES	(6 * 1024)
#define NODE_TASK_STACK		(WSIO_NODE_TASK_STACK_BYTES / sizeof(StackType_t))
/* the loop's period */
#define NODE_LOOP_MS		500

/* the two role vocabularies are the same numbers */
_Static_assert((int)ROLE_SOFTAP == (int)WSIO_ROLE_SOFTAP &&
	       (int)ROLE_STATION == (int)WSIO_ROLE_STATION &&
	       (int)ROLE_RELAY == (int)WSIO_ROLE_RELAY, "system_role_t != nrc_wsio_role");

static system_role_t s_role = ROLE_UNDEFINED;
static SemaphoreHandle_t s_up;		/* the role is up, or failed */
static volatile nrc_err_t s_rc = NRC_FAIL;

static void role_signal(nrc_err_t rc)
{
	s_rc = rc;
	xSemaphoreGive(s_up);
}

/* the role is up as far as the application layer needs (wsio/); once - a
 * start after provisioning finds it running */
static void app_layer_start(int sta_vif)
{
	static bool up;

	if (up)
		return;
	up = true;
	if (sta_vif >= 0) {
		link_status_set_vif(sta_vif);
		if (start_link_status_update() != NRC_SUCCESS)
			nrc_usr_print(TAG "link status update not started\n");
	}
	if (multi_role_wsio_start(s_role, sta_vif) != NRC_SUCCESS)
		nrc_usr_print(TAG "application layer not started\n");
}

#if defined(SUPPORT_LWIP)
#include "nrc_lwip.h"
#include "dhcpserver.h"

/*
 * The dual build (make CONFIG_LWIP=y): IP over the tree, beside WSIO and
 * never in its way - a failure here is logged, the role starts all the same.
 * The relays carry IP/ARP at L2 like any frame (api_wsio.c wsio_rx_input()).
 * The root: the configuration's address on its SoftAP (wlan0) and the SDK's
 * DHCP server - NRC_STATIC_IP / NRC_NETMASK / NRC_GATEWAY of
 * wifi_user_config.h, NVS wlan0_ip / wlan0_netmask / wlan0_gateway over them,
 * NVS dhcps_on_wlan 0 for no server (as sample_smart_conn's root). A SoftAP
 * fast connect restored with its address and leases (nrc_wifi_ap_recovery())
 * has its server running already.
 *
 * nrc_wifi_ap_recovery() sets WIFI_STATE_DHCPS_START whenever it restores the
 * address, also from a record saved with no server (netif_ip_recovery()
 * starts one only for a record with dhcps set). So the state alone does not
 * say a server runs: the DHCP server's own interface does. Restored without a
 * server, the start below runs as on a clean boot (the address again, the
 * server as configured; the fast connect record follows).
 */
static void ip_root_start(void)
{
	WIFI_CONFIG *cfg = nrc_get_global_wifi_config();
	int vif = WSIO_ROLE_ROOT_AP_VIF;
	bool dhcps;

	if (!cfg)
		return;
	if (nrc_wifi_get_state(vif) == WIFI_STATE_DHCPS_START) {
		if (dhcps_get_interface() && dhcps_get_interface() == nrc_netif_get_by_idx(vif)) {
			nrc_usr_print(TAG "ip: root softap address and DHCP server restored\n");
			return;
		}
		nrc_usr_print(TAG "ip: root softap address restored without a DHCP server\n");
	}
	if (nrc_wifi_softap_set_ip(vif, (char *)cfg->static_ip, (char *)cfg->netmask,
				   (char *)cfg->gateway) != WIFI_SUCCESS) {
		nrc_usr_print(TAG "ip: root softap address %s not set\n", (char *)cfg->static_ip);
		return;
	}
	dhcps = cfg->dhcp_server && nrc_wifi_softap_start_dhcp_server(vif) == WIFI_SUCCESS;
	nrc_usr_print(TAG "ip: root softap %s/%s, DHCP server %s\n", (char *)cfg->static_ip,
		      (char *)cfg->netmask, dhcps ? "on" : cfg->dhcp_server ? "FAILED" : "off");
}

/*
 * The uplink of a node fast connect restored. wifi_init_with_vif() returns
 * before it registers wifi_common's event handler when it finds the vif
 * already connected (wifi_connect_common.c), so on such a node the joins
 * that follow - Smart Connection's rejoins and roams - start no DHCP client
 * and a disconnect releases no address: a relay kept its old address over a
 * rejoin, and after the root's restart the root's server handed that address
 * to another node (bench 11-15, duplicate IP). This handler takes the two
 * events for the uplink as wifi_common's takes them on a node that joined at
 * boot (WIFI_EVT_CONNECT_SUCCESS: the DHCP client; WIFI_EVT_DISCONNECT: the
 * address and the client released). Dynamic IP only: a static address stays.
 * Registered only on a fast connect boot, so never beside wifi_common's.
 */
static int s_ip_sta = -1;

static void ip_uplink_event(int vif, tWIFI_EVENT_ID event, int data_len, void *data)
{
	WIFI_CONFIG *cfg = nrc_get_global_wifi_config();
	struct netif *nif;

	(void)data_len;
	(void)data;
	if (vif != s_ip_sta || !cfg)
		return;
	switch (event) {
	case WIFI_EVT_CONNECT_SUCCESS:
		nif = nrc_netif_get_by_idx(vif);
		if (nif && !netif_is_link_up(nif))
			netif_set_link_up(nif);
		if (nrc_wifi_set_ip_address(vif, WIFI_DYNAMIC_IP, cfg->dhcp_timeout, NULL, NULL, NULL) !=
		    WIFI_SUCCESS)
			nrc_usr_print(TAG "ip: DHCP client not started (vif %d)\n", vif);
		break;
	case WIFI_EVT_DISCONNECT:
		nrc_usr_print(TAG "ip: uplink (vif %d) lost, address released\n", vif);
#if defined(INCLUDE_FAST_CONNECT)
		reset_ip_address(vif);
#endif
		nrc_wifi_stop_dhcp_client(vif);
		break;
	default:
		break;
	}
}

/*
 * A node's uplink: the DHCP client starts on every join (wifi_common's event
 * handler, WIFI_EVT_CONNECT_SUCCESS; static: the configuration's address; a
 * link fast connect restored: ip_uplink_event()). A link fast connect
 * restored without its address raised no such event: the client starts here
 * (as sample_smart_conn's role start does). Only then - a join's own start is
 * the event handler's, on its task.
 */
static void ip_uplink_check(int sta)
{
	WIFI_CONFIG *cfg = nrc_get_global_wifi_config();

	if (!cfg || cfg->ip_mode == WIFI_STATIC_IP || !nrc_wifi_get_recovered_by_fast_connect_vif(sta))
		return;
	/* again after provisioning: the event manager keeps one registration */
	s_ip_sta = sta;
	if (nrc_wifi_register_event_handler(sta, ip_uplink_event) != WIFI_SUCCESS)
		nrc_usr_print(TAG "ip: uplink events not taken (vif %d)\n", sta);
	if (nrc_addr_get_state(sta) != NET_ADDR_NOT_SET)
		return;
	nrc_usr_print(TAG "ip: uplink (vif %d) without an address, DHCP client started\n", sta);
	if (nrc_wifi_set_ip_address(sta, WIFI_DYNAMIC_IP, cfg->dhcp_timeout, NULL, NULL, NULL) !=
	    WIFI_SUCCESS)
		nrc_usr_print(TAG "ip: DHCP client not started (vif %d)\n", sta);
}
#define IP_ROOT_START()		ip_root_start()
#define IP_UPLINK_CHECK(sta)	ip_uplink_check(sta)
#else
#define IP_ROOT_START()		do { } while (0)
#define IP_UPLINK_CHECK(sta)	do { } while (0)
#endif /* SUPPORT_LWIP */

static nrc_err_t start_softap(void)
{
	/* hostapd deauths the old BSS once as the SoftAP comes up */
	if (wsio_node_root_softap() != NRC_SUCCESS)
		return NRC_FAIL;
	IP_ROOT_START();
	if (nrc_wsio_tree_start(true, -1, WSIO_ROLE_ROOT_AP_VIF) != NRC_SUCCESS)
		return NRC_FAIL;
	/* advertise hop 0 so roamers can find the top of the tree */
	if (wsio_node_sc_start(SC_ROLE_ROOT) != NRC_SUCCESS)
		return NRC_FAIL;
	app_layer_start(-1);
	return NRC_SUCCESS;
}

static nrc_err_t start_station(void)
{
	int sta = WSIO_ROLE_LEAF_STA_VIF;

	if (wsio_node_sta_init() != NRC_SUCCESS)
		return NRC_FAIL;
	if (nrc_wsio_tree_start(false, sta, -1) != NRC_SUCCESS)
		return NRC_FAIL;
	/* Smart Connection joins (or takes the link fast connect restored) */
	if (wsio_node_sc_start(SC_ROLE_ROAMER) != NRC_SUCCESS)
		return NRC_FAIL;
	wsio_node_uplink_wait();
	IP_UPLINK_CHECK(sta);
	app_layer_start(sta);
	return NRC_SUCCESS;
}

static nrc_err_t start_relay(void)
{
	int sta = WSIO_ROLE_RELAY_STA_VIF;

	if (wsio_node_relay_prepare() != NRC_SUCCESS || wsio_node_sta_init() != NRC_SUCCESS)
		return NRC_FAIL;
	if (nrc_wsio_tree_start(false, sta, WSIO_ROLE_RELAY_AP_VIF) != NRC_SUCCESS)
		return NRC_FAIL;
	/* Smart Connection joins (or takes the link fast connect restored) */
	if (wsio_node_sc_start(SC_ROLE_ROAMER) != NRC_SUCCESS)
		return NRC_FAIL;
	wsio_node_uplink_wait();
	IP_UPLINK_CHECK(sta);
	/* the reporter first: the SoftAP start waits for its first report */
	app_layer_start(sta);
	/* Smart Connection starts the SoftAP on the uplink's channel (again
	 * after a failed start) and moves it after a rejoin elsewhere */
	wsio_node_relay_softap();
	return NRC_SUCCESS;
}

/* the tree service's uplink events (nrc_wsio_tree_node_tick(), on the node
 * task); the others are not ours */
static void node_event(nrc_wsio_tree_event_t ev, void *ctx)
{
	nrc_wsio_tree_evt_info_t info;

	(void)ctx;
	if (!nrc_wsio_tree_get_event_info(&info))
		return;
	switch (ev) {
	case NRC_WSIO_TREE_EVT_UPLINK_DEAD:
		/* the root no longer knows us: drop the link, Smart
		 * Connection joins again */
		wsio_node_uplink_drop();
		break;
	/* a new parent (ROAM, PARENT) and the uplink following its parent's
	 * channel switch: Smart Connection moves the relay SoftAP (its ops),
	 * the firmware the fast connect records */
	default:
		break;
	}
	multi_role_wsio_uplink_event(ev, &info);
}

/* the node's Wi-Fi config: it outlives the role start (and is loaded again
 * after provisioning) */
static WIFI_CONFIG s_wcfg;

/* the role's start: its Wi-Fi config (wifi_user_config.h, NVS), its steps */
static nrc_err_t role_start(void)
{
	if (wsio_node_init(&s_wcfg, s_role) != NRC_SUCCESS)
		return NRC_FAIL;
	switch (s_role) {
	case ROLE_SOFTAP:  return start_softap();
	case ROLE_STATION: return start_station();
	default:           return start_relay();
	}
}

/*
 * Provisioning (a relay / leaf; the console's "smartconn prov"): begin -
 * Smart Connection stopped, a relay's children deauthenticated and its
 * SoftAP stopped, the uplink dropped (wsio_node_provision_stop()); the node
 * is quiet while the settings change (SSID, password, WPS PBC: the
 * application's, NVS); end - the role's start again with them (it blocks
 * until Smart Connection's first join holds). Both run on the node task: a request only.
 */
#define PROV_BEGIN	1
#define PROV_END	2
static volatile uint8_t s_prov_req;
static bool s_prov;		/* provisioning: the loop idles */

nrc_err_t app_provision_begin(void)
{
	if (s_role != ROLE_STATION && s_role != ROLE_RELAY)
		return NRC_FAIL;
	s_prov_req = PROV_BEGIN;
	return NRC_SUCCESS;
}

nrc_err_t app_provision_end(void)
{
	if (s_role != ROLE_STATION && s_role != ROLE_RELAY)
		return NRC_FAIL;
	s_prov_req = PROV_END;
	return NRC_SUCCESS;
}

bool app_provisioning(void)
{
	return s_prov;
}

static void prov_tick(void)
{
	uint8_t req = s_prov_req;
	nrc_err_t rc;

	if (!req)
		return;
	s_prov_req = 0;
	if (req == PROV_BEGIN && !s_prov) {
		/* Smart Connection still in a join: asked again next loop */
		if (wsio_node_provision_stop() != NRC_SUCCESS) {
			s_prov_req = PROV_BEGIN;
			return;
		}
		s_prov = true;
		nrc_usr_print(TAG "provisioning: begin, the node is quiet; \"smartconn prov end\" "
			      "starts it again\n");
	} else if (req == PROV_END && s_prov) {
		nrc_usr_print(TAG "provisioning: end, starting the %s again\n", wsio_role_name(s_role));
		rc = role_start();
		nrc_usr_print(TAG "%s %s\n", wsio_role_name(s_role), rc == NRC_SUCCESS ? "up" : "FAILED");
		/* a start that failed: the loop as before (Smart Connection
		 * not running) */
		s_prov = false;
	}
}

static void node_task(void *arg)
{
	nrc_err_t rc;

	(void)arg;
	/* the discovery jitters of boards powered up together: this board's
	 * boot count into the generator, before the first draw */
	nrc_wifi_rand_seed(multi_role_boot_count_saved());
	rc = role_start();
	nrc_usr_print(TAG "%s %s\n", wsio_role_name(s_role), rc == NRC_SUCCESS ? "up" : "FAILED");
	role_signal(rc);
	if (rc != NRC_SUCCESS || s_role == ROLE_SOFTAP)
		vTaskDelete(NULL);	/* a root has no uplink to watch */
	if (nrc_wsio_tree_register_event_cb(node_event, NULL) != NRC_SUCCESS)
		nrc_usr_print(TAG "uplink events not taken (no callback slot)\n");
	for (;;) {
		prov_tick();
		if (!s_prov)
			nrc_wsio_tree_node_tick();
		_delay_ms(NODE_LOOP_MS);
	}
}

void multi_role_config_init(nvs_handle_t nvs_handle)
{
	/* the node's Wi-Fi config (WIFI_CONFIG from wifi_user_config.h and
	 * NVS) is loaded by the role's start, on the node task, where it
	 * stays for as long as the role runs (wsio_node_init()) */
	(void)nvs_handle;
	/* test build: a new firmware starts clean - fast connect and NVS
	 * erased, role and board number kept - and reboots once
	 * (wsio/multi_role_fwid.c); before anything reads the role or NVS */
	multi_role_clean_boot_check();
	/* test build: the EPD's boot screen now, before Wi-Fi starts
	 * (wsio/multi_role_epd.c) */
	multi_role_epd_start();
}

system_role_t get_system_role(nvs_handle_t nvs_handle)
{
	(void)nvs_handle;
	if (s_role == ROLE_UNDEFINED) {
		bool read_error = false;
		int r = -1, tries;

		/* an NVS read error is not "no role": a root must not come up as
		 * the build default (a relay) - a few more tries first */
		for (tries = 0; tries < 5; tries++) {
			r = wsio_role_load_checked(WSIO_ROLE_KEY_SYSTEM_ROLE, -1, &read_error);
			if (!read_error)
				break;
			nrc_usr_print(TAG "role: NVS read error, try %d\n", tries + 1);
			vTaskDelay(pdMS_TO_TICKS(200));
		}
		if (r < 0 && read_error) {
			r = WSIO_ROLE;
			nrc_usr_print(TAG "role: NVS unreadable, build default %s\n",
				      wsio_role_name(r));
		} else if (r < 0) {
			r = WSIO_ROLE;
			nrc_usr_print(TAG "role: default %s (no known NVS system_role)\n",
				      wsio_role_name(r));
		}
		s_role = (system_role_t)r;
	}
	return s_role;
}

system_role_t get_system_type(void)
{
	return s_role;
}

nrc_err_t multi_role_system_init(nvs_handle_t nvs_handle)
{
	system_role_t role = get_system_role(nvs_handle);

	nrc_usr_print(TAG "WSIO L2: starting as %s (build default %s)\n",
		      wsio_role_name(role), wsio_role_name(WSIO_ROLE));
	s_up = xSemaphoreCreateBinary();
	if (!s_up) {
		nrc_usr_print(TAG "no memory for the role start\n");
		return NRC_FAIL;
	}
	if (xTaskCreate(node_task, "wsio_node", NODE_TASK_STACK, NULL, USER_APP_TASK_PRIORITY,
			NULL) != pdPASS) {
		nrc_usr_print(TAG "cannot create the node task\n");
		return NRC_FAIL;
	}
	xSemaphoreTake(s_up, portMAX_DELAY);
	return s_rc;
}

/* ---- multi_role_status.h ---------------------------------------------------- */

void device_ready(system_role_t role)
{
	const char *str_role[] =
	{
		[ROLE_SOFTAP] = "SOFTAP",
		[ROLE_STATION] = "STA",
		[ROLE_RELAY] = "RELAY"
	};

	_delay_ms(100);
#if WSIO_DIAG_CLI
	/* the user task (this one) ends after the main; "show stack" no longer
	 * lists it, so its headroom goes to the log once */
	nrc_usr_print(TAG "user task stack: %u of %u words never used\n",
		      (unsigned)uxTaskGetStackHighWaterMark(NULL),
		      (unsigned)(USER_APP_TASK_STACK_SIZE));
#endif
	nrc_usr_print("!!!!!! Device Ready : %s !!!!!!\n", str_role[role]);
}

void init_status_check(system_role_t role)
{
	/*
	 * Nothing to start. The vendor's status check reboots a station or
	 * relay after 60 s without an uplink or a path (hop -1) and counts the
	 * root's children in the DHCP server's device list. A tree node keeps
	 * its uplink with Smart Connection (rejoins, roams; the node task's
	 * loop, multi_role_system_init()) - a reboot on a lost path would also
	 * reboot the whole tree whenever its root resets - and the root's
	 * children are the status collector's ("smartconn status").
	 */
	(void)role;
}
