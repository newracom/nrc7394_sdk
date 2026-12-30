#include "lwip/sys.h"
#include "lwip/tcpip.h"
#include "lwip/dhcp.h"
#include "lwip/sockets.h"
#include "lwip/dns.h"
#include "lwip/mem.h"
#include "lwip/etharp.h"
#include "lwip/ip.h"
#include "netif/ethernet.h"
#include "lwip/apps/sntp.h"
#include "netif/wlif.h"
#include <string.h>
#if LWIP_IPV6
#include "lwip/nd6.h"
#endif
#if LWIP_IPV4 && LWIP_DHCPS
#include "dhcpserver/dhcpserver.h"
#endif /* LWIP_IPV4 && LWIP_DHCPS */
#include "nrc_lwip.h"
#if LWIP_DNS && LWIP_DHCPS
#include "captdns.h"
#endif
#include "drv_rtc.h"
#include "lmac_stats.h"
#include "nrc_eth_if.h"

#include "standalone.h"

#ifdef INCLUDE_WIREGUARD
extern struct netif wg_netif;
#endif

#ifdef SUPPORT_ETHERNET_ACCESSPOINT
#include "nrc_eth_if.h"
extern struct netif eth_netif;
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */
#if LWIP_BRIDGE
#include "netif/bridgeif.h"
struct netif br_netif;
bridgeif_initdata_t bridge_data;
#endif /* LWIP_BRIDGE */
struct netif* nrc_netif[MAX_IF];
static char g_lwip_hostname[NRC_LWIP_HOSTNAME_MAX_LEN] = "lwip";
char* hostname = g_lwip_hostname;
bool default_hostname;
static bool dhcpc_start_flag[END_INTERFACE] = {0, };
struct ip_info ipinfo[END_INTERFACE];

u8_t wifi_mode;

#define NETIF_ADDRS &ipaddr, &netmask, &gw

#define DEFAULT_NET_IF WLAN0_INTERFACE

typedef struct wifi_ip_mode
{
	uint8_t dhcp_enabled : 1;		/* 0: Static IP, 1:Dynamic IP */
	uint8_t dhcp_running : 1;		/* DHCP running status */
	uint8_t role :2;			/* 0: STA, 1:AP */
	struct ip_info ip_info;
}wifi_ip_mode_t;

wifi_ip_mode_t s_wifi_ip_mode[END_INTERFACE];

static const char *module_name()
{
	return "net: ";
}

struct netif * nrc_netif_get_by_idx(uint8_t idx)
{
	if(idx == WLAN0_INTERFACE){
		return nrc_netif[0];
	} else if(idx == WLAN1_INTERFACE){
		return nrc_netif[1];
#if LWIP_BRIDGE
	} else if(idx == BRIDGE_INTERFACE){
		return &br_netif;
#endif /* LWIP_BRIDGE */
#ifdef SUPPORT_ETHERNET_ACCESSPOINT
	} else if(idx == ETHERNET_INTERFACE){
		return &eth_netif;
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */
	} else{
		return NULL;
	}
}

int nrc_idx_get_by_name(char *argv)
{
	if (strcmp(argv, "wlan0") == 0) {
		return WLAN0_INTERFACE;
	} else if (strcmp(argv, "wlan1") == 0) {
		return WLAN1_INTERFACE;
#ifdef SUPPORT_ETHERNET_ACCESSPOINT
	} else if (strcmp(argv, "eth") == 0) {
		return ETHERNET_INTERFACE;
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */
#if LWIP_BRIDGE
	} else if (strcmp(argv, "br") == 0) {
		return BRIDGE_INTERFACE;
#endif /* LWIP_BRIDGE */
	} else {
		return -1;
	}
}

struct netif* nrc_netif_get_by_name(const char* ifname)
{
	int idx = nrc_idx_get_by_name((char *)ifname);
	return (idx >= 0) ? nrc_netif_get_by_idx(idx) : NULL;
}

bool nrc_lwip_set_hostname(const char *name)
{
	size_t len;

	if (!name || name[0] == '\0')
		return false;

	len = strlen(name);
	if (len >= sizeof(g_lwip_hostname))
		return false;

	memcpy(g_lwip_hostname, name, len + 1u);
	hostname = g_lwip_hostname;

#if LWIP_NETIF_HOSTNAME
	netif_set_hostname(nrc_netif[0], g_lwip_hostname);
	netif_set_hostname(nrc_netif[1], g_lwip_hostname);
#if LWIP_BRIDGE
	netif_set_hostname(&br_netif, g_lwip_hostname);
#endif
#endif
	return true;
}

const char *nrc_lwip_get_hostname(void)
{
	return g_lwip_hostname;
}

int nrc_is_local_mac(uint8_t *addr)
{
	int i = 0;

	for(i = 0; i < END_INTERFACE; i++){
		struct netif *netif = nrc_netif_get_by_idx(i);
		if ((os_memcmp(netif->hwaddr, addr, 6) == 0))
			return i;
	}
	return -1;
}

static SemaphoreHandle_t ip_update_mutex = NULL;
static StaticSemaphore_t ip_update_mutex_buf;

int netif_ip_update(struct netif *netif)
{
	ip_recovery_t *config = system_recovery_wifi_ip_get();
	int config_size = sizeof(ip_recovery_t);
	int ret;

#if defined(INCLUDE_FAST_CONNECT)
	if (!system_modem_api_get_fc()) {
		return -1;
	}
#endif

	if (system_recovery_wifi_ip_get_in_recovery()) {
		return 0;
	}

	if (config == NULL) {
		LWIP_DEBUGF(DHCP_DEBUG | LWIP_DBG_TRACE,
				("netif_ip_update: config is NULL\n"));
		return -1;
	}

	if (!ip_update_mutex) {
		/* static: cannot fail under heap pressure; created once even if two
		 * callers race here */
		taskENTER_CRITICAL();
		if (!ip_update_mutex)
			ip_update_mutex = xSemaphoreCreateMutexStatic(&ip_update_mutex_buf);
		taskEXIT_CRITICAL();
	}
	xSemaphoreTake(ip_update_mutex, portMAX_DELAY);

	/* Sorry, multi netif is not supported */
	if (config->valid && netif->num != config->net_id) {
		ret = -1;
		goto out;
	}

	if (ip_addr_isany(netif_ip_addr4(netif)) ||
		ip_addr_isany(netif_ip_netmask4(netif)) ||
		ip_addr_isany(netif_ip_gw4(netif))) {
#if defined(INCLUDE_FAST_CONNECT)
		if (!system_modem_api_write_fc_ip(true)) {
			I(TT_NET, "%s%d Failed to clear IP\n", module_name(), netif->num);
			ret = -1;
			goto out;
		}
#endif
		ret = 0;
		goto out;
	}

	/* Fill IP config */
	{
		uint32_t new_ip = ip_addr_get_ip4_u32(netif_ip_addr4(netif));
		uint32_t new_netmask = ip_addr_get_ip4_u32(netif_ip_netmask4(netif));
		uint32_t new_gw = ip_addr_get_ip4_u32(netif_ip_gw4(netif));
		uint8_t new_dhcps = (dhcps_get_interface() == netif);
		uint32_t new_lease_time = new_dhcps ? wifi_softap_get_dhcps_lease_time() : config->lease_time;

		/* A DHCP lease renewal that keeps the same address hits this on
		 * every renewal for as long as the device is up - skip the flash
		 * rewrite when nothing actually changed from what's already there. */
		bool unchanged = config->valid && config->net_id == netif->num &&
			config->ip_addr == new_ip && config->netmask == new_netmask &&
			config->gw == new_gw && config->dhcps == new_dhcps &&
			config->lease_time == new_lease_time;

		config->ip_addr = new_ip;
		config->netmask = new_netmask;
		config->gw = new_gw;
		config->dhcps = new_dhcps;
		config->lease_time = new_lease_time;
		config->net_id = netif->num;
		config->valid = 1;

		if (unchanged) {
			ret = config_size;
			goto out;
		}
	}

#if defined(INCLUDE_FAST_CONNECT)
	if (!system_modem_api_write_fc_ip(false)) {
		I(TT_NET, "%s%d Failed to flash IP\n", module_name(), netif->num);
		/* Write failed - invalidate so the next call retries instead of matching this stale RAM copy. */
		config->valid = 0;
		ret = -1;
		goto out;
	}
#endif

	I(TT_NET, "%s%d %sIP(%s) retention updated(%dB)\n", module_name(), netif->num,
		config->dhcps ? "DHCP server " : "",
		ipaddr_ntoa(netif_ip_addr4(netif)), config_size);
	ret = config_size;
out:
	xSemaphoreGive(ip_update_mutex);
	return ret;
}

