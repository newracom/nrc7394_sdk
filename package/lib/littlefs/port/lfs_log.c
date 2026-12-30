/*
 * LittleFS rotating log
 *
 * Copyright (c) 2025
 * SPDX-License-Identifier: MIT
 */

#include "lfs_log.h"
#include "lfs_port.h"
#include "lfs_file_utils.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdio.h>
#include <string.h>

/* The shared buffer lock is held across each call, so a rotation and the
 * append after it, or the size check and the read, are never interleaved
 * with another caller's. */

static bool log_valid(const lfs_log_cfg_t *log)
{
    return log && log->name && log->file_max > 0 &&
           log->files >= 1 && log->files <= LFS_LOG_FILES_MAX;
}

int lfs_log_path(const lfs_log_cfg_t *log, uint8_t index, char *path, uint32_t size)
{
    int n;

    if (!log_valid(log) || index >= log->files || !path || size == 0)
        return LFS_ERR_INVAL;
    n = snprintf(path, size, "%s.%u", log->name, (unsigned)index);
    return (n > 0 && (uint32_t)n < size) ? 0 : LFS_ERR_INVAL;
}

static int file_size(lfs_t *lfs, const lfs_log_cfg_t *log, uint8_t index, uint32_t *size)
{
    char path[LFS_LOG_PATH_MAX];
    struct lfs_info info;
    int ret = lfs_log_path(log, index, path, sizeof(path));

    *size = 0;
    if (ret)
        return ret;
    ret = lfs_stat(lfs, path, &info);
    if (ret == LFS_ERR_NOENT)
        return 0;
    if (ret < 0)
        return ret;
    *size = info.size;
    return 0;
}

/* .n-2 -> .n-1 (replacing it), ..., .0 -> .1; each rename is atomic, so a
 * power cut part way only leaves a gap that the next rotation closes. */
static int rotate(lfs_t *lfs, const lfs_log_cfg_t *log)
{
    char from[LFS_LOG_PATH_MAX], to[LFS_LOG_PATH_MAX];
    int ret;

    if (log->files == 1) {
        ret = lfs_log_path(log, 0, from, sizeof(from));
        if (!ret)
            ret = lfs_remove(lfs, from);
        return ret == LFS_ERR_NOENT ? 0 : ret;
    }
    for (uint8_t i = log->files - 1; i > 0; i--) {
        ret = lfs_log_path(log, i - 1, from, sizeof(from));
        if (!ret)
            ret = lfs_log_path(log, i, to, sizeof(to));
        if (!ret)
            ret = lfs_rename(lfs, from, to);
        if (ret && ret != LFS_ERR_NOENT)
            return ret;
    }
    return 0;
}

/* Frees room: 0 when the oldest file was removed, <name>.0 itself last, so a
 * full filesystem costs old records rather than stopping the log. */
static int drop_oldest(lfs_t *lfs, const lfs_log_cfg_t *log)
{
    char path[LFS_LOG_PATH_MAX];

    for (uint8_t i = log->files; i-- > 0; ) {
        if (lfs_log_path(log, i, path, sizeof(path)) == 0 &&
            lfs_port_recover(lfs_remove(lfs, path)) == 0)
            return 0;
    }
    return LFS_ERR_NOSPC;
}

/* "a/b/name.0": makes "a" and "a/b" */
static int make_dirs(lfs_t *lfs, const char *path)
{
    char dir[LFS_LOG_PATH_MAX];
    size_t n = strlen(path);
    int ret;

    if (n >= sizeof(dir))
        return LFS_ERR_INVAL;
    memcpy(dir, path, n + 1);
    for (char *p = dir + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        ret = lfs_mkdir(lfs, dir);
        *p = '/';
        if (ret && ret != LFS_ERR_EXIST)
            return ret;
    }
    return 0;
}

static int append_once(lfs_t *lfs, const lfs_log_cfg_t *log, const char *path,
                       const void *data, uint32_t length)
{
    uint32_t size;
    int ret = file_size(lfs, log, 0, &size);

    if (!ret && size > 0 && size + length > log->file_max)
        ret = lfs_port_recover(rotate(lfs, log));
    if (!ret) {
        ret = lfs_file_append(lfs, path, data, length);
        if (ret == LFS_ERR_NOENT) {
            ret = lfs_port_recover(make_dirs(lfs, path));   /* NOSPC on a full filesystem */
            if (!ret)
                ret = lfs_file_append(lfs, path, data, length);
        }
    }
    return ret;
}

