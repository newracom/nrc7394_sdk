/*
 * The storage layer's calls from LittleFS, for an image built without it
 * (2 MB flash: no backup copies). Weak: flash_pair.c and the platform's
 * port replace them where the layer is built. Built without link time
 * optimisation (make/Makefile.nrc7394.sdk.release), which would build these
 * into the callers in place of the library's functions.
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

#include "flash_pair.h"
#include "storage_port.h"

#define NOPAIR __attribute__((weak))

NOPAIR uint32_t flash_pair_base(nrc_storage_region_t r, int copy) { (void)r; (void)copy; return 0; }
NOPAIR bool flash_pair_mirrored(nrc_storage_region_t r) { (void)r; return false; }
NOPAIR bool flash_pair_whole(nrc_storage_region_t r) { (void)r; return false; }
NOPAIR bool flash_pair_fs_magic(uint32_t addr) { (void)addr; return false; }
NOPAIR int flash_pair_repair(nrc_storage_region_t r, uint32_t sec, int src) { (void)r; (void)sec; (void)src; return -1; }
NOPAIR bool flash_pair_try_other(nrc_storage_region_t r) { (void)r; return false; }
NOPAIR void flash_pair_back(nrc_storage_region_t r) { (void)r; }
NOPAIR void flash_pair_keep(nrc_storage_region_t r) { (void)r; }
NOPAIR void flash_pair_stale(nrc_storage_region_t r) { (void)r; }
NOPAIR void flash_pair_crc_error(nrc_storage_region_t r) { (void)r; }
NOPAIR void flash_pair_event(nrc_storage_region_t r, nrc_storage_state_t st) { (void)r; (void)st; }
NOPAIR void flash_pair_intent(nrc_storage_region_t r, nrc_storage_state_t st) { (void)r; (void)st; }
NOPAIR void flash_pair_intent_done(nrc_storage_region_t r) { (void)r; }
NOPAIR bool flash_pair_intent_pending(nrc_storage_region_t r, nrc_storage_state_t *st) { (void)r; (void)st; return false; }
NOPAIR void flash_pair_unavailable(nrc_storage_region_t r, bool on) { (void)r; (void)on; }

NOPAIR int nrc_storage_status(nrc_storage_region_t region, nrc_storage_info_t *info) { (void)region; (void)info; return -1; }
NOPAIR int nrc_storage_status_clear(nrc_storage_region_t region) { (void)region; return -1; }

NOPAIR bool storage_port_scrub_allowed(void) { return false; }
NOPAIR const uint8_t *storage_port_map(uint32_t addr) { (void)addr; return NULL; }
NOPAIR int storage_port_read(uint32_t addr, void *buf, uint32_t len) { (void)addr; (void)buf; (void)len; return -1; }

NOPAIR void storage_port_log(int level, const char *fmt, ...)
{
    va_list ap;

    printf("%s", level <= 0 ? "[INFO] " : level == 1 ? "[WARN] " : "[ERROR] ");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}