int netif_ip_recovery(struct netif *netif)
{
	ip_recovery_t *config = system_recovery_wifi_ip_get();
	struct ip_info ipinfo;

#if defined(INCLUDE_FAST_CONNECT)
	if (!system_modem_api_get_recovered_by_fc(netif->num)) {
		return -1;
	}
#endif

	LWIP_ERROR("netif_ip_recovery: config is null", config != NULL, return -1);

	if (!config->valid || config->net_id != netif->num) {
		return -1;
	}

	system_recovery_wifi_ip_set_in_recovery(true);

	ip_addr_set_ip4_u32(&ipinfo.ip, config->ip_addr);
	ip_addr_set_ip4_u32(&ipinfo.netmask, config->netmask);
	ip_addr_set_ip4_u32(&ipinfo.gw, config->gw);

	if (config->dhcps) {
		/* DHCP server */
#if LWIP_DHCPS
		netif_set_addr(netif, ip_2_ip4(&ipinfo.ip),
			ip_2_ip4(&ipinfo.netmask), ip_2_ip4(&ipinfo.gw));
#if LWIP_DNS
		captdnsInit(netif);
#endif
		dhcps_start(&ipinfo, netif);
		if(config->lease_time > 0)
			wifi_softap_set_dhcps_lease_time(config->lease_time);

		/* dhcps_add_client() takes coarse-timer ticks, not minutes. */
		u32_t lease_timer = (wifi_softap_get_dhcps_lease_time() * 60) /
				DHCPS_COARSE_TIMER_SECS;

		for (int i = 0; i < MAX_RECOVERY_STA; i++) {
			recovery_peer_config_t *peer = system_recovery_wifi_ip_get_peer(i);
			ip4_addr_t ipaddr;
			if (peer == NULL || peer->ipaddr == 0 || peer->ipaddr == UINT32_MAX)
				continue;
			ip4_addr_set_u32(&ipaddr, peer->ipaddr);

			int locked = sys_core_lock();	/* the server runs already */
			list_node *client = dhcps_add_client(peer->ipaddr, peer->mac, lease_timer);
			sys_core_unlock(locked);
			if (!client) {
				E(TT_NET, "Failed to add DHCP client["MACSTR"] IP(%s)\n",
					MAC2STR(peer->mac), ip4addr_ntoa(&ipaddr));
			} else {
				I(TT_NET, "Client["MACSTR"] IP(%s) recorvered\n",
					MAC2STR(peer->mac), ip4addr_ntoa(&ipaddr));
			}
		}
#endif
	} else {
		netif_set_addr(netif, ip_2_ip4(&ipinfo.ip),
			ip_2_ip4(&ipinfo.netmask), ip_2_ip4(&ipinfo.gw));
		wifi_set_dns_server(NULL, NULL);
	}

	CPA("IP:%s\n", ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&netif->ip_addr)));
	CPA("Gateway:%s\n",ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&netif->gw)));
	CPA("Netmask:%s\n", ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&netif->netmask)));
	I(TT_NET, "%s%d IP recovered\n", module_name(), netif->num);

	/* ARP entries */
	for (int i = 0; i < MAX_RECOVERY_STA; i++) {
		recovery_peer_config_t *peer = system_recovery_wifi_ip_get_peer(i);
		err_t err = ERR_OK;
		ip4_addr_t adrs;
		struct eth_addr ethaddr;
		if (peer == NULL || peer->ipaddr == 0)
			continue;

		if (peer->ipaddr != UINT32_MAX) {
			adrs.addr = peer->ipaddr;
			memcpy(ethaddr.addr, peer->mac, ETH_HWADDR_LEN);
			err = etharp_add_static_entry(&adrs, &ethaddr);
			I(TT_NET, "%s%d ARP(%s,"MACSTR") %s\n", module_name(), netif->num,
				ip4addr_ntoa(&adrs), MAC2STR(peer->mac),
				err == ERR_OK ? "recovered" : "failed");
		}

		if (nrc_update_route_by_aid(peer->net_id, peer->aid, peer->mac)) {
			I(TT_NET, "%s%d Route(%d,"MACSTR") recovered\n", module_name(),
				netif->num, peer->aid, MAC2STR(peer->mac));
		}
	}

	system_recovery_wifi_ip_set_in_recovery(false);

	return 0;
}

int static_run(int vif)
{
	if (vif >= MAX_IF) {
		E(TT_NET, "%s%d incorrect vif\n",
			module_name(), vif);
		return -1;
	}
	I(TT_NET, "%s%d static_run\n",
		module_name(), vif);

	if (set_standalone_hook_static(vif) == 0)
		return 0;

	return 0;
}

#if LWIP_IPV4
/*
 * JIRA#IS-1140: the address each netif last held, requested again (option 50
 * in DHCPDISCOVER, see LWIP_HOOK_DHCP_APPEND_OPTIONS) so a node that rejoins
 * after its server rebooted keeps it instead of taking one from the start of
 * the pool that a node in a not yet reconnected branch still uses.
 */
static ip4_addr_t s_dhcp_last_ip[8];

static void nrc_dhcp_remember_ip(struct netif *netif)
{
	if (netif && !ip4_addr_isany_val(*netif_ip4_addr(netif)))
		ip4_addr_copy(s_dhcp_last_ip[netif->num & 7], *netif_ip4_addr(netif));
}

/* The address turned out to be taken (e.g. an ARP conflict): do not ask for it again */
void nrc_dhcp_forget_last_ip(struct netif *netif)
{
	if (netif)
		ip4_addr_set_zero(&s_dhcp_last_ip[netif->num & 7]);
}

uint32_t nrc_dhcp_requested_ip(struct netif *netif, uint8_t msg_type)
{
	if (!netif || msg_type != DHCPDISCOVER)
		return 0;
	return ip4_addr_get_u32(&s_dhcp_last_ip[netif->num & 7]);
}
#endif /* LWIP_IPV4 */

#if LWIP_IPV4 && LWIP_DHCP
int dhcp_run(int vif)
{
	if (vif >= END_INTERFACE) {
		E(TT_NET, "%s%d incorrect vif\n",
			module_name(), vif);
		return -1;
	}
	I(TT_NET, "%s%d dhcp_run\n",
		module_name(), vif);

	if(vif < END_INTERFACE){
		if (set_standalone_hook_dhcp(vif) == 0)
			return 0;
	}

	wifi_station_dhcpc_start(vif);

	return 0;
}

