/*
 * LittleFS Port for NRC7394 Internal Flash
 *
 * Copyright (c) 2025
 * SPDX-License-Identifier: MIT
 */

#include "lfs_port.h"
#include "nrc_sdk.h"
#include "hal_sfc.h"
#include <string.h>
#include <stdbool.h>

#include "lfs_config.h"  /* Tunable LittleFS port configuration */
#include "flash_pair.h"
#include "storage_lfs.h"
#include "storage_port.h"

/* LittleFS instance and configuration managed by port layer */
static lfs_t lfs_instance;
static struct lfs_config lfs_config;

/* Backing buffers for cache and lookahead.
 * Sizes are controlled by lfs_config.h macros.
 */
static uint8_t read_buffer[LFS_PORT_READ_BUFFER_SIZE];
static uint8_t prog_buffer[LFS_PORT_PROG_BUFFER_SIZE];
static uint8_t lookahead_buffer[LFS_PORT_LOOKAHEAD_BUFFER_SIZE];

static bool lfs_initialized = false;

/* the region's blocks: the bound of every access (a mount with block_count 0
 * reads the volume's own count from its superblock) */
static lfs_size_t lfs_region_blocks;

static inline lfs_size_t lfs_port_bound(const struct lfs_config *c)
{
    return c->block_count ? c->block_count : lfs_region_blocks;
}

/* system_modem_api.c: the flash map's USER_DATA region */
uint32_t system_api_sflash_get_user_data_area_address(void);
uint32_t system_api_sflash_get_user_data_area_size(void);

/* USER_FS A when the map holds the storage layout, else all of USER_DATA */
uint32_t lfs_port_region_address(void)
{
    storage_layout_t l;

    if (storage_port_layout(&l) >= 0)
        return l.user_fs_a;
    return system_api_sflash_get_user_data_area_address();
}

uint32_t lfs_port_region_blocks(void)
{
    storage_layout_t l;
    uint32_t addr = lfs_port_region_address();
    uint32_t blocks = (storage_port_layout(&l) >= 0 ? l.user_fs_size : system_api_sflash_get_user_data_area_size()) /
                      LFS_PORT_BLOCK_SIZE;

    if (addr == 0 || (addr % LFS_PORT_BLOCK_SIZE) != 0)
        return 0;
#ifdef LFS_PORT_BLOCK_COUNT
    if (blocks > LFS_PORT_BLOCK_COUNT)
        blocks = LFS_PORT_BLOCK_COUNT;
#endif
    return blocks;
}

/* Read a region in a block */
int lfs_port_read(const struct lfs_config *lfsc,
                  lfs_block_t block,
                  lfs_off_t off,
                  void *buffer,
                  lfs_size_t size)
{
    uint32_t start_address;
    uint32_t block_size;
    uint32_t flash_addr;

    assert(lfsc);

    if (size == 0)
        return LFS_ERR_OK;

    if (!buffer)
        return LFS_ERR_IO;

    start_address = (uint32_t)lfsc->context;
    block_size    = lfsc->block_size;

    if (block >= lfs_port_bound(lfsc))
        return LFS_ERR_IO;

    if (size > block_size || off > (lfs_off_t)(block_size - size))
        return LFS_ERR_IO;

    flash_addr = start_address + (uint32_t)block * block_size + (uint32_t)off;

    if (flash_addr < start_address)
        return LFS_ERR_IO;

    if (!nrc_sf_read(flash_addr, buffer, size))
        return LFS_ERR_IO;

    return LFS_ERR_OK;
}

/* Program a region in a block */
int lfs_port_prog(const struct lfs_config *lfsc,
                  lfs_block_t block,
                  lfs_off_t off,
                  const void *buffer,
                  lfs_size_t size)
{
    uint32_t start_address;
    uint32_t block_size;
    uint32_t flash_addr;

    assert(lfsc);

    start_address = (uint32_t)lfsc->context;
    block_size    = lfsc->block_size;

    if (block >= lfs_port_bound(lfsc))
        return LFS_ERR_IO;

    if (size == 0)
        return LFS_ERR_OK;

    if (!buffer)
        return LFS_ERR_IO;

    if (size > block_size || off > (lfs_off_t)(block_size - size))
        return LFS_ERR_IO;

    if ((off % lfsc->prog_size) != 0 || (size % lfsc->prog_size) != 0)
        return LFS_ERR_IO;

    flash_addr = start_address
               + (uint32_t)block * block_size
               + (uint32_t)off;

    if (flash_addr < start_address)
        return LFS_ERR_IO;

    if (!nrc_sf_write(flash_addr, (void *)buffer, size))
        return LFS_ERR_IO;

    return LFS_ERR_OK;
}

