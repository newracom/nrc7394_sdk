/*
 * Storage layout: the user data regions, their backup copies and the guarded
 * slot tails, derived from the flash memory map at run time.
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 */
#ifndef STORAGE_LAYOUT_H
#define STORAGE_LAYOUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_SECTOR      0x1000u
#define STORAGE_NVS_SIZE    0x4000u     /* USER_NVS */
#define STORAGE_USER_FS     0x19000u    /* USER_DATA = USER_FS A, 100 KB */
#define STORAGE_CRED        0x4000u
/* SYS_NVS size in KB: the slot tails and the image limit follow from it (the
 * Makefiles read this line) */
#define STORAGE_SYS_NVS_KB  64
#define STORAGE_SYS_NVS     (STORAGE_SYS_NVS_KB * 1024u)
/* at the end of each slot; the FW tail is exactly its backups */
#define STORAGE_TAIL        (STORAGE_CRED + STORAGE_SYS_NVS + STORAGE_USER_FS)
#define STORAGE_FLASH_MIN   0x400000u   /* smaller flashes have no layout */

/* Inputs, from the flash map. *_end: the next map entry above the region. */
typedef struct {
    uint32_t flash_size;
    uint32_t fw, fw_end;
    uint32_t fota, fota_end;
    uint32_t user_data, user_data_end;
    uint32_t user_nvs;                  /* USER_CONFIG_1 */
} storage_memmap_t;

/*
 * Flash of 4 MB and up only.
 * USER_FS A  = USER_DATA, which must be STORAGE_USER_FS (else no layout)
 * USER_NVS A = USER_CONFIG_1, 16 KB
 * slot       = min(FW slot, FOTA slot); image_max = slot - STORAGE_TAIL
 * Each part at a fixed distance from the end of its slot:
 *   FW tail    CRED B | SYS_NVS B | USER_FS B
 *   FOTA tail  reserve | USER_NVS B | SYSCONFIG B | RF_CAL B | CRED A |
 *              SYS_NVS A | state1 | state2
 * Used here: USER_FS B, USER_NVS B and the state sectors; the other slots are
 * reserved (addresses fixed, never written). Reserve is taken only from its
 * NVS-side end, growing toward the image; the image never grows into it.
 * Every allocation from it is recorded in the layout record; a firmware that
 * finds a region record it does not know keeps its own regions and skips
 * that one.
 */
typedef struct {
    uint32_t user_fs_a, user_fs_b, user_fs_size;
    uint32_t user_nvs_a, user_nvs_b;
    uint32_t state1, state2;
    uint32_t cred_a, cred_b, sys_nvs_a, sys_nvs_b;  /* reserved */
    uint32_t sys_config_b, rf_cal_b;                /* reserved */
    uint32_t fw_tail, fota_tail, tail;
    uint32_t image_max;
} storage_layout_t;

/*
 * Extra firmware areas of the app (EXT_FW_AREA_FW_KB / EXT_FW_AREA_FOTA_KB in
 * its Makefile): each at the end of the FW / FOTA image area, right below the
 * slot tail (which never moves). The image limit is the image area less the
 * larger of the two. An app that declares one carries this record in its
 * image (sdk/core/nrc_user_app.c); the flashing tools find it by its magic.
 */
#define EXT_FW_AREA_MAGIC   "NRCEXTFW"
#define EXT_FW_AREA_VERSION 1u
typedef struct {
    char magic[8];          /* EXT_FW_AREA_MAGIC, zero when none is declared */
    uint32_t version;       /* EXT_FW_AREA_VERSION */
    uint32_t fw_size;       /* bytes at the end of the FW image area */
    uint32_t fota_size;     /* bytes at the end of the FOTA image area */
    uint32_t image_limit;   /* the image limit on the default 4 MB map */
} ext_fw_area_t;
extern const ext_fw_area_t nrc_ext_fw_area;

/** The larger extra firmware area: what it takes from the image limit */
uint32_t ext_fw_area_max(void);

/** 0, or -1 when the map cannot hold the layout (l untouched) */
int storage_layout_calc(const storage_memmap_t *m, storage_layout_t *l);

/** The boot loader's default map of a 2 MB or 4 MB flash; -1 for other sizes */
int storage_layout_default(uint32_t flash_size, storage_memmap_t *m);

#ifdef __cplusplus
}
#endif

#endif /* STORAGE_LAYOUT_H */