static int _wifi_dhcpc_start(int vif, dhcp_event_handler_t event_handler)
{
	struct netif *target_if;
	char if_name[6];
	err_t result;
	int locked;

	switch (vif) {
#ifdef SUPPORT_ETHERNET_ACCESSPOINT
		case ETHERNET_INTERFACE:
#if LWIP_BRIDGE
			if (nrc_eth_get_network_mode() == NRC_NETWORK_MODE_BRIDGE) {
				target_if = &br_netif;
				break;
			}
#endif /* LWIP_BRIDGE */
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */

		case WLAN0_INTERFACE:
		case WLAN1_INTERFACE:
			target_if = nrc_netif_get_by_idx(vif);
			break;

		case BRIDGE_INTERFACE:
			target_if = &br_netif;
			break;

		default:
			E(TT_NET, "%sinvalid vif (%d\n", module_name(), vif);
			return -EINVAL;
	}

	/* DHCP runs in the tcpip thread too: change it only under the core lock */
	locked = sys_core_lock();
	nrc_dhcp_remember_ip(target_if);
	if(wifi_dhcpc_status(vif)){
		dhcp_stop(target_if);
		dhcp_cleanup(target_if);
		dhcpc_start_flag[vif] = false;

		ip_addr_set_zero(&target_if->ip_addr);
		ip_addr_set_zero(&target_if->netmask);
		ip_addr_set_zero(&target_if->gw);

		sys_core_unlock(locked);
		netif_ip_update(target_if);	/* may write flash */
		locked = sys_core_lock();
	}

	result = dhcp_start(target_if);

#if defined(LWIP_DHCP_EVENT) && (LWIP_DHCP_EVENT == 1)
	if (result == ERR_OK && event_handler)
		dhcp_event_enable(target_if, event_handler);
#endif

	dhcpc_start_flag[vif] = !result;
	sys_core_unlock(locked);

	if (vif == BRIDGE_INTERFACE)
		snprintf(if_name, sizeof(if_name), "br");
	else
		snprintf(if_name, sizeof(if_name), "wlan%d", vif);

	I(TT_NET, "%s%s dhcp client start, flag:%d\n", module_name(), if_name, dhcpc_start_flag[vif]);

    return result != ERR_OK ? -1 : 0;
}

int wifi_dhcpc_start(int vif)
{
	return _wifi_dhcpc_start(vif, NULL);
}

int wifi_dhcpc_start_with_event (int vif, dhcp_event_handler_t event_handler)
{
	return _wifi_dhcpc_start(vif, event_handler);
}

int wifi_dhcpc_stop(int vif)
{
	struct netif *target_if;
	char if_name[6];
	int locked;

	switch (vif) {
#ifdef SUPPORT_ETHERNET_ACCESSPOINT
		case ETHERNET_INTERFACE:
#if LWIP_BRIDGE
			if (nrc_eth_get_network_mode() == NRC_NETWORK_MODE_BRIDGE) {
				target_if = &br_netif;
				break;
			}
#endif /* LWIP_BRIDGE */
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */

		case WLAN0_INTERFACE:
		case WLAN1_INTERFACE:
			target_if = nrc_netif_get_by_idx(vif);
			break;

		case BRIDGE_INTERFACE:
			target_if = &br_netif;
			break;

		default:
			E(TT_NET, "%sinvalid vif (%d\n", module_name(), vif);
			return -EINVAL;
	}

	locked = sys_core_lock();
#if defined(LWIP_DHCP_EVENT) && (LWIP_DHCP_EVENT == 1)
	dhcp_event_disable(target_if);
#endif
	nrc_dhcp_remember_ip(target_if);
	dhcp_stop(target_if);
	dhcp_cleanup(target_if);
	dhcpc_start_flag[vif] = false;
	sys_core_unlock(locked);

	netif_ip_update(target_if);

	if (vif == BRIDGE_INTERFACE)
		snprintf(if_name, sizeof(if_name), "br");
	else
		snprintf(if_name, sizeof(if_name), "wlan%d", vif);

	I(TT_NET, "%s%s dhcp client stop\n", module_name(), if_name);

	return 0;
}

int wifi_dhcpc_get_lease_time(int vif)
{
	struct dhcp *dhcp_data = NULL;
	struct netif *target_if;

	switch (vif) {
#ifdef SUPPORT_ETHERNET_ACCESSPOINT
		case ETHERNET_INTERFACE:
#if LWIP_BRIDGE
			if (nrc_eth_get_network_mode() == NRC_NETWORK_MODE_BRIDGE) {
				target_if = &br_netif;
				break;
			}
#endif /* LWIP_BRIDGE */
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */

		case WLAN0_INTERFACE:
		case WLAN1_INTERFACE:
			target_if = nrc_netif_get_by_idx(vif);
			break;

		case BRIDGE_INTERFACE:
			target_if = &br_netif;
			break;

		default:
			E(TT_NET, "%sinvalid vif (%d\n", module_name(), vif);
			return -EINVAL;
	}

	dhcp_data = netif_dhcp_data(target_if);

	if (dhcp_data) {
		return dhcp_data->offered_t0_lease;
	} else {
		return -EINVAL;
	}
}

int wifi_dhcpc_status(int vif)
{
	if (vif >= END_INTERFACE)
		return -EINVAL;

    return dhcpc_start_flag[vif] ? 1 : 0;
}

int wifi_station_dhcpc_start(int vif)
{
	return wifi_dhcpc_start(vif);
}

int wifi_station_dhcpc_stop(int vif)
{
	return wifi_dhcpc_stop(vif);
}

int wifi_station_dhcpc_status(int vif)
{
	return wifi_dhcpc_status(vif);
}

int wifi_bridge_dhcpc_start(void)
{
	return wifi_dhcpc_start(BRIDGE_INTERFACE);
}

int wifi_bridge_dhcpc_stop(void)
{
	return wifi_dhcpc_stop(BRIDGE_INTERFACE);
}

int wifi_bridge_dhcpc_status(void)
{
	return wifi_dhcpc_status(BRIDGE_INTERFACE);
}

#endif /* LWIP_IPV4 && LWIP_DHCP */

void reset_ip_address(int vif)
{
	int i;
	int locked;
	struct netif *netif = nrc_netif_get_by_idx(vif);
	I(TT_NET, "%s%d reset_ip_address after disassociation\n",
		module_name(), vif);
	locked = sys_core_lock();
#if LWIP_IPV4
	nrc_dhcp_remember_ip(netif);
	dhcp_stop(netif);
	dhcp_cleanup(netif);
	dhcpc_start_flag[vif] = false;
	ip_addr_set_zero(&netif->ip_addr);
	ip_addr_set_zero(&netif->netmask);
	ip_addr_set_zero(&netif->gw);
#endif /* LWIP_IPV4 */

#if LWIP_IPV6
	for (i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
		ip_addr_set_zero_ip6(&netif->ip6_addr[i]);
		netif->ip6_addr_state[i] = IP6_ADDR_INVALID;
#if LWIP_IPV6_ADDRESS_LIFETIMES
		netif->ip6_addr_valid_life[i] = IP6_ADDR_LIFE_STATIC;
		netif->ip6_addr_pref_life[i] = IP6_ADDR_LIFE_STATIC;
#endif /* LWIP_IPV6_ADDRESS_LIFETIMES */
	}
#endif
	sys_core_unlock(locked);

	netif_ip_update(netif);
}

bool wifi_get_ip_address(int vif_id, char **ip_addr)
{
	struct netif *target_if = NULL;

#if LWIP_IPV4
	if ((vif_id != 0) && (vif_id != 1))
		return false;

	if (!ip_addr)
		return false;

	target_if = (netif_is_up(&br_netif)) ? &br_netif : nrc_netif[vif_id];

#ifdef SUPPORT_ETHERNET_ACCESSPOINT
#if LWIP_BRIDGE
	if (nrc_eth_get_network_mode() == NRC_NETWORK_MODE_BRIDGE)
		target_if = &br_netif;
#endif /* LWIP_BRIDGE */
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */
	*ip_addr = ip4addr_ntoa(netif_ip4_addr(target_if));
	return true;
#else
	return false;
#endif /* LWIP_IPV4 */
}

bool wifi_get_dns_address(int vif_id, char **dns1_addr, char **dns2_addr)
{
#if LWIP_IPV4
	ip_addr_t *dnsserver1, *dnsserver2 = NULL;

	if ((vif_id != 0) && (vif_id != 1))
		return false;

	if (!dns1_addr || !dns2_addr)
		return false;

	dnsserver1 = (ip_addr_t *)dns_getserver(0);
	dnsserver2 = (ip_addr_t *)dns_getserver(1);

	{
		static char dns1_buf[IP4ADDR_STRLEN_MAX];
		static char dns2_buf[IP4ADDR_STRLEN_MAX];
		ip4addr_ntoa_r((const ip4_addr_t *)ip_2_ip4(dnsserver1), dns1_buf, sizeof(dns1_buf));
		ip4addr_ntoa_r((const ip4_addr_t *)ip_2_ip4(dnsserver2), dns2_buf, sizeof(dns2_buf));
		*dns1_addr = dns1_buf;
		*dns2_addr = dns2_buf;
	}

	return true;
#else
	return false;
#endif /* LWIP_IPV4 */
}

