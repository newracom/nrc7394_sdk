/*
 * Fast connect journal: records kept as fixed-size entries appended to raw
 * flash blocks, one entry per changed piece (a key), instead of whole files
 * rewritten (softap_many_sta_profile.mk SOFTAP_FC_JOURNAL_BLOCKS,
 * system_modem_api.c).
 *
 * Why: the ROM programs flash one byte at a time with the IRQs masked
 * (nrc_adc_sfc_write_mem, ~0.55 ms a byte), while a 4 KB erase takes
 * ~18 ms. What a write costs is the bytes it programs: a 25 KB SoftAP
 * record took 14.7 s for a single changed station. Here a changed station
 * programs one 128 B entry, and nothing that did not change.
 *
 * Block (FCJ_BLOCK_SIZE): a header, then FCJ_EPB entries.
 *  header  magic, layout (the includer's record layout: an entry of another
 *          layout is never read), seq (the block's place in the log), crc
 *  entry   key (u16), len (u8), flags (u8), crc (u32: key, len, flags and
 *          the stored payload), payload (FCJ_PAYLOAD). The payload is stored
 *          inverted: a zero byte stays erased and costs no programming. An
 *          all-zero content is an entry without payload (FCJ_F_ZERO).
 * The payload is programmed before the header: a write cut by a reset
 * leaves a position whose header does not check, ignored.
 *
 * The latest entry of a key wins: a block of a higher seq, a later position
 * in a block. Entries go to the head block; one block is always kept free:
 * when the head is taken from the last free one, the block with the fewest
 * live entries (latest of their key) is copied into it and erased
 * (fcj_reclaim). The includer keeps nkeys < (nblk - 2) * FCJ_EPB, so that
 * block has free positions to give back.
 *
 * The includer provides, before including this file:
 *  static uint8_t fcj_key_len(uint16_t key);           content bytes
 *  static void fcj_key_get(uint16_t key, uint8_t *c);  content now
 *  static bool fcj_flash_read(uint32_t a, void *b, uint32_t n);
 *  static bool fcj_flash_prog(uint32_t a, const void *b, uint32_t n);
 *  static bool fcj_flash_erase(uint32_t a);             one block
 * and allocates struct fcj with fcj_size(); nothing else is shared.
 */
#ifndef SYSTEM_FC_JOURNAL_H
#define SYSTEM_FC_JOURNAL_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#define FCJ_BLOCK_SIZE		4096u
#define FCJ_BLK_HDR		16u
#define FCJ_ENT_SIZE		128u
#define FCJ_ENT_HDR		8u
#define FCJ_PAYLOAD		(FCJ_ENT_SIZE - FCJ_ENT_HDR)
#define FCJ_EPB			((FCJ_BLOCK_SIZE - FCJ_BLK_HDR) / FCJ_ENT_SIZE)
#define FCJ_MAGIC		0x314a4346u	/* "FCJ1" */
#define FCJ_LOC_NONE		0xffffu
#define FCJ_F_ZERO		0x01

struct fcj_blk_hdr {
	uint32_t magic;
	uint32_t layout;
	uint32_t seq;
	uint32_t crc;
};

struct fcj_ent_hdr {
	uint16_t key;
	uint8_t len;
	uint8_t flags;
	uint32_t crc;
};

struct fcj {
	uint32_t layout;
	uint16_t nkeys;
	uint8_t nblk;
	int8_t head;		/* block taking entries, -1: none yet */
	uint8_t head_pos;
	uint32_t next_seq;
	uint32_t *addr;		/* [nblk] flash address */
	uint32_t *seq;		/* [nblk] 0: free */
	uint8_t *live;		/* [nblk] latest entries of their key */
	uint8_t *erased;	/* [nblk] free and known erased */
	uint16_t *loc;		/* [nkeys] block * FCJ_EPB + position */
	uint32_t *ccrc;		/* [nkeys] content CRC on flash */
	/* counts since boot */
	uint32_t n_ent, n_zero, n_copy, n_reclaim, n_bytes, n_fail;
};

