/*
 * MIT License
 *
 * Copyright (c) 2022 Teledatics, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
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

/**
 * @file teledatics_gui_http.c
 * @author James Ewing
 * @date 27 Mar 2022
 * @brief Teledatics HTML GUI for Halo TD-XPAH
 */

#include "setting_html.h"
#include "esp_http_server.h"

#include "nrc_sdk.h"
#include "standalone.h"
#include "wifi_config_setup.h"
#include "favicon.h"
#include "wifi_service.h"

#include <errno.h>

httpd_handle_t http_server = NULL;
/* update_settings_handler's work buffer, for the request only: the query
 * string (the server takes a URI of at most HTTPD_MAX_URI_LEN) and its
 * answer. */
#define WEB_WORK_BUF_LEN 2048

/* Placeholder shown for an already-set password on this unauthenticated
 * page: a fixed length (matching the field's own minlength="8"), not the
 * real password's length, so the page does not leak that either.
 * update_settings_handler treats this exact string, like an empty
 * submission, as "leave the password unchanged". */
#define WIFI_PASSWORD_MASK "********"

static const char rebooting_element[] = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
	<title>Rebooting...</title>
</head>
<body>
	<h1>Rebooting...</h1>
	<p>Close the browser and reconnect...</p>
</body>
</html>
)rawliteral";

static const char setup_complete[] = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
	<title>Configuration complete</title>
</head>
<body>
	<h1>Setup completed!</h1>
    <p> <button value="submit" type="submit" onclick="reboot()">Reboot</button> </p>

    <script>
        function reboot() {
            window.location.href = '/rebooting';
        }
    </script>
</body>
</html>
)rawliteral";

static const char setup_complete_invalid_field_fmt[] = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
	<title>Configuration complete</title>
</head>
<body>
	<h1>Setup completed!</h1>
    <h1>These were invalid and left unchanged: %s</h1>
    <p> <button value="submit" type="submit" onclick="reboot()">Reboot</button> </p>

    <script>
        function reboot() {
            window.location.href = '/rebooting';
        }
    </script>
</body>
</html>
)rawliteral";

/**
 * @brief a string as the page's script takes it: "<string>"
 *
 * As snprintf "\"%s\"" writes it, but a quote, a backslash, '<' and control
 * characters go out as \xNN: an SSID with one of them ended the string, or
 * the script, and the page did not load.
 *
 * @param val the string in quotes
 * @param n its size
 * @param src the string
 */
static void
js_string(char* val, size_t n, const char* src)
{
	size_t o = 0;

	if (n < 3) {
		if (n)
			val[0] = '\0';
		return;
	}
	val[o++] = '"';
	for (; *src; src++) {
		unsigned char c = (unsigned char)*src;

		if (c == '"' || c == '\\' || c == '<' || c < 0x20 || c == 0x7f) {
			if (o + 4 + 2 > n)
				break;
			o += snprintf(val + o, n - o, "\\x%02x", c);
		} else {
			if (o + 1 + 2 > n)
				break;
			val[o++] = (char)c;
		}
	}
	val[o++] = '"';
	val[o] = '\0';
}

/**
 * @brief the value of one setting in the HTML
 *
 * What takes the place of html_subst[i] in the page
 *
 * @param which setting (WIFI_*_SUBST)
 * @param Wifi settings
 * @param the value
 * @param its size
 */
static void
wifi_value(int i, WIFI_CONFIG* wifi_config, char* val, size_t n)
{
	val[0] = '\0';
	switch (i) {
		case WIFI_MODE_SUBST:
			if (WIFI_MODE_STATION == wifi_config->device_mode) {
				snprintf(val, n - 1, "\"%s\"", "sta");
			} else {
				snprintf(val, n - 1, "\"%s\"", "ap");
			}
			break;
		case WIFI_SSID_SUBST:
			js_string(val, n - 1, (const char*)wifi_config->ssid);
			break;
		case WIFI_SECURITY_SUBST:
			if (WIFI_SEC_WPA2 == wifi_config->security_mode) {
				snprintf(val, n - 1, "%s", "\"wpa2\"");
			} else if (WIFI_SEC_WPA3_OWE ==
				wifi_config->security_mode) {
				snprintf(val, n - 1, "%s", "\"wpa3_owe\"");
			} else if (WIFI_SEC_WPA3_SAE ==
				wifi_config->security_mode) {
				snprintf(val, n - 1, "%s", "\"wpa3_sae\"");
			} else {
				snprintf(val, n - 1, "%s", "\"none\"");
			}
			break;
		case WIFI_PASSWORD_SUBST:
			/* GET / has no authentication, so the real Wi-Fi password is
			 * never put in the response HTML - anyone who can reach this
			 * page would be able to read it. See WIFI_PASSWORD_MASK's own
			 * comment for the placeholder/unchanged-submission contract. */
			if (strlen((char*)wifi_config->password) > 0) {
				snprintf(val, n - 1, "\"%s\"", WIFI_PASSWORD_MASK);
			} else {
				snprintf(val, n - 1, "\"\"");
			}
			break;
		case WIFI_COUNTRY_NOW_SUBST: {
			tWIFI_COUNTRY_CODE cc;
			const char *country = NULL;
			if (nrc_wifi_get_country(&cc) == WIFI_SUCCESS)
				country = nrc_wifi_country_to_string(cc);
			js_string(val, n - 1, country ? country : (const char *)wifi_config->country);
			break;
		}
		case WIFI_COUNTRY_SUBST:
			js_string(val, n - 1, (const char*)wifi_config->country);
			break;
		case WIFI_CHANNEL_SUBST:
			snprintf(val, n - 1, "%d", wifi_config->channel);
			break;
		case WIFI_IPMODE_SUBST:
			if (WIFI_STATIC_IP == wifi_config->ip_mode) {
				snprintf(val, n - 1, "\"%s\"", "static_ip");
			} else {
				snprintf(val, n - 1, "\"%s\"", "dynamic_ip");
			}
			break;
		case WIFI_STATICIP_SUBST:
			js_string(val, n - 1, wifi_config->static_ip);
			break;
		case WIFI_DHCPSERVER_SUBST:
			snprintf(val, n - 1, "%d", wifi_config->dhcp_server);
			break;
		case WIFI_BEACON_INTERVAL_SUBST:
			snprintf(val, n - 1, "%d", wifi_config->bcn_interval);
			break;
		case WIFI_TXPOWER_SUBST:
			snprintf(val, n - 1, "%d", wifi_config->tx_power);
			break;
		case WIFI_BSS_MAX_IDLE_SUBST:
			snprintf(val, n - 1, "%d", (int)wifi_config->bss_max_idle);
			break;
		case WIFI_BSS_RETRY_CNT_SUBST:
			snprintf(val, n - 1, "%d", (int)wifi_config->bss_retry_cnt);
			break;
		case WIFI_CONN_TIMEOUT_SUBST:
			snprintf(val, n - 1, "%d", (int)wifi_config->conn_timeout);
			break;
		case WIFI_DISCONN_TIMEOUT_SUBST:
			snprintf(val, n - 1, "%d", (int)wifi_config->disconn_timeout);
			break;
		case WIFI_TXPOWER_TYPE_SUBST:
			if (WIFI_TXPOWER_LIMIT == wifi_config->tx_power_type) {
				snprintf(val, n - 1, "\"%s\"", "limit");
			} else if (WIFI_TXPOWER_FIXED == wifi_config->tx_power_type) {
				snprintf(val, n - 1, "\"%s\"", "fixed");
			} else {
				snprintf(val, n - 1, "\"%s\"", "auto");
			}
			break;
		case WIFI_NETMASK_SUBST:
			js_string(val, n - 1, wifi_config->netmask);
			break;
		case WIFI_GATEWAY_SUBST:
			js_string(val, n - 1, wifi_config->gateway);
			break;
		case WIFI_BW_SUBST:
			/* 0: the frequency alone names the channel (its first entry) */
			snprintf(val, n - 1, "%d", wifi_config->bw);
			break;
		case WIFI_CHANNEL_NOW_SUBST:
			snprintf(val, n - 1, "%d", wifi_config->device_mode == WIFI_MODE_AP ? ap_auto_channel() : 0);
			break;
		case WIFI_HIDE_SSID_SUBST:
			snprintf(val, n - 1, "%d", wifi_config->ignore_broadcast_ssid);
			break;
		case WIFI_BSSID_SUBST:
			/* the AP a station is to join; all zeros (the default) = any */
			if (strcmp((char*)wifi_config->bssid, "00:00:00:00:00:00") == 0)
				snprintf(val, n - 1, "\"\"");
			else
				js_string(val, n - 1, (const char*)wifi_config->bssid);
			break;
		default:
			break;
	}
}

