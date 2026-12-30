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

#ifndef __NRC_ATCMD_CANOPY_H__
#define __NRC_ATCMD_CANOPY_H__
/**********************************************************************************************/

#if defined(CONFIG_ATCMD_WSIO) && defined(INCLUDE_CANOPY)

/*
 * The Canopy module's commands on a WSIO root (atcmd_canopy.c; a build with
 * the module, make CONFIG_CANOPY; docs/atcmd_wsio.md "Canopy commands"):
 *
 *   AT+CANOPYNCTRL="<mac>",<op>[,<arg>]
 *                          a node control: 1 reboot, 2 clean, 3 MCS
 *   AT+CANOPYPARENT="<mac>","<parent bssid>",<mode>
 *                          the node's parent: 0 once, 1 pin, 2 unpin
 *
 * The node's answer is its +WSIONODE, the module's fields after the tree's.
 * Enabled after the WSIO group (atcmd_wsio_enable()), disabled before it.
 */

extern int atcmd_canopy_enable (void);
extern void atcmd_canopy_disable (void);

#endif /* #if defined(CONFIG_ATCMD_WSIO) && defined(INCLUDE_CANOPY) */

/**********************************************************************************************/
#endif /* #ifndef __NRC_ATCMD_CANOPY_H__ */