static uint32_t fcj_crc(uint32_t crc, const void *p, uint32_t n)
{
	static const uint32_t t[16] = {
		0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
		0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
		0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
		0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
	};
	const uint8_t *b = p;

	while (n--) {
		crc = (crc >> 4) ^ t[(crc ^ *b) & 0xf];
		crc = (crc >> 4) ^ t[(crc ^ (*b++ >> 4)) & 0xf];
	}
	return crc;
}

static uint32_t fcj_zero_crc(uint8_t len)
{
	static const uint8_t z[FCJ_PAYLOAD];

	return fcj_crc(0xffffffffu, z, len);
}

static uint32_t fcj_size(uint8_t nblk, uint16_t nkeys)
{
	return sizeof(struct fcj) + nblk * (2 * sizeof(uint32_t) + 2) +
	       nkeys * (sizeof(uint32_t) + sizeof(uint16_t));
}

static void fcj_init(struct fcj *j, uint8_t nblk, uint16_t nkeys, uint32_t layout,
		     const uint32_t *addr)
{
	uint8_t *p = (uint8_t *)(j + 1);

	memset(j, 0, fcj_size(nblk, nkeys));
	j->nblk = nblk;
	j->nkeys = nkeys;
	j->layout = layout;
	j->head = -1;
	j->next_seq = 1;
	j->addr = (uint32_t *)p;	p += nblk * sizeof(uint32_t);
	j->seq = (uint32_t *)p;		p += nblk * sizeof(uint32_t);
	j->ccrc = (uint32_t *)p;	p += nkeys * sizeof(uint32_t);
	j->loc = (uint16_t *)p;		p += nkeys * sizeof(uint16_t);
	j->live = p;			p += nblk;
	j->erased = p;
	memcpy(j->addr, addr, nblk * sizeof(uint32_t));
}

static uint32_t fcj_blk_crc(const struct fcj_blk_hdr *h)
{
	return fcj_crc(0xffffffffu, h, offsetof(struct fcj_blk_hdr, crc));
}

static uint32_t fcj_ent_addr(const struct fcj *j, uint16_t loc)
{
	return j->addr[loc / FCJ_EPB] + FCJ_BLK_HDR + (loc % FCJ_EPB) * FCJ_ENT_SIZE;
}

/* The entry at loc, checked (key, CRC, length for the key); its stored
 * payload in e + FCJ_ENT_HDR. */
static bool fcj_ent_read(const struct fcj *j, uint16_t loc, uint8_t *e)
{
	struct fcj_ent_hdr h;
	uint32_t crc;

	if (!fcj_flash_read(fcj_ent_addr(j, loc), e, FCJ_ENT_HDR))
		return false;
	memcpy(&h, e, sizeof(h));
	if (h.key >= j->nkeys || h.len > FCJ_PAYLOAD)
		return false;
	if ((h.flags & FCJ_F_ZERO) ? h.len != 0 : h.len != fcj_key_len(h.key))
		return false;
	if (h.len && !fcj_flash_read(fcj_ent_addr(j, loc) + FCJ_ENT_HDR, e + FCJ_ENT_HDR, h.len))
		return false;
	crc = fcj_crc(0xffffffffu, e, offsetof(struct fcj_ent_hdr, crc));
	crc = fcj_crc(crc, e + FCJ_ENT_HDR, h.len);
	return crc == h.crc;
}

/* content of a checked entry, the content CRC returned */
static uint32_t fcj_ent_content(const uint8_t *e, uint8_t *c, uint8_t len)
{
	const struct fcj_ent_hdr *h = (const struct fcj_ent_hdr *)e;

	if (h->flags & FCJ_F_ZERO) {
		memset(c, 0, len);
	} else {
		for (int i = 0; i < len; i++)
			c[i] = (uint8_t)~e[FCJ_ENT_HDR + i];
	}
	return fcj_crc(0xffffffffu, c, len);
}

