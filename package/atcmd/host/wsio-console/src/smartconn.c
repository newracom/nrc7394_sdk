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

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "smartconn.h"

/* the LinkStatus fields (link_status.proto) and the one this sample adds */
#define LS_MAC			1
#define LS_PARENT		2
#define LS_HOP			3
#define LS_RSSI			4
#define LS_VER			5
#define LS_CANDIDATE	6
#define LS_CTRL			15

/**********************************************************************************************/

static int _ctrl (uint8_t *buf, uint8_t op, uint16_t seq, uint8_t arg)
{
	buf[0] = SC_T_CTRL;
	buf[1] = op;
	buf[2] = (uint8_t)(seq >> 8);
	buf[3] = (uint8_t)seq;
	buf[4] = arg;

	return 5;
}

int sc_ctrl_set (uint8_t *buf, uint16_t seq, bool on)
{
	return _ctrl(buf, SC_CTRL_OP_SET, seq, on ? 1 : 0);
}

int sc_ctrl_get (uint8_t *buf, uint16_t seq, bool report)
{
	return _ctrl(buf, SC_CTRL_OP_GET, seq, report ? SC_CTRL_F_REPORT : 0);
}

int sc_report_all (uint8_t *buf, uint16_t seq, uint16_t spread_ms)
{
	int n = _ctrl(buf, SC_CTRL_OP_GET, seq, SC_CTRL_F_REPORT | SC_CTRL_F_NOACK);

	buf[n++] = (uint8_t)(spread_ms >> 8);
	buf[n++] = (uint8_t)spread_ms;

	return n;
}

/**********************************************************************************************/

/* protobuf: a varint at *p, 0 when it runs past end */
static int _varint (const uint8_t **p, const uint8_t *end, uint64_t *v)
{
	int shift = 0;

	*v = 0;
	while (*p < end && shift < 64)
	{
		uint8_t b = *(*p)++;

		*v |= (uint64_t)(b & 0x7f) << shift;
		if (!(b & 0x80))
			return 1;
		shift += 7;
	}

	return 0;
}

static int64_t _zigzag (uint64_t v)
{
	return (int64_t)(v >> 1) ^ -(int64_t)(v & 1);
}

/* the fields of one message, field by field: 0 on a malformed one */
typedef void (*_pb_field_fn) (int field, int wire, uint64_t v, const uint8_t *data, int len, void *ctx);

static int _pb_walk (const uint8_t *p, int len, _pb_field_fn fn, void *ctx)
{
	const uint8_t *end = p + len;
	uint64_t key, v;

	while (p < end)
	{
		if (!_varint(&p, end, &key))
			return 0;

		switch (key & 7)
		{
			case 0:		/* varint */
				if (!_varint(&p, end, &v))
					return 0;
				fn((int)(key >> 3), 0, v, NULL, 0, ctx);
				break;

			case 2:		/* length-delimited */
				if (!_varint(&p, end, &v) || v > (uint64_t)(end - p))
					return 0;
				fn((int)(key >> 3), 2, 0, p, (int)v, ctx);
				p += v;
				break;

			case 1:		/* 64-bit */
				if (end - p < 8)
					return 0;
				p += 8;
				break;

			case 5:		/* 32-bit */
				if (end - p < 4)
					return 0;
				p += 4;
				break;

			default:
				return 0;
		}
	}

	return 1;
}

static void _ver_field (int field, int wire, uint64_t v, const uint8_t *data, int len, void *ctx)
{
	sc_info_t *info = ctx;

	(void)data;
	(void)len;

	if (wire == 0 && field >= 1 && field <= 3)
		info->ver[field - 1] = (unsigned int)v;
}

static void _ls_field (int field, int wire, uint64_t v, const uint8_t *data, int len, void *ctx)
{
	sc_info_t *info = ctx;

	switch (field)
	{
		case LS_PARENT:
			if (wire == 2 && len == 6)
			{
				memcpy(info->parent, data, 6);
				info->parent_valid = true;
			}
			break;

		case LS_HOP:
			if (wire == 0)
				info->hop = (int)v;
			break;

		case LS_RSSI:
			if (wire == 0)
				info->rssi = (int)_zigzag(v);
			break;

		case LS_VER:
			if (wire == 2 && _pb_walk(data, len, _ver_field, info))
				info->ver_valid = true;
			break;

		case LS_CANDIDATE:
			if (wire == 2)
				info->candidates++;
			break;

		case LS_CTRL:
			if (wire == 0)
				info->light = v ? 1 : 0;
			break;

		default:
			break;
	}
}