/* Erase a block */
int lfs_port_erase(const struct lfs_config *lfsc, lfs_block_t block)
{
    uint32_t start_address;
    uint32_t flash_addr;
    uint32_t block_size;

    assert(lfsc);

    start_address = (uint32_t)lfsc->context;
    block_size    = lfsc->block_size;

    if (block >= lfs_port_bound(lfsc))
        return LFS_ERR_IO;

    flash_addr = start_address + (uint32_t)block * block_size;

    if (flash_addr < start_address)
        return LFS_ERR_IO;

    if (!nrc_sf_erase(flash_addr, block_size))
        return LFS_ERR_IO;

    return LFS_ERR_OK;
}

/* Sync the underlying device (unused for synchronous NOR flash) */
int lfs_port_sync(const struct lfs_config *lfsc)
{
    (void)lfsc;
    return LFS_ERR_OK;
}


lfs_t *lfs_port_get_instance(void)
{
    return lfs_initialized ? &lfs_instance : NULL;
}


#ifdef LFS_THREADSAFE

SemaphoreHandle_t xlfsSemaphore;
StaticSemaphore_t xlfsMutexSystemBuffer;

/* NOTE: mutex is created in lfs_port_init() */
int lfs_lock(const struct lfs_config *cfg)
{
    (void)cfg;

    if (!xlfsSemaphore) {
        printf("lfs_lock: semaphore not initialized\n");
        return LFS_ERR_IO;
    }

    ASSERT(!xPortIsInsideInterrupt());

    if (xSemaphoreTakeRecursive(xlfsSemaphore, portMAX_DELAY) == pdTRUE) {
        return LFS_ERR_OK;
    }

    printf("lfs_lock: failed to take mutex\n");
    return LFS_ERR_IO;
}

int lfs_unlock(const struct lfs_config *cfg)
{
    (void)cfg;

    if (!xlfsSemaphore) {
        printf("lfs_unlock: semaphore not initialized\n");
        return LFS_ERR_IO;
    }

    ASSERT(!xPortIsInsideInterrupt());

    if (xSemaphoreGiveRecursive(xlfsSemaphore) == pdTRUE) {
        return LFS_ERR_OK;
    }

    printf("lfs_unlock: failed to give mutex\n");
    return LFS_ERR_IO;
}

#endif /* LFS_THREADSAFE */

bool lfs_port_trylock(void)
{
#ifdef LFS_THREADSAFE
    return xlfsSemaphore && !xPortIsInsideInterrupt() && xSemaphoreTakeRecursive(xlfsSemaphore, 0) == pdTRUE;
#else
    return true;
#endif
}

void lfs_port_unlock(void)
{
#ifdef LFS_THREADSAFE
    xSemaphoreGiveRecursive(xlfsSemaphore);
#endif
}

/* data first: 8-byte aligned from the allocator, and so is cache after it */
_Static_assert(sizeof(lfs_port_scratch_t) == LFS_PORT_SCRATCH_SIZE, "scratch layout");
_Static_assert(LFS_PORT_SCRATCH_DATA_SIZE % 8 == 0, "scratch cache alignment");
_Static_assert(LFS_PORT_SCRATCH_DATA_SIZE >= LFS_PORT_CACHE_SIZE, "copy needs a second cache");

static lfs_port_scratch_t *scratch;
static SemaphoreHandle_t scratch_mutex;
static StaticSemaphore_t scratch_mutex_buf;
static int scratch_held;    /* only the holder touches it */

static bool scratch_alloc(void)
{
    if (!scratch)
        scratch = pvPortMalloc(sizeof(*scratch));
    return scratch != NULL;
}