/* a position nothing was programmed at */
static bool fcj_blank(const struct fcj *j, uint16_t loc)
{
	uint32_t w[FCJ_ENT_SIZE / 4];

	if (!fcj_flash_read(fcj_ent_addr(j, loc), w, sizeof(w)))
		return false;
	for (unsigned i = 0; i < FCJ_ENT_SIZE / 4; i++) {
		if (w[i] != 0xffffffffu)
			return false;
	}
	return true;
}

/*
 * The blocks as flash has them: the latest entry of each key, the live
 * count of each block. Entries go on in the last block written, after its
 * last programmed position (a cut entry is skipped).
 */
static void fcj_mount(struct fcj *j)
{
	uint8_t e[FCJ_ENT_SIZE], c[FCJ_PAYLOAD];
	uint32_t done = 0;

	j->head = -1;
	j->head_pos = 0;
	for (int k = 0; k < j->nkeys; k++) {
		j->loc[k] = FCJ_LOC_NONE;
		j->ccrc[k] = fcj_zero_crc(fcj_key_len(k));
	}
	for (int b = 0; b < j->nblk; b++) {
		struct fcj_blk_hdr h;

		j->seq[b] = 0;
		j->live[b] = 0;
		j->erased[b] = 0;
		if (fcj_flash_read(j->addr[b], &h, sizeof(h)) && h.magic == FCJ_MAGIC &&
		    h.layout == j->layout && h.seq && h.crc == fcj_blk_crc(&h)) {
			j->seq[b] = h.seq;
			if (h.seq >= j->next_seq)
				j->next_seq = h.seq + 1;
		}
	}
	/* blocks in log order */
	for (;;) {
		int b = -1;

		for (int i = 0; i < j->nblk; i++) {
			if (j->seq[i] && !(done & (1u << i)) && (b < 0 || j->seq[i] < j->seq[b]))
				b = i;
		}
		if (b < 0)
			break;
		done |= 1u << b;
		j->head = b;
		j->head_pos = 0;
		for (int pos = 0; pos < (int)FCJ_EPB; pos++) {
			uint16_t loc = b * FCJ_EPB + pos;
			struct fcj_ent_hdr *h = (struct fcj_ent_hdr *)e;

			if (!fcj_ent_read(j, loc, e)) {
				if (!fcj_blank(j, loc))
					j->head_pos = pos + 1;
				continue;
			}
			j->head_pos = pos + 1;
			j->loc[h->key] = loc;
			j->ccrc[h->key] = fcj_ent_content(e, c, fcj_key_len(h->key));
		}
	}
	for (int k = 0; k < j->nkeys; k++) {
		if (j->loc[k] != FCJ_LOC_NONE)
			j->live[j->loc[k] / FCJ_EPB]++;
	}
}

/* A free block taken: erased unless known to be, its header written. */
static bool fcj_blk_open(struct fcj *j, int b)
{
	struct fcj_blk_hdr h;

	if (!j->erased[b] && !fcj_flash_erase(j->addr[b])) {
		j->n_fail++;
		return false;
	}
	j->erased[b] = 0;
	h.magic = FCJ_MAGIC;
	h.layout = j->layout;
	h.seq = j->next_seq++;
	h.crc = fcj_blk_crc(&h);
	if (!fcj_flash_prog(j->addr[b], &h, sizeof(h))) {
		j->n_fail++;
		return false;
	}
	j->n_bytes += sizeof(h);
	j->seq[b] = h.seq;
	j->live[b] = 0;
	return true;
}

/* e: a checked entry (header + stored payload) into the head */
static bool fcj_ent_write(struct fcj *j, const uint8_t *e)
{
	const struct fcj_ent_hdr *h = (const struct fcj_ent_hdr *)e;
	uint16_t loc = j->head * FCJ_EPB + j->head_pos++;
	uint32_t a = fcj_ent_addr(j, loc);

	if ((h->len && !fcj_flash_prog(a + FCJ_ENT_HDR, e + FCJ_ENT_HDR, h->len)) ||
	    !fcj_flash_prog(a, e, FCJ_ENT_HDR)) {
		j->n_fail++;
		return false;
	}
	j->n_bytes += FCJ_ENT_HDR + h->len;
	if (j->loc[h->key] != FCJ_LOC_NONE)
		j->live[j->loc[h->key] / FCJ_EPB]--;
	j->loc[h->key] = loc;
	j->live[j->head]++;
	return true;
}

