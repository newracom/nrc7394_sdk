/*
 * MIT License
 *
 * Copyright (c) 2022 Newracom, Inc.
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

#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"

#include "atcmd.h"
#include "atcmd_fota.h"
#include "nrc_http_client.h"

#define _atcmd_fota_debug(fmt, ...)		/* _atcmd_debug("FOTA: " fmt, ##__VA_ARGS__) */
#define _atcmd_fota_log(fmt, ...)		_atcmd_info("FOTA: " fmt, ##__VA_ARGS__)
#define ATCMD_FOTA_HTTP_CLOSE_HEADER		"Connection: close\r\n"

/**********************************************************************************************/

#if defined(CONFIG_ATCMD_FOTA_HTTPS)
static const char g_https_ssl_server_ca_crt[] =
"-----BEGIN CERTIFICATE-----\r\n"
"MIIDBjCCAe4CCQCWOp1NpvxjzDANBgkqhkiG9w0BAQsFADBFMQswCQYDVQQGEwJB\r\n"
"VTETMBEGA1UECAwKU29tZS1TdGF0ZTEhMB8GA1UECgwYSW50ZXJuZXQgV2lkZ2l0\r\n"
"cyBQdHkgTHRkMB4XDTE5MTEwMTA3MDI0MFoXDTIwMTAzMTA3MDI0MFowRTELMAkG\r\n"
"A1UEBhMCQVUxEzARBgNVBAgMClNvbWUtU3RhdGUxITAfBgNVBAoMGEludGVybmV0\r\n"
"IFdpZGdpdHMgUHR5IEx0ZDCCASIwDQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEB\r\n"
"AK3+RdJg0gdmjwXlGU8mpmjZFqs6etKPoqQifP+U6jbJ75Po7qwazdUsaW2aSyBo\r\n"
"zzA3kHYGwPTKL8m4ptcGmkcEDN2oLolcdtxpyBTA3Zg2qgaArdfwdWamN2NZp+cD\r\n"
"zBk0Hh6ygSxq8h16oq84eqN642ox+Kzh+WjhBFI58qGp+blffdZ89aMDwaFUBI9y\r\n"
"zW9/c5RoJQ4CjtFDvP8N4NXzRGdf5ydXPjbS0sFVPe/scP8u/KgynCTix8CRBGc5\r\n"
"hMow8Mxti2Yp4wl5fCKD3eEMuivEA16wexHrrOp5ZyUsT92flSjC96GfqY8XZw4H\r\n"
"KiVEi/O6ThaJ2GdpDe2adB8CAwEAATANBgkqhkiG9w0BAQsFAAOCAQEAKMHf6/Xb\r\n"
"XDKCippqiDI83xz3rb0EEt/VUkgEiVRHKBwztGT94djOPn5Yh5+Gdfhfp3WUItZ2\r\n"
"Djpii9GKHXXzIbW9qtjJHdhh9FDMbXxkjFBdEiVRkfTVKNy84N3DlVCUGcFC//lF\r\n"
"p7UC3vD6xrQtKyTQ8H4cqSrSkev2xmplfy82nZ/5O+6dew4FQ5xjr0FkyvVQqRrZ\r\n"
"NTr9ApyxCAxFkjM+dHs7Ei0aIOzHA3qXItlRtd8L9JD2jr2sGRi5KreyUyx9eZ/t\r\n"
"Ne0MdQ9sfCEfBQ07em5i4RBIfRuUjWj9qOJ0qbLVc01+aFe+Nj6OIV0lFblspRYw\r\n"
"Mjqoi7TUHGGfzA==\r\n"
"-----END CERTIFICATE-----\r\n";

static const char g_https_ssl_client_ca_crt[] =
"-----BEGIN CERTIFICATE-----\r\n"
"MIIDBjCCAe4CCQCSl2yS9eWWkzANBgkqhkiG9w0BAQsFADBFMQswCQYDVQQGEwJB\r\n"
"VTETMBEGA1UECAwKU29tZS1TdGF0ZTEhMB8GA1UECgwYSW50ZXJuZXQgV2lkZ2l0\r\n"
"cyBQdHkgTHRkMB4XDTE5MTEwMTExMDM1MloXDTIwMTAzMTExMDM1MlowRTELMAkG\r\n"
"A1UEBhMCQVUxEzARBgNVBAgMClNvbWUtU3RhdGUxITAfBgNVBAoMGEludGVybmV0\r\n"
"IFdpZGdpdHMgUHR5IEx0ZDCCASIwDQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEB\r\n"
"AOCI9MV2dlppCfC135BqEpJzd1UPxbrE10pbGOHgALfbs0afd23sd/b0b04G7iGU\r\n"
"O2VZ5uSSCq5iNxS+97JeqUbIJP9ELIz9xEO3H5cdz8TRSNFoKeWlULA6ir53MGb+\r\n"
"8EnEGVCFF0AlvfZ/jkJ0XS/fL6ozW2wkBi05kJ84rXnIwwBBLNCLZ6NPtSZ9DltB\r\n"
"o/3eXpEpiNh26+aIldodKpekA5dUm7xThrh7YqE7kb7ZLeifuYtHQs+BUgF3hPtJ\r\n"
"Hg1ClftVBHg6N70lvvX5Z/bMmaOwFLJJvMEaGxt26xJ3YckqYioah1PBmuhhozXS\r\n"
"cWA51f8BatFbqquBeFP8StMCAwEAATANBgkqhkiG9w0BAQsFAAOCAQEAdwZ25Jfh\r\n"
"Al6fODpb61/ZnnpWdrsx9K14AgnmQ+zG4u9+Blj1KwSUZ82tsSL5+eZw1dqPd0D+\r\n"
"piP3mdnqXoxC6iJo0KhNtBk7TWAZ7NfwsjkUyZyY1UfZygEe2zPdQsNCz1leoxw0\r\n"
"buPoUPHmbhhB4/lXSVadP6oqOM1L0OEOOCakooTAVxW8y/0/ro95ijGGVoTKNTwA\r\n"
"3P6flw/+DhoDjTFcZXoIliucbWnZV7LwPdk8BzJPs3ClWf2UV+4prgdRFlCENqlO\r\n"
"0VLOlVyjuGtqKS+j/ETamGwZGVP/lJ9cI5omHmn4BHypd7xQSHrpBsWjInmxIfsG\r\n"
"vepVtWNFpNrEBg==\r\n"
"-----END CERTIFICATE-----\r\n";

