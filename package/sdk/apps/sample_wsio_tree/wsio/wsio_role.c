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

/* The role of a WSIO tree node in NVS (wsio_role.h). */

#include "nrc_sdk.h"
#include "wsio_role.h"
#if defined(SUPPORT_NVS_FLASH)
#include "nvs.h"
#endif

int wsio_role_cur = -1;

const char *wsio_role_name(int role)
{
	switch (role) {
	case WSIO_ROLE_SOFTAP:  return "softap";
	case WSIO_ROLE_STATION: return "station";
	case WSIO_ROLE_RELAY:   return "relay";
	default:                return "?";
	}
}

int wsio_role_parse(const char *s)
{
	if (!s)
		return -1;
	if (!strcmp(s, "softap") || !strcmp(s, "root") || !strcmp(s, "0"))
		return WSIO_ROLE_SOFTAP;
	if (!strcmp(s, "station") || !strcmp(s, "leaf") || !strcmp(s, "sta") || !strcmp(s, "1"))
		return WSIO_ROLE_STATION;
	if (!strcmp(s, "relay") || !strcmp(s, "2"))
		return WSIO_ROLE_RELAY;
	return -1;
}

int wsio_role_load(wsio_role_key_t key, int dflt)
{
	return wsio_role_load_checked(key, dflt, NULL);
}

int wsio_role_load_checked(wsio_role_key_t key, int dflt, bool *read_error)
{
	int role = dflt;
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h = 0;
	nvs_err_t err;

	if (read_error)
		*read_error = false;
	err = nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READONLY, &h);
	if (err != NVS_OK) {
		/* no namespace yet: nothing saved, not an error */
		if (read_error && err != NVS_ERR_NVS_NOT_FOUND)
			*read_error = true;
		return role;
	}
	if (key == WSIO_ROLE_KEY_WSIO_ROLE) {
		uint8_t v = 0;

		err = nvs_get_u8(h, NVS_WSIO_ROLE, &v);
		if (err == NVS_OK && v <= WSIO_ROLE_MAX)
			role = v;
	} else {
		char v[16] = {0};
		size_t len = sizeof(v);
		int r;

		/* the names only, as they are saved (here and by the lwIP build) */
		err = nvs_get_str(h, NVS_SYSTEM_ROLE, v, &len);
		if (err == NVS_OK) {
			for (r = WSIO_ROLE_SOFTAP; r <= WSIO_ROLE_MAX; r++) {
				if (!strcmp(v, wsio_role_name(r))) {
					role = r;
					break;
				}
			}
		}
	}
	nvs_close(h);
	if (read_error && err != NVS_OK && err != NVS_ERR_NVS_NOT_FOUND)
		*read_error = true;
#else
	(void)key;
	if (read_error)
		*read_error = false;
#endif
	return role;
}

int wsio_role_save(wsio_role_key_t key, int role)
{
#if defined(SUPPORT_NVS_FLASH)
	nvs_handle_t h = 0;
	bool ok;

	if (role < WSIO_ROLE_SOFTAP || role > WSIO_ROLE_MAX)
		return -2;
	if (nvs_open(NVS_DEFAULT_NAMESPACE, NVS_READWRITE, &h) != NVS_OK) {
		if (h)
			nvs_close(h);
		return -1;
	}
	if (key == WSIO_ROLE_KEY_WSIO_ROLE)
		ok = nvs_set_u8(h, NVS_WSIO_ROLE, (uint8_t)role) == NVS_OK;
	else
		ok = nvs_set_str(h, NVS_SYSTEM_ROLE, wsio_role_name(role)) == NVS_OK;
	if (!ok || nvs_commit(h) != NVS_OK) {
		nvs_close(h);
		return -1;
	}
	nvs_close(h);
	return 0;
#else
	(void)key;
	(void)role;
	return -3;
#endif
}

bool wsio_role_uplink_up(void)
{
	int sta = wsio_role_cur_sta_vif();

	return sta >= 0 && nrc_wifi_get_state(sta) == WIFI_STATE_CONNECTED;
}
