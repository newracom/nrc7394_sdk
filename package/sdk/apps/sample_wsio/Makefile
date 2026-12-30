# This sample's sources are the WSIO variant (INCLUDE_WSIO) - its own switch,
# not the SDK's: WSIO is in both base libraries (make/Makefile.nrc7394.base).
CONFIG_WSIO = y

# the node: sample_wsio_tree's node steps (sample_wsio_tree/wsio/wsio_node.c
# and its parts, wsio_node_i.h)
# on wifi_common's Wi-Fi config and the tree service's node part, and the
# consoles (wifi_common/smart_conn_console.c, sample_wsio_tree/wsio/wsio_console.c)
WSIO_NODE_DIR := $(SDK_APPS)/sample_wsio_tree/wsio
VPATH += $(WSIO_NODE_DIR)
INCLUDE += -I$(WSIO_NODE_DIR)

CSRCS += \
	sample_wsio.c \
	wsio_node.c \
	multi_role_config.c \
	wifi_relay_service.c \
	sc_config.c \
	wsio_role.c \
	smart_conn_console.c \
	wsio_console.c

# No make parameters for the node's settings: Wi-Fi and tree timing are
# wifi_user_config.h's, the station ceiling, heap and Smart Connection .config's,
# the role NVS "wsio_role" (u8; console "role"). wifi_common/wsio_knobs.mk
# applies .config's and has the one bench knob, make WSIO_DIAG_CLI=1.
include $(SDK_WIFI_COMMON)/wsio_knobs.mk

include $(SDK_WIFI_COMMON)/module.mk
