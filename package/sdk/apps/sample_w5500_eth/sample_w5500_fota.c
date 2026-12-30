/*
 * W5500 FOTA diagnostic path.
 *
 * The HTTP body length, every serial-flash write, the complete staged image,
 * and both metadata commit phases are verified before reboot.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "nrc_sdk.h"
#include "nrc_http_client.h"
#include "nrc_eth_if.h"
#include "hal_sflash.h"

#include "lwip/ip4.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/tcpip.h"

#include "cJSON.h"

#include "sample_w5500_fota.h"

#define HTTP_BUFFER_SIZE        2048U
#define MANIFEST_BUFFER_SIZE    1024U
#define FOTA_URL_SIZE           192U
#define FOTA_TASK_STACK_SIZE    ((8U * 1024U) / sizeof(StackType_t))
#define FOTA_TASK_PRIORITY      (tskIDLE_PRIORITY + 1)
#define NETWORK_POLL_MS         500U
#define NETWORK_LOG_POLLS       20U
#define ERASE_VERIFY_LOG_BYTES  (256U * 1024U)

extern struct netif eth_netif;
extern struct netif br_netif;

typedef int (*http_body_cb_t)(const uint8_t *data, uint32_t length,
							  uint32_t content_length, void *arg);

typedef struct {
	VERSION_T version;
	bool force;
	uint32_t crc;
	char firmware_url[FOTA_URL_SIZE];
} fota_update_t;

typedef struct {
	char data[MANIFEST_BUFFER_SIZE + 1U];
	uint32_t length;
} manifest_body_t;

typedef struct {
	uint32_t expected;
	uint32_t written;
	uint32_t chunks;
} firmware_body_t;

static char s_http_buffer[HTTP_BUFFER_SIZE + 1U];
static uint8_t s_verify_buffer[HTTP_BUFFER_SIZE];

static int ascii_equal_nocase(const char *left, const char *right, size_t length)
{
	size_t i;

	for (i = 0; i < length; i++) {
		char a = left[i];
		char b = right[i];

		if (a >= 'A' && a <= 'Z')
			a = (char)(a - 'A' + 'a');
		if (b >= 'A' && b <= 'Z')
			b = (char)(b - 'A' + 'a');
		if (a != b)
			return 0;
	}

	return 1;
}

static uint32_t find_header_end(const char *data, uint32_t length)
{
	uint32_t i;

	if (length < 4U)
		return 0;

	for (i = 0; i <= length - 4U; i++) {
		if (memcmp(data + i, "\r\n\r\n", 4U) == 0)
			return i + 4U;
	}

	return 0;
}

static const char *find_crlf(const char *start, const char *end)
{
	const char *cursor;

	for (cursor = start; cursor + 1 < end; cursor++) {
		if (cursor[0] == '\r' && cursor[1] == '\n')
			return cursor;
	}

	return NULL;
}

static int parse_content_length(const char *line, const char *line_end,
								uint32_t *content_length)
{
	static const char field[] = "Content-Length";
	const char *cursor;
	uint32_t value = 0;
	bool has_digit = false;

	if ((size_t)(line_end - line) <= sizeof(field) - 1U ||
		!ascii_equal_nocase(line, field, sizeof(field) - 1U) ||
		line[sizeof(field) - 1U] != ':') {
		return 0;
	}

	cursor = line + sizeof(field);
	while (cursor < line_end && (*cursor == ' ' || *cursor == '\t'))
		cursor++;

	while (cursor < line_end && *cursor >= '0' && *cursor <= '9') {
		uint32_t digit = (uint32_t)(*cursor - '0');

		if (value > (UINT32_MAX - digit) / 10U)
			return -1;
		value = value * 10U + digit;
		has_digit = true;
		cursor++;
	}

	while (cursor < line_end && (*cursor == ' ' || *cursor == '\t'))
		cursor++;

	if (!has_digit || cursor != line_end)
		return -1;

	*content_length = value;
	return 1;
}

static int parse_http_header(const char *header, uint32_t header_length,
							 uint32_t *content_length)
{
	char status_line[96];
	const char *header_end = header + header_length;
	const char *line_end;
	const char *line;
	bool found_length = false;
	int status_code = 0;

	line_end = find_crlf(header, header_end);
	if (!line_end || (size_t)(line_end - header) >= sizeof(status_line))
		return -1;

	memcpy(status_line, header, (size_t)(line_end - header));
	status_line[line_end - header] = '\0';
	if (sscanf(status_line, "HTTP/%*s %d", &status_code) != 1 ||
		status_code != 200) {
		nrc_usr_print("[FOTA][HTTP] invalid status: %s\n", status_line);
		return -1;
	}

	line = line_end + 2;
	while (line < header_end) {
		int parsed;
		uint32_t value;

		line_end = find_crlf(line, header_end);
		if (!line_end)
			return -1;
		if (line_end == line)
			break;

		parsed = parse_content_length(line, line_end, &value);
		if (parsed < 0 || (parsed > 0 && found_length)) {
			nrc_usr_print("[FOTA][HTTP] invalid Content-Length header\n");
			return -1;
		}
		if (parsed > 0) {
			*content_length = value;
			found_length = true;
		}

		line = line_end + 2;
	}

	if (!found_length) {
		nrc_usr_print("[FOTA][HTTP] Content-Length is required\n");
		return -1;
	}

	return 0;
}

static int http_get_stream(const char *url, http_body_cb_t body_cb, void *arg,
						   uint32_t *response_length)
{
	con_handle_t handle = INVALID_HANDLE;
	httpc_data_t data;
	httpc_ret_e http_ret;
	uint32_t header_used = 0;
	uint32_t content_length = 0;
	uint32_t content_done = 0;
	uint32_t empty_receives = 0;
	bool header_done = false;
	int result = -1;

	memset(&data, 0, sizeof(data));
	memset(s_http_buffer, 0, sizeof(s_http_buffer));
	data.data_in = s_http_buffer;
	data.data_in_length = HTTP_BUFFER_SIZE;

	nrc_usr_print("[FOTA][HTTP] GET %s\n", url);
	http_ret = nrc_httpc_get(&handle, url, NULL, &data, NULL);
	if (http_ret != HTTPC_RET_OK) {
		nrc_usr_print("[FOTA][HTTP] request failed: %d\n", http_ret);
		goto out;
	}

	while (1) {
		uint32_t received;

		if (data.recved_size < 0) {
			nrc_usr_print("[FOTA][HTTP] invalid received size: %d\n",
						  data.recved_size);
			goto out;
		}
		received = (uint32_t)data.recved_size;
		if (received > data.data_in_length) {
			nrc_usr_print("[FOTA][HTTP] receive exceeds supplied buffer\n");
			goto out;
		}

		if (received == 0U) {
			empty_receives++;
			if (empty_receives > 3U) {
				nrc_usr_print("[FOTA][HTTP] repeated empty response\n");
				goto out;
			}
		} else {
			empty_receives = 0;
		}

		if (!header_done) {
			uint32_t header_length;
			uint32_t first_body_length;

			if (received > HTTP_BUFFER_SIZE - header_used) {
				nrc_usr_print("[FOTA][HTTP] response header overflow\n");
				goto out;
			}
			header_used += received;
			s_http_buffer[header_used] = '\0';

			header_length = find_header_end(s_http_buffer, header_used);
			if (header_length != 0U) {
				if (parse_http_header(s_http_buffer, header_length,
								  &content_length) != 0) {
					goto out;
				}
				if (content_length == 0U) {
					nrc_usr_print("[FOTA][HTTP] empty response body\n");
					goto out;
				}

				header_done = true;
				first_body_length = header_used - header_length;
				if (first_body_length > content_length) {
					nrc_usr_print("[FOTA][HTTP] body exceeds Content-Length\n");
					goto out;
				}
				if (first_body_length > 0U && body_cb &&
					body_cb((uint8_t *)s_http_buffer + header_length,
							first_body_length, content_length, arg) != 0) {
					goto out;
				}
				content_done = first_body_length;
			}
		} else if (received > 0U) {
			if (received > content_length - content_done) {
				nrc_usr_print("[FOTA][HTTP] body exceeds Content-Length\n");
				goto out;
			}
			if (body_cb && body_cb((uint8_t *)data.data_in, received,
								content_length, arg) != 0) {
				goto out;
			}
			content_done += received;
		}

		if (header_done && content_done == content_length) {
			result = 0;
			break;
		}

		if (header_done) {
			data.data_in = s_http_buffer;
			data.data_in_length = HTTP_BUFFER_SIZE;
		} else {
			if (header_used == HTTP_BUFFER_SIZE) {
				nrc_usr_print("[FOTA][HTTP] response header overflow\n");
				goto out;
			}
			data.data_in = s_http_buffer + header_used;
			data.data_in_length = HTTP_BUFFER_SIZE - header_used;
		}
		data.recved_size = 0;

		http_ret = nrc_httpc_recv_response(&handle, &data);
		if (http_ret != HTTPC_RET_OK) {
			if (http_ret == HTTPC_RET_CON_CLOSED && header_done &&
				content_done == content_length) {
				result = 0;
			} else {
				nrc_usr_print("[FOTA][HTTP] receive failed: %d, body=%u/%u\n",
							  http_ret, content_done, content_length);
			}
			break;
		}
	}

out:
	nrc_httpc_close(&handle);
	if (response_length)
		*response_length = content_length;
	if (result == 0)
		nrc_usr_print("[FOTA][HTTP] complete: %u/%u bytes\n",
					  content_done, content_length);
	return result;
}

static int join_url(char *output, size_t output_size, const char *base,
					const char *path)
{
	int length;

	if (!base || !path || base[0] == '\0' || path[0] == '\0')
		return -1;

	if (strncmp(path, "http://", 7U) == 0 ||
		strncmp(path, "https://", 8U) == 0) {
		length = snprintf(output, output_size, "%s", path);
	} else if (base[strlen(base) - 1U] == '/') {
		length = snprintf(output, output_size, "%s%s", base, path);
	} else {
		length = snprintf(output, output_size, "%s/%s", base, path);
	}

	return (length < 0 || (size_t)length >= output_size) ? -1 : 0;
}

static int parse_hex_u32(const char *text, uint32_t *value)
{
	uint32_t parsed = 0;
	uint32_t digits = 0;

	if (!text || !value || text[0] == '\0')
		return -1;
	if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
		text += 2;

	while (*text != '\0') {
		uint32_t digit;

		if (*text >= '0' && *text <= '9')
			digit = (uint32_t)(*text - '0');
		else if (*text >= 'a' && *text <= 'f')
			digit = (uint32_t)(*text - 'a') + 10U;
		else if (*text >= 'A' && *text <= 'F')
			digit = (uint32_t)(*text - 'A') + 10U;
		else
			return -1;

		if (digits >= 8U)
			return -1;
		parsed = (parsed << 4) | digit;
		digits++;
		text++;
	}

	if (digits == 0U)
		return -1;
	*value = parsed;
	return 0;
}

static int verify_wired_route(const char *url)
{
	char host[16];
	const char *host_start;
	const char *host_end;
	struct netif *expected_netif;
	struct netif *route_netif;
	ip4_addr_t server_addr;
	size_t host_length;

	if (!url || strncmp(url, "http://", 7U) != 0) {
		nrc_usr_print("[FOTA][NET] diagnostic client requires an HTTP IPv4 URL\n");
		return -1;
	}

	host_start = url + 7;
	host_end = host_start;
	while (*host_end != '\0' && *host_end != ':' && *host_end != '/')
		host_end++;
	host_length = (size_t)(host_end - host_start);
	if (host_length == 0U || host_length >= sizeof(host)) {
		nrc_usr_print("[FOTA][NET] server must use a numeric IPv4 address\n");
		return -1;
	}

	memcpy(host, host_start, host_length);
	host[host_length] = '\0';
	if (!ip4addr_aton(host, &server_addr)) {
		nrc_usr_print("[FOTA][NET] server must use a numeric IPv4 address: %s\n",
					  host);
		return -1;
	}

	expected_netif = nrc_eth_get_network_mode() == NRC_NETWORK_MODE_BRIDGE ?
					 &br_netif : &eth_netif;
	LOCK_TCPIP_CORE();
	route_netif = ip4_route(&server_addr);
	UNLOCK_TCPIP_CORE();
	if (route_netif != expected_netif) {
		nrc_usr_print("[FOTA][NET] URL does not route through W5500: %s\n", url);
		return -1;
	}

	nrc_usr_print("[FOTA][NET] %s route verified for %s\n",
				  expected_netif == &br_netif ? "bridge" : "W5500",
				  host);
	return 0;
}

static int manifest_body_callback(const uint8_t *data, uint32_t length,
								  uint32_t content_length, void *arg)
{
	manifest_body_t *manifest = (manifest_body_t *)arg;

	if (content_length > MANIFEST_BUFFER_SIZE ||
		length > MANIFEST_BUFFER_SIZE - manifest->length) {
		nrc_usr_print("[FOTA][MANIFEST] response is too large\n");
		return -1;
	}

	memcpy(manifest->data + manifest->length, data, length);
	manifest->length += length;
	manifest->data[manifest->length] = '\0';
	return 0;
}

static int parse_version(const char *text, VERSION_T *version)
{
	unsigned int major;
	unsigned int minor;
	unsigned int patch;
	char tail;

	if (sscanf(text, "%u.%u.%u%c", &major, &minor, &patch, &tail) != 3 ||
		major > UINT8_MAX || minor > UINT8_MAX || patch > UINT8_MAX) {
		return -1;
	}

	version->major = (uint8_t)major;
	version->minor = (uint8_t)minor;
	version->patch = (uint8_t)patch;
	return 0;
}

static int parse_manifest(manifest_body_t *manifest, fota_update_t *update)
{
	cJSON *root;
	cJSON *item;

	root = cJSON_Parse(manifest->data);
	if (!root) {
		nrc_usr_print("[FOTA][MANIFEST] invalid JSON\n");
		return -1;
	}

	item = cJSON_GetObjectItem(root, "version");
	if (!item || !item->valuestring ||
		parse_version(item->valuestring, &update->version) != 0) {
		nrc_usr_print("[FOTA][MANIFEST] invalid version\n");
		goto fail;
	}

	item = cJSON_GetObjectItem(root, "crc");
	if (!item || !item->valuestring) {
		nrc_usr_print("[FOTA][MANIFEST] invalid crc\n");
		goto fail;
	}
	if (parse_hex_u32(item->valuestring, &update->crc) != 0) {
		nrc_usr_print("[FOTA][MANIFEST] invalid crc\n");
		goto fail;
	}

	item = cJSON_GetObjectItem(root, "fw_name");
	if (!item || !item->valuestring || item->valuestring[0] == '\0' ||
		join_url(update->firmware_url, sizeof(update->firmware_url),
				 W5500_FOTA_SERVER_URL, item->valuestring) != 0) {
		nrc_usr_print("[FOTA][MANIFEST] invalid fw_name\n");
		goto fail;
	}

	item = cJSON_GetObjectItem(root, "force");
	if (item && item->valuestring)
		update->force = atoi(item->valuestring) != 0;
	else if (item)
		update->force = item->valueint != 0;

	cJSON_Delete(root);
	return 0;

fail:
	cJSON_Delete(root);
	return -1;
}

static bool version_is_newer(const VERSION_T *target, const VERSION_T *current)
{
	if (target->major != current->major)
		return target->major > current->major;
	if (target->minor != current->minor)
		return target->minor > current->minor;
	return target->patch > current->patch;
}

static int verify_staging_erased(uint32_t length)
{
	uint32_t offset = 0;
	uint32_t next_log = ERASE_VERIFY_LOG_BYTES;

	while (offset < length) {
		uint32_t chunk = length - offset;
		uint32_t i;
		int ret;

		if (chunk > sizeof(s_verify_buffer))
			chunk = sizeof(s_verify_buffer);

		/* A no-op read must not leave a buffer that already looks erased. */
		memset(s_verify_buffer, 0x00, chunk);
		ret = util_fota_read(offset, s_verify_buffer, chunk);
		if (ret != 0) {
			nrc_usr_print("[FOTA][ERASE] read failed: offset=%u len=%u ret=%d\n",
						  offset, chunk, ret);
			return -1;
		}

		for (i = 0; i < chunk; i++) {
			if (s_verify_buffer[i] != UINT8_MAX) {
				nrc_usr_print("[FOTA][ERASE] not erased: flash_offset=%u "
						  "value=0x%02x\n",
						  offset + i, s_verify_buffer[i]);
				return -1;
			}
		}

		offset += chunk;
		if (offset >= next_log && offset < length) {
			nrc_usr_print("[FOTA][ERASE] verified %u/%u bytes\n",
						  offset, length);
			next_log += ERASE_VERIFY_LOG_BYTES;
		}
	}

	nrc_usr_print("[FOTA][ERASE] verified erased: %u bytes\n", length);
	return 0;
}

