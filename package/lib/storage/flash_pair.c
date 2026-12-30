/*
 * flash_pair (flash_pair.h)
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 *
 * State sector: header (32 B) then 8 B record slots.
 *   header  magic | seq | kind | ver | flags | rsv | fs_blocks u16 | rsv | crc32
 *           kind 1 layout; kind 2 (reserved) is valid but never current,
 *           its seq still counts
 *           flags: bit r = r served from B, bit 4+r = r's secondary stale
 *           (regions 0..2; a region without a backup is written stale);
 *           fs_blocks = the writer's USER_FS size in blocks:
 *           another size voids the USER_FS bits
 *   OPEN    A5 | open[3] | 00 00 | crc16
 *   STATUS  B1 | open[3] | region | state | intent | n1 ; B2 | n2 n3 n4 n5 | mm | crc16
 *           (n1..n5: event counts of states 1..5, mm: unverified mismatches;
 *           crc over the 14 bytes)
 *   CRCERR  B3 | region | count | 00 00 00 | crc16 (file CRC mismatches)
 *   EXT     E0..EF | nslots | key | payload | crc16 (last 2 bytes, over the
 *           rest); stepped over by nslots, known or not
 * Records are read forward; a slot that starts no valid record is skipped.
 * The newest header (seq) wins. A sector switch writes the carried records
 * (newest STATUS and nonzero CRCERR per region, OPEN, and verbatim the
 * newest EXT per type and key) first and the header last.
 */
#include "flash_pair.h"
#include "storage_port.h"
#include <string.h>

#define SEC         STORAGE_SECTOR
#define REC         8u
#define SLOTS       (SEC / REC)
#define HDR_SLOTS   4u
#define MAGIC       0x5453524Eu
#define KIND_LAYOUT 1u
#define KIND_RSV    2u
#define VER         1u
#define EXT_CARRY   64u         /* extension records carried at a switch */
#define NONE        0xFFu
#define PIECE       32u
#define SCRUB_PIECE 1024u
#define NOT_STARTED 0xFFFFu
#define NREG        NRC_STORAGE_REGION_MAX
#define T_OPEN      0xA5u
#define T_ST1       0xB1u
#define T_ST2       0xB2u
#define T_CE        0xB3u
#define MM          13          /* STATUS: mismatch count byte */
#define SWAP(r)     (1u << (r))
#define STALE(r)    (0x10u << (r))
#define STALE_ALL   0x70u
#define STORAGE_PAIR_MASK (nrc_storage_backup_regions & 0x3u)
#define PAIR_FLAGS  (STORAGE_PAIR_MASK * 0x11u)
#define UNPAIRED_STALE ((uint8_t)((~STORAGE_PAIR_MASK & 0x3u) << 4))
#define B_SCRUBBED  0x80u
#define PAIRED(r)   ((STORAGE_PAIR_MASK >> (r)) & 1u)

static struct {
    uint8_t mode, flags, cur, boot;
    uint8_t open[NREG];         /* logged open: may differ after a power cut */
    uint8_t busy[NREG];         /* an erase/program under way */
    uint8_t rb;
    uint16_t pos, rbo, sc, fc;
    uint8_t so;                 /* scrub: piece of sector sc */
    uint8_t ce[NREG];           /* CRC errors without a log */
    uint8_t unav;               /* bit r: r disabled at this boot */
    uint8_t prep;               /* nrc_storage_prepare_tails() asked */
} s;

volatile uint8_t flash_pair_direct;

/* zlib crc32(seed, p, n): chains across calls */
static uint32_t crc32_from(uint32_t seed, const uint8_t *p, uint32_t n)
{
    uint32_t c = ~seed;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    return crc32_from(0, p, n);
}

static uint16_t crc16(const uint8_t *p, uint32_t n)
{
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++)
            c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static const uint8_t *map(uint32_t a)
{
    return storage_port_map(a);
}


static bool erased(const uint8_t *p, uint32_t n)
{
    while (n--)
        if (*p++ != 0xFF)
            return false;
    return true;
}

static void reg(const storage_layout_t *l, unsigned r, uint32_t *a, uint32_t *b, uint32_t *n)
{
    if (r == NRC_STORAGE_USER_FS) {
        *a = l->user_fs_a;
        *b = l->user_fs_b;
        *n = l->user_fs_size;
    } else if (r == NRC_STORAGE_USER_NVS) {
        *a = l->user_nvs_a;
        *b = l->user_nvs_b;
        *n = STORAGE_NVS_SIZE;
    } else {
        *a = *b = 0;                /* no SYS_NVS region on this layout */
        *n = 0;
    }
}

static uint32_t copy_of(const storage_layout_t *l, unsigned r, int copy)
{
    uint32_t a, b, n;
    reg(l, r, &a, &b, &n);
    return ((s.flags & SWAP(r)) != 0) != (copy != 0) ? b : a;
}

static uint32_t saddr(const storage_layout_t *l, unsigned i)
{
    return i ? l->state2 : l->state1;
}

/* Program, skipping runs of 0xFF of at least GAP bytes (NOR programming
 * only clears bits; a shorter run costs less than another command) */
#define GAP         32u
static int prog(uint32_t addr, const uint8_t *p, uint32_t n)
{
    uint32_t i = 0, j, k;

    while (i < n) {
        if (p[i] == 0xFF) {
            i++;
            continue;
        }
        for (j = i + 1, k = i + 1; j < n && j - i < 256; j++) {
            if (p[j] != 0xFF)
                k = j + 1;
            else if (j + 1 - k >= GAP)
                break;
        }
        if (storage_port_write(addr + i, p + i, k - i))
            return -1;
        i = j;
    }
    return 0;
}

/* a valid header (kind 1 or 2) */
static bool hdr(const storage_layout_t *l, unsigned i, uint32_t *seq, uint8_t *kind, uint8_t *flags)
{
    const uint8_t *h = map(saddr(l, i));

    if (le32(h) != MAGIC || h[9] != VER || crc32(h, 28) != le32(h + 28))
        return false;
    if (h[8] != KIND_LAYOUT && h[8] != KIND_RSV)
        return false;
    *seq = le32(h + 4);
    *kind = h[8];
    *flags = h[10];
    return true;
}

static uint16_t find_end(uint32_t base)
{
    const uint8_t *b = map(base);
    unsigned lo = HDR_SLOTS, hi = SLOTS;

    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (erased(b + mid * REC, REC))
            hi = mid;
        else
            lo = mid + 1;
    }
    return (uint16_t)lo;
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static bool st_ok(const uint8_t *p)
{
    return p[0] == T_ST1 && p[8] == T_ST2 && crc16(p, 14) == le16(p + 14);
}