/**
 * @brief the firmware's channels, by country, as the page's table
 *
 * {US:[[9025,1],[9035,1],...],JP:[...],...}: for every country the SDK
 * names, the channels of its table (centre frequency in 100 kHz, bandwidth in
 * MHz), read when the page is asked for: a channel or a country added to the
 * firmware is on the page without a change here. A country with no channel
 * (the deprecated ones) is left out. A frequency that the table has with two
 * bandwidths is listed with each (the form carries both). K2's 931.5 MHz is
 * for the MIC scan only (as the AT command firmware's channel list has it).
 *
 * @param http request
 * @returns esp error type
 */
static esp_err_t
send_channels(httpd_req_t* req)
{
	char buf[256];
	size_t len = 0;
	esp_err_t ret = ESP_OK;
	bool first_cc = true;
	int cc;

	buf[len++] = '{';
	for (cc = 0; ret == ESP_OK && cc < WIFI_CC_MAX; cc++) {
		const char* name = nrc_wifi_country_to_string((tWIFI_COUNTRY_CODE)cc);
		const CHANNEL_MAPPING_TABLE* table;
		bool first_ch = true;
		int index, j, k;

		if (!name)
			continue;
		index = (int)system_get_cc_index(name);
		if (index >= COUNTRY_CODE_MAX)
			continue;
		table = get_channel_mapping_tables(index);
		if (!table || table[0].s1g_freq == 0)
			continue;

		for (j = -1; ret == ESP_OK && (j < 0 || table[j].s1g_freq != 0); j++) {
			char item[24];
			int n;

			if (j < 0) {
				n = snprintf(item, sizeof(item), "%s%s:[", first_cc ? "" : "],", name);
				first_cc = false;
			} else {
				if (table[j].chan_spacing > BW_4M)
					continue;
				if (strcmp(name, "K2") == 0 && table[j].s1g_freq == 9315)
					continue;
				for (k = 0; k < j; k++) {
					if (table[k].s1g_freq == table[j].s1g_freq &&
						table[k].chan_spacing == table[j].chan_spacing)
						break;
				}
				if (k < j)
					continue;
				n = snprintf(item, sizeof(item), "%s[%u,%d]", first_ch ? "" : ",",
						(unsigned)table[j].s1g_freq, 1 << table[j].chan_spacing);
				first_ch = false;
			}
			if (n < 0 || n >= (int)sizeof(item))
				return ESP_FAIL;
			if (len + (size_t)n > sizeof(buf)) {
				ret = httpd_resp_send_chunk(req, buf, len);
				len = 0;
			}
			memcpy(buf + len, item, (size_t)n);
			len += (size_t)n;
		}
	}
	if (ret != ESP_OK)
		return ret;
	if (len + 2 > sizeof(buf)) {
		ret = httpd_resp_send_chunk(req, buf, len);
		len = 0;
		if (ret != ESP_OK)
			return ret;
	}
	if (!first_cc)
		buf[len++] = ']';
	buf[len++] = '}';
	return httpd_resp_send_chunk(req, buf, len);
}

/**
 * @brief http configuration handler callback
 *
 * Callback function that sends configuration page
 *
 * @param http request
 * @returns esp error type
 */