void ifconfig_help_display(void)
{
	CPA("Usage:\n");
	CPA("   ifconfig <interface> <address> [-n <netmask>] [-g <gateway>] [-m <mtu>] [-d <dns1 dns2>]\n");
}

typedef enum {
	IFCONFIG_WIFI_INACTIVE,
	IFCONFIG_WIFI_STATION,
	IFCONFIG_WIFI_SOFTAP,
} ifconfig_wifi_role_t;

static ifconfig_wifi_role_t ifconfig_wifi_role(int vif_id,
		struct nrc_wpa_if **wpa_if)
{
	struct nrc_wpa_if *intf = wpa_driver_get_interface(vif_id);

	if (wpa_if)
		*wpa_if = intf;
	if (intf && intf->is_ap)
		return IFCONFIG_WIFI_SOFTAP;
	if (intf && intf->associated)
		return IFCONFIG_WIFI_STATION;
	if (system_modem_api_is_ap(vif_id))
		return IFCONFIG_WIFI_SOFTAP;
	if (system_modem_api_is_sta(vif_id))
		return IFCONFIG_WIFI_STATION;
	return IFCONFIG_WIFI_INACTIVE;
}

static const char *ifconfig_wifi_security_name(uint32_t key_mgmt)
{
	switch (key_mgmt) {
	case WPA_KEY_MGMT_NONE:
		return "OPEN";
	case WPA_KEY_MGMT_PSK:
		return "WPA2";
	case WPA_KEY_MGMT_OWE:
		return "WPA3-OWE";
	case WPA_KEY_MGMT_SAE:
		return "WPA3-SAE";
	case WPA_KEY_MGMT_DPP:
		return "DPP";
	default:
		return "unknown";
	}
}

static uint8_t ifconfig_wifi_bandwidth(void)
{
	switch (system_modem_api_get_channel_width()) {
	case BW_1M:
		return 1;
	case BW_2M:
		return 2;
	case BW_4M:
		return 4;
	default:
		return 0;
	}
}

static bool ifconfig_wifi_signal(int vif_id, int8_t *rssi, uint8_t *snr)
{
	struct lmac_stats *lmac_stats;
	unsigned long flags;
	uint32_t snr_count;
	uint32_t snr_total;
	int8_t rssi_avg;
	int8_t rssi_last;

	if (!rssi || !snr ||
			!system_api_get_rssi(vif_id, &rssi_avg, &rssi_last))
		return false;

	lmac_stats = stats();
	flags = system_irq_save();
	snr_count = lmac_stats->m_rx_cnt;
	snr_total = lmac_stats->m_rx_avg_snr;
	system_irq_restore(flags);
	if (snr_count == 0 || snr_total / snr_count > 255)
		return false;

	*rssi = rssi_last;
	*snr = (uint8_t)(snr_total / snr_count);
	return true;
}

static void ifconfig_display_wifi_details(int vif_id, bool link_up)
{
	struct nrc_wpa_if *intf = NULL;
	ifconfig_wifi_role_t role = ifconfig_wifi_role(vif_id, &intf);

	if (role == IFCONFIG_WIFI_INACTIVE) {
		CPA("\twifi role:Inactive\n");
		return;
	}

	if (role == IFCONFIG_WIFI_STATION) {
		char ssid[sizeof(intf->bss.ssid) + 1] = {0};
		size_t ssid_len;
		int8_t rssi;
		uint8_t snr;

		CPA("\twifi role:Station");
		if (!link_up || !intf || !intf->associated) {
			CPA(" associated:no\n");
			return;
		}

		ssid_len = MIN((size_t)intf->bss.ssid_len, sizeof(ssid) - 1);
		memcpy(ssid, intf->bss.ssid, ssid_len);
		ssid[ssid_len] = '\0';
		CPA(" ssid:\"%s\" security:%s\n", ssid,
			ifconfig_wifi_security_name(intf->key_mgmt));
		CPA("\t     bssid:" MACSTR " channel:%u freq:%u.%uMHz bw:%uMHz",
			MAC2STR(intf->bss.bssid),
			system_modem_api_get_current_channel_number(),
			lmac_get_frequency(vif_id) / 10,
			lmac_get_frequency(vif_id) % 10,
			ifconfig_wifi_bandwidth());
		if (ifconfig_wifi_signal(vif_id, &rssi, &snr))
			CPA(" rssi:%ddBm snr:%udB", rssi, snr);
		CPA(" mcs:tx%u/rx%u", system_modem_api_get_tx_mcs(vif_id),
			system_modem_api_get_rx_mcs(vif_id));
		CPA("\n");
	} else {
		CPA("\twifi role:SoftAP");
		if (intf && intf->bss.ssid_len > 0) {
			char ssid[sizeof(intf->bss.ssid) + 1] = {0};
			size_t ssid_len = MIN((size_t)intf->bss.ssid_len,
				sizeof(ssid) - 1);

			memcpy(ssid, intf->bss.ssid, ssid_len);
			ssid[ssid_len] = '\0';
			CPA(" ssid:\"%s\" security:%s", ssid,
				ifconfig_wifi_security_name(intf->key_mgmt));
		}
		CPA("\n\t     freq:%u.%uMHz bw:%uMHz stations:%u\n",
			lmac_get_frequency(vif_id) / 10,
			lmac_get_frequency(vif_id) % 10,
			ifconfig_wifi_bandwidth(),
			system_modem_api_ap_get_num_sta(vif_id));
	}
}

bool ifconfig_display(WIFI_INTERFACE if_index)
{
	struct netif *netif = nrc_netif_get_by_idx(if_index);
	const char *dhcpc_state = "off";
	bool link_up;

	if(netif == NULL){
		CPA("[%s] invlid if_index:%d\n", __func__, if_index);
		return false;
	}

	if (if_index < END_INTERFACE && dhcpc_start_flag[if_index]) {
		dhcpc_state = dhcp_supplied_address(netif) ? "bound" : "requesting";
	}

	link_up = netif_is_link_up(netif);
	if (if_index == WLAN0_INTERFACE || if_index == WLAN1_INTERFACE) {
		struct nrc_wpa_if *intf = NULL;
		ifconfig_wifi_role_t role = ifconfig_wifi_role(if_index, &intf);

		/* The lwIP link flag is set during WLAN netif initialization. */
		link_up = role == IFCONFIG_WIFI_SOFTAP ||
			(role == IFCONFIG_WIFI_STATION && intf && intf->associated);
	}

	if(if_index == WLAN0_INTERFACE || if_index == WLAN1_INTERFACE){
		CPA("wlan%d\t", if_index);
#if LWIP_BRIDGE
	} else if(if_index == BRIDGE_INTERFACE && netif_is_up(&br_netif)){
		CPA("br\t");
#endif /* LWIP_BRIDGE */
#ifdef SUPPORT_ETHERNET_ACCESSPOINT
	} else if(if_index == ETHERNET_INTERFACE){
		CPA("eth\t");
#endif
	}

	CPA("HWaddr ");
	CPA(MAC_STR,MAC_VALUE(netif->hwaddr) );
	CPA("   MTU:%d   state:%s   link:%s   dhcpc:%s\n", netif->mtu,
		netif_is_up(netif) ? "UP" : "DOWN",
		link_up ? "UP" : "DOWN", dhcpc_state);
	if (if_index == WLAN0_INTERFACE || if_index == WLAN1_INTERFACE)
		ifconfig_display_wifi_details(if_index, link_up);
#if LWIP_IPV4
	CPA("\tinet:");
	ip_addr_debug_print_val(LWIP_DBG_ON, (netif->ip_addr));
	CPA("\tnetmask:");
	ip_addr_debug_print_val(LWIP_DBG_ON, (netif->netmask));
	CPA("\tgateway:");
	ip_addr_debug_print_val(LWIP_DBG_ON, (netif->gw));
	CPA("\n");
#if !defined(NRC7292)
	{
		ip_addr_t *dnsserver1, *dnsserver2;
		bool dns_available = false;

		dnsserver1 = (ip_addr_t *)dns_getserver(0);
		if (!ip_addr_isany(dnsserver1)) {
			CPA("\tdns1:");
			ip_addr_debug_print_val(LWIP_DBG_ON, (*dnsserver1));
			dns_available = true;
		}
		dnsserver2 = (ip_addr_t *)dns_getserver(1);
		if (!ip_addr_isany(dnsserver2)) {
			CPA("\tdns2:");
			ip_addr_debug_print_val(LWIP_DBG_ON, (*dnsserver2));
			dns_available = true;
		}
		if (dns_available)
			CPA("\n");
	}
#endif
#endif /* LWIP_IPV4 */
#if LWIP_IPV6
	for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
		CPA("\tinet6: %s/0x%"X8_F"\n", ip6addr_ntoa(netif_ip6_addr(netif, i)),
			netif_ip6_addr_state(netif, i));
	}
