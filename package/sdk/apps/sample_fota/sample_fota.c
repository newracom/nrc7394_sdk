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

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "nrc_sdk.h"
#include "nrc_lwip.h"
#include "wifi_config_setup.h"
#include "wifi_connect_common.h"
#include "sample_fota_version.h"

#include "nrc_http_client.h"

#include "cJSON.h"

#if defined( SUPPORT_MBEDTLS )
#include "fota_certs.h"
#endif

//#define RUN_HTTPS
#if defined( SUPPORT_HTTPS_CLIENT ) && defined( RUN_HTTPS )
#define SERVER_URL "https://192.168.200.1:4443/"
#else
#define SERVER_URL "http://192.168.200.1:8080/"
#endif

#define CHECK_VER_URL SERVER_URL "version" // Unique URL for retrieving the version information
#define CHUNK_SIZE 2048
#define FOTA_HTTP_CLOSE_HEADER "Connection: close\r\n"

typedef struct {
	VERSION_T version;
	uint8_t force;
	uint32_t crc;
	char fw_url[128];
} update_info_t;

update_info_t update_info;


static void parseVersionString(const char* versionString, size_t versionStringLen, VERSION_T* parsedVersion) {
    char versionCopy[128];
    size_t copyLen = versionStringLen < sizeof(versionCopy) ? versionStringLen : sizeof(versionCopy) - 1;
    strncpy(versionCopy, versionString, copyLen);
    versionCopy[copyLen] = '\0';

    char* token = strtok(versionCopy, ".");
    if (token != NULL)
        parsedVersion->major = atoi(token);

    token = strtok(NULL, ".");
    if (token != NULL)
        parsedVersion->minor = atoi(token);

    token = strtok(NULL, ".");
    if (token != NULL)
        parsedVersion->patch = atoi(token);
}

static  bool isCurrentVersionLower(VERSION_T* parsedVersion) {
	 VERSION_T targetVersion = *parsedVersion;
	 VERSION_T currentVersion = *nrc_get_app_version();

	 if (currentVersion.major < targetVersion.major)
		 return true;
	 else if (currentVersion.major == targetVersion.major && currentVersion.minor < targetVersion.minor)
		 return true;
	 else if (currentVersion.major == targetVersion.major && currentVersion.minor == targetVersion.minor && currentVersion.patch < targetVersion.patch)
		 return true;
	 else
		 return false;
 }

int get_json_str_value(cJSON *cjson, char *key, char **value)
{
	cJSON *cjson_obj = NULL;

	cjson_obj = cJSON_GetObjectItem(cjson, key);
	if (cjson_obj && cjson_obj->valuestring) {
		*value = strdup(cjson_obj->valuestring);
		if (!*value) {
			nrc_usr_print("[%s] Failed to allocate %s.\n", __func__, key);
			return 0;
		}
		return 1;
	} else {
		nrc_usr_print("[%s] %s not found in json\n", __func__, key);
		return 0;
	}
}

static bool parse_content_length(const char *data, uint32_t data_len,
								uint32_t *content_length);
static char *find_http_body(char *data, uint32_t data_len);