int lfs_log_append(lfs_t *lfs, const lfs_log_cfg_t *log, const void *data, uint32_t length)
{
    char path[LFS_LOG_PATH_MAX];
    int ret;

    if (!lfs || !log_valid(log) || (!data && length) || length > log->file_max)
        return LFS_ERR_INVAL;
    if (length == 0)
        return 0;
    if (!lfs_port_scratch_take())
        return LFS_ERR_NOMEM;
    ret = lfs_port_write_gate();
    if (!ret)
        ret = lfs_log_path(log, 0, path, sizeof(path));
    /* a full filesystem, in the rotation or the append: give up old files
     * one at a time, at most `files` rounds */
    while (!ret) {
        ret = append_once(lfs, log, path, data, length);
        if (ret != LFS_ERR_NOSPC || lfs_port_remount_pending() || drop_oldest(lfs, log) != 0)
            break;
        LFS_WARN("log %s: filesystem full, oldest file dropped\n", log->name);
        ret = 0;
    }
    lfs_port_scratch_give();
    return ret;
}

int lfs_log_size(lfs_t *lfs, const lfs_log_cfg_t *log, uint32_t *total)
{
    uint32_t size;
    int ret = 0;

    if (!lfs || !log_valid(log) || !total)
        return LFS_ERR_INVAL;
    *total = 0;
    if (!lfs_port_scratch_take())
        return LFS_ERR_NOMEM;
    for (uint8_t i = 0; i < log->files && !ret; i++) {
        ret = file_size(lfs, log, i, &size);
        *total += size;
    }
    lfs_port_scratch_give();
    return ret;
}

lfs_ssize_t lfs_log_read(lfs_t *lfs, const lfs_log_cfg_t *log,
                         uint32_t offset, void *buf, uint32_t n)
{
    char path[LFS_LOG_PATH_MAX];
    uint32_t size;
    lfs_ssize_t ret = 0;

    if (!lfs || !log_valid(log) || (!buf && n))
        return LFS_ERR_INVAL;
    if (!lfs_port_scratch_take())
        return LFS_ERR_NOMEM;
    for (uint8_t i = log->files; i-- > 0; ) {
        ret = file_size(lfs, log, i, &size);
        if (ret)
            break;
        if (offset < size) {
            ret = lfs_log_path(log, i, path, sizeof(path));
            if (!ret)
                ret = lfs_file_read_at(lfs, path, offset,
                                       buf, n < size - offset ? n : size - offset);
            break;
        }
        offset -= size;
    }
    lfs_port_scratch_give();
    return ret;
}

int lfs_log_clear(lfs_t *lfs, const lfs_log_cfg_t *log)
{
    char path[LFS_LOG_PATH_MAX];
    int ret = 0, r;

    if (!lfs || !log_valid(log))
        return LFS_ERR_INVAL;
    if (!lfs_port_scratch_take())
        return LFS_ERR_NOMEM;
    for (uint8_t i = 0; i < log->files; i++) {
        r = lfs_port_write_gate();
        if (r) {
            ret = ret ? ret : r;
            break;
        }
        r = lfs_log_path(log, i, path, sizeof(path));
        if (!r)
            r = lfs_port_recover(lfs_remove(lfs, path));
        if (r && r != LFS_ERR_NOENT && !ret)
            ret = r;
    }
    lfs_port_scratch_give();
    return ret;
}

/* ------------------------------------------------------------------------ */
/* Record log                                                               */

/* Guards every rlog batch; held only to copy bytes, never across flash I/O.
 * Order: shared buffer, then this. */
static SemaphoreHandle_t rlog_mutex;
static StaticSemaphore_t rlog_mutex_buf;

static bool rlog_lock(void)
{
    taskENTER_CRITICAL();
    if (!rlog_mutex)
        rlog_mutex = xSemaphoreCreateMutexStatic(&rlog_mutex_buf);
    taskEXIT_CRITICAL();
    return rlog_mutex && xSemaphoreTake(rlog_mutex, portMAX_DELAY) == pdTRUE;
}

