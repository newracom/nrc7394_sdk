# Compatibility only: the WSIO tree node build profile of earlier SDKs. The
# samples no longer include it; an application's .config that still does
# builds as it did, without a change:
#
#   - the base: what this file set (WSIO's L2 service, NVS, Smart Connection,
#     Canopy, fast connect with LittleFS, the many-station SoftAP's settings)
#     is in the 210-station base now, which CONFIG_AP_MANY_STA = y selects
#     (make/Makefile.nrc7394.select, make/Makefile.nrc7394.base) - set here
#     unless the application asks for lwIP (CONFIG_LWIP = y in its .config or
#     on the make command line: the dual image of earlier SDKs, now the
#     65-station base);
#   - CONFIG_WSIO = y (a sample whose own sources choose their WSIO variant)
#     and CONFIG_NVS_FLASH = y (Smart Connection's and the tree's keys), the
#     two settings of this file that are the application's own (the tree
#     service comes with CONFIG_WSIO, CONFIG_WSIO_TREE's default y:
#     sdk/api/module.mk).
#
# A new application writes CONFIG_AP_MANY_STA = y in its .config instead of
# including this file (docs/wsio.md).

CONFIG_WSIO = y
CONFIG_NVS_FLASH = y
# (expanded when make/Makefile.nrc7394.select reads it, after the whole
# .config: NRC_LWIP_ASKED is CONFIG_LWIP as the application or the make
# command line set it, empty at the SDK's default)
CONFIG_AP_MANY_STA ?= $(if $(filter y,$(NRC_LWIP_ASKED)),n,y)