/* slots of the valid record at p (left: slots to the log end), 0 if none */
static unsigned rec_len(const uint8_t *p, unsigned left)
{
    unsigned n;

    switch (p[0]) {
    case T_OPEN:
    case T_CE:
        return crc16(p, 6) == le16(p + 6) ? 1u : 0u;
    case T_ST1:
        return left >= 2 && st_ok(p) ? 2u : 0u;
    default:
        if (p[0] < FP_EXT_FIRST || p[0] > FP_EXT_LAST)
            return 0;
        n = p[1];
        if (n < 1 || n > FP_EXT_MAX_SLOTS || n > left)
            return 0;
        return crc16(p, n * REC - 2) == le16(p + n * REC - 2) ? n : 0u;
    }
}

/* the next valid record from slot *i on: its slots, 0 at the log end */
static unsigned next_rec(const uint8_t *b, unsigned pos, unsigned *i)
{
    for (; *i < pos; (*i)++) {
        unsigned n = rec_len(b + *i * REC, pos - *i);
        if (n)
            return n;
    }
    return 0;
}

static void last_open(uint32_t base, unsigned pos, uint8_t *open)
{
    const uint8_t *b = map(base);

    memset(open, NONE, NREG);
    for (unsigned i = HDR_SLOTS, n; (n = next_rec(b, pos, &i)) != 0; i += n) {
        const uint8_t *p = b + i * REC;
        if (p[0] == T_OPEN || p[0] == T_ST1)
            memcpy(open, p + 1, NREG);
    }
}

static bool st_find(uint32_t base, unsigned pos, unsigned r, uint8_t *rec)
{
    const uint8_t *b = map(base);
    bool found = false;

    for (unsigned i = HDR_SLOTS, n; (n = next_rec(b, pos, &i)) != 0; i += n) {
        const uint8_t *p = b + i * REC;
        if (p[0] == T_ST1 && p[4] == r) {
            memcpy(rec, p, 16);
            found = true;
        }
    }
    return found;
}

/* the newest CRCERR count of r, 0 if none */
static uint8_t ce_find(uint32_t base, unsigned pos, unsigned r)
{
    const uint8_t *b = map(base);
    uint8_t c = 0;

    for (unsigned i = HDR_SLOTS, n; (n = next_rec(b, pos, &i)) != 0; i += n) {
        const uint8_t *p = b + i * REC;
        if (p[0] == T_CE && p[1] == r)
            c = p[2];
    }
    return c;
}

/* slot of the newest extension record of each (type, key), ordered by
 * type and key; the count, and how many did not fit */
static unsigned ext_find(uint32_t base, unsigned pos, uint16_t *at, unsigned *over)
{
    const uint8_t *b = map(base);
    unsigned ne = 0;

    *over = 0;
    for (unsigned i = HDR_SLOTS, n; (n = next_rec(b, pos, &i)) != 0; i += n) {
        const uint8_t *p = b + i * REC;
        unsigned j, id = (unsigned)p[0] << 8 | p[2];
        if (p[0] < FP_EXT_FIRST)
            continue;
        for (j = 0; j < ne && ((unsigned)b[at[j] * REC] << 8 | b[at[j] * REC + 2]) < id; j++)
            ;
        if (j < ne && ((unsigned)b[at[j] * REC] << 8 | b[at[j] * REC + 2]) == id) {
            at[j] = (uint16_t)i;
            continue;
        }
        if (ne == EXT_CARRY) {
            (*over)++;
            continue;
        }
        memmove(at + j + 1, at + j, (ne - j) * sizeof(at[0]));
        at[j] = (uint16_t)i;
        ne++;
    }
    return ne;
}

static void ce_rec(uint8_t *o, unsigned r, uint8_t n)
{
    memset(o, 0, REC);
    o[0] = T_CE;
    o[1] = (uint8_t)r;
    o[2] = n;
    uint16_t c = crc16(o, 6);
    o[6] = (uint8_t)c;
    o[7] = (uint8_t)(c >> 8);
}

static bool logged(void)
{
    return s.mode == FP_MODE_ACTIVE;
}

/* A new log sector: the carried records, then the header */
static int relog(const storage_layout_t *l, unsigned nxt, uint8_t kind, uint8_t flags, bool carry)
{
    uint32_t seq = 0, q, base = saddr(l, nxt);
    uint8_t k, f, h[32], rec[16];
    unsigned p = HDR_SLOTS;
    int rc;

    for (unsigned i = 0; i < 2; i++)
        if (hdr(l, i, &q, &k, &f) && (int32_t)(q - seq) > 0)
            seq = q;
    seq++;
    rc = storage_port_erase(base, SEC);
    if (carry && logged() && nxt != s.cur) {
        uint32_t cb = saddr(l, s.cur);
        for (unsigned r = 0; r < NREG && rc == 0; r++)
            if (st_find(cb, s.pos, r, rec)) {
                memcpy(rec + 1, s.open, NREG);
                rec[14] = (uint8_t)crc16(rec, 14);
                rec[15] = (uint8_t)(crc16(rec, 14) >> 8);
                rc = prog(base + p * REC, rec, 16);
                p += 2;
            }
        for (unsigned r = 0; r < NREG && rc == 0; r++) {
            uint8_t n = ce_find(cb, s.pos, r);
            if (n) {
                ce_rec(rec, r, n);
                rc = prog(base + p * REC, rec, REC);
                p++;
            }
        }
    }
    if (rc == 0 && memcmp(s.open, "\xff\xff\xff", NREG)) {
        uint8_t o[REC];
        o[0] = T_OPEN;
        memcpy(o + 1, s.open, NREG);
        o[4] = o[5] = 0;
        o[6] = (uint8_t)crc16(o, 6);
        o[7] = (uint8_t)(crc16(o, 6) >> 8);
        rc = prog(base + p * REC, o, REC);
        p++;
    }
    if (rc == 0 && carry && logged() && nxt != s.cur) {
        uint32_t cb = saddr(l, s.cur);
        uint16_t at[EXT_CARRY];
        uint8_t x[FP_EXT_MAX_SLOTS * REC];
        unsigned over, ne = ext_find(cb, s.pos, at, &over);
        for (unsigned j = 0; j < ne && rc == 0; j++) {
            unsigned n = map(cb + at[j] * REC)[1];
            if (p + n > SLOTS) {
                over += ne - j;
                break;
            }
            memcpy(x, map(cb + at[j] * REC), n * REC);
            rc = prog(base + p * REC, x, n * REC);
            p += n;
        }
        if (over)
            storage_port_log(1, "storage: %u extension records not carried\n", over);
    }
    memset(h, 0xFF, sizeof(h));
    put32(h, MAGIC);
    put32(h + 4, seq);
    h[8] = kind;
    h[9] = VER;
    h[10] = (uint8_t)(flags | UNPAIRED_STALE);
    h[12] = (uint8_t)(l->user_fs_size / SEC);
    h[13] = (uint8_t)((l->user_fs_size / SEC) >> 8);
    put32(h + 28, crc32(h, 28));
    if (rc == 0)
        rc = prog(base, h, sizeof(h));
    s.cur = (uint8_t)nxt;
    s.pos = (uint16_t)p;
    s.flags = flags;
    return rc;
}

