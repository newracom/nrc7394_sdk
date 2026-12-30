/*
 * LittleFS with a CRC per file (lfs_port.h). LittleFS (lfs.c, unmodified)
 * is built here with its file calls renamed; the public names wrap them.
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 *
 * The attribute holds the CRC-32 of the content (as zlib's) and the size it
 * covers; LittleFS writes it in the commit of the file's metadata. Writes in
 * order at the end (a new or truncated file, an append) extend a running
 * CRC; any other write (an overwrite, a truncate, a file without the
 * attribute) is read back through the same handle before the commit. A file
 * opened for writing is opened for reading too, for its attribute and the
 * read back. A size that is not the file's marks a CRC left behind by an
 * older firmware's write: such a file is read unchecked.
 */
#define lfs_file_open       lfs_core_file_open
#define lfs_file_opencfg    lfs_core_file_opencfg
#define lfs_file_close      lfs_core_file_close
#define lfs_file_sync       lfs_core_file_sync
#define lfs_file_read       lfs_core_file_read
#define lfs_file_write      lfs_core_file_write
#define lfs_file_truncate   lfs_core_file_truncate
#include "lfs.c"
#undef lfs_file_open
#undef lfs_file_opencfg
#undef lfs_file_close
#undef lfs_file_sync
#undef lfs_file_read
#undef lfs_file_write
#undef lfs_file_truncate

#include "lfs_port.h"
#include "lfs_config.h"
#include "flash_pair.h"
#include "storage_port.h"

int lfs_file_open(lfs_t *lfs, lfs_file_t *file, const char *path, int flags);
int lfs_file_opencfg(lfs_t *lfs, lfs_file_t *file, const char *path, int flags,
                     const struct lfs_file_config *config);
int lfs_file_close(lfs_t *lfs, lfs_file_t *file);
int lfs_file_sync(lfs_t *lfs, lfs_file_t *file);
lfs_ssize_t lfs_file_read(lfs_t *lfs, lfs_file_t *file, void *buffer, lfs_size_t size);
lfs_ssize_t lfs_file_write(lfs_t *lfs, lfs_file_t *file, const void *buffer, lfs_size_t size);
int lfs_file_truncate(lfs_t *lfs, lfs_file_t *file, lfs_off_t size);

_Static_assert(LFS_PORT_BLOCK_SIZE == STORAGE_SECTOR, "a block is a mirror sector");

#define NO_SIZE     0xFFFFFFFFu     /* attribute size: none read */
#define ATTR_DEL    0x3FFu          /* attribute size of a delete */
#define F_WR        0x01            /* opened for writing */
#define F_OK        0x02            /* run covers the whole content */
#define F_HAVE      0x04            /* the stored CRC is the file's */
#define F_WROTE     0x08            /* written through this handle */
#define F_NOCRC     0x10
#define WALK_DEPTH  8
#define WALK_PATH   384

typedef struct crcf {
    struct crcf *next;
    lfs_file_t *file;
    struct lfs_file_config cfg;
    struct lfs_attr *at;
    uint32_t a[2];                  /* crc, size (little endian) */
    uint32_t run, len;              /* CRC state of [0, len) */
    uint32_t rrun, rlen;            /* read check: [0, rlen) read in order */
    uint32_t flags;
    char *path;
} crcf_t;

static const struct lfs_file_config crc_nocfg;

static crcf_t *crc_list;
static int crc_depth;               /* in a wrapped call (under the lock) */

static crcf_t *crc_find(lfs_file_t *file)
{
    crcf_t *c;
    for (c = crc_list; c && c->file != file; c = c->next)
        ;
    return c;
}

static void crc_drop(crcf_t *c)
{
    crcf_t **p;
    for (p = &crc_list; *p && *p != c; p = &(*p)->next)
        ;
    if (*p)
        *p = c->next;
    lfs_free(c);
}

static bool crc_sys(const char *path)
{
    while (*path == '/')
        path++;
    return !strncmp(path, "sys", 3) && (path[3] == '/' || path[3] == '\0');
}

static bool crc_main(lfs_t *lfs)
{
    return lfs == lfs_port_get_instance();
}

/* ---- the other copy, mounted read only ---- */