lfs_port_scratch_t *lfs_port_scratch_take(void)
{
    ASSERT(!xPortIsInsideInterrupt());

    taskENTER_CRITICAL();
    if (!scratch_mutex)
        scratch_mutex = xSemaphoreCreateRecursiveMutexStatic(&scratch_mutex_buf);
    taskEXIT_CRITICAL();

    if (!scratch_mutex || xSemaphoreTakeRecursive(scratch_mutex, portMAX_DELAY) != pdTRUE)
        return NULL;
    if (!scratch_alloc()) {
        xSemaphoreGiveRecursive(scratch_mutex);
        return NULL;
    }
    scratch_held++;
    return scratch;
}

void lfs_port_scratch_give(void)
{
    scratch_held--;
    xSemaphoreGiveRecursive(scratch_mutex);
}

int lfs_port_scratch_depth(void)
{
    return scratch_held;
}


/* Mutex, config and buffers, once; 0, or -1 without a volume. For
 * lfs_port_mount(): no heap yet, no log */
static int lfs_port_setup(bool from_mount)
{
#ifdef LFS_THREADSAFE
    if (!xlfsSemaphore) {
        xlfsSemaphore = xSemaphoreCreateRecursiveMutexStatic(&xlfsMutexSystemBuffer);
        if (!xlfsSemaphore) {
            printf("ERROR: LFS lock/unlock mutex creation failed\n");
            return -1;
        }
    }
#endif

#if LFS_PORT_SCRATCH_EARLY
    /* Early, before the heap fragments; a failure here is retried on take */
    if (!from_mount)
        scratch_alloc();
#endif

    lfs_port_init_config(&lfs_config);
    lfs_region_blocks = lfs_config.block_count;
    if (lfs_config.block_count < LFS_PORT_MIN_BLOCKS) {
        if (!from_mount)
            printf("[ERROR] LittleFS: no USER_DATA region in the flash map (0x%lx, %lu blocks)\n",
                   (unsigned long)(uint32_t)lfs_config.context, (unsigned long)lfs_config.block_count);
        return -1;
    }
    lfs_config.read_buffer      = read_buffer;
    lfs_config.prog_buffer      = prog_buffer;
    lfs_config.lookahead_buffer = lookahead_buffer;
    return 0;
}

/*
 * The first commit of root block b, parsed as lfs_dir_fetchmatch: OK, CRC
 * (whole, its CRC wrong: a bit error) or TORN (cut short, erased after).
 */
enum { COMMIT_OK, COMMIT_CRC, COMMIT_TORN };

static int lfs_port_first_commit(lfs_block_t b)
{
    uint8_t buf[32];
    uint32_t off = 4, ptag = 0xffffffff, crc, raw, tag, dsize, n;

    if (lfs_port_read(&lfs_config, b, 0, buf, 4))
        return COMMIT_TORN;
    crc = lfs_crc(0xffffffff, buf, 4);
    while (off + 4 <= lfs_config.block_size) {
        if (lfs_port_read(&lfs_config, b, off, &raw, 4))
            return COMMIT_TORN;
        crc = lfs_crc(crc, &raw, 4);
        tag = lfs_frombe32(raw) ^ ptag;
        if (tag & 0x80000000)
            return COMMIT_TORN;
        dsize = ((tag & 0x3ff) == 0x3ff) ? 0 : (tag & 0x3ff);
        if (off + 4 + dsize > lfs_config.block_size)
            return COMMIT_TORN;
        if (((tag >> 20) & 0x780) == 0x500) {
            if (dsize < 4 || lfs_port_read(&lfs_config, b, off + 4, &raw, 4))
                return COMMIT_TORN;
            return lfs_fromle32(raw) == crc ? COMMIT_OK : COMMIT_CRC;
        }
        for (n = 0; n < dsize; n += sizeof(buf)) {
            uint32_t k = (dsize - n < sizeof(buf)) ? dsize - n : sizeof(buf);
            if (lfs_port_read(&lfs_config, b, off + 4 + n, buf, k))
                return COMMIT_TORN;
            crc = lfs_crc(crc, buf, k);
        }
        off += 4 + dsize;
        ptag = tag;
    }
    return COMMIT_TORN;
}