/* the block with the fewest live entries, the head apart; -1: none */
static int fcj_victim(const struct fcj *j)
{
	int v = -1;

	for (int b = 0; b < j->nblk; b++) {
		if (!j->seq[b] || b == j->head)
			continue;
		if (v < 0 || j->live[b] < j->live[v] ||
		    (j->live[b] == j->live[v] && j->seq[b] < j->seq[v]))
			v = b;
	}
	return v;
}

/*
 * Up to max live entries of block v copied into the head while it has room;
 * v erased once none is left. true: it was.
 */
static bool fcj_evacuate(struct fcj *j, int v, int max)
{
	uint8_t e[FCJ_ENT_SIZE];

	for (int k = 0; k < j->nkeys && max > 0; k++) {
		if (j->loc[k] == FCJ_LOC_NONE || j->loc[k] / FCJ_EPB != (unsigned)v)
			continue;
		if (j->head < 0 || j->head_pos >= FCJ_EPB)
			return false;
		if (!fcj_ent_read(j, j->loc[k], e)) {
			/* unreadable: lost, and written again by the next commit */
			j->live[v]--;
			j->loc[k] = FCJ_LOC_NONE;
			j->ccrc[k] = ~j->ccrc[k];
			continue;
		}
		if (!fcj_ent_write(j, e))
			return false;
		j->n_copy++;
		max--;
	}
	if (j->live[v])
		return false;
	if (!fcj_flash_erase(j->addr[v])) {
		j->n_fail++;
		return false;
	}
	j->seq[v] = 0;
	j->erased[v] = 1;
	j->n_reclaim++;
	return true;
}

/*
 * The head has just been taken from the last free block (fcj_clean did not
 * keep up): the block with the fewest live entries goes at once.
 */
static bool fcj_reclaim(struct fcj *j)
{
	int v = fcj_victim(j);

	if (v < 0)
		return true;
	if (j->live[v] > FCJ_EPB - j->head_pos)
		return false;
	return fcj_evacuate(j, v, FCJ_EPB);
}

static int fcj_free_blocks(const struct fcj *j)
{
	int n = 0;

	for (int b = 0; b < j->nblk; b++)
		n += !j->seq[b];
	return n;
}

static bool fcj_head_room(struct fcj *j)
{
	int f = -1, nfree = 0;

	if (j->head >= 0 && j->head_pos < FCJ_EPB) {
		/* no free block: a reset cut a reclaim, finished while the
		 * head has room for it */
		if (!fcj_free_blocks(j))
			fcj_reclaim(j);
		if (j->head_pos < FCJ_EPB)
			return true;
	}
	for (int b = 0; b < j->nblk; b++)
		nfree += !j->seq[b];
	/* an erased free block first, then the others: one that does not
	 * open (its erase or program failed) does not stop the journal while
	 * another free one does */
	uint32_t tried = 0;

	for (int pass = 0; pass < 2 && f < 0; pass++) {
		for (int b = 0; b < j->nblk && f < 0; b++) {
			if (j->seq[b] || (tried & (1u << b)) || (pass == 0) != !!j->erased[b])
				continue;
			tried |= 1u << b;
			if (fcj_blk_open(j, b))
				f = b;
		}
	}
	if (f < 0)
		return false;
	j->head = f;
	j->head_pos = 0;
	/* a free block is kept; a failed reclaim still leaves the head */
	if (nfree == 1)
		fcj_reclaim(j);
	return j->head_pos < FCJ_EPB;
}