esp_err_t
setup_page_http(httpd_req_t* req)
{
	WIFI_CONFIG* wifi_config;
	esp_err_t  ret_httpd_resp = ESP_OK;
	const char* p = setting_html;
	const char* m;
	char val[256] = { 0 };
	size_t i;

	wifi_config = (WIFI_CONFIG*)req->user_ctx;

	/* The page goes out from flash in pieces, each %%NAME%% as its value: the
	 * same HTML as before, without a copy of the page in RAM. (A piece of
	 * length 0 would end the response, so none is sent.) */
	while (ret_httpd_resp == ESP_OK && (m = strstr(p, "%%")) != NULL) {
		for (i = 0; i < WIFI_SUBST_SIZE; i++) {
			if (strncmp(m, html_subst[i], strlen(html_subst[i])) == 0)
				break;
		}
		if (i == WIFI_SUBST_SIZE) {
			/* not one of ours: text */
			ret_httpd_resp = httpd_resp_send_chunk(req, p, (m + 2) - p);
			p = m + 2;
			continue;
		}
		if (m > p)
			ret_httpd_resp = httpd_resp_send_chunk(req, p, m - p);
		if (i == WIFI_CHANNELS_SUBST) {
			if (ret_httpd_resp == ESP_OK)
				ret_httpd_resp = send_channels(req);
			p = m + strlen(html_subst[i]);
			continue;
		}
		wifi_value((int)i, wifi_config, val, sizeof(val));
		if (ret_httpd_resp == ESP_OK && val[0] != '\0')
			ret_httpd_resp = httpd_resp_send_chunk(req, val, strlen(val));
		p = m + strlen(html_subst[i]);
	}
	if (ret_httpd_resp == ESP_OK && *p != '\0')
		ret_httpd_resp = httpd_resp_send_chunk(req, p, strlen(p));
	if (ret_httpd_resp == ESP_OK)
		ret_httpd_resp = httpd_resp_send_chunk(req, NULL, 0);
	_delay_ms(1000);

	if (ret_httpd_resp != ESP_OK) {
		nrc_usr_print("[%s] Failed to send HTTP response: 0x%04x\n", __func__, ret_httpd_resp);
		return ESP_FAIL;
	} else {
//		nrc_usr_print("[%s] HTTP response sent successfully\n", __func__);
		return ESP_OK;
	}
}

httpd_uri_t setup_page = {
	.uri = "/",
	.method = HTTP_GET,
	.handler = setup_page_http,
	.user_ctx = (char *) setup_complete
};

/* Decode one form value without partially changing a saved configuration.
 * The HTTP server returns raw query bytes (including '+' and percent escapes). */
static int web_hex(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static esp_err_t query_decoded(const char *query, const char *key, char *out, size_t size)
{
	char raw[256];
	size_t i, n = 0;
	esp_err_t ret = httpd_query_key_value(query, key, raw, sizeof(raw));
	if (ret != ESP_OK)
		return ret;
	for (i = 0; raw[i]; i++) {
		unsigned char c = (unsigned char)raw[i];
		if (c == '+') c = ' ';
		else if (c == '%') {
			int h, l;
			if (!raw[i + 1] || !raw[i + 2] ||
				(h = web_hex(raw[i + 1])) < 0 || (l = web_hex(raw[i + 2])) < 0)
				return ESP_ERR_INVALID_ARG;
			c = (unsigned char)((h << 4) | l);
			i += 2;
		}
		if (!c)
			return ESP_ERR_INVALID_ARG;
		raw[n++] = (char)c;
	}
	if (n >= size)
		return ESP_ERR_HTTPD_RESULT_TRUNC;
	raw[n] = '\0';
	memcpy(out, raw, n + 1);
	return ESP_OK;
}

/* A changed form country is not the live radio country until reboot. */
static bool scan_country_matches(httpd_req_t *req)
{
	char query[64], country[8] = {0};
	tWIFI_COUNTRY_CODE cc;
	if (httpd_req_get_url_query_len(req) == 0)
		return true;
	if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK)
		return false;
	if (httpd_query_key_value(query, "country", country, sizeof(country)) == ESP_ERR_NOT_FOUND)
		return true; /* older callers do not send a country */
	return nrc_wifi_get_country(&cc) == WIFI_SUCCESS &&
		nrc_wifi_country_to_string(cc) && strcmp(country, nrc_wifi_country_to_string(cc)) == 0;
}

/**
 * @brief parse one dotted-quad IPv4 octet
 *
 * Accepts only a decimal string in 0-255. Anything else (empty, missing,
 * too long, non-numeric, out of range) is rejected: the caller must not
 * fall back to 0 for a rejected octet (that would silently save a
 * corrupted address), it must leave the whole address unchanged.
 *
 * @param s octet string from the query parameter, or NULL if the query
 *          parameter was missing entirely
 * @returns parsed value 0-255, or -1 if s is not a valid octet
 */
static int
parse_ip_octet(const char* s)
{
	char* end;
	long v;

	if (!s || !*s)
		return -1;

	v = strtol(s, &end, 10);
	if (*end != '\0' || v < 0 || v > 255)
		return -1;

	return (int)v;
}

/**
 * @brief parse a whole decimal integer field, rejecting anything out of range
 *
 * Unlike atoi(), which silently turns any non-numeric garbage into 0, this
 * requires the whole string to be a valid decimal integer AND within
 * [min, max]. The range must match the destination field's real storage
 * width (e.g. [0, 255] for a uint8_t field) - otherwise a value atoi()
 * would also have accepted, like "-1" or "70000", silently wraps when
 * assigned (txpower=-1 -> 255, channel=70000 -> 4464) without ever being
 * flagged invalid. strtol() overflow (ERANGE) is rejected too: it saturates
 * at LONG_MAX, which equals max for the uint32_t fields.
 *
 * @param s string to parse
 * @param min minimum accepted value, inclusive
 * @param max maximum accepted value, inclusive
 * @param out parsed value, only meaningful if this returns true
 * @returns true if s is a valid decimal integer within [min, max]
 */
static bool
parse_int_field(const char* s, long min, long max, int* out)
{
	char* end;
	long v;

	if (!s || !*s)
		return false;

	errno = 0;
	v = strtol(s, &end, 10);
	if (*end != '\0' || errno == ERANGE || v < min || v > max)
		return false;

	*out = (int)v;
	return true;
}

/**
 * @brief record that a field was rejected, for the HTTP response
 *
 * Appends name (space-separated) to buf so update_settings_handler can
 * tell the browser exactly which field(s) were left unchanged, not just
 * that something was wrong.
 *
 * @param buf accumulator, must already be a valid (possibly empty) string
 * @param buf_size size of buf
 * @param name field name to append
 */
static void
mark_invalid_field(char* buf, size_t buf_size, const char* name)
{
	if (buf[0] != '\0')
		strncat(buf, ", ", buf_size - strlen(buf) - 1);
	strncat(buf, name, buf_size - strlen(buf) - 1);
}