static const char g_https_ssl_client_key[] =
"-----BEGIN RSA PRIVATE KEY-----\r\n"
"MIIEowIBAAKCAQEA4Ij0xXZ2WmkJ8LXfkGoSknN3VQ/FusTXSlsY4eAAt9uzRp93\r\n"
"bex39vRvTgbuIZQ7ZVnm5JIKrmI3FL73sl6pRsgk/0QsjP3EQ7cflx3PxNFI0Wgp\r\n"
"5aVQsDqKvncwZv7wScQZUIUXQCW99n+OQnRdL98vqjNbbCQGLTmQnzitecjDAEEs\r\n"
"0Itno0+1Jn0OW0Gj/d5ekSmI2Hbr5oiV2h0ql6QDl1SbvFOGuHtioTuRvtkt6J+5\r\n"
"i0dCz4FSAXeE+0keDUKV+1UEeDo3vSW+9fln9syZo7AUskm8wRobG3brEndhySpi\r\n"
"KhqHU8Ga6GGjNdJxYDnV/wFq0Vuqq4F4U/xK0wIDAQABAoIBAGseq7fw9jHX3tgp\r\n"
"zIi3MjkQQSQhrDGYayWcJFjOZ0lP1U2iEnYs1GbK4rcU81Ktx1Bo/ZCaY+IiFSke\r\n"
"mklMg/Gy1oO54I87GgE8QiP0IwVA2z6cNTDMF5ybsUmAz2Szx6tJlNInTJpb5y7M\r\n"
"V/A4V6TZE4JdkgYbgZ7d0bNEdO6eBg/z9BhqJ4Zl6VtEUXx4gMobOkdxrneqE3QY\r\n"
"wAMt9QkkTadsdQ1nPhouKbs3yqIhKWb7cd38D+dqGeYHBCDxoHxebUWkJNPE5h5Q\r\n"
"/OaVYlxhr1NMxP9a1p6A9xevpFYVJD7RK/GQluIdUrJqf6C6yClw2yP0x7LCGjq4\r\n"
"LPpYyYECgYEA+KbR5jGacSd3TZe/nIov+q/bwUaJaZEY5K4YyMZxJFJ1+ILUANY/\r\n"
"KLAPztDYq6wucriQBMYWzJ6iS3MRZFwfI6FAbebeX3TT8i9KPgHVhBr7QwOzVFtx\r\n"
"yTnUe5XrmRNl1QzZCEyriMZ7uCdbvkzBS16xajpsGetaYp1gm3C+rrMCgYEA5yuu\r\n"
"WrXya7ZX+PrSXdDKascTMyOm3qIZom1YPFVWo+jHFVEsUN2gmIPTHwMGDNnckOeb\r\n"
"00hf/BDbWMLCuvIkJzWRgvr83yW9zN9M+g4LSUImCRQOkMiOo0sUH3my2dFmt3W+\r\n"
"X6fp5/Ket4IU7Tgb1Z3DqcaU7QLPtFLzpvmQA2ECgYEAqzMYxBiVEKGut+Lqj9pp\r\n"
"TH42nS12wROhAxqHf/15uxt3lEJnu6fH1rjaOXh8Jj8nv98pcc/9tKbocXBpoiL3\r\n"
"Ya3N0Z2qsCidIVvED0tt+kYlh6+NkmBfyL+jd+/yRfQgIf91kwxO8p5OYq3esfjh\r\n"
"AYbSOqS891+fXNSkxoFrGJcCgYA/6zMNf+uk3slaXbgXGqktdxgW9s+oFXgzEjro\r\n"
"i8wmDDIn8cboIS/Lm/+fPo3IteCn7HKIrCVmJB8SXt/LIzLd6JDwf4e2B9CAOmol\r\n"
"Zga23eR4dCRG4j2WZycMQPE0CxN0vMjD2EDz0oESSpSQtwfzO+kjI3aARlu6B4m5\r\n"
"bJ3mYQKBgGxksP3SErSRNbnjCDk0ywio3BR2latOOcRoRJDx9tufMEx3ntQgdGKI\r\n"
"iBuGyHuy7FeJBK755T4xY3bDq59Q8gTcfrJjHldQPsU5J2jUHTB5vNWf+E3+nm6T\r\n"
"YjruhiS//W+Cn/bNrzTB0wEHck4OEFqXbBtqQZaWTUs3nCgAJRK4\r\n"
"-----END RSA PRIVATE KEY-----\r\n";

static ssl_certs_t g_https_ssl_certs =
{
	.ca_cert = g_https_ssl_server_ca_crt,
	.client_cert = g_https_ssl_client_ca_crt,
	.client_pk = g_https_ssl_client_key,

	.ca_cert_length = sizeof(g_https_ssl_server_ca_crt),
	.client_cert_length = sizeof(g_https_ssl_client_ca_crt),
	.client_pk_length = sizeof(g_https_ssl_client_key),
};
#endif

static atcmd_fota_t g_atcmd_fota =
{
	.enable = false,
	.update = false,

	.params =
	{
		.fw_bin_type = FW_BIN_HSPI,
		.event_cb = NULL,
		.check_time = -1,
		.server_url = { 0, },
		.bin_name = { 0, },
		.bin_crc32 = 0
	},

	.task = NULL,

	.recv_buf =
	{
		.addr = NULL,
		.len = 0
	}
};

/**********************************************************************************************/

