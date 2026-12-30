/*
 * LittleFS Port for NRC7394
 *
 * Copyright (c) 2025
 * SPDX-License-Identifier: MIT
 */

#ifndef LFS_PORT_H
#define LFS_PORT_H

#include "lfs.h"
#include <stdint.h>
#include <stdbool.h>

/*
 * Flash configuration for NRC7394. The volume is USER_FS A, the flash map's
 * whole USER_DATA region (lib/storage/storage_layout.h): 0x3DA000 / 100 KB
 * on the 4 MB map, 0x1E6000 / 100 KB on the 2 MB factory map, and a map read
 * from flash (SF_MEM_MAP) as it says; its backup copy is the tail of the
 * firmware slot. A map that cannot hold the layout keeps the volume without
 * a backup. A map without the region (or with less
 * than LFS_PORT_MIN_BLOCKS blocks) has no volume: lfs_port_init() fails. The
 * address and the block count of a mounted volume are its config's
 * (lfs->cfg->context, lfs->cfg->block_count).
 */
#define LFS_BLOCK_SIZE      4096         /* 4KB erase block */
#define LFS_PAGE_SIZE      256         /* 256B  */
#define LFS_PORT_MIN_BLOCKS 2            /* LittleFS's superblock pair */

/* the flash map's USER_DATA region: its address and its size in blocks (0: none) */
uint32_t lfs_port_region_address(void);
uint32_t lfs_port_region_blocks(void);

/*
 * v1.3's names for the volume, kept for code written against v1.3 (its
 * sample_littlefs_flash used LFS_BLOCK_COUNT). They give the volume this
 * map really has, read at run time: 0x3DA000, 100 KB, 25 blocks on the
 * 4 MB map; 0x1E6000, 100 KB, 25 blocks on the 2 MB map; 0 on a map without
 * the region. No longer constants: not usable in #if or a static initialiser.
 */
#define LFS_FLASH_START_ADDRESS     lfs_port_region_address()
#define LFS_BLOCK_COUNT             lfs_port_region_blocks()
#define LFS_FLASH_SIZE              (LFS_BLOCK_COUNT * LFS_BLOCK_SIZE)

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the LittleFS porting layer
 *
 * Performs platform-specific initialization required for LittleFS operation,
 * such as allocating work buffers, preparing the block device driver, and
 * optionally creating thread-safety primitives when enabled.
 *
 * The volume is kept on two copies (nrc_storage.h); a damaged copy is
 * served from the other one. Erased flash (or a first format cut short) is
 * formatted. A volume that does not mount on either copy is recovered so
 * that the device keeps working: of fewer blocks than the region it is
 * grown (files kept), else it is formatted (every file lost). Each is
 * logged as a WARN
 * and kept for nrc_storage_status(NRC_STORAGE_USER_FS).
 *
 * @return 0 on success
 * @return Negative error code on failure
 *
 * @note Must be called once before any LittleFS operation is used.
 * @note When @ref LFS_THREAD_SAFE_ENABLE is enabled, this function may
 *       create mutex/semaphore resources used during filesystem operations.
 */
int lfs_port_init(void);

/**
 * @brief Format and remount the LittleFS volume managed by the port layer
 *
 * This is destructive and removes every file in the LittleFS partition
 * (both copies), also when no volume is mounted. The storage status
 * (nrc_storage_status()) is kept.
 * The filesystem is remounted before returning so subsequent file APIs can
 * be used without another explicit init call.
 *
 * @return 0 on success
 * @return Negative error code on failure
 */
int lfs_port_format(void);

/**
 * @brief Mount the LittleFS volume, without formatting it
 *
 * As lfs_port_init() (a volume that does not mount is recovered the same
 * way), but erased flash is not formatted.
 *
 * @return 0 on success (or already mounted), negative when it did not mount
 */
int lfs_port_mount(void);

/**
 * @brief Remount the port's volume after a failed write, before the next one
 *
 * After LFS_ERR_NOSPC or LFS_ERR_CORRUPT LittleFS is only safe again after
 * an unmount and mount (upstream issue #760); a create out of metadata space
 * returns LFS_ERR_NAMETOOLONG, handled the same. Call it with the error of a
 * failed LittleFS call once the caller's own files are closed, before any
 * further write; with any other value (e.g. 0) it only runs a remount still
 * pending because files or dirs were open at the time.
 *
 * @return err, unchanged
 */
