#ifndef __WIFI_USER_CONFIG_H__
#define __WIFI_USER_CONFIG_H__

/* The network (overrides wifi_common/wifi_config.h; NVS overrides these) */
#define STR_SSID "wsio_l2"
#define COUNTRY_CODE "US"
#define NRC_WIFI_SECURE WIFI_SEC_WPA3_SAE
#define NRC_WIFI_PASSWORD "wsio_l2_12345678"
#define NRC_WIFI_CHANNEL 9180
#define NRC_AP_SET_CHANNEL_BW 4

/* 1: this node runs the SoftAP; 0: a station that joins it (sample_wsio_l2.c) */
#define WSIO_L2_SOFTAP 0

#endif /* __WIFI_USER_CONFIG_H__ */
