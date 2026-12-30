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
 */

/*
 * sample_wsio_tree test build (multi_role_fwid.h): the firmware
 * identity, the board number, the reset cause.
 */

#include "nrc_sdk.h"
#include "FreeRTOS.h"
#include "task.h"
#include "timers.h"
#if defined(SUPPORT_NVS_FLASH)
#include "nvs.h"
#endif
#include "drv_pmc.h"		/* drv_get_boot_reason() */
#include "hal_sflash.h"		/* nrc_sf_get_etag_id() */
#include "build_ver.h"		/* VERSION_BUILD: the git short hash of the build */

#include "multi_role_fwid.h"

/* fast connect: remove false = an erase failed (a record is left, marked
 * not to be restored) or, fast connect not in use at this boot, its volume
 * did not mount and the records were not checked (the erase is made whether
 * or not fast connect is in use: system_modem_api_remove_fc()); without it
 * the stub's false = nothing to clear */
#if defined(INCLUDE_FAST_CONNECT)
#define MR_FC_NOT_CLEARED "NOT cleared (an erase failed or not checked)"
#if defined(SUPPORT_NVS_FLASH)
#include "nvs_fc_norestore.h"	/* NVS_FC_NORESTORE_KEY: the firmware's do-not-restore mark */
#endif
#else
#define MR_FC_NOT_CLEARED "not cleared (none?)"
#endif
/* the tree service's acked root (NRC_WSIO_TREE_NVS_KEY_ACKROOT: the
 * root's DA), kept by a clean whose fast connect erase failed */
#define MR_NVS_ACKROOT		"wsio_ackroot"
#define MR_NVS_ACKROOT_LEN	6

/*
 * The identity, behind a marker: the root finds the identity of an image
 * it loads for FOTA by this marker (api_canopy_fota_tx.c), so the marker must
 * appear in an image exactly here - the searcher builds its key at run
 * time instead of holding the string.
 */
#define MR_FWID_MARK		"\001CANOPY-FWID:"
#define MR_FWID_STR_(x)	#x
#define MR_FWID_STR(x)	MR_FWID_STR_(x)
#if defined(VERSION_DESCRIPTION)
#define MR_FWID_DESC	"-" VERSION_DESCRIPTION
#else
#define MR_FWID_DESC	""
#endif
static const char s_fwid[] __attribute__((used)) =
	MR_FWID_MARK MR_FWID_STR(VERSION_MAJOR) "." MR_FWID_STR(VERSION_MINOR) "."
	MR_FWID_STR(VERSION_REVISION) MR_FWID_DESC "-" VERSION_BUILD;

_Static_assert(sizeof(s_fwid) - (sizeof(MR_FWID_MARK) - 1) <= MR_FWID_MAX,
	       "the firmware identity is longer than MR_FWID_MAX - 1");

const char *multi_role_fw_id(void)
{
	return s_fwid + sizeof(MR_FWID_MARK) - 1;
}

static int32_t s_epd_no = -1;	/* cached NVS epd_no, -1: not read yet */

uint16_t multi_role_epd_no(void)
{
#if defined(SUPPORT_NVS_FLASH)
	if (s_epd_no < 0) {
		nvs_handle_t h;
		uint16_t v = 0;

		if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) == NVS_OK) {
			if (nvs_get_u16(h, MR_NVS_EPD_NO, &v) != NVS_OK)
				v = 0;
			nvs_close(h);
		}
		s_epd_no = v;
	}
	return (uint16_t)s_epd_no;
#else
	return 0;
#endif
}

nrc_err_t multi_role_epd_no_set(uint16_t n)
{
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h;
	nvs_err_t e;

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK)
		return NRC_FAIL;
	e = n ? nvs_set_u16(h, MR_NVS_EPD_NO, n) : nvs_erase_key(h, MR_NVS_EPD_NO);
	if (e == NVS_OK || (!n && e == NVS_ERR_NVS_NOT_FOUND))
		e = nvs_commit(h);
	nvs_close(h);
	if (e != NVS_OK)
		return NRC_FAIL;
	s_epd_no = n;
	return NRC_SUCCESS;
#else
	(void)n;
	return NRC_FAIL;
#endif
}

uint16_t multi_role_board_no(void)
{
	uint16_t n = multi_role_epd_no(), etag;

	if (n)
		return n;
	/* an unprogrammed e-tag ID reads as 0xFFFF */
	etag = nrc_sf_get_etag_id();
	return etag == 0xFFFF ? 0 : etag;
}

uint8_t multi_role_reset_reason(void)
{
	return drv_get_boot_reason();
}

/* ---- clean boot ------------------------------------------------------------ */

#define TAG			"[MR] "