static bool lfs_port_sb_magic(lfs_block_t b)
{
    char m[8];

    return !lfs_port_read(&lfs_config, b, 8, m, sizeof(m)) && !memcmp(m, "littlefs", 8);
}

/*
 * A volume is there (and is never formatted on a failed mount) when either
 * superblock block has a first commit whose CRC holds, or both hold the
 * name: a bit error in each block leaves the names. Erased
 * flash and a first format cut short have neither.
 */
static bool lfs_port_volume_present(void)
{
    return lfs_port_first_commit(0) == COMMIT_OK || lfs_port_first_commit(1) == COMMIT_OK ||
           (lfs_port_sb_magic(0) && lfs_port_sb_magic(1));
}

/* A read error that passes does not fail the mount */
#define LFS_PORT_MOUNT_TRIES 3

static int lfs_port_mount_try(void)
{
    int ret = LFS_ERR_OK, i;

    for (i = 0; i < LFS_PORT_MOUNT_TRIES; i++) {
        ret = lfs_mount(&lfs_instance, &lfs_config);
        if (ret == LFS_ERR_OK)
            break;
    }
    return ret;
}

/*
 * A format whose cause is reported (nrc_storage_status()): the event is
 * recorded before the format, so that a power cut during it still reports
 * it, and closed after.
 */
static int lfs_port_reformat(nrc_storage_state_t why)
{
    int ret;

    if (why != NRC_STORAGE_OK)
        flash_pair_intent(NRC_STORAGE_USER_FS, why);
    ret = lfs_format(&lfs_instance, &lfs_config);
    if (ret == LFS_ERR_OK)
        ret = lfs_mount(&lfs_instance, &lfs_config);
    if (ret != LFS_ERR_OK) {
        printf("[ERROR] LittleFS format failed: %d\n", ret);
        return ret;
    }
    if (why != NRC_STORAGE_OK)
        flash_pair_intent_done(NRC_STORAGE_USER_FS);
    return LFS_ERR_OK;
}

/* lfs_file_crc.c: CRCs an older firmware's writes left behind */
__attribute__((weak)) void lfs_port_crc_rebase(lfs_t *lfs)
{
    (void)lfs;
}

/* mounted: a format cut by a power loss had completed */
static int lfs_port_mounted(void)
{
    if (flash_pair_intent_pending(NRC_STORAGE_USER_FS, NULL))
        flash_pair_intent_done(NRC_STORAGE_USER_FS);
    if (storage_lfs_older_writes())
        lfs_port_crc_rebase(&lfs_instance);
    return LFS_ERR_OK;
}

/*
 * Mount. Where the root pair differs between the two copies the valid,
 * newer block is taken; a volume that does not mount is mounted from the
 * other copy when that one does. A volume that still does not mount is
 * recovered so that the device keeps working, its files lost - never
 * silently: WARN and nrc_storage_status(). A volume of fewer blocks than
 * the region is grown in place (files kept); any other is formatted.
 * Erased flash is formatted only with format_blank.
 */