int lfs_port_recover(int err);

/**
 * @brief Whether a remount waits for open files or dirs to close
 *
 * No write is safe until then; the port's helpers skip their cleanup writes.
 */
bool lfs_port_remount_pending(void);

/**
 * @brief Gate for a write: run a pending remount, refuse while it still waits
 *
 * @return 0, or LFS_ERR_NOSPC while open files or dirs hold the remount back
 */
int lfs_port_write_gate(void);


/**
 * @brief Get the LittleFS instance managed by the port layer
 *
 * Returns a pointer to a global/static LittleFS context (`lfs_t`) that is
 * internally managed by the porting layer. The returned instance is already
 * initialized, mounted, and ready for file system operations.
 *
 * @return Pointer to valid `lfs_t` instance
 * @return NULL if LittleFS has not been initialized or mount failed
 *
 * @note Caller must treat the returned pointer as non-owning and should not
 *       directly free or reset the instance.
 */
lfs_t* lfs_port_get_instance(void);

/*
 * File CRC (lfs_file_crc.c). Every file written through lfs_file_open() or
 * lfs_file_opencfg() keeps the CRC-32 of its content in a custom attribute
 * (LFS_PORT_CRC_ATTR), committed with the file's metadata and so atomic
 * with its data. A read that reaches the end of the file in order checks
 * it: on a mismatch it returns LFS_PORT_ERR_CRC (the data read is wrong),
 * counts it in nrc_storage_status(NRC_STORAGE_USER_FS).crc_errors and, when
 * the backup copy of the file matches, repairs the file from it (read it
 * again). A file without the attribute (written by older firmware) is read
 * unchecked and gets one at its next write.
 *
 * LFS_PORT_O_NOCRC (an open flag): write this file without a CRC; ignored
 * for files under /sys.
 */
#define LFS_PORT_CRC_ATTR   0x43
#define LFS_PORT_O_NOCRC    0x8000
#define LFS_PORT_ERR_CRC    (-74)

/* the port's file system lock, without waiting (the background compare) */
bool lfs_port_trylock(void);
void lfs_port_unlock(void);


/**
 * @brief Read data from the underlying block device
 *
 * Called by LittleFS whenever it needs to read raw data from storage.
 * Reads `size` bytes from block `block` at offset `off` into `buffer`,
 * according to the layout specified by @ref lfs_config.
 *
 * @param c      Pointer to LittleFS configuration
 * @param block  Block index to read from
 * @param off    Offset within block (in bytes)
 * @param buffer Destination buffer for data
 * @param size   Number of bytes to read
 *
 * @return 0 on success
 * @return Negative error code on failure
 *
 * @warning Must return data exactly as stored; any bit-flip/dedup logic must
 *          be done below this layer or disabled entirely.
 */
int lfs_port_read(const struct lfs_config *c, lfs_block_t block,
                  lfs_off_t off, void *buffer, lfs_size_t size);


/**
 * @brief Program (write) data to the underlying block device
 *
 * Writes `size` bytes from `buffer` into block `block` at offset `off`,
 * using the storage backend defined by the platform.
 *
 * Implementations must obey LittleFS program constraints, such as:
 * - Writes are idempotent and bit-wise AND operations
 * - Writes may not exceed block boundaries
 *
 * @param c       Pointer to LittleFS configuration
 * @param block   Block index to write to
 * @param off     Offset within block (in bytes)
 * @param buffer  Source buffer containing data
 * @param size    Number of bytes to write
 *
 * @return 0 on success
 * @return Negative error code on failure
 *
 * @note Some hardware requires write alignment; caller must handle padding.
 * @note Many flash devices cannot change 0 → 1 without erase.
 */
int lfs_port_prog(const struct lfs_config *c, lfs_block_t block,
                  lfs_off_t off, const void *buffer, lfs_size_t size);


