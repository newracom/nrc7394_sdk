/*
 * MIT License
 *
 * Copyright (c) 2022 Newracom, Inc.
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
 *
 */

#include "nrc_sdk.h"
#include "wifi_config.h"
#include "wifi_connect_common.h"

#include "driver_nrc.h"
#ifdef SUPPORT_ETHERNET_ACCESSPOINT
#include "nrc_eth_if.h"
#endif

#if defined(SUPPORT_LWIP)
#include "nrc_lwip.h"
#endif

#if LWIP_BRIDGE
#include "netif/bridgeif.h"
extern struct netif br_netif;

static bool wifi_try_add_bridge_port(int vif)
{
	err_t ret;

	if (!br_netif.state) {
		nrc_usr_print("[%s] Bridge is not initialized; using nrc_netif[%d] directly.\n",
			__func__, vif);
		return false;
	}

	if (!nrc_netif[vif]) {
		nrc_usr_print("[%s] nrc_netif[%d] is not initialized.\n", __func__, vif);
		return false;
	}

	ret = bridgeif_add_port(&br_netif, nrc_netif[vif]);
	if (ret != ERR_OK) {
		nrc_usr_print("[%s] Failed to add nrc_netif[%d] to bridge: %d.\n",
			__func__, vif, ret);
		return false;
	}

	return true;
}
#endif /* LWIP_BRIDGE */

#ifdef CONFIG_IPV6
#include "lwip/ip_addr.h"
static char *static_ip6 = NULL;
#endif

static char *static_ip4 = NULL;
static char *static_netmask = NULL;
static char *static_gateway = NULL;

/* Time to wait for Wifi Pairing */
static uint32_t conn_wait_ms = 60 * 1000;

#define MAX_CNT 100
//#define MAX_CNT 9999

