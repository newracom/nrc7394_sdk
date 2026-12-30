/*
 * MIT License
 *
 * Copyright (c) 2026 Newracom, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 */

/*
 * The root's own firmware from the host: AT+WSIOFWUP (docs/atcmd_wsio.md
 * "Root firmware update"). The host stages the image in the FOTA area over
 * the AT link, the root checks it, the boot loader installs it at the next
 * boot (it copies the FOTA area only when its CRC matches the FOTA info, and
 * repeats the copy after a power loss). The running image stays as it is
 * until AT+WSIOFWUP="APPLY". Layer: none of WSIO's (the chunks come in
 * the L2's AT+WSIOSENDP, atcmd_wsio_tx.c).
 *
 * AT+WSIOFWUP="BEGIN",<size>,"<crc32>"
 *   A new image: the FOTA info is erased first (nothing staged can install
 *   any more), the FOTA area is erased sector by sector as the chunks come.
 * The chunks: AT+WSIOSENDP=65534,"FF:FF:FF:FF:FF:FF",<len>[,"<hex>"]
 *   Protocol ATCMD_WSIO_PROTO_FWUP is taken by the root itself, never sent:
 *   <offset, 4 bytes big endian><data>, in order from 0. A chunk again (the
 *   same bytes at an offset already written) is taken; any other offset is
 *   refused (SEND_ERROR): AT+WSIOFWUP? tells where to go on from.
 * AT+WSIOFWUP="VERIFY"
 *   All of it in: the CRC-32 over the FOTA area and the image check.
 * AT+WSIOFWUP="APPLY"[,<force>]
 *   Verified: the CRC once more, the FOTA info (size, CRC, ready), then the
 *   reboot ATCMD_WSIO_FWUP_REBOOT_MS after the OK. An image that is not an
 *   ATCMD HSPI root (the host would lose the root) or without AT+WSIOFWUP
 *   (its next update would need USB) needs <force> 1.
 * AT+WSIOFWUP="ABORT"
 * AT+WSIOFWUP?
 *   +WSIOFWUP:<state>,<size>,<written>,"<crc32>","<crc32 found>",<check>,
 *   <error>,<max size>,"<running crc32>",<paced> (the running image's FW
 *   info: after an apply, the new image's CRC once the boot loader installed
 *   it; <paced> 1: this root writes a chunk a piece at a time with rests -
 *   a host sends its chunks back to back. A root without it (before 11-12)
 *   masks the IRQs for a whole chunk's write: on a slow flash the host
 *   paces its chunks)
 *
 * Only a pointer of static RAM: the session itself is on the heap.
 */

#include "atcmd.h"

#if defined(CONFIG_ATCMD_WSIO)

#include "atcmd_wsio_i.h"
#include "api_wsio.h"
#include "timers.h"
#include "util_fota.h"
#include "api_fota.h"

#define ATCMD_WSIO_FWUP_SECTOR		4096
#define ATCMD_WSIO_FWUP_MIN_SIZE	(64 * 1024)
#define ATCMD_WSIO_FWUP_REBOOT_MS	500
#define ATCMD_WSIO_FWUP_XIP_FW		0x10000		/* SF_FW: where the boot loader runs it */
#define ATCMD_WSIO_FWUP_RAM_MASK	0xFF000000
#define ATCMD_WSIO_FWUP_RAM_BASE	0x10000000

enum
{
	FWUP_IDLE = 0,
	FWUP_RECV,
	FWUP_VERIFIED,
	FWUP_FAILED,
	FWUP_APPLYING,
};

/* <check> bits */
#define FWUP_CHK_VECTOR		0x1		/* a vector table for the XIP image at SF_FW */
#define FWUP_CHK_ROOT		0x2		/* an ATCMD HSPI image: the host keeps its link */
#define FWUP_CHK_FWUP		0x4		/* it takes AT+WSIOFWUP too: the next update works */

/* <error>: the last one */
enum
{
	FWUP_E_NONE = 0,
	FWUP_E_STATE,		/* no session, or not taking chunks */
	FWUP_E_ORDER,		/* a chunk not at <written> (nor a repeat) */
	FWUP_E_RANGE,		/* past <size> */
	FWUP_E_FLASH,		/* erase / write failed */
	FWUP_E_CRC,			/* the FOTA area's CRC-32 is not <crc32> */
	FWUP_E_IMAGE,		/* no vector table for SF_FW */
	FWUP_E_NOT_ROOT,	/* APPLY without <force>: not an ATCMD HSPI root or no AT+WSIOFWUP in it */
	FWUP_E_IDLE,		/* no command or chunk for ATCMD_WSIO_FWUP_IDLE_MS: the host left the session */
};

