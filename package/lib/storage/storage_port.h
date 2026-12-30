/*
 * What a platform provides to the storage layer (flash_pair.c). Raw flash
 * access here is never guarded or mirrored.
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 */
#ifndef STORAGE_PORT_H
#define STORAGE_PORT_H

#include <stdbool.h>
#include <stdint.h>
#include "storage_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The layout of this device's map (or its size's default); -1: none */
int storage_port_layout(storage_layout_t *l);
/** Image lengths in FW_INFO and FOTA_INFO, as stored (0xFFFFFFFF: none) */
void storage_port_images(uint32_t *fw, uint32_t *fota);
/** Flash as memory, for compares and record scans */
const uint8_t *storage_port_map(uint32_t addr);
int storage_port_read(uint32_t addr, void *buf, uint32_t len);
int storage_port_write(uint32_t addr, const void *buf, uint32_t len);
int storage_port_erase(uint32_t addr, uint32_t len);
/** A short exclusive section (no other task runs flash_pair code), nestable */
void storage_port_lock(void);
void storage_port_unlock(void);
/** Run flash_pair_poll() from a background context soon, and again while it returns true */
void storage_port_kick(void);
/** The background A/B compare may run at this boot */
bool storage_port_scrub_allowed(void);
/** USER_NVS: pages of a copy whose header is damaged (0 if not checked) */
int storage_port_nvs_bad_pages(uint32_t addr, uint32_t size);
/** 0 info, 1 warning, 2 error */
void storage_port_log(int level, const char *fmt, ...);

/** At a boot with no layout record, before the slot tails are checked for
 * data of others: an app erases its own old tail data here, with
 * storage_port_erase() only. Weak, empty by default. */
void nrc_storage_prepare_tails(void);

#ifdef __cplusplus
}
#endif

#endif /* STORAGE_PORT_H */
