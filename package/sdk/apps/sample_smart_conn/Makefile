CSRCS += \
	sample_smart_conn.c \
	multi_role_config.c \
	wifi_relay_service.c \
	nrc_udp_comm.c \
	wifi_provision.c \
	multi_role_util.c \
	multi_role_stats.c \
	multi_role_status.c \
	multi_role_iperf.c \
	app_debug.c \
	link_status_push_client.c \
	link_status.c \

ifeq ($(CONFIG_EPAPER),y)
CSRCS += \
	epd_status_display.c
endif

# Smart Connection implementation lives in the SDK library
# (sdk/api/smart_conn/). The app only calls its public API
# (api_smart_conn.h); CONFIG_SMART_CONNECTION still gates the app-side usage
# via -DSMART_CONNECTION_ENABLE in .config.
#
# Smart Connection is the AID-path one (make CONFIG_SMART_CONN = 2, the
# default for 4 MB flash: sdk/api/module.mk; a 2 MB image has v1.3's, y). The sample also has its console and its
# tuning in NVS (wifi_common/smart_conn_console.c: scgrace, scweak, scscore,
# scrssi, scrssioff, scrssiclear, scsigmin, scsigmargin, scdead, scfind;
# multi_role_config.c applies the saved tuning before the start) and, from
# the library, the "sc" command (Rescue Probe, relay beacon off: off unless
# "sc rp on" and "sc bp on"). The sources still build against v1.3's Smart
# Connection (y: 2 MB flash, the legacy library: sdk/api/module.mk),
# without the console. The value is final only after this file:
# sdk/api/module.mk gives a source tree build its value, the library's
# .config gives an SDK package build its value
# (make/Makefile.nrc7394.sdk.release) - so the test is deferred: CSRCS is
# expanded where the objects are listed (make/Makefile.common), with the
# value the C code is compiled with (INCLUDE_SMART_CONN).
ifeq ($(CONFIG_SMART_CONNECTION),y)
CSRCS += $(if $(filter 2,$(CONFIG_SMART_CONN)),smart_conn_console.c)
endif

ifeq ($(CONFIG_BCAST_FOTA_STA),y)
CSRCS += \
	multi_role_bfota.c
endif

ifeq ($(CONFIG_TCP_FOTA),y)
CSRCS += \
	multi_role_directory.c \
	multi_role_tfota_server.c \
	multi_role_tfota_client.c \
	multi_role_register.c \
	app_feature_cfg.c
endif

ifeq ($(CONFIG_IDLE_POWER_SAVE),y)
CSRCS += \
	multi_role_ps.c
endif


ifeq ($(CONFIG_PING_ON_WIFI_CONNECT),y)
CSRCS += \
	ping_on_wifi_connect.c
endif

ifeq ($(CONFIG_NANOPB),y)
CSRCS += \
	link_status.pb.c
endif

include $(SDK_WIFI_COMMON)/module.mk
