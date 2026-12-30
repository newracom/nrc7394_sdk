/*
 * LittleFS File Utilities with CRC Integrity Check
 *
 * Copyright (c) 2025
 * SPDX-License-Identifier: MIT
 */

#include "lfs_file_utils.h"
#include "lfs_port.h"
#include "lfs_config.h"
#include "util_crc.h"
#include <string.h>
#include <stdio.h>

/* File structure offsets */
#define LFS_FILE_CRC_OFFSET     0
#define LFS_FILE_LEN_OFFSET     4
#define LFS_FILE_DATA_OFFSET    8
#define LFS_FILE_HEADER_SIZE    8

/* Chunk size for reading/writing large files */
#define LFS_FILE_CHUNK_SIZE     512

/* The write path copies its data LFS_FILE_STREAM_CHUNK bytes at a time into
 * a stack buffer and takes the CRC of each piece as it goes out (see
 * _lfs_file_write_with_crc_locked); its verify pass reuses that buffer. */
#define LFS_FILE_STREAM_CHUNK   128

/* This file's own on-disk framing is [LENGTH][DATA] - CRC32 over that same
 * virtual concatenation. LFS-specific (the length-prefix framing is this
 * file's storage format, not a general CRC concept), so it lives here
 * rather than in util_crc. */
static uint32_t crc32_of_length_and_data(uint32_t length, const void *data)
{
    uint32_t crc = util_crc_crc32_update(0xFFFFFFFF, (const uint8_t *)&length, sizeof(length));
    crc = util_crc_crc32_update(crc, (const uint8_t *)data, length);
    return util_crc_crc32_final(crc);
}

/* Every file here is opened with lfs_file_opencfg, never lfs_file_open:
 *   lfs_file_open    - LittleFS mallocs the file cache (cache_size bytes) on
 *                      each open and frees it in lfs_file_close, so every
 *                      open/close is a heap alloc/free.
 *   lfs_file_opencfg - cfg->buffer is used as that cache and nothing is
 *                      allocated (a NULL buffer mallocs, as lfs_file_open).
 * The cache given is the shared one (lfs_port scratch, held by the caller
 * until the file is closed). It must be cache_size bytes, and it and cfg must
 * outlive the open file; two files open at once need two caches, hence
 * copy's second one in the scratch data area. */