typedef struct {
    lfs_t lfs;
    struct lfs_config cfg;
    lfs_file_t f;
    struct lfs_file_config fc;
    struct lfs_attr at;
    uint32_t a[2];
    bool open;
    uint8_t buf[];                  /* read, prog, file caches; lookahead */
} view_t;

static int view_read(const struct lfs_config *c, lfs_block_t b, lfs_off_t off, void *buf, lfs_size_t n)
{
    if (b >= c->block_count || off + n > c->block_size)
        return LFS_ERR_IO;
    return storage_port_read((uint32_t)c->context + b * c->block_size + off, buf, n) ? LFS_ERR_IO : 0;
}

static int view_prog(const struct lfs_config *c, lfs_block_t b, lfs_off_t off, const void *buf, lfs_size_t n)
{
    (void)c; (void)b; (void)off; (void)buf; (void)n;
    return LFS_ERR_IO;
}

static int view_erase(const struct lfs_config *c, lfs_block_t b)
{
    (void)c; (void)b;
    return LFS_ERR_IO;
}

static int view_sync(const struct lfs_config *c)
{
    (void)c;
    return 0;
}

#ifdef LFS_THREADSAFE
static int view_lock(const struct lfs_config *c)
{
    (void)c;
    return 0;
}
#endif

static view_t *view_mount(const struct lfs_config *mc, int copy)
{
    lfs_size_t cs = mc->cache_size;
    view_t *v = lfs_malloc(sizeof(*v) + 3 * cs + mc->lookahead_size);

    if (!v)
        return NULL;
    memset(v, 0, sizeof(*v));
    v->cfg = *mc;
    v->cfg.context = (void *)flash_pair_base(NRC_STORAGE_USER_FS, copy);
    v->cfg.read = view_read;
    v->cfg.prog = view_prog;
    v->cfg.erase = view_erase;
    v->cfg.sync = view_sync;
#ifdef LFS_THREADSAFE
    v->cfg.lock = view_lock;
    v->cfg.unlock = view_lock;
#endif
    v->cfg.read_buffer = v->buf;
    v->cfg.prog_buffer = v->buf + cs;
    v->cfg.lookahead_buffer = v->buf + 3 * cs;
    v->fc.buffer = v->buf + 2 * cs;
    v->fc.attrs = &v->at;
    v->fc.attr_count = 1;
    v->at.type = LFS_PORT_CRC_ATTR;
    v->at.buffer = v->a;
    v->at.size = sizeof(v->a);
    if (lfs_mount(&v->lfs, &v->cfg)) {
        lfs_free(v);
        return NULL;
    }
    return v;
}

static void view_close(view_t *v)
{
    if (v->open)
        lfs_core_file_close(&v->lfs, &v->f);
    v->open = false;
}

static void view_unmount(view_t *v)
{
    view_close(v);
    lfs_unmount(&v->lfs);
    lfs_free(v);
}

static int view_open(view_t *v, const char *path)
{
    v->a[0] = v->a[1] = NO_SIZE;
    if (lfs_core_file_opencfg(&v->lfs, &v->f, path, LFS_O_RDONLY, &v->fc))
        return -1;
    v->open = true;
    return 0;
}

/* The open file of v against its CRC: 1 matches, 0 not, -1 no CRC */
static int view_check(view_t *v)
{
    uint8_t b[128];
    uint32_t run = 0xFFFFFFFFu;
    lfs_ssize_t n;

    if (lfs_fromle32(v->a[1]) != v->f.ctz.size)
        return -1;
    while ((n = lfs_core_file_read(&v->lfs, &v->f, b, sizeof(b))) > 0)
        run = lfs_crc(run, b, (lfs_size_t)n);
    if (n < 0)
        return 0;
    return ~run == lfs_fromle32(v->a[0]);
}

/* ---- read check and repair ---- */

static int repair_cb(void *data, lfs_block_t b)
{
    (void)data;
    return flash_pair_repair(NRC_STORAGE_USER_FS, b, 1) ? LFS_ERR_IO : 0;
}

/* The file's blocks (data, or its metadata pair when inline) from the
 * secondary copy when the file matches its CRC there */