#endif
	CPA("\n");
	return true;
}

#ifdef INCLUDE_WIREGUARD
bool ifconfig_display_wg(struct netif *netif)
{
	if(netif == NULL){
		return false;
	}

	CPA("wg\t");


	CPA("HWaddr ");
	CPA(MAC_STR,MAC_VALUE(netif->hwaddr) );
	CPA("   MTU:%d\n", netif->mtu);
#if LWIP_IPV4
	CPA("\tinet:");
	ip_addr_debug_print_val(LWIP_DBG_ON, (netif->ip_addr));
	CPA("\tnetmask:");
	ip_addr_debug_print_val(LWIP_DBG_ON, (netif->netmask));
	CPA("\tgateway:");
	ip_addr_debug_print_val(LWIP_DBG_ON, (netif->gw));
	CPA("\n");
#endif /* LWIP_IPV4 */
#if LWIP_IPV6
	for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
		A(" 		  inet6: %s/0x%"X8_F"\n", ip6addr_ntoa(netif_ip6_addr(netif, i)),
			netif_ip6_addr_state(netif, i));
	}
#endif
	CPA("\n");
	return true;
}
#endif

#ifdef SUPPORT_ETHERNET_ACCESSPOINT
bool support_ethernet_accesspoint(void)
{
	return true;
}
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */

void ifconfig_display_all()
{
	int i;
#if LWIP_BRIDGE
	if(netif_is_up(&br_netif)){
		ifconfig_display(BRIDGE_INTERFACE);
	}
#endif /* LWIP_BRIDGE */
#ifdef SUPPORT_ETHERNET_ACCESSPOINT
	ifconfig_display(ETHERNET_INTERFACE);
#endif /* SUPPORT_ETHERNET_ACCESSPOINT */
	for(i = 0; i < MAX_IF; i++) {
		if(netif_is_up(nrc_netif[i])) {
			ifconfig_display(i);
		}
	}
#ifdef INCLUDE_WIREGUARD
	ifconfig_display_wg(&wg_netif);
#endif
}

bool wifi_ifconfig(int argc, char *argv[])
{
	char* if_name = NULL;
	char* ip = NULL;
	char* netmask = NULL;
	char* gateway = NULL;
	char* dns1 = NULL;
	char* dns2 = NULL;
	char* mtu = NULL;
	int if_idx = -1;
	struct netif *nif = NULL;
	ip_addr_t dnsserver1 = {0};
	ip_addr_t dnsserver2 = {0};
	ip_addr_t addr;
	ip_addr_t gw_addr;
	ip_addr_t nm_addr;

	if ( argc == 0) {
		ifconfig_display_all();
		return true;
	}

	if (strcmp(argv[0], "-h") == 0) {
		ifconfig_help_display();
		return true;
	}

	if_name = argv[0];
	if_idx = nrc_idx_get_by_name(if_name);
	if(if_idx < 0){
		ifconfig_help_display();
		return false;
	}
	nif = nrc_netif_get_by_idx(if_idx);
	if ( argc == 1) {
		ifconfig_display(if_idx);
		return true;
	}

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
			netmask = argv[++i];
			if (!inet_pton(AF_INET, netmask, &nm_addr))
				return false;
			CPA("netmask : %s\n", netmask);
		} else if (strcmp(argv[i], "-g") == 0 && i + 1 < argc) {
			gateway = argv[++i];
			if (!inet_pton(AF_INET, gateway, &gw_addr))
				return false;
			CPA("gateway : %s\n", gateway);
		} else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
			mtu = argv[++i];
			CPA("mtu : %s\n", mtu);
		} else if (strcmp(argv[i], "-d") == 0 && i + 2 < argc) {
			dns1 = argv[++i];
			if (!inet_pton(AF_INET, dns1, &dnsserver1))
				return false;
			CPA("dns1 : %s\n", dns1);
			dns2 = argv[++i];
			if (!inet_pton(AF_INET, dns2, &dnsserver2))
				return false;
			CPA("dns2 : %s\n", dns2);
		} else {
			if (i==1){
				if(inet_pton(AF_INET, argv[i], &addr)){
					ip = argv[1];
					CPA("ip : %s\n", ip);
				}
			}
		}
	}
#if 0
	for (int j = 0; j < argc; j++)
		CPA("%s\n", argv[j]);
#endif

	if (ip == NULL) {
		goto exit;
	}

#if LWIP_IPV4
	if (IP_IS_V4(&addr)) {
		ip4_addr_t *ip4 = NULL, *nm = NULL, *gw = NULL;
		u8_t index = netif_name_to_index(if_name);

		ip4 = (ip4_addr_t *) &addr;
		gw = (ip4_addr_t *) &gw_addr;
		nm = (ip4_addr_t *) &nm_addr;

		if (gateway == NULL)
			IP4_ADDR(gw, ip4_addr1_16(ip4), ip4_addr2_16(ip4), ip4_addr3_16(ip4), 1);

		if (netmask == NULL)
			IP4_ADDR(nm, 255, 255, 255, 0);

		netif_set_addr(nif, ip4, nm, gw);

		netif_ip_update(nif);
	}
	else
#endif
#if LWIP_IPV6
	if (IP_IS_V6(&addr)) {
		int8_t index = 0;
		/* Set static ipv6 address to available slot in netif */
		if (netif_add_ip6_address(nif, &addr.u_addr.ip6, &index) != ERR_OK) {
			E(TT_SDK_WIFI, "[%s] adding %s failed\n", 	  __func__, argv[1]);
			return false;
		}
		netif_ip6_addr_set_state(nrc_netif[0], index, IP6_ADDR_PREFERRED);
	}
	else
#endif
	{
		E(TT_NET, "%s error!! unknown address value\n", module_name());
		return false;
	}

	/* For Wifi interfaces, save static ip configured into ipinfo, */
	/* so that ip can be retrieved if disconnect happens. */
	if ((if_idx == 0) || (if_idx == 1)) {
		ipinfo[if_idx].ip = nif->ip_addr;
		ipinfo[if_idx].netmask = nif->netmask;
		ipinfo[if_idx].gw = nif->gw;
	}

exit:
	if (mtu != NULL)
		nif->mtu =atoi(mtu);

	if (dns1 != NULL) {
		dns_setserver(0, (const ip_addr_t *)&dnsserver1);
	}

	if (dns2 != NULL) {
		dns_setserver(1, (const ip_addr_t *)&dnsserver2);
	}

	if(dns1 != NULL || dns2 != NULL) {
#if !defined(NRC7292)
		set_standalone_dns_ipaddr(if_idx,
			ip4_addr_get_u32(ip_2_ip4(&dnsserver1)),
			ip4_addr_get_u32(ip_2_ip4(&dnsserver2)));
#endif
	}

	ifconfig_display(if_idx);
	return true;
}

bool wifi_set_ip_info(int vif_id, struct ip_info *info)
{
	struct netif *netif = nrc_netif[vif_id];
	ip_addr_t addr = info->ip;
	ip_addr_t gw = info->gw;
	ip_addr_t netmask = info->netmask;
#if LWIP_IPV4
	if (IP_IS_V4_VAL(addr)) {
		netif_set_addr(netif , ip_2_ip4(&addr),ip_2_ip4(  &netmask), ip_2_ip4(&gw));
	}
#endif
	return true;
}