static int firmware_body_callback(const uint8_t *data, uint32_t length,
								  uint32_t content_length, void *arg)
{
	firmware_body_t *firmware = (firmware_body_t *)arg;
	uint32_t i;
	int ret;

	if (firmware->expected == 0U) {
		firmware->expected = content_length;
		if (content_length > util_fota_get_max_fw_size()) {
			nrc_usr_print("[FOTA][WRITE] image too large: %u > %u\n",
						  content_length, util_fota_get_max_fw_size());
			return -1;
		}
	} else if (firmware->expected != content_length) {
		nrc_usr_print("[FOTA][WRITE] Content-Length changed\n");
		return -1;
	}

	if (length > firmware->expected - firmware->written ||
		length > sizeof(s_verify_buffer)) {
		nrc_usr_print("[FOTA][WRITE] invalid body length\n");
		return -1;
	}

//	nrc_usr_print("[FOTA][WRITE] Delay 100ms\n");
//	_delay_ms(100);
	ret = util_fota_write(firmware->written, (uint8_t *)data, length);
	if (ret != 0) {
		nrc_usr_print("[FOTA][WRITE] write failed: offset=%u len=%u ret=%d\n",
					  firmware->written, length, ret);
		return -1;
	}

	for (i = 0; i < length; i++)
		s_verify_buffer[i] = (uint8_t)~data[i];
	ret = util_fota_read(firmware->written, s_verify_buffer, length);
	if (ret != 0) {
		nrc_usr_print("[FOTA][VERIFY] read failed: offset=%u len=%u ret=%d\n",
					  firmware->written, length, ret);
		return -1;
	}

	if (memcmp(s_verify_buffer, data, length) != 0) {
		for (i = 0; i < length; i++) {
			if (s_verify_buffer[i] != data[i]) {
				nrc_usr_print("[FOTA][VERIFY] mismatch: flash_offset=%u "
						  "download=0x%02x flash=0x%02x\n",
						  firmware->written + i, data[i], s_verify_buffer[i]);
				break;
			}
		}
		return -1;
	}

	firmware->written += length;
	firmware->chunks++;
	nrc_usr_print("[FOTA][WRITE] chunk=%u len=%u total=%u/%u\n",
				  firmware->chunks, length, firmware->written,
				  firmware->expected);
	return 0;
}