extern void atcmd_dump_hex_print (const void *buf, size_t len, bool ascii);
extern void atcmd_dump_hex_print_terminal (const void *buf, size_t len, bool ascii);

typedef struct
{
	float Version;
	int StatusCode;
	uint32_t ContentLength;
	uint32_t ContentLengthDone;
} httpc_resp_t;

static void _atcmd_fota_event_callback (enum FOTA_EVENT type, ...)
{
	if (g_atcmd_fota.params.event_cb)
	{
		va_list ap;
		atcmd_fota_event_t event;

		event.type = type;

		va_start(ap, type);

		switch (type)
		{
			case FOTA_EVT_VERSION:
				event.version.sdk = va_arg(ap, char *);
				event.version.atcmd = va_arg(ap, char *);
				break;

			case FOTA_EVT_BINARY:
				event.binary.name = va_arg(ap, char *);
				break;

			case FOTA_EVT_DOWNLOAD:
				event.download.total = va_arg(ap, uint32_t);
				event.download.len = va_arg(ap, uint32_t);
				break;

			case FOTA_EVT_UPDATE:
				event.update.bin_name = va_arg(ap, char *);
				event.update.bin_size = va_arg(ap, uint32_t);
				event.update.bin_crc32 = va_arg(ap, uint32_t);
				break;

			case FOTA_EVT_FAIL:
				break;

			default:
				_atcmd_fota_log("!!! invalid event type, %d !!!", type);
				return;
		}

		va_end(ap);

		g_atcmd_fota.params.event_cb(&event);
	}
}

static const char *_atcmd_fota_httpc_strerror (int ret)
{
	const char *str[] =
	{
		[HTTPC_RET_OK] = "Success",
		[-(HTTPC_RET_CON_CLOSED)] = "Connection closed by remote",
		[-(HTTPC_RET_ERROR_UNKNOWN)] = "Unknown error",
		[-(HTTPC_RET_ERROR_CONNECTION)] = "Connection fail",
		[-(HTTPC_RET_ERROR_RESOLVING_DNS)] = "Cannot resolve the hostname",
		[-(HTTPC_RET_ERROR_SOCKET_FAIL)] = "Socket creation fail",
		[-(HTTPC_RET_ERROR_SCHEME_NOT_FOUND)] = "Scheme(http:// or https://) not foun",
		[-(HTTPC_RET_ERROR_ALLOC_FAIL)] = "Memory allocation fail",
		[-(HTTPC_RET_ERROR_INVALID_HANDLE)] = "Invalid handle",
		[-(HTTPC_RET_ERROR_HEADER_SEND_FAIL)] = "Request Header send fail",
		[-(HTTPC_RET_ERROR_BODY_SEND_FAIL)] = "Request body send fail",
		[-(HTTPC_RET_ERROR_SEED_FAIL)] = "Seed creation fail",
		[-(HTTPC_RET_ERROR_CERT_LOADING_FAIL)] = "Certificate loading fail",
		[-(HTTPC_RET_ERROR_PK_LOADING_FAIL)] = "Private key loading fail",
		[-(HTTPC_RET_ERROR_TLS_CONNECTION)] = "TLS connection fail",
	};

	switch (ret)
	{
		case HTTPC_RET_OK:
		case HTTPC_RET_CON_CLOSED:
		case HTTPC_RET_ERROR_UNKNOWN:
		case HTTPC_RET_ERROR_CONNECTION:
		case HTTPC_RET_ERROR_RESOLVING_DNS:
		case HTTPC_RET_ERROR_SOCKET_FAIL:
		case HTTPC_RET_ERROR_SCHEME_NOT_FOUND:
		case HTTPC_RET_ERROR_ALLOC_FAIL:
		case HTTPC_RET_ERROR_INVALID_HANDLE:
		case HTTPC_RET_ERROR_HEADER_SEND_FAIL:
		case HTTPC_RET_ERROR_BODY_SEND_FAIL:
		case HTTPC_RET_ERROR_SEED_FAIL:
		case HTTPC_RET_ERROR_CERT_LOADING_FAIL:
		case HTTPC_RET_ERROR_PK_LOADING_FAIL:
		case HTTPC_RET_ERROR_TLS_CONNECTION:
			return str[-ret];

		default:
			return "Invalid Return";
	}
}


static void _atcmd_fota_httpc_print_resp_info (httpc_resp_t *resp)
{
	_atcmd_fota_log("[ HTTP RESP INFO ]");
	_atcmd_fota_log(" - Version: %.1f", resp->Version);
	_atcmd_fota_log(" - StatusCode: %d", resp->StatusCode);
	_atcmd_fota_log(" - ContentLength: %u", resp->ContentLength);
}

static char *_atcmd_fota_httpc_find_header_end (char *data, uint32_t data_len)
{
	uint32_t i;

	if (!data || data_len < 4U)
		return NULL;

	for (i = 0 ; i <= data_len - 4U ; i++)
	{
		if (memcmp(data + i, "\r\n\r\n", 4) == 0)
			return data + i;
	}

	return NULL;
}

