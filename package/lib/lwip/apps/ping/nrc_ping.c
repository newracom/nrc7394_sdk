/*
 * MIT License
 *
 * Copyright (c) 2021 Newracom, Inc.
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

#include <string.h>
#include <stdbool.h>
#include <errno.h>
#include <stdlib.h>
#include "lwipopts.h"
#include "lwip/api.h"
#include "lwip/dns.h"
#include "lwip/err.h"
#include "ping/ping.h"
#include "ping/ping_task.h"
#include "util_trace.h"

#include "includes.h"
#include "nrc_lwip.h"
#include "lwip/netif.h"

#if LWIP_PING
static const char *module_name()
{
	return "ping : ";
}

extern struct netif* nrc_netif[MAX_IF];

const char ping_usage_str[] = "Usage: ping destination|hostname [-c count] [-i interval] [-s packetsize]\n"
	                           "      `ping destination stop' for stopping\n"
	                           "      `ping -st' for checking current ping application status\n";

void ping_usage(void)
{
	A("%s\r\n", ping_usage_str);
}

ping_parm_t * ping_init_parameters(void)
{
	ping_parm_t* parm = NULL;

	parm = (ping_parm_t *)mem_malloc(sizeof(ping_parm_t));
	if (parm == NULL) {
		E(TT_NET, "%s memory allocation fail!\n", module_name());
		return NULL;
	}

	parm->packet_size = PING_DATA_SIZE;
	parm->interval = PING_DELAY_DEFAULT;
	parm->target_count = PING_COUNT_DEFAULT;
	parm->count = 0;
	parm->time = 0 ;
	parm->success = 0;
	parm->total_delay = 0 ;
	parm->time_delay = 0 ;
	parm->seq_num = 0;
	parm->ping_thread.thread_handle = NULL;
	parm->force_stop = 0;
	parm->stop_on_success = 0;
	parm->hostname[0] = '\0';
	memset(&parm->addr, 0, sizeof(ip_addr_t));
	parm->next = NULL;

	return parm;
}

void ping_deinit_parameters(ping_parm_t* parm)
{
	if (parm != NULL) {
		mem_free(parm);
	}
}

static bool ping_parse_u32(const char *str, u32_t min, u32_t max,
		u32_t *value)
{
	char *end = NULL;
	unsigned long parsed;

	if (str == NULL || str[0] == '\0' || str[0] == '-' || value == NULL)
		return false;

	errno = 0;
	parsed = strtoul(str, &end, 10);
	if (errno == ERANGE || end == str || *end != '\0' ||
			parsed < min || parsed > max)
		return false;

	*value = (u32_t)parsed;
	return true;
}

static bool ping_parse_interval(const char *str, u32_t *interval_ms)
{
	char *end = NULL;
	double seconds;
	double milliseconds;

	if (str == NULL || str[0] == '\0' || interval_ms == NULL)
		return false;

	errno = 0;
	seconds = strtod(str, &end);
	milliseconds = seconds * PING_DELAY_UNIT;
	if (errno == ERANGE || end == str || *end != '\0' || seconds <= 0.0 ||
			milliseconds < 1.0 || milliseconds > 4294967295.0)
		return false;

	*interval_ms = (u32_t)milliseconds;
	return true;
}

static bool ping_dns_server_configured(void)
{
	int i;

	for (i = 0; i < DNS_MAX_SERVERS; i++) {
		if (!ip_addr_isany(dns_getserver(i)))
			return true;
	}

	return false;
}

/* Not a usable IP address, and not a name DNS could answer either: a ':' is
 * never part of a hostname, and no top-level domain is numeric (RFC 3696), so
 * "192.168." or "192.168.200.256" is a mistyped address. */
static bool ping_is_mistyped_addr(const char *target)
{
	size_t i = strlen(target);

	if (strchr(target, ':') != NULL)
		return true;

	if (i > 0 && target[i - 1] == '.')
		i--;

	for (; i > 0 && target[i - 1] != '.'; i--) {
		if (target[i - 1] < '0' || target[i - 1] > '9')
			return false;
	}

	return true;
}

static bool ping_is_own_addr(const ip_addr_t *addr)
{
	struct netif *target_if;
	int i;

	for (i = 0; i < END_INTERFACE; i++) {
		target_if = nrc_netif_get_by_idx(i);
		if (target_if != NULL && ip_addr_cmp(&target_if->ip_addr, addr)) {
			E(TT_NET, "%s ping address is own address\n",
				module_name());
			return true;
		}
	}

	return false;
}

static bool ping_resolve_host(ping_parm_t *ping_conn)
{
	err_t err;
	ip_addr_t addr;
	char addr_str[IPADDR_STRLEN_MAX];

	err = netconn_gethostbyname(ping_conn->hostname, &addr);
	if (ping_conn->force_stop)
		return false;

	if (err != ERR_OK) {
		E(TT_NET, "%s DNS resolution failed for \"%s\" (err=%d %s)\n",
			module_name(), ping_conn->hostname, err, lwip_strerr(err));
		return false;
	}

	if (ipaddr_ntoa_r(&addr, addr_str, sizeof(addr_str)) == NULL) {
		E(TT_NET, "%s resolved address formatting failed for \"%s\"\n",
			module_name(), ping_conn->hostname);
		return false;
	}

	I(TT_NET, "%s resolved %s to %s\n", module_name(), ping_conn->hostname,
		addr_str);

	if (ip_addr_isany(&addr)) {
		E(TT_NET, "%s no usable address for \"%s\"\n",
			module_name(), ping_conn->hostname);
		return false;
	}

	if (ping_is_own_addr(&addr))
		return false;

	if (IP_IS_V6(&addr) && ping_conn->packet_size > PING6_MAX_DATA_SIZE) {
		E(TT_NET, "%s invalid packet size (1-%u)\n",
			module_name(), PING6_MAX_DATA_SIZE);
		return false;
	}

	/* The caller already got its OK: use E(), I() is off in release builds. */
	if (!ping_set_resolved_addr(ping_conn, &addr)) {
		E(TT_NET, "%s Ping application is already running\n",
			module_name());
		return false;
	}

	return true;
}