static bool parse_response_version(char *data, uint32_t length)
{
	cJSON *cjson = NULL;
	char *version = NULL;
	char *crc = NULL;
	char *fw_url = NULL;
	char *force = NULL;
	char *body;
	uint32_t header_length;
	uint32_t body_length = 0;
	int url_length;
	bool parsed = false;

	memset(&update_info, 0, sizeof(update_info));

	body = find_http_body(data, length);
	if (!body) {
		nrc_usr_print("[%s] Invalid or incomplete HTTP header.\n", __func__);
		goto exit;
	}

	header_length = (uint32_t)(body - data);
	if (!parse_content_length(data, header_length, &body_length) ||
			body_length != length - header_length) {
		nrc_usr_print("[%s] Invalid HTTP body length: received=%u declared=%u.\n",
			__func__, length - header_length, body_length);
		goto exit;
	}

	nrc_usr_print("[%s] version data :\n %.*s\n", __func__,
		(int)body_length, body);
	cjson = cJSON_ParseWithLength(body, body_length);

	if (cjson) {
		if (get_json_str_value(cjson, "version", &version)) {
			nrc_usr_print("[%s] version : %s\n", __func__, version);
			parseVersionString(version, strlen(version), &update_info.version);
		} else {
			goto exit;
		}

		if (get_json_str_value(cjson, "crc", &crc)) {
			nrc_usr_print("[%s] crc : %s\n", __func__, crc);
			update_info.crc = strtoul(crc, NULL, 16);
		} else {
			goto exit;
		}

		if (get_json_str_value(cjson, "fw_name", &fw_url)) {
			nrc_usr_print("[%s] URL : %s\n", __func__, fw_url);
			url_length = snprintf(update_info.fw_url,
				sizeof(update_info.fw_url), "%s%s", SERVER_URL, fw_url);
			if (url_length < 0 ||
					(uint32_t)url_length >= sizeof(update_info.fw_url)) {
				nrc_usr_print("[%s] Firmware URL is too long.\n", __func__);
				goto exit;
			}
		} else {
			goto exit;
		}

		if (get_json_str_value(cjson, "force", &force)) {
			nrc_usr_print("[%s] force : %s\n", __func__, force);
			update_info.force = atoi(force);
		} else {
			/* set default update mode */
			update_info.force = 0;
		}
		parsed = true;
	} else{
		nrc_usr_print("[%s] JSON parse error\n", __func__);
	}

exit:
	if (cjson)
		cJSON_Delete(cjson);

	if (version)
		free(version);

	if (crc)
		free(crc);

	if (fw_url)
		free(fw_url);

	if (force)
		free(force);

	if (parsed) {
		nrc_usr_print("[%s] version: %d.%d.%d, crc: %x fw_url: %s force: %u\n",
			__func__,  update_info.version.major, update_info.version.minor,update_info.version.patch,
			update_info.crc, update_info.fw_url,
			(unsigned int)update_info.force);
	}

	return parsed;
}

static uint32_t fw_len;

static bool parse_content_length(const char *data, uint32_t data_len,
								uint32_t *content_length)
{
	static const char field[] = "Content-Length:";
	const uint32_t field_len = sizeof(field) - 1;
	uint32_t line = 0;
	bool found = false;

	if (!data || !content_length)
		return false;

	while (line < data_len) {
		uint32_t line_end = line;
		uint32_t cursor;
		uint32_t value = 0;
		bool has_digit = false;

		while (line_end < data_len) {
			if (data_len - line_end >= 2U &&
					data[line_end] == '\r' && data[line_end + 1] == '\n')
				break;
			line_end++;
		}
		if (line_end == data_len)
			return false;
		if (line_end == line)
			break;

		if (line_end - line < field_len ||
				strncasecmp(data + line, field, field_len) != 0) {
			line = line_end + 2U;
			continue;
		}
		if (found)
			return false;

		cursor = line + field_len;
		while (cursor < line_end &&
				(data[cursor] == ' ' || data[cursor] == '\t'))
			cursor++;

		while (cursor < line_end &&
				data[cursor] >= '0' && data[cursor] <= '9') {
			uint32_t digit = (uint32_t)(data[cursor] - '0');
			if (value > (UINT32_MAX - digit) / 10U)
				return false;
			value = value * 10U + digit;
			has_digit = true;
			cursor++;
		}
		while (cursor < line_end &&
				(data[cursor] == ' ' || data[cursor] == '\t'))
			cursor++;
		if (!has_digit || cursor != line_end || value == 0U)
			return false;

		*content_length = value;
		found = true;
		line = line_end + 2U;
	}

	return found;
}

static bool parse_response_content(const char *data, uint32_t data_len)
{
	fw_len = 0;
	if (!parse_content_length(data, data_len, &fw_len))
		return false;

	nrc_usr_print("[%s] fw_len = %u\n\n", __func__, fw_len);
	return true;
}