static void wifi_event_handler(int vif, tWIFI_EVENT_ID event, int data_len, void *data)
{
	char* ip_addr = NULL;
	tWIFI_STATUS ret = WIFI_FAIL;
	int cnt = 0;
	tWIFI_IP_MODE ip_mode;
	WIFI_CONFIG* wifi_config = nrc_get_global_wifi_config();
	uint32_t *tmp = (uint32_t *)data;

	switch(event) {
		case WIFI_EVT_CONNECT_SUCCESS:
#if defined(INCLUDE_TRACE_WAKEUP)
			nrc_usr_print("[%s] Receive Connection Success Event for Interface %d\n", __func__, vif);
#endif

#if defined(SUPPORT_LWIP)
			if (!netif_is_link_up(nrc_netif[vif])) {
				netif_set_link_up(nrc_netif[vif]);
			}

#if LWIP_BRIDGE
			if (wifi_config->network_mode == WIFI_NETWORK_MODE_BRIDGE) {
				nrc_usr_print("[%s] Adding nrc_netif[%d] to bridge...\n", __func__, vif);
				if (wifi_try_add_bridge_port(vif)) {
					if (wifi_config->ip_mode != WIFI_STATIC_IP) {
						wifi_bridge_dhcpc_start();
					}
					break;
				}
			}
#endif /* LWIP_BRIDGE */

			nrc_wifi_get_ip_mode(vif, &ip_mode);
			if (ip_mode == WIFI_DYNAMIC_IP) {
				ret = nrc_wifi_set_ip_address(vif, ip_mode, wifi_config->dhcp_timeout, NULL, NULL, NULL);
			} else {
				ret = nrc_wifi_set_ip_address(vif, ip_mode, 0, static_ip4, static_netmask, static_gateway);
				if(ret != WIFI_SUCCESS) {
					if(nrc_wifi_get_state(vif) == WIFI_STATE_CONNECTED)
						nrc_wifi_set_state(vif,WIFI_STATE_DISCONNECTED);
					nrc_usr_print("[%s] Fail to set IP addr(cnt %d)\n", __func__,cnt);
					return;
				}
			}

#if defined(INCLUDE_ADD_ETHARP)
			if(ret == WIFI_SUCCESS) {
				ret = nrc_wifi_add_etharp(vif, NRC_REMOTE_ADDRESS, STR_WLAN_BSSID);
				if(ret != WIFI_SUCCESS)
					nrc_usr_print("[%s] Fail to add ARP info of AP\n", __func__);
#if defined(INCLUDE_EXTERNAL_BROKER)
				else {
					ret = nrc_wifi_add_etharp(vif, NRC_BROKER_ADDRESS, BROKER_BSSID);
					if(ret != WIFI_SUCCESS)
						nrc_usr_print("[%s] Fail to add ARP info of Broker\n", __func__);
				}
#endif
			}
#endif
#ifdef CONFIG_IPV6
			ip_addr_t addr;
			if (ipaddr_aton(static_ip6, &addr)) {
				int8_t index = 0;
				/* Set static ipv6 address to available slot in netif */
				if (netif_add_ip6_address(nrc_netif[vif], &addr.u_addr.ip6, &index) != ERR_OK) {
					nrc_usr_print("[%s] adding %s failed\n", __func__, static_ip6);
					return;
				}
				netif_ip6_addr_set_state(nrc_netif[vif], index, IP6_ADDR_PREFERRED);
			}
#endif
#endif /* SUPPORT_LWIP */
			break;
		case WIFI_EVT_DISCONNECT:
#if !defined(INCLUDE_MEASURE_AIRTIME)
			nrc_usr_print("[%s] Receive Disconnection Event\n", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
#if defined(SUPPORT_LWIP)
#if defined(INCLUDE_FAST_CONNECT)
			/* fast connect in use (wanted at the boot, turned on since, or
			 * armed now): the address goes, so its IP record is cleared and
			 * the next join does a fresh DHCP. Compiled in but not in use:
			 * as an image without fast connect - the address is kept. */
			if (system_modem_api_fc_in_use())
				reset_ip_address(vif);
#endif
			nrc_wifi_stop_dhcp_client(vif);
#endif /* SUPPORT_LWIP */
			break;
		case WIFI_EVT_SCAN_DONE:
#if defined(INCLUDE_TRACE_WAKEUP)
			nrc_usr_print("[%s] Receive Scan Done Event\n", __func__);
#endif
			break;
		case WIFI_EVT_AP_STARTED:
#if !defined(INCLUDE_MEASURE_AIRTIME)
			nrc_usr_print("[%s] Receive Start Soft AP Event\n", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */

#if LWIP_BRIDGE
			if (wifi_config->network_mode == WIFI_NETWORK_MODE_BRIDGE) {
				wifi_try_add_bridge_port(vif);
			}
#endif /* LWIP_BRIDGE */

			break;
		case WIFI_EVT_AP_STA_CONNECTED:
#if !defined(INCLUDE_AP_MANY_STA)	/* a many-station SoftAP has up to MAX_STA of these at once */
			{
				STA_INFO sta;
				memset(&sta, 0, sizeof(STA_INFO));
#if !defined(INCLUDE_MEASURE_AIRTIME)
				nrc_usr_print("[%s] Receive STA CONNECT Event ("MACSTR")\n",
					__func__, MAC2STR((uint8_t *)data));
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */

				/* Check STA Info */
				if (nrc_wifi_softap_get_sta_by_addr(vif, (uint8_t *)data, &sta) == WIFI_SUCCESS) {
					nrc_usr_print("STA - state:%d aid:%d addr:"MACSTR" rssi:%d snr:%u\n",
						sta.state, sta.aid, MAC2STR(sta.addr), sta.rssi, sta.snr);
				}
				break;
			}
#else
			break;
#endif /* !INCLUDE_AP_MANY_STA */
		case WIFI_EVT_AP_STA_DISCONNECTED:
#if !defined(INCLUDE_MEASURE_AIRTIME) && !defined(INCLUDE_AP_MANY_STA)
			nrc_usr_print("[%s] Receive STA DISCONNECT Event ("MACSTR")\n",
				__func__, MAC2STR((uint8_t *)data));
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
			break;
		case WIFI_EVT_VENDOR_IE:
#if !defined(INCLUDE_MEASURE_AIRTIME)
			/*nrc_usr_print("[%s] Receive VENDOR IE Event (Length %u)\n", __func__, tmp[0]);
			if (data_len > 0 && data) {
				nrc_usr_print("VENDOR IE DATA : ");
				for(int i=0;i<tmp[0];i++) {
					nrc_usr_print("%02X",*(char *)(tmp[1]+i));
				}
				nrc_usr_print("\n");
			}*/
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
			break;
		default:
			break;
	}
}

tWIFI_STATUS wifi_apply_tx_power(int vif, const WIFI_CONFIG *param)
{
	/* Turning TPC off can restore AUTO. Set the requested power afterwards. */
	if (!param->tpc && nrc_wifi_set_tpc(vif, false) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Failed to disable TPC on vif %d\n", __func__, vif);
		return WIFI_FAIL;
	}

	if (nrc_wifi_set_tx_power(vif, param->tx_power, param->tx_power_type) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Failed to set TX power on vif %d (%u dBm, type %u)\n",
			__func__, vif, param->tx_power, param->tx_power_type);
		return WIFI_FAIL;
	}

	/* Let explicitly enabled TPC manage the configured power. */
	if (param->tpc && nrc_wifi_set_tpc(vif, true) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Failed to enable TPC on vif %d\n", __func__, vif);
		return WIFI_FAIL;
	}

	return WIFI_SUCCESS;
}

static bool init_flag[NRC_WPA_NUM_INTERFACES] = {false, false};
tWIFI_STATUS wifi_init_with_vif(int vif, WIFI_CONFIG *param)
{
	if (init_flag[vif]) {
		return WIFI_SUCCESS;
	}

	/* before the "already connected" return: a Fast Connect boot rejoins later too */
	/* Register Wi-Fi Event Handler */
	if (nrc_wifi_register_event_handler(vif, wifi_event_handler) != WIFI_SUCCESS) {
		return WIFI_FAIL;
	}

#if defined(SUPPORT_LWIP)
	/* Set IP mode config (Dynamic IP(DHCP client) or STATIC IP) */
	if (nrc_wifi_set_ip_mode(vif, (bool)param->ip_mode, (char *)param->static_ip)<0) {
		nrc_usr_print("[%s] Fail to set static IP \n", __func__);
		return WIFI_FAIL_SET_IP;
	}

	static_ip4 = (char *) param->static_ip;
	static_netmask = (char *) param->netmask;
	static_gateway = (char *) param->gateway;
#endif /* SUPPORT_LWIP */

#ifdef CONFIG_IPV6
	ip_addr_t addr;
	static_ip6 = (char *) param->static_ip6;
	if (ipaddr_aton(static_ip6, &addr)) {
		int8_t index = 0;
		/* Set static ipv6 address to available slot in netif */
		if (netif_add_ip6_address(nrc_netif[vif], &addr.u_addr.ip6, &index) != ERR_OK) {
			nrc_usr_print("[%s] adding %s failed\n", __func__, param->static_ip6);
			return WIFI_FAIL;
		}
		netif_ip6_addr_set_state(nrc_netif[vif], index, IP6_ADDR_PREFERRED);
	}
#endif

	if (nrc_wifi_get_state(vif) == WIFI_STATE_CONNECTED ||
		nrc_wifi_get_state(vif) >= WIFI_STATE_SOFTAP_START) {
		A("[%s] Wi-Fi already connected\n", __func__);
		/* Fast Connect restored its own settings before the app read NVS. */
		if (nrc_wifi_get_recovered_by_fast_connect(vif) &&
			wifi_apply_tx_power(vif, param) != WIFI_SUCCESS)
			return WIFI_FAIL;
		init_flag[vif] = true;
		return WIFI_SUCCESS;
	}

	switch(param->device_mode) {
		case WIFI_MODE_STATION:
		case WIFI_MODE_AP:
			break;

		default:
			return WIFI_FAIL_INIT;
	}

	if (nrc_wifi_add_network(vif) < 0) {
		nrc_usr_print("[%s] Fail to init \n", __func__);
		return WIFI_FAIL_INIT;
	}

	/* Set Country Code */
	if(nrc_wifi_set_country(vif, nrc_wifi_country_from_string((char *)param->country)) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set Country\n", __func__);
		return WIFI_FAIL;
	}

	/* Set Device Mode */
	if (nrc_wifi_set_device_mode(vif, param->device_mode) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set Device Mode\n", __func__);
		return WIFI_FAIL;
	}

	if(param->device_mode == WIFI_MODE_STATION) {
		if(param->scan_freq_num > 0){
			if (param->bw > 0) {
				if (nrc_wifi_set_scan_freq_bw(vif, param->scan_freq_list, param->scan_freq_num, param->bw) != WIFI_SUCCESS) {
					nrc_usr_print("[%s] Fail to set Scan Freq\n", __func__);
					return WIFI_FAIL;
				}
			} else {
				if (nrc_wifi_set_scan_freq(vif, param->scan_freq_list, param->scan_freq_num) != WIFI_SUCCESS) {
					nrc_usr_print("[%s] Fail to set Scan Freq\n", __func__);
					return WIFI_FAIL;
				}
			}
		}

		if (param->scan_period > 0) {
			if(nrc_wifi_set_scan_dwell_time(vif, param->scan_period) != WIFI_SUCCESS) {
				nrc_usr_print("[%s] Fail to set scan period %u ms\n", __func__, param->scan_period);
				return WIFI_FAIL;
			} else {
				nrc_usr_print("[%s] Success to set scan period %u ms\n", __func__,param->scan_period);
			}
		}
	}

	/* Set rate control */
	if(nrc_wifi_set_rate_control(vif, !!param->rc) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set rate control\n", __func__);
		return WIFI_FAIL;
	}

	/* Set CCA threshold */
	if(nrc_wifi_set_cca_threshold(vif, param->cca_thres) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set cca threshold\n", __func__);
		return WIFI_FAIL;
	}

	if (!init_flag[0] && !init_flag[1]) {
		/* Set default mcs */
		if(nrc_wifi_set_mcs (param->mcs) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set mcs\n", __func__);
			return WIFI_FAIL;
		}

		/* Set guard interval */
		if(nrc_wifi_set_gi(param->gi) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set guard interval\n", __func__);
			return WIFI_FAIL;
		}
	}

	if (wifi_apply_tx_power(vif, param) != WIFI_SUCCESS)
		return WIFI_FAIL;

	init_flag[vif] = true;

	return WIFI_SUCCESS;
}

tWIFI_STATUS wifi_deinit_with_vif(int vif)
{
	if (nrc_wifi_remove_network(vif) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Failed to remove network\n", __func__);
	}

	/* Unregister Wi-Fi Event Handler */
	nrc_wifi_unregister_event_handler(vif, wifi_event_handler);

	init_flag[vif] = false;

	return WIFI_SUCCESS;
}

tWIFI_STATUS wifi_connect_with_vif(int vif, WIFI_CONFIG *param)
{
	tWIFI_STATUS status = WIFI_SUCCESS;

	if (nrc_wifi_get_state(vif) == WIFI_STATE_CONNECTED) {
		//enable or disable fast connect. (if disabled, remove fast connect info in flash only when exit)
		if (nrc_wifi_get_recovered_by_fast_connect(vif) &&
			(param->fast_connect == WIFI_DISABLE_FAST_CONNECT)) {
			nrc_usr_print("[%s] Wi-Fi already connected by fc but fc is disabled now\n", __func__);
			nrc_wifi_set_fast_connect(false);
			if (nrc_wifi_disconnect(0, 5000) != WIFI_SUCCESS) {
				nrc_usr_print ("[%s] Fail for Wi-Fi disconnection \n", __func__);
			}
		} else {
			nrc_usr_print("[%s] Wi-Fi already connected\n", __func__);
			return WIFI_SUCCESS;
		}
	}

	/* Try to connect with ssid and security */
#if !defined(INCLUDE_MEASURE_AIRTIME)
	nrc_usr_print("[%s] Trying Wi-Fi connection to '%s'...\n",__func__, param->ssid);

#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */

	status = nrc_wifi_set_ssid(vif, (char *)param->ssid);

	if (status != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set SSID %d\n", __func__, status);
		return WIFI_FAIL;
	}

	if (strlen((char *)param->bssid) != 0 && strcmp((char *)param->bssid, "00:00:00:00:00:00")!= 0){
		status = nrc_wifi_set_bssid(vif, (char *)param->bssid);

		if (status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set BSSID %d\n", __func__, status);
			return WIFI_FAIL;
		}
	}

	/* Set Non-S1G channel */
	if(param->channel != 0) {
		if (param->bw > 0)
			status = nrc_wifi_set_channel_freq_bw(vif, param->channel, param->bw);
		else
			status = nrc_wifi_set_channel_freq(vif, param->channel);
		if(status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set S1G channel %d\n", __func__, status);
			return WIFI_FAIL;
		}
	}

	if (param->security_mode == WIFI_SEC_WPA2 ) {
		if((strlen((char *)param->pmk)>0) && (param->eap_type == 0)) {
			status = nrc_wifi_set_pmk(vif, (char *)param->pmk);
			if (status != WIFI_SUCCESS) {
				nrc_usr_print("[%s] Fail to set PMK %d\n", __func__, status);
				return WIFI_FAIL;
			}
		} else {
			if(param->eap_type){
				status = nrc_wifi_set_eap_security(vif, (int)param->security_mode, (int)param->eap_type,
							(char *)param->identity, (char *)param->password, 	param->eap_ca_cert,
							param->eap_client_cert, param->eap_private_key, (char *)param->private_key_password);
				if (status != WIFI_SUCCESS) {
					nrc_usr_print("[%s] Fail to set EAP Security %d\n", __func__, status);
					return WIFI_FAIL;
				}
			} else {
				status = nrc_wifi_set_security(vif, (int)param->security_mode, (char *)param->password);
				if (status != WIFI_SUCCESS) {
					nrc_usr_print("[%s] Fail to set Security %d\n", __func__, status);
					return WIFI_FAIL;
				}
			}
		}
	} else if (param->security_mode == WIFI_SEC_WPA3_SAE || param->security_mode == WIFI_SEC_DPP) {
		status = nrc_wifi_set_security(vif, (int)param->security_mode, (char *)param->password);
		if (status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set Security %d\n", __func__, status);
			return WIFI_FAIL;
		}
	} else {
		status = nrc_wifi_set_security(vif, (int)param->security_mode, NULL);
		if (status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set Security %d\n", __func__, status);
			return WIFI_FAIL;
		}
	}

	if (param->security_mode == WIFI_SEC_WPA3_SAE || param->security_mode == WIFI_SEC_DPP) {
		status = nrc_wifi_set_sae_pwe(vif, (int)param->sae_pwe);
		if (status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set sae_pwe %d\n", __func__, status);
			return WIFI_FAIL;
		}
		status = nrc_wifi_set_sae_groups(vif, (char *)param->sae_groups);
		if (status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set sae_groups %d\n", __func__, status);
			return WIFI_FAIL;
		}
	}

	if (param->listen_interval > 0) {
		status = nrc_wifi_set_listen_interval(vif, param->listen_interval);
		if (status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set listen interval %d\n", __func__, status);
			return WIFI_FAIL_CONNECT;
		}
	}

	if (param->scan_mode == WIFI_SCAN_MODE_PASSIVE) {
		status = nrc_wifi_set_passive_scan(true);
		if(status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set passive scan %d\n", __func__, status);
			return WIFI_FAIL;
		}
	}

	nrc_usr_print("[%s] bgscan %s\n", __func__, param->bgscan_enable ? "Enable" : "Disable");
	if (param->bgscan_enable == true) {
		status = nrc_wifi_set_simple_bgscan(vif, param->bgscan_short, param->bgscan_thresh, param->bgscan_long);
		nrc_usr_print("[%s] short %d, thres %d, long %d\n", __func__, param->bgscan_short, param->bgscan_thresh, param->bgscan_long);
		if(status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set bgsscan %d\n", __func__, status);
			return WIFI_FAIL;
		}
	}


	if (param->auth_control == WIFI_ENABLE_AUTH_CONTROL) {
		status = nrc_wifi_set_enable_auth_control(vif, true);
		if(status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set auth. control %d\n", __func__, status);
			return WIFI_FAIL;
		}
		if (nrc_wifi_set_auth_control_ps(param->auth_control_ps_threshold) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set auth control ps threshold(%u)\n",
					__func__, param->auth_control_ps_threshold);
		}
	}

	if (param->fast_connect == WIFI_ENABLE_FAST_CONNECT) {
		status = nrc_wifi_set_fast_connect(true);
		if (status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fast connect unsupported (status %d). Proceeding without fast connect.\n",
					__func__, status);
			param->fast_connect = WIFI_DISABLE_FAST_CONNECT;
		} else {
			nrc_usr_print("[%s] Set fast connect\n", __func__);
		}
	}

	if (param->security_mode == WIFI_SEC_DPP) {
		status = nrc_wifi_set_dpp_configurator(vif, (int)param->dpp_configurator);
		if (status != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set dpp configurator %d\n", __func__, status);
			return WIFI_FAIL;
		}
		nrc_usr_print("[%s] Ready to Push Button\n", __func__);
		return WIFI_SUCCESS;
	}

	/* STA: enable 1M suppression before connecting; effective once associated to a 4/2 AP */
	if (param->bw_4m_2m_prim_loc > -1) {
		if (nrc_wifi_set_bw_4m_2m_prim_loc(param->bw_4m_2m_prim_loc) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set bw_4m_2m_prim_loc\n", __func__);
			return WIFI_FAIL;
		}
		nrc_usr_print("[%s] Set bw_4m_2m_prim_loc %d (STA, no 1M on 4/2 AP)\n", __func__, param->bw_4m_2m_prim_loc);
	}

	status = nrc_wifi_connect(vif, param->conn_timeout);
	if (status != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to Connect %d\n", __func__, status);
		return status;
	}

 	return WIFI_SUCCESS;
}

