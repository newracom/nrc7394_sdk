#include "system_common.h"
#include "nrc_sdk_log.h"
#include "lmac_common.h"
#include "lmac_ps_common.h"
#include "driver_nrc_ps.h"
#include "lmac_util.h"
#include "standalone.h"
#if defined(CONFIG_NRC_CONSOLE)
#include "nrc_console.h"
#endif
#if defined(CONFIG_SC16IS75X_CONSOLE)
#include "sc16is752_console.h"
#endif

#include <string.h>
#if defined(SUPPORT_LWIP)
#include "nrc_lwip.h"
#endif
#include "global_const.h"

#if defined(SUPPORT_NVS_FLASH)
#include "nvs_flash.h"
#endif
#include "system_modem_api.h"
#include "nrc_ps_api.h"
#include "util_version.h"

#define DECLARE_TASK(NAME, STACK_SIZE)									\
	struct NAME##_Task {												\
		StackType_t 	stack[STACK_SIZE / sizeof(StackType_t)];		\
		StaticTask_t	tcb;											\
		TaskHandle_t	handle; 										\
	};																	\
	struct NAME##_Task s_##NAME##_task;

#if defined(INCLUDE_MEASURE_AIRTIME) || !defined(INCLUDE_TRACK_WAKEUP)
#define CREATE_TASK(NAME, PRIO, FN)										\
	s_##NAME##_task.handle = xTaskCreateStatic(							\
		FN,#NAME, sizeof(s_##NAME##_task.stack) / sizeof(StackType_t),	\
		NULL, PRIO, &s_##NAME##_task.stack[0],							\
		&s_##NAME##_task.tcb);