static void rlog_unlock(void)
{
    xSemaphoreGive(rlog_mutex);
}

static void hdr_put(uint8_t *p, const lfs_rlog_hdr_t *h)
{
    for (int i = 0; i < 8; i++)
        p[i] = (uint8_t)(h->time_ms >> (8 * i));
    p[8] = (uint8_t)h->boot;
    p[9] = (uint8_t)(h->boot >> 8);
    p[10] = h->type;
    p[11] = h->len;
}

static void hdr_get(const uint8_t *p, lfs_rlog_hdr_t *h)
{
    h->time_ms = 0;
    for (int i = 0; i < 8; i++)
        h->time_ms |= (uint64_t)p[i] << (8 * i);
    h->boot = (uint16_t)(p[8] | p[9] << 8);
    h->type = p[10];
    h->len = p[11];
}

static uint32_t count_records(const uint8_t *p, uint32_t n)
{
    uint32_t cnt = 0;

    for (uint32_t pos = 0; pos + LFS_RLOG_HDR_SIZE <= n; pos += LFS_RLOG_HDR_SIZE + p[pos + 11])
        cnt++;
    return cnt;
}

/* Every record of one file, through work. stop: cb asked to stop. */
static int walk_file(lfs_t *lfs, const char *path, uint8_t *work, uint32_t work_size,
                     lfs_rlog_cb_t cb, void *ctx, bool *stop)
{
    uint32_t off = 0, have = 0, p;
    lfs_rlog_hdr_t h;
    lfs_ssize_t got;

    for (;;) {
        got = lfs_file_read_at(lfs, path, off + have, work + have, work_size - have);
        if (got == LFS_ERR_NOENT)
            return 0;               /* not there, or rotated away meanwhile */
        if (got < 0)
            return (int)got;
        have += (uint32_t)got;
        for (p = 0; have - p >= LFS_RLOG_HDR_SIZE; p += LFS_RLOG_HDR_SIZE + h.len) {
            hdr_get(&work[p], &h);
            if (have - p < LFS_RLOG_HDR_SIZE + (uint32_t)h.len)
                break;
            if (!cb(ctx, &h, &work[p + LFS_RLOG_HDR_SIZE])) {
                *stop = true;
                return 0;
            }
        }
        if (got == 0)
            return have > p ? LFS_ERR_CORRUPT : 0;
        memmove(work, work + p, have - p);
        off += p;
        have -= p;
    }
}

int lfs_rlog_foreach(lfs_t *lfs, const lfs_log_cfg_t *log, void *work, uint32_t work_size,
                     lfs_rlog_cb_t cb, void *ctx)
{
    char path[LFS_LOG_PATH_MAX];
    bool stop = false;
    int ret = 0;

    if (!lfs || !log_valid(log) || !work || work_size < LFS_RLOG_REC_MAX || !cb)
        return LFS_ERR_INVAL;
    for (uint8_t i = log->files; i-- > 0 && !ret && !stop; ) {
        ret = lfs_log_path(log, i, path, sizeof(path));
        if (!ret)
            ret = walk_file(lfs, path, work, work_size, cb, ctx, &stop);
    }
    return ret;
}

static bool last_boot_cb(void *ctx, const lfs_rlog_hdr_t *hdr, const uint8_t *data)
{
    (void)data;
    *(int32_t *)ctx = hdr->boot;
    return true;
}

int lfs_rlog_init(lfs_t *lfs, lfs_rlog_t *rlog, const lfs_rlog_cfg_t *cfg)
{
    lfs_port_scratch_t *s;
    char path[LFS_LOG_PATH_MAX];
    int32_t last = -1;
    bool stop = false;
    int ret = 0;

    if (!lfs || !rlog || !cfg || !log_valid(&cfg->log) || !cfg->buf ||
        cfg->buf_size < LFS_RLOG_REC_MAX || cfg->buf_size > cfg->log.file_max ||
        cfg->buf_size > LFS_PORT_SCRATCH_DATA_SIZE || cfg->flush_bytes > cfg->buf_size)
        return LFS_ERR_INVAL;
    memset(rlog, 0, sizeof(*rlog));
    rlog->cfg = cfg;

    /* the newest file with a record holds the last boot */
    s = lfs_port_scratch_take();
    if (!s)
        return LFS_ERR_NOMEM;
    for (uint8_t i = 0; i < cfg->log.files && last < 0 && !ret; i++) {
        ret = lfs_log_path(&cfg->log, i, path, sizeof(path));
        if (!ret)
            ret = walk_file(lfs, path, s->data, LFS_PORT_SCRATCH_DATA_SIZE,
                            last_boot_cb, &last, &stop);
    }
    lfs_port_scratch_give();
    rlog->boot = (uint16_t)(last + 1);
    if (rlog->boot == 0)
        rlog->boot = 1;
    return ret;
}