static int persist(const storage_layout_t *l)
{
    return relog(l, s.cur ^ 1u, KIND_LAYOUT, s.flags, true);
}

static int put(const storage_layout_t *l, const uint8_t *rec, unsigned n)
{
    if (s.pos + n > SLOTS) {
        if (s.mode != FP_MODE_ACTIVE)
            return -1;
        int rc = persist(l);
        if (rc)
            return rc;
    }
    uint32_t at = saddr(l, s.cur) + s.pos * REC;
    s.pos = (uint16_t)(s.pos + n);     /* a failed slot is not reused */
    return prog(at, rec, n * REC);
}

static int put_open(const storage_layout_t *l)
{
    uint8_t o[REC];
    o[0] = T_OPEN;
    memcpy(o + 1, s.open, NREG);
    o[4] = o[5] = 0;
    uint16_t c = crc16(o, 6);
    o[6] = (uint8_t)c;
    o[7] = (uint8_t)(c >> 8);
    return put(l, o, 1);
}

static int first_stale(void)
{
    for (unsigned r = 0; r < NREG; r++)
        if (s.flags & STALE(r))
            return (int)r;
    return -1;
}

/* r's secondary receives writes to sec */
static bool mirrors(unsigned r, unsigned sec)
{
    if (!(s.flags & STALE(r)))
        return true;
    return first_stale() == (int)r && sec < s.rb;
}

static void stale_lk(const storage_layout_t *l, unsigned r, bool persist_now)
{
    int f = first_stale();
    if (s.flags & STALE(r))
        return;
    s.flags |= STALE(r);
    if (f < 0 || (int)r < f) {
        s.rb = 0;
        s.rbo = NOT_STARTED;
    }
    if (persist_now)
        (void)persist(l);
}

bool flash_pair_fs_magic(uint32_t addr)
{
    return memcmp(map(addr + 8), "littlefs", 8) == 0 || memcmp(map(addr + SEC + 8), "littlefs", 8) == 0;
}

/* One sector of r from copy src onto the other, under the caller's lock */
static int sync_lk(const storage_layout_t *l, unsigned r, unsigned sec, int src)
{
    uint32_t from = copy_of(l, r, src) + sec * SEC, to = copy_of(l, r, !src) + sec * SEC;
    uint8_t b[PIECE];
    int rc;

    if (memcmp(map(from), map(to), SEC) == 0)
        return 0;
    rc = storage_port_erase(to, SEC);
    for (uint32_t o = 0; o < SEC && rc == 0; o += PIECE) {
        memcpy(b, map(from + o), PIECE);
        rc = prog(to + o, b, PIECE);
    }
    return rc ? -1 : 1;
}

/* The copy (0/1) whose sector is shown right where they differ, -1 if
 * neither can be (storage_lfs.c: LittleFS root metadata) */
__attribute__((weak)) int storage_lfs_verify(uint32_t sec, const uint8_t *a, const uint8_t *b)
{
    (void)sec; (void)a; (void)b;
    return -1;
}

__attribute__((weak)) int storage_lfs_scrub_file(uint32_t sec)
{
    (void)sec;
    return -1;
}

/* an nvs_flash page header never written (the page is free) */
static bool nvs_free(const uint8_t *p)
{
    for (unsigned i = 0; i < 32; i++)
        if (p[i] != 0xFF)
            return false;
    return true;
}

/* one page: a free page is not damaged */
static int nvs_bad(uint32_t a)
{
    return nvs_free(map(a)) ? 0 : storage_port_nvs_bad_pages(a, SEC);
}

/* no page of a copy in use: that copy is lost (the other one wins) */
static bool nvs_all_free(const storage_layout_t *l, unsigned c)
{
    for (unsigned sec = 0; sec < STORAGE_NVS_SIZE / SEC; sec++)
        if (!nvs_free(map(copy_of(l, NRC_STORAGE_USER_NVS, c) + sec * SEC)))
            return false;
    return true;
}

static int verify(const storage_layout_t *l, unsigned r, unsigned sec)
{
    uint32_t a = copy_of(l, r, 0) + sec * SEC, b = copy_of(l, r, 1) + sec * SEC;

    if (r == NRC_STORAGE_USER_FS)
        return storage_lfs_verify(sec, map(a), map(b));
    if (r == NRC_STORAGE_USER_NVS) {
        int pa = nvs_bad(a), pb = nvs_bad(b);
        if (pa != pb)
            return pa < pb ? 0 : 1;
    }
    return -1;
}

/* Written items of an nvs_flash page whose CRC does not hold. Entry (32 B,
 * 126 from offset 64, 2 state bits each at offset 32, 2 = written): crc32 at
 * 4 over 0..3 and 8..31, or the legacy one over the data 24..31; SZ, BLOB
 * and BLOB_DATA also by their data CRC. */
#define NVS_ENTRIES 126u
static unsigned nvs_bad_items(const uint8_t *p)
{
    unsigned bad = 0;

    for (unsigned i = 0; i < NVS_ENTRIES;) {
        const uint8_t *e = p + 64 + i * 32;
        unsigned span = e[2];
        uint32_t c = le32(e + 4);

        if (((p[32 + i / 4] >> (i % 4 * 2)) & 3u) != 2u) {
            i++;
            continue;
        }
        if ((c != crc32_from(crc32_from(0xFFFFFFFFu, e, 4), e + 8, 24) && c != crc32_from(0, e + 24, 8)) ||
            span < 1 || i + span > NVS_ENTRIES) {
            bad++;
            i++;
            continue;
        }
        if ((e[1] == 0x21 || e[1] == 0x41 || e[1] == 0x42) && span > 1) {
            uint32_t n = le16(e + 24), d = le32(e + 28);
            if (n > (span - 1) * 32 || (d != crc32_from(0, e + 32, n) && d != crc32_from(0xFFFFFFFFu, e + 32, n)))
                bad++;
        }
        i += span;
    }
    return bad;
}

/* USER_NVS sector verify() cannot tell (both headers valid or both
 * damaged): B (1) when only A holds items whose CRC does not hold, else A
 * (0), the copy nvs_flash reads */
static int nvs_pick(const storage_layout_t *l, unsigned sec)
{
    uint32_t a = copy_of(l, NRC_STORAGE_USER_NVS, 0) + sec * SEC, b = copy_of(l, NRC_STORAGE_USER_NVS, 1) + sec * SEC;

    if (nvs_free(map(a)) || nvs_free(map(b)) || nvs_bad(a))
        return 0;
    return nvs_bad_items(map(a)) && !nvs_bad_items(map(b)) ? 1 : 0;
}

static int establish_lk(const storage_layout_t *l, uint8_t stale)
{
    uint8_t f = 0;

    for (unsigned r = 0; r < NREG; r++)
        if (PAIRED(r) && (stale & (1u << r)))
            f |= STALE(r);
    memset(s.open, NONE, NREG);
    memset(s.busy, NONE, NREG);
    s.rb = 0;
    s.rbo = NOT_STARTED;
    int rc = relog(l, 0, KIND_LAYOUT, f, true);
    if (rc == 0)
        s.mode = FP_MODE_ACTIVE;
    return rc;
}