static bool _atcmd_fota_httpc_parse_resp_header (const char *header,
													uint32_t header_len,
													httpc_resp_t *resp)
{
	static const char content_length_field[] = "Content-Length:";
	const uint32_t content_length_field_len = sizeof(content_length_field) - 1U;
	uint32_t line = 0;
	bool status_found = false;
	bool content_length_found = false;

	if (!header || !resp)
		return false;

	memset(resp, 0, sizeof(*resp));

	while (line < header_len)
	{
		uint32_t line_end = line;

		while (line_end < header_len)
		{
			if (header_len - line_end >= 2U &&
					header[line_end] == '\r' && header[line_end + 1U] == '\n')
				break;
			line_end++;
		}

		if (line_end == header_len)
			return false;
		if (line_end == line)
			break;

		if (!status_found)
		{
			if (line_end - line < 12U ||
					memcmp(header + line, "HTTP/1.", 7) != 0 ||
					header[line + 7U] < '0' || header[line + 7U] > '9' ||
					header[line + 8U] != ' ' ||
					header[line + 9U] < '0' || header[line + 9U] > '9' ||
					header[line + 10U] < '0' || header[line + 10U] > '9' ||
					header[line + 11U] < '0' || header[line + 11U] > '9' ||
					(line_end - line > 12U &&
					 header[line + 12U] != ' ' && header[line + 12U] != '\t'))
				return false;

			resp->Version = 1.0f +
				(float)(header[line + 7U] - '0') / 10.0f;
			resp->StatusCode =
				(header[line + 9U] - '0') * 100 +
				(header[line + 10U] - '0') * 10 +
				(header[line + 11U] - '0');
			status_found = true;
		}
		else if (line_end - line >= content_length_field_len &&
				strncasecmp(header + line, content_length_field,
					content_length_field_len) == 0)
		{
			uint32_t cursor;
			uint32_t value = 0;
			bool has_digit = false;

			if (content_length_found)
				return false;

			cursor = line + content_length_field_len;
			while (cursor < line_end &&
					(header[cursor] == ' ' || header[cursor] == '\t'))
				cursor++;

			while (cursor < line_end &&
					header[cursor] >= '0' && header[cursor] <= '9')
			{
				uint32_t digit = (uint32_t)(header[cursor] - '0');

				if (value > (UINT32_MAX - digit) / 10U)
					return false;

				value = value * 10U + digit;
				has_digit = true;
				cursor++;
			}

			while (cursor < line_end &&
					(header[cursor] == ' ' || header[cursor] == '\t'))
				cursor++;

			if (!has_digit || cursor != line_end || value == 0U)
				return false;

			resp->ContentLength = value;
			content_length_found = true;
		}

		line = line_end + 2U;
	}

	return status_found && content_length_found;
}

static int _atcmd_fota_httpc_get (const char *server_url, const char *file_path,
									char *buf, int buf_len,
									int (*cb)(char *, uint32_t, uint32_t))
{
	static char url[ATCMD_FOTA_SERVER_URL_LEN_MAX +
					ATCMD_FOTA_BIN_NAME_LEN_MAX + 2];
	ssl_certs_t *certs = NULL;
	con_handle_t handle = INVALID_HANDLE;
	httpc_data_t data = { 0, };
	httpc_resp_t resp = { 0, };
	int url_len;
	char *header_end;
	uint32_t header_len;
	uint32_t received_length;
	uint32_t body_length;
	httpc_ret_e http_ret;
	int result = -1;

	if (!server_url || !strlen(server_url))
	{
		_atcmd_fota_log("httpc_get: !!! invalid server_url !!!");
		return -1;
	}

	if (!file_path || !strlen(file_path))
	{
		_atcmd_fota_log("httpc_get: !!! invalid file_path !!!");
		return -1;
	}

	if (!buf || buf_len <= 0 || !cb)
	{
		_atcmd_fota_log("httpc_get: !!! invalid receive buffer or callback !!!");
		return -1;
	}

	if (server_url[strlen(server_url) - 1] == '/')
		url_len = snprintf(url, sizeof(url), "%s%s", server_url, file_path);
	else
		url_len = snprintf(url, sizeof(url), "%s/%s", server_url, file_path);

	if (url_len < 0 || (uint32_t)url_len >= sizeof(url))
	{
		_atcmd_fota_log("httpc_get: !!! URL length is greater than %u !!!",
			(unsigned int)(sizeof(url) - 1U));
		return -1;
	}

	_atcmd_fota_debug("httpc_get: url_len=%d buf_len=%d", url_len, buf_len);

	data.data_in = buf;
	data.data_in_length = (uint32_t)buf_len;

	if (strncmp(url, "https://", 8) == 0)
	{
#if defined(CONFIG_ATCMD_FOTA_HTTPS)
		certs = &g_https_ssl_certs;
#else
		_atcmd_fota_log("httpc_get: !!! not support https !!!");
		return -1;
#endif		
	}

	_atcmd_fota_log("httpc_get: %s", url);

	http_ret = nrc_httpc_get(&handle, url, ATCMD_FOTA_HTTP_CLOSE_HEADER,
		&data, certs);
	if (http_ret != HTTPC_RET_OK)
	{
		_atcmd_fota_log("httpc_get: %s (%d)",
			_atcmd_fota_httpc_strerror(http_ret), http_ret);
		goto exit;
	}

	if (data.recved_size <= 0 ||
			(uint32_t)data.recved_size > data.data_in_length)
	{
		_atcmd_fota_log("httpc_get: !!! invalid received size (%d/%u) !!!",
			data.recved_size, data.data_in_length);
		goto exit;
	}

	received_length = (uint32_t)data.recved_size;
	header_end = _atcmd_fota_httpc_find_header_end(buf, received_length);

	while (!header_end)
	{
		if (received_length >= (uint32_t)buf_len)
		{
			_atcmd_fota_log("httpc_get: !!! HTTP header exceeds buffer (%u/%d) !!!",
				received_length, buf_len);
			goto exit;
		}

		data.data_in = buf + received_length;
		data.data_in_length = (uint32_t)buf_len - received_length;
		data.recved_size = 0;

		http_ret = nrc_httpc_recv_response(&handle, &data);
		if (http_ret != HTTPC_RET_OK)
		{
			_atcmd_fota_log("httpc_get: %s (%d)",
				_atcmd_fota_httpc_strerror(http_ret), http_ret);
			goto exit;
		}

		if (data.recved_size <= 0 ||
				(uint32_t)data.recved_size > data.data_in_length)
		{
			_atcmd_fota_log("httpc_get: !!! invalid header receive (%d/%u) !!!",
				data.recved_size, data.data_in_length);
			goto exit;
		}

		received_length += (uint32_t)data.recved_size;
		header_end = _atcmd_fota_httpc_find_header_end(buf, received_length);
	}

	header_len = (uint32_t)(header_end - buf) + 4U;
	_atcmd_fota_debug("httpc_get: header=%u", header_len);

	if (!_atcmd_fota_httpc_parse_resp_header(buf, header_len, &resp))
	{
		_atcmd_fota_log("httpc_get: !!! invalid HTTP response header !!!");
		goto exit;
	}
	_atcmd_fota_httpc_print_resp_info(&resp);

	if (resp.StatusCode != 200)
	{
		_atcmd_fota_log("httpc_get: !!! status_code != 200 (%d) !!!",
			resp.StatusCode);
		goto exit;
	}

	body_length = received_length - header_len;
	if (body_length > resp.ContentLength)
	{
		_atcmd_fota_log("httpc_get: !!! body exceeds Content-Length (%u/%u) !!!",
			body_length, resp.ContentLength);
		goto exit;
	}

	if (body_length > 0U)
	{
		if (cb(buf + header_len, body_length, resp.ContentLength) < 0)
			goto exit;

		resp.ContentLengthDone = body_length;
		_atcmd_fota_debug("httpc_get: body=%u (%u/%u)",
			body_length, resp.ContentLengthDone, resp.ContentLength);
	}

	while (resp.ContentLengthDone < resp.ContentLength)
	{
		uint32_t remaining = resp.ContentLength - resp.ContentLengthDone;

		data.data_in = buf;
		data.data_in_length = (uint32_t)buf_len;
		if (data.data_in_length > remaining)
			data.data_in_length = remaining;
		data.recved_size = 0;

		http_ret = nrc_httpc_recv_response(&handle, &data);
		if (http_ret != HTTPC_RET_OK)
		{
			_atcmd_fota_log("httpc_get: %s (%d)",
				_atcmd_fota_httpc_strerror(http_ret), http_ret);
			_atcmd_fota_log("httpc_get: !!! content_length=%u/%u !!!",
				resp.ContentLengthDone, resp.ContentLength);
			goto exit;
		}

		if (data.recved_size <= 0 ||
				(uint32_t)data.recved_size > data.data_in_length ||
				(uint32_t)data.recved_size > remaining)
		{
			_atcmd_fota_log("httpc_get: !!! invalid body receive (%d/%u) !!!",
				data.recved_size, remaining);
			goto exit;
		}

		if (cb(data.data_in, (uint32_t)data.recved_size,
				resp.ContentLength) < 0)
			goto exit;

		resp.ContentLengthDone += (uint32_t)data.recved_size;
		_atcmd_fota_debug("httpc_get: body=%d (%u/%u)",
			data.recved_size, resp.ContentLengthDone, resp.ContentLength);
	}

	_atcmd_fota_log("httpc_get: done");
	result = 0;

exit:
	nrc_httpc_close(&handle);

	if (result < 0)
		cb(NULL, 0, 0);

	return result;
}