int lfs_rlog_flush(lfs_t *lfs, lfs_rlog_t *rlog)
{
    lfs_port_scratch_t *s;
    uint64_t first;
    uint32_t n;
    int ret;

    if (!lfs || !rlog || !rlog->cfg)
        return LFS_ERR_INVAL;
    s = lfs_port_scratch_take();
    if (!s)
        return LFS_ERR_NOMEM;
    /* move the batch out, so adds go on while the flash is written */
    if (!rlog_lock()) {
        lfs_port_scratch_give();
        return LFS_ERR_NOMEM;
    }
    n = rlog->used;
    first = rlog->first_ms;
    memcpy(s->data, rlog->cfg->buf, n);
    rlog->used = 0;
    rlog_unlock();

    ret = n ? lfs_log_append(lfs, &rlog->cfg->log, s->data, n) : 0;
    if (ret && rlog_lock()) {
        uint8_t *buf = rlog->cfg->buf;

        if (rlog->used + n <= rlog->cfg->buf_size) {
            memmove(buf + n, buf, rlog->used);
            memcpy(buf, s->data, n);
            rlog->used += n;
            rlog->first_ms = first;
        } else {
            rlog->dropped += count_records(s->data, n);
        }
        rlog_unlock();
    }
    lfs_port_scratch_give();
    return ret;
}

int lfs_rlog_add(lfs_t *lfs, lfs_rlog_t *rlog, uint8_t type,
                 const void *data, uint8_t len, bool now)
{
    const lfs_rlog_cfg_t *cfg;
    lfs_rlog_hdr_t h;
    uint32_t rec = LFS_RLOG_HDR_SIZE + len, used = 0;
    bool kept = false;
    int ret = 0;

    if (!lfs || !rlog || !rlog->cfg || (!data && len))
        return LFS_ERR_INVAL;
    cfg = rlog->cfg;
    h.time_ms = cfg->now_ms ? cfg->now_ms() : 0;
    h.boot = rlog->boot;
    h.type = type;
    h.len = len;

    for (int tries = 0; tries < 2 && !kept; tries++) {
        if (tries)
            ret = lfs_rlog_flush(lfs, rlog);   /* no room: make some */
        if (!rlog_lock())
            return LFS_ERR_NOMEM;
        if (rlog->used + rec <= cfg->buf_size) {
            if (rlog->used == 0)
                rlog->first_ms = h.time_ms;
            hdr_put(cfg->buf + rlog->used, &h);
            if (len)
                memcpy(cfg->buf + rlog->used + LFS_RLOG_HDR_SIZE, data, len);
            rlog->used += rec;
            kept = true;
        }
        used = rlog->used;
        if (!kept && tries)
            rlog->dropped++;
        rlog_unlock();
    }
    if (!kept)
        return ret ? ret : LFS_ERR_NOSPC;
    if (now || used >= (cfg->flush_bytes ? cfg->flush_bytes : cfg->buf_size - LFS_RLOG_HDR_SIZE))
        return lfs_rlog_flush(lfs, rlog);
    return 0;
}

int lfs_rlog_tick(lfs_t *lfs, lfs_rlog_t *rlog)
{
    uint64_t now;
    bool due;

    if (!lfs || !rlog || !rlog->cfg)
        return LFS_ERR_INVAL;
    if (!rlog->cfg->flush_ms || !rlog->cfg->now_ms)
        return 0;
    now = rlog->cfg->now_ms();
    if (!rlog_lock())
        return LFS_ERR_NOMEM;
    due = rlog->used && now - rlog->first_ms >= rlog->cfg->flush_ms;
    rlog_unlock();
    return due ? lfs_rlog_flush(lfs, rlog) : 0;
}