/* B behind A: a page where they differ is a valid nvs_flash page on A that
 * B holds as invalid, free on one copy only, another page (sequence number:
 * an older firmware may number a new page below B's), or the same page
 * further on (page state and entry bitmap only clear bits as it fills).
 * Copies differ at boot only where B missed writes (an older firmware wrote
 * A only) or one copy is damaged. */
static bool nvs_behind(const storage_layout_t *l)
{
    unsigned r = NRC_STORAGE_USER_NVS;

    for (unsigned sec = 0; sec < STORAGE_NVS_SIZE / SEC; sec++) {
        uint32_t a = copy_of(l, r, 0) + sec * SEC, b = copy_of(l, r, 1) + sec * SEC;
        const uint8_t *pa = map(a), *pb = map(b);
        uint32_t sa, sb, qa, qb;

        if (nvs_all_free(l, 0))
            return false;
        if (!memcmp(pa, pb, 64) || nvs_bad(a) != 0)
            continue;
        if (nvs_bad(b) != 0 || nvs_free(pa) || nvs_free(pb))
            return true;
        sa = le32(pa);
        sb = le32(pb);
        qa = le32(pa + 4);
        qb = le32(pb + 4);
        if (qa != qb)
            return true;
        if (sa != sb) {
            if ((sa & ~sb) == 0)
                return true;
            continue;
        }
        bool sub = true;
        for (unsigned i = 32; i < 64 && sub; i++)
            sub = (pa[i] & ~pb[i]) == 0;
        if (sub && memcmp(pa + 32, pb + 32, 32))
            return true;
    }
    return false;
}

/* Before nvs_flash reads it: B behind A is rebuilt whole from A (B is a
 * backup, never read from); A with no page in use is lost and taken whole
 * from B; else a page whose header is damaged on one copy only is taken
 * from the other, a page whose items fail their CRC on A only is taken
 * from B, and any other difference rebuilds B whole from A */
static void nvs_check(const storage_layout_t *l)
{
    unsigned r = NRC_STORAGE_USER_NVS;
    int n = 0;
    bool rebuild = false;

    if (!PAIRED(r) || (s.flags & STALE(r)))
        return;
    if (nvs_behind(l)) {
        storage_port_log(1, "storage: NVS backup copy older than the data: rebuilding it\n");
        storage_port_lock();
        stale_lk(l, r, true);
        storage_port_unlock();
        return;
    }
    bool lost = nvs_all_free(l, 0) && !nvs_all_free(l, 1);
    for (unsigned sec = 0; sec < STORAGE_NVS_SIZE / SEC; sec++) {
        if (memcmp(map(copy_of(l, r, 0) + sec * SEC), map(copy_of(l, r, 1) + sec * SEC), SEC) == 0)
            continue;
        int src = lost ? 1 : verify(l, r, sec);
        if (src < 0 && (src = nvs_pick(l, sec)) == 0) {
            rebuild = true;
            continue;
        }
        storage_port_lock();
        (void)sync_lk(l, r, sec, src);
        storage_port_unlock();
        n += src == 1;
    }
    if (rebuild) {
        storage_port_log(1, "storage: NVS backup copy differs from the data: rebuilding it\n");
        storage_port_lock();
        stale_lk(l, r, true);
        storage_port_unlock();
    }
    if (!n)
        return;
    storage_port_log(1, "storage: NVS damaged (%d pages): restored from the other copy\n", n);
    flash_pair_event(NRC_STORAGE_USER_NVS, NRC_STORAGE_RESTORED_FROM_BACKUP);
}

static int copy_piece(uint32_t src, uint32_t dst);

static void scan(const storage_layout_t *l)
{
    uint32_t q[2];
    uint8_t k[2], f[2];
    bool v[2];
    int best = -1;

    /* the newest layout header wins (kind 2 is never current) */
    for (unsigned i = 0; i < 2; i++) {
        v[i] = hdr(l, i, &q[i], &k[i], &f[i]) && k[i] == KIND_LAYOUT;
        if (v[i] && (best < 0 || (int32_t)(q[i] - q[best]) > 0))
            best = (int)i;
    }
    flash_pair_direct = 0;
    memset(s.open, NONE, NREG);
    memset(s.busy, NONE, NREG);
    s.rb = 0;
    s.rbo = NOT_STARTED;
    if (best < 0) {
        s.mode = FP_MODE_NOLAYOUT;
        s.flags = 0;
        return;
    }
    s.mode = FP_MODE_ACTIVE;
    s.cur = (uint8_t)best;
    s.flags = f[best] & PAIR_FLAGS;
    s.pos = find_end(saddr(l, s.cur));
    /* written for another USER_FS size: its B is not taken, it is rebuilt */
    const uint8_t *h = map(saddr(l, s.cur));
    bool geo = PAIRED(NRC_STORAGE_USER_FS) && le16(h + 12) != l->user_fs_size / SEC;
    if (geo) {
        s.flags &= (uint8_t)~SWAP(NRC_STORAGE_USER_FS);
        s.flags |= STALE(NRC_STORAGE_USER_FS);
    }
    /* a sector open at a power cut is resynced from its primary (the log
     * says which sector; nothing else of the copies is touched) */
    uint8_t open[NREG];
    bool any = false;
    last_open(saddr(l, s.cur), s.pos, open);
    for (unsigned r = 0; r < NREG; r++) {
        if (open[r] == NONE || !PAIRED(r) || (s.flags & STALE(r)))
            continue;
        any |= sync_lk(l, r, open[r], 0) > 0;
    }
    /* a region without a backup that an earlier firmware served from B:
     * B is copied onto A once (until the header is rewritten B is kept) */
    bool norm = false;
    for (unsigned r = 0; r < NREG; r++) {
        uint32_t a, b, n;
        if (PAIRED(r) || !(f[best] & SWAP(r)))
            continue;
        reg(l, r, &a, &b, &n);
        for (uint32_t o = 0; o < n; o += SEC) {
            if (!memcmp(map(a + o), map(b + o), SEC) || storage_port_erase(a + o, SEC))
                continue;
            for (uint32_t p = 0; p < SEC; p += PIECE)
                if (!erased(map(b + o + p), PIECE))
                    (void)copy_piece(b + o + p, a + o + p);
        }
        storage_port_log(1, "storage: region %u has no backup now: taken from its B copy\n", r);
        norm = true;
    }
    /* a header written for another backup set: rewritten once */
    if (geo || norm || (h[10] & UNPAIRED_STALE) != UNPAIRED_STALE)
        (void)persist(l);
    else if (any)
        (void)put_open(l);
}

/* ---- data of others in the slot tails ---- */

