#ifndef __WIFI_USER_CONFIG_H__
#define __WIFI_USER_CONFIG_H__

/**
 * User configurations for Wi-Fi settings can be added here. These definitions will
 * override the default values found in 'wifi_common/wifi_config.h'.
 *
 * The NVS (non-volatile storage) can also be used to override the configuration values
 * dynamically. See 'wifi_common/nvs_config.h' to find the keys that can be used to configure
 * the device using NVS.
*/

/*
 * Role of this device (see sample_tpc.h)
 *   0: STA, 1: SoftAP, 2: Relay
 * The NVS key "tpc_role" overrides this at boot: nvs set_u8 tpc_role <0-2>
 */
#define TPC_ROLE 1

/* STA: AP to connect to. SoftAP: SSID to start. Relay: upstream AP the relay STA connects to */
#define STR_SSID "halow_tpc_softap"
#define NRC_WIFI_SECURE WIFI_SEC_WPA3_SAE	/* WIFI_SEC_OPEN, WIFI_SEC_WPA2, WIFI_SEC_WPA3_SAE, WIFI_SEC_WPA3_OWE */
#define NRC_WIFI_PASSWORD "12345678"

/*
 * Relay only: downstream AP started by the relay (channel/BW follow the upstream AP).
 * The relay bridges both vifs (as sample_wifi_relay): it has no subnet or DHCP server of its own,
 * and leaf STAs get their IP from the upstream AP's DHCP server.
 */
#define TPC_RELAY_SSID "halow_tpc_relay"
#define TPC_RELAY_SECURE WIFI_SEC_WPA3_SAE	/* WIFI_SEC_OPEN, WIFI_SEC_WPA2, WIFI_SEC_WPA3_SAE, WIFI_SEC_WPA3_OWE */
#define TPC_RELAY_PASSWORD "12345678"

/*
 * STA: where the UDP packets go (the SoftAP IP, or a PC behind the upstream AP).
 * A leaf STA behind a relay also sends to the upstream side, since the relay is a bridge.
 * SoftAP: NRC_REMOTE_PORT is the UDP receive port.
 */
#define NRC_REMOTE_ADDRESS "192.168.200.1"
#define NRC_REMOTE_PORT 8099

/* SoftAP only: own IP. Its DHCP server hands out addresses in the same /24 (192.168.200.x) */
#define TPC_SOFTAP_IP "192.168.200.1"
/* SoftAP only: 4-address ("set 4addr on"), 1 when a relay connects. NVS: nvs set_u8 tpc_4addr <0|1> */
#define TPC_SOFTAP_4ADDR 1
/*
 * SoftAP only: operating channel (S1G frequency in 0.1 MHz units, 9085 = 908.5 MHz),
 * used when NVS wifi_channel is not set. Any role from the build or NVS: a STA never
 * locks to it (unlike NRC_WIFI_CHANNEL). 0: ACS.
 */
#define TPC_SOFTAP_CHANNEL 9085	/* US, 908.5 MHz, 1 MHz BW */

/*
 * TX Power Control (TPC)
 *   1: enabled (nrc_wifi_set_tpc() is called before connect / SoftAP start)
 *   0: disabled (build this for the OFF image of an ON/OFF comparison)
 */
#define TX_POWER_CONTROL 1
/* NVS "tpc_on" overrides TX_POWER_CONTROL at boot: nvs set_u8 tpc_on <0|1> */

/*
 * Period of the TPC report ("set tpc show" / "set tpc stats") in ms, 0 = off.
 * NVS "tpc_report_ms" overrides it at boot: nvs set_u32 tpc_report_ms <ms>
 */
#define TPC_REPORT_INTERVAL_MS 5000

/* iperf command printed when ready (uplink UDP, -b / -t) */
#define TPC_IPERF_BANDWIDTH "4M"
#define TPC_IPERF_TIME 120

/* Power save settings, used by TPC_TEST_MODE 1 (NON-TIM) and 2 (TIM) on the STA role */
#define NRC_WIFI_LISTEN_INTERVAL_DEFAULT 1000
#define NRC_WIFI_PS_IDLE_TIMEOUT_DEFAULT 100
#define NRC_WIFI_PS_SLEEP_TIME_DEFAULT 3000

#endif // __WIFI_USER_CONFIG_H__ //
