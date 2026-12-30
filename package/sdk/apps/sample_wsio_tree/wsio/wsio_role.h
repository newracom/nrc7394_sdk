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
 * The role of a WSIO tree node - the application's setting, not the SDK's:
 * its names, where it is kept in NVS, the vifs each role runs, and the role
 * this node runs (wsio_node_init() sets it).
 *
 *   softap  : SoftAP on vif 0, WSIO tree root
 *   relay   : STA on vif 1 (uplink) + SoftAP on vif 0 on the uplink channel
 *   station : STA on vif 0, a leaf
 */

#ifndef __WSIO_ROLE_H__
#define __WSIO_ROLE_H__

#include <stdint.h>
#include <stdbool.h>

/*
 * Its names are softap / relay / station (WSIO_ROLE_NAMES,
 * wsio_role_name()): what every console, log line and document shows.
 * wsio_role_parse() also takes the older spellings: root (softap), leaf and
 * sta (station), and the numbers 0 / 1 / 2.
 */
enum wsio_role {
	WSIO_ROLE_SOFTAP  = 0,	/* softap: the tree root */
	WSIO_ROLE_STATION = 1,	/* station: a leaf */
	WSIO_ROLE_RELAY   = 2,	/* relay */
};
#define WSIO_ROLE_MAX	WSIO_ROLE_RELAY
#define WSIO_ROLE_NAMES	"softap|relay|station"

/* the vifs of each role */
#define WSIO_ROLE_ROOT_AP_VIF	0
#define WSIO_ROLE_LEAF_STA_VIF	0
#define WSIO_ROLE_RELAY_AP_VIF	0
#define WSIO_ROLE_RELAY_STA_VIF	1

/*
 * Where an application keeps its role in NVS. NVS_SYSTEM_ROLE is the
 * canonical key: a role name, the key sample_smart_conn (and its lwIP build)
 * uses. NVS_WSIO_ROLE is sample_wsio's (u8 0..2). The two are not merged: a
 * board keeps whatever it already has.
 */
#define NVS_SYSTEM_ROLE    "system_role"	/* string: softap / relay / station */
#define NVS_WSIO_ROLE      "wsio_role"	/* u8: 0..2 */

typedef enum {
	WSIO_ROLE_KEY_SYSTEM_ROLE = 0,	/* NVS_SYSTEM_ROLE */
	WSIO_ROLE_KEY_WSIO_ROLE,	/* NVS_WSIO_ROLE */
} wsio_role_key_t;

/* "softap", "station", "relay"; "?" for anything else */
const char *wsio_role_name(int role);
/* a role from a console argument: a name or an older spelling (see above);
 * -1 if it is none */
int wsio_role_parse(const char *s);
/* The role kept under key, or dflt if it is absent or not a role (a
 * system_role string must be one of the three names), or NVS is not built. */
int wsio_role_load(wsio_role_key_t key, int dflt);
/* The same; *read_error (may be NULL) true when NVS failed to read (not when
 * nothing is saved): dflt then says nothing about the role kept - a caller
 * whose wrong role costs a tree (a root starting as a relay) tries again. */
int wsio_role_load_checked(wsio_role_key_t key, int dflt, bool *read_error);
/* 0 saved, -1 NVS write failed, -2 bad role, -3 NVS not built */
int wsio_role_save(wsio_role_key_t key, int role);

/* a role's uplink STA vif / SoftAP vif, -1: none */
static inline int wsio_role_sta_vif(int role)
{
	return role == WSIO_ROLE_RELAY ? WSIO_ROLE_RELAY_STA_VIF :
	       role == WSIO_ROLE_STATION ? WSIO_ROLE_LEAF_STA_VIF : -1;
}

static inline int wsio_role_ap_vif(int role)
{
	return role == WSIO_ROLE_SOFTAP ? WSIO_ROLE_ROOT_AP_VIF :
	       role == WSIO_ROLE_RELAY ? WSIO_ROLE_RELAY_AP_VIF : -1;
}

/* the role this node runs, -1 before wsio_node_init() (which sets it) */
extern int wsio_role_cur;

static inline int wsio_role_current(void)
{
	return wsio_role_cur;
}

static inline int wsio_role_cur_sta_vif(void)
{
	return wsio_role_sta_vif(wsio_role_cur);
}

static inline int wsio_role_cur_ap_vif(void)
{
	return wsio_role_ap_vif(wsio_role_cur);
}

/* the uplink is associated (a relay or leaf) */
bool wsio_role_uplink_up(void);

#endif /* __WSIO_ROLE_H__ */
