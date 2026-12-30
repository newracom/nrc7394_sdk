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
 * sample_wsio_tree (docs/wsio.md): what the sample adds on top of
 * the WSIO application layer - the firmware identity, the board number, the
 * EPD status display (multi_role_epd.c).
 */

#ifndef __MULTI_ROLE_FWID_H__
#define __MULTI_ROLE_FWID_H__

#include "nrc_sdk.h"
#include "wsio_node.h"		/* wsio_role.h, wifi_config.h */

/* NVS keys of the test build */
#define MR_NVS_EPD_NO		"epd_no"	/* u16, the board number (0: none) */

/* the firmware identity: "<SDK version>-<build>", e.g. "1.3.7-rc1.c72-1a2b3c4"
 * (system/build_ver.h: VERSION_MAJOR.MINOR.REVISION, VERSION_DESCRIPTION,
 * VERSION_BUILD); at most MR_FWID_MAX - 1 characters */
#define MR_FWID_MAX		24
const char *multi_role_fw_id(void);

/* the board number shown on the EPD and reported to the root: NVS epd_no,
 * or the flash's e-tag ID when epd_no is not set (0: neither) */
uint16_t multi_role_board_no(void);
/* NVS epd_no alone (0: not set) */
uint16_t multi_role_epd_no(void);
/* set NVS epd_no (0 deletes it); NRC_SUCCESS / NRC_FAIL */
nrc_err_t multi_role_epd_no_set(uint16_t n);

/* this boot's reset cause, the PMC boot reason bits (BR_* of system.h:
 * 0x01 power-on, 0x02 watchdog, 0x10 CM3 system reset (software), ...) */
uint8_t multi_role_reset_reason(void);

/* ---- clean boot after a new firmware ---------------------------------------
 * NVS fw_ver holds the identity of the firmware that last ran. At boot,
 * before the role starts (multi_role_wsio.c): when it is missing or not
 * this image's, the clean procedure runs - system_role, epd_no and the
 * root's FOTA session summary are kept, the fast connect records go ("fc
 * clear"), NVS is erased ("nvs erase"), the kept keys and fw_ver are written
 * back - and the board reboots once. No loop: the reboot is skipped (and
 * logged) when fw_ver does not read back as this image's. */
#define MR_NVS_FW_VER		"fw_ver"	/* string, multi_role_fw_id() */
#define MR_NVS_SYSTEM_ROLE	"system_role"	/* the vendor's role key */
/* blob: the root's "apply all" session summary (the SDK sender's,
 * NRC_CANOPY_FOTA_TX_NVS_SUM), saved before it installs the image - whose
 * clean boot must keep it */
#define MR_NVS_FOTA_SUM		"fota_sum"
/* u32 each: a relay's or leaf's uplink roams and re-attaches over all its
 * boots (multi_role_report.c); kept like system_role, gone on a first install */
#define MR_NVS_ROAMS		"sc_roams"
#define MR_NVS_RECONN		"sc_recon"
/* u32: the boot count (multi_role_report.c); kept like the counters */
#define MR_NVS_BOOTS		"sc_boots"
void multi_role_clean_boot_check(void);
/* the clean procedure now, then a reboot after delay_ms (CTRL "clean"; the
 * caller has answered first); why goes to the log */
void multi_role_clean_and_reboot(const char *why, uint32_t delay_ms);
/* the clean procedure after delay_ms, no reboot (CTRL "clean noreboot"):
 * what it erased stays erased until the next boot (a power cycle) */
void multi_role_clean_only(const char *why, uint32_t delay_ms);
/* a reboot after delay_ms (CTRL "reboot", FOTA apply), from a one-shot timer */
void multi_role_reboot_later(const char *why, uint32_t delay_ms);

/* the uplink counters are v1.3's (multi_role_wsio_app_i.h, multi_role_report.c);
 * a reboot is next: the totals to NVS now if they changed (any task; no-op
 * on the root) */
void multi_role_link_cnt_flush(void);

/* ---- EPD status display (multi_role_epd.c) -------------------------------- */

/* start the display task (idempotent; no-op in a build without EPAPER) */
void multi_role_epd_start(void);
/* something shown changed: redraw once it is stable (debounced) */
void multi_role_epd_kick(void);
/* the "find me" mark on (until off or MR_EPD_FIND_MS) / off */
void multi_role_epd_find(bool on);
/* "smartconn epd": the display's state on the console */
void multi_role_epd_print(void);

#endif /* __MULTI_ROLE_FWID_H__ */
