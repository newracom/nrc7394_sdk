/*
 * LittleFS on the mirrored USER_FS region (storage_lfs.h)
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 */
#include "storage_lfs.h"
#include "lfs_util.h"
#include "flash_pair.h"
#include "storage_port.h"
#include "lfs_config.h"
#include <string.h>

#define SEC         STORAGE_SECTOR

/* ---- root check ---- */

static bool s_older;                /* A written without B: an older firmware */

/* end of what is programmed: read only where a commit does not hold */
static uint32_t prog_end(const uint8_t *b, uint32_t bs)
{
    while (bs > 0 && b[bs - 1] == 0xFF)
        bs--;
    return bs;
}

/* A metadata block in memory, walked as lfs_dir_fetchmatch does:
 * 0 every commit valid up to the end of its log, 1 a commit whose CRC does
 * not hold (a bit error), 2 no valid commit. end: after the last commit.
 * Only the log is read: the flash map is slow. */
static int blk_state(const uint8_t *b, uint32_t bs, uint32_t prog, uint32_t *end)
{
    uint32_t off = 4, ptag = 0xffffffff, crc, tag, dsize;
    bool any = false, at_commit = false;

    *end = 0;
    crc = lfs_crc(0xffffffff, b, 4);
    while (off + 4 <= bs) {
        tag = ((uint32_t)b[off] << 24 | (uint32_t)b[off + 1] << 16 | (uint32_t)b[off + 2] << 8 | b[off + 3]) ^ ptag;
        dsize = ((tag & 0x3ff) == 0x3ff) ? 0 : (tag & 0x3ff);
        if ((tag & 0x80000000) || off + 4 + dsize > bs)
            break;
        crc = lfs_crc(crc, b + off, 4);
        ptag = tag;
        at_commit = false;
        if (((tag >> 20) & 0x780) == 0x500) {
            if (dsize < 4)
                break;
            uint32_t c = b[off + 4] | (uint32_t)b[off + 5] << 8 | (uint32_t)b[off + 6] << 16 |
                         (uint32_t)b[off + 7] << 24;
            if (c != crc)
                return any || off + prog < prog_end(b, bs) ? 1 : 2;
            ptag ^= (tag & 0x00100000) << 11;
            crc = 0xffffffff;
            off += 4 + dsize;
            at_commit = true;
            any = true;
            *end = off;
            continue;
        }
        crc = lfs_crc(crc, b + off + 4, dsize);
        off += 4 + dsize;
    }
    if (!any)
        return 2;
    return !at_commit && off + prog < prog_end(b, bs) ? 1 : 0;
}

/* nothing programmed after the last commit */
static bool tail_clean(const uint8_t *b, uint32_t bs, uint32_t end)
{
    while (end < bs && b[end] == 0xFF)
        end++;
    return end == bs;
}

/* Which root block (0 copy A, 1 copy B) is shown right where they differ,
 * -1 if neither is: valid over damaged, else the newer revision or longer
 * log of the same geometry, else the one with nothing after its log */
static int root_pick(const uint8_t *a, const uint8_t *b, uint32_t bs, uint32_t prog)
{
    uint32_t ea, eb, ra, rb;
    int sa = blk_state(a, bs, prog, &ea), sb = blk_state(b, bs, prog, &eb);

    if (sa == 0 && sb != 0)
        return 0;
    if (sb == 0 && sa != 0)
        return 1;
    if (sa != 0 || memcmp(a + 0x1c, b + 0x1c, 4))   /* 0x1c: block_count */
        return -1;
    ra = a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16 | (uint32_t)a[3] << 24;
    rb = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    if (ra != rb)
        return (int32_t)(rb - ra) > 0 ? 1 : 0;
    if (ea != eb)
        return eb > ea ? 1 : 0;
    if (tail_clean(a, bs, ea) != tail_clean(b, bs, eb))
        return tail_clean(b, bs, eb) ? 1 : 0;
    return -1;
}

/* B behind A: a block where they differ holds a valid metadata block on A
 * that B does not hold as valid and as new (same revision, log as long or
 * longer). Copies differ at boot only where B missed writes (an older
 * firmware wrote A only) or one copy is damaged; a damaged A block is never
 * valid metadata. */