static int read_fota_metadata(FOTA_INFO *info)
{
	uint32_t flags;
	uint32_t read_length;

	flags = system_irq_save();
	read_length = nrc_sf_read(util_fota_fw_info_addr(), (uint8_t *)info,
						  sizeof(*info));
	system_irq_restore(flags);

	return read_length == sizeof(*info) ? 0 : -1;
}

static int verify_fota_metadata(const char *phase, uint32_t length,
								uint32_t crc, uint32_t ready)
{
	FOTA_INFO info;

	info.fw_length = ~length;
	info.crc = ~crc;
	info.ready = ~ready;
	if (read_fota_metadata(&info) != 0) {
		nrc_usr_print("[FOTA][META] %s read failed at 0x%08x\n", phase,
					  util_fota_fw_info_addr());
		return -1;
	}

	nrc_usr_print("[FOTA][META] %s addr=0x%08x len=%u crc=0x%08x "
				  "ready=0x%08x\n",
				  phase, util_fota_fw_info_addr(), info.fw_length,
				  info.crc, info.ready);

	if (info.fw_length != length || info.crc != crc || info.ready != ready) {
		nrc_usr_print("[FOTA][META] %s mismatch; expected len=%u "
					  "crc=0x%08x ready=0x%08x\n",
					  phase, length, crc, ready);
		return -1;
	}

	return 0;
}