/*
 * A session (BEGIN to APPLY / ABORT, or a failed VERIFY) owns the flash: the
 * fast connect records' debounced writes wait and are written at its end
 * (before the APPLY's reboot, which restores from them), and the commands
 * that write the flash are refused (atcmd_wsio_fwup_refuses()). A session
 * its host left (no command nor chunk for ATCMD_WSIO_FWUP_IDLE_MS) ends by
 * itself: <state> failed, <error> 8, the records' writes go on.
 */
#define ATCMD_WSIO_FWUP_IDLE_MS		120000

/*
 * The flash with the IRQs off: the ROM programs byte by byte, the XIP cache
 * off and every IRQ masked until the call returns, and a sector erase keeps
 * them off as long. A byte takes 35 us on the bench root and 0.55 ms on the
 * 200-node field root: a 1 KB chunk in one call masked the IRQs 0.57 s there,
 * back to back for the whole transfer (the host sends the next chunk at the
 * last one's "send done"), and the root's tick, MAC and HIF IRQs went for
 * minutes with ~3 % of the time (11-11: WDT_MON systask(nok), then the root
 * lost). A chunk is written a piece at a time instead, PROG_PIECE bytes a
 * call; once the flash took BUSY_SLICE_US since the last rest, the AT task
 * sleeps REST_PCT % of that time: the IRQs are never off longer than a piece
 * (or an erase), and the flash takes no more than about half the time.
 */
#define ATCMD_WSIO_FWUP_PROG_PIECE		8
#define ATCMD_WSIO_FWUP_BUSY_SLICE_US	10000
#define ATCMD_WSIO_FWUP_REST_PCT		100

typedef struct
{
	uint32_t size;
	uint32_t crc;
	uint32_t written;
	uint32_t crc_found;
	uint8_t state;
	uint8_t check;
	uint8_t err;
	/* the flash's time with IRQs off, us (TSF): the most one call, all */
	uint32_t busy_max;
	uint32_t busy_sum;
	uint32_t t_begin;
	uint32_t slice;		/* the flash's time since the last rest, us */
	uint32_t rest_sum;	/* the rests, ms */
	uint8_t log_p10;
	uint8_t idle;		/* verified, then no command for ATCMD_WSIO_FWUP_IDLE_MS: the flash given back */
} atcmd_wsio_fwup_t;

static atcmd_wsio_fwup_t *g_atcmd_wsio_fwup;
static TimerHandle_t g_atcmd_wsio_fwup_idle;
static bool g_atcmd_wsio_fwup_held;		/* the fast connect records' writes suspended */

/**********************************************************************************************/

/* the flash is the session's (BEGIN .. its end) */
static bool _atcmd_wsio_fwup_owns_flash (const atcmd_wsio_fwup_t *f)
{
	return f && (f->state == FWUP_RECV || (f->state == FWUP_VERIFIED && !f->idle) ||
				 f->state == FWUP_APPLYING);
}

/* the session's start, or its end: the records' writes wait / go on (what waited written now) */
static void _atcmd_wsio_fwup_hold (bool on)
{
	if (on == g_atcmd_wsio_fwup_held)
		return;
	g_atcmd_wsio_fwup_held = on;
	if (on)
		system_modem_api_fc_write_suspend();
	else
		system_modem_api_fc_write_resume();
}

static void _atcmd_wsio_fwup_idle_expired (TimerHandle_t timer)
{
	atcmd_wsio_fwup_t *f = g_atcmd_wsio_fwup;

	if (!f || (f->state != FWUP_RECV && f->state != FWUP_VERIFIED))
		return;
	if (f->state == FWUP_VERIFIED)
	{
		/* staged and verified (a host's VERIFY without the APPLY): kept, an APPLY may still come */
		f->idle = 1;
		_atcmd_wsio_info("fwup: verified, no command for %u s: the flash given back", ATCMD_WSIO_FWUP_IDLE_MS / 1000);
	}
	else
	{
		f->state = FWUP_FAILED;
		f->err = FWUP_E_IDLE;
		_atcmd_wsio_info("fwup: no command for %u s, session ended at %u/%u B",
						ATCMD_WSIO_FWUP_IDLE_MS / 1000, (unsigned)f->written, (unsigned)f->size);
	}
	_atcmd_wsio_fwup_hold(false);
}

