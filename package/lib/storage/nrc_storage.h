/*
 * Storage status: what happened to each user data region and its backup.
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 *
 * The user data regions are kept on two copies in flash (A and B), unless
 * left out by nrc_storage_backup_regions. Every write goes to both; reads
 * use one of them. When a copy is found damaged
 * the other one is used and the damaged one is rebuilt in the background.
 * The app sees one working file system and one NVS whichever copy serves it.
 * These calls tell the app what the storage layer did, so that it can react
 * (for example re-provision files that were lost).
 */
#ifndef NRC_STORAGE_H
#define NRC_STORAGE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A user data region */
typedef enum {
    NRC_STORAGE_USER_FS = 0,    /**< LittleFS volume */
    NRC_STORAGE_USER_NVS,       /**< NVS of the application (nvs_flash) */
    NRC_STORAGE_SYS_NVS,        /**< system NVS; reserved, not used by this SDK */
    NRC_STORAGE_REGION_MAX
} nrc_storage_region_t;

/**
 * @brief The regions kept with a backup copy: bit (1u << region)
 *
 * Default: USER_FS and USER_NVS. An app chooses its own by defining this
 * constant (C++: inside extern "C", with nrc_storage.h included), e.g.
 * @code
 * const uint8_t nrc_storage_backup_regions = 1u << NRC_STORAGE_USER_FS;
 * @endcode
 * A region without a backup is written once (half the flash write time)
 * and a damaged copy cannot be recovered: USER_FS that does not mount is
 * formatted (every file lost) and a damaged newest root goes back to an
 * older state unnoticed; a damaged NVS key is dropped. Its B area stays
 * reserved: the
 * map and the image limit do not change. Changing the set by FOTA keeps the
 * data: a region given a backup has it built in the background from the
 * first boot.
 */
extern const uint8_t nrc_storage_backup_regions;

/** @brief The last event of a region, kept in flash across reboots */
typedef enum {
    /** Nothing happened since the last clear. */
    NRC_STORAGE_OK = 0,
    /** One copy was damaged; the data was taken from the other copy. Nothing
     *  was lost and the app needs to do nothing. */
    NRC_STORAGE_RESTORED_FROM_BACKUP,
    /** Both copies were damaged: the region was formatted and every file (or
     *  key) in it is lost. Re-provision the data. */
    NRC_STORAGE_REFORMATTED_CORRUPT,
    /** The volume found did not fit the region (an older layout that could
     *  not be converted, e.g. files too big for the new size): formatted,
     *  every file lost. Re-provision the data. */
    NRC_STORAGE_REFORMATTED_GEOMETRY,
    /** The volume was smaller than the region and was grown; files kept. */
    NRC_STORAGE_GROWN,
    /** The volume of an older firmware was converted to this layout at the
     *  first boot; files kept. */
    NRC_STORAGE_MIGRATED,
    NRC_STORAGE_STATE_MAX,
    /** The region could not be mounted (USER_FS) or opened (USER_NVS) and
     *  is disabled for this boot: its calls fail. Recorded once per boot;
     *  the next successful open records OK. Not counted (no count[] entry). */
    NRC_STORAGE_STATE_UNAVAILABLE = 6
} nrc_storage_state_t;

/** @brief The state of the backup copy */
typedef enum {
    /** Both copies hold the same data: a damaged copy can be recovered. */
    NRC_STORAGE_BACKUP_SYNCED = 0,
    /** A copy is being rebuilt in the background (first boot, or after a
     *  recovery): until it is done the data is kept on one copy only. */
    NRC_STORAGE_BACKUP_REBUILDING,
    /** The region has no backup (not mirrored, or no layout in the map). */
    NRC_STORAGE_BACKUP_NONE,
    /** No backup at this boot: the slot tails hold data this layer did not
     *  write (e.g. an app of an older firmware writing there itself). The
     *  device runs as with a map without the layout and that data is left
     *  as it is. Checked again at every boot. */
    NRC_STORAGE_BACKUP_OFF_FOREIGN_DATA,
} nrc_storage_backup_t;

/** @brief Status of a region (nrc_storage_status()) */
typedef struct {
    nrc_storage_state_t state;      /**< last event since the last clear */
    nrc_storage_backup_t backup;    /**< now */
    bool this_boot;                 /**< an event happened at this boot */
    /** Events of each kind since the last clear, indexed by state (count[0]
     *  unused); each saturates at 255. */
    uint8_t count[NRC_STORAGE_STATE_MAX];
    /** Sectors found different between the copies by the last background
     *  compare where neither copy can be shown right (e.g. a LittleFS data
     *  block of a file without a CRC): left as they are, not repaired. */
    uint8_t mismatch;
    /** USER_FS: files whose CRC did not match their content, found by a read
     *  or the background compare (a copy whose file matched was used to
     *  repair the other); saturates at 255 */
    uint8_t crc_errors;
} nrc_storage_info_t;

/**
 * @brief Get the status of a region
 *
 * The record survives reboots and power cuts, including a cut in the middle
 * of a recovery: a recovery that was interrupted is reported as done.
 *
 * Example:
 * @code
 * nrc_storage_info_t si;
 * if (nrc_storage_status(NRC_STORAGE_USER_FS, &si) == 0 &&
 *     (si.state == NRC_STORAGE_REFORMATTED_CORRUPT ||
 *      si.state == NRC_STORAGE_REFORMATTED_GEOMETRY)) {
 *     restore_my_files();
 *     nrc_storage_status_clear(NRC_STORAGE_USER_FS);
 * }
 * @endcode
 *
 * @param region the region
 * @param info   filled in
 * @return 0, or -1 (bad argument)
 */
int nrc_storage_status(nrc_storage_region_t region, nrc_storage_info_t *info);

/**
 * @brief Clear the kept event and counters of a region, once handled
 *
 * The record is cleared only by this call; a format by the app
 * (lfs_port_format()) does not clear it.
 *
 * @return 0, or -1 (bad argument, no layout, or not written)
 */
int nrc_storage_status_clear(nrc_storage_region_t region);

#ifdef __cplusplus
}
#endif

#endif /* NRC_STORAGE_H */
