/* The 210-station base (CONFIG_AP_MANY_STA = y) has no lwIP: this directory
 * (sdk/apps/wifi_common/no_lwip) is on its application builds' include path
 * (make/Makefile.nrc7394.select) so that an lwIP header names the cause. */
#ifndef NRC_NO_LWIP_STOP
#define NRC_NO_LWIP_STOP
#error "CONFIG_AP_MANY_STA = y runs on the 210-station base, which has no lwIP: this application uses lwIP - remove CONFIG_AP_MANY_STA = y"
/* ends the compilation here (no error cascade from the missing lwIP) */
#include "(stop: no lwIP on the 210-station base)"
#endif