static bool fota_chunk_is_valid(uint32_t offset, uint32_t len, uint32_t total)
{
	return len > 0 && offset < total && len <= (total - offset);
}

static char *find_http_body(char *data, uint32_t data_len)
{
	uint32_t i;

	if (!data || data_len < 4U)
		return NULL;

	for (i = 0; i <= data_len - 4U; i++) {
		if (memcmp(data + i, "\r\n\r\n", 4) == 0)
			return data + i + 4;
	}

	return NULL;
}

static void connect_to_ap(WIFI_CONFIG *param)
{
	SCAN_RESULTS results;

	int i = 0;
	int ssid_found =false;

	/* set initial wifi configuration */
	while(1){
		if (wifi_init(param)== WIFI_SUCCESS) {
			nrc_usr_print ("[%s] wifi_init Success !! \n", __func__);
			break;
		} else {
			nrc_usr_print ("[%s] wifi_init Failed !! \n", __func__);
			_delay_ms(1000);
		}
	}

	/* find AP */
	while(1){
		if (nrc_wifi_scan(0) == WIFI_SUCCESS){
			if (nrc_wifi_scan_results(0, &results)== WIFI_SUCCESS) {
				/* Find the ssid in scan results */
				for(i=0; i<results.n_result ; i++){
					if((strcmp((char*)param->ssid, (char*)results.result[i].ssid)== 0)
					   && (results.result[i].security == param->security_mode)){
						ssid_found = true;
						break;
					}
				}

				if(ssid_found){
					nrc_usr_print ("[%s] %s is found \n", __func__, param->ssid);
					break;
				}
			}
		} else {
			nrc_usr_print ("[%s] Scan fail !! \n", __func__);
			_delay_ms(1000);
		}
	}

	/* connect to AP */
	while(1) {
		if (wifi_connect(param)== WIFI_SUCCESS) {
			nrc_usr_print ("[%s] connect to %s successfully !! \n", __func__, param->ssid);
			break;
		} else{
			nrc_usr_print ("[%s] Fail for connection %s\n", __func__, param->ssid);
			_delay_ms(1000);
		}
	}

	/* check if IP is ready */
	if (nrc_wait_for_ip(0, param->dhcp_timeout) == NRC_FAIL) {
		return;
	}

}

/******************************************************************************
 * FunctionName : run_sample_fota
 * Description  : sample test for fota (firmware over the air)
 * Parameters   : WIFI_CONFIG
 * Returns      : 0 or -1 (0: success, -1: fail)
 *******************************************************************************/