/* a command or a chunk of the session: its idle expiry from now */
static void _atcmd_wsio_fwup_touch (void)
{
	if (!g_atcmd_wsio_fwup_idle)
		g_atcmd_wsio_fwup_idle = xTimerCreate("fwup_idle", pdMS_TO_TICKS(ATCMD_WSIO_FWUP_IDLE_MS), pdFALSE,
												NULL, _atcmd_wsio_fwup_idle_expired);
	if (g_atcmd_wsio_fwup_idle)
		xTimerReset(g_atcmd_wsio_fwup_idle, 0);
}

/* the session is over (applied, aborted, failed): the records' writes go on */
static void _atcmd_wsio_fwup_end (void)
{
	if (g_atcmd_wsio_fwup_idle)
		xTimerStop(g_atcmd_wsio_fwup_idle, 0);
	_atcmd_wsio_fwup_hold(false);
}

/*
 * The commands (sets and runs, not queries) that write the flash, refused
 * while a session owns it: the SoftAP and its network (saved), the tree's
 * settings, WSIO on / off, fast connect, the max stations, the other
 * firmware download, the user areas.
 */
bool atcmd_wsio_fwup_refuses (const char *cmd)
{
	static const char *const refused[] =
	{
		"WSOFTAP", "WMAXSTA", "WFASTCONN", "WSIO", "WSIOCFG", "FWUPDATE", "SFUSER", "SFSYSUSER",
	};
	int i;

	if (!cmd || !_atcmd_wsio_fwup_owns_flash(g_atcmd_wsio_fwup))
		return false;

	for (i = 0 ; i < (int)(sizeof(refused) / sizeof(refused[0])) ; i++)
	{
		if (!strcmp(cmd, refused[i]))
		{
			_atcmd_wsio_info("fwup: AT+%s refused while the root firmware update owns the flash", cmd);
			return true;
		}
	}

	return false;
}

static const uint8_t *_atcmd_wsio_fwup_slot (void)
{
	return (const uint8_t *)util_fota_fw_addr();
}

static bool _atcmd_wsio_fwup_find (const uint8_t *p, uint32_t len, const char *s)
{
	uint32_t n = strlen(s);
	uint32_t i;

	for (i = 0 ; i + n <= len ; i++)
	{
		if (p[i] == (uint8_t)s[0] && !memcmp(p + i, s, n))
			return true;
	}

	return false;
}

/* the CRC-32 over the staged image and what it is */
static void _atcmd_wsio_fwup_check (atcmd_wsio_fwup_t *f)
{
	const uint8_t *p = _atcmd_wsio_fwup_slot();
	uint32_t max = util_fota_get_max_fw_size();
	uint32_t sp, reset;

	f->crc_found = util_fota_cal_crc((uint8_t *)p, f->size);
	f->check = 0;

	memcpy(&sp, p, 4);
	memcpy(&reset, p + 4, 4);
	if ((sp & ATCMD_WSIO_FWUP_RAM_MASK) == ATCMD_WSIO_FWUP_RAM_BASE && !(sp & 3) &&
			(reset & 1) && reset > ATCMD_WSIO_FWUP_XIP_FW && reset < ATCMD_WSIO_FWUP_XIP_FW + max)
		f->check |= FWUP_CHK_VECTOR;

	/* hif_hspi.c's log: an ATCMD root on the HSPI (a node or a UART root has none) */
	if (_atcmd_wsio_fwup_find(p, f->size, "HSPI_OPEN:"))
		f->check |= FWUP_CHK_ROOT;
	if (_atcmd_wsio_fwup_find(p, f->size, "AT+WSIOFWUP="))
		f->check |= FWUP_CHK_FWUP;

	if (f->crc_found != f->crc)
		f->err = FWUP_E_CRC;
	else if (!(f->check & FWUP_CHK_VECTOR))
		f->err = FWUP_E_IMAGE;
	else
	{
		f->err = FWUP_E_NONE;
		f->state = FWUP_VERIFIED;
		return;
	}

	f->state = FWUP_FAILED;
}