static bool b_behind(uint32_t pa, uint32_t pb, const struct lfs_config *cfg)
{
    uint32_t bs = cfg->block_size;

    for (uint32_t blk = 0; blk < cfg->block_count; blk++) {
        const uint8_t *a = storage_port_map(pa + blk * bs), *b = storage_port_map(pb + blk * bs);
        uint32_t ea, eb, ra, rb;

        if (blk_state(a, bs, cfg->prog_size, &ea) != 0)
            continue;
        if (blk_state(b, bs, cfg->prog_size, &eb) != 0)
            return true;
        ra = a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16 | (uint32_t)a[3] << 24;
        rb = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
        if ((int32_t)(ra - rb) > 0 || (ra == rb && ea > eb))
            return true;
    }
    return false;
}

/* flash_pair's background compare: only the root pair can be verified */
int storage_lfs_verify(uint32_t sec, const uint8_t *a, const uint8_t *b)
{
    return sec < 2 ? root_pick(a, b, SEC, LFS_PORT_PROG_SIZE) : -1;
}

void storage_lfs_root_check(const struct lfs_config *cfg)
{
    uint32_t pa, pb, bs = cfg->block_size;
    bool restored = false, failed = false, held, other;
    nrc_storage_state_t pend;

    s_older = false;
    /* a deep-sleep wake: nothing has written either copy since */
    if (!storage_port_scrub_allowed())
        return;
    if (!flash_pair_whole(NRC_STORAGE_USER_FS)) {
        /* B not built yet: A may hold an older firmware's writes (a region
         * without a backup has no B to tell) */
        s_older = flash_pair_mirrored(NRC_STORAGE_USER_FS);
        return;
    }
    pa = flash_pair_base(NRC_STORAGE_USER_FS, 0);
    pb = flash_pair_base(NRC_STORAGE_USER_FS, 1);
    if (flash_pair_fs_magic(pa) && !flash_pair_fs_magic(pb)) {
        storage_port_log(1, "LittleFS: backup copy has no volume: rebuilding it\n");
        flash_pair_stale(NRC_STORAGE_USER_FS);
        return;
    }
    if (!flash_pair_fs_magic(pa) && flash_pair_fs_magic(pb)) {
        storage_port_log(1, "LittleFS: volume lost on one copy: served from the other\n");
        flash_pair_try_other(NRC_STORAGE_USER_FS);
        flash_pair_keep(NRC_STORAGE_USER_FS);
        flash_pair_event(NRC_STORAGE_USER_FS, NRC_STORAGE_RESTORED_FROM_BACKUP);
        return;
    }
    /* B is a backup: when it is behind it is rebuilt whole from A, never
     * read from (the sector open at a power cut was resynced before) */
    if (b_behind(pa, pb, cfg)) {
        s_older = true;
        storage_port_log(1, "LittleFS: backup copy older than the volume: rebuilding it\n");
        flash_pair_stale(NRC_STORAGE_USER_FS);
        return;
    }
    /* a restore is recorded before its writes (a power cut before the event
     * still reports it) and closed after them, at this boot or the next;
     * another pending intent (a format) keeps the record */
    held = flash_pair_intent_pending(NRC_STORAGE_USER_FS, &pend);
    other = held && pend != NRC_STORAGE_RESTORED_FROM_BACKUP;
    for (uint32_t blk = 0; blk < 2; blk++) {
        const uint8_t *a = storage_port_map(pa + blk * bs), *b = storage_port_map(pb + blk * bs);
        int src;

        if (!memcmp(a, b, bs) || (src = root_pick(a, b, bs, cfg->prog_size)) < 0)
            continue;
        if (src == 1 && !other && !held) {
            flash_pair_intent(NRC_STORAGE_USER_FS, NRC_STORAGE_RESTORED_FROM_BACKUP);
            held = true;
        }
        if (flash_pair_repair(NRC_STORAGE_USER_FS, blk, src) != 0)
            failed = true;
        else if (src == 1)
            restored = true;
    }
    if (restored)
        storage_port_log(1, "LittleFS: root metadata damaged on one copy: restored from the other\n");
    if (!other && !failed && held)
        flash_pair_event(NRC_STORAGE_USER_FS, NRC_STORAGE_RESTORED_FROM_BACKUP);
}

bool storage_lfs_older_writes(void)
{
    bool o = s_older;

    s_older = false;
    return o;
}
