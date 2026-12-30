#ifndef __WIFI_USER_CONFIG_H__
#define __WIFI_USER_CONFIG_H__

/**
 * User configurations for Wi-Fi settings can be added here. These definitions will
 * override the default values found in 'wifi_common/wifi_config.h'.
 *
 * The NVS (non-volatile storage) can also be used to override the configuration values
 * dynamically. See 'wifi_common/nvs_config.h' to find the keys that can be used to configure
 * the device using NVS.
 *
 * By defining these user configurations here, specific Wi-Fi settings such as the SSID,
 * password, security type, IP address, and other parameters can be customized for a
 * particular use case or application.
*/

#define COUNTRY_CODE "US"

/* Channel manager (DCS): the boot sweep picks the channel (instead of ACS),
 * then the AP measures the other channels and switches by ECSA. */
#define WIFI_AP_CHMGR           1
#define WIFI_AP_CHMGR_PROFILE   1   /* 0 conservative / 1 normal / 2 aggressive */
#define WIFI_AP_CHMGR_DWELL     300 /* boot sweep dwell per channel (ms) */
#define WIFI_AP_CHMGR_PREFER_BW 1   /* channel bandwidth: 1 / 2 / 4 MHz */

/* Used only when the channel manager cannot start */
#define NRC_WIFI_CHANNEL 9250

#endif // __WIFI_USER_CONFIG_H__ //