/* content c (fcj_key_len(key) bytes, CRC ccrc) as the key's latest entry */
static bool fcj_put(struct fcj *j, uint16_t key, const uint8_t *c, uint32_t ccrc)
{
	uint8_t e[FCJ_ENT_SIZE];
	struct fcj_ent_hdr h;
	uint8_t len = fcj_key_len(key);
	bool zero = true;

	for (int i = 0; i < len; i++) {
		e[FCJ_ENT_HDR + i] = (uint8_t)~c[i];
		if (c[i])
			zero = false;
	}
	h.key = key;
	h.len = zero ? 0 : len;
	h.flags = zero ? FCJ_F_ZERO : 0;
	memcpy(e, &h, sizeof(h));
	h.crc = fcj_crc(0xffffffffu, e, offsetof(struct fcj_ent_hdr, crc));
	h.crc = fcj_crc(h.crc, e + FCJ_ENT_HDR, h.len);
	memcpy(e, &h, sizeof(h));
	if (!fcj_head_room(j) || !fcj_ent_write(j, e))
		return false;
	j->ccrc[key] = ccrc;
	j->n_ent++;
	if (zero)
		j->n_zero++;
	return true;
}

/*
 * Every key in [first, last) whose content differs from its latest entry:
 * written. false: an entry was not (its key is tried again by the next
 * commit).
 */
static bool fcj_commit(struct fcj *j, uint16_t first, uint16_t last)
{
	uint8_t c[FCJ_PAYLOAD];
	bool ok = true;

	for (uint16_t k = first; k < last; k++) {
		uint8_t len = fcj_key_len(k);
		uint32_t crc;

		fcj_key_get(k, c);
		crc = fcj_crc(0xffffffffu, c, len);
		if (crc == j->ccrc[k])
			continue;
		if (!fcj_put(j, k, c, crc))
			ok = false;
	}
	return ok;
}

/*
 * After a commit that wrote: with fewer than FCJ_CLEAN_FREE free blocks, at
 * most FCJ_CLEAN_STEP live entries of the block with the fewest move to the
 * head, that block erased once empty. The reclaim of fcj_head_room spread
 * over commits: one does not copy a block's worth (~20 entries, ~1.3 s) at
 * once.
 */
#define FCJ_CLEAN_FREE		2
#define FCJ_CLEAN_STEP		4
static void fcj_clean(struct fcj *j)
{
	int v;

	if (fcj_free_blocks(j) >= FCJ_CLEAN_FREE || (v = fcj_victim(j)) < 0)
		return;
	fcj_evacuate(j, v, FCJ_CLEAN_STEP);
}

/* key's content as flash has it: 1 present, 0 none or zero, -1 unreadable */
static int fcj_get(struct fcj *j, uint16_t key, uint8_t *c)
{
	uint8_t e[FCJ_ENT_SIZE];
	uint8_t len = fcj_key_len(key);

	if (j->loc[key] == FCJ_LOC_NONE) {
		memset(c, 0, len);
		return 0;
	}
	if (!fcj_ent_read(j, j->loc[key], e)) {
		memset(c, 0, len);
		j->ccrc[key] = ~j->ccrc[key];
		return -1;
	}
	fcj_ent_content(e, c, len);
	return (((struct fcj_ent_hdr *)e)->flags & FCJ_F_ZERO) ? 0 : 1;
}

/* key has a latest entry, not a zero one (its CRC not checked) */
static bool fcj_nonzero(const struct fcj *j, uint16_t key)
{
	struct fcj_ent_hdr h;

	return j->loc[key] != FCJ_LOC_NONE &&
	       fcj_flash_read(fcj_ent_addr(j, j->loc[key]), &h, sizeof(h)) &&
	       h.key == key && !(h.flags & FCJ_F_ZERO);
}

/* every block erased: no key has an entry */
static bool fcj_reset(struct fcj *j)
{
	bool ok = true;

	for (int b = 0; b < j->nblk; b++) {
		if (j->erased[b])
			continue;
		if (!fcj_flash_erase(j->addr[b])) {
			j->n_fail++;
			ok = false;
			continue;
		}
		j->seq[b] = 0;
		j->live[b] = 0;
		j->erased[b] = 1;
	}
	for (int k = 0; k < j->nkeys; k++) {
		j->loc[k] = FCJ_LOC_NONE;
		j->ccrc[k] = fcj_zero_crc(fcj_key_len(k));
	}
	j->head = -1;
	return ok;
}

#endif /* SYSTEM_FC_JOURNAL_H */