/* ... ,<max size>,"<running crc32>": the running image's (the FW info the boot loader checks) */
static void _atcmd_wsio_fwup_print (void)
{
	atcmd_wsio_fwup_t *f = g_atcmd_wsio_fwup;
	uint32_t run_len = 0, run_crc = 0;

	util_fota_get_current_fw_info(&run_len, &run_crc);

	if (!f)
	{
		ATCMD_MSG_INFO("WSIOFWUP", "0,0,0,\"00000000\",\"00000000\",0,0,%u,\"%08X\",1",
						(unsigned)util_fota_get_max_fw_size(), (unsigned)run_crc);
		return;
	}

	ATCMD_MSG_INFO("WSIOFWUP", "%u,%u,%u,\"%08X\",\"%08X\",%u,%u,%u,\"%08X\",1",
					f->state, (unsigned)f->size, (unsigned)f->written, (unsigned)f->crc,
					(unsigned)f->crc_found, f->check, f->err,
					(unsigned)util_fota_get_max_fw_size(), (unsigned)run_crc);
}

/* a flash call's time (IRQs off) taken into the session's figures */
static void _atcmd_wsio_fwup_busy (atcmd_wsio_fwup_t *f, uint32_t us)
{
	if (us > f->busy_max)
		f->busy_max = us;
	f->busy_sum += us;

	/* the rest of the system's turn: the tick, the MAC, the HIF, every task */
	f->slice += us;
	if (f->slice >= ATCMD_WSIO_FWUP_BUSY_SLICE_US)
	{
		uint32_t ms = (uint32_t)(((uint64_t)f->slice * ATCMD_WSIO_FWUP_REST_PCT / 100 + 999) / 1000);

		f->slice = 0;
		f->rest_sum += ms;
		vTaskDelay(pdMS_TO_TICKS(ms));
	}
}

/*
 * One flash call, timed with the scheduler held around it: the time is the
 * call's own (IRQs off), not a task that ran right after it - the ROM turns
 * the IRQs back on before it returns, and an SAE commit at a station's join
 * (1.5 s on the bench) would be counted. 0, else the call failed.
 */
static int _atcmd_wsio_fwup_flash (atcmd_wsio_fwup_t *f, bool erase, uint32_t off, const uint8_t *data,
									uint32_t len)
{
	uint32_t t0, us;
	int rc;

	vTaskSuspendAll();
	t0 = TSF;
	rc = erase ? util_fota_erase(off, len) : util_fota_write(off, (uint8_t *)data, len);
	us = TSF - t0;
	xTaskResumeAll();

	if (rc == 0)
		_atcmd_wsio_fwup_busy(f, us);

	return rc;
}

/* every 10 %: how far, and the flash's share of the time */
static void _atcmd_wsio_fwup_progress (atcmd_wsio_fwup_t *f)
{
	uint8_t p10 = (uint8_t)((uint64_t)f->written * 10 / f->size);
	uint32_t el;

	if (p10 == f->log_p10)
		return;
	f->log_p10 = p10;

	el = (TSF - f->t_begin) / 1000;
	_atcmd_wsio_info("fwup: %u/%u B in %u ms, flash busy %u ms (max %u us), rests %u ms",
					(unsigned)f->written, (unsigned)f->size, (unsigned)el,
					(unsigned)(f->busy_sum / 1000), (unsigned)f->busy_max,
					(unsigned)f->rest_sum);
}

/*
 * A chunk (protocol ATCMD_WSIO_PROTO_FWUP, the AT task): its sectors erased
 * as it reaches them, then written. NRC_WSIO_OK, else NRC_WSIO_ERR_ARG (the
 * reason in <error>).
 */
