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

#include "FreeRTOS.h"
#include "semphr.h"

#include "lwip/sys.h"
#include "lwip/mem.h"
#include "lwip/stats.h"

#include "arch/sys_arch.h"
#include "ping_task.h"

static xSemaphoreHandle xMutex;
static StaticSemaphore_t xMutexBuffer;
static ping_parm_t* ping_all_connections;
static u16_t ping_id;
static bool ping_list_try_add(ping_parm_t* item);

void ping_mutex_init(void)
{
	taskENTER_CRITICAL();
	if (xMutex == NULL)
		xMutex = xSemaphoreCreateMutexStatic(&xMutexBuffer);
	taskEXIT_CRITICAL();
}

void ping_mutex_lock(void)
{
	ping_mutex_init();
	configASSERT(xMutex != NULL);
	if (xMutex != NULL)
		xSemaphoreTake(xMutex, portMAX_DELAY);
}

void ping_mutex_unlock(void)
{
	if (xMutex != NULL)
		xSemaphoreGive(xMutex);
}

sys_thread_t ping_init(void *arg)
{
	char task_name[16] = "ping_thread";
	ping_parm_t* ping_info = (ping_parm_t*)arg;
	sys_thread_t thread = { .thread_handle = NULL };

	ping_mutex_init();
	if (ping_info == NULL || xMutex == NULL || !ping_list_try_add(ping_info))
		return thread;

	/* Prevent the new task from freeing ping_info before its handle is stored. */
	vTaskSuspendAll();
	if (ping_info->hostname[0] != '\0') {
		thread = sys_thread_new(task_name, ping_host_thread, ping_info,
			LWIP_PING_TASK_STACK_SIZE, LWIP_PING_TASK_PRIORITY);
	} else if (IP_IS_V4(&ping_info->addr)) {
		thread = sys_thread_new(task_name, ping_thread, ping_info,
			LWIP_PING_TASK_STACK_SIZE, LWIP_PING_TASK_PRIORITY);
	} else {
		thread = sys_thread_new(task_name, ping6_thread, ping_info,
			LWIP_PING_TASK_STACK_SIZE, LWIP_PING_TASK_PRIORITY);
	}
	ping_info->ping_thread = thread;
	xTaskResumeAll();

	if (thread.thread_handle == NULL) {
		ping_list_remove(ping_info);
		return thread;
	}

	return thread;
}

void ping_deinit(void *arg)
{
	ping_parm_t* ping_info = (ping_parm_t*)arg;

	mem_free(ping_info);
	vTaskDelete(NULL);
}

/** True while the hostname of a session is still being looked up. */
static bool ping_is_resolving(const ping_parm_t* item)
{
	return item->hostname[0] != '\0' && ip_addr_isany(&item->addr);
}

/** Find another session an address conflicts with. Call with the mutex held. */
static bool ping_addr_in_use(const ping_parm_t* self, const ip_addr_t* addr)
{
	ping_parm_t* iter;

	for (iter = ping_all_connections; iter != NULL; iter = iter->next) {
		if (iter == self || ping_is_resolving(iter))
			continue;
		/* ping6.c uses global protocol state and supports one IPv6 session. */
		if (ip_addr_cmp(&iter->addr, addr) ||
				(IP_IS_V6(&iter->addr) && IP_IS_V6(addr)))
			return true;
	}

	return false;
}

/** Add a ping session unless the target is already active. */
static bool ping_list_try_add(ping_parm_t* item)
{
	ping_parm_t* iter;
	bool added = false;

	if (item == NULL)
		return false;

	ping_mutex_lock();
	if (ping_is_resolving(item)) {
		/* The address is checked later, in ping_set_resolved_addr(). lwIP
		 * has room for one lookup (DNS_TABLE_SIZE), so allow only one. */
		for (iter = ping_all_connections; iter != NULL; iter = iter->next) {
			if (ping_is_resolving(iter) ||
					strcmp(iter->hostname, item->hostname) == 0)
				goto out;
		}
	} else if (ping_addr_in_use(item, &item->addr)) {
		goto out;
	}

	item->next = ping_all_connections;
	ping_all_connections = item;
	added = true;

out:
	ping_mutex_unlock();
	return added;
}