static bool crc_repair(lfs_t *lfs, lfs_file_t *file, crcf_t *c)
{
    view_t *v;
    bool ok = false;

    if (!flash_pair_whole(NRC_STORAGE_USER_FS) || !(v = view_mount(lfs->cfg, 1)))
        return false;
    if (view_open(v, c->path) == 0 && view_check(v) == 1) {
        int err;
        if (v->f.flags & LFS_F_INLINE)
            err = repair_cb(NULL, v->f.m.pair[0]) || repair_cb(NULL, v->f.m.pair[1]);
        else
            err = lfs_ctz_traverse(&v->lfs, NULL, &v->lfs.rcache, v->f.ctz.head, v->f.ctz.size, repair_cb, NULL);
        ok = err == 0;
    }
    view_unmount(v);
    lfs_cache_drop(lfs, &lfs->rcache);
    if (!(file->flags & LFS_F_INLINE)) {
        lfs_cache_drop(lfs, &file->cache);
        file->flags &= ~LFS_F_READING;
    }
    if (ok && (v = view_mount(lfs->cfg, 0))) {
        ok = view_open(v, c->path) == 0 && view_check(v) == 1;
        view_unmount(v);
    }
    return ok;
}

static int crc_mismatch(lfs_t *lfs, lfs_file_t *file, crcf_t *c)
{
    if (!crc_main(lfs))
        return LFS_PORT_ERR_CRC;
    flash_pair_crc_error(NRC_STORAGE_USER_FS);
    storage_port_log(1, "LittleFS: %s: CRC mismatch, the data read is wrong\n", c->path);
    if (crc_repair(lfs, file, c)) {
        storage_port_log(1, "LittleFS: %s: repaired from the backup copy\n", c->path);
        flash_pair_event(NRC_STORAGE_USER_FS, NRC_STORAGE_RESTORED_FROM_BACKUP);
    }
    return LFS_PORT_ERR_CRC;
}

/* ---- the attribute before a commit ---- */

static int crc_readback(lfs_t *lfs, lfs_file_t *file, uint32_t *crc)
{
    uint8_t b[128];
    uint32_t run = 0xFFFFFFFFu;
    lfs_off_t pos = file->pos;
    lfs_ssize_t n;

    if (lfs_file_seek_(lfs, file, 0, LFS_SEEK_SET) < 0)
        return LFS_ERR_IO;
    while ((n = lfs_file_read_(lfs, file, b, sizeof(b))) > 0)
        run = lfs_crc(run, b, (lfs_size_t)n);
    if (lfs_file_seek_(lfs, file, (lfs_soff_t)pos, LFS_SEEK_SET) < 0 || n < 0)
        return LFS_ERR_IO;
    *crc = ~run;
    return 0;
}

static void crc_prepare(lfs_t *lfs, lfs_file_t *file, crcf_t *c)
{
    uint32_t size, crc;

    if (!(c->flags & F_WR) || (file->flags & LFS_F_ERRED) ||
        !(file->flags & (LFS_F_DIRTY | LFS_F_WRITING)))
        return;
    if (c->flags & F_NOCRC) {
        c->at->size = ATTR_DEL;
        return;
    }
    size = (uint32_t)lfs_file_size_(lfs, file);
    if ((c->flags & F_OK) && c->len == size) {
        crc = ~c->run;
    } else if (crc_readback(lfs, file, &crc) == 0) {
        c->run = ~crc;
        c->len = size;
        c->flags |= F_OK;
    } else {
        c->at->size = ATTR_DEL;
        return;
    }
    c->a[0] = lfs_tole32(crc);
    c->a[1] = lfs_tole32(size);
    c->at->size = sizeof(c->a);
}

/* ---- public calls ---- */