static int _atcmd_fota_info_parse (char *fota_info, atcmd_fota_info_t *info)
{
	cJSON *cjson = NULL;
	cJSON *obj = NULL;
	const char *keys[] =
	{
		"AT_SDK_VER", "AT_CMD_VER",
		"AT_HSPI_BIN", "AT_HSPI_CRC",
		"AT_UART_BIN", "AT_UART_CRC",
		"AT_UART_HFC_BIN", "AT_UART_HFC_CRC",

		NULL
	};
	char *val = NULL;
	int i;
	int ret = 0;

	cjson = cJSON_Parse(fota_info);
	if (!cjson)
	{
		_atcmd_error("cJSON_Parse() failed");
		return -1;
	}

	_atcmd_fota_log("[ INFO FILE ]");

	if (0)
	{
		cJSON *c = cjson->child;
		char *out;

		for ( ; c ; c = c->next)
		{
			out = cJSON_Print(c);
			if (!out)
				_atcmd_error("cJSON_Print() failed");
			else
			{
				_atcmd_info("%s", out);
				_atcmd_free(out);
			}
		}
	}

	for (i = 0 ; keys[i] ; i++)
	{
		obj = cJSON_GetObjectItem(cjson, keys[i]);
		if (!obj)
		{
			_atcmd_fota_log("%s: no key", keys[i]);
			continue;
		}

		if (!(obj->type & cJSON_String))
		{
			_atcmd_fota_log("%s: no string, type=0x%X", keys[i], obj->type);
			continue;
		}

		if (!obj->valuestring)
		{
			_atcmd_fota_log("%s: no value", keys[i]);
			continue;
		}
			
		val = obj->valuestring;

		switch (i)
		{
			case 0: /* AT_SDK_VER */
			case 1: /* AT_CMD_VER */
			{
				fw_ver_t *ver = &info->fw_ver[FW_VER_SDK + i];

				sscanf(val, "%d.%d.%d", &ver->major, &ver->minor, &ver->revision);

				_atcmd_fota_log("%s: %d.%d.%d", keys[i], ver->major, ver->minor, ver->revision);
				break;
			}

			case 2: /* AT_HSPI_BIN */
			case 4: /* AT_UART_BIN */
			case 6: /* AT_UART_HFC_BIN */
			{
				char *name = info->fw_bin[FW_BIN_HSPI + (i / 2) - 1].name;
				size_t name_len = strlen(val);

				if (name_len == 0U || name_len > ATCMD_FOTA_BIN_NAME_LEN_MAX)
				{
					_atcmd_fota_log("%s: invalid binary name length", keys[i]);
					ret = -1;
					goto exit;
				}

				memcpy(name, val, name_len + 1U);

				_atcmd_fota_log("%s: %s", keys[i], name);
				break;
			}

			case 3: /* AT_HSPI_CRC */
			case 5: /* AT_UART_CRC */
			case 7: /* AT_UART_HFC_CRC */
			{
				uint32_t *crc32 = &info->fw_bin[FW_BIN_HSPI + ((i + 1) / 2) - 2].crc32;

				sscanf(val, "%lx", crc32);

				_atcmd_fota_log("%s: %lx", keys[i], *crc32);
				break;
			}
		}
	}

exit:
	cJSON_Delete(cjson);

	return ret;
}

