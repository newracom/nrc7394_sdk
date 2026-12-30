# WSIO tree node build settings, included from the Makefile of an application
# that runs a tree node (sample_wsio, sample_wsio_tree). The network is the
# application's wifi_user_config.h (SSID, security, channel, beacon
# interval), its build its .config (MAX_STA, HEAP_SIZE), the role NVS; the
# tree's behaviour the SDK's run-time settings (below). A DEFINE here reaches
# the SDK sources too (the app Makefile is included from make/image.mk before
# CFLAGS is used).

# A tree node needs the tree service: CONFIG_WSIO_TREE = n (WSIO's L2 alone,
# sdk/api/module.mk) stops here rather than at the link. Not in a library
# build (make/Makefile.nrc7394.base reads this file for the knobs only).
ifneq ($(LIBMODEM_BUILD),y)
ifeq ($(CONFIG_WSIO_TREE),n)
$(error CONFIG_WSIO_TREE = n: $(APP_NAME) runs a WSIO tree node, which needs the tree service - remove the line (sample_wsio_l2: WSIO's L2 alone))
endif
endif

# Bench console commands (make WSIO_DIAG_CLI=1; default 0): sample_wsio_tree
# "smartconn log"; the SDK's "wsio poll", "wsio qmode", "wsio dfail", "wsio
# stats clear", "wsio send" (sdk/api/wsio/api_wsio_tree_diag.c).
ifneq ($(WSIO_DIAG_CLI),)
DEFINE += -DWSIO_DIAG_CLI=$(WSIO_DIAG_CLI)
endif

# The tree's behaviour settings are the SDK's run-time settings (api_wsio_tree.h
# nrc_wsio_tree_cfg_t, docs/wsio.md "Settings"): their defaults are
# nrc_wsio_tree_cfg_default()'s, an application changes them with
# nrc_wsio_tree_cfg_set(), the console with "wsio cfg", the ATCMD root's
# host with AT+WSIOCFG. No make knob.

# Test / bench builds only: "wsio tpol <mode>",
# the old root "tree policy" as the separate settings in a row
# (probe responses, auth control interval); "wsio acked noack on|off" (a
# root that acks nothing: the nodes' dead rule on HW). make
# WSIO_TEST_CMDS=1; off by default, never in a field image.
ifneq ($(WSIO_TEST_CMDS),)
DEFINE += -DWSIO_TEST_CMDS=$(WSIO_TEST_CMDS)
endif