#if defined(SUPPORT_NVS_FLASH)
enum fw_ver_state {
	FW_VER_ABSENT,	/* never ran a test firmware: first install */
	FW_VER_OTHER,	/* another test firmware's identity: upgrade/FOTA */
	FW_VER_OURS,
};

/* NVS fw_ver against this image's identity */
static enum fw_ver_state fw_ver_state(void)
{
	char v[MR_FWID_MAX];
	size_t n = sizeof(v);
	nvs_handle_t h;
	nvs_err_t e;
	enum fw_ver_state s;

	/* no namespace yet: nothing written, so no fw_ver either */
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h) != NVS_OK)
		return FW_VER_ABSENT;
	e = nvs_get_str(h, MR_NVS_FW_VER, v, &n);
	if (e == NVS_OK)
		s = !strcmp(v, multi_role_fw_id()) ? FW_VER_OURS : FW_VER_OTHER;
	else	/* present but unreadable (too long...) counts as another's */
		s = e == NVS_ERR_NVS_NOT_FOUND ? FW_VER_ABSENT : FW_VER_OTHER;
	nvs_close(h);
	return s;
}

static bool fw_ver_is_ours(void)
{
	return fw_ver_state() == FW_VER_OURS;
}

/*
 * "fc clear" + "nvs erase", then fw_ver. keep (upgrade, ctrl/console clean):
 * system_role, epd_no, the uplink counters' totals, the boot count, the
 * roam thresholds (sc_sig_min / sc_sig_margin / sc_dead) and the root's FOTA session
 * summary survive the erase;
 * !keep (first install): nothing does - a stale role from an older firmware
 * must not make the board a root or a station, so it comes up as relay.
 * Either way, when the fast connect erase failed or could not check the
 * records (fc false: a record may be left), the two keys that keep a left
 * record from doing harm survive the erase as they are: the do-not-restore
 * mark (fc_norestore, set by the firmware for a STA record that may be left:
 * the next fast connect boot does not restore it and erases it again) and
 * the root that acked this node (wsio_ackroot: a restore it does not catch
 * still gets the 300 s rule). Existing keys only, nothing new is written.
 * true: fw_ver reads back as this image's.
 */
static bool clean_procedure(bool keep)
{
	char role[16];
	size_t rl = sizeof(role), sl = 0;
	uint16_t epd = 0;
	uint32_t roams = 0, recon = 0, boots = 0;
	int8_t sig_min = 0, sig_margin = 0, dead = 0;
	bool has_role = false, has_epd = false, fc, sum_kept = false;
	bool has_roams = false, has_recon = false, cnt_kept = true;
	bool has_boots = false, has_smin = false, has_smar = false, has_dead = false;
	bool has_nr = false, has_ack = false, nets_kept = true;
	uint8_t ackroot[MR_NVS_ACKROOT_LEN], nr = 0;
	size_t al = sizeof(ackroot);
	const char *nets;
	void *sum = NULL;
	nvs_handle_t h;
	nvs_err_t e;

	memset(role, 0, sizeof(role));
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK) {
		nrc_usr_print(TAG "clean: NVS open failed\n");
		return false;
	}
	if (keep) {
		has_role = nvs_get_str(h, MR_NVS_SYSTEM_ROLE, role, &rl) == NVS_OK;
		has_epd = nvs_get_u16(h, MR_NVS_EPD_NO, &epd) == NVS_OK;
		has_roams = nvs_get_u32(h, MR_NVS_ROAMS, &roams) == NVS_OK;
		has_recon = nvs_get_u32(h, MR_NVS_RECONN, &recon) == NVS_OK;
		/* the field's roam tuning (CTRL SIGMIN) and the boot count outlive a FOTA */
		has_boots = nvs_get_u32(h, MR_NVS_BOOTS, &boots) == NVS_OK;
		has_smin = nvs_get_i8(h, NVS_SC_SIG_MIN, &sig_min) == NVS_OK;
		has_smar = nvs_get_i8(h, NVS_SC_SIG_MARGIN, &sig_margin) == NVS_OK;
		has_dead = nvs_get_i8(h, NVS_SC_DEADBAND, &dead) == NVS_OK;
		/* the root's "apply all" summary: this clean boot is that install's */
		if (nvs_get_blob(h, MR_NVS_FOTA_SUM, NULL, &sl) == NVS_OK && sl) {
			sum = pvPortMalloc(sl);
			if (sum && nvs_get_blob(h, MR_NVS_FOTA_SUM, sum, &sl) != NVS_OK) {
				vPortFree(sum);
				sum = NULL;
			}
		}
	}
	nvs_close(h);

	fc = system_modem_api_remove_fc();

	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK) {
		nrc_usr_print(TAG "clean: NVS open failed\n");
		if (sum)
			vPortFree(sum);
		return false;
	}
