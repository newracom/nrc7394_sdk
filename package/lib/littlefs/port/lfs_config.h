/*
 * LittleFS configuration for NRC7394 (tunable)
 *
 * Copyright (c) 2025
 * SPDX-License-Identifier: MIT
 */

#ifndef LFS_CONFIG_PORT_H
#define LFS_CONFIG_PORT_H

#include "lfs.h"
#include "lfs_port.h"  /* for LFS_BLOCK_SIZE, LFS_PORT_MIN_BLOCKS */

/*
 * Tunable parameters for the LittleFS port.
 *
 * These can be overridden at compile-time by defining them
 * before including this header, or via build system -D flags.
 */

/* Minimum read size (must be a power-of-two, aligned with HW) */
#ifndef LFS_PORT_READ_SIZE
#define LFS_PORT_READ_SIZE           256
#endif

/* Upper limit of a metadata log in a metadata block (lfs_config.metadata_max).
 * 0 = block_size (LittleFS default). A smaller value compacts smaller logs
 * (less work per compaction) but also lowers the inline file limit to
 * metadata_max/8. Must be a multiple of read_size and prog_size and divide
 * block_size. */
#ifndef LFS_PORT_METADATA_MAX
#define LFS_PORT_METADATA_MAX        0
#endif

/* Minimum program size (must be a power-of-two, aligned with HW) */
#ifndef LFS_PORT_PROG_SIZE
#define LFS_PORT_PROG_SIZE           256
#endif

/* Erase block size and count (typically provided by board config) */
#ifndef LFS_PORT_BLOCK_SIZE
#define LFS_PORT_BLOCK_SIZE          LFS_BLOCK_SIZE
#endif

/* LFS_PORT_BLOCK_COUNT (optional): at most this many blocks of the flash
 * map's USER_DATA region; not set: the whole region (lfs_port.h) */

/* Lookahead buffer size in bytes (multiple of 4, 8, or 32 bits) */
#ifndef LFS_PORT_LOOKAHEAD_SIZE
#define LFS_PORT_LOOKAHEAD_SIZE      64
#endif

/* Number of erase cycles before metadata areas are relocated */
#ifndef LFS_PORT_BLOCK_CYCLES
#define LFS_PORT_BLOCK_CYCLES        1000
#endif

/*
 * Backing buffers for cache and lookahead.
 * These define the actual static array sizes.
 */
#ifndef LFS_PORT_READ_BUFFER_SIZE
#define LFS_PORT_READ_BUFFER_SIZE    LFS_PORT_CACHE_SIZE
#endif

#ifndef LFS_PORT_PROG_BUFFER_SIZE
#define LFS_PORT_PROG_BUFFER_SIZE    LFS_PORT_CACHE_SIZE
#endif

#ifndef LFS_PORT_LOOKAHEAD_BUFFER_SIZE
#define LFS_PORT_LOOKAHEAD_BUFFER_SIZE  LFS_PORT_LOOKAHEAD_SIZE
#endif

/*
 * Block device prog/erase as lfs_port_init_config() installs them. The flash
 * op stats (CONFIG_NRC_FLASH_SPLIT_PROG, softap_many_sta_profile.mk) time each: the
 * ROM flash routines run with the IRQs masked. With them a program is split
 * into short ROM calls and skips its 0xff bytes (lfs_port_flash_prog), and
 * the raw flash calls serve the fast connect journal as well.
 */
#if defined(CONFIG_NRC_FLASH_SPLIT_PROG)
int lfs_port_prog_timed(const struct lfs_config *c, lfs_block_t block,
                        lfs_off_t off, const void *buffer, lfs_size_t size);
int lfs_port_erase_timed(const struct lfs_config *c, lfs_block_t block);
int lfs_port_flash_prog(uint32_t addr, const void *buffer, uint32_t size);
int lfs_port_flash_erase(uint32_t addr);
int lfs_port_flash_read(uint32_t addr, void *buffer, uint32_t size);
void lfs_port_flash_stats_take(uint32_t *erase_n, uint32_t *erase_max_us,
                               uint32_t *prog_n, uint32_t *prog_max_us,
                               uint32_t *prog_bytes);
#define LFS_PORT_PROG_FN             lfs_port_prog_timed
#define LFS_PORT_ERASE_FN            lfs_port_erase_timed
#else
#define LFS_PORT_PROG_FN             lfs_port_prog
#define LFS_PORT_ERASE_FN            lfs_port_erase
#endif

#endif /* LFS_CONFIG_PORT_H */