bool wifi_get_ip_info(int vif_id, struct ip_info *info)
{
	struct netif *netif = nrc_netif[vif_id];
#if LWIP_IPV4
	info->ip = netif->ip_addr;
	info->netmask = netif->netmask;
	info->gw = netif->gw;
	return true;
#else
	return false;
#endif
}

bool wifi_set_dns_server(ip_addr_t *pri_dns, ip_addr_t *sec_dns)
{
	ip_addr_t dnsserver1;
	ip_addr_t dnsserver2;

	/* The defaults only when no server is given at all. A primary without
	 * a secondary is set as it is (secondary 0.0.0.0). */
	if (pri_dns == NULL || (ip_addr_isany(pri_dns) &&
			(sec_dns == NULL || ip_addr_isany(sec_dns)))) {
		inet_pton(AF_INET, WIFI_PRIMARY_DNS_SERVER, &dnsserver1);
		dns_setserver(0, &dnsserver1);
		inet_pton(AF_INET, WIFI_SECONDARY_DNS_SERVER, &dnsserver2);
		dns_setserver(1, &dnsserver2);
	} else {
		dns_setserver(0, (const ip_addr_t *)pri_dns);
		dns_setserver(1, (const ip_addr_t *)sec_dns);
	}
	return true;
}

bool wifi_set_opmode(WIFI_MODE opmode)
{
	wifi_mode = opmode;
	return true;
}

 WIFI_MODE wifi_get_opmode()
{
	return wifi_mode;
}
#if LWIP_IPV4 && LWIP_DHCPS
enum dhcp_status wifi_softap_dhcps_status(void)
{
	struct netif *net_if = dhcps_get_interface();

	if (net_if->dhcps_pcb)
		return DHCP_STARTED;
	else
		return DHCP_STOPPED;
}
#endif /* LWIP_IPV4 && LWIP_DHCPS */
uint8_t wifi_get_vif_id(ip_addr_t* dest)
{
	u8_t vif_id = 0;
	int i;
#if LWIP_IPV4
	for(i=0; i<MAX_IF; i++){
		if(nrc_netif[i] == ip_route(IP46_ADDR_ANY(IP_GET_TYPE(dest)), dest)){
			vif_id = i;
			break;
		}
	}
	return vif_id;
#else
	return 0;
#endif
}

int setup_wifi_ap_mode(struct netif *net_if, int updated_lease_time)
{
	int vif = 0;

	vif = net_if->num;

	if (net_if->dhcps_pcb)
		return 0;

	CPA("%s vif:%d :%d min\n", __func__, vif, updated_lease_time);

#if LWIP_DHCPS && LWIP_IPV4
	ip4_addr_t ip4;

	wifi_set_opmode((wifi_get_opmode()|WIFI_STATIONAP_MODE)&USE_WIFI_MODE);
	wifi_get_ip_info(vif, &ipinfo[vif]);

	if (ip_addr_isany(&ipinfo[vif].ip))
	{
		if (ip4addr_aton("192.168.50.1", &ip4))
			ip_addr_copy_from_ip4(ipinfo[vif].ip, ip4);

		if (ip4addr_aton("192.168.50.1", &ip4))
			ip_addr_copy_from_ip4(ipinfo[vif].gw, ip4);

		if (ip4addr_aton("255.255.255.0", &ip4))
			ip_addr_copy_from_ip4(ipinfo[vif].netmask, ip4);
	}

	CPA("ip:%s\n", ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&ipinfo[vif].ip)));
	CPA("gw:%s\n",ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&ipinfo[vif].gw)));
	CPA("netmask:%s\n", ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&ipinfo[vif].netmask)));
	wifi_set_ip_info(vif, &ipinfo[vif]);
#endif /* LWIP_DHCPS && LWIP_IPV4 */

#if LWIP_IPV4 && LWIP_DNS
	captdnsInit(net_if);
#endif

#if LWIP_DHCPS
	dhcps_start(&ipinfo[vif], net_if);
	if(updated_lease_time > 0)
		wifi_softap_set_dhcps_lease_time(updated_lease_time);
#endif

	netif_ip_update(net_if);

	return 0;
}

#if LWIP_BRIDGE
int start_dhcps_on_if(struct netif *net_if, int updated_lease_time)
{
	struct ip_info ipinfo;
	ip4_addr_t ip4;

	if (net_if->dhcps_pcb)
		return 0;

	CPA("%s netif name : %c%c\n", __func__, net_if->name[0], net_if->name[1]);
	CPA("%s lease time : %d min\n", __func__, updated_lease_time);

	ipinfo.ip = net_if->ip_addr;
	ipinfo.gw = net_if->gw;
	ipinfo.netmask = net_if->netmask;

	if(ip_addr_isany_val(net_if->ip_addr)){
		/* Set default IP address */
		if (ip4addr_aton("192.168.50.1", &ip4))
			ip_addr_copy_from_ip4(ipinfo.ip, ip4);

		if (ip4addr_aton("192.168.50.1", &ip4))
			ip_addr_copy_from_ip4(ipinfo.gw, ip4);

		if (ip4addr_aton("255.255.255.0", &ip4))
			ip_addr_copy_from_ip4(ipinfo.netmask, ip4);
	}

	CPA("ip:%s\n", ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&net_if->ip_addr)));
	CPA("gw:%s\n",ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&net_if->gw)));
	CPA("netmask:%s\n", ip4addr_ntoa((const ip4_addr_t*)ip_2_ip4(&net_if->netmask)));

#if LWIP_DNS && LWIP_DHCPS
	captdnsInit(net_if);
#endif

#if LWIP_DHCPS
	net_if->ip_addr = ipinfo.ip;
	net_if->gw = ipinfo.gw;
	net_if->netmask = ipinfo.netmask;

	dhcps_start(&ipinfo, net_if);
	if(updated_lease_time > 0)
		wifi_softap_set_dhcps_lease_time(updated_lease_time);
#endif

	netif_ip_update(net_if);

	return 0;
}
#endif /* LWIP_BRIDGE */

bool get_dhcp_status(int vif_id)
{
	return dhcp_supplied_address(nrc_netif_get_by_idx(vif_id));
}

int reset_wifi_ap_mode(int vif)
{
	A("%s vif:%d\n", __func__, vif);
#if LWIP_DHCPS
	dhcps_stop();
	s_wifi_ip_mode[vif].dhcp_running = DHCP_STOPPED;
	netif_ip_update(nrc_netif_get_by_idx(vif));
#endif

	return 0;
}

static void
status_callback(struct netif *state_netif)
{
	if (netif_is_up(state_netif)) {
#if defined(INCLUDE_TRACE_WAKEUP)
#if LWIP_BRIDGE
		if(state_netif == &br_netif)
			CPA("%s br is up.\n", module_name());
		else
#endif /* LWIP_BRIDGE */
		CPA("%s wlan%d is up.\n", module_name(), netif_get_index(state_netif) - 1);
#endif /* INCLUDE_TRACE_WAKEUP */
#if LWIP_IPV4
		if (!ip4_addr_isany_val(*netif_ip4_addr(state_netif))) {
#if defined(INCLUDE_TRACE_WAKEUP)
			CPA("%s IP is ready : ", module_name());
			ip_addr_debug_print_val(LWIP_DBG_ON, (state_netif->ip_addr));
#endif /* INCLUDE_TRACE_WAKEUP */
			/* JIRA#IS-1179: bridge IP belongs to the IP record only, never to STA retention. */
			if (state_netif == &br_netif) {
				netif_ip_update(state_netif);
				return;
			}
			set_standalone_ipaddr(state_netif->num,
				ip4_addr_get_u32(ip_2_ip4(&state_netif->ip_addr)),
				ip4_addr_get_u32(ip_2_ip4(&state_netif->netmask)),
				ip4_addr_get_u32(ip_2_ip4(&state_netif->gw)));

#if !defined(NRC7292)
			/* The DNS servers stay as they are set (AT+WDNS, DHCP, the
			 * defaults at start): 0.0.0.0 is not replaced here. */
			set_standalone_dns_ipaddr(0,
				ip4_addr_get_u32(ip_2_ip4(dns_getserver(0))),
				ip4_addr_get_u32(ip_2_ip4(dns_getserver(1))));
#endif
  		}
#endif /* LWIP_IPV4 */
	} else {
		I(TT_NET, "%s netif_is_down\n", module_name());
	}
}

