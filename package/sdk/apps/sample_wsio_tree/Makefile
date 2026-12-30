# sample_wsio_tree: sample_smart_conn over WSIO, a WSIO tree node
# (docs/sample_smart_conn_l2.md):
#   make select target=nrc7394.standalone APP_NAME=sample_wsio_tree && make
# One image for every role (NVS "system_role"), no make parameters: Wi-Fi and
# tree timing are this directory's wifi_user_config.h, the rest its .config.
#
# The vendor main (sample_smart_conn.c) and the app parts that need no IP
# are sample_smart_conn's (SC_DIR) as they are; the replacements of its IP
# parts are this directory's, the WSIO parts this directory's wsio/
# (sample_wsio builds the node steps from there too). Object files are flat
# ($(OBJ_PATH)/<name>.c.o): a file name has to stay unique across the
# directories.
#
# Replaced:
#   nrc_udp_comm.c       UDP sockets            -> multi_role_wsio_comm.c (same API over WSIO)
#   multi_role_config.c, wifi_relay_service.c   role start with DHCP / bridge /
#                        static IP              -> multi_role_wsio.c (the node
#                        steps of wsio/wsio_node.c, the tree service's node part)
#   multi_role_status.c  lwIP, the DHCP server's device list -> multi_role_wsio.c
#   link_status_push_client.c's UDP task        -> wsio/multi_role_report.c through
#                        sendto_network() (the payload builder is shared)
# Not built (each needs IP):
#   multi_role_iperf.c          iperf: lwIP TCP/UDP
#   wifi_provision.c            provisioning messages: lwIP sockets, DHCP server
#   multi_role_util.c, multi_role_stats.c   netif / ARP / DHCP server helpers
#   multi_role_bfota.c          broadcast FOTA: lwIP UDP socket
#   multi_role_directory.c, multi_role_register.c   own lwIP sockets (UDP +
#                               TCP list query), not nrc_udp_comm.h
#   multi_role_tfota_client.c, multi_role_tfota_server.c   TCP
#   app_feature_cfg.c           TFOTA / directory settings (inet_addr)
#   ping_on_wifi_connect.c      ICMP -> the WSIO echo (wsio/multi_role_report.c)
#   multi_role_ps.c             nrc_lwip.h (off in .config)
#   epd_status_display.c        nrc_lwip.h -> wsio/multi_role_epd.c (test build)
#   lib/tcp_cli                 TCP
# This sample's sources are the WSIO variant (INCLUDE_WSIO: sample_smart_conn's
# lwIP parts left out, wsio/'s node steps in) - its own switch, not the
# SDK's: WSIO is in both base libraries (make/Makefile.nrc7394.base).
CONFIG_WSIO = y

SC_DIR := $(SDK_APPS)/sample_smart_conn
WT_DIR := $(SDK_APPS)/sample_wsio_tree

# after -I$(SDK_PROJECT): this directory's wifi_user_config.h is the one
VPATH += $(WT_DIR):$(WT_DIR)/wsio:$(SC_DIR)
INCLUDE += -I$(WT_DIR)/wsio -I$(SC_DIR)

CSRCS += \
	sample_smart_conn.c \
	app_debug.c \
	link_status.c \
	link_status_push_client.c \
	link_status.pb.c \
	multi_role_wsio_comm.c \
	multi_role_wsio.c \
	smart_conn_console.c

# wsio/: the node steps (wsio_node.c, the role's steps; multi_role_config.c,
# the Wi-Fi config and the node's settings; wifi_relay_service.c, the
# SoftAPs; sc_config.c, Smart Connection's parameters, first join and start;
# sample_wsio builds them too - VPATH finds wsio/'s multi_role_config.c and
# wifi_relay_service.c before SC_DIR's, which are not built) and their console
# (wsio_console.c), RX and task (multi_role_wsio_app.c), the root's status collector -
# model (multi_role_collector.c) and its console sink
# (multi_role_collector_print.c) -, a node's reporter
# (multi_role_report.c), CTRL (multi_role_ctrl.c), the "smartconn" command
# (multi_role_wsio_cli.c), the root console's host interface for Canopy
# ("wsioh", multi_role_wsio_host.c: off until a host turns it on)
CSRCS += \
	wsio_node.c \
	multi_role_config.c \
	wifi_relay_service.c \
	sc_config.c \
	wsio_role.c \
	wsio_console.c \
	multi_role_wsio_app.c \
	multi_role_collector.c \
	multi_role_collector_print.c \
	multi_role_report.c \
	multi_role_ctrl.c \
	multi_role_wsio_cli.c \
	multi_role_wsio_host.c

# firmware identity and board number (docs/wsio.md,
# multi_role_fwid.c), the EPD status display (multi_role_epd.c, the WSIO
# replacement of epd_status_display.c, which needs lwIP)
CSRCS += \
	multi_role_fwid.c \
	multi_role_epd.c

# the FOTA (multi_role_fota.c): the SDK's receiver with this build's hooks,
# the SDK's root sender polled (EPD, summary) - the Canopy module's
# (in both base libraries, CONFIG_CANOPY from the base; with it
# off multi_role_fota.h stands in: no FOTA, the CTRL ops that serve it refused)
ifeq ($(CONFIG_CANOPY),y)
CSRCS += \
	multi_role_fota.c
endif

# Smart Connection from .config; the one make knob, WSIO_DIAG_CLI=1 (bench
# console commands)
include $(SDK_WIFI_COMMON)/wsio_knobs.mk

include $(SDK_WIFI_COMMON)/module.mk