int _atcmd_wsio_fwup_chunk (const uint8_t *payload, uint16_t len)
{
	atcmd_wsio_fwup_t *f = g_atcmd_wsio_fwup;
	uint32_t off, n, s;

	if (!f || f->state != FWUP_RECV)
	{
		if (f)
			f->err = FWUP_E_STATE;
		return NRC_WSIO_ERR_ARG;
	}

	_atcmd_wsio_fwup_touch();

	if (len <= 4)
		return NRC_WSIO_ERR_ARG;

	off = ((uint32_t)payload[0] << 24) | ((uint32_t)payload[1] << 16) |
			((uint32_t)payload[2] << 8) | payload[3];
	n = len - 4;
	payload += 4;

	if (off > f->size || n > f->size - off)
	{
		f->err = FWUP_E_RANGE;
		return NRC_WSIO_ERR_ARG;
	}

	if (off != f->written)
	{
		/* the host sent it again (no answer seen): the same bytes are fine */
		if (off + n <= f->written && !memcmp(_atcmd_wsio_fwup_slot() + off, payload, n))
			return NRC_WSIO_OK;

		f->err = FWUP_E_ORDER;
		return NRC_WSIO_ERR_ARG;
	}

	for (s = (off + ATCMD_WSIO_FWUP_SECTOR - 1) & ~(ATCMD_WSIO_FWUP_SECTOR - 1) ;
			s < off + n ; s += ATCMD_WSIO_FWUP_SECTOR)
	{
		uint32_t max = util_fota_get_max_fw_size();

		if (_atcmd_wsio_fwup_flash(f, true, s, NULL,
				max - s < ATCMD_WSIO_FWUP_SECTOR ? max - s : ATCMD_WSIO_FWUP_SECTOR) != 0)
		{
			f->err = FWUP_E_FLASH;
			return NRC_WSIO_ERR_ARG;
		}
	}

	for (s = 0 ; s < n ; s += ATCMD_WSIO_FWUP_PROG_PIECE)
	{
		uint32_t k = n - s < ATCMD_WSIO_FWUP_PROG_PIECE ? n - s : ATCMD_WSIO_FWUP_PROG_PIECE;

		if (_atcmd_wsio_fwup_flash(f, false, off + s, payload + s, k) != 0)
		{
			f->err = FWUP_E_FLASH;
			return NRC_WSIO_ERR_ARG;
		}
	}

	f->written += n;
	_atcmd_wsio_fwup_progress(f);

	if (f->written == f->size)
		_atcmd_wsio_info("fwup: %u B in", (unsigned)f->size);

	return NRC_WSIO_OK;
}

static void _atcmd_wsio_fwup_reboot (TimerHandle_t timer)
{
	/* the FOTA info is set: this marks it ready (again) and resets */
	nrc_fota_update_done();
}