static int lfs_port_open(bool format_blank)
{
    lfs_size_t want = lfs_config.block_count, have = 0;
    nrc_storage_state_t why = NRC_STORAGE_REFORMATTED_CORRUPT, pend;
    int ret, probe;

    storage_lfs_root_check(&lfs_config);
    ret = lfs_port_mount_try();
    if (ret == LFS_ERR_OK)
        return lfs_port_mounted();

    /* block_count 0: the volume's own, from its superblock */
    lfs_config.block_count = 0;
    probe = lfs_mount(&lfs_instance, &lfs_config);
    lfs_config.block_count = want;
    if (probe == LFS_ERR_OK) {
        have = lfs_instance.block_count;
        lfs_unmount(&lfs_instance);
        if (have == want && lfs_port_mount_try() == LFS_ERR_OK)
            return lfs_port_mounted();
        if (have < want) {
            /* recorded first: a power cut after the grow still reports it */
            flash_pair_intent(NRC_STORAGE_USER_FS, NRC_STORAGE_GROWN);
            lfs_config.block_count = 0;
            ret = lfs_mount(&lfs_instance, &lfs_config);
            lfs_config.block_count = want;
            if (ret == LFS_ERR_OK) {
                ret = lfs_fs_grow(&lfs_instance, want);
                lfs_unmount(&lfs_instance);
            }
            if (ret == LFS_ERR_OK && lfs_port_mount_try() == LFS_ERR_OK) {
                printf("[WARN] LittleFS: grown from %lu to %lu blocks, files kept\n",
                       (unsigned long)have, (unsigned long)want);
                return lfs_port_mounted();
            }
        }
        if (have > want && !format_blank)
            return LFS_ERR_INVAL;
    }
    if (flash_pair_try_other(NRC_STORAGE_USER_FS)) {
        if (lfs_port_mount_try() == LFS_ERR_OK) {
            printf("[WARN] LittleFS: volume damaged on one copy: mounted the other, files kept\n");
            flash_pair_keep(NRC_STORAGE_USER_FS);
            flash_pair_event(NRC_STORAGE_USER_FS, NRC_STORAGE_RESTORED_FROM_BACKUP);
            return lfs_port_mounted();
        }
        flash_pair_back(NRC_STORAGE_USER_FS);
    }

    if (probe == LFS_ERR_OK) {
        if (have != want) {
            why = NRC_STORAGE_REFORMATTED_GEOMETRY;
            printf("[WARN] LittleFS: volume of %lu blocks in a region of %lu: formatted, files lost\n",
                   (unsigned long)have, (unsigned long)want);
        } else {
            printf("[WARN] LittleFS mount failed: corrupt volume formatted, files lost\n");
        }
    } else if (flash_pair_intent_pending(NRC_STORAGE_USER_FS, &pend) &&
               (pend == NRC_STORAGE_REFORMATTED_CORRUPT || pend == NRC_STORAGE_REFORMATTED_GEOMETRY)) {
        why = pend;
        printf("[WARN] LittleFS: format cut by a power loss: formatting again\n");
    } else if (lfs_port_volume_present()) {
        printf("[WARN] LittleFS mount failed (%d): corrupt volume formatted, files lost\n", ret);
    } else if (format_blank) {
        printf("[INFO] Formatting LittleFS...\n");
        why = NRC_STORAGE_OK;
    } else {
        printf("[ERROR] LittleFS: no volume (erased flash), not formatted\n");
        return ret;
    }
    return lfs_port_reformat(why);
}

/* Initialize LittleFS port (create mutex and mount filesystem) */
int lfs_port_init(void)
{
    int ret;

    if (lfs_initialized) {
        printf("[INFO] LFS already intialized.\n");
        return 0;
    }
    if (lfs_port_setup(false)) {
        flash_pair_unavailable(NRC_STORAGE_USER_FS, true);
        return -1;
    }

    ret = lfs_port_open(true);
    if (ret != LFS_ERR_OK) {
        /* not mounted: the file system stays disabled */
        flash_pair_unavailable(NRC_STORAGE_USER_FS, true);
        return ret < 0 ? ret : -1;
    }

    printf("[INFO] LFS intialized.\n");
    flash_pair_unavailable(NRC_STORAGE_USER_FS, false);
    lfs_initialized = true;
    return 0;
}

int lfs_port_format(void)
{
    int ret;

    if (lfs_initialized) {
        ret = lfs_unmount(&lfs_instance);
        lfs_initialized = false;
        if (ret != LFS_ERR_OK) {
            printf("[ERROR] LFS unmount before format failed: %d\n", ret);
            return -1;
        }
    } else if (lfs_port_setup(false)) {
        return -1;
    }

    ret = lfs_port_reformat(NRC_STORAGE_OK);
    if (ret != LFS_ERR_OK)
        return -1;

    lfs_initialized = true;
    printf("[INFO] LFS formatted and remounted.\n");
    return 0;
}

/*
 * After NOSPC/CORRUPT LittleFS may keep a dirty prog cache, and its next
 * metadata write asserts (upstream issue #760): remount before writing
 * again. Open files and dirs would be invalidated, so it waits for them.
 * A create that runs out of metadata space returns NAMETOOLONG.
 */
