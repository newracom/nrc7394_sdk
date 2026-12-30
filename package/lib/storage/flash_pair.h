/*
 * flash_pair: the user data regions on two copies (block mirror).
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 *
 * Every erase/program of a region goes to its primary copy, then to the
 * secondary; reads use the primary. Two state sectors (state1 and state2,
 * the last 8 KB of the FOTA slot tail) form a ping-pong log:
 * a header (layout kind, which copy is primary, which secondary is being
 * rebuilt) and 8 B records. Before an operation its sector is recorded as
 * "open" (the one sector of the region that may differ after a power cut);
 * the background closes it once no operation is under way, and a boot
 * syncs a sector still open from the primary. A background compare after
 * boot repairs a sector that differs only where one copy is shown right
 * (LittleFS root metadata, nvs_flash page header), else counts it. The same
 * log keeps each region's status record. With no valid header (first boot
 * of the layout, or both state sectors lost) the primaries are taken as
 * valid and every secondary is rebuilt from its primary at that boot,
 * unless the tails hold data of others: then nothing is written and the
 * layer is off at that boot (FP_MODE_FOREIGN).
 */
#ifndef FLASH_PAIR_H
#define FLASH_PAIR_H

#include <stdbool.h>
#include <stdint.h>
#include "nrc_storage.h"
#include "storage_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    FP_MODE_UNKNOWN = 0,
    FP_MODE_NONE,           /* no layout in this map: plain flash */
    FP_MODE_NOLAYOUT,       /* no layout record (it could not be written) */
    FP_MODE_ACTIVE,
    FP_MODE_FOREIGN,        /* no layout record, data of others in the tails:
                               plain flash at this boot */
};

/* State log extension records: type FP_EXT_FIRST..FP_EXT_LAST, then nslots
 * (1..FP_EXT_MAX_SLOTS of 8 B), key, payload, crc16 (CCITT-FALSE, little
 * endian, last 2 bytes, over the rest). Every reader steps over them by
 * nslots; a sector switch carries the newest of each (type, key) verbatim,
 * also of types it does not know. */
#define FP_EXT_FIRST        0xE0u
#define FP_EXT_LAST         0xEFu
#define FP_EXT_MAX_SLOTS    8u

/* Region allocation (defined, written by nobody yet): key = region id (3..).
 * Taken from the NVS-side end of the reserve, toward the image; firmware
 * that does not know the region keeps the record and never writes there. */
#define FP_EXT_REGION       0xE1u
#define FP_EXT_REGION_SLOTS 2u
enum {
    FP_AREA_FW_TAIL = 0,
    FP_AREA_FOTA_TAIL = 1,
    FP_AREA_USER_DATA = 2,
};
typedef struct __attribute__((packed)) {
    uint8_t type;                   /* FP_EXT_REGION */
    uint8_t nslots;                 /* FP_EXT_REGION_SLOTS */
    uint8_t key;                    /* region id */
    uint8_t area;                   /* FP_AREA_* */
    uint16_t off_from_area_end_kb;  /* start, KB before the end of the area */
    uint16_t size_kb;
    uint8_t flags;
    uint8_t rsv[5];                 /* 0 */
    uint16_t crc16;                 /* over the 14 bytes before */
} fp_ext_region_t;
#ifndef __cplusplus
_Static_assert(sizeof(fp_ext_region_t) == FP_EXT_REGION_SLOTS * 8u, "fp_ext_region_t");
#endif

/* Address-level access for the platform's flash HAL: mirrored regions go to
 * both copies (reads to the primary), guarded ranges (the slot tails, which
 * hold the B copies and the state sectors) are refused. 0 or -1. */
int storage_read(uint32_t addr, void *buf, uint32_t len);
/** Bit r: reads of region r's primary range go to it as they are (set by
 * storage_read once the layer is up; for a port's fast path) */
extern volatile uint8_t flash_pair_direct;
int storage_write(uint32_t addr, const void *buf, uint32_t len);
int storage_erase(uint32_t addr, uint32_t len);
/** The range touches a guarded area */
bool storage_guarded(uint32_t addr, uint32_t len);

int flash_pair_mode(void);
/** state1 holds a valid layout header */
bool flash_pair_state1_valid(void);
/** Absolute address of the primary (copy 0) or secondary (copy 1) of r */
uint32_t flash_pair_base(nrc_storage_region_t r, int copy);
uint32_t flash_pair_size(nrc_storage_region_t r);
bool flash_pair_mirrored(nrc_storage_region_t r);
/** Region-relative erase/program on both copies */
int flash_pair_write(nrc_storage_region_t r, uint32_t off, const void *buf, uint32_t len);
int flash_pair_erase(nrc_storage_region_t r, uint32_t off, uint32_t len);
/** The secondary of r holds a whole copy (not being rebuilt) */
bool flash_pair_whole(nrc_storage_region_t r);
/** Copy one sector of r from copy src (0/1) onto the other */
int flash_pair_repair(nrc_storage_region_t r, uint32_t sec, int src);
/** Serve r from the other copy, in RAM only; false when it is not whole */
bool flash_pair_try_other(nrc_storage_region_t r);
void flash_pair_back(nrc_storage_region_t r);
/** After try_other: keep it; the old primary is rebuilt from it now */
void flash_pair_keep(nrc_storage_region_t r);
/** The secondary is rebuilt whole from the primary now */
void flash_pair_stale(nrc_storage_region_t r);
/** One step of background work; false when there is none */
bool flash_pair_poll(void);

/* status records */
void flash_pair_event(nrc_storage_region_t r, nrc_storage_state_t st);
/** An event whose work is about to start (a format): recorded first, so a
 *  power cut during the work still reports it; done() closes it */
void flash_pair_intent(nrc_storage_region_t r, nrc_storage_state_t st);
void flash_pair_intent_done(nrc_storage_region_t r);
bool flash_pair_intent_pending(nrc_storage_region_t r, nrc_storage_state_t *st);
/** r could not be mounted/opened (on) and is disabled at this boot: status
 *  NRC_STORAGE_STATE_UNAVAILABLE (recorded once per boot). Off at each
 *  successful open: a recorded state 6 is closed by a STATUS OK (counters
 *  kept), at this boot or a later one */
void flash_pair_unavailable(nrc_storage_region_t r, bool on);

/* layout record: the secondaries in stale_mask are rebuilt from their primary */
int flash_pair_establish(uint8_t stale_mask);
/** USER_FS sector sec differs between copies a and b: the copy (0/1) shown
 *  right, or -1 (storage_lfs.c; the default verifies nothing) */
int storage_lfs_verify(uint32_t sec, const uint8_t *a, const uint8_t *b);
/** USER_FS sector sec still differs where storage_lfs_verify() cannot tell:
 *  decided by the CRC of the file it belongs to, and repaired. The copy
 *  repaired from (0/1), -1 neither shown right, -2 busy (ask again later),
 *  -3 no longer differs (the default verifies nothing) */
int storage_lfs_scrub_file(uint32_t sec);
/** A file whose CRC did not match was found in r */
void flash_pair_crc_error(nrc_storage_region_t r);
/** First 32 B of block 0 or 1 of [addr] hold the LittleFS magic */
bool flash_pair_fs_magic(uint32_t addr);

#ifdef FLASH_PAIR_TEST
void flash_pair_test_reset(void);
uint8_t flash_pair_test_flags(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* FLASH_PAIR_H */