#if defined(INCLUDE_FAST_CONNECT)
	if (!fc) {	/* a record may be left: its safety nets stay (above) */
		has_nr = nvs_get_u8(h, NVS_FC_NORESTORE_KEY, &nr) == NVS_OK && nr;
		has_ack = nvs_get_blob(h, MR_NVS_ACKROOT, ackroot, &al) == NVS_OK && al == sizeof(ackroot);
	}
#endif
	e = nvs_erase_all(h);
	/* the two written back also when the erase failed: a partial erase may
	 * have removed them already */
	if (has_nr)
		nets_kept = nvs_set_u8(h, NVS_FC_NORESTORE_KEY, 1) == NVS_OK;
	if (has_ack)
		nets_kept = nvs_set_blob(h, MR_NVS_ACKROOT, ackroot, sizeof(ackroot)) == NVS_OK && nets_kept;
	if (e == NVS_OK && has_role)
		e = nvs_set_str(h, MR_NVS_SYSTEM_ROLE, role);
	if (e == NVS_OK && has_epd)
		e = nvs_set_u16(h, MR_NVS_EPD_NO, epd);
	/* the summary and the counters are informational: their write failing
	 * fails nothing */
	if (e == NVS_OK && sum)
		sum_kept = nvs_set_blob(h, MR_NVS_FOTA_SUM, sum, sl) == NVS_OK;
	if (e == NVS_OK && has_roams)
		cnt_kept = nvs_set_u32(h, MR_NVS_ROAMS, roams) == NVS_OK;
	if (e == NVS_OK && has_recon)
		cnt_kept = nvs_set_u32(h, MR_NVS_RECONN, recon) == NVS_OK && cnt_kept;
	if (e == NVS_OK && has_boots)
		cnt_kept = nvs_set_u32(h, MR_NVS_BOOTS, boots) == NVS_OK && cnt_kept;
	if (e == NVS_OK && has_smin)
		cnt_kept = nvs_set_i8(h, NVS_SC_SIG_MIN, sig_min) == NVS_OK && cnt_kept;
	if (e == NVS_OK && has_smar)
		cnt_kept = nvs_set_i8(h, NVS_SC_SIG_MARGIN, sig_margin) == NVS_OK && cnt_kept;
	if (e == NVS_OK && has_dead)
		cnt_kept = nvs_set_i8(h, NVS_SC_DEADBAND, dead) == NVS_OK && cnt_kept;
	if (e == NVS_OK)
		e = nvs_set_str(h, MR_NVS_FW_VER, multi_role_fw_id());
	if (e == NVS_OK)
		e = nvs_commit(h);
	nvs_close(h);
	s_epd_no = has_epd ? epd : 0;
	nets = !has_nr && !has_ack ? "" : !nets_kept ? " (fc_norestore / wsio_ackroot NOT kept)" :
	       has_nr && has_ack ? " (fc_norestore and wsio_ackroot kept)" :
	       has_nr ? " (fc_norestore kept)" : " (wsio_ackroot kept)";
	if (keep)
		nrc_usr_print(TAG "clean boot (upgrade: kept system_role %s, epd_no %u, "
			      "roams %u reconnects %u boots %u sig_min %d margin %d dead %d%s%s): "
			      "fast connect %s%s, NVS erased%s\n",
			      has_role ? role : "(none)", has_epd ? epd : 0, (unsigned)roams,
			      (unsigned)recon, (unsigned)boots, sig_min, sig_margin,
			      has_dead ? dead : -1, cnt_kept ? "" : " NOT kept",
			      !sum ? "" : sum_kept ? ", fota summary" :
			      ", fota summary NOT kept", fc ? "cleared" : MR_FC_NOT_CLEARED, nets,
			      e == NVS_OK ? "" : " (a write failed)");
	else
		nrc_usr_print(TAG "clean boot (first install: factory, nothing kept): "
			      "fast connect %s%s, NVS erased%s\n", fc ? "cleared" : MR_FC_NOT_CLEARED, nets,
			      e == NVS_OK ? "" : " (a write failed)");
	if (sum)
		vPortFree(sum);
	return e == NVS_OK && fw_ver_is_ours();
}
#endif /* SUPPORT_NVS_FLASH */