static void
link_callback(struct netif *state_netif)
{

	if (netif_is_link_up(state_netif)) {
		CPA("link_callback==UP\n");
#if LWIP_IPV6
		netif_create_ip6_linklocal_address(state_netif, 1);
		CPA("ip6 linklocal address: %s\n", ip6addr_ntoa(netif_ip6_addr(state_netif, 0)));

		nd6_tmr(); /* tick nd to join multicast groups */
		nd6_restart_netif(state_netif);
#endif
	} else {
		CPA("link_callback==DOWN\n");
	}
}

static void set_default_dns_server(void)
{
	ip_addr_t *dnsserver1, *dnsserver2 = NULL;

	dnsserver1 = (ip_addr_t *)dns_getserver(0);
	if (ip_addr_isany(dnsserver1)) {
		ip_addr_t tmp_dns1;
		inet_pton(AF_INET, WIFI_PRIMARY_DNS_SERVER, &tmp_dns1);
		dns_setserver(0, &tmp_dns1);
		dnsserver1 = (ip_addr_t *)dns_getserver(0);
	}

	dnsserver2 = (ip_addr_t *)dns_getserver(1);
	if (ip_addr_isany(dnsserver2)) {
		ip_addr_t tmp_dns2;
		inet_pton(AF_INET, WIFI_SECONDARY_DNS_SERVER, &tmp_dns2);
		dns_setserver(1, &tmp_dns2);
		dnsserver2 = (ip_addr_t *)dns_getserver(1);
	}

	if(dnsserver1 && dnsserver2)
		wifi_set_dns_server(dnsserver1, dnsserver2);

#if !defined(NRC7292)
	set_standalone_dns_ipaddr(0,
		ip4_addr_get_u32(ip_2_ip4(dnsserver1)),
		ip4_addr_get_u32(ip_2_ip4(dnsserver2)));
#endif
}

#if LWIP_TCPIP_CORE_LOCKING && !LWIP_TCPIP_CORE_LOCKING_INPUT
/* WLAN RX input: processed in the calling task when the core lock is free
 * and no WLAN frame is waiting in the tcpip mailbox (keeps the order),
 * otherwise posted to the tcpip thread as tcpip_input() does. */
static volatile u32_t wlan_input_queued;

static err_t wlan_input_direct(struct pbuf *p, struct netif *inp)
{
#if LWIP_ETHERNET
	if (inp->flags & (NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET))
		return ethernet_input(p, inp);
#endif
	return ip_input(p, inp);
}

static err_t wlan_input_from_mbox(struct pbuf *p, struct netif *inp)
{
	__atomic_sub_fetch(&wlan_input_queued, 1, __ATOMIC_SEQ_CST);
	return wlan_input_direct(p, inp);
}

static err_t wlan_tcpip_input(struct pbuf *p, struct netif *inp)
{
	err_t ret;

	if (__atomic_load_n(&wlan_input_queued, __ATOMIC_SEQ_CST) == 0 &&
	    sys_mutex_trylock(&lock_tcpip_core)) {
		ret = wlan_input_direct(p, inp);
		UNLOCK_TCPIP_CORE();
		return ret;
	}

	__atomic_add_fetch(&wlan_input_queued, 1, __ATOMIC_SEQ_CST);
	ret = tcpip_inpkt(p, inp, wlan_input_from_mbox);
	if (ret != ERR_OK)
		__atomic_sub_fetch(&wlan_input_queued, 1, __ATOMIC_SEQ_CST);
	return ret;
}
#define WLAN_NETIF_INPUT	wlan_tcpip_input
#else
#define WLAN_NETIF_INPUT	tcpip_input
#endif

bool wifi_setup_interface(WIFI_INTERFACE i)
{
	switch (i)
	{
	case WLAN0_INTERFACE:
	case WLAN1_INTERFACE:
		if (nrc_netif[i]) {
			return true;
		}
		break;
	case BRIDGE_INTERFACE:
		return setup_wifi_bridge_interface();
	default:
		return false;
	}

	nrc_netif[i] = (struct netif*)mem_malloc(sizeof(struct netif));

	/* set MAC hardware address to be used by lwIP */
	get_standalone_macaddr(i, nrc_netif[i]->hwaddr);

#if LWIP_IPV4
	ip4_addr_t ipaddr, netmask, gw;
	memset(&ipaddr, 0, sizeof(ipaddr));
	memset(&netmask, 0, sizeof(netmask));
	memset(&gw, 0, sizeof(gw));
	netif_add(nrc_netif[i], &ipaddr, &netmask, &gw, NULL, wlif_init, WLAN_NETIF_INPUT);
#endif

#if LWIP_IPV6
#if !LWIP_IPV4
	netif_add(nrc_netif[i], NULL, wlif_init, WLAN_NETIF_INPUT);
#endif
	netif_create_ip6_linklocal_address(nrc_netif[i], 1);
#if LWIP_IPV6_AUTOCONFIG
	nrc_netif[i]->ip6_autoconfig_enabled = 1;
#endif
	CPA("ip6 linklocal address: %s\n", ip6addr_ntoa(netif_ip6_addr(nrc_netif[i], 0)));
#endif

	nrc_netif[i]->num = i;
	netif_set_flags(nrc_netif[i], NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET);
	netif_set_status_callback(nrc_netif[i], status_callback);
	netif_set_link_callback(nrc_netif[i], link_callback);

	/* make it the default interface */
	if(i == DEFAULT_NET_IF)
		netif_set_default( nrc_netif[i] );

	/* bring it up */
	netif_set_up( nrc_netif[i] );

	return true;
}

static void lwip_handle_interfaces(void * param)
{
	u32_t init_ifaces = (u32_t) param;

#if LWIP_IPV6
	nd6_tmr(); /* tick nd to join multicast groups */
#endif

	for (u32_t i = 0; i < END_INTERFACE; i++) {
		if (init_ifaces & BIT(i)) {
			wifi_setup_interface(i);
		}
	}

	set_default_dns_server();
}

#if LWIP_IPV6
void wifi_nd6_restart_netif( int vif )
{
	nd6_restart_netif( nrc_netif[vif] );
}
#endif

/* Initialisation required by lwIP. */
void wifi_lwip_init( void )
{
	uint32_t init_ifaces = BIT(WLAN0_INTERFACE);
	//uint32_t init_ifaces = BIT(WLAN0_INTERFACE) | BIT(WLAN1_INTERFACE);

	/* Init lwIP and start lwIP tasks. */
	tcpip_init( lwip_handle_interfaces, (void *) init_ifaces);
}

static void dhcps_help_display(void)
{
	CPA("Usage:\n");
	CPA("  dhcps [-i <intf name>] [-lt <lease time(unit:min)] [-st]\n");

}

bool wifi_dhcps(int argc, char *argv[])
{
	int if_idx = -1;
	struct netif *nif = NULL;
	int updated_lease_time = 0;

	if (argc  == 0) {
		/* Run DHCP server on wlan0 */
		nif = nrc_netif[0];
		setup_wifi_ap_mode(nif, 0);
		return true;
	}

	if (strcmp(argv[0], "-h") == 0) {
		dhcps_help_display();
		return true;
	}

	if (strcmp(argv[0], "-st") == 0) {
		dhcps_status();
		return true;
	}

	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
			i++;
			if_idx = nrc_idx_get_by_name(argv[i]);
			if(if_idx < 0){
				dhcps_help_display();
				return false;
			}
			nif = nrc_netif_get_by_idx(if_idx);
			CPA("interface : %s\n", argv[i]);
		} else if (strcmp(argv[i], "-lt") == 0 && i + 1 < argc) {
			updated_lease_time = atoi(argv[++i]);
			CPA("lease time : %d\n", updated_lease_time);
		}
	}
#if 0
	for (int j = 0; j < argc; j++)
		CPA("%s\n", argv[j]);