int lfs_file_opencfg(lfs_t *lfs, lfs_file_t *file, const char *path, int flags,
                     const struct lfs_file_config *ucfg)
{
    bool wr = (flags & LFS_O_WRONLY) == LFS_O_WRONLY;
    bool nocrc = (flags & LFS_PORT_O_NOCRC) && !crc_sys(path);
    lfs_size_t n = ucfg ? ucfg->attr_count : 0;
    size_t pl = strlen(path) + 1;
    crcf_t *c;
    int err;

    flags &= ~LFS_PORT_O_NOCRC;
    if (!wr && nocrc)
        return lfs_core_file_opencfg(lfs, file, path, flags, ucfg ? ucfg : &crc_nocfg);
    c = lfs_malloc(sizeof(*c) + (n + 1) * sizeof(struct lfs_attr) + pl);
    if (!c) {
        if (wr)
            return LFS_ERR_NOMEM;
        return lfs_core_file_opencfg(lfs, file, path, flags, ucfg ? ucfg : &crc_nocfg);
    }
    memset(c, 0, sizeof(*c));
    if (ucfg)
        c->cfg = *ucfg;
    c->at = (struct lfs_attr *)(c + 1);
    if (n)
        memcpy(c->at, ucfg->attrs, n * sizeof(struct lfs_attr));
    c->cfg.attrs = c->at;
    c->at += n;
    c->cfg.attr_count = n + 1;
    c->at->type = LFS_PORT_CRC_ATTR;
    c->at->buffer = c->a;
    c->at->size = sizeof(c->a);
    c->a[0] = c->a[1] = NO_SIZE;
    c->path = (char *)(c->at + 1);
    memcpy(c->path, path, pl);

    err = LFS_LOCK(lfs->cfg);
    if (err) {
        lfs_free(c);
        return err;
    }
    crc_depth++;
    err = lfs_core_file_opencfg(lfs, file, path, wr ? flags | LFS_O_RDONLY : flags, &c->cfg);
    if (err) {
        lfs_free(c);
    } else {
        uint32_t size = file->ctz.size;
        bool have = c->a[1] != NO_SIZE && lfs_fromle32(c->a[1]) == size;

        c->file = file;
        c->flags = (wr ? F_WR : 0) | (nocrc ? F_NOCRC : 0);
        c->rrun = 0xFFFFFFFFu;
        if (size == 0) {
            c->run = 0xFFFFFFFFu;
            c->flags |= F_OK;
        } else if (have) {
            c->run = ~lfs_fromle32(c->a[0]);
            c->len = size;
            c->flags |= F_OK | F_HAVE;
        }
        /* our attribute alone does not make the file dirty: no commit
         * unless it is written */
        if (wr && !(flags & LFS_O_TRUNC) && n == 0)
            file->flags &= ~LFS_F_DIRTY;
        if (nocrc && c->a[1] == NO_SIZE)
            c->cfg.attr_count = n;
        c->next = crc_list;
        crc_list = c;
    }
    crc_depth--;
    LFS_UNLOCK(lfs->cfg);
    return err;
}

int lfs_file_open(lfs_t *lfs, lfs_file_t *file, const char *path, int flags)
{
    return lfs_file_opencfg(lfs, file, path, flags, NULL);
}

int lfs_file_sync(lfs_t *lfs, lfs_file_t *file)
{
    int err = LFS_LOCK(lfs->cfg);
    crcf_t *c;

    if (err)
        return err;
    crc_depth++;
    if ((c = crc_find(file)) != NULL)
        crc_prepare(lfs, file, c);
    err = lfs_core_file_sync(lfs, file);
    crc_depth--;
    LFS_UNLOCK(lfs->cfg);
    return err;
}

int lfs_file_close(lfs_t *lfs, lfs_file_t *file)
{
    int err = LFS_LOCK(lfs->cfg);
    crcf_t *c;

    if (err)
        return err;
    crc_depth++;
    if ((c = crc_find(file)) != NULL)
        crc_prepare(lfs, file, c);
    err = lfs_core_file_close(lfs, file);
    if (c)
        crc_drop(c);
    crc_depth--;
    LFS_UNLOCK(lfs->cfg);
    return err;
}

