APP_DIR := ./sdk/apps/sample_w5500_eth
# setting.html is sent from flash (web_service.c), as a C array: the header is
# checked against the page content on every build.
ifneq ($(shell sh $(APP_DIR)/gen_setting_html.sh >/dev/null 2>&1 || echo failed),)
$(error sample_w5500_eth: setting_html_bin.h was not generated (gen_setting_html.sh needs od, sed and cmp))
endif

CSRCS += \
	w5500_example_main.c \
	web_service.c \
	wifi_service.c \
	button_action.c

DEFINE += -DSUPPORT_ETHERNET_ACCESSPOINT

# The settings form is a GET: all its fields are in the request line. With a
# 63-character passphrase and a 32-character SSID that is past the HTTP
# server's own 512 bytes.
DEFINE += -DHTTPD_MAX_URI_LEN=1024

# The most devices on each side of the bridge (HaLow stations, wired hosts):
# it sizes the ARP table (one entry each) and the bridge's address table (both
# sides). The SDK's own sizes are 100 and 128. make W5500_ETH_MAX_DEVICES=n
# (at most 127), or the two -D values directly.
W5500_ETH_MAX_DEVICES ?= 32
DEFINE += -DARP_TABLE_SIZE=$(W5500_ETH_MAX_DEVICES)
DEFINE += -DNRC_ETH_BRIDGE_FDB_DYNAMIC=$(shell expr $(W5500_ETH_MAX_DEVICES) \* 2)

# The NAT's tables (network mode 1): the TCP, UDP and ICMP flows it follows at
# a time, each; a new flow past that takes the oldest one's place. The SDK's
# own size is 64 of each. make W5500_ETH_NAT_ENTRIES=n.
W5500_ETH_NAT_ENTRIES ?= 32
DEFINE += -DLWIP_NAT_TCP_MAX=$(W5500_ETH_NAT_ENTRIES)
DEFINE += -DLWIP_NAT_UDP_MAX=$(W5500_ETH_NAT_ENTRIES)
DEFINE += -DLWIP_NAT_ICMP4_MAX=$(W5500_ETH_NAT_ENTRIES)

DEFINE += -DENABLE_ETHERNET_INTERRUPT
DEFINE += -DNRC_DHCP_SET_BROADCAST_FLAG=1
DEFINE += -DENABLE_RESET_BUTTON=0

ifeq ($(CONFIG_W5500_FOTA),y)
CSRCS += sample_w5500_fota.c

ifneq ($(FOTA_SERVER_URL),)
DEFINE += -DW5500_FOTA_SERVER_URL=\"$(FOTA_SERVER_URL)\"
endif
endif

include $(SDK_WIFI_COMMON)/module.mk