/**
 * @brief whether a frequency, with a bandwidth, is a channel of the country
 *
 * @param country the country code
 * @param freq centre frequency in 100 kHz; 0 = no channel set: a station
 *        scans them all, an AP takes the least busy one of the bandwidth
 * @param bw bandwidth in MHz; 0 = any (the frequency alone)
 * @returns false for unknown countries or countries with no channel table
 */
static bool
channel_known(const char* country, int freq, int bw)
{
	const CHANNEL_MAPPING_TABLE* table;
	int index, j;

	if (strlen(country) != 2 || nrc_wifi_country_from_string(country) == WIFI_CC_UNKNOWN)
		return false;
	index = (int)system_get_cc_index(country);
	if (index < 0 || index >= COUNTRY_CODE_MAX)
		return false;
	table = get_channel_mapping_tables(index);
	if (!table || table[0].s1g_freq == 0)
		return false;
	for (j = 0; table[j].s1g_freq != 0; j++) {
		/* Match the channels exposed by send_channels(). */
		if (table[j].chan_spacing > BW_4M ||
			(strcmp(country, "K2") == 0 && table[j].s1g_freq == 9315))
			continue;
		if ((freq == 0 || table[j].s1g_freq == freq) && (bw == 0 || (1 << table[j].chan_spacing) == bw))
			return true;
	}
	return false;
}

/* WPA2 also accepts an existing 64-digit hexadecimal raw PSK. SAE uses
 * an 8..63 character passphrase, as exposed by this sample's form. */
static bool
password_valid(int security, const char *password)
{
	size_t n = strlen(password);
	if (security != WIFI_SEC_WPA2 && security != WIFI_SEC_WPA3_SAE)
		return true;
	if (n >= 8 && n <= 63)
		return true;
	if (security != WIFI_SEC_WPA2 || n != 64)
		return false;
	for (size_t i = 0; i < n; i++)
		if (web_hex(password[i]) < 0)
			return false;
	return true;
}

/**
 * @brief a BSSID as xx:xx:xx:xx:xx:xx (the form may send it percent-encoded)
 *
 * @returns true and the address in lower case, false for anything else
 */