/**
 * @brief Erase a block on the underlying storage device
 *
 * Erases a single block, resetting it to the default erased state
 * (typically all bits set to 1). This operation is destructive and must
 * ensure that all previous data is removed.
 *
 * @param c     Pointer to LittleFS configuration
 * @param block Block index to erase
 *
 * @return 0 on success
 * @return Negative error code on failure
 *
 * @warning Erase operations are slow and cause wear; implementations should
 *          use wear-leveling techniques where applicable.
 */
int lfs_port_erase(const struct lfs_config *c, lfs_block_t block);


/**
 * @brief Synchronize block device state with storage
 *
 * Ensures that all programmed and erased data is physically committed
 * to non-volatile storage. Some systems may flush caches, commit write
 * buffers, or schedule deferred operations.
 *
 * @param c Pointer to LittleFS configuration
 *
 * @return 0 on success
 * @return Negative error code on failure
 *
 * @note On NOR/NAND flash without caching, this function may be a no-op.
 * @note On buffered storage layers, failure here can cause data loss.
 */
int lfs_port_sync(const struct lfs_config *c);

/**
 * @brief Initialize LittleFS configuration structure
 *
 * Fills the provided @ref lfs_config structure with platform-specific
 * parameters and block device callbacks required by LittleFS.
 *
 * Typical setup includes:
 * - Block size, block count, read/prog/erase sizes
 * - Function pointers (read/prog/erase/sync)
 * - Cache and lookahead buffers
 * - Optional context pointer
 *
 * @param cfg Pointer to allocated config structure to initialize
 *
 * @note Must be called before @ref lfs_mount or @ref lfs_format.
 * @note Caller owns the memory but must not modify fields after mount.
 */
void lfs_port_init_config(struct lfs_config *cfg);

/*
 * Shared work buffer (4.5 KB), allocated once and never freed: at
 * lfs_port_init() by default, or on the first take when the app sets
 * LFS_PORT_SCRATCH_EARLY=0. Recursive, task context only, hold briefly.
 *   data + cache: every lfs_file_utils open uses cache, so a holder keeps its
 *                 own bytes in data (the FC snapshot) and may still call them;
 *                 a copy uses data as its second file cache, so it refuses to
 *                 run while its caller already holds the buffer.
 *   raw:          the whole buffer, only while no lfs_file_utils call is made.
 */

/* LittleFS cache_size, the one place it is set (lfs_config.h tunes the rest) */
#ifndef LFS_PORT_CACHE_SIZE
#define LFS_PORT_CACHE_SIZE          512
#endif

#define LFS_PORT_SCRATCH_DATA_SIZE   (4 * 1024)  /* FC snapshot of the STA and IP records; a bigger
                                                  * SoftAP record is copied on the heap or written
                                                  * as it is (system_modem_api.c fc_update_file()) */
#define LFS_PORT_SCRATCH_CACHE_SIZE  LFS_PORT_CACHE_SIZE
#define LFS_PORT_SCRATCH_SIZE        (LFS_PORT_SCRATCH_DATA_SIZE + LFS_PORT_SCRATCH_CACHE_SIZE)

/* 1: allocate the buffer in lfs_port_init(), before the heap fragments.
 * 0: allocate it on the first take; for an app that uses LittleFS directly and
 *    takes the buffer only in rare paths (e.g. console commands), so the heap
 *    stays free until then. */
#ifndef LFS_PORT_SCRATCH_EARLY
#define LFS_PORT_SCRATCH_EARLY       1
#endif

typedef union {
    uint8_t raw[LFS_PORT_SCRATCH_SIZE];
    struct {
        uint8_t data[LFS_PORT_SCRATCH_DATA_SIZE];
        uint8_t cache[LFS_PORT_SCRATCH_CACHE_SIZE];
    };
} lfs_port_scratch_t;

/* NULL: not allocated (out of memory), nothing to give back.
 * The pointer is valid until the matching give. */
lfs_port_scratch_t *lfs_port_scratch_take(void);
void lfs_port_scratch_give(void);
/* Takes not yet given back by the holder; only meaningful while holding. */
int lfs_port_scratch_depth(void);

#ifdef __cplusplus
}
#endif

#endif /* LFS_PORT_H */