static bool remount_pending;

int lfs_port_recover(int err)
{
    static bool deferred_logged;
    int ret;

    if (err != LFS_ERR_NOSPC && err != LFS_ERR_CORRUPT && err != LFS_ERR_NAMETOOLONG &&
        !remount_pending)
        return err;
#ifdef LFS_THREADSAFE
    if (lfs_lock(&lfs_config) != LFS_ERR_OK)
        return err;
#endif
    if (lfs_initialized) {
        remount_pending = true;
        if (lfs_instance.mlist) {
            if (!deferred_logged)
                printf("[WARN] LFS remount deferred: files open\n");
            deferred_logged = true;
        } else {
            remount_pending = false;
            deferred_logged = false;
            lfs_unmount(&lfs_instance);
            ret = lfs_mount(&lfs_instance, &lfs_config);
            if (ret != LFS_ERR_OK) {
                lfs_initialized = false;
                printf("[ERROR] LFS remount failed: %d\n", ret);
            } else {
                printf("[INFO] LFS remounted\n");
            }
        }
    }
#ifdef LFS_THREADSAFE
    lfs_unlock(&lfs_config);
#endif
    return err;
}

bool lfs_port_remount_pending(void)
{
    return remount_pending;
}

int lfs_port_write_gate(void)
{
    lfs_port_recover(0);
    return remount_pending ? LFS_ERR_NOSPC : 0;
}


/* Initialize LittleFS configuration for NRC7394 */
void lfs_port_init_config(struct lfs_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));

    /* Block device operations */
    cfg->read  = lfs_port_read;
    cfg->prog  = LFS_PORT_PROG_FN;
    cfg->erase = LFS_PORT_ERASE_FN;
    cfg->sync  = lfs_port_sync;

    /* Block device configuration (tunable via lfs_config.h) */
    cfg->read_size      = LFS_PORT_READ_SIZE;
    cfg->prog_size      = LFS_PORT_PROG_SIZE;
    cfg->block_size     = LFS_PORT_BLOCK_SIZE;
    cfg->block_count    = lfs_port_region_blocks();
    cfg->cache_size     = LFS_PORT_CACHE_SIZE;
    cfg->lookahead_size = LFS_PORT_LOOKAHEAD_SIZE;
    cfg->block_cycles   = LFS_PORT_BLOCK_CYCLES;
    cfg->metadata_max   = LFS_PORT_METADATA_MAX;

    /* Base address for the flash region used by LittleFS: the flash map's USER_DATA */
    cfg->context = (void *)lfs_port_region_address();

#ifdef LFS_THREADSAFE
    cfg->lock = lfs_lock;
    cfg->unlock = lfs_unlock;
#endif
    /* Buffers are assigned separately in lfs_port_init() */
}


#if defined(CONFIG_NRC_FLASH_SPLIT_PROG)
/*
 * Flash operations of the many-station profile (LFS_PORT_PROG_FN /
 * LFS_PORT_ERASE_FN, lfs_config.h, and the fast connect journal of
 * system_modem_api.c), each timed with the DWT cycle counter: the longest
 * since the last take.
 *
 * The ROM programs flash one byte at a time with the IRQs masked for the
 * whole call (nrc_adc_sfc_write_mem, ~0.55 ms a byte): a 1 KB cache flush
 * of LittleFS masked them for 565 ms. A program goes out here in calls of at
 * most LFS_PORT_PROG_PIECE bytes, the IRQs back between them, and without
 * its 0xff bytes: NOR programming only clears bits, so programming 0xff is a
 * no-op (the commit padding of LittleFS, an all-0xff file, the zero bytes
 * the journal stores inverted).
 */
#define LFS_PORT_PROG_PIECE     32
#define LFS_DWT_CYCCNT  (*(volatile uint32_t *)0xE0001004)
#define LFS_CYC_PER_US  (configCPU_CLOCK_HZ / 1000000)

static volatile uint32_t s_sf_erase_n, s_sf_erase_max, s_sf_prog_n, s_sf_prog_max;
static volatile uint32_t s_sf_prog_bytes;