static int _atcmd_fota_fw_check_callback (char *data, uint32_t len, uint32_t total)
{
	static char *fota_info = NULL;
	static uint32_t cnt = 0;

	if (!data || !len || !total)
	{
		if (fota_info)
		{
			_atcmd_free(fota_info);
			fota_info = NULL;
		}

		cnt = 0;

		return -1;
	}

	if (total > ATCMD_FOTA_RECV_BUF_SIZE ||
			cnt >= total || len > total - cnt)
	{
		_atcmd_fota_log("info: !!! invalid body range (%u+%u/%u) !!!",
			cnt, len, total);
		return -1;
	}

	if (!fota_info)
	{
		fota_info = _atcmd_malloc(total + 1U);
		if (!fota_info)
		{
			_atcmd_error("malloc()");
			return -1;
		}
	}

	memcpy(fota_info + cnt, data, len);
	cnt += len;

	if (cnt == total)
	{
		int ret;

		fota_info[total] = '\0';

		ret = _atcmd_fota_info_parse(fota_info, &g_atcmd_fota.info);

		_atcmd_free(fota_info);

		fota_info = NULL;
		cnt = 0;

		return ret;
	}

	return 0;
}

static int _atcmd_fota_fw_check (const char *server_url, bool compare_version, bool *new_fw)
{
	const fw_ver_t fw_ver[FW_VER_NUM] =
	{
		[FW_VER_SDK] =
		{
			.major = SDK_VER_MAJOR,
			.minor = SDK_VER_MINOR,
			.revision = SDK_VER_REVISION,
		},

		[FW_VER_ATCMD] =
		{
			.major = ATCMD_VER_MAJOR,
			.minor = ATCMD_VER_MINOR,
			.revision = ATCMD_VER_REVISION,
		}
	};
	const fw_ver_t *cur_ver, *new_ver;
	int i;

	_atcmd_fota_log("Checking firmware ...");

	if (_atcmd_fota_httpc_get(server_url, ATCMD_FOTA_INFO_FILE,
							g_atcmd_fota.recv_buf.addr, g_atcmd_fota.recv_buf.len,
							_atcmd_fota_fw_check_callback) != 0)
	{
		memset(&g_atcmd_fota.info, 0, sizeof(atcmd_fota_info_t));
		return -1;
	}

	for (i = 0 ; compare_version && i < FW_VER_NUM ; i++)
	{
		cur_ver = fw_ver + i;
		new_ver = g_atcmd_fota.info.fw_ver + i;

		if (new_ver->major > cur_ver->major)
			break;
		else if (new_ver->major == cur_ver->major)
		{
			if (new_ver->minor > cur_ver->minor)
				break;
			else if (new_ver->minor == cur_ver->minor)
			{
				if (new_ver->revision > cur_ver->revision)
					break;
			}
		}
	}

	if (!compare_version || i < FW_VER_NUM)
	{
		char sdk_ver[12];
		char atcmd_ver[12];

		*new_fw = true;

		snprintf(sdk_ver, sizeof(sdk_ver), "%d.%d.%d",
						g_atcmd_fota.info.fw_ver[FW_VER_SDK].major,
						g_atcmd_fota.info.fw_ver[FW_VER_SDK].minor,
						g_atcmd_fota.info.fw_ver[FW_VER_SDK].revision);

		snprintf(atcmd_ver, sizeof(atcmd_ver), "%d.%d.%d",
						g_atcmd_fota.info.fw_ver[FW_VER_ATCMD].major,
						g_atcmd_fota.info.fw_ver[FW_VER_ATCMD].minor,
						g_atcmd_fota.info.fw_ver[FW_VER_ATCMD].revision);

		_atcmd_fota_log("version: sdk=%s atcmd=%s", sdk_ver, atcmd_ver);

		_atcmd_fota_event_callback(FOTA_EVT_VERSION, sdk_ver, atcmd_ver);
	}
	else
	{
		memset(&g_atcmd_fota.info, 0, sizeof(atcmd_fota_info_t));
		*new_fw = false;
	}

	return 0;
}

static int _atcmd_fota_fw_update_callback (char *data, uint32_t len, uint32_t total)
{
	static uint32_t cnt = 0;
	static uint32_t event = 0;

	if (!data || !len || !total)
	{
		cnt = 0;
		event = 0;

		return -1;
	}

	if (cnt >= total || len > total - cnt)
	{
		_atcmd_fota_log("update: !!! invalid body range (%u+%u/%u) !!!",
			cnt, len, total);
		return -1;
	}

	if (cnt == 0)
	{
		uint32_t max_fw_size = util_fota_get_max_fw_size();

		if (!max_fw_size || total > max_fw_size)
		{
			_atcmd_fota_log("update: !!! binary size is greater than %u byte !!!", max_fw_size);

			return -1;
		}

		_atcmd_fota_log("update: erase");

		if (util_fota_erase_image(total) != 0)
		{
			_atcmd_fota_log("update: !!! erase failed !!!");
			return -1;
		}

		event = total / 10;
		if (event == 0U)
			event = total;
	}

	_atcmd_fota_debug("update: write (cnt=%u data=%p,%u)", cnt, data, len);

	if (util_fota_write(cnt, (uint8_t *)data, len) != 0)
	{
		_atcmd_fota_log("update: !!! write failed (%u+%u/%u) !!!",
			cnt, len, total);
		return -1;
	}

	cnt += len;

	if (cnt >= event)
	{
		_atcmd_fota_log("download: %u/%u", cnt, total);
		_atcmd_fota_event_callback(FOTA_EVT_DOWNLOAD, total, cnt);

		event += total / 10;
	}

	if (cnt == total)
	{
		enum FW_BIN fw_bin_type = g_atcmd_fota.params.fw_bin_type;

		g_atcmd_fota.info.fw_bin[fw_bin_type].size = total;

		cnt = 0;
	}

	return 0;
}