/* The lookup blocks until DNS answers or gives up (14 s with two silent
 * servers), so it runs here and not in the caller: the console runs commands
 * in the SYSTEM task, which runs other queued work too. */
void ping_host_thread(void *arg)
{
	ping_parm_t *ping_conn = (ping_parm_t *)arg;

	if (!ping_resolve_host(ping_conn)) {
		ping_list_remove(ping_conn);
		ping_deinit(ping_conn);
		return;
	}

	if (IP_IS_V4(&ping_conn->addr))
		ping_thread(ping_conn);
	else
		ping6_thread(ping_conn);
}

int  ping_run(int argc, char *argv[])
{
	ping_parm_t* ping_conn = NULL;
	int ret = true;
	int i;
	ip_addr_t target_addr;
	u32_t max_data_size;
	bool stop_request;
	bool is_host;
	sys_thread_t ping_thread;

	if (argc <= 1 || argv[1] == NULL || strcmp(argv[1], "-h") == 0) {
		ping_usage();
		return true;
	}

	ping_mutex_init();

	if (strcmp(argv[1], "-st") == 0) {
		if (argc != 2) {
			ping_usage();
			return false;
		}
		ping_list_display();
		return true;
	}

	stop_request = argc >= 3 && argv[2] != NULL &&
		strcmp(argv[2], "stop") == 0;
	if (stop_request && argc != 3) {
		ping_usage();
		return false;
	}

	is_host = !ipaddr_aton(argv[1], &target_addr);
	if (is_host && ping_is_mistyped_addr(argv[1])) {
		E(TT_NET, "%s invalid address \"%s\"\n", module_name(), argv[1]);
		return false;
	}

	if (stop_request) {
		I(TT_NET, "%s ping stop : %s\n", module_name(), argv[1]);
		if (!(is_host ? ping_request_stop_host(argv[1]) :
				ping_request_stop(&target_addr))) {
			I(TT_NET, "%s Nothing to stop\n", module_name());
			return false;
		}
		return true;
	}

	if (is_host && strlen(argv[1]) >= sizeof(ping_conn->hostname)) {
		E(TT_NET, "%s hostname is too long\n", module_name());
		return false;
	}

	if (is_host && !ping_dns_server_configured()) {
		E(TT_NET, "%s DNS server is not configured; cannot resolve \"%s\"\n",
			module_name(), argv[1]);
		return false;
	}

	ping_conn = ping_init_parameters();
	if (ping_conn == NULL) {
		E(TT_NET, "ping parameter init fail!!\n");
		return false;
	}
	if (is_host) {
		/* The address checks follow the lookup, in ping_resolve_host(). */
		strcpy(ping_conn->hostname, argv[1]);
		max_data_size = PING_MAX_DATA_SIZE;
	} else {
		ping_conn->addr = target_addr;
		max_data_size = IP_IS_V4(&target_addr) ?
			PING_MAX_DATA_SIZE : PING6_MAX_DATA_SIZE;

		if (ping_is_own_addr(&ping_conn->addr)) {
			ret = false;
			goto free_and_return;
		}

		if (ping_get_session(&ping_conn->addr) != NULL) {
			I(TT_NET, "%s Ping application is already running\n",
				module_name());
			ret = false;
			goto free_and_return;
		}
	}

	for (i = 2; i < argc; i++) {
		if (argv[i] == NULL || argv[i][0] == '\0')
			break;
		if (strcmp(argv[i], "-i") == 0) {
			if (++i >= argc ||
					!ping_parse_interval(argv[i], &ping_conn->interval)) {
				E(TT_NET, "%s invalid interval\n", module_name());
				ret = false;
				goto free_and_return;
			}
		} else if (strcmp(argv[i], "-c") == 0) {
			if (++i >= argc || !ping_parse_u32(argv[i], 1, 0x7fffffffU,
					&ping_conn->target_count)) {
				E(TT_NET, "%s invalid count\n", module_name());
				ret = false;
				goto free_and_return;
			}
		} else if (strcmp(argv[i], "-s") == 0) {
			if (++i >= argc || !ping_parse_u32(argv[i], 1,
					max_data_size, &ping_conn->packet_size)) {
				E(TT_NET, "%s invalid packet size (1-%u)\n",
					module_name(), max_data_size);
				ret = false;
				goto free_and_return;
			}
		} else {
			E(TT_NET, "%s unknown option : %s\n",
				module_name(), argv[i]);
			ret = false;
			goto free_and_return;
		}
	}

	ping_thread = ping_init(ping_conn);
	if (ping_thread.thread_handle == NULL) {
		I(TT_NET, "%s Ping application is already running or unavailable\n",
			module_name());
		ret = false;
		goto free_and_return;
	}
	return true;

free_and_return:
	ping_deinit_parameters(ping_conn);
	return ret;
}
#endif /* LWIP_PING */