static void _payload_text (const uint8_t *data, int len, char *text, int size)
{
	bool printable = len > 0;
	int i, n = 0;

	for (i = 0 ; i < len && printable ; i++)
		printable = isprint(data[i]) || data[i] == '\r' || data[i] == '\n' || data[i] == '\t';

	if (printable)
	{
		n = snprintf(text, size, "\"");
		for (i = 0 ; i < len && n < size - 2 ; i++)
			text[n++] = isprint(data[i]) ? (char)data[i] : '.';
		snprintf(text + n, size - n, "\"");
		return;
	}

	for (i = 0 ; i < len && n < size - 4 ; i++)
		n += snprintf(text + n, size - n, "%s%02x", i ? " " : "", data[i]);
	if (i < len)
		snprintf(text + n, size - n, " ...");
}

void sc_describe (const uint8_t *data, int len, sc_info_t *info, char *text, int size)
{
	sc_info_t tmp;

	if (!info)
		info = &tmp;

	memset(info, 0, sizeof(*info));
	info->type = len > 0 ? data[0] : -1;
	info->light = -1;
	text[0] = '\0';

	if (len >= 1 && data[0] == SC_T_LINKSTAT && _pb_walk(data + 1, len - 1, _ls_field, info))
	{
		int n;

		info->linkstat = true;
		n = snprintf(text, size, "LINKSTAT hop %d rssi %d", info->hop, info->rssi);
		if (info->parent_valid)
			n += snprintf(text + n, size - n, " parent %02X:%02X:%02X:%02X:%02X:%02X",
					info->parent[0], info->parent[1], info->parent[2],
					info->parent[3], info->parent[4], info->parent[5]);
		if (info->light >= 0)
			n += snprintf(text + n, size - n, " light %s", info->light ? "on" : "off");
		if (info->ver_valid)
			n += snprintf(text + n, size - n, " ver %u.%u.%u",
					info->ver[0], info->ver[1], info->ver[2]);
		snprintf(text + n, size - n, " candidates %d", info->candidates);
		return;
	}

	if (len >= 5 && data[0] == SC_T_CTRL && data[1] == SC_CTRL_OP_ACK)
	{
		info->ack = true;
		info->seq = (uint16_t)(data[2] << 8 | data[3]);
		if (len >= 6 && data[5] != SC_CTRL_OP_SET)
		{
			/* the ACK of another request (RCFG, CFG, a diagnostic ...): its
			 * byte 4 is that request's result, not the light */
			snprintf(text, size, "CTRL ACK seq %u: op 0x%02x result %u", info->seq, data[5], data[4]);
			return;
		}
		info->light = data[4] ? 1 : 0;
		snprintf(text, size, "CTRL ACK seq %u: light %s", info->seq, info->light ? "on" : "off");
		return;
	}

	if (len >= 7 && data[0] == SC_T_EVENT && data[1] == 0x01)
	{
		info->reboot = true;
		info->boots = (uint32_t)data[2] << 24 | (uint32_t)data[3] << 16 |
					  (uint32_t)data[4] << 8 | data[5];
		snprintf(text, size, "EVENT REBOOT boot %u reason %u", info->boots, data[6]);
		return;
	}

	_payload_text(data, len, text, size);
}

void sc_describe_tx (const uint8_t *data, int len, char *text, int size)
{
	if (len >= 5 && data[0] == SC_T_CTRL)
	{
		uint16_t seq = (uint16_t)(data[2] << 8 | data[3]);

		if (data[1] == SC_CTRL_OP_SET)
		{
			snprintf(text, size, "CTRL SET light %s seq %u", data[4] ? "on" : "off", seq);
			return;
		}
		if (data[1] == SC_CTRL_OP_GET)
		{
			snprintf(text, size, "CTRL GET%s%s seq %u",
					(data[4] & SC_CTRL_F_REPORT) ? " report" : "",
					(data[4] & SC_CTRL_F_NOACK) ? " (no ack)" : "", seq);
			return;
		}
	}

	_payload_text(data, len, text, size);
}