static int _atcmd_fota_fw_update (void)
{
	enum FW_BIN fw_bin_type = g_atcmd_fota.params.fw_bin_type;
	fw_bin_t *fw_bin = &g_atcmd_fota.info.fw_bin[fw_bin_type];

	_atcmd_fota_log("Updating firmware ...");

	if (!strstr(fw_bin->name, ".bin"))
	{
		_atcmd_fota_log("!!! invalid firmware name, %s !!!", fw_bin->name);
		return -1;
	}

	_atcmd_fota_event_callback(FOTA_EVT_BINARY, fw_bin->name);

	if (_atcmd_fota_httpc_get(g_atcmd_fota.params.server_url, fw_bin->name,
							g_atcmd_fota.recv_buf.addr, g_atcmd_fota.recv_buf.len,
							_atcmd_fota_fw_update_callback) == 0)
	{
		uint32_t max_fw_size = util_fota_get_max_fw_size();

		if (fw_bin->size == 0)
			_atcmd_fota_log("update: !!! no binary !!!");
		else
		{
			_atcmd_fota_log("update: %s size=%u crc=0x%08X", fw_bin->name, fw_bin->size, fw_bin->crc32);

			if (fw_bin->size > max_fw_size)
				_atcmd_fota_log("update: !!! binary size is greater than %u byte !!!", max_fw_size);
			else
			{
				uint32_t addr = util_fota_fw_addr();
				uint32_t crc = util_fota_cal_crc((uint8_t *)addr, fw_bin->size);

				if (crc != fw_bin->crc32)
					_atcmd_fota_log("update: !!! crc error (0x%08X) !!!", crc);
				else
				{
					if (util_fota_set_info(fw_bin->size, fw_bin->crc32) != 0)
					{
						_atcmd_fota_log("update: !!! set info failed !!!");
						return -1;
					}

					if (util_fota_set_ready(true) != 0)
					{
						_atcmd_fota_log("update: !!! set ready failed !!!");
						return -1;
					}

					_atcmd_fota_event_callback(FOTA_EVT_UPDATE, fw_bin->name, fw_bin->size, fw_bin->crc32);

					return 0;
				}
			}
		}
	}

	return -1;
}

static void _atcmd_fota_task (void *pvParameters)
{
	const bool compare_version = false;
	bool new_fw = false;
	bool failed = false;

	_atcmd_fota_log("task: run");

	memset(&g_atcmd_fota.info, 0, sizeof(atcmd_fota_info_t));

	while (g_atcmd_fota.enable && !failed)
	{
		if (g_atcmd_fota.params.check_time > 0)
		{
			_atcmd_fota_debug("task: delay=%d", g_atcmd_fota.params.check_time);

			_delay_ms(g_atcmd_fota.params.check_time * 1000);

			_atcmd_fota_debug("task: expire");

			if (g_atcmd_fota.params.check_time == 0)
				continue;
		}
		else
		{
			_atcmd_fota_debug("task: suspend");

			vTaskSuspend(NULL);

			_atcmd_fota_debug("task: resume");

			if (g_atcmd_fota.params.check_time > 0)
				continue;
		}

		if (g_atcmd_fota.enable)
		{
			if (strlen(g_atcmd_fota.params.bin_name) > 0)
			{
				fw_bin_t *fw_bin = &g_atcmd_fota.info.fw_bin[g_atcmd_fota.params.fw_bin_type];

				strcpy(fw_bin->name, g_atcmd_fota.params.bin_name);
				fw_bin->crc32 = g_atcmd_fota.params.bin_crc32;
				new_fw = true;
			}
			else if (_atcmd_fota_fw_check(g_atcmd_fota.params.server_url, compare_version, &new_fw) != 0)
			{
				failed = true;
				continue;
			}

			if (g_atcmd_fota.update && new_fw)
			{
				if (_atcmd_fota_fw_update() == 0)
					g_atcmd_fota.enable = false;
				else
					failed = true;
			}
		}
	}

	if (failed)
	{
		_atcmd_fota_log("failed");

		g_atcmd_fota.enable = false;
		g_atcmd_fota.update = false;

		_atcmd_fota_event_callback(FOTA_EVT_FAIL);
	}

	if (g_atcmd_fota.recv_buf.addr)
	{
		_atcmd_free(g_atcmd_fota.recv_buf.addr);

		g_atcmd_fota.recv_buf.addr = NULL;
		g_atcmd_fota.recv_buf.len = 0;
	}

	g_atcmd_fota.task = NULL;
	memset(&g_atcmd_fota.info, 0, sizeof(atcmd_fota_info_t));
	memset(&g_atcmd_fota.params, 0, sizeof(atcmd_fota_params_t));

	_atcmd_fota_log("task: delete");

	vTaskDelete(NULL);
}

#if 0
static void _atcmd_fota_print_params (atcmd_fota_params_t *params)
{
	_atcmd_fota_log("[ SET Parameters ]");
	_atcmd_fota_log(" - fw_bin_type : %d", params->fw_bin_type);
	_atcmd_fota_log(" - event_cb : %p", params->event_cb);
	_atcmd_fota_log(" - check_time : %d", params->check_time);
	_atcmd_fota_log(" - server_uri : %s", params->server_url);
	_atcmd_fota_log(" - bin_name : %s", params->bin_name);
	_atcmd_fota_log(" - bin_crc32 : %X", params->bin_crc32);
}
#else
#define _atcmd_fota_print_params(params)
#endif