static uint32_t umax(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

/* the first byte in [a, e) that is not erased, 0 if none (a word aligned) */
static uint32_t data_at(uint32_t a, uint32_t e)
{
    const uint8_t *b = map(a);
    uint32_t w;

    for (uint32_t i = 0; a + i < e; i += 4) {
        memcpy(&w, b + i, 4);
        if (w != 0xFFFFFFFFu) {
            while (b[i] == 0xFF)
                i++;
            return a + i;
        }
    }
    return 0;
}

/* where the image recorded with len (FW_INFO, FOTA_INFO) ends in its slot */
static uint32_t img_end(const storage_layout_t *l, uint32_t tail, uint32_t len)
{
    uint32_t base = tail - l->image_max;
    return len && len <= l->image_max + l->tail ? (base + len + 3u) & ~3u : base;
}

static bool any_header(const storage_layout_t *l)
{
    uint32_t q;
    uint8_t k, f;
    return (hdr(l, 0, &q, &k, &f) && k == KIND_LAYOUT) || (hdr(l, 1, &q, &k, &f) && k == KIND_LAYOUT);
}

/* The first byte in the tails that neither a recorded image nor this layer
 * wrote, 0 if none. Ours: USER_FS B holding a LittleFS volume; USER_NVS B
 * and the state sectors when a state sector starts with the magic; a state
 * sector with data in its first 32 B only (a header cut short). */
static uint32_t foreign_at(const storage_layout_t *l)
{
    uint32_t fw, fota, from, a;

    storage_port_images(&fw, &fota);
    from = umax(l->fw_tail, img_end(l, l->fw_tail, fw));
    a = data_at(from, flash_pair_fs_magic(l->user_fs_b) ? l->user_fs_b : l->fw_tail + l->tail);
    if (a)
        return a;
    from = umax(l->fota_tail, img_end(l, l->fota_tail, fota));
    if (le32(map(l->state1)) == MAGIC || le32(map(l->state2)) == MAGIC) {
        a = data_at(from, l->user_nvs_b);
        return a ? a : data_at(umax(from, l->user_nvs_b + STORAGE_NVS_SIZE), l->state1);
    }
    a = data_at(from, l->state1);
    for (unsigned i = 0; i < 2 && !a; i++) {
        uint32_t sa = saddr(l, i);
        if (from < sa + SEC && data_at(umax(from, sa + 32), sa + SEC))
            a = data_at(umax(from, sa), sa + SEC);
    }
    return a;
}

static void drain(const storage_layout_t *l);

static int ready(const storage_layout_t *l)
{
    int m;
    bool first = false;
    uint32_t at = 0;

    if (s.mode != FP_MODE_UNKNOWN)
        return s.mode;
    if (!s.prep) {
        s.prep = 1;
        if (!any_header(l))
            nrc_storage_prepare_tails();
    }
    storage_port_lock();
    if (s.mode == FP_MODE_UNKNOWN) {
        first = true;
        scan(l);
        /* no valid header (first boot of the layout, or both state
         * sectors lost): the primaries are taken as valid, never written
         * by this, and every secondary is rebuilt from its primary; with
         * data of others in the tails nothing is written (every boot
         * decides again) */
        if (s.mode == FP_MODE_NOLAYOUT && (at = foreign_at(l)) != 0)
            s.mode = FP_MODE_FOREIGN;
        else if (s.mode == FP_MODE_NOLAYOUT)
            (void)establish_lk(l, (uint8_t)STORAGE_PAIR_MASK);
    }
    m = s.mode;
    storage_port_unlock();
    if (first && m == FP_MODE_FOREIGN)
        storage_port_log(1, "storage: data at 0x%lx in the slot tails was not written by the storage layer: "
                         "no backup at this boot\n", (unsigned long)at);
    if (!first || m != FP_MODE_ACTIVE)
        return m;
    /* missing B copies are made in the background (writes meanwhile reach
     * B up to the rebuild point); a power cut leaves them stale */
    nvs_check(l);
    if (s.flags & STALE_ALL || storage_port_scrub_allowed())
        storage_port_kick();
    return m;
}

/* the layout of this boot: -1 none in the map, or off (data of others) */
static int lay(storage_layout_t *l)
{
    return storage_port_layout(l) < 0 || ready(l) == FP_MODE_FOREIGN ? -1 : 0;
}

int flash_pair_mode(void)
{
    storage_layout_t l;
    if (storage_port_layout(&l) < 0)
        return FP_MODE_NONE;
    return ready(&l);
}

bool flash_pair_state1_valid(void)
{
    storage_layout_t l;
    uint32_t q;
    uint8_t k, f;
    return storage_port_layout(&l) >= 0 && hdr(&l, 0, &q, &k, &f) && k == KIND_LAYOUT;
}

uint32_t flash_pair_base(nrc_storage_region_t r, int copy)
{
    storage_layout_t l;
    if (lay(&l) < 0)
        return 0;
    return copy_of(&l, r, copy);
}

uint32_t flash_pair_size(nrc_storage_region_t r)
{
    storage_layout_t l;
    uint32_t a, b, n;
    if (lay(&l) < 0)
        return 0;
    reg(&l, r, &a, &b, &n);
    return n;
}

bool flash_pair_mirrored(nrc_storage_region_t r)
{
    return PAIRED(r) && flash_pair_mode() == FP_MODE_ACTIVE;
}

bool flash_pair_whole(nrc_storage_region_t r)
{
    return flash_pair_mirrored(r) && !(s.flags & STALE(r));
}

static bool live(unsigned r)
{
    return PAIRED(r) && s.mode == FP_MODE_ACTIVE;
}

static void op_begin(const storage_layout_t *l, unsigned r, unsigned sec)
{
    if (s.mode != FP_MODE_ACTIVE)
        return;
    storage_port_lock();
    s.busy[r] = (uint8_t)sec;
    if (s.open[r] != sec) {
        s.open[r] = (uint8_t)sec;
        (void)put_open(l);
    }
    storage_port_unlock();
}

/* after the primary: whether the secondary takes it too; a sector being
 * rebuilt starts again */
static bool op_mid(unsigned r, unsigned sec)
{
    bool m;
    if (s.mode != FP_MODE_ACTIVE)
        return true;
    storage_port_lock();
    if (first_stale() == (int)r && sec == s.rb)
        s.rbo = NOT_STARTED;
    m = mirrors(r, sec);
    storage_port_unlock();
    return m;
}

static void op_end(const storage_layout_t *l, unsigned r, bool bad)
{
    if (s.mode != FP_MODE_ACTIVE)
        return;
    storage_port_lock();
    /* the sector stays logged open until the background closes it: a burst
     * of operations on it costs one record */
    if (bad)
        stale_lk(l, r, true);
    s.busy[r] = NONE;
    storage_port_unlock();
    storage_port_kick();
}

int flash_pair_write(nrc_storage_region_t r, uint32_t off, const void *buf, uint32_t len)
{
    storage_layout_t l;
    const uint8_t *p = buf;
    int rc = 0;

    if (lay(&l) < 0)
        return -1;
    while (len && rc == 0) {
        unsigned sec = off / SEC;
        uint32_t n = SEC - off % SEC;
        bool bad = false;
        if (n > len)
            n = len;
        op_begin(&l, r, sec);
        rc = prog(copy_of(&l, r, 0) + off, p, n);
        if (op_mid(r, sec) && live(r))
            bad = prog(copy_of(&l, r, 1) + off, p, n) != 0;
        op_end(&l, r, bad);
        off += n;
        p += n;
        len -= n;
    }
    return rc;
}

int flash_pair_erase(nrc_storage_region_t r, uint32_t off, uint32_t len)
{
    storage_layout_t l;
    int rc = 0;

    if (lay(&l) < 0)
        return -1;
    off -= off % SEC;
    for (; len && rc == 0; off += SEC, len = len > SEC ? len - SEC : 0) {
        unsigned sec = off / SEC;
        bool bad = false;
        op_begin(&l, r, sec);
        rc = storage_port_erase(copy_of(&l, r, 0) + off, SEC);
        if (op_mid(r, sec) && live(r))
            bad = storage_port_erase(copy_of(&l, r, 1) + off, SEC) != 0;
        op_end(&l, r, bad);
    }
    return rc;
}

static int copy_piece(uint32_t src, uint32_t dst)
{
    uint8_t b[PIECE];
    memcpy(b, map(src), PIECE);
    return prog(dst, b, PIECE);
}

int flash_pair_repair(nrc_storage_region_t r, uint32_t sec, int src)
{
    storage_layout_t l;
    int rc;

    if (lay(&l) < 0)
        return -1;
    uint32_t from = copy_of(&l, r, src) + sec * SEC, to = copy_of(&l, r, !src) + sec * SEC;
    if (memcmp(map(from), map(to), SEC) == 0)
        return 0;
    storage_port_lock();
    rc = storage_port_erase(to, SEC);
    storage_port_unlock();
    for (uint32_t o = 0; o < SEC && rc == 0; o += PIECE) {
        if (erased(map(from + o), PIECE))
            continue;
        storage_port_lock();
        rc = copy_piece(from + o, to + o);
        storage_port_unlock();
    }
    return rc;
}

bool flash_pair_try_other(nrc_storage_region_t r)
{
    if (!flash_pair_whole(r))
        return false;
    flash_pair_direct = 0;
    s.flags ^= SWAP(r);
    return true;
}

void flash_pair_back(nrc_storage_region_t r)
{
    flash_pair_direct = 0;
    s.flags ^= SWAP(r);
}

void flash_pair_keep(nrc_storage_region_t r)
{
    storage_layout_t l;
    if (lay(&l) < 0)
        return;
    storage_port_lock();
    stale_lk(&l, r, true);
    storage_port_unlock();
    drain(&l);
    storage_port_kick();
}

void flash_pair_stale(nrc_storage_region_t r)
{
    storage_layout_t l;
    if (lay(&l) < 0)
        return;
    storage_port_lock();
    stale_lk(&l, r, true);
    storage_port_unlock();
    storage_port_kick();
}

/* One rebuild step of the first stale region: a compare (equal sectors are
 * skipped), an erase, or one piece programmed */
static bool rebuild_step(const storage_layout_t *l, unsigned r)
{
    uint32_t a, b, n;
    reg(l, r, &a, &b, &n);
    uint32_t src = copy_of(l, r, 0) + s.rb * SEC, dst = copy_of(l, r, 1) + s.rb * SEC;
    bool done = false;

    if (s.rbo == NOT_STARTED) {
        if (s.busy[r] == s.rb)
            return false;               /* a write is under way there */
        if (memcmp(map(src), map(dst), SEC) == 0)
            done = true;
        else if (storage_port_erase(dst, SEC) == 0)
            s.rbo = 0;
    } else {
        while (s.rbo < SEC && erased(map(src + s.rbo), PIECE))
            s.rbo += PIECE;
        if (s.rbo < SEC && copy_piece(src + s.rbo, dst + s.rbo) == 0)
            s.rbo += PIECE;
        done = s.rbo >= SEC;
    }
    if (done) {
        s.rbo = NOT_STARTED;
        if (++s.rb * SEC >= n) {
            s.flags &= (uint8_t)~STALE(r);
            s.rb = 0;
            (void)persist(l);
            return first_stale() < 0;
        }
    }
    return false;
}

/* Every stale secondary rebuilt now, one step per lock (writes meanwhile
 * are mirrored as in the background); a step that cannot proceed (a write
 * under way) leaves the rest to the background */
#define DRAIN_IDLE  64u
static void drain(const storage_layout_t *l)
{
    unsigned idle = 0;
    int r;

    if (s.mode != FP_MODE_ACTIVE)
        return;
    while ((r = first_stale()) >= 0 && idle < DRAIN_IDLE) {
        uint8_t rb = s.rb;
        uint16_t rbo = s.rbo;
        bool synced;

        storage_port_lock();
        synced = rebuild_step(l, (unsigned)r);
        storage_port_unlock();
        if (synced)
            storage_port_log(0, "storage: backup copies in sync\n");
        idle = (rb == s.rb && rbo == s.rbo && first_stale() == r) ? idle + 1 : 0;
    }
}

static void mm_set(const storage_layout_t *l, unsigned r, bool add);

/* One sector compared. Copies that differ are repaired only where one copy
 * is shown right (verify()), else counted. -1 nothing left, NREG nothing
 * found, else r | SC_REPAIRED (from the secondary: | SC_PRIMARY) or
 * r | SC_MISMATCH. */
#define SC_REPAIRED 0x10
#define SC_PRIMARY  0x20
#define SC_MISMATCH 0x40
#define SC_FILE     0x80        /* left to the file check (s.fc) */
#define SC_STALE    0x100       /* USER_NVS: B rebuilt from A */
static int scrub_step(const storage_layout_t *l)
{
    unsigned sc = s.sc;

    if (sc == 0 && s.so == 0)
        for (unsigned r = 0; r < NREG; r++)
            if (PAIRED(r))
                mm_set(l, r, false);
    for (unsigned r = 0; r < NREG; r++) {
        uint32_t a, b, n;
        if (!PAIRED(r))
            continue;
        reg(l, r, &a, &b, &n);
        if (sc < n / SEC) {
            /* a piece per poll keeps the lock short */
            uint32_t o = s.so * SCRUB_PIECE;
            bool same = s.busy[r] == sc || memcmp(map(copy_of(l, r, 0) + sc * SEC + o),
                                                  map(copy_of(l, r, 1) + sc * SEC + o), SCRUB_PIECE) == 0;
            if (same && s.busy[r] != sc && ++s.so < SEC / SCRUB_PIECE)
                return NREG;
            s.so = 0;
            s.sc++;
            if (same)
                return NREG;
            int src = verify(l, r, sc);
            if (src < 0 && r == NRC_STORAGE_USER_NVS && (src = nvs_pick(l, sc)) == 0) {
                stale_lk(l, r, true);
                return (int)r | SC_STALE;
            }
            if (src >= 0 && sync_lk(l, r, sc, src) >= 0)
                return (int)r | SC_REPAIRED | (src ? SC_PRIMARY : 0);
            if (src < 0 && r == NRC_STORAGE_USER_FS && sc >= 2) {
                s.fc = (uint16_t)sc;
                return (int)r | SC_FILE;
            }
            mm_set(l, r, true);
            return (int)r | SC_MISMATCH;
        }
        sc -= n / SEC;
    }
    return -1;
}

bool flash_pair_poll(void)
{
    storage_layout_t l;
    bool more = false, synced = false;
    int r, d = -1;

    if (storage_port_layout(&l) < 0 || ready(&l) != FP_MODE_ACTIVE)
        return false;
    storage_port_lock();
    if (!memcmp(s.busy, "\xff\xff\xff", NREG) && memcmp(s.open, "\xff\xff\xff", NREG)) {
        memset(s.open, NONE, NREG);
        (void)put_open(&l);
    }
    if ((r = first_stale()) >= 0) {
        synced = rebuild_step(&l, (unsigned)r);
        more = !synced;
    } else if (!(s.boot & B_SCRUBBED) && storage_port_scrub_allowed()) {
        d = scrub_step(&l);
        if (d < 0)
            s.boot |= B_SCRUBBED;
        more = d >= 0;
    }
    storage_port_unlock();
    if (d >= 0 && (d & SC_FILE)) {
        /* outside the lock: the file system is read (when it is idle) */
        int src = storage_lfs_scrub_file(s.fc);
        d &= 0xF;
        if (src >= 0)
            d |= SC_REPAIRED | (src ? SC_PRIMARY : 0);
        storage_port_lock();
        if (src == -2) {
            s.sc = s.fc;
            s.so = 0;
        } else if (src == -1) {
            mm_set(&l, (unsigned)d, true);
            d |= SC_MISMATCH;
        }
        storage_port_unlock();
    }
    if (synced)
        storage_port_log(0, "storage: backup copies in sync\n");
    if (d >= 0 && (d & SC_MISMATCH))
        storage_port_log(1, "storage: region %d: copies differ in a sector neither can be verified for: "
                         "left as is\n", d & 0xF);
    if (d >= 0 && (d & SC_STALE))
        storage_port_log(1, "storage: region %d: backup copy differs from the data: rebuilding it\n", d & 0xF);
    if (d >= 0 && (d & SC_REPAIRED))
        storage_port_log(1, "storage: region %d: a damaged sector repaired from the other copy\n", d & 0xF);
    if (d >= 0 && (d & SC_PRIMARY))
        flash_pair_event((nrc_storage_region_t)(d & 0xF), NRC_STORAGE_RESTORED_FROM_BACKUP);
    return more || synced;
}

/* ---- status records ---- */

static void st_get(const storage_layout_t *l, unsigned r, uint8_t *rec)
{
    if (!logged() || !st_find(saddr(l, s.cur), s.pos, r, rec)) {
        memset(rec, 0xFF, 16);
        rec[0] = T_ST1;
        rec[4] = (uint8_t)r;
        rec[5] = NRC_STORAGE_OK;
        rec[6] = 0;
        rec[7] = 0;
        rec[8] = T_ST2;
        memset(rec + 9, 0, 5);
    }
}

/* the STATUS record counts states 1..NCNT (not UNAVAILABLE) */
#define NCNT    (NRC_STORAGE_STATE_MAX - 1u)
static uint8_t *cnt(uint8_t *rec, unsigned st)
{
    return st == 1 ? &rec[7] : &rec[7 + st];
}

static void st_put(const storage_layout_t *l, uint8_t *rec)
{
    memcpy(rec + 1, s.open, NREG);
    uint16_t c = crc16(rec, 14);
    rec[14] = (uint8_t)c;
    rec[15] = (uint8_t)(c >> 8);
    (void)put(l, rec, 2);
}

/* the mismatch count of the current compare pass (under the lock) */
static void mm_set(const storage_layout_t *l, unsigned r, bool add)
{
    uint8_t rec[16];

    if (!logged())
        return;
    st_get(l, r, rec);
    if (!add && rec[MM] == 0)
        return;
    if (add && rec[MM] == 0xFF)
        return;
    rec[MM] = add ? (uint8_t)(rec[MM] + 1) : 0;
    st_put(l, rec);
}

static void note(nrc_storage_region_t r, nrc_storage_state_t st, int intent)
{
    storage_layout_t l;
    uint8_t rec[16];

    if (lay(&l) < 0 || r >= NREG)
        return;
    storage_port_lock();
    if (logged()) {
        st_get(&l, r, rec);
        if (intent < 0) {
            if (rec[6]) {
                rec[6] = 0;
                st_put(&l, rec);
            }
        } else {
            if (st != NRC_STORAGE_OK && st <= NCNT && !(rec[6] && rec[5] == st) && *cnt(rec, st) != 0xFF)
                (*cnt(rec, st))++;
            rec[5] = (uint8_t)st;
            rec[6] = (uint8_t)intent;
            st_put(&l, rec);
        }
    }
    if (intent >= 0 && st != NRC_STORAGE_OK)
        s.boot |= (uint8_t)(1u << r);
    storage_port_unlock();
}

void flash_pair_event(nrc_storage_region_t r, nrc_storage_state_t st)
{
    note(r, st, 0);
}

void flash_pair_intent(nrc_storage_region_t r, nrc_storage_state_t st)
{
    note(r, st, 1);
}

void flash_pair_intent_done(nrc_storage_region_t r)
{
    note(r, NRC_STORAGE_OK, -1);
}

void flash_pair_unavailable(nrc_storage_region_t r, bool on)
{
    storage_layout_t l;
    uint8_t rec[16];

    if (r >= NREG)
        return;
    if (!on) {
        /* opened: a recorded "unavailable" is closed by a STATUS OK */
        s.unav &= (uint8_t)~(1u << r);
        if (lay(&l) < 0)
            return;
        st_get(&l, r, rec);
        if (logged() && rec[5] == NRC_STORAGE_STATE_UNAVAILABLE)
            note(r, NRC_STORAGE_OK, 0);
        return;
    }
    if (s.unav & (1u << r))
        return;
    s.unav |= (uint8_t)(1u << r);
    note(r, NRC_STORAGE_STATE_UNAVAILABLE, 0);
}

bool flash_pair_intent_pending(nrc_storage_region_t r, nrc_storage_state_t *st)
{
    storage_layout_t l;
    uint8_t rec[16];

    if (lay(&l) < 0 || r >= NREG)
        return false;
    st_get(&l, r, rec);
    if (st)
        *st = (nrc_storage_state_t)rec[5];
    return rec[6] != 0;
}

int nrc_storage_status(nrc_storage_region_t r, nrc_storage_info_t *info)
{
    storage_layout_t l;
    uint8_t rec[16];

    if (r >= NREG || !info)
        return -1;
    memset(info, 0, sizeof(*info));
    info->backup = NRC_STORAGE_BACKUP_NONE;
    info->crc_errors = s.ce[r];
    if (s.unav & (1u << r)) {
        info->state = NRC_STORAGE_STATE_UNAVAILABLE;
        info->this_boot = true;
    }
    if (lay(&l) < 0) {
        if (s.mode == FP_MODE_FOREIGN)
            info->backup = NRC_STORAGE_BACKUP_OFF_FOREIGN_DATA;
        return 0;
    }
    st_get(&l, r, rec);
    if (logged())
        info->crc_errors = ce_find(saddr(&l, s.cur), s.pos, r);
    info->state = (s.unav & (1u << r)) ? NRC_STORAGE_STATE_UNAVAILABLE : (nrc_storage_state_t)rec[5];
    for (unsigned st = 1; st <= NCNT; st++)
        info->count[st] = *cnt(rec, st);
    info->this_boot = (s.boot >> r) & 1u;
    info->mismatch = rec[MM];
    if (PAIRED(r) && s.mode == FP_MODE_ACTIVE)
        info->backup = (s.flags & STALE(r)) ? NRC_STORAGE_BACKUP_REBUILDING : NRC_STORAGE_BACKUP_SYNCED;
    return 0;
}

int nrc_storage_status_clear(nrc_storage_region_t r)
{
    storage_layout_t l;
    uint8_t rec[16];

    if (r >= NREG || storage_port_layout(&l) < 0 || ready(&l) == FP_MODE_NONE || !logged())
        return -1;
    storage_port_lock();
    st_get(&l, r, rec);
    if (rec[5] != NRC_STORAGE_OK || rec[6] || le32(rec + 9) || rec[7] || rec[MM]) {
        rec[5] = NRC_STORAGE_OK;
        rec[6] = 0;
        rec[7] = 0;
        memset(rec + 9, 0, 5);
        st_put(&l, rec);
    }
    if (ce_find(saddr(&l, s.cur), s.pos, r)) {
        ce_rec(rec, r, 0);
        (void)put(&l, rec, 1);
    }
    s.ce[r] = 0;
    s.boot &= (uint8_t)~(1u << r);
    storage_port_unlock();
    return 0;
}

void flash_pair_crc_error(nrc_storage_region_t r)
{
    storage_layout_t l;
    uint8_t rec[REC], n;

    if (r >= NREG)
        return;
    if (s.ce[r] != 0xFF)
        s.ce[r]++;
    if (lay(&l) < 0)
        return;
    storage_port_lock();
    if (logged() && (n = ce_find(saddr(&l, s.cur), s.pos, r)) != 0xFF) {
        ce_rec(rec, r, (uint8_t)(n + 1));
        (void)put(&l, rec, 1);
    }
    storage_port_unlock();
}

/* ---- layout record ---- */

int flash_pair_establish(uint8_t stale_mask)
{
    storage_layout_t l;
    int rc;

    if (lay(&l) < 0)
        return -1;
    storage_port_lock();
    rc = establish_lk(&l, stale_mask);
    storage_port_unlock();
    storage_port_kick();
    return rc;
}

/* ---- address-level access ---- */

static bool hit(uint32_t addr, uint32_t len, uint32_t a, uint32_t n)
{
    return addr < a + n && a < addr + len;
}

bool storage_guarded(uint32_t addr, uint32_t len)
{
    storage_layout_t l;
    if (!len || lay(&l) < 0)
        return false;
    return hit(addr, len, l.fw_tail, l.tail) || hit(addr, len, l.fota_tail, l.tail);
}

/* the part of [addr, addr+len) up to the next region edge: its region (or
 * -1) and length */
static int split(const storage_layout_t *l, uint32_t addr, uint32_t *len)
{
    for (unsigned r = 0; r < NREG; r++) {
        uint32_t a, b, n;
        if (!PAIRED(r))
            continue;
        reg(l, r, &a, &b, &n);
        if (addr >= a && addr < a + n) {
            if (*len > a + n - addr)
                *len = a + n - addr;
            return (int)r;
        }
        if (addr < a && addr + *len > a)
            *len = a - addr;
    }
    return -1;
}

int storage_read(uint32_t addr, void *buf, uint32_t len)
{
    storage_layout_t l;
    uint8_t *p = buf;
    int rc = 0;

    if (storage_port_layout(&l) < 0)
        return storage_port_read(addr, buf, len);
    /* before any read, also of a region without a backup (taken from B at
     * the first boot without one) */
    (void)ready(&l);
    while (len) {
        uint32_t n = len, src = addr;
        int r = split(&l, addr, &n);
        if (r >= 0 && ready(&l) == FP_MODE_ACTIVE) {
            uint32_t a, b, sz;
            reg(&l, (unsigned)r, &a, &b, &sz);
            src = copy_of(&l, (unsigned)r, 0) + (addr - a);
        }
        rc |= storage_port_read(src, p, n);
        addr += n;
        p += n;
        len -= n;
    }
    flash_pair_direct = s.mode == FP_MODE_ACTIVE ? (uint8_t)((STORAGE_PAIR_MASK & ~s.flags) | (~STORAGE_PAIR_MASK & 0x3u))
                      : s.mode == FP_MODE_FOREIGN ? 0x3u : 0;
    return rc;
}

static int access(uint32_t addr, const uint8_t *p, uint32_t len, bool erase)
{
    storage_layout_t l;
    int rc = 0;

    if (lay(&l) < 0)
        return erase ? storage_port_erase(addr, len) : storage_port_write(addr, p, len);
    if (storage_guarded(addr, len)) {
        storage_port_log(2, "storage: %s 0x%lx+%lu refused (protected area)\n", erase ? "erase" : "write",
                         (unsigned long)addr, (unsigned long)len);
        return -1;
    }
    (void)ready(&l);
    while (len && rc == 0) {
        uint32_t n = len;
        int r = split(&l, addr, &n);
        if (r >= 0) {
            ready(&l);
            if (!live((unsigned)r))
                r = -1;
        }
        if (r >= 0) {
            uint32_t a, b, sz;
            reg(&l, (unsigned)r, &a, &b, &sz);
            rc = erase ? flash_pair_erase((nrc_storage_region_t)r, addr - a, n)
                       : flash_pair_write((nrc_storage_region_t)r, addr - a, p, n);
        } else {
            rc = erase ? storage_port_erase(addr, n) : storage_port_write(addr, p, n);
        }
        addr += n;
        if (p)
            p += n;
        len -= n;
    }
    return rc;
}

int storage_write(uint32_t addr, const void *buf, uint32_t len)
{
    return access(addr, buf, len, false);
}

int storage_erase(uint32_t addr, uint32_t len)
{
    return access(addr, NULL, len, true);
}

#ifdef FLASH_PAIR_TEST
void flash_pair_test_reset(void)
{
    memset(&s, 0, sizeof(s));
}

uint8_t flash_pair_test_flags(void)
{
    return s.flags;
}
#endif
