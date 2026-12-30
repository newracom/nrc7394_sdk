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
 * sample_wsio_tree root: the console's host interface ("wsioh",
 * multi_role_wsio_host.c) - the console twins of the ATCMD root's generic
 * WSIO primitives a host (Canopy) builds its frames on. Off until a host
 * turns it on ("wsioh on"); a root nobody attached a host to prints and
 * takes exactly what it did before.
 */

#ifndef __MULTI_ROLE_WSIO_HOST_H__
#define __MULTI_ROLE_WSIO_HOST_H__

#include <stdbool.h>
#include <stdint.h>

/* an application frame (its type byte first) the root took in: to the host
 * as "@W rx", when one is attached (the mr_wsio task; never blocks) */
void multi_role_wsio_host_app_rx(const uint8_t *sa, const uint8_t *payload, uint16_t len);

/* a host is attached ("wsioh on") */
bool multi_role_wsio_host_attached(void);

#endif /* __MULTI_ROLE_WSIO_HOST_H__ */