static int _atcmd_wsio_fwup_begin (const char *p_size, const char *p_crc)
{
	char str[ATCMD_STR_SIZE(10)];
	atcmd_wsio_fwup_t *f = g_atcmd_wsio_fwup;
	uint32_t size, crc = 0;
	int i;

	if (atcmd_param_to_uint32(p_size, &size) != 0)
		return ATCMD_ERROR_INVAL;
	if (p_crc[0] == '"')
	{
		if (!atcmd_param_to_str(p_crc, str, sizeof(str)))
			return ATCMD_ERROR_INVAL;
		p_crc = str;
	}
	/* "<crc32>": 1..8 hex digits, 0x optional (atcmd_param_to_hex() wants the 0x) */
	if (p_crc[0] == '0' && (p_crc[1] == 'x' || p_crc[1] == 'X'))
		p_crc += 2;
	for (i = 0 ; p_crc[i] ; i++)
	{
		char c = p_crc[i];

		if (i == 8 || !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
			return ATCMD_ERROR_INVAL;
		crc = (crc << 4) | (uint32_t)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
	}
	/* the boot loader's copy loops for ever on a CRC of 0 (util_fota_update_firmware() refuses it) */
	if (i == 0 || crc == 0 || crc == 0xFFFFFFFF)
		return ATCMD_ERROR_INVAL;

	if (!util_fota_is_support() || size < ATCMD_WSIO_FWUP_MIN_SIZE ||
			size > util_fota_get_max_fw_size())
		return ATCMD_ERROR_INVAL;

	if (f && f->state == FWUP_APPLYING)
		return ATCMD_ERROR_BUSY;

	if (!f)
	{
		f = _atcmd_malloc(sizeof(*f));
		if (!f)
			return ATCMD_ERROR_NOMEM;
		g_atcmd_wsio_fwup = f;
	}

	memset(f, 0, sizeof(*f));
	f->size = size;
	f->crc = crc;

	/* nothing staged may install from here on, the old image nor a part of the new one */
	if (util_fota_erase_info() != 0)
	{
		f->state = FWUP_FAILED;
		f->err = FWUP_E_FLASH;
		_atcmd_wsio_fwup_end();
		return ATCMD_ERROR_FAIL;
	}

	f->state = FWUP_RECV;
	f->t_begin = TSF;
	_atcmd_wsio_fwup_hold(true);
	_atcmd_wsio_fwup_touch();
	_atcmd_wsio_info("fwup: begin %u B crc %08X", (unsigned)size, (unsigned)crc);

	return ATCMD_SUCCESS;
}

static int _atcmd_wsio_fwup_verify (void)
{
	atcmd_wsio_fwup_t *f = g_atcmd_wsio_fwup;

	if (!f || f->state == FWUP_IDLE || f->state == FWUP_APPLYING || f->written != f->size)
	{
		if (f)
			f->err = FWUP_E_STATE;
		return ATCMD_ERROR_FAIL;
	}

	_atcmd_wsio_fwup_check(f);
	_atcmd_wsio_fwup_print();

	if (f->state != FWUP_VERIFIED)
	{
		_atcmd_wsio_fwup_end();
		return ATCMD_ERROR_FAIL;
	}
	_atcmd_wsio_fwup_touch();

	return ATCMD_SUCCESS;
}

static int _atcmd_wsio_fwup_apply (bool force)
{
	atcmd_wsio_fwup_t *f = g_atcmd_wsio_fwup;
	TimerHandle_t timer;

	if (!f || f->state != FWUP_VERIFIED)
	{
		if (f)
			f->err = FWUP_E_STATE;
		return ATCMD_ERROR_FAIL;
	}

	/* the host keeps the root, and its next update, only with both */
	if ((f->check & (FWUP_CHK_ROOT | FWUP_CHK_FWUP)) != (FWUP_CHK_ROOT | FWUP_CHK_FWUP) && !force)
	{
		f->err = FWUP_E_NOT_ROOT;
		return ATCMD_ERROR_FAIL;
	}

	/* the flash as it is now, not as it was at the VERIFY */
	_atcmd_wsio_fwup_check(f);
	if (f->state != FWUP_VERIFIED)
	{
		_atcmd_wsio_fwup_end();
		return ATCMD_ERROR_FAIL;
	}

	/* the records that waited go to flash first: the reboot restores the stations from them */
	_atcmd_wsio_fwup_end();

	if (util_fota_set_info(f->size, f->crc) != 0 || util_fota_set_ready(true) != 0)
	{
		util_fota_erase_info();
		f->state = FWUP_FAILED;
		f->err = FWUP_E_FLASH;
		return ATCMD_ERROR_FAIL;
	}

	f->state = FWUP_APPLYING;
	_atcmd_wsio_info("fwup: apply %u B crc %08X, rebooting", (unsigned)f->size, (unsigned)f->crc);

	/* the reboot after the OK; without a timer, now */
	timer = xTimerCreate("fwup", pdMS_TO_TICKS(ATCMD_WSIO_FWUP_REBOOT_MS), pdFALSE, NULL,
						_atcmd_wsio_fwup_reboot);
	if (!timer || xTimerStart(timer, 0) != pdPASS)
	{
		_atcmd_wsio_fwup_print();
		nrc_fota_update_done();
	}

	return ATCMD_SUCCESS;
}

static int _atcmd_wsio_fwup_abort (void)
{
	atcmd_wsio_fwup_t *f = g_atcmd_wsio_fwup;

	if (f && f->state == FWUP_APPLYING)
		return ATCMD_ERROR_BUSY;

	if (f)
	{
		/* a verified image is not installed by a later reset either */
		util_fota_erase_info();
		memset(f, 0, sizeof(*f));		/* kept: FWUP_IDLE */
		_atcmd_wsio_info("fwup: aborted");
	}
	_atcmd_wsio_fwup_end();

	return ATCMD_SUCCESS;
}

int _atcmd_wsio_fwup_get (int argc, char *argv[])
{
	if (argc != 0)
		return ATCMD_ERROR_INVAL;

	_atcmd_wsio_fwup_print();

	return ATCMD_SUCCESS;
}

int _atcmd_wsio_fwup_set (int argc, char *argv[])
{
	char op[ATCMD_STR_SIZE(8)];

	if (argc == 0)
	{
		ATCMD_MSG_HELP("AT+WSIOFWUP=\"BEGIN\",<size>,\"<crc32>\"|\"VERIFY\"|\"APPLY\"[,<force>]|\"ABORT\"");
		return ATCMD_SUCCESS;
	}

	if (!atcmd_param_to_str(argv[0], op, sizeof(op)))
		return ATCMD_ERROR_INVAL;

	if (!strcmp(op, "BEGIN") && argc == 3)
		return _atcmd_wsio_fwup_begin(argv[1], argv[2]);
	if (!strcmp(op, "VERIFY") && argc == 1)
		return _atcmd_wsio_fwup_verify();
	if (!strcmp(op, "APPLY") && (argc == 1 || argc == 2))
		return _atcmd_wsio_fwup_apply(argc == 2 && atoi(argv[1]) == 1);
	if (!strcmp(op, "ABORT") && argc == 1)
		return _atcmd_wsio_fwup_abort();

	return ATCMD_ERROR_INVAL;
}

#endif /* CONFIG_ATCMD_WSIO */