static bool
parse_bssid(const char* s, char* out, size_t n)
{
	char a[18];
	size_t o = 0;

	while (*s && o < sizeof(a) - 1) {
		char c = *s++;

		if (c == '%' && s[0] == '3' && (s[1] == 'A' || s[1] == 'a')) {
			c = ':';
			s += 2;
		}
		if (c >= 'A' && c <= 'F')
			c = (char)(c - 'A' + 'a');
		if ((o % 3) == 2 ? c != ':' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
			return false;
		a[o++] = c;
	}
	if (*s || o != 17 || n < 18)
		return false;
	a[o] = '\0';
	memcpy(out, a, 18);
	return true;
}

/**
 * @brief http update settings handler callback
 *
 * Callback function that updates settings and saves to NV flash
 *
 * @param http request
 * @returns esp error type
 */
esp_err_t
update_settings_handler(httpd_req_t* req)
{
	WIFI_CONFIG config;
	WIFI_CONFIG *live = (WIFI_CONFIG *)req->user_ctx;
	WIFI_CONFIG previous;
	WIFI_CONFIG* wifi_config = &config;
	char tmp[256] = { 0 };
	int req_len;
	int network_index = -1;
	char invalid_fields[256] = "";
	char* work;

	req_len = httpd_req_get_url_query_len(req) + 1;

	if (!live)
		return ESP_FAIL;
	previous = config = *live;

	work = nrc_mem_malloc(WEB_WORK_BUF_LEN);
	if (!work) {
		nrc_usr_print("[%s] no memory for the request\n", __func__);
		return ESP_FAIL;
	}

	if (req_len < WEB_WORK_BUF_LEN) {
		if (httpd_req_get_url_query_str(req, work, req_len) == ESP_OK) {
			if (httpd_query_key_value(work, "mode", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				nrc_usr_print("[%s] Found URL query parameter => mode=%s\n", __func__, tmp);
				if (strcasecmp(tmp, "ap") == 0) {
					wifi_config->device_mode = WIFI_MODE_AP;
				} else if (strcasecmp(tmp, "sta") == 0) {
					wifi_config->device_mode = WIFI_MODE_STATION;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "mode");
					nrc_usr_print("[%s] Rejected invalid mode, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "ssid", tmp, sizeof(tmp)) != ESP_ERR_NOT_FOUND) {
				if (query_decoded(work, "ssid", tmp, sizeof(tmp)) == ESP_OK &&
					strlen(tmp) > 0 && strlen(tmp) < sizeof(wifi_config->ssid))
					memcpy(wifi_config->ssid, tmp, strlen(tmp) + 1);
				else
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "ssid");
			}

			if (httpd_query_key_value(work, "security", tmp, sizeof(tmp)) == ESP_OK) {
				nrc_usr_print("[%s] Found URL query parameter => security=%s\n", __func__, tmp);

				/* "none" (the form's actual value for open/no-security, setting.html)
				 * must be matched explicitly: anything genuinely unrecognized is
				 * rejected rather than silently treated the same as "none". */
				if (strcasecmp(tmp, "none") == 0) {
					wifi_config->security_mode = WIFI_SEC_OPEN;
				} else if (strcasecmp(tmp, "wpa2") == 0) {
					wifi_config->security_mode = WIFI_SEC_WPA2;
				} else if (strcasecmp(tmp, "wpa3_owe") == 0) {
					wifi_config->security_mode = WIFI_SEC_WPA3_OWE;
				} else if (strcasecmp(tmp, "wpa3_sae") == 0) {
					wifi_config->security_mode = WIFI_SEC_WPA3_SAE;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "security");
					nrc_usr_print("[%s] Rejected invalid security, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "password", tmp, sizeof(tmp)) != ESP_ERR_NOT_FOUND) {
				if (query_decoded(work, "password", tmp, sizeof(tmp)) != ESP_OK ||
					strlen(tmp) >= sizeof(wifi_config->password) ||
					(strlen(tmp) > 0 && strlen(tmp) < 8 &&
					 (wifi_config->security_mode == WIFI_SEC_WPA2 || wifi_config->security_mode == WIFI_SEC_WPA3_SAE))) {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "password");
				} else if (tmp[0] && strcmp(tmp, WIFI_PASSWORD_MASK) != 0) {
					memcpy(wifi_config->password, tmp, strlen(tmp) + 1);
				}
			}

			if (httpd_query_key_value(work, "country", tmp, sizeof(tmp)) != ESP_ERR_NOT_FOUND) {
				if (query_decoded(work, "country", tmp, sizeof(tmp)) == ESP_OK &&
					strlen(tmp) == 2 && channel_known(tmp, 0, 0))
					memcpy(wifi_config->country, tmp, 3);
				else
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "country");
			}

			if (httpd_query_key_value(
				work, "channel", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				int v;

				if (parse_int_field(tmp, 0, 65535, &v)) {
					char bw_str[8];
					int bw;

					nrc_usr_print("[%s] Found URL query parameter => channel=%s\n", __func__, tmp);
					if (httpd_query_key_value(work, "bw", bw_str, sizeof(bw_str)) != ESP_OK) {
						/* a request without the bandwidth: the frequency alone, as before */
						if (channel_known((const char *)wifi_config->country, v, 0)) {
							wifi_config->channel = v;
							wifi_config->bw = 0;
						} else {
							mark_invalid_field(invalid_fields, sizeof(invalid_fields), "channel");
						}
					} else if (parse_int_field(bw_str, 0, 4, &bw) && bw != 3 &&
						channel_known((const char*)wifi_config->country, v, bw)) {
						nrc_usr_print("[%s] Found URL query parameter => bw=%s\n", __func__, bw_str);
						wifi_config->channel = v;
						wifi_config->bw = bw;
					} else {
						/* not a channel of the country: an AP would not start on it */
						mark_invalid_field(invalid_fields, sizeof(invalid_fields), "channel");
						nrc_usr_print("[%s] Rejected channel %d with bandwidth %s, keeping existing value\n",
							__func__, v, bw_str);
					}
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "channel");
					nrc_usr_print("[%s] Rejected invalid channel, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "hide_ssid", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				int v;

				/* an AP's: 0 SSID in the beacon, 1 empty, 2 cleared (tWIFI_IGNORE_BROADCAST_SSID) */
				if (parse_int_field(tmp, WIFI_IGNORE_BROADCAST_SSID_FULL, WIFI_IGNORE_BROADCAST_SSID_CLEAR, &v)) {
					nrc_usr_print("[%s] Found URL query parameter => hide_ssid=%s\n", __func__, tmp);
					wifi_config->ignore_broadcast_ssid = v;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "hide_ssid");
					nrc_usr_print("[%s] Rejected invalid hide_ssid, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "bssid", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				/* the one AP a station joins (several may share the SSID); empty = any */
				if (tmp[0] == '\0') {
					snprintf((char*)wifi_config->bssid, sizeof(wifi_config->bssid), "00:00:00:00:00:00");
				} else if (parse_bssid(tmp, (char*)wifi_config->bssid, sizeof(wifi_config->bssid))) {
					nrc_usr_print("[%s] Found URL query parameter => bssid=%s\n", __func__, wifi_config->bssid);
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "bssid");
					nrc_usr_print("[%s] Rejected invalid bssid, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "ip_mode", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				nrc_usr_print("[%s] Found URL query parameter => ip_mode=%s\n", __func__, tmp);
				if (strcasecmp(tmp, "dynamic_ip") == 0) {
					wifi_config->ip_mode = WIFI_DYNAMIC_IP;
				} else if (strcasecmp(tmp, "static_ip") == 0) {
					wifi_config->ip_mode = WIFI_STATIC_IP;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "ip_mode");
					nrc_usr_print("[%s] Rejected invalid ip_mode, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "static_ip1", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				char ipv4[16];
				int o1, o2, o3, o4;

				o1 = parse_ip_octet(tmp);
				o2 = (httpd_query_key_value(work, "static_ip2", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;
				o3 = (httpd_query_key_value(work, "static_ip3", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;
				o4 = (httpd_query_key_value(work, "static_ip4", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;

				/* Any invalid/missing octet: reject the whole address rather than
				 * silently saving a corrupted one (e.g. "0.x.x.x") that could
				 * leave the device unreachable after reboot. */
				if (o1 >= 0 && o2 >= 0 && o3 >= 0 && o4 >= 0) {
					snprintf(ipv4, sizeof(ipv4), "%d.%d.%d.%d", o1 & 0xFF, o2 & 0xFF, o3 & 0xFF, o4 & 0xFF);

					nrc_usr_print("[%s] Found URL query parameter => static_ip=%s\n", __func__, ipv4);
					snprintf((char*)wifi_config->static_ip, sizeof(wifi_config->static_ip), "%s", ipv4);
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "static_ip");
					nrc_usr_print("[%s] Rejected invalid static_ip, keeping existing value\n", __func__);
				}
			}

			// checkbox is present for 1, absent for 0
			if (httpd_query_key_value(work, "dhcp_server", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				nrc_usr_print("[%s] Found URL query parameter => dhcp_server=%s\n", __func__, tmp);
				wifi_config->dhcp_server = 1;
			} else {
				nrc_usr_print("[%s] URL query parameter dhcp_server missing, set to zero\n", __func__, tmp);
				wifi_config->dhcp_server = 0;
			}

			if (httpd_query_key_value(work, "bcn_interval", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				int v;

				if (parse_int_field(tmp, 0, 65535, &v)) {
					nrc_usr_print("[%s] Found URL query parameter => bcn_interval=%s\n", __func__, tmp);
					wifi_config->bcn_interval = v;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "bcn_interval");
					nrc_usr_print("[%s] Rejected invalid bcn_interval, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "txpower", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				int v;

				if (parse_int_field(tmp, 0, 255, &v)) {
					nrc_usr_print("[%s] Found URL query parameter => txpower=%s\n", __func__, tmp);
					wifi_config->tx_power = v;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "txpower");
					nrc_usr_print("[%s] Rejected invalid txpower, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "bss_max_idle", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				int v;

				if (parse_int_field(tmp, 0, 2147483647, &v)) {
					nrc_usr_print("[%s] Found URL query parameter => bss_max_idle=%s\n", __func__, tmp);
					wifi_config->bss_max_idle = v;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "bss_max_idle");
					nrc_usr_print("[%s] Rejected invalid bss_max_idle, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "bss_retry_cnt", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				int v;

				if (parse_int_field(tmp, 0, 2147483647, &v)) {
					nrc_usr_print("[%s] Found URL query parameter => bss_retry_cnt=%s\n", __func__, tmp);
					wifi_config->bss_retry_cnt = v;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "bss_retry_cnt");
					nrc_usr_print("[%s] Rejected invalid bss_retry_cnt, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "conn_timeout", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				int v;

				if (parse_int_field(tmp, 0, 2147483647, &v)) {
					nrc_usr_print("[%s] Found URL query parameter => conn_timeout=%s\n", __func__, tmp);
					wifi_config->conn_timeout = v;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "conn_timeout");
					nrc_usr_print("[%s] Rejected invalid conn_timeout, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "disconn_timeout", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				int v;

				if (parse_int_field(tmp, 0, 2147483647, &v)) {
					nrc_usr_print("[%s] Found URL query parameter => disconn_timeout=%s\n", __func__, tmp);
					wifi_config->disconn_timeout = v;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "disconn_timeout");
					nrc_usr_print("[%s] Rejected invalid disconn_timeout, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "txpower_type", tmp, sizeof(tmp)) == ESP_OK) {
				nrc_usr_print("[%s] Found URL query parameter => txpower_type=%s\n", __func__, tmp);
				if (strcasecmp(tmp, "auto") == 0) {
					wifi_config->tx_power_type = WIFI_TXPOWER_AUTO;
				} else if (strcasecmp(tmp, "limit") == 0) {
					wifi_config->tx_power_type = WIFI_TXPOWER_LIMIT;
				} else if (strcasecmp(tmp, "fixed") == 0) {
					wifi_config->tx_power_type = WIFI_TXPOWER_FIXED;
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "txpower_type");
					nrc_usr_print("[%s] Rejected invalid txpower_type, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "netmask1", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				char nm[16];
				int o1, o2, o3, o4;

				o1 = parse_ip_octet(tmp);
				o2 = (httpd_query_key_value(work, "netmask2", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;
				o3 = (httpd_query_key_value(work, "netmask3", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;
				o4 = (httpd_query_key_value(work, "netmask4", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;

				/* Any invalid/missing octet: reject the whole address rather than
				 * silently saving a corrupted one (e.g. "0.x.x.x") that could
				 * leave the device unreachable after reboot. */
				if (o1 >= 0 && o2 >= 0 && o3 >= 0 && o4 >= 0) {
					snprintf(nm, sizeof(nm), "%d.%d.%d.%d", o1 & 0xFF, o2 & 0xFF, o3 & 0xFF, o4 & 0xFF);

					nrc_usr_print("[%s] Found URL query parameter => netmask=%s\n", __func__, nm);
					snprintf((char*)wifi_config->netmask, sizeof(wifi_config->netmask), "%s", nm);
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "netmask");
					nrc_usr_print("[%s] Rejected invalid netmask, keeping existing value\n", __func__);
				}
			}

			if (httpd_query_key_value(work, "gateway1", (char*)tmp, sizeof(tmp)) == ESP_OK) {
				char gw[16];
				int o1, o2, o3, o4;

				o1 = parse_ip_octet(tmp);
				o2 = (httpd_query_key_value(work, "gateway2", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;
				o3 = (httpd_query_key_value(work, "gateway3", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;
				o4 = (httpd_query_key_value(work, "gateway4", (char*)tmp, sizeof(tmp)) == ESP_OK)
					? parse_ip_octet(tmp) : -1;

				/* Any invalid/missing octet: reject the whole address rather than
				 * silently saving a corrupted one (e.g. "0.x.x.x") that could
				 * leave the device unreachable after reboot. */
				if (o1 >= 0 && o2 >= 0 && o3 >= 0 && o4 >= 0) {
					snprintf(gw, sizeof(gw), "%d.%d.%d.%d", o1 & 0xFF, o2 & 0xFF, o3 & 0xFF, o4 & 0xFF);

					nrc_usr_print("[%s] Found URL query parameter => gateway=%s\n", __func__, gw);
					snprintf((char*)wifi_config->gateway, sizeof(wifi_config->gateway), "%s", gw);
				} else {
					mark_invalid_field(invalid_fields, sizeof(invalid_fields), "gateway");
					nrc_usr_print("[%s] Rejected invalid gateway, keeping existing value\n", __func__);
				}
			}

		}
		if (!channel_known((const char *)wifi_config->country, wifi_config->channel, wifi_config->bw)) {
			/* A rejected channel must not leave a new country paired with
			 * the old country's frequency. */
			memcpy(wifi_config->country, previous.country, sizeof(previous.country));
			wifi_config->channel = previous.channel;
			wifi_config->bw = previous.bw;
			mark_invalid_field(invalid_fields, sizeof(invalid_fields), "country/channel");
		}
		if (!password_valid(wifi_config->security_mode, (const char *)wifi_config->password)) {
			wifi_config->security_mode = previous.security_mode;
			memcpy(wifi_config->password, previous.password, sizeof(previous.password));
			mark_invalid_field(invalid_fields, sizeof(invalid_fields), "security/password");
		}
		wifi_config->network_mode = WIFI_NETWORK_MODE_BRIDGE;

		nrc_usr_print("[%s] Saving configuration...\n", __func__);
		if (nrc_save_wifi_config(wifi_config, 1) != NRC_SUCCESS) {
			nrc_mem_free(work);
			return ESP_FAIL;
		}
		*live = config;

		if (invalid_fields[0] != '\0') {
			int n = snprintf(work, WEB_WORK_BUF_LEN, setup_complete_invalid_field_fmt, invalid_fields);

			httpd_resp_send(req, work, n > 0 ? (size_t)n : 0);
		} else {
			httpd_resp_send(req, setup_complete, strlen(setup_complete));
		}
		nrc_mem_free(work);
		return ESP_OK;
	}

	nrc_mem_free(work);
	return ESP_FAIL;
}

httpd_uri_t update_settings = {
	.uri = "/update_settings",
	.method = HTTP_GET,
	.handler = update_settings_handler,
	.user_ctx = NULL
};

/* The APs in range, for the page's Search button (a station's setup). */
#define WEB_SCAN_TIMEOUT_MS 30000

/**
 * @brief a scan result's SSID as a JSON string
 *
 * The SSID comes as wpa_supplicant prints it (\\\\, \\", \\xHH, \\n, ...): its
 * bytes are taken back and written as JSON.
 */
static void
json_ssid(char* val, size_t n, const char* s)
{
	size_t o = 0;

	val[o++] = '"';
	while (*s && o + 8 < n) {
		unsigned char c = (unsigned char)*s++;

		if (c == '\\' && *s) {
			c = (unsigned char)*s++;
			if (c == 'x' && s[0] && s[1]) {
				char hex[3] = { s[0], s[1], '\0' };

				c = (unsigned char)strtol(hex, NULL, 16);
				s += 2;
			} else if (c == 'n') {
				c = '\n';
			} else if (c == 'r') {
				c = '\r';
			} else if (c == 't') {
				c = '\t';
			} else if (c == 'e') {
				c = 0x1b;
			}
		}
		if (c == '"' || c == '\\' || c == '<' || c < 0x20 || c == 0x7f)
			o += snprintf(val + o, n - o, "\\u%04x", c);
		else
			val[o++] = (char)c;
	}
	val[o++] = '"';
	val[o] = '\0';
}

/**
 * @brief http scan handler callback
 *
 * Scans and answers {"results":[{"ssid":..,"bssid":..,"freq":..,"bw":..,
 * "rssi":..,"sec":..},...]} or {"error":"..."}. Run only when the page's
 * Search button asks: the radio leaves its channel for the scan.
 *
 * @param http request
 * @returns esp error type
 */
static esp_err_t
scan_handler(httpd_req_t* req)
{
	static const char* const sec_names[] = {
		[WIFI_SEC_OPEN] = "none", [WIFI_SEC_WPA2] = "wpa2",
		[WIFI_SEC_WPA3_OWE] = "wpa3_owe", [WIFI_SEC_WPA3_SAE] = "wpa3_sae",
	};
	SCAN_RESULTS* results;
	char ssid[MAX_SSID_LENGTH * 6 + 3];
	char line[sizeof(ssid) + 120];
	tWIFI_STATUS status;
	esp_err_t ret;
	bool first = true;
	int i, n;

	httpd_resp_set_type(req, "application/json");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	if (!scan_country_matches(req))
		return httpd_resp_sendstr(req, "{\"error\":\"country changed: save and reboot before scanning\"}");

	results = nrc_mem_malloc(sizeof(*results));
	if (!results)
		return httpd_resp_sendstr(req, "{\"error\":\"no memory\"}");

	status = nrc_wifi_scan_timeout(0, WEB_SCAN_TIMEOUT_MS, NULL);
	if (status == WIFI_SUCCESS)
		status = nrc_wifi_scan_results(0, results);
	if (status != WIFI_SUCCESS) {
		nrc_usr_print("[%s] scan failed: %d\n", __func__, status);
		nrc_mem_free(results);
		return httpd_resp_sendstr(req, status == WIFI_BUSY ? "{\"error\":\"busy\"}" :
			status == WIFI_TIMEOUT ? "{\"error\":\"timeout\"}" : "{\"error\":\"failed\"}");
	}

	ret = httpd_resp_send_chunk(req, "{\"results\":[", 12);
	for (i = 0; ret == ESP_OK && i < results->n_result && i < MAX_SCAN_RESULTS; i++) {
		const SCAN_RESULT* r = &results->result[i];
		char bssid[18];

		/* a hidden SSID is not one to pick */
		if (!r->ssid || r->ssid[0] == '\0' || !r->bssid || !r->freq || !r->sig_level)
			continue;
		if (!parse_bssid(r->bssid, bssid, sizeof(bssid)))
			continue;
		json_ssid(ssid, sizeof(ssid), r->ssid);
		n = snprintf(line, sizeof(line),
			"%s{\"ssid\":%s,\"bssid\":\"%s\",\"freq\":%d,\"bw\":%d,\"rssi\":%d,\"sec\":\"%s\"}",
			first ? "" : ",", ssid, bssid, atoi(r->freq), (int)r->bandwidth, atoi(r->sig_level),
			(unsigned)r->security <= WIFI_SEC_WPA3_SAE ? sec_names[r->security] : "");
		if (n < 0 || n >= (int)sizeof(line))
			continue;
		first = false;
		ret = httpd_resp_send_chunk(req, line, n);
	}
	nrc_mem_free(results);
	if (ret == ESP_OK)
		ret = httpd_resp_send_chunk(req, "]}", 2);
	if (ret == ESP_OK)
		ret = httpd_resp_send_chunk(req, NULL, 0);
	return ret;
}

static httpd_uri_t scan_aps = {
	.uri       = "/scan",
	.method    = HTTP_GET,
	.handler   = scan_handler,
	.user_ctx  = NULL
};

/* The least busy channels, for the page's "Scan channels" button (an AP's setup). */
#define WEB_CHSCAN_MAX 8

/**
 * @brief http channel scan handler callback
 *
 * /chscan?bw=<0|1|2|4> (0 or none: any bandwidth) answers
 * {"results":[[freq, bw, cca],...]}, the least busy first (freq in 100 kHz,
 * bw in MHz, cca in 0.1 %), or {"error":"..."}. Nothing is sent on the air
 * during the scan.
 *
 * @param http request
 * @returns esp error type
 */
static esp_err_t
chscan_handler(httpd_req_t* req)
{
	OPT_CH_RESULTS best[WEB_CHSCAN_MAX];
	char query[64];
	char val[4];
	char line[48];
	esp_err_t ret;
	bool first = true;
	int bw = 0;
	int cnt = WEB_CHSCAN_MAX;
	int i, n;

	httpd_resp_set_type(req, "application/json");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");
	if (!scan_country_matches(req))
		return httpd_resp_sendstr(req, "{\"error\":\"country changed: save and reboot before scanning\"}");

	if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
		httpd_query_key_value(query, "bw", val, sizeof(val)) == ESP_OK &&
		(!parse_int_field(val, 0, 4, &bw) || bw == 3))
		return httpd_resp_sendstr(req, "{\"error\":\"bandwidth\"}");

	memset(best, 0, sizeof(best));
	if (nrc_wifi_softap_get_best_ch(bw, 100, best, &cnt, NULL, 0) != WIFI_SUCCESS || cnt <= 0)
		return httpd_resp_sendstr(req, "{\"error\":\"failed\"}");

	ret = httpd_resp_send_chunk(req, "{\"results\":[", 12);
	for (i = 0; ret == ESP_OK && i < cnt && i < WEB_CHSCAN_MAX; i++) {
		if (best[i].s1g_freq == 0)
			continue;
		n = snprintf(line, sizeof(line), "%s[%u,%u,%u]", first ? "" : ",",
			(unsigned)best[i].s1g_freq, (unsigned)best[i].bw, (unsigned)best[i].cca);
		first = false;
		ret = httpd_resp_send_chunk(req, line, n);
	}
	if (ret == ESP_OK)
		ret = httpd_resp_send_chunk(req, "]}", 2);
	if (ret == ESP_OK)
		ret = httpd_resp_send_chunk(req, NULL, 0);
	return ret;
}

static httpd_uri_t scan_channels = {
	.uri       = "/chscan",
	.method    = HTTP_GET,
	.handler   = chscan_handler,
	.user_ctx  = NULL
};

/**
 * @brief http station list handler callback
 *
 * The stations joined to this AP: {"stations":[{"mac":..,"aid":..,
 * "rssi":..,"snr":..,"tx_mcs":..,"rx_mcs":..},...]} or {"error":"..."}.
 *
 * @param http request
 * @returns esp error type
 */
static esp_err_t
stations_handler(httpd_req_t* req)
{
	STA_LIST* list;
	char line[112];
	tWIFI_STATUS status;
	esp_err_t ret;
	bool first = true;
	int i, n;

	httpd_resp_set_type(req, "application/json");
	httpd_resp_set_hdr(req, "Cache-Control", "no-store");

	list = nrc_mem_malloc(sizeof(*list));
	if (!list)
		return httpd_resp_sendstr(req, "{\"error\":\"no memory\"}");

	status = nrc_wifi_softap_get_sta_list(0, list, sizeof(*list));
	if (status == WIFI_FAIL_SOFTAP_NOSTA) {
		memset(list, 0xff, sizeof(*list));
	} else if (status != WIFI_SUCCESS) {
		nrc_mem_free(list);
		return httpd_resp_sendstr(req, "{\"error\":\"failed\"}");
	}

	ret = httpd_resp_send_chunk(req, "{\"stations\":[", 13);
	for (i = 0; ret == ESP_OK && i < MAX_STA_CONN_NUM; i++) {
		const STA_INFO* s = &list->sta[i];

		if (s->state != WIFI_STA_ASSOC)
			continue;
		n = snprintf(line, sizeof(line),
			"%s{\"mac\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"aid\":%u,\"rssi\":%d,\"snr\":%u,\"tx_mcs\":%u,\"rx_mcs\":%u}",
			first ? "" : ",", s->addr[0], s->addr[1], s->addr[2], s->addr[3], s->addr[4], s->addr[5],
			(unsigned)s->aid, (int)s->rssi, (unsigned)s->snr, (unsigned)s->tx_mcs, (unsigned)s->rx_mcs);
		first = false;
		ret = httpd_resp_send_chunk(req, line, n);
	}
	nrc_mem_free(list);
	if (ret == ESP_OK)
		ret = httpd_resp_send_chunk(req, "]}", 2);
	if (ret == ESP_OK)
		ret = httpd_resp_send_chunk(req, NULL, 0);
	return ret;
}

static httpd_uri_t stations = {
	.uri       = "/stations",
	.method    = HTTP_GET,
	.handler   = stations_handler,
	.user_ctx  = NULL
};

static esp_err_t reboot_page_handler(httpd_req_t *req)
{
	esp_err_t ret = httpd_resp_send(req, rebooting_element, strlen(rebooting_element));

	_delay_ms(2000);
	nrc_sw_reset();

	return ESP_OK;
}

static httpd_uri_t rebooting = {
	.uri       = "/rebooting",
	.method    = HTTP_GET,
	.handler   = reboot_page_handler,
	.user_ctx  = NULL
};

/**
 * @brief http configuration handler callback
 *
 * Callback function that sends favicon
 *
 * @param http request
 * @returns esp error type
 */
esp_err_t
setup_favicon(httpd_req_t* req)
{
	esp_err_t  ret_httpd_resp = ESP_OK;

	// Set the Content-Type header to indicate that this is a favicon file
	httpd_resp_set_type(req, "image/x-icon");

	// Load the favicon file from disk and send it to the client
	ret_httpd_resp = httpd_resp_send(req, (const char *)favicon_png, favicon_png_len);
	vTaskDelay(pdMS_TO_TICKS(100));

	if (ret_httpd_resp != ESP_OK) {
		nrc_usr_print("[%s] Failed to send HTTP response: 0x%04x\n", __func__, ret_httpd_resp);
		return ESP_FAIL;
	} else {
		nrc_usr_print("[%s] HTTP response sent successfully\n", __func__);
		return ESP_OK;
	}
}


httpd_uri_t favicon_setup = {
	.uri = "/favicon.ico",
	.method = HTTP_GET,
	.handler = setup_favicon,
	.user_ctx = NULL
};

/**
 * @brief start http server
 *
 * Run configuration GUI http server
 *
 * @param ptr to configuration struct
 * @returns handle to running server
 */
httpd_handle_t
run_http_server(WIFI_CONFIG* wifi_config)
{
	httpd_config_t conf = HTTPD_DEFAULT_CONFIG();

	if (http_server) {
		httpd_stop(http_server);
		http_server = NULL;
	}

	if (httpd_start(&http_server, &conf) == ESP_OK) {
		nrc_usr_print("httpd server on port : %d\n", conf.server_port);
	}

	if (http_server) {
		nrc_usr_print("[%s]: set up callbacks\n", __func__);

		setup_page.user_ctx = update_settings.user_ctx = (void*)wifi_config;

		httpd_register_uri_handler(http_server, &setup_page);
		httpd_register_uri_handler(http_server, &update_settings);
		httpd_register_uri_handler(http_server, &favicon_setup);
		httpd_register_uri_handler(http_server, &rebooting);
		httpd_register_uri_handler(http_server, &scan_aps);
		httpd_register_uri_handler(http_server, &scan_channels);
		httpd_register_uri_handler(http_server, &stations);

		nrc_usr_print("[%s]: http server started\n", __func__);

		return http_server;
	}

	nrc_usr_print("[%s]: error, returning NULL\n", __func__);

	return NULL;
}