static int file_open(lfs_t *lfs, lfs_file_t *file, struct lfs_file_config *cfg,
                     void *cache, const char *path, int flags)
{
    if (lfs->cfg->cache_size > LFS_PORT_CACHE_SIZE) {
        LFS_ERROR("cache_size %lu > shared cache %d\n",
            (unsigned long)lfs->cfg->cache_size, LFS_PORT_CACHE_SIZE);
        return LFS_ERR_INVAL;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->buffer = cache;
    return lfs_file_opencfg(lfs, file, path, flags, cfg);
}

/******************************************************************************
 * Public API Implementation
 ******************************************************************************/

static int _lfs_file_write_with_crc_locked(lfs_port_scratch_t *s, lfs_t *lfs,
                                           const char *filename, const void *data,
                                           uint32_t length, bool verify)
{
    lfs_file_t file;
    struct lfs_file_config fcfg;
    uint8_t buf[LFS_FILE_STREAM_CHUNK];
    uint32_t crc, written_crc;
    uint32_t total;
    int ret;

    if (!lfs || !filename || !data) {
        return LFS_ERR_INVAL;
    }

    /* The header goes first, so its CRC is that of the data as it is now */
    crc = crc32_of_length_and_data(length, data);

    /* Open file for read/write */
    ret = file_open(lfs, &file, &fcfg, s->cache, filename,
                    LFS_O_RDWR | LFS_O_CREAT | LFS_O_TRUNC);
    if (ret) {
        printf("[%s] lfs_file_open() failed, ret=%d\n", __func__, ret);
        return ret;
    }

    /* Write CRC, then LENGTH, then DATA - same on-disk layout as before */
    ret = lfs_file_write(lfs, &file, &crc, sizeof(crc));
    if (ret != sizeof(crc)) {
        printf("[%s] lfs_file_write(crc) failed, ret=%d\n", __func__, ret);
        goto failed;
    }

    ret = lfs_file_write(lfs, &file, &length, sizeof(length));
    if (ret != sizeof(length)) {
        printf("[%s] lfs_file_write(length) failed, ret=%d\n", __func__, ret);
        goto failed;
    }

    /* DATA through buf: the running CRC is of the bytes that went out */
    written_crc = util_crc_crc32_update(0xFFFFFFFF, (const uint8_t *)&length, sizeof(length));
    for (total = 0 ; total < length ; ) {
        uint32_t to_write = (length - total > sizeof(buf)) ? sizeof(buf) : (length - total);

        memcpy(buf, (const uint8_t *)data + total, to_write);
        written_crc = util_crc_crc32_update(written_crc, buf, to_write);
        ret = lfs_file_write(lfs, &file, buf, to_write);
        if (ret != (int)to_write) {
            printf("[%s] lfs_file_write(data) failed, ret=%d\n", __func__, ret);
            ret = (ret < 0) ? ret : LFS_ERR_IO;
            goto failed;
        }
        total += ret;
    }
    written_crc = util_crc_crc32_final(written_crc);

    /*
     * The caller may edit the data while it is written (a fast connect
     * SoftAP record kept in the heap, too big for a snapshot: the supplicant
     * edits it while the debounced writer runs). The CRC in the header is
     * then that of the data before the edit, and the file would read back
     * as corrupt; put the CRC of what was written over it instead (a torn
     * but consistent file - the edit's own write follows). Rare: seeking
     * back makes LittleFS rewrite the file.
     */
    if (written_crc != crc) {
        crc = written_crc;
        if (lfs_file_seek(lfs, &file, LFS_FILE_CRC_OFFSET, LFS_SEEK_SET) < 0 ||
            lfs_file_write(lfs, &file, &crc, sizeof(crc)) != (lfs_ssize_t)sizeof(crc)) {
            printf("[%s] CRC rewrite failed\n", __func__);
            ret = LFS_ERR_IO;
            goto failed;
        }
    }

    /* Verify: re-read in fixed-size chunks (buf: this function's stack
     * stays small, the fast connect writer runs on the timer task). */
    if (verify)
    {
        uint32_t stored_crc, stored_len, calc_crc;
        uint8_t *verify_buf = buf;

        lfs_file_seek(lfs, &file, 0, LFS_SEEK_SET);

        ret = lfs_file_read(lfs, &file, &stored_crc, sizeof(stored_crc));
        if (ret != sizeof(stored_crc)) {
            printf("[%s] verify read(crc) failed, ret=%d\n", __func__, ret);
            ret = (ret < 0) ? ret : LFS_ERR_CORRUPT;
            goto failed;
        }

        ret = lfs_file_read(lfs, &file, &stored_len, sizeof(stored_len));
        if (ret != sizeof(stored_len) || stored_len != length) {
            printf("[%s] verify corrupt, len=%lu/%lu\n", __func__, (unsigned long)stored_len, (unsigned long)length);
            ret = LFS_ERR_CORRUPT;
            goto failed;
        }

        calc_crc = util_crc_crc32_update(0xFFFFFFFF, (const uint8_t *)&stored_len, sizeof(stored_len));

        for (total = 0 ; total < stored_len ; ) {
            uint32_t to_read = (stored_len - total > sizeof(buf)) ? sizeof(buf) : (stored_len - total);

            ret = lfs_file_read(lfs, &file, verify_buf, to_read);
            if (ret < 0) {
                printf("[%s] verify read(data) failed, ret=%d\n", __func__, ret);
                goto failed;
            }
            calc_crc = util_crc_crc32_update(calc_crc, verify_buf, ret);
            total += ret;
        }

        calc_crc = util_crc_crc32_final(calc_crc);
        if (calc_crc != stored_crc) {
            printf("[%s] crc mismatch, 0x%08lX -> 0x%08lX\n", __func__, stored_crc, calc_crc);
            ret = LFS_ERR_CORRUPT;
            goto failed;
        }
    }

    ret = 0;

failed:

    {
        /* The directory-entry commit happens in close - a discarded error
         * here would report success while the old file generation is still
         * the one on flash. */
        int close_ret = lfs_file_close(lfs, &file);
        if (ret == 0 && close_ret < 0) {
            printf("[%s] lfs_file_close() failed, ret=%d\n", __func__, close_ret);
            ret = close_ret;
        }
    }

    return ret;
}

static int _lfs_file_write_with_crc(lfs_t *lfs, const char *filename,
                             const void *data, uint32_t length, bool verify)
{
    lfs_port_scratch_t *s = lfs_port_scratch_take();
    int ret;

    if (!s)
        return LFS_ERR_NOMEM;
    ret = lfs_port_write_gate();
    if (!ret)
        ret = lfs_port_recover(_lfs_file_write_with_crc_locked(s, lfs, filename, data, length, verify));
    lfs_port_scratch_give();
    return ret;
}

int lfs_file_write_with_crc(lfs_t *lfs, const char *filename,
                             const void *data, uint32_t length)
{
    return _lfs_file_write_with_crc(lfs, filename, data, length, false);
}

static int lfs_file_read_with_crc_locked(lfs_port_scratch_t *s, lfs_t *lfs,
                                         const char *filename, void *data,
                                         uint32_t *length, uint32_t max_length)
{
    lfs_file_t file;
    struct lfs_file_config fcfg;
    uint32_t stored_crc, file_length, calculated_crc;

    if (!lfs || !filename || !data || !length) {
        return LFS_ERR_INVAL;
    }

    /* Open file */
    int err = file_open(lfs, &file, &fcfg, s->cache, filename, LFS_O_RDONLY);
    if (err) {
        return err;
    }

    /* Read CRC */
    lfs_ssize_t read_size = lfs_file_read(lfs, &file, &stored_crc, sizeof(stored_crc));
    if (read_size != sizeof(stored_crc)) {
        lfs_file_close(lfs, &file);
        return (read_size < 0) ? read_size : LFS_ERR_IO;
    }

    /* Read LENGTH */
    read_size = lfs_file_read(lfs, &file, &file_length, sizeof(file_length));
    if (read_size != sizeof(file_length)) {
        lfs_file_close(lfs, &file);
        return (read_size < 0) ? read_size : LFS_ERR_IO;
    }

    /* Check buffer size */
    if (file_length > max_length) {
        lfs_file_close(lfs, &file);
        return LFS_ERR_NOSPC;
    }

    /* Read data */
    uint32_t total_read = 0;
    uint8_t *data_ptr = (uint8_t *)data;

    while (total_read < file_length) {
        uint32_t to_read = (file_length - total_read > LFS_FILE_CHUNK_SIZE) ?
                          LFS_FILE_CHUNK_SIZE : (file_length - total_read);

        read_size = lfs_file_read(lfs, &file, data_ptr + total_read, to_read);
        if (read_size < 0) {
            lfs_file_close(lfs, &file);
            return read_size;
        }
        if (read_size == 0) {
            lfs_file_close(lfs, &file);
            return LFS_ERR_CORRUPT;
        }

        total_read += read_size;
    }

    lfs_file_close(lfs, &file);

    /* CRC over LENGTH + the already-read `data` buffer. */
    calculated_crc = crc32_of_length_and_data(file_length, data);

    /* Verify CRC */
    if (stored_crc != calculated_crc) {
        return LFS_ERR_CORRUPT;
    }

    *length = file_length;
    return 0;
}

int lfs_file_read_with_crc(lfs_t *lfs, const char *filename,
                           void *data, uint32_t *length, uint32_t max_length)
{
    lfs_port_scratch_t *s = lfs_port_scratch_take();
    int ret;

    if (!s)
        return LFS_ERR_NOMEM;
    ret = lfs_file_read_with_crc_locked(s, lfs, filename, data, length, max_length);
    lfs_port_scratch_give();
    return ret;
}

static int lfs_file_verify_crc_locked(lfs_port_scratch_t *s, lfs_t *lfs,
                                      const char *filename,
                                      uint32_t *out_crc, uint32_t *out_length)
{
    lfs_file_t file;
    struct lfs_file_config fcfg;
    uint32_t stored_crc, length, calculated_crc;

    /* Validate input */
    if (!lfs || !filename) {
        return LFS_ERR_INVAL;
    }

    /* Try opening file (may return LFS_ERR_NOENT) */
    int err = file_open(lfs, &file, &fcfg, s->cache, filename, LFS_O_RDONLY);
    if (err) {
        if (err != LFS_ERR_NOENT)
            LFS_ERROR("verify_crc: open(%s) failed, err=%d\n", filename, err);
        return err;
    }

    /* Read stored CRC */
    lfs_ssize_t read_size = lfs_file_read(lfs, &file, &stored_crc, sizeof(stored_crc));
    if (read_size < 0) {
        LFS_ERROR("verify_crc: %s crc header read failed, err=%d\n", filename, (int)read_size);
        lfs_file_close(lfs, &file);
        return (int)read_size;     /* LittleFS I/O error code */
    }
    if (read_size != (lfs_ssize_t)sizeof(stored_crc)) {
        /* Header truncated → treat as corruption */
        LFS_ERROR("verify_crc: %s crc header truncated (%d/%u bytes)\n",
            filename, (int)read_size, (unsigned)sizeof(stored_crc));
        lfs_file_close(lfs, &file);
        return LFS_ERR_CORRUPT;
    }

    /* Read LENGTH field */
    read_size = lfs_file_read(lfs, &file, &length, sizeof(length));
    if (read_size < 0) {
        LFS_ERROR("verify_crc: %s length read failed, err=%d\n", filename, (int)read_size);
        lfs_file_close(lfs, &file);
        return (int)read_size;
    }
    if (read_size != (lfs_ssize_t)sizeof(length)) {
        /* Header truncated → corruption */
        LFS_ERROR("verify_crc: %s length field truncated (%d/%u bytes)\n",
            filename, (int)read_size, (unsigned)sizeof(length));
        lfs_file_close(lfs, &file);
        return LFS_ERR_CORRUPT;
    }

    /* LENGTH must exactly match the file payload - catches a corrupted
     * LENGTH field (e.g. one claiming far more data than the file actually
     * has) before the chunked read loop below ever starts. */
    {
        lfs_soff_t fsize = lfs_file_size(lfs, &file);
        if (fsize < (lfs_soff_t)(sizeof(stored_crc) + sizeof(length)) ||
            length != (uint32_t)fsize - sizeof(stored_crc) - sizeof(length)) {
            LFS_ERROR("verify_crc: %s size mismatch (fsize=%ld, length_field=%lu)\n",
                filename, (long)fsize, (unsigned long)length);
            lfs_file_close(lfs, &file);
            return LFS_ERR_CORRUPT;
        }
    }

    /* CRC over LENGTH + DATA, read into a small stack chunk buffer. */
    calculated_crc = util_crc_crc32_update(0xFFFFFFFF, (const uint8_t *)&length, sizeof(length));

    {
        uint8_t chunk[LFS_FILE_CHUNK_SIZE];
        uint32_t total_read = 0;

        while (total_read < length) {
            uint32_t to_read = (length - total_read > LFS_FILE_CHUNK_SIZE) ?
                                LFS_FILE_CHUNK_SIZE : (length - total_read);
            lfs_ssize_t chunk_read = lfs_file_read(lfs, &file, chunk, to_read);

            if (chunk_read < 0) {
                LFS_ERROR("verify_crc: %s data read failed, err=%d\n", filename, (int)chunk_read);
                lfs_file_close(lfs, &file);
                return (int)chunk_read;
            }
            if (chunk_read == 0) {
                LFS_ERROR("verify_crc: %s data truncated (%lu/%lu bytes)\n",
                    filename, (unsigned long)total_read, (unsigned long)length);
                lfs_file_close(lfs, &file);
                return LFS_ERR_CORRUPT;
            }

            calculated_crc = util_crc_crc32_update(calculated_crc, chunk, (uint32_t)chunk_read);
            total_read += (uint32_t)chunk_read;
        }
    }

    lfs_file_close(lfs, &file);

    calculated_crc = util_crc_crc32_final(calculated_crc);

    /* Compare stored CRC and computed CRC */
    if (stored_crc != calculated_crc) {
        LFS_ERROR("verify_crc: %s crc mismatch (stored=0x%08lX calc=0x%08lX len=%lu)\n",
            filename, (unsigned long)stored_crc, (unsigned long)calculated_crc, (unsigned long)length);
        return LFS_ERR_CORRUPT;
    }

    /* Output fields on success */
    if (out_crc) {
        *out_crc = stored_crc;
    }
    if (out_length) {
        *out_length = length;
    }

    return 0;
}

int lfs_file_verify_crc(lfs_t *lfs, const char *filename,
                        uint32_t *out_crc, uint32_t *out_length)
{
    lfs_port_scratch_t *s = lfs_port_scratch_take();
    int ret;

    if (!s)
        return LFS_ERR_NOMEM;
    ret = lfs_file_verify_crc_locked(s, lfs, filename, out_crc, out_length);
    lfs_port_scratch_give();
    return ret;
}

/* Two files open at once: the destination takes the scratch data area as its
 * cache, so lfs_file_copy_with_crc() refuses a caller holding the buffer. */
static int lfs_file_copy_with_crc_locked(lfs_port_scratch_t *s, lfs_t *lfs,
                                         const char *src_filename,
                                         const char *dst_filename)
{
    lfs_file_t src, dst;
    struct lfs_file_config src_cfg, dst_cfg;
    uint8_t buffer[LFS_FILE_CHUNK_SIZE];

    if (!lfs || !src_filename || !dst_filename) {
        return LFS_ERR_INVAL;
    }

    /* Verify source file first */
    int err = lfs_file_verify_crc_locked(s, lfs, src_filename, NULL, NULL);
    if (err) {
        return err;
    }

    /* Open source */
    err = file_open(lfs, &src, &src_cfg, s->cache, src_filename, LFS_O_RDONLY);
    if (err) {
        return err;
    }

    /* Open destination */
    err = file_open(lfs, &dst, &dst_cfg, s->data, dst_filename,
                    LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC);
    if (err) {
        lfs_file_close(lfs, &src);
        return err;
    }

    /* Copy file */
    while (1) {
        lfs_ssize_t read_size = lfs_file_read(lfs, &src, buffer, LFS_FILE_CHUNK_SIZE);
        if (read_size < 0) {
            lfs_file_close(lfs, &src);
            lfs_file_close(lfs, &dst);
            return read_size;
        }
        if (read_size == 0) break;

        lfs_ssize_t written = lfs_file_write(lfs, &dst, buffer, read_size);
        if (written != read_size) {
            lfs_file_close(lfs, &src);
            lfs_file_close(lfs, &dst);
            return (written < 0) ? written : LFS_ERR_IO;
        }
    }

    lfs_file_close(lfs, &src);
    lfs_port_recover(lfs_file_close(lfs, &dst));

    /* Verify destination */
    return lfs_file_verify_crc_locked(s, lfs, dst_filename, NULL, NULL);
}

int lfs_file_copy_with_crc(lfs_t *lfs, const char *src_filename,
                           const char *dst_filename)
{
    lfs_port_scratch_t *s = lfs_port_scratch_take();
    int ret;

    if (!s)
        return LFS_ERR_NOMEM;
    if (lfs_port_scratch_depth() > 1) {
        /* the caller already holds the buffer and may keep bytes in data,
         * which the copy would overwrite as its second file cache */
        LFS_ERROR("copy %s -> %s: shared buffer already held by the caller\n",
            src_filename ? src_filename : "?", dst_filename ? dst_filename : "?");
        ret = LFS_ERR_INVAL;
    } else {
        ret = lfs_port_write_gate();
        if (!ret)
            ret = lfs_port_recover(lfs_file_copy_with_crc_locked(s, lfs, src_filename, dst_filename));
    }
    lfs_port_scratch_give();
    return ret;
}

int lfs_file_make_backup_name(const char *filename,
                              char *backup_name,
                              uint32_t buf_size)
{
    if (!filename || !backup_name || buf_size == 0) return -1;
    int n = snprintf(backup_name, buf_size, "%s.bak", filename);
    if (n <= 0 || (uint32_t)n >= buf_size) return -1;
    return 0;
}

int lfs_file_verify(lfs_t *lfs,
                       const char *filename,
                       void *data,
                       uint32_t buffer_size,
                       uint32_t *output_size,
                       bool restore_with_backup)
{
    if (!lfs || !filename) {
        LFS_ERROR("verify_or_restore: invalid args\n");
        return LFS_ERR_INVAL;
    }

    uint32_t crc = 0;
    uint32_t len = 0;
    int ret;

    /* --------------------------------------------------------
     * Step 1: verify primary
     * -------------------------------------------------------- */
    ret = lfs_file_verify_crc(lfs, filename, &crc, &len);

    if (ret == 0) {
        /* primary valid */
        if (output_size) {
            *output_size = len;
        }

        if (data) {
            if (len > buffer_size) {
                LFS_ERROR("verify_or_restore: buffer too small (%lu < %lu)\n",
                    (unsigned long)buffer_size,
                    (unsigned long)len);
                return LFS_ERR_NOMEM;
            }

            uint32_t actual = 0;
            ret = lfs_file_read_with_crc(lfs, filename, data,
                             &actual, buffer_size);
            if (ret != 0 || actual != len) {
                /* The verify pass succeeded but the payload read did not -
                 * returning OK here would hand the caller a partially
                 * filled buffer. Fall through to the backup path. */
                LFS_ERROR("verify_or_restore: primary read failed "
                    "(%s, ret=%d, actual=%lu/%lu)\n",
                    filename, ret, (unsigned long)actual, (unsigned long)len);
                if (ret == 0) {
                    ret = LFS_ERR_IO;
                }
            } else {
                return LFS_VERIFY_OK;
            }
        } else {
            /* verify-only */
            return LFS_VERIFY_OK;
        }
    }

    if (!restore_with_backup) {
        /* No backup, but "never written yet" still isn't an error. */
        if (ret == LFS_ERR_NOENT) {
            if (output_size) {
                *output_size = 0;
            }
            return LFS_VER_NOT_FOUND;
        }
        return LFS_VERIFY_ERROR;
    }

    /* remember primary error (NOENT / CORRUPT / IO, ...) */
    int primary_ret = ret;

    /* --------------------------------------------------------
     * Step 2: verify backup "<filename>.bak"
     * -------------------------------------------------------- */
    char bak[64];

    ret = lfs_file_make_backup_name(filename, bak, sizeof(bak));
    if (ret != 0) {
        LFS_ERROR("verify_or_restore: make_backup_name failed (%s)\n",
            filename);
        return ret;
    }

    uint32_t bak_crc = 0;
    uint32_t bak_len = 0;
    int bak_ret = lfs_file_verify_crc(lfs, bak, &bak_crc, &bak_len);

    if (bak_ret == 0) {
        /* backup valid - restore */
        if (output_size) {
            *output_size = bak_len;
        }

        if (data && bak_len > buffer_size) {
            LFS_ERROR("verify_or_restore: buffer too small for backup (%lu < %lu)\n",
                (unsigned long)buffer_size,
                (unsigned long)bak_len);
            return LFS_ERR_NOMEM;
        }

        LFS_WARN("verify_or_restore: restoring '%s' from '%s'\n",
            filename, bak);

        /* backup -> primary */
        ret = lfs_file_copy_with_crc(lfs, bak, filename);
        if (ret != 0) {
            LFS_ERROR("verify_or_restore: restore copy failed (%s <- %s)\n",
                filename, bak);
            return ret;
        }

        if (data) {
            uint32_t actual = 0;
            ret = lfs_file_read_with_crc(lfs, filename, data,
                             &actual, buffer_size);
            if (ret != 0 || actual != bak_len) {
                LFS_ERROR("verify_or_restore: read after restore failed (%s)\n",
                    filename);
                return (ret != 0) ? ret : LFS_ERR_IO;
            }
        }

        return LFS_VERIFY_RESTORED;
    }

    /* --------------------------------------------------------
     * Step 3: no valid primary nor backup
     *
     *  - both missing (NOENT + NOENT)  -> treat as "not found"
     *  - any other combination         -> error
     *
     * This means:
     *   primary corrupted + backup missing      -> ERROR
     *   primary missing   + backup corrupted    -> ERROR
     *   primary corrupted + backup corrupted    -> ERROR
     *   primary IO error  + backup missing/...  -> ERROR
     * -------------------------------------------------------- */

    if (primary_ret == LFS_ERR_NOENT && bak_ret == LFS_ERR_NOENT) {
        LFS_WARN("verify_or_restore: neither primary nor backup found (%s)\n",
            filename);
        if (output_size) {
            *output_size = 0;
        }
        return LFS_VER_NOT_FOUND;   /* caller can treat as "need init" */
    }

    LFS_ERROR("verify_or_restore: no valid data (file:%s, backup:%s) "
        "(primary=%d, backup=%d)\n",
        filename, bak, primary_ret, bak_ret);

    return LFS_VERIFY_ERROR;
}

int lfs_file_verify_or_restore_with_backup(lfs_t *lfs,
                       const char *filename,
                       void *data,
                       uint32_t buffer_size,
                       uint32_t *output_size)
{
    return lfs_file_verify(lfs, filename, data, buffer_size, output_size, true);
}

#if 0
int lfs_file_update_with_backup(lfs_t *lfs,
                const char *filename,
                const void *data,
                uint32_t data_size)
{
    int ret;
    char bak[64];

    if (!lfs || !filename || !data || data_size == 0) {
        LFS_ERROR("update_with_backup: invalid args\n");
        return LFS_ERR_INVAL;
    }

    /* 1) write primary with CRC header */
    ret = lfs_file_write_with_crc(lfs, filename, data, data_size);
    if (ret != 0) {
        LFS_ERROR("update_with_backup: primary update failed (%s)\n",
            filename);
        return ret;
    }

    /* 2) build backup name "<filename>.bak" */
    ret = lfs_file_make_backup_name(filename, bak, sizeof(bak));
    if (ret != 0) {
        LFS_ERROR("update_with_backup: make_backup_name failed (%s)\n",
            filename);
        return ret;
    }

    /* 3) primary -> backup with CRC verification */
    ret = lfs_file_copy_with_crc(lfs, filename, bak);
    if (ret != 0) {
        LFS_ERROR("update_with_backup: backup update failed (%s -> %s)\n",
            filename, bak);
        return ret;
    }

    return 0;
}
#else
int lfs_file_update(lfs_t *lfs,
                const char *filename,
                const void *data,
                uint32_t data_size, bool backup)
{
    int ret;

    if (!lfs || !filename || !data || data_size == 0) {
        LFS_ERROR("update_with_backup: invalid args\n");
        return LFS_ERR_INVAL;
    }

    /* 1) write primary with CRC */
    ret = _lfs_file_write_with_crc(lfs, filename, data, data_size, true);
    if (ret != 0) {
        LFS_ERROR("update_with_backup: primary update failed (%s)\n", filename);
        return ret;
    }

    if (backup) {
        char filename_bak[64];

        /* 2) build backup name "<filename>.bak" */
        ret = lfs_file_make_backup_name(filename, filename_bak, sizeof(filename_bak));
        if (ret != 0) {
            LFS_ERROR("update_with_backup: make_backup_name failed (%s)\n",
                    filename);
            return ret;
        }

        /* 3) write backup with CRC */
        ret = _lfs_file_write_with_crc(lfs, filename_bak, data, data_size, true);
        if (ret != 0) {
            LFS_ERROR("update_with_backup: backup update failed (%s -> %s)\n",
                    filename, filename_bak);
            return ret;
        }
    }

    return 0;
}

int lfs_file_update_with_backup(lfs_t *lfs,
                const char *filename,
                const void *data,
                uint32_t data_size)
{
    return lfs_file_update(lfs, filename, data, data_size, true);
}
#endif

/* The shared cache is held only for the read, so the caller can print
 * without blocking other file users. */
lfs_ssize_t lfs_file_read_at(lfs_t *lfs, const char *filename,
                             uint32_t offset, void *buf, uint32_t n)
{
    lfs_port_scratch_t *s;
    lfs_file_t file;
    struct lfs_file_config fcfg;
    lfs_ssize_t got;
    int err;

    if (!lfs || !filename || (!buf && n))
        return LFS_ERR_INVAL;
    s = lfs_port_scratch_take();
    if (!s)
        return LFS_ERR_NOMEM;
    err = file_open(lfs, &file, &fcfg, s->cache, filename, LFS_O_RDONLY);
    if (err) {
        lfs_port_scratch_give();
        return err;
    }
    got = lfs_file_seek(lfs, &file, offset, LFS_SEEK_SET);
    if (got >= 0)
        got = lfs_file_read(lfs, &file, buf, n);
    lfs_file_close(lfs, &file);
    lfs_port_scratch_give();
    return got;
}

int lfs_file_fs_usage(lfs_t *lfs, uint32_t *used_blocks, uint32_t *total_blocks)
{
    lfs_ssize_t used;

    if (!lfs)
        return LFS_ERR_INVAL;
    used = lfs_fs_size(lfs);
    if (used < 0)
        return (int)used;
    if (used_blocks)
        *used_blocks = (uint32_t)used;
    if (total_blocks)
        *total_blocks = lfs->cfg->block_count;
    return 0;
}

int lfs_file_append(lfs_t *lfs, const char *filename,
                    const void *data, uint32_t length)
{
    lfs_port_scratch_t *s;
    lfs_file_t file;
    struct lfs_file_config fcfg;
    struct lfs_info info;
    lfs_ssize_t wrote;
    bool existed;
    int ret, close_ret;

    if (!lfs || !filename || (!data && length))
        return LFS_ERR_INVAL;
    if (length == 0)
        return 0;
    s = lfs_port_scratch_take();
    if (!s)
        return LFS_ERR_NOMEM;
    ret = lfs_port_write_gate();
    if (ret) {
        lfs_port_scratch_give();
        return ret;
    }
    existed = lfs_stat(lfs, filename, &info) == 0;
    ret = file_open(lfs, &file, &fcfg, s->cache, filename,
                    LFS_O_WRONLY | LFS_O_CREAT | LFS_O_APPEND);
    if (ret) {
        lfs_port_scratch_give();
        return lfs_port_recover(ret);
    }
    wrote = lfs_file_write(lfs, &file, data, length);
    ret = (wrote == (lfs_ssize_t)length) ? 0 : (wrote < 0) ? (int)wrote : LFS_ERR_IO;
    /* the data is committed in close; on a failed write close keeps the old file */
    close_ret = lfs_file_close(lfs, &file);
    if (ret == 0 && close_ret < 0)
        ret = close_ret;
    lfs_port_recover(ret);
    if (ret && !existed && !lfs_port_remount_pending())
        lfs_port_recover(lfs_remove(lfs, filename));  /* open already created it, empty */
    lfs_port_scratch_give();
    return ret;
}

int lfs_file_print_data(lfs_t *lfs, const char *filename,
                        uint32_t print_flags, uint32_t offset, uint32_t size)
{
    uint32_t hdr[2];
    uint32_t stored_crc, file_length;
    uint32_t print_size, actual_offset;
    uint8_t chunk[256];     /* whole rows of 16 and of 64 */
    lfs_ssize_t got;

    if (!lfs || !filename) {
        return LFS_ERR_INVAL;
    }

    /* Read CRC and LENGTH */
    got = lfs_file_read_at(lfs, filename, 0, hdr, sizeof(hdr));
    if (got != (lfs_ssize_t)sizeof(hdr)) {
        return (got < 0) ? (int)got : LFS_ERR_CORRUPT;
    }
    stored_crc = hdr[0];
    file_length = hdr[1];

    /* Print header (always shown) */
    printf("\n=== File: %s ===\n", filename);
    printf("CRC32  : 0x%08X\n", (unsigned int)stored_crc);
    printf("LENGTH : %lu bytes\n", (unsigned long)file_length);

    /* Determine print range */
    actual_offset = (offset > file_length) ? file_length : offset;
    if (size == 0 || (actual_offset + size) > file_length) {
        print_size = file_length - actual_offset;
    } else {
        print_size = size;
    }

    /* If no print flags or zero print size, just show header */
    if (print_flags == 0 || print_size == 0) {
        return 0;
    }

    /* Print data section header */
    printf("DATA   : Offset=%lu, Size=%lu bytes\n",
                  (unsigned long)actual_offset, (unsigned long)print_size);

    if ((print_flags & LFS_PRINT_HEX) && (print_flags & LFS_PRINT_STRING)) {
        printf("Offset   : 00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F | ASCII\n");
        printf("---------|-------------------------------------------------|----------------\n");
    } else if (print_flags & LFS_PRINT_HEX) {
        printf("Offset   : 00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F\n");
        printf("---------|-------------------------------------------------\n");
    } else if (print_flags & LFS_PRINT_STRING) {
        printf("---------|----------------\n");
    }

    for (uint32_t base = 0; base < print_size; base += sizeof(chunk)) {
        uint32_t n = (print_size - base > sizeof(chunk)) ? sizeof(chunk) : (print_size - base);
        uint32_t i, j;

        got = lfs_file_read_at(lfs, filename, LFS_FILE_DATA_OFFSET + actual_offset + base, chunk, n);
        if (got < 0) {
            return (int)got;
        }

        /* A short read prints its complete rows, then fails like the
         * row-by-row reader did. */
        if (print_flags & LFS_PRINT_HEX) {
            /* hex, with the string side by side if asked */
            for (i = 0; i < n; i += 16) {
                uint32_t row_len = (n - i > 16) ? 16 : (n - i);

                if (i + row_len > (uint32_t)got)
                    return LFS_ERR_IO;
                printf("%08lX : ", (unsigned long)(actual_offset + base + i));
                for (j = 0; j < 16; j++) {
                    if (j < row_len)
                        printf("%02X ", chunk[i + j]);
                    else
                        printf("   ");
                }
                if (print_flags & LFS_PRINT_STRING) {
                    printf("| ");
                    for (j = 0; j < row_len; j++) {
                        uint8_t c = chunk[i + j];
                        printf("%c", (c >= 32 && c <= 126) ? c : '.');
                    }
                }
                printf("\n");
            }
        } else if (print_flags & LFS_PRINT_STRING) {
            /* String only - 64 chars/line, same as before */
            for (i = 0; i < n; i += 64) {
                uint32_t row_len = (n - i > 64) ? 64 : (n - i);

                if (i + row_len > (uint32_t)got)
                    return LFS_ERR_IO;
                for (j = 0; j < row_len; j++) {
                    uint8_t c = chunk[i + j];
                    printf("%c", (c >= 32 && c <= 126) ? c : '.');
                }
                printf("\n");
            }
        }
    }

    printf("=== End of file ===\n\n");
    return 0;
}