void ping_list_add(ping_parm_t* item)
{
	(void)ping_list_try_add(item);
}

/** Remove a ping session from the active list. */
void ping_list_remove(ping_parm_t* item)
{
	ping_parm_t* prev = NULL;
	ping_parm_t* iter;

	if (item == NULL)
		return;

	ping_mutex_lock();
	for (iter = ping_all_connections; iter != NULL; prev = iter, iter = iter->next) {
		if (iter == item) {
			if (prev == NULL)
				ping_all_connections = iter->next;
			else
				prev->next = iter->next;
			break;
		}
	}
	ping_mutex_unlock();
}

ping_parm_t *ping_get_session(ip_addr_t* addr)
{
	ping_parm_t* iter;
	ping_parm_t* found = NULL;

	if (addr == NULL)
		return NULL;

	ping_mutex_lock();
	for (iter = ping_all_connections; iter != NULL; iter = iter->next) {
		if (!ping_is_resolving(iter) && ip_addr_cmp(&iter->addr, addr)) {
			found = iter;
			break;
		}
	}
	ping_mutex_unlock();
	return found;
}

bool ping_request_stop(ip_addr_t *addr)
{
	ping_parm_t* iter;
	bool found = false;

	if (addr == NULL)
		return false;

	ping_mutex_lock();
	for (iter = ping_all_connections; iter != NULL; iter = iter->next) {
		if (!ping_is_resolving(iter) && ip_addr_cmp(&iter->addr, addr)) {
			iter->force_stop = 1;
			found = true;
			break;
		}
	}
	ping_mutex_unlock();
	return found;
}

/** Stop the session started with this hostname, without a DNS lookup. */
bool ping_request_stop_host(const char *hostname)
{
	ping_parm_t* iter;
	bool found = false;

	if (hostname == NULL || hostname[0] == '\0')
		return false;

	ping_mutex_lock();
	for (iter = ping_all_connections; iter != NULL; iter = iter->next) {
		if (strcmp(iter->hostname, hostname) == 0) {
			iter->force_stop = 1;
			found = true;
			break;
		}
	}
	ping_mutex_unlock();
	return found;
}

/** Give a hostname session its address, unless that address is already active. */
bool ping_set_resolved_addr(ping_parm_t *item, const ip_addr_t *addr)
{
	bool in_use;

	ping_mutex_lock();
	in_use = ping_addr_in_use(item, addr);
	if (!in_use)
		item->addr = *addr;
	ping_mutex_unlock();
	return !in_use;
}

void ping_list_display(void)
{
	ping_parm_t *ptr;
	ip_addr_t fromaddr;

	ping_mutex_lock();
	ptr = ping_all_connections;
	if (ptr == NULL) {
		LWIP_PLATFORM_DIAG(("No ping application is running\n"));
		ping_mutex_unlock();
		return;
	}

	LWIP_PLATFORM_DIAG(("\n-------------------------- Ping running Status ------------------------------\n"));
	while (ptr != NULL) {
		if (ptr->hostname[0] != '\0')
			LWIP_PLATFORM_DIAG(("%s ", ptr->hostname));
		if (ping_is_resolving(ptr)) {
			LWIP_PLATFORM_DIAG(("(resolving)"));
		} else {
			fromaddr = ptr->addr;
			ip_addr_debug_print_val(PING_DEBUG, fromaddr);
		}
		LWIP_PLATFORM_DIAG(("\n"));
		ptr = ptr->next;
	}
	LWIP_PLATFORM_DIAG(("-----------------------------------------------------------------------------\n"));
	ping_mutex_unlock();
}

u16_t ping_next_id(void)
{
	u16_t id;

	ping_mutex_lock();
	id = ++ping_id;
	if (id == 0)
		id = ++ping_id;
	ping_mutex_unlock();

	return id;
}
