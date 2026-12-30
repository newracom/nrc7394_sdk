# sample_wsio_l2: WSIO's L2 transport alone (api_wsio.h), no tree service,
# no Canopy, no Smart Connection (docs/wsio.md "Build switches"):
#   make select target=nrc7394.standalone APP_NAME=sample_wsio_l2 && make
# and from the SDK package directory:
#   make select target=nrc7394.sdk.release APP_NAME=sample_wsio_l2 && make
# This sample's sources are the WSIO variant (INCLUDE_WSIO) - its own switch,
# not the SDK's: WSIO is in both base libraries (make/Makefile.nrc7394.base).
CONFIG_WSIO = y
# WSIO's L2 alone (sdk/api/module.mk): the source tree compiles no tree
# service and no Canopy (Smart Connection: the base's, not linked); a package
# links the base library, whose tree service the linker leaves out
# (make/Makefile.nrc7394.sdk.release)
CONFIG_WSIO_TREE = n

CSRCS += \
	sample_wsio_l2.c

include $(SDK_WIFI_COMMON)/module.mk