#define TOP_SCAN_AP_CH_NUM 5

tWIFI_STATUS wifi_start_softap_with_vif(int vif, WIFI_CONFIG *param)
{
	if (nrc_wifi_get_state(vif) >= WIFI_STATE_SOFTAP_START) {
		nrc_usr_print("[%s] SoftAP already started\n", __func__);
		return WIFI_SUCCESS;
	}

	/* FW channel manager provides the boot channel (its own ACS
	 * sweep) and keeps running to switch on interference. It arms here;
	 * the ARMED->RUNNING transition follows the beacon-enable event. */
	if (param->ap_chmgr) {
		uint16_t pick_ch = 0;
		uint8_t pick_bw = 0;
		if (nrc_wifi_softap_start_chmgr(param->cm_profile, (const char *)param->country,
		              (int)param->cm_prefer_bw, (int)param->cm_dwell, &pick_ch, &pick_bw) == WIFI_SUCCESS) {
			param->channel = pick_ch;
			param->bw = pick_bw;
			nrc_usr_print("[%s] CHMGR on: pick S1G_CH=%d BW=%d\n",
			              __func__, (int)param->channel, (int)param->bw);
		} else {
			nrc_usr_print("[%s] CHMGR arm failed (FW w/o channel manager?); "
			              "fixed channel required (ch=%d)\n",
			              __func__, (int)param->channel);
		}
	} else if (param->ap_optimal_channel_enable && param->channel == 0) {
		int pref_bw = (int)param->bw; // bandwidth (0:all or 1/2/4MHz)
		int dwell_time = 100; //dwell time per ch (in ms)
		int ch_count = TOP_SCAN_AP_CH_NUM; //get best ch info
		uint16_t* scan_freq_list =  param->scan_freq_list;
		uint8_t scan_freq_num =  param->scan_freq_num;
		OPT_CH_RESULTS opt_ch_info[TOP_SCAN_AP_CH_NUM];

		nrc_usr_print("[%s] Start ACS scan: dwell=%dms, Top CH=%d, bw=",
					__func__, dwell_time, ch_count);
		if (pref_bw == 0)
			nrc_usr_print("ALL\n");
		else
			nrc_usr_print("%dMHz\n", pref_bw);

		if (nrc_wifi_softap_get_best_ch(pref_bw, dwell_time, opt_ch_info, &ch_count, scan_freq_list, scan_freq_num) == WIFI_SUCCESS) {
			for (int i =0; i < ch_count; i++) {
				nrc_usr_print("Rank %2u: freq=%4u, cca=%3.1f%%, idx=%3u, bw=%u\n", i+1,
					opt_ch_info[i].s1g_freq, opt_ch_info[i].cca/10.0,
					opt_ch_info[i].s1g_ch_idx, opt_ch_info[i].bw);
			}
			param->channel = opt_ch_info[0].s1g_freq;
			param->bw = opt_ch_info[0].bw;
		}
	}

	nrc_usr_print("[%s] Trying to start Soft AP (SSID:%s, S1G_CH:%d , BW:%d)\n", \
			 __func__, (char *)param->ssid,  (int)param->channel,  (int)param->bw);

	if(nrc_wifi_softap_set_conf(vif, (char *)param->ssid, (int)param->channel, (int)param->bw,
			(int)param->security_mode, (char *)param->password, (int)param->sae_pwe) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set sotftap config\n", __func__);
		return WIFI_FAIL;
	}

	if(param->bss_max_idle > 0) {
		uint32_t disassociate_timeout = 0;
		disassociate_timeout = (param->bss_max_idle*param->bss_retry_cnt);
		nrc_usr_print("[%s] bss max idle : %d [sec]\n", __func__, param->bss_max_idle);
		nrc_usr_print("[%s] bss max idle count : %d\n", __func__, param->bss_retry_cnt);
		nrc_usr_print("[%s] Disassociate Timeout : %d [sec]\n", __func__, disassociate_timeout);
		nrc_wifi_softap_set_bss_max_idle(vif, param->bss_max_idle, param->bss_retry_cnt);
	}

	if(nrc_wifi_set_rate_control(vif, (bool)param->rc) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set rate control\n", __func__);
		return WIFI_FAIL;
	}

	if(nrc_wifi_set_mcs (param->mcs) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set mcs\n", __func__);
		return WIFI_FAIL;
	}

	if(nrc_wifi_set_cca_threshold(vif, param->cca_thres) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set cca threshold\n", __func__);
		return WIFI_FAIL;
	}

	if(nrc_wifi_softap_set_ignore_broadcast_ssid(vif, param->ignore_broadcast_ssid) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set hidden ssid\n", __func__);
		return WIFI_FAIL;
	}

	if(nrc_wifi_softap_set_max_num_sta(vif,  param->max_num_sta) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set max_num_sta\n", __func__);
		return WIFI_FAIL;
	}

	if(nrc_wifi_softap_set_beacon_interval(vif, param->bcn_interval) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set bcn_interval %d\n", __func__, param->bcn_interval);
		return WIFI_FAIL;
	}

	if(nrc_wifi_softap_set_dtim_period(vif, param->dtim_period) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set dtim_period %d\n", __func__, param->dtim_period);
		return WIFI_FAIL;
	}

	if (param->auth_control == WIFI_ENABLE_AUTH_CONTROL) {
		if(nrc_wifi_set_enable_auth_control(vif, true) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set auth. control\n", __func__);
			return WIFI_FAIL;
		}
#if defined(NRC_WIFI_AUTH_CONTROL_SLOT)
		/* the application's (wifi_user_config.h), e.g. for a long beacon interval */
		nrc_wifi_set_auth_control_param(NRC_WIFI_AUTH_CONTROL_SLOT, NRC_WIFI_AUTH_CONTROL_TI_MIN,
						NRC_WIFI_AUTH_CONTROL_TI_MAX);
		nrc_wifi_set_auth_control_scale(NRC_WIFI_AUTH_CONTROL_SCALE);
		nrc_usr_print("[%s] auth control: slot %u TU, TI %u..%u BI, scale %u\n", __func__,
			      (unsigned)NRC_WIFI_AUTH_CONTROL_SLOT, (unsigned)NRC_WIFI_AUTH_CONTROL_TI_MIN,
			      (unsigned)NRC_WIFI_AUTH_CONTROL_TI_MAX, (unsigned)NRC_WIFI_AUTH_CONTROL_SCALE);
#else
		nrc_wifi_set_auth_control_param(100, 8, 16); //slot:100, ti_min:8 bi, ti_max:16 bi
		nrc_wifi_set_auth_control_scale(10); // bi* 10
#endif
	}

	if (param->fast_connect == WIFI_ENABLE_FAST_CONNECT) {
		if(nrc_wifi_set_fast_connect(true) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set fast connect\n", __func__);
			return WIFI_FAIL;
		} else {
			nrc_usr_print("[%s] Set fast connect\n", __func__);
		}
	}

	if (param->loc_1m_prim_ch > -1) {
		if (param->bw == WIFI_1M || param->loc_1m_prim_ch > 3 || (param->bw == WIFI_2M && param->loc_1m_prim_ch > 2) ||
			nrc_wifi_softap_set_loc_1m_prim_ch(param->loc_1m_prim_ch ) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set location of 1m primary channel\n", __func__);
			return WIFI_FAIL;
		} else {
			nrc_usr_print("[%s] Set location of 1m primary ch %d\n", __func__, param->loc_1m_prim_ch);
		}
	}

	if (wifi_apply_tx_power(vif, param) != WIFI_SUCCESS)
		return WIFI_FAIL;

	if (param->bw_4m_2m_prim_loc > -1) {
		if (param->bw != WIFI_4M ||
			nrc_wifi_set_bw_4m_2m_prim_loc(param->bw_4m_2m_prim_loc) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set bw_4m_2m_prim_loc (needs 4M BW)\n", __func__);
			return WIFI_FAIL;
		} else {
			nrc_usr_print("[%s] Set bw_4m_2m_prim_loc %d (4/2, no 1M)\n", __func__, param->bw_4m_2m_prim_loc);
		}
	}

	if(nrc_wifi_softap_start(vif) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to start sotftap\n", __func__);
		return WIFI_FAIL_SOFTAP;
	}

	if(nrc_wifi_softap_set_short_beacon(vif, param->short_beacon) != WIFI_SUCCESS) {
		nrc_usr_print("[%s] Fail to set short_beacon_enable %d\n", __func__, param->short_beacon);
		return WIFI_FAIL;
	}

	if (param->security_mode == WIFI_SEC_DPP) {
		if (nrc_wifi_set_dpp_configurator(vif, (int)param->dpp_configurator) != WIFI_SUCCESS) {
			nrc_usr_print("[%s] Fail to set dpp configurator %d\n", __func__);
			return WIFI_FAIL;
		}
	}

	return WIFI_SUCCESS;
}