nrc_err_t run_sample_fota()
{
	con_handle_t handle = INVALID_HANDLE;
	httpc_data_t data = {0};
	httpc_ret_e ret;
	ssl_certs_t *certs_ptr = NULL;
	bool http_open = false;
	bool wdt_stopped = false;

	char buf[CHUNK_SIZE];

#if defined( SUPPORT_HTTPS_CLIENT ) && defined( RUN_HTTPS )
	ssl_certs_t certs;
	certs.client_cert = ssl_client_crt;
	certs.client_cert_length = sizeof(ssl_client_crt);
	certs.client_pk = ssl_client_key;
	certs.client_pk_length = sizeof(ssl_client_key);
	certs.ca_cert = ssl_ca_crt;
	certs.ca_cert_length = sizeof(ssl_ca_crt);
	certs_ptr = &certs;
#endif

	nrc_usr_print("[%s] Sample App for fota (firmware over the air) \n",__func__);

	if (!nrc_fota_is_support()) {
		nrc_usr_print("=========================================\n");
		nrc_usr_print("   Serial Flash does not support FOTA.\n");
		nrc_usr_print("=========================================\n");
		return NRC_FAIL;
	}

	nrc_usr_print("=========================================\n");
	nrc_usr_print("STEP 1. Check firmware version in server (%s).\n", CHECK_VER_URL);
	nrc_usr_print("=========================================\n");
	while (1) {
		uint32_t data_size = 0;
		data.data_in = buf;
		data.data_in_length = CHUNK_SIZE - 1U;
		memset(buf, 0, CHUNK_SIZE);
		ret = nrc_httpc_get(&handle, CHECK_VER_URL, FOTA_HTTP_CLOSE_HEADER,
			&data, certs_ptr);

		while (ret == HTTPC_RET_OK) {
			if (data.recved_size <= 0 ||
					(uint32_t)data.recved_size > data.data_in_length ||
					(uint32_t)data.recved_size >
						(CHUNK_SIZE - 1U) - data_size) {
				nrc_usr_print("Invalid or oversized version response.\n");
				nrc_httpc_close(&handle);
				return NRC_FAIL;
			}
			data_size += (uint32_t)data.recved_size;
			if (data_size == CHUNK_SIZE - 1U)
				break;

			data.data_in = buf + data_size;
			data.data_in_length = (CHUNK_SIZE - 1U) - data_size;
			ret = nrc_httpc_recv_response(&handle, &data);
		}
		nrc_httpc_close(&handle);
		buf[data_size] = '\0';

		nrc_usr_print("[HTTP Response Length] %d\n", data_size);
		nrc_usr_print("-----Recvd Data-----\n");
		nrc_usr_print("%s\n", buf);
		if (!parse_response_version(buf, data_size))
			return NRC_FAIL;

		bool isLower = isCurrentVersionLower(&update_info.version);
		if (isLower || update_info.force) {
			break;
		}
		_delay_ms(10000);
	}

	nrc_usr_print("===========================================\n");
	nrc_usr_print("STEP 2. Download new firmware (%s) and update.\n", update_info.fw_url);
	nrc_usr_print("===========================================\n\n");
	data.data_in = buf;
	data.data_in_length = CHUNK_SIZE;
	memset(buf, 0, CHUNK_SIZE);

	uint32_t total_length = 0;
	uint32_t body_content_length = 0;
	uint32_t header_length = 0;
	uint32_t max_fw_size = util_fota_get_max_fw_size();
	uint32_t received_length = 0;
	uint32_t staged_crc = 0;

	ret = nrc_httpc_get(&handle, update_info.fw_url, FOTA_HTTP_CLOSE_HEADER,
		&data, certs_ptr);
	http_open = true;

	char* http_start_index = NULL;
	received_length = data.recved_size;
	while ((http_start_index = find_http_body(buf, received_length)) == NULL) {
		if (ret != HTTPC_RET_OK || received_length >= CHUNK_SIZE) {
			nrc_usr_print("Invalid or oversized HTTP header.\n");
			goto download_failed;
		}

		data.data_in = buf + received_length;
		data.data_in_length = CHUNK_SIZE - received_length;
		ret = nrc_httpc_recv_response(&handle, &data);
		received_length += data.recved_size;
	}

	header_length = http_start_index - buf;
	body_content_length = received_length - header_length;
	nrc_usr_print("-- head content length: %u\n\n", header_length);

	if (!header_length || !parse_response_content(buf, header_length)) {
		nrc_usr_print("Invalid or missing Content-Length.\n");
		goto download_failed;
	}

	if (!max_fw_size || fw_len > max_fw_size) {
		nrc_usr_print("Firmware is too large: %u/%u.\n", fw_len, max_fw_size);
		goto download_failed;
	}

	/* Erase only after the size check, and only the sectors the image needs */
	nrc_usr_print("Erasing %u bytes......", fw_len);
	if (nrc_fota_erase_range(0, (fw_len + 0xFFFu) & ~0xFFFu) != NRC_SUCCESS) {
		nrc_usr_print("Failed.\n");
		goto download_failed;
	}
	nrc_usr_print("Done.\n\n");

	if (body_content_length > 0) { //In case of HTTP Server
		nrc_usr_print("-- body content length: %d\n\n", body_content_length);
		if (!fota_chunk_is_valid(total_length, body_content_length, fw_len) ||
				nrc_fota_write(total_length, (uint8_t*)http_start_index,
					body_content_length) != NRC_SUCCESS) {
			nrc_usr_print("Initial FOTA write failed: offset=%u len=%u/%u.\n",
				total_length, body_content_length, fw_len);
			goto download_failed;
		}
		total_length += body_content_length;
	}

	data.data_in = buf;
	data.data_in_length = CHUNK_SIZE;
	memset(buf, 0, CHUNK_SIZE);

	system_wdt_deinit();
	wdt_stopped = true;
	uint32_t counter = 0;
	while (ret == HTTPC_RET_OK && total_length < fw_len) {
		data.data_in_length = fw_len - total_length;
		if (data.data_in_length > CHUNK_SIZE)
			data.data_in_length = CHUNK_SIZE;

		++counter;
		ret = nrc_httpc_recv_response(&handle, &data);

		if (data.recved_size > 0) {
			if (!fota_chunk_is_valid(total_length, data.recved_size, fw_len) ||
					nrc_fota_write(total_length, (uint8_t*)data.data_in,
						data.recved_size) != NRC_SUCCESS) {
				nrc_usr_print("FOTA write failed: offset=%u len=%u/%u.\n",
					total_length, data.recved_size, fw_len);
				goto download_failed;
			}
			//_delay_ms(50);
			total_length += data.recved_size;
			data.recved_size = 0;
			nrc_usr_print("[%d] %d\n", counter, total_length);
		}
	}
	system_wdt_init();
	wdt_stopped = false;
	nrc_httpc_close(&handle);
	http_open = false;

	if (total_length != fw_len) {
		nrc_usr_print("Firmware length mismatch: received=%u expected=%u.\n",
			total_length, fw_len);
		return NRC_FAIL;
	}

	if (nrc_fota_cal_crc((uint8_t *)(uintptr_t)util_fota_fw_addr(),
			total_length, &staged_crc) != NRC_SUCCESS ||
			staged_crc != update_info.crc) {
		nrc_usr_print("Staged firmware CRC mismatch: 0x%08X/0x%08X.\n",
			staged_crc, update_info.crc);
		return NRC_FAIL;
	}

	if (nrc_fota_set_info(fw_len, update_info.crc) != NRC_SUCCESS) {
		nrc_usr_print("Failed to write FOTA metadata.\n");
		return NRC_FAIL;
	}

	nrc_usr_print("=================================================\n");
	nrc_usr_print("STEP 3. Firmware update to new one and reboot.\n");
	nrc_usr_print("=================================================\n\n");
	if (nrc_fota_update_done() != NRC_SUCCESS) {
		nrc_usr_print("Failed to mark FOTA ready.\n");
		return NRC_FAIL;
	}

	while(1);

	return NRC_SUCCESS;

download_failed:
	if (wdt_stopped)
		system_wdt_init();
	if (http_open)
		nrc_httpc_close(&handle);
	nrc_usr_print("FOTA download aborted; metadata and ready flag were not set.\n");
	return NRC_FAIL;
}

/******************************************************************************
 * FunctionName : user_init
 * Description  : Start Code for User Application, Initialize User function
 * Parameters   : none
 * Returns      : none
 *******************************************************************************/
WIFI_CONFIG wifi_config;
WIFI_CONFIG* param = &wifi_config;

void user_init(void)
{
	VERSION_T app_version;
	nrc_uart_console_enable(true);

	app_version.major = SAMPLE_FOTA_MAJOR;
	app_version.minor = SAMPLE_FOTA_MINOR;
	app_version.patch = SAMPLE_FOTA_PATCH;
	nrc_set_app_version(&app_version);
	nrc_set_app_name(SAMPLE_FOTA_APP_NAME);

	memset(param, 0x0, WIFI_CONFIG_SIZE);
	nrc_wifi_set_config(param);
	connect_to_ap(param);
	run_sample_fota();
}
