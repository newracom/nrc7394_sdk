/*
 * Copyright (c) 2026 Newracom, Inc.
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * Fast connect's part that runs from flash (XIP): driver_nrc_ps.c runs from
 * RAM (cm3_common_runram.ld), this object does not - the probe after a
 * restore is a timer, nothing in it needs RAM speed.
 */

#include "system_common.h"
#include "system_modem_api.h"
#include "utils/includes.h"
#include "utils/common.h"
#include "utils/eloop.h"
#include "driver_nrc.h"

#if defined(INCLUDE_FAST_CONNECT)
#define TAG "wpa_ps: "

/*
 * Fast connect restores the association locally, but the AP may have dropped
 * this STA meanwhile (BSS max idle expiry while it was off). Its LMAC drops
 * protected data from an unknown TA without a word, so only an unprotected
 * Null makes it deauth us - and the periodic keep-alive sends the first one
 * a whole BSS max idle later. One soon after the restore turns a stale
 * association into a normal join.
 *
 * The first FC_PROBE_DELAY_MS after the restore, in this STA's 100 ms slot
 * of the second after it (its MAC), then FC_PROBE_REPEAT more
 * FC_PROBE_REPEAT_MS + the slot apart: a tree back from a power cut restores together,
 * and a Null lost in that crowd leaves an STA the AP forgot stale until its
 * next keep-alive (~90 s). The driver gets no TX status for it, so the
 * repeats go anyway: an AP that knows us just ACKs, the deauth of one that
 * does not ends them (associated false).
 */
#if defined(INCLUDE_AP_MANY_STA)
/*
 * Measured (e3k, a relay node in slot 6 against a root restarted with its
 * records cleared): first Null 1.6 s after the restore's association, the
 * root's deauthentication 60-91 ms after it (n=5), the next Nulls 2.6 s
 * apart. With WPA3-SAE the relay SoftAP's start keeps this task busy
 * ~3.5 s: the second Null went 1.2 s late and the SA Query ended 5.4 s
 * after the association (n=3).
 */
#define FC_PROBE_DELAY_MS	1000
#define FC_PROBE_SLOT_MS	100
#define FC_PROBE_SLOTS		10
#else
/*
 * The 65-station base: no many-station parent with a crowd of stations
 * restoring at once, and a STA here may deep-sleep right after its restore
 * (a PS application asks for it as soon as the restored address is up). The
 * AP's deauth for a Null comes within tens of ms, but one that comes while
 * the STA sleeps is lost (the ucode looks at beacons only): the first probe
 * goes at the restore's association, without the per-MAC slot, and the
 * station's first sleep waits for the answers to it and to the next
 * (system_modem_api_fc_sleep_hold()).
 */
#define FC_PROBE_DELAY_MS	0
#define FC_PROBE_SLOT_MS	100
#define FC_PROBE_SLOTS		1
#endif
#define FC_PROBE_REPEAT		2
#define FC_PROBE_REPEAT_MS	2000

static uint8_t s_fc_probe_left[2];	/* per vif: repeats still to send */

static void fc_probe_arm(struct nrc_wpa_if *intf, uint32_t ms);

static void fc_probe_keep_alive(void *eloop_data, void *user_ctx)
{
	struct nrc_wpa_if *intf = (struct nrc_wpa_if *)user_ctx;

	if (!intf->associated)
		return;
#if defined(INCLUDE_TWT_SUPPORT)
	/* as keep_alive_timeout(): TWT owns keep-alive while active */
	if (system_modem_api_twt_get_active())
		return;
#endif
	CPA(TAG "%d fc probe\n", intf->vif_id);
	nrc_send_keep_alive(intf);
	/* the first sleep waits for the answers to the first two: one gone late
	 * moves that out (system_modem_api_fc_probe_due()) */
	if (intf->vif_id == 0 && s_fc_probe_left[0] + 2 > FC_PROBE_REPEAT)
		system_modem_api_fc_probe_due(0, s_fc_probe_left[0] == FC_PROBE_REPEAT ?
			FC_PROBE_REPEAT_MS + (uint32_t)((intf->addr[4] ^ intf->addr[5]) % FC_PROBE_SLOTS) *
			FC_PROBE_SLOT_MS : 0, false);
	if (intf->vif_id >= 0 && intf->vif_id < 2 && s_fc_probe_left[intf->vif_id]) {
		s_fc_probe_left[intf->vif_id]--;
		fc_probe_arm(intf, FC_PROBE_REPEAT_MS);
	}
}

/* the next probe ms from now, in this STA's slot */
static void fc_probe_arm(struct nrc_wpa_if *intf, uint32_t ms)
{
	ms += (uint32_t)((intf->addr[4] ^ intf->addr[5]) % FC_PROBE_SLOTS) * FC_PROBE_SLOT_MS;
	eloop_cancel_timeout(fc_probe_keep_alive, NULL, intf);
	eloop_register_timeout(ms / 1000u, (ms % 1000u) * 1000u, fc_probe_keep_alive, NULL, intf);
}

void nrc_fc_probe_start(struct nrc_wpa_if *intf)
{
	if (intf->vif_id >= 0 && intf->vif_id < 2)
		s_fc_probe_left[intf->vif_id] = FC_PROBE_REPEAT;
	/* the first sleep waits for the answers to this probe and the next
	 * (system_modem_api_fc_sleep_hold()) */
	system_modem_api_fc_probe_due(intf->vif_id, FC_PROBE_DELAY_MS + FC_PROBE_REPEAT_MS +
		2 * (uint32_t)((intf->addr[4] ^ intf->addr[5]) % FC_PROBE_SLOTS) * FC_PROBE_SLOT_MS, true);
	fc_probe_arm(intf, FC_PROBE_DELAY_MS);
}
#endif /* INCLUDE_FAST_CONNECT */