#endif

	if (if_idx == WLAN0_INTERFACE || if_idx == WLAN1_INTERFACE) {
		setup_wifi_ap_mode(nif, updated_lease_time);
	} else {
#if LWIP_BRIDGE
		start_dhcps_on_if(nif, updated_lease_time);
#else
		return false;
#endif /* LWIP_BRIDGE */
	}
	return true;
}

#if LWIP_BRIDGE
static void bridge_help_display(void)
{
	CPA("Usage:\n");
	CPA("  bridge [addbr(create bridge interface)] [delbr(delete bridge interface)] [addif <intf name or -A(all wlan0, wlan1)>]\n");

}
bool wifi_bridge(int argc, char *argv[])
{
	int if_idx = -1;
	struct netif *nif = NULL;

	if (argc == 0 || argv[0] == NULL){
		bridge_help_display();
		return false;
	}

	if (strcmp(argv[0], "addbr") == 0) {
		if(netif_is_up(&br_netif)){
			CPA("bridge interface already exists!\n");
			return false;
		}
		if(setup_wifi_bridge_interface())
			return true;
	} else if (strcmp(argv[0], "delbr") == 0) {
		if(!netif_is_up(&br_netif)){
			CPA("bridge interface does not exist!\n");
			return false;
		}
		if(delete_wifi_bridge_interface())
			return true;
	} else if (strcmp(argv[0], "addif") == 0) {
		if(!netif_is_up(&br_netif)){
			CPA("bridge interface does not exist!\n");
			return false;
		}
		if(strcmp(argv[1], "-A") == 0){
			bridgeif_add_port(&br_netif, nrc_netif[0]);
			bridgeif_add_port(&br_netif, nrc_netif[1]);
		} else{
			if_idx = nrc_idx_get_by_name(argv[1]);
			if(if_idx < 0){
				bridge_help_display();
				return false;
			}
			bridgeif_add_port(&br_netif, nrc_netif_get_by_idx(if_idx));
		}
		return true;
	}
	else {
		bridge_help_display();
		return false;
	}
	return false;
}

bool setup_wifi_bridge_interface(void)
{
	ip4_addr_t ipaddr, netmask, gw;
	struct eth_addr ethbroadcast = {{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

	if (netif_is_up(&br_netif)) {
		return true;
	}

    ip4_addr_set_zero(&gw);
    ip4_addr_set_zero(&ipaddr);
    ip4_addr_set_zero(&netmask);

	/* Samples may create the bridge before adding the WLAN1 network. */
	if (!wifi_setup_interface(WLAN1_INTERFACE)) {
		return false;
	}

	/* Share the uplink STA MAC so bridge traffic uses its radio identity. */
	memcpy(bridge_data.ethaddr.addr, nrc_netif[WLAN1_INTERFACE]->hwaddr, 6);
	CPA("[%s] bridge mac = WLAN1 mac %02X:%02X:%02X:%02X:%02X:%02X\n", __func__,
		bridge_data.ethaddr.addr[0], bridge_data.ethaddr.addr[1], bridge_data.ethaddr.addr[2],
		bridge_data.ethaddr.addr[3], bridge_data.ethaddr.addr[4], bridge_data.ethaddr.addr[5]);
	bridge_data.max_ports = 2;
	bridge_data.max_fdb_dynamic_entries = 128;
	bridge_data.max_fdb_static_entries = 16;
	netif_add(&br_netif, &ipaddr, &netmask, &gw, &bridge_data, bridgeif_init, tcpip_input);
	br_netif.num = BRIDGE_INTERFACE;
	if(bridgeif_fdb_add(&br_netif, &ethbroadcast, BR_FLOOD) < 0){
		CPA("Bridge interface creation failed : fdb memory err\n");
		netif_remove(&br_netif);
		return false;
	}
	netif_set_status_callback(&br_netif, status_callback);
	netif_set_link_callback(&br_netif, link_callback);
	nrc_set_use_4address(true);
	netif_set_default(&br_netif);
	netif_set_up(&br_netif);

	return true;
}

bool delete_wifi_bridge_interface(void)
{
	struct eth_addr ethbroadcast = {{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

	nrc_set_use_4address(false);
	netif_remove(&br_netif);

	bridgeif_fdb_remove(&br_netif, &ethbroadcast);
	netif_set_default(nrc_netif[0]);
	netif_set_down(&br_netif);

	return true;
}
#endif /* LWIP_BRIDGE */

#include <time.h>

static u64_t diff_rtc_utc_us = 0;

void sntp_set_system_time (unsigned long sec, unsigned long us)
{
	u64_t rtc = drv_rtc_get_us();
	u64_t utc = (u64_t)((u64_t)sec * 1000000) + (u64_t)us;

	diff_rtc_utc_us = utc - rtc;
}

void sntp_get_system_time (unsigned long *sec, unsigned long *us)
{
	u64_t rtc = drv_rtc_get_us();
	u64_t utc = rtc + diff_rtc_utc_us;

	*sec = (u32_t)(utc / 1000000);
	*us = (u32_t)(utc % 1000000);
}

u32_t get_utc_time (void)
{
	u32_t sec;
	u32_t us;

	sntp_get_system_time(&sec, &us);

	return sec;
}

char *get_utc_time_str (char *buf, int len)
{
/* ex) "Wed Jun 30 21:49:08 1993\n" */

	static char _buf[26];
	time_t time = get_utc_time();

	if (!buf)
	{
		buf = _buf;
		len = sizeof(_buf);
	}

	if (len < 26 || !ctime_r(&time, buf))
		return NULL;

	len = strlen(buf);
	buf[len - 1] = '\0'; /* remove LF */

	return buf;
}

/*
 * initialize_sntp() should be called after establishing a successful WiFi connection
 * and configuring DHCP to ensure accurate time synchronization.
 */
int initialize_sntp(const char *server, u32_t timeout) /* sec */
{
#define sntp_init_log(fmt, ...)		/* A(fmt, ##__VA_ARGS__) */

	const char *str_mode[] = { "POLL", "LISTENONLY" };
	ip_addr_t server_addr;
	int time;

	if (timeout > 0)
		timeout *= 1000;
	else
		timeout = 10 * 1000;

	sntp_setoperatingmode(SNTP_OPMODE_POLL);

	if (ipaddr_aton(server, &server_addr)) {
		sntp_setserver(0, &server_addr);

		sntp_init_log("%s: mode=\"%s\" server=\"%s\" timeout=%ums\n", __func__,
				str_mode[sntp_getoperatingmode()], ipaddr_ntoa(sntp_getserver(0)), timeout);
	} else {
#if !SNTP_SERVER_DNS
		return -1;
#else
		if (server)
			sntp_setservername(0, server);
		else
			sntp_setservername(0, "pool.ntp.org");

		sntp_init_log("%s: mode=\"%s\" server=\"%s\" tiemout=%ums\n", __func__,
			str_mode[sntp_getoperatingmode()], sntp_getservername(0), timeout);
#endif
	}

	sntp_init();

	for (time = 0 ; time < timeout ; time += 100) {
		if (sntp_getreachability(0)) {
			char buf[26];
			sntp_init_log("%s: init_time=%dms, UTC %s", __func__, time, get_utc_time_str(buf, sizeof(buf)), time);
			return 0;
		}

		vTaskDelay(pdMS_TO_TICKS(100));
	}

	sntp_init_log("%s: timeout=%dms\n", __func__, timeout);

	return -1;
}

bool ip_from_arp_cache(uint8_t *macaddr, ip4_addr_t *ipaddr)
{
	if (!macaddr || !ipaddr) {
		return false;
	}

	for (int i = 0; i < ARP_TABLE_SIZE; i++) {
		ip4_addr_t *ip;
		struct netif *netif;
		struct eth_addr *ethaddr;

		if (etharp_get_entry(i, &ip, &netif, &ethaddr)) {
			if (memcmp(macaddr, ethaddr->addr, ETH_HWADDR_LEN) == 0) {
				memcpy(ipaddr, ip, sizeof(ip4_addr_t));
				return true;
			}
		}
	}
	return false;
}