int lfs_port_flash_prog(uint32_t addr, const void *buffer, uint32_t size)
{
    const uint8_t *p = (const uint8_t *)buffer;
    uint32_t i = 0;

    while (i < size) {
        uint32_t n, c0, cyc;

        if (p[i] == 0xff) {
            i++;
            continue;
        }
        for (n = 1; i + n < size && n < LFS_PORT_PROG_PIECE && p[i + n] != 0xff; n++)
            ;
        c0 = LFS_DWT_CYCCNT;
        if (!nrc_sf_write(addr + i, (uint8_t *)(p + i), n))
            return LFS_ERR_IO;
        cyc = LFS_DWT_CYCCNT - c0;
        s_sf_prog_n++;
        s_sf_prog_bytes += n;
        if (cyc > s_sf_prog_max)
            s_sf_prog_max = cyc;
        i += n;
    }
    return LFS_ERR_OK;
}

int lfs_port_flash_erase(uint32_t addr)
{
    uint32_t c0 = LFS_DWT_CYCCNT;
    bool ok = nrc_sf_erase(addr, LFS_PORT_BLOCK_SIZE);
    uint32_t cyc = LFS_DWT_CYCCNT - c0;

    s_sf_erase_n++;
    if (cyc > s_sf_erase_max)
        s_sf_erase_max = cyc;
    return ok ? LFS_ERR_OK : LFS_ERR_IO;
}

int lfs_port_flash_read(uint32_t addr, void *buffer, uint32_t size)
{
    if (size && !nrc_sf_read(addr, (uint8_t *)buffer, size))
        return LFS_ERR_IO;
    return LFS_ERR_OK;
}

int lfs_port_prog_timed(const struct lfs_config *c, lfs_block_t block,
                        lfs_off_t off, const void *buffer, lfs_size_t size)
{
    if (block >= c->block_count || !buffer || size > c->block_size ||
        off > (lfs_off_t)(c->block_size - size) ||
        (off % c->prog_size) != 0 || (size % c->prog_size) != 0)
        return LFS_ERR_IO;
    return lfs_port_flash_prog((uint32_t)c->context + (uint32_t)block * c->block_size + off,
                               buffer, size);
}

int lfs_port_erase_timed(const struct lfs_config *c, lfs_block_t block)
{
    if (block >= c->block_count)
        return LFS_ERR_IO;
    return lfs_port_flash_erase((uint32_t)c->context + (uint32_t)block * c->block_size);
}

/* counts and programmed bytes since boot, longest since the last call */
void lfs_port_flash_stats_take(uint32_t *erase_n, uint32_t *erase_max_us,
                               uint32_t *prog_n, uint32_t *prog_max_us,
                               uint32_t *prog_bytes)
{
    *erase_n = s_sf_erase_n;
    *erase_max_us = s_sf_erase_max / LFS_CYC_PER_US;
    *prog_n = s_sf_prog_n;
    *prog_max_us = s_sf_prog_max / LFS_CYC_PER_US;
    *prog_bytes = s_sf_prog_bytes;
    s_sf_erase_max = 0;
    s_sf_prog_max = 0;
}
#endif /* CONFIG_NRC_FLASH_SPLIT_PROG */


/*
 * Mount for a caller that must not format erased flash - fast connect at a
 * deep-sleep wake (system_modem_api.c fc_lfs_mount()) and its explicit
 * erase: a volume that does not mount is recovered as by lfs_port_init().
 * Built with fast connect only.
 */
#if defined(INCLUDE_FAST_CONNECT)
int lfs_port_mount(void)
{
    if (lfs_initialized)
        return 0;
    if (lfs_port_setup(true))
        return -1;
    if (lfs_port_open(false) != LFS_ERR_OK)
        return -1;
    /* as lfs_port_init(): the shared work buffer, still early (the mount
     * uses only the static buffers); after the mount, so that a mount that
     * failed keeps no heap (a failure here is retried on take) */
    scratch_alloc();
    printf("[INFO] LFS mounted.\n");
    flash_pair_unavailable(NRC_STORAGE_USER_FS, false);
    lfs_initialized = true;
    return 0;
}
#endif /* INCLUDE_FAST_CONNECT */