#else
#define CREATE_TASK(NAME, PRIO, FN)										\
	s_##NAME##_task.handle = xTaskCreateStatic(							\
		FN,#NAME, sizeof(s_##NAME##_task.stack) / sizeof(StackType_t),	\
		NULL, PRIO, &s_##NAME##_task.stack[0],							\
		&s_##NAME##_task.tcb);											\
	if (s_##NAME##_task.handle)											\
		A(STRING_TASK_CREATED, #NAME);									\
	else																\
		A(STRING_FAILED_TO_CREATE_TASK, #NAME);
#endif /* defined(INCLUDE_MEASURE_AIRTIME) */

static const char* STRING_TASK_CREATED				= "%s task is created \n";
static const char* STRING_FAILED_TO_CREATE_TASK 	= "Failed to create %s task \n";

DECLARE_TASK(wpa_supplicant, WPA_SUPPLICANT_STACK_SIZE);

#include "nrc_user_app.h"

#if defined(INCLUDE_BCAST_FOTA_STA_SUPPORT)
#include "util_bcast_fota.h"
#endif /* defined(INCLUDE_BCAST_FOTA_STA_SUPPORT) */
extern void wpas_task_main(void *pvParams);
extern void net80211_newracom_preinit();

static const char *module_name()
{
	return "wpa: ";
}

#if defined (INCLUDE_PS_SCHEDULE)
static void ps_callback_task(void *arg)
{
	system_modem_api_run_retention_schedule();
}
#endif /* INCLUDE_PS_SCHEDULE */

#ifdef SUPPORT_LFS
bool fc_use_lfs(void)
{
	return true;
}
#endif

/*
 * The user task's stack (StackType_t words) for nrc_user_app.c: that one is
 * in libModem, this file is built with the application (lib/modem/src in the
 * SDK package), so an application's USER_APP_TASK_STACK_SIZE (.config DEFINE,
 * sample_wsio_tree: 1024) reaches the task in a package build too. Defined in
 * every application: a library built with INCLUDE_WSIO_PORT calls it whatever
 * the application's own defines are (an application without WSIO linked
 * against libModemManySTA failed to link without it).
 */
uint32_t nrc_user_app_task_stack_size(void)
{
	return USER_APP_TASK_STACK_SIZE;
}

#ifdef FC_REMOVE_WRITE_CLEARED_FILE
bool fc_should_recreate_file_after_remove(void)
{
	return true;
}
#endif

#ifdef CONFIG_CONSOLE_CRLF
bool hal_uart_is_crlf_enabled(void)
{
	return true;
}
#endif

#ifdef SUPPORT_OV5640
bool use_ov5640(void)
{
	return true;
}
#endif

#ifdef CONFIG_SC16IS75X_CONSOLE
bool sc16is752_console_enabled(void)
{
	return true;
}
#endif

#ifdef INCLUDE_JTAG
bool nrc_jtag_requested(void)
{
	return true;
}
#endif

int standalone_main()
{
	bool net_init = true;
	bool ps_callback = false;
	struct retention_info* ret_info = nrc_ps_get_retention_info();
	initVersion();

#if defined(CONFIG_NRC_CONSOLE)
	/* Create the active console backend's tasks; they drain early-boot
	 * output once the scheduler runs. */
	nrc_console_late_init();
#endif

#if defined (INCLUDE_PS_SCHEDULE)
	system_modem_api_ps_check_network_init(&net_init, &ps_callback);
#endif /* INCLUDE_PS_SCHEDULE */

#if defined (INCLUDE_SUB_XTAL_BYPASS)
	ret_info->sub_xtal_bypass =  true;
#else
	ret_info->sub_xtal_bypass =  false;
#endif /* INCLUDE_PS_SCHEDULE */
	system_api_set_sub_xtal_bypass_check(true);

	if (net_init) {
		//get_standalone_macaddr(g_standalone_addr);
		CREATE_TASK(wpa_supplicant, NRC_TASK_PRIORITY, wpas_task_main);
#if defined(SUPPORT_LWIP)
		wifi_lwip_init();
#endif
	}

#if defined (INCLUDE_PS_SCHEDULE)
#if defined(INCLUDE_TRACE_WAKEUP)
	A("[%s] ps_callback = %d\n", __func__, ps_callback);
#endif /* INCLUDE_TRACE_WAKEUP */
	/* set the priority of ps_callback_task lower than other system tasks by */
	/* setting priority to NRC_TASK_PRIORITY - 1. */
	if (ps_callback) {
		extern void nrc_wifi_init (void);
		extern void nrc_event_mgr_init(void);
		if (net_init) {
			A("[%s] nrc_wifi_init = %d\n", __func__, net_init);
			nrc_event_mgr_init();
			nrc_wifi_init();
		}
		TaskHandle_t callback_task_handle;
		xTaskCreate(ps_callback_task,
					"PS Schedule callback Task",
					2048,
					NULL,
					NRC_TASK_PRIORITY - 1,
					&callback_task_handle);
		return 0;
	} else {
		/* To be safe, check if the RTC timeout occured, but failed to find */
		/* the scheduled callback, then let it sleep again with new scheduled time */
		system_modem_api_ps_schedule_resume_for_timeout();
	}
#endif /* INCLUDE_PS_SCHEDULE */

	nrc_user_app_main();

	return 0;
}

#ifdef MONITOR
void monitor_task_main(void *pvParameters)
{
	extern void monitor_rtc_print();

	for ( ;; ) {
		/* Print out the name of this task. */
		monitor_rtc_print();
		vTaskDelay(pdMS_TO_TICKS(1000));
	}
}
#endif

//////////////////////////////////////////////////////////////////////////
/// FreeRTOS helper functions (Timer, Dynamic allocation, ...)
//////////////////////////////////////////////////////////////////////////

/* Weak: an application that enables configUSE_MALLOC_FAILED_HOOK may provide its own. */
__attribute__((weak)) void vApplicationMallocFailedHook( void )
{
	/* Called if a call to pvPortMalloc() fails because there is insufficient
	   free memory available in the FreeRTOS heap.	pvPortMalloc() is called
	   internally by FreeRTOS API functions that create tasks, queues, software
	   timers, and semaphores.	The size of the FreeRTOS heap is set by the
	   configTOTAL_HEAP_SIZE configuration constant in FreeRTOSConfig.h. */
	for( ;; );
}

static uint8_t hex2num(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

void get_standalone_macaddr(int vif_id, uint8_t *mac) {
	uint8_t *tmp = mac;
#if defined(MAC_ADDR_STANDALONE) && defined(MAC_ADDR_SEED)
#error "Consider one method to assign MAC address."
#endif

	/* Step 0. check mac address in macsw for vif_id.
	 * Step 1. check mac address in serial flash for vif_id.
	 * Step 2. if vif_id's mac address doesn't exist in serial flash,
	 * then check the other vif_id's mac address.
	 * Step 3. both mac addresses are not written in serial flash,
	 * then use FW generated mac address.
	 * */
	tmp = system_modem_api_get_mac_address(vif_id);
	if (system_modem_api_get_mac_address(vif_id)) {
		const uint16_t *a = (uint16_t *) tmp;
		if ((a[0] | a[1] | a[2]) != 0) {
			memcpy(mac, tmp, MAC_ADDR_LEN);
			return;
		}
	}
	tmp = mac;

	if (lmac_check_sf_macaddr(mac, vif_id)) {
		I(TT_WPAS, "%s%d MAC address: "MACSTR"\n",
			module_name(), vif_id, MAC2STR(mac));
		return;
	} else if (lmac_check_sf_macaddr(mac, vif_id?0:1)) {
		if (!(mac[0]&BIT1)) {
			mac[0] |= BIT1;
			I(TT_WPAS, "%s%d MAC address: "MACSTR"\n",
				module_name(), vif_id, MAC2STR(mac));
			return;
		}
	}

#if defined(MAC_ADDR_STANDALONE)
	int i = 0;
	char sz_mac[18] = {0};
	strncpy(sz_mac, (const char*) MAC_ADDR_STANDALONE, (size_t)18);
	int idx = 0, szIdx = 0;

	for (i = 0; i < 6; ++i) {
		mac[i] += hex2num(sz_mac[szIdx++]) * 0x10;
		mac[i] += hex2num(sz_mac[szIdx++]);
		szIdx++;
	}
#endif

#if defined(MAC_ADDR_SEED)
	unsigned long s = 1212;
#if defined(CONFIG_AP)
	s = 1234;
#endif
	char sz_mac[6] = {0};
	int i = 0;
	int sz_mac_copy_len  = (sizeof(MAC_ADDR_SEED) < 6) ? sizeof(MAC_ADDR_SEED) : 6;
	memcpy(sz_mac, (const char*) MAC_ADDR_SEED, sz_mac_copy_len);
	for (i = 1, *mac++ = 0x20; i < sizeof(sz_mac); i++) {
		s = (s << 5) + s + sz_mac[i];
		*mac++ = (char) s;
	}
#endif
	tmp[4] += vif_id;
}

void set_standalone_ipaddr(int vif_id, uint32_t ipaddr, uint32_t netmask, uint32_t gwaddr)
{
	/* AP updates must not overwrite the concurrent STA IP snapshot. */
	if (vif_id >= 0 && vif_id < VIF_MAX && lmac_is_ap(vif_id) &&
			(lmac_is_sta(0) || lmac_is_sta(1)))
		return;
#if defined(INCLUDE_FAST_CONNECT) && defined(SUPPORT_LWIP) && !defined(NRC7292)
	/* a DHCP bind (BOUND, its timers set): the lease goes into the
	 * retention first, so the fast connect record written for the new
	 * address takes it (a deep-sleep request copies it again) */
	struct netif *n = (vif_id >= 0 && vif_id < MAX_IF) ? nrc_netif[vif_id] : NULL;
	struct dhcp *dhcp = n ? netif_dhcp_data(n) : NULL;

	if (dhcp && dhcp_supplied_address(n))
		memcpy(nrc_ps_get_retention_info()->ip_info.dhcp_setting, dhcp,
		       sizeof(nrc_ps_get_retention_info()->ip_info.dhcp_setting));
#endif
	lmac_ps_set_ip_addr(ipaddr, netmask, gwaddr);
}

void set_standalone_dns_ipaddr(int vif_id, uint32_t ipaddr1, uint32_t ipaddr2)
{
#if !defined(NRC7292)
	system_modem_api_set_dns(ipaddr1, ipaddr2);
#endif
}

int set_standalone_hook_dhcp(int vif_id)
{
	/* The PS hook rejects AP+STA, so retain the STA IP mode here. */
	if (vif_id >= 0 && vif_id < VIF_MAX && lmac_is_sta(vif_id))
		system_modem_api_ps_set_ip_mode(1);
	WPA_DRIVER_PS_HOOK(WPA_PS_HOOK_TYPE_DHCP, &vif_id, NULL, 0);

	return -1;
}

int set_standalone_hook_static(int vif_id)
{
	/* The PS hook rejects AP+STA, so retain the STA IP mode here. */
	if (vif_id >= 0 && vif_id < VIF_MAX && lmac_is_sta(vif_id))
		system_modem_api_ps_set_ip_mode(0);
	WPA_DRIVER_PS_HOOK(WPA_PS_HOOK_TYPE_STATIC, &vif_id, NULL, 0);
	return -1;
}

#ifdef INCLUDE_EXT_RAM
bool check_support_ext_ram_on(void)
{
	return true;
}
#endif

#if defined(CONFIG_CRASH_HALT_ON_FAULT)
/* Overrides the weak default in system/nrc7394/system.c: halt after a fault
 * dump instead of resetting, so a debugger can inspect the crash state. */
uint8_t g_fault_halt_for_debug = 1;
#endif

#ifdef USE_EEPROM
#include "nrc_config.h"
#include "system_eeprom.h"

void update_sysconfig_location(void)
{
	nrc_config_set_config_location(CONFIG_IN_EEPROM);
	system_eeprom_set_config(EEPROM_I2C_CH, EEPROM_I2C_SCL,EEPROM_I2C_SDA,
		EEPROM_I2C_CLK, EEPROM_I2C_DEV_ADDR, EEPROM_WP_PIN, EEPROM_PAGE_WRITE_BUF_SIZE);
	system_eeprom_init();

	/*
	 * The write-protect pin is driven high from here on and never released.
	 * Pass the deep-sleep masks through the setters so that it is added to them
	 * (PS_GPIO_SYSTEM_OUT_HIGH_MASK): the pin then stays output-high while the
	 * device sleeps even if the application never configures deep-sleep GPIOs,
	 * and the ucode reuses the same masks on every sleep re-entry.
	 */
	ps_set_gpio_direction(ps_get_gpio_direction());
	ps_set_gpio_out(ps_get_gpio_out());
}

/*
 * nrc_config calls this once sysconfig and the RF calibration block have been copied
 * into retention memory. The EEPROM is never accessed afterwards, so hand its I2C pins
 * (SCL/SDA) back: on the 56-pin NRC7394 package they are shared with UART1 RTS/CTS.
 */
bool nrc_config_storage_release(void)
{
	system_eeprom_bus_release();
	return true;
}
#endif