tWIFI_STATUS wifi_init(WIFI_CONFIG *param)
{
	return wifi_init_with_vif(0, param);
}

tWIFI_STATUS wifi_deinit(void)
{
	return wifi_deinit_with_vif(0);
}

tWIFI_STATUS wifi_connect(WIFI_CONFIG *param)
{
	return wifi_connect_with_vif(0, param);
}

tWIFI_STATUS wifi_start_softap(WIFI_CONFIG *param)
{
	return wifi_start_softap_with_vif(0, param);
}

#if defined(SUPPORT_LWIP)
nrc_err_t nrc_wait_for_ip(int vif, uint32_t timeout)
{
	int ip_retry_check = 0;
	while (1) {
		ip_retry_check++;
		if (nrc_wifi_get_state(vif) == WIFI_STATE_DISCONNECTED) {
			return NRC_FAIL;
		}

		if (nrc_addr_get_state(vif) == NET_ADDR_SET) {
			struct netif *interface = nrc_netif_get_by_idx(vif);
			nrc_usr_print("[%s] IP ...\n",__func__);
			nrc_usr_print("IP4 : %s\n", ipaddr_ntoa(&interface->ip_addr));
			nrc_usr_print("Netmask : %s\n", ipaddr_ntoa(&interface->netmask));
			nrc_usr_print("Gateway : %s\n", ipaddr_ntoa(&interface->gw));
			break;
		} else {
			nrc_usr_print("[%s] Waiting for IP to be assigned (%d)...\n", __func__, ip_retry_check);
		}

		if (timeout > 0) {
			if (ip_retry_check >= timeout) {
				nrc_usr_print("[%s] Failed to receive IP.\n", __func__);
				return NRC_FAIL;
			}
		}
		_delay_ms(1000);
	}

	return NRC_SUCCESS;
}
#endif /* SUPPORT_LWIP */