static int verify_ready_is_clear(const char *phase)
{
	FOTA_INFO info;

	memset(&info, 0xA5, sizeof(info));
	info.ready = FOTA_READY;
	if (read_fota_metadata(&info) != 0) {
		nrc_usr_print("[FOTA][META] %s read failed\n", phase);
		return -1;
	}

	nrc_usr_print("[FOTA][META] %s len=%u crc=0x%08x ready=0x%08x\n",
				  phase, info.fw_length, info.crc, info.ready);
	return info.ready == FOTA_READY ? -1 : 0;
}

static int clear_ready_safely(void)
{
	uint32_t attempt;

	for (attempt = 1; attempt <= 3U; attempt++) {
		nrc_usr_print("[FOTA][META] clear-ready attempt %u\n", attempt);
		util_fota_set_ready(false);
		if (verify_ready_is_clear("clear_ready") == 0)
			return 0;
	}

	nrc_usr_print("[FOTA][META] clear-ready retry failed; erasing info\n");
	util_fota_erase_info();
	return verify_ready_is_clear("erase_info");
}

static nrc_err_t run_w5500_fota(void)
{
	manifest_body_t manifest;
	firmware_body_t firmware;
	fota_update_t update;
	VERSION_T *current_version;
	char manifest_url[FOTA_URL_SIZE];
	uint32_t manifest_length = 0;
	uint32_t firmware_length = 0;
	uint32_t staged_crc;
	uint32_t committed_crc;
	uint32_t max_size;
	bool wdt_disabled = false;
	bool ready_committed = false;
	int ret;

	memset(&manifest, 0, sizeof(manifest));
	memset(&firmware, 0, sizeof(firmware));
	memset(&update, 0, sizeof(update));

	if (!nrc_fota_is_support()) {
		nrc_usr_print("[FOTA] serial flash does not support FOTA\n");
		return NRC_FAIL;
	}

	if (join_url(manifest_url, sizeof(manifest_url), W5500_FOTA_SERVER_URL,
				 W5500_FOTA_MANIFEST_NAME) != 0) {
		nrc_usr_print("[FOTA] manifest URL is too long\n");
		return NRC_FAIL;
	}
	if (verify_wired_route(manifest_url) != 0)
		return NRC_FAIL;

	ret = http_get_stream(manifest_url, manifest_body_callback, &manifest,
						  &manifest_length);
	if (ret != 0 || manifest.length != manifest_length ||
		parse_manifest(&manifest, &update) != 0) {
		nrc_usr_print("[FOTA] manifest download/parse failed\n");
		return NRC_FAIL;
	}
	if (verify_wired_route(update.firmware_url) != 0)
		return NRC_FAIL;

	current_version = nrc_get_app_version();
	nrc_usr_print("[FOTA] current=%u.%u.%u target=%u.%u.%u force=%u\n",
				  current_version->major, current_version->minor,
				  current_version->patch, update.version.major,
				  update.version.minor, update.version.patch, update.force);
	nrc_usr_print("[FOTA] expected_crc=0x%08x firmware=%s\n",
				  update.crc, update.firmware_url);

	if (!update.force && !version_is_newer(&update.version, current_version)) {
		nrc_usr_print("[FOTA] no update required\n");
		return NRC_SUCCESS;
	}

	max_size = util_fota_get_max_fw_size();
	nrc_usr_print("[FOTA] staged_addr=0x%08x max_size=%u metadata_addr=0x%08x\n",
				  util_fota_fw_addr(), max_size, util_fota_fw_info_addr());

	system_wdt_deinit();
	wdt_disabled = true;

	nrc_usr_print("[FOTA] erasing %u-byte staging area\n", max_size);
	ret = util_fota_erase(0, max_size);
	if (ret != 0) {
		nrc_usr_print("[FOTA] staging erase failed: %d\n", ret);
		goto fail;
	}
	if (verify_staging_erased(max_size) != 0) {
		nrc_usr_print("[FOTA] staging erase verification failed\n");
		goto fail;
	}

	ret = http_get_stream(update.firmware_url, firmware_body_callback, &firmware,
						  &firmware_length);
	if (ret != 0 || firmware_length == 0U ||
		firmware.written != firmware_length ||
		firmware.expected != firmware_length) {
		nrc_usr_print("[FOTA] incomplete firmware: received=%u expected=%u "
					  "http=%u\n",
					  firmware.written, firmware.expected, firmware_length);
		goto fail;
	}

	staged_crc = util_fota_cal_crc((uint8_t *)util_fota_fw_addr(),
								 firmware_length);
	nrc_usr_print("[FOTA][CRC] staged=0x%08x expected=0x%08x length=%u\n",
				  staged_crc, update.crc, firmware_length);
	if (staged_crc != update.crc) {
		nrc_usr_print("[FOTA][CRC] staged flash CRC mismatch; reboot blocked\n");
		goto fail;
	}

	ret = util_fota_set_info(firmware_length, update.crc);
	if (ret != 0 || verify_fota_metadata("set_info", firmware_length,
									 update.crc, UINT32_MAX) != 0) {
		nrc_usr_print("[FOTA][META] info commit failed; reboot blocked\n");
		goto fail;
	}

	ret = util_fota_set_ready(true);
	ready_committed = true;
	if (ret != 0 || verify_fota_metadata("set_ready", firmware_length,
									 update.crc, FOTA_READY) != 0) {
		nrc_usr_print("[FOTA][META] ready commit failed; reboot blocked\n");
		goto fail;
	}

	committed_crc = util_fota_cal_crc((uint8_t *)util_fota_fw_addr(),
									firmware_length);
	nrc_usr_print("[FOTA][CRC] after_metadata=0x%08x expected=0x%08x\n",
				  committed_crc, update.crc);
	if (committed_crc != update.crc) {
		nrc_usr_print("[FOTA][CRC] flash changed during metadata commit; "
					  "reboot blocked\n");
		goto fail;
	}

	nrc_usr_print("[FOTA][PASS] body=%u staged CRC and metadata verified\n",
				  firmware_length);
	nrc_usr_print("[FOTA] rebooting into staged firmware\n");
	vTaskDelay(pdMS_TO_TICKS(100U));
	util_fota_reboot_firmware();
	return NRC_SUCCESS;

fail:
	if (ready_committed) {
		nrc_usr_print("[FOTA][META] clearing ready flag after failure\n");
		if (clear_ready_safely() != 0) {
			nrc_usr_print("[FOTA][CRITICAL] ready flag could not be cleared; "
						  "WDT remains disabled\n");
			while (1)
				vTaskDelay(pdMS_TO_TICKS(1000U));
		}
	}
	if (wdt_disabled)
		system_wdt_init();
	nrc_usr_print("[FOTA][FAIL] update stopped without reboot\n");
	return NRC_FAIL;
}