static bool _atcmd_fota_valid_params (atcmd_fota_params_t *params)
{
	int len;

	if (!params)
		return false;

	_atcmd_fota_print_params(params);

	switch (params->fw_bin_type)
	{
		case FW_BIN_HSPI:
		case FW_BIN_UART:
		case FW_BIN_UART_HFC:
			if (params->event_cb)
				break;

		default:
			return false;
	}

	if (params->check_time < -1)
		return false;

	len = strlen(params->server_url);
	if (len > 0)
	{
		if (len > ATCMD_FOTA_SERVER_URL_LEN_MAX)
			return false;

		if (strncmp(params->server_url, "http://", 7) != 0)
#if defined(CONFIG_ATCMD_FOTA_HTTPS)
			if (strncmp(params->server_url, "https://", 8) != 0)
#endif				
				return false;
	}

	len = strlen(params->bin_name);
	if (len > 0)
	{
		if (len > ATCMD_FOTA_BIN_NAME_LEN_MAX)
			return false;

		if (params->check_time != 0)
			return false;

		if (strncmp(&params->bin_name[len - 4], ".bin", 4) != 0)
			return false;
	}

	return true;
}

static bool _atcmd_fota_support (void)
{
	return util_fota_is_support();
}

static int _atcmd_fota_enable (atcmd_fota_params_t *params)
{
	int32_t check_time = g_atcmd_fota.params.check_time;

	if (!g_atcmd_fota.recv_buf.addr)
	{
		char *buf;

		buf = _atcmd_malloc(ATCMD_FOTA_RECV_BUF_SIZE);
		if (!buf)
		{
			_atcmd_fota_log("enable: !!! recv_buf allocation failed !!!");
			return -1;
		}

		g_atcmd_fota.recv_buf.addr = buf;
		g_atcmd_fota.recv_buf.len = ATCMD_FOTA_RECV_BUF_SIZE;
	}

	g_atcmd_fota.params.fw_bin_type = params->fw_bin_type;
	g_atcmd_fota.params.event_cb = params->event_cb;

	g_atcmd_fota.params.check_time = params->check_time;

	if (strlen(params->server_url) > 0)
		strcpy(g_atcmd_fota.params.server_url, params->server_url);

	if (strlen(params->bin_name) > 0)
	{
		strcpy(g_atcmd_fota.params.bin_name, params->bin_name);
		g_atcmd_fota.params.bin_crc32 = params->bin_crc32;
	}

	if (g_atcmd_fota.enable)
	{
		_atcmd_fota_log("change: check_time=%d server_url=%s",
				g_atcmd_fota.params.check_time, g_atcmd_fota.params.server_url);

		if (strlen(g_atcmd_fota.params.bin_name) > 0)
		{
			_atcmd_fota_log("        bin_name=%s bin_crc32=0x%X",
				g_atcmd_fota.params.bin_name, g_atcmd_fota.params.bin_crc32);
		}

		if (check_time > 0)
		{
			_atcmd_fota_debug("task: abort");

			xTaskAbortDelay(g_atcmd_fota.task);
		}
		else
		{
			_atcmd_fota_debug("task: resume");

			vTaskResume(g_atcmd_fota.task);
		}
	}
	else
	{
		_atcmd_fota_log("enable: check_time=%d server_url=%s",
				g_atcmd_fota.params.check_time, g_atcmd_fota.params.server_url);

		if (strlen(g_atcmd_fota.params.bin_name) > 0)
		{
			_atcmd_fota_log("        bin_name=%s bin_crc32=0x%X",
				g_atcmd_fota.params.bin_name, g_atcmd_fota.params.bin_crc32);
		}

		g_atcmd_fota.enable = true;

		if (xTaskCreate(_atcmd_fota_task, "atcmd_fota",
						ATCMD_FOTA_TASK_STACK_SIZE, NULL,
						ATCMD_FOTA_TASK_PRIORITY,
						&g_atcmd_fota.task) != pdPASS)
		{
			_atcmd_fota_log("enable: xTaskCreate() failed");

			g_atcmd_fota.enable = false;

			if (g_atcmd_fota.recv_buf.addr)
			{
				_atcmd_free(g_atcmd_fota.recv_buf.addr);

				g_atcmd_fota.recv_buf.addr = NULL;
				g_atcmd_fota.recv_buf.len = 0;
			}

			return -1;
		}
	}

	return 0;
}

static int _atcmd_fota_disable (void)
{
	_atcmd_fota_log("disable");

	g_atcmd_fota.enable = false;
	g_atcmd_fota.update = false;

	if (g_atcmd_fota.task)
	{
		if (g_atcmd_fota.params.check_time > 0)
		{
			_atcmd_fota_debug("task: abort");

			xTaskAbortDelay(g_atcmd_fota.task);
		}
		else
		{
			_atcmd_fota_debug("task: resume");

			vTaskResume(g_atcmd_fota.task);
		}
	}

	return 0;
}

static int _atcmd_fota_update (void)
{
	_atcmd_fota_log("update");

	if (!g_atcmd_fota.enable)
	   return -1;

	if (!g_atcmd_fota.update)
	{
		g_atcmd_fota.update = true;

		if (g_atcmd_fota.params.check_time > 0)
		{
			_atcmd_fota_debug("task: abort");

			xTaskAbortDelay(g_atcmd_fota.task);
		}
		else
		{
			_atcmd_fota_debug("task: resume");

			vTaskResume(g_atcmd_fota.task);
		}
	}

	return 0;
}
/**********************************************************************************************/

int atcmd_fota_set_params (atcmd_fota_params_t *params)
{
	if (!_atcmd_fota_valid_params(params))
		return -EINVAL;

	if (!_atcmd_fota_support())
		return -1;

	if (params->check_time == -1)
		return _atcmd_fota_disable();

	return _atcmd_fota_enable(params);
}

int atcmd_fota_get_params (atcmd_fota_params_t *params)
{
	if (!params)
		return -1;

	if (!_atcmd_fota_support())
		return -1;

	memcpy(params, &g_atcmd_fota.params, sizeof(atcmd_fota_params_t));

	return 0;
}

int atcmd_fota_update_firmware (void)
{
	if (!_atcmd_fota_support())
		return -1;

	return _atcmd_fota_update();
}
