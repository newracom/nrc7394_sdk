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
 * Fast connect's internal "do not restore" mark: an STA record erase
 * failed, the next cold boot does not restore it and erases it again. Not
 * a user setting. The functions are in the NVS library (nvs_api.cpp, fast
 * connect builds), so every application with NVS keeps the mark; the
 * firmware (system/system_modem_api.c) has weak no-ops for an application
 * without NVS. This header is the one both sides use.
 */
#ifndef NVS_FC_NORESTORE_H
#define NVS_FC_NORESTORE_H

#include <stdbool.h>

/* the NVS key (u8 1), in NVS_DEFAULT_NAMESPACE */
#define NVS_FC_NORESTORE_KEY "fc_norestore"

#ifdef __cplusplus
extern "C" {
#endif

/* 1 set, 0 not set (no key, no namespace), -1 NVS could not be read,
 * -2 no NVS in the image (the firmware's weak one) */
int nrc_get_nvs_fc_norestore(void);
/* true when NVS holds the new state */
bool nrc_set_nvs_fc_norestore(bool set);

#ifdef __cplusplus
}
#endif

/*
 * The link guard. The real functions above exist only where NVS is built
 * with fast connect; NVS built without it, linked with a fast connect
 * library (libModem, libModemManySTA), would leave the weak no-ops in place
 * and the mark silently off. Each side marks itself with an absolute
 * symbol (no byte in any image): the firmware built with fast connect
 * (system_modem_api.c), NVS built with it (nvs_api.cpp). The linker
 * scripts (system/nrc7394/cm3_common*.ld) assert that an image with the
 * first and with NVS (nvs_open) has the second, and stop the link
 * otherwise. Builds without fast connect carry neither: their objects and
 * images do not change.
 */
#define NVS_FC_MARK_LIB()	__asm__(".globl nrc_fc_lib_has_fast_connect\n" \
				".set nrc_fc_lib_has_fast_connect, 1\n")
#define NVS_FC_MARK_NVS()	__asm__(".globl nrc_fc_nvs_has_fast_connect\n" \
				".set nrc_fc_nvs_has_fast_connect, 1\n")

#endif /* NVS_FC_NORESTORE_H */
