#ifndef __WIFI_SERVICE_H__
#define __WIFI_SERVICE_H__

#include "nrc_sdk.h"
#include "wifi_config.h"

nrc_err_t start_softap(WIFI_CONFIG *param);
/* the channel an AP set to "Auto" (channel 0) took; 0 = it is not on Auto */
uint16_t ap_auto_channel(void);
nrc_err_t connect_to_ap(WIFI_CONFIG *param);

#endif
