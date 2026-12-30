/*
 * LittleFS rotating log
 *
 * Copyright (c) 2025
 * SPDX-License-Identifier: MIT
 *
 * A log is up to `files` plain files <name>.0 (newest) .. <name>.<files-1>
 * (oldest), each at most file_max bytes. An append that does not fit in
 * <name>.0 first shifts every file up one name, dropping the oldest, so a
 * file always holds whole appends. Each append is one LittleFS commit -
 * collect records in RAM and append them together to spare the flash
 * (lfs_rlog below does that).
 *
 * Keep logs in their own directory (e.g. "log/sc"): each append commits to
 * the metadata of the directory the file is in, so a log in "/" rewrites the
 * blocks that also hold the other files' entries. The directory is created
 * on the first append.
 */

#ifndef LFS_LOG_H
#define LFS_LOG_H

#include "lfs.h"
#include <stdint.h>
#include <stdbool.h>

#define LFS_LOG_FILES_MAX   8
#define LFS_LOG_PATH_MAX    64      /* "<name>.<n>" including the NUL */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    uint32_t file_max;              /* bytes per file */
    uint8_t files;                  /* 1..LFS_LOG_FILES_MAX */
} lfs_log_cfg_t;

/* 0 or LFS_ERR_xx; LFS_ERR_INVAL when length > file_max. When the
 * filesystem is full, the oldest files are dropped (<name>.0 last) until the
 * append fits; LFS_ERR_NOSPC only when it does not fit with the log empty. */
int lfs_log_append(lfs_t *lfs, const lfs_log_cfg_t *log, const void *data, uint32_t length);

/* Bytes in every file of the log together. 0 or LFS_ERR_xx. */
int lfs_log_size(lfs_t *lfs, const lfs_log_cfg_t *log, uint32_t *total);

/* Reads the log as one stream, oldest byte at offset 0: bytes read, short at
 * the end of each file and 0 at the end of the log, or LFS_ERR_xx. A rotation
 * between two calls moves every offset down by the size of the file it dropped. */
lfs_ssize_t lfs_log_read(lfs_t *lfs, const lfs_log_cfg_t *log,
                         uint32_t offset, void *buf, uint32_t n);

/* <name>.<index>, 0 = newest, e.g. to open or copy one file. 0 or LFS_ERR_INVAL. */
int lfs_log_path(const lfs_log_cfg_t *log, uint8_t index, char *path, uint32_t size);

/* Removes every file of the log (not its directory). 0 or LFS_ERR_xx. */
int lfs_log_clear(lfs_t *lfs, const lfs_log_cfg_t *log);

/*
 * Record log: time-stamped records collected in a RAM batch and appended to
 * an lfs_log in one commit. On flash each record is
 *   time_ms(8) boot(2) type(1) len(1) data(len)      little endian
 * boot counts power-ups (the last one in the log + 1), since time_ms is
 * usually the time since boot. Records never span two files.
 */

#define LFS_RLOG_HDR_SIZE   12
#define LFS_RLOG_DATA_MAX   255
#define LFS_RLOG_REC_MAX    (LFS_RLOG_HDR_SIZE + LFS_RLOG_DATA_MAX)

typedef struct {
    uint64_t time_ms;
    uint16_t boot;
    uint8_t type;                   /* the caller's, e.g. event / snapshot */
    uint8_t len;
} lfs_rlog_hdr_t;

typedef struct {
    lfs_log_cfg_t log;
    uint8_t *buf;                   /* RAM batch, the caller's, kept for good */
    uint32_t buf_size;              /* LFS_RLOG_REC_MAX .. min(file_max, 4 KB) */
    uint32_t flush_bytes;           /* flush at this many pending, 0 = when full */
    uint32_t flush_ms;              /* flush when the oldest pending is this old, 0 = off */
    uint64_t (*now_ms)(void);       /* time source, NULL = 0 */
} lfs_rlog_cfg_t;

typedef struct {
    const lfs_rlog_cfg_t *cfg;
    uint32_t used;                  /* pending bytes in buf */
    uint64_t first_ms;              /* time of the oldest pending record */
    uint32_t dropped;               /* records lost: no room in buf and the flush failed */
    uint16_t boot;
} lfs_rlog_t;

/* Checks cfg and takes boot from the newest record in the log + 1.
 * 0 or LFS_ERR_xx (LFS_ERR_INVAL on a bad cfg). */
int lfs_rlog_init(lfs_t *lfs, lfs_rlog_t *rlog, const lfs_rlog_cfg_t *cfg);

/* Adds one record to the batch and flushes when flush_bytes is reached, the
 * batch is full, or `now` (e.g. a reboot or roam worth keeping at once).
 * Task context; the copy into the batch is a short critical section. 0 or
 * LFS_ERR_xx; the record is kept in RAM unless it is counted in dropped. */
int lfs_rlog_add(lfs_t *lfs, lfs_rlog_t *rlog, uint8_t type,
                 const void *data, uint8_t len, bool now);

/* Writes the pending batch. 0 or LFS_ERR_xx; on an error the batch stays
 * pending when it still fits, else its records are counted in dropped. */
int lfs_rlog_flush(lfs_t *lfs, lfs_rlog_t *rlog);

/* Call now and then: flushes once the oldest pending record is flush_ms old. */
int lfs_rlog_tick(lfs_t *lfs, lfs_rlog_t *rlog);

/* Return false to stop the walk. */
typedef bool (*lfs_rlog_cb_t)(void *ctx, const lfs_rlog_hdr_t *hdr, const uint8_t *data);

/* Calls cb for every record on flash, oldest first, with no lock held during
 * cb (so it may print). work is a read buffer of at least LFS_RLOG_REC_MAX
 * bytes. Pending records in RAM are not included - flush first. A rotation
 * during the walk can repeat or skip one file. 0, or LFS_ERR_CORRUPT on a
 * record that does not parse, or another LFS_ERR_xx. */
int lfs_rlog_foreach(lfs_t *lfs, const lfs_log_cfg_t *log, void *work, uint32_t work_size,
                     lfs_rlog_cb_t cb, void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* LFS_LOG_H */