lfs_ssize_t lfs_file_read(lfs_t *lfs, lfs_file_t *file, void *buffer, lfs_size_t size)
{
    int err = LFS_LOCK(lfs->cfg);
    lfs_off_t pos;
    lfs_ssize_t r;
    crcf_t *c;

    if (err)
        return err;
    crc_depth++;
    pos = file->pos;
    r = lfs_core_file_read(lfs, file, buffer, size);
    c = crc_find(file);
    if (r > 0 && c && (c->flags & (F_HAVE | F_WROTE)) == F_HAVE && !(file->flags & LFS_F_DUSTY)) {
        if (pos == 0) {
            c->rrun = 0xFFFFFFFFu;
            c->rlen = 0;
        }
        if (pos == c->rlen) {
            c->rrun = lfs_crc(c->rrun, buffer, (lfs_size_t)r);
            c->rlen += (uint32_t)r;
            if (c->rlen == lfs_fromle32(c->a[1])) {
                c->rlen = NO_SIZE;
                if (~c->rrun != lfs_fromle32(c->a[0]))
                    r = crc_mismatch(lfs, file, c);
            }
        }
    }
    crc_depth--;
    LFS_UNLOCK(lfs->cfg);
    return r;
}

lfs_ssize_t lfs_file_write(lfs_t *lfs, lfs_file_t *file, const void *buffer, lfs_size_t size)
{
    int err = LFS_LOCK(lfs->cfg);
    lfs_off_t pos;
    lfs_ssize_t r;
    crcf_t *c;

    if (err)
        return err;
    crc_depth++;
    pos = file->pos;
    if ((file->flags & LFS_O_APPEND) && pos < file->ctz.size)
        pos = file->ctz.size;
    r = lfs_core_file_write(lfs, file, buffer, size);
    c = crc_find(file);
    if (c && (c->flags & F_WR) && r != 0) {
        c->flags |= F_WROTE;
        if (r > 0 && (c->flags & F_OK) && pos == c->len) {
            c->run = lfs_crc(c->run, buffer, (lfs_size_t)r);
            c->len += (uint32_t)r;
        } else {
            c->flags &= ~F_OK;
        }
    }
    crc_depth--;
    LFS_UNLOCK(lfs->cfg);
    return r;
}

int lfs_file_truncate(lfs_t *lfs, lfs_file_t *file, lfs_off_t size)
{
    int err = LFS_LOCK(lfs->cfg);
    crcf_t *c;

    if (err)
        return err;
    crc_depth++;
    err = lfs_core_file_truncate(lfs, file, size);
    c = crc_find(file);
    if (c && (c->flags & F_WR)) {
        c->flags |= F_WROTE;
        if (err == 0 && size == 0) {
            c->run = 0xFFFFFFFFu;
            c->len = 0;
            c->flags |= F_OK;
        } else if (err || size != c->len) {
            c->flags &= ~F_OK;
        }
    }
    crc_depth--;
    LFS_UNLOCK(lfs->cfg);
    return err;
}

/* ---- the background compare (flash_pair.c) ---- */

typedef struct {
    lfs_dir_t d[WALK_DEPTH];
    struct lfs_info info;
    char path[WALK_PATH];
} walk_t;

static int owner_cb(void *data, lfs_block_t b)
{
    return b == *(lfs_block_t *)data;
}

/* On copy: the file that holds block sec against its CRC (as view_check),
 * -1 when none does */
static int owner_check(const struct lfs_config *mc, int copy, lfs_block_t sec)
{
    view_t *v = view_mount(mc, copy);
    walk_t *w = lfs_malloc(sizeof(*w));
    size_t len[WALK_DEPTH];
    int depth = 0, rc = -1;

    if (!v || !w || lfs_dir_open(&v->lfs, &w->d[0], "/"))
        goto out;
    len[0] = 0;
    while (depth >= 0) {
        int r = lfs_dir_read(&v->lfs, &w->d[depth], &w->info);
        size_t nl;
        if (r <= 0) {
            lfs_dir_close(&v->lfs, &w->d[depth--]);
            continue;
        }
        nl = strlen(w->info.name);
        if (!strcmp(w->info.name, ".") || !strcmp(w->info.name, "..") ||
            len[depth] + 1 + nl + 1 > sizeof(w->path))
            continue;
        w->path[len[depth]] = '/';
        memcpy(w->path + len[depth] + 1, w->info.name, nl + 1);
        if (w->info.type == LFS_TYPE_DIR) {
            if (depth + 1 < WALK_DEPTH && lfs_dir_open(&v->lfs, &w->d[depth + 1], w->path) == 0) {
                depth++;
                len[depth] = len[depth - 1] + 1 + nl;
            }
            continue;
        }
        if (view_open(v, w->path))
            continue;
        if (!(v->f.flags & LFS_F_INLINE) &&
            lfs_ctz_traverse(&v->lfs, NULL, &v->lfs.rcache, v->f.ctz.head, v->f.ctz.size, owner_cb, &sec) == 1) {
            rc = view_check(v);
            while (depth >= 0)
                lfs_dir_close(&v->lfs, &w->d[depth--]);
            break;
        }
        view_close(v);
    }
out:
    lfs_free(w);
    if (v)
        view_unmount(v);
    return rc;
}

