LITTLEFS_SRC  = $(LITTLEFS_BASE)
LITTLEFS_PORT = $(LITTLEFS_BASE)/port

INCLUDE += -I$(LITTLEFS_SRC) -I$(LITTLEFS_PORT)

VPATH += $(LITTLEFS_SRC) $(LITTLEFS_PORT) $(LITTLEFS_BASE)/../storage

# lfs.c is built by lfs_file_crc.c (a CRC per file around its file calls)
CSRCS += \
	lfs_file_crc.c \
	lfs_util.c \
	lfs_port.c \
	lfs_file_utils.c \
	lfs_log.c \
	lfs_cli_utils.c \
	lfs_file_set.c \
	storage_lfs.c \
	storage_nopair.c

# Bridge utility (only when FATFS + DISKIO are enabled)
ifeq ($(CONFIG_FATFS),y)
ifeq ($(CONFIG_DISKIO),y)
CSRCS += lfs_fatfs_bridge.c
endif
endif