void multi_role_clean_boot_check(void)
{
#if defined(SUPPORT_NVS_FLASH)
	enum fw_ver_state s = fw_ver_state();

	if (s == FW_VER_OURS)
		return;
	nrc_usr_print(TAG "new firmware %s (NVS fw_ver %s): clean boot\n", multi_role_fw_id(),
		      s == FW_VER_ABSENT ? "missing" : "differs");
	if (!clean_procedure(s == FW_VER_OTHER)) {
		/* never a reboot loop: fw_ver would differ again next boot */
		nrc_usr_print(TAG "clean boot: fw_ver not saved, going on without the reboot\n");
		return;
	}
	nrc_usr_print(TAG "new firmware %s: clean boot done, rebooting\n", multi_role_fw_id());
	vTaskDelay(pdMS_TO_TICKS(300));	/* the log line out */
	nrc_sw_reset();
#endif
}

static TimerHandle_t s_reboot_tmr;
/* a ctrl / console clean done: MR_CLEAN_* */
enum { MR_CLEAN_NONE = 0, MR_CLEAN_ONLY, MR_CLEAN_REBOOT };
static uint8_t s_clean;

static void reboot_tmr_cb(TimerHandle_t t)
{
	(void)t;
	nrc_usr_print(TAG "rebooting\n");
	nrc_sw_reset();
}

static void reboot_arm(const char *why, uint32_t delay_ms)
{
	if (!delay_ms)
		delay_ms = 1;
	multi_role_link_cnt_flush();
	nrc_usr_print(TAG "reboot in %u ms (%s)\n", (unsigned)delay_ms, why);
	if (!s_reboot_tmr)
		s_reboot_tmr = xTimerCreate("mr_reboot", pdMS_TO_TICKS(delay_ms), pdFALSE, NULL,
					    reboot_tmr_cb);
	else
		xTimerChangePeriod(s_reboot_tmr, pdMS_TO_TICKS(delay_ms), 0);
	if (!s_reboot_tmr || xTimerStart(s_reboot_tmr, 0) != pdPASS) {
		vTaskDelay(pdMS_TO_TICKS(delay_ms));
		nrc_sw_reset();
	}
}

void multi_role_reboot_later(const char *why, uint32_t delay_ms)
{
	reboot_arm(why, delay_ms);
}

/* on the caller's task (the mr_wsio task for a CTRL): it blocks for
 * delay_ms - the answer leaves - and the procedure, then the board resets */
void multi_role_clean_and_reboot(const char *why, uint32_t delay_ms)
{
	if (s_clean == MR_CLEAN_REBOOT)
		return;
	s_clean = MR_CLEAN_REBOOT;
	nrc_usr_print(TAG "clean and reboot in %u ms (%s)\n", (unsigned)delay_ms, why);
	vTaskDelay(pdMS_TO_TICKS(delay_ms));
	multi_role_link_cnt_flush();	/* the procedure keeps what NVS holds */
#if defined(SUPPORT_NVS_FLASH)
	(void)clean_procedure(true);	/* ctrl/console clean: keep like an upgrade */
#endif
	nrc_usr_print(TAG "rebooting\n");
	vTaskDelay(pdMS_TO_TICKS(300));
	nrc_sw_reset();
}

/*
 * The same procedure without the reboot (CTRL "clean noreboot"): a tree is
 * cleaned node by node while it stays up - every node keeps its links, so
 * the CTRLs and the ACKs still get through - and the next power-up (the
 * whole sector at once) is everyone's first boot. Until then nothing
 * writes the erased state again: the fast connect records are sealed
 * (nrc_wifi_fast_connect_seal()), and with them the uplink record and Smart
 * Connection's saved path; the kept keys (the counters, sig_min...) are
 * kept as by the procedure. Sealed before the erase, so nothing is written
 * in between. Any reboot ends it: that boot finds nothing and is the first
 * boot itself.
 */
void multi_role_clean_only(const char *why, uint32_t delay_ms)
{
	bool ok = true;

	if (s_clean != MR_CLEAN_NONE) {
		nrc_usr_print(TAG "clean (no reboot, %s): %s\n", why, s_clean == MR_CLEAN_ONLY ?
			      "done already, waiting for the power cycle" :
			      "a clean and reboot is under way, it goes on");
		return;
	}
	nrc_usr_print(TAG "clean (no reboot) in %u ms (%s)\n", (unsigned)delay_ms, why);
	vTaskDelay(pdMS_TO_TICKS(delay_ms));
	multi_role_link_cnt_flush();	/* the procedure keeps what NVS holds */
	nrc_wifi_fast_connect_seal();
#if defined(SUPPORT_NVS_FLASH)
	ok = clean_procedure(true);
#endif
	s_clean = MR_CLEAN_ONLY;
	nrc_usr_print(TAG "clean done%s, no reboot: fast connect and the uplink record stay "
		      "erased until the next boot - power cycle now\n", ok ? "" : " (a write failed)");
}