int storage_lfs_scrub_file(uint32_t sec)
{
    static unsigned waits;
    lfs_t *lfs = lfs_port_get_instance();
    uint32_t bs = LFS_PORT_BLOCK_SIZE;
    int ok[2], src = -1;

    /* a volume not mounted yet: wait for it a while (5 s), then give up */
    if (!lfs)
        return ++waits < 250 ? -2 : -1;
    if (!lfs_port_trylock())
        return -2;
    if (crc_depth) {
        lfs_port_unlock();
        return -2;
    }
    if (!memcmp(storage_port_map(flash_pair_base(NRC_STORAGE_USER_FS, 0) + sec * bs),
                storage_port_map(flash_pair_base(NRC_STORAGE_USER_FS, 1) + sec * bs), bs)) {
        lfs_port_unlock();
        return -3;
    }
    for (int i = 0; i < 2; i++)
        ok[i] = owner_check(lfs->cfg, i, sec);
    /* both match: the sector differs outside the file's data */
    if (ok[0] == 1)
        src = 0;
    else if (ok[1] == 1)
        src = 1;
    if (src >= 0 && flash_pair_repair(NRC_STORAGE_USER_FS, sec, src))
        src = -1;
    if (src == 1)
        lfs_cache_drop(lfs, &lfs->rcache);
    if (ok[0] == 0 || ok[1] == 0)
        flash_pair_crc_error(NRC_STORAGE_USER_FS);
    lfs_port_unlock();
    return src;
}

/*
 * An older firmware that rewrote a file kept its attribute: with the same
 * size the CRC no longer holds and every read would fail. After such writes
 * (storage_lfs_older_writes()) an attribute that does not hold is dropped:
 * the file is read unchecked until it is written again.
 */
/* the first file of copy A whose CRC does not hold, in w->path */
static bool stale_find(lfs_t *lfs, walk_t *w)
{
    view_t *v = view_mount(lfs->cfg, 0);
    size_t len[WALK_DEPTH];
    int depth = 0;
    bool found = false;

    if (!v)
        return false;
    if (lfs_dir_open(&v->lfs, &w->d[0], "/"))
        depth = -1;
    len[0] = 0;
    while (depth >= 0) {
        int r = lfs_dir_read(&v->lfs, &w->d[depth], &w->info);
        size_t nl;
        if (r <= 0 || found) {
            lfs_dir_close(&v->lfs, &w->d[depth--]);
            continue;
        }
        nl = strlen(w->info.name);
        if (!strcmp(w->info.name, ".") || !strcmp(w->info.name, "..") ||
            len[depth] + 1 + nl + 1 > sizeof(w->path))
            continue;
        w->path[len[depth]] = '/';
        memcpy(w->path + len[depth] + 1, w->info.name, nl + 1);
        if (w->info.type == LFS_TYPE_DIR) {
            if (depth + 1 < WALK_DEPTH && lfs_dir_open(&v->lfs, &w->d[depth + 1], w->path) == 0) {
                depth++;
                len[depth] = len[depth - 1] + 1 + nl;
            }
            continue;
        }
        if (view_open(v, w->path))
            continue;
        found = view_check(v) == 0;
        view_close(v);
    }
    view_unmount(v);
    return found;
}

/* the view is dropped before each write: it caches copy A */
void lfs_port_crc_rebase(lfs_t *lfs)
{
    walk_t *w = lfs_malloc(sizeof(*w));
    int n = 0;

    while (w && stale_find(lfs, w) && lfs_removeattr(lfs, w->path, LFS_PORT_CRC_ATTR) == 0)
        n++;
    lfs_free(w);
    if (n)
        storage_port_log(1, "LittleFS: %d file(s) rewritten by an older firmware: read unchecked until written\n", n);
}