static void wait_for_wired_network(void)
{
	struct netif *ip_netif;
	uint32_t polls = 0;

	ip_netif = nrc_eth_get_network_mode() == NRC_NETWORK_MODE_BRIDGE ?
			   &br_netif : &eth_netif;

	while (!netif_is_up(&eth_netif) || !netif_is_link_up(&eth_netif) ||
		   !netif_is_up(ip_netif) || ip4_addr_isany(netif_ip4_addr(ip_netif))) {
		if ((polls % NETWORK_LOG_POLLS) == 0U) {
			nrc_usr_print("[FOTA][NET] waiting for W5500 link and %s IP\n",
						  ip_netif == &br_netif ? "bridge" : "ethernet");
		}
		polls++;
		vTaskDelay(pdMS_TO_TICKS(NETWORK_POLL_MS));
	}

	nrc_usr_print("[FOTA][NET] wired path ready: %s\n",
				  ip4addr_ntoa(netif_ip4_addr(ip_netif)));
}

static void w5500_fota_task(void *arg)
{
	(void)arg;
	wait_for_wired_network();
	run_w5500_fota();
	vTaskDelete(NULL);
}

void sample_w5500_fota_start(void)
{
	if (xTaskCreate(w5500_fota_task, "w5500_fota", FOTA_TASK_STACK_SIZE,
					NULL, FOTA_TASK_PRIORITY, NULL) != pdPASS) {
		nrc_usr_print("[FOTA] failed to create FOTA task\n");
	}
}
