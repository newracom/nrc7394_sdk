/*
 * Event loop based on select() loop
 * Copyright (c) 2002-2009, Jouni Malinen <j@w1.fi>
 *
 * This software may be distributed under the terms of the BSD license.
 * See README for more details.
 */

#include "includes.h"
#include "utils/list.h"
#include <assert.h>
#include <FreeRTOS.h>
#include <task.h>
#include <timers.h>
#include <stdbool.h>
#include <semphr.h>

#include "common.h"
#include "system_freertos.h"
#include "trace.h"
#include "eloop.h"
#include "eloop_freeRTOS.h"
#include "ctrl_iface_freeRTOS.h"
#include "wpa_debug.h"

#define US_TIME_UNIT			(1000000)
#define SEC_TO_US(x)			(x * US_TIME_UNIT)

struct eloop_sock {
	int sock;
	void *eloop_data;
	void *user_data;
	eloop_sock_handler handler;
};

struct eloop_timeout {
	struct dl_list list;
	struct os_reltime time;
	void *eloop_data;
	void *user_data;
	eloop_timeout_handler handler;
};

struct eloop_global {
	int max_sock;
	int count;
	struct dl_list timeout;
	struct dl_list execute;
	int signal_count;
	struct eloop_signal *signals;
	int signaled;
	int pending_terminate;
	int terminate;
	TaskHandle_t task;
	SemaphoreHandle_t run_signal;
	SemaphoreHandle_t timeout_list_lock;
};

static struct eloop_global	eloop;
static TickType_t eloop_rearrange_timeout(void);

QueueHandle_t eloop_message_queue_req = NULL;
QueueHandle_t eloop_message_queue_rsp = NULL;

#if 0
#ifdef CONFIG_NO_STDOUT_DEBUG
#include "system_common.h"
#include "hal_uart.h"
#ifdef wpa_printf
#undef wpa_printf
static void wpa_printf(int level, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	system_vprintf(fmt, ap);
	system_printf("\n");
}
#endif
#endif
#endif

int eloop_init(void)
{
	os_memset(&eloop, 0, sizeof(eloop));

	dl_list_init(&eloop.timeout);
	dl_list_init(&eloop.execute);

	eloop.run_signal = xSemaphoreCreateBinary();
	eloop.timeout_list_lock = xSemaphoreCreateMutex();

	eloop.task = xTaskGetHandle("wpa_supplicant");

	eloop_message_queue_req = xQueueCreate(ELOOP_MESSAGE_COUNT, sizeof(eloop_msg_t));
	if (eloop_message_queue_req == NULL)
	{
		/* fail to create message queue for eloop */
		return -1;
	}

	eloop_message_queue_rsp = xQueueCreate(ELOOP_MESSAGE_COUNT, sizeof(ctrl_iface_resp_t));
	if (eloop_message_queue_rsp == NULL)
	{
		/* fail to create message queue for eloop */
		return -1;
	}
	if (!eloop.task) {
		wpa_printf(MSG_ERROR, "eloop: Unable to find wpa_supplicant task.\n");
		return -1;
	}

	return 0;
}

static bool lock_timeout_list()
{
	const int MAX_TIMEOUT = pdMS_TO_TICKS(portMAX_DELAY);
	return (xSemaphoreTake(eloop.timeout_list_lock, MAX_TIMEOUT) == pdTRUE);
}

static bool try_lock_timeout_list()
{
	return (xSemaphoreTake(eloop.timeout_list_lock, 0) == pdTRUE);
}

static void unlock_timeout_list()
{
	xSemaphoreGive(eloop.timeout_list_lock);
}

//-----------------------------------------------------------------------//
// README: Changed it from static void to void because it is called to
//  trigger eloop in the function below.
//    - wpa_cmd_receive() @crtl_iface_freeRTOS.c
//    - wpa_cli_send_and_resp() @api_wifi.c
//-----------------------------------------------------------------------//
void eloop_run_signal()
{
	xSemaphoreGive(eloop.run_signal);
}

static void eloop_wait_for_signal(TickType_t max)
{
	xSemaphoreTake(eloop.run_signal, max);
}

static int os_reltime_before_or_same(struct os_reltime *a,
				    struct os_reltime *b)
{
	return (a->sec < b->sec) ||
		(a->sec == b->sec && a->usec <= b->usec);
}


int eloop_sock_requeue(void)
{
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
	return 0;
}

int eloop_register_read_sock(int sock, eloop_sock_handler handler,
		void *eloop_data, void *user_data)
{
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
	return 0;
}

void eloop_unregister_read_sock(int sock)
{
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
}

int eloop_register_sock(int sock, eloop_event_type type,
		eloop_sock_handler handler,
		void *eloop_data, void *user_data)
{
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
	return 0;
}

void eloop_unregister_sock(int sock, eloop_event_type type)
{
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
}

#include "system_common.h"

/* the eloop.execute entry whose handler is running (eloop task) */
static struct eloop_timeout *eloop_running;

static void eloop_remove_timeout(struct eloop_timeout *timeout)
{
	dl_list_del(&timeout->list);
	wpa_trace_remove_ref(timeout, eloop, timeout->eloop_data);
	wpa_trace_remove_ref(timeout, user, timeout->user_data);
	os_free(timeout);
}

TickType_t eloop_rearrange_timeout(void)
{
	struct eloop_timeout *eto = NULL, *prev = NULL, *first = NULL;
	struct os_reltime now;

	os_get_reltime(&now);

	if (!lock_timeout_list())
		return 1; // return min value for the delay to come this again

	if (dl_list_empty(&eloop.timeout)) {
		unlock_timeout_list();
		return portMAX_DELAY;
	}

	dl_list_for_each_safe(eto, prev, &eloop.timeout, struct eloop_timeout, list) {
		if (os_reltime_before_or_same(&eto->time, &now)) {
			uint32_t flags = system_irq_save();
			dl_list_del(&eto->list);
			dl_list_add_tail(&eloop.execute, &eto->list);
			system_irq_restore(flags);
		}
	}

	first = dl_list_first(&eloop.timeout, struct eloop_timeout, list);

	unlock_timeout_list();

	if (!first)
		return portMAX_DELAY;

	return pdMS_TO_TICKS((first->time.sec - now.sec) * 1000 +
				(first->time.usec - now.usec + 1) / 1000);
}

static int eloop_trigger_timeout(void)
{
	struct eloop_timeout *timeout = NULL, *prev = NULL;
	int executed = 0;

	dl_list_for_each_safe(timeout, prev, &eloop.execute,
		struct eloop_timeout, list) {
		eloop_running = timeout;
		timeout->handler(timeout->eloop_data, timeout->user_data);
		eloop_running = NULL;
#if defined(INCLUDE_AP_MANY_STA_DIAG)
		nrc_apdiag_memset_ok("eloop", (void *) timeout->handler);
#endif

		uint32_t flags = system_irq_save();
		eloop_remove_timeout(timeout);
		system_irq_restore(flags);

		executed++;
	}

	return 0;
}



int eloop_register_timeout(unsigned int secs, unsigned int usecs,
		eloop_timeout_handler handler,
		void *eloop_data, void *user_data)
{
	struct eloop_timeout *timeout = NULL, *tmp = NULL;
	int cnt = 0;

	if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED &&
		secs == 0 && usecs == 0) {
		if (handler) {
			handler(eloop_data, user_data);
		};
		return 0;
	}

	timeout = (struct eloop_timeout *) os_zalloc(sizeof(*timeout));

	if (!timeout) {
		wpa_printf(MSG_ERROR, "eloop: Failed to allocate new timeout \n");
		return -1;
	}

	if (os_get_reltime(&timeout->time) < 0) {
		os_free(timeout);
		return -1;
	}

	timeout->eloop_data	= eloop_data;
	timeout->user_data	= user_data;
	timeout->handler	= handler;

	if (!lock_timeout_list()){
		os_free(timeout);
		return -1;
	}

	if (secs == 0 && usecs == 0) {
		//-------------------------------------------------------------//
		// README: Protected eloop.execute list with an interrupt mask
		//  due to the lack of protection. eloop.execute is accessed
		//  through the follwing functions.
		//  - eloop_rearrange_timeout()
		//  - eloop_trigger_timeout()
		//  - eloop_register_timeout()
		//  - eloop_deplete_timeout()
		//  - eloop_replenish_timeout()
		//  - eloop_run()
		//-------------------------------------------------------------//
		uint32_t flags = system_irq_save();
		dl_list_add_tail(&eloop.execute, &timeout->list);
		system_irq_restore(flags);

		unlock_timeout_list();
		eloop_run_signal();
		return 0;
	}

	timeout->time.sec	+= secs;
	timeout->time.usec	+= usecs;

	while (timeout->time.usec >= SEC_TO_US(1)) {
		timeout->time.sec++;
		timeout->time.usec -= US_TIME_UNIT;
	}

	if (dl_list_empty(&eloop.timeout)) {
		dl_list_add_tail(&eloop.timeout, &timeout->list);
		//-------------------------------------------------------------//
		// README: If calling eloop while holding the semaphore for
		//  eloop.timeout, other tasks may not be able to acquire the
		//  semaphore and could end up in a waiting state, potentially
		//  causing malfunction.
		//-------------------------------------------------------------//
		unlock_timeout_list();
		eloop_run_signal();
		return 0;
	} else {
		cnt = 0;
		dl_list_for_each(tmp, &eloop.timeout, struct eloop_timeout, list) {
			if (os_reltime_before(&timeout->time, &tmp->time)) {
				dl_list_add(tmp->list.prev, &timeout->list);
				unlock_timeout_list();

				if (cnt == 0) // Re-calcuate how much in sleep
					eloop_run_signal();

				return 0;
			}
			cnt++;
		}
		dl_list_add_tail(&eloop.timeout, &timeout->list);
	}
	unlock_timeout_list();

	return 0;
}

static void eloop_cancelled_timeout(void *eloop_data, void *user_data)
{
}

/*
 * A cancel must also reach eloop.execute: an entry there (due, or registered
 * with no delay) has not run yet, and its context is usually freed right after
 * the cancel (wpa_auth_sta_deinit(), ap_free_sta()). eloop_trigger_timeout()
 * may be walking that list, so the entry is not unlinked here; its handler
 * becomes a no-op and the walk frees it. The running entry is left alone, as
 * upstream eloop has already unlinked it before calling its handler.
 * Returns the number of entries cancelled (at most max).
 */
static int eloop_cancel_queued(eloop_timeout_handler handler,
		void *eloop_data, void *user_data, int max)
{
	struct eloop_timeout *t;
	int hit = 0;
	uint32_t flags = system_irq_save();

	dl_list_for_each(t, &eloop.execute, struct eloop_timeout, list) {
		if (hit < max && t != eloop_running && t->handler == handler &&
			(t->eloop_data == eloop_data ||
				eloop_data == ELOOP_ALL_CTX) &&
			(t->user_data == user_data ||
				user_data == ELOOP_ALL_CTX)) {
			t->handler = eloop_cancelled_timeout;
			hit++;
		}
	}
	system_irq_restore(flags);
	if (hit)
		wpa_printf(MSG_DEBUG, "eloop: cancel dropped %d queued %p",
			hit, handler);
	return hit;
}

int eloop_cancel_timeout(eloop_timeout_handler handler,
		void *eloop_data, void *user_data)
{
	struct eloop_timeout *timeout, *prev;
	int removed = 0;

	if (!lock_timeout_list())
		return -1;

	removed = eloop_cancel_queued(handler, eloop_data, user_data, 0x7fffffff);

	dl_list_for_each_safe(timeout, prev, &eloop.timeout,
		struct eloop_timeout, list) {
		if (timeout->handler == handler &&
			(timeout->eloop_data == eloop_data ||
				eloop_data == ELOOP_ALL_CTX) &&
			(timeout->user_data == user_data ||
				user_data == ELOOP_ALL_CTX)) {
			eloop_remove_timeout(timeout);
			removed++;
		}
	}
	unlock_timeout_list();

	return removed;
}

int eloop_cancel_timeout_one(eloop_timeout_handler handler,
		void *eloop_data, void *user_data,
		struct os_reltime *remaining)
{
	struct eloop_timeout *timeout, *prev;
	int removed = 0;
	struct os_reltime now;

	if (!lock_timeout_list())
		return -1;

	os_get_reltime(&now);
	remaining->sec = remaining->usec = 0;

	dl_list_for_each_safe(timeout, prev, &eloop.timeout,
		struct eloop_timeout, list) {
		if (timeout->handler == handler &&
			(timeout->eloop_data == eloop_data) &&
			(timeout->user_data == user_data)) {
			removed = 1;
			if (os_reltime_before(&now, &timeout->time))
				os_reltime_sub(&timeout->time, &now, remaining);
			eloop_remove_timeout(timeout);
			break;
		}
	}
	/* already due: nothing remaining */
	if (!removed)
		removed = eloop_cancel_queued(handler, eloop_data, user_data, 1);
	unlock_timeout_list();
	return removed;
}

int eloop_is_timeout_registered(eloop_timeout_handler handler,
		void *eloop_data, void *user_data)
{
	struct eloop_timeout *tmp;

	if (!lock_timeout_list())
		return -1;

	dl_list_for_each(tmp, &eloop.timeout, struct eloop_timeout, list) {
		if (tmp->handler == handler &&
			tmp->eloop_data == eloop_data &&
			tmp->user_data == user_data) {
			unlock_timeout_list();
			return 1;
		}
	}
	{
		/* due but not run yet is still registered */
		uint32_t flags = system_irq_save();

		dl_list_for_each(tmp, &eloop.execute, struct eloop_timeout, list) {
			if (tmp != eloop_running && tmp->handler == handler &&
				tmp->eloop_data == eloop_data &&
				tmp->user_data == user_data) {
				system_irq_restore(flags);
				unlock_timeout_list();
				return 1;
			}
		}
		system_irq_restore(flags);
	}
	unlock_timeout_list();
	return 0;
}

int eloop_deplete_timeout(unsigned int req_secs, unsigned int req_usecs,
		eloop_timeout_handler handler, void *eloop_data,
		void *user_data)
{
	struct os_reltime now, requested, remaining;
	struct eloop_timeout *tmp;

	if (!lock_timeout_list())
		return -1;

#if !defined(INCLUDE_MEASURE_AIRTIME)
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */

	dl_list_for_each(tmp, &eloop.timeout, struct eloop_timeout, list) {
		if (tmp->handler == handler &&
		    tmp->eloop_data == eloop_data &&
		    tmp->user_data == user_data) {
			requested.sec = req_secs;
			requested.usec = req_usecs;
			os_get_reltime(&now);
			os_reltime_sub(&tmp->time, &now, &remaining);
			if (os_reltime_before(&requested, &remaining)) {
				if (os_get_reltime(&tmp->time) < 0) {
					os_free(tmp);
					unlock_timeout_list();
					return -1;
				}
				tmp->time.sec += requested.sec;
				tmp->time.usec += requested.usec;
				if (requested.sec == 0 && requested.usec == 0) {
					dl_list_del(&tmp->list);
					uint32_t flags = system_irq_save();
					dl_list_add_tail(&eloop.execute, &tmp->list);
					system_irq_restore(flags);
				} else {
					while (tmp->time.usec >= SEC_TO_US(1)) {
						tmp->time.sec++;
						tmp->time.usec -= US_TIME_UNIT;
					}
				}
				unlock_timeout_list();
				eloop_run_signal();
				return 1;
			}
			unlock_timeout_list();
			return 0;
		}
	}
	unlock_timeout_list();
	return -1;
}

int eloop_replenish_timeout(unsigned int req_secs, unsigned int req_usecs,
			    eloop_timeout_handler handler, void *eloop_data,
			    void *user_data)
{
	struct os_reltime now, requested, remaining;
	struct eloop_timeout *tmp;
	//int ret = -1;

	if (!lock_timeout_list())
		return -1;

	dl_list_for_each(tmp, &eloop.timeout, struct eloop_timeout, list) {
		if (tmp->handler == handler &&
		    tmp->eloop_data == eloop_data &&
		    tmp->user_data == user_data) {
			requested.sec = req_secs;
			requested.usec = req_usecs;
			os_get_reltime(&now);
			os_reltime_sub(&tmp->time, &now, &remaining);
			if (os_reltime_before(&remaining, &requested)) {
				if (os_get_reltime(&tmp->time) < 0) {
					os_free(tmp);
					unlock_timeout_list();
					return -1;
				}
				tmp->time.sec += requested.sec;
				tmp->time.usec += requested.usec;
				if (requested.sec == 0 && requested.usec == 0) {
					dl_list_del(&tmp->list);
					uint32_t flags = system_irq_save();
					dl_list_add_tail(&eloop.execute, &tmp->list);
					system_irq_restore(flags);
				} else {
					while (tmp->time.usec >= SEC_TO_US(1)) {
						tmp->time.sec++;
						tmp->time.usec -= US_TIME_UNIT;
					}
				}
				unlock_timeout_list();
				eloop_run_signal();
				return 1;
			}
			unlock_timeout_list();
			return 0;
		}
	}
	unlock_timeout_list();
	return -1;
}

int eloop_register_signal(int sig, eloop_signal_handler handler,
		void *user_data)
{
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
	return 0;
}

int eloop_register_signal_terminate(eloop_signal_handler handler,
		void *user_data)
{
#if !defined(INCLUDE_MEASURE_AIRTIME)
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
	return 0;
}

int eloop_register_signal_reconfig(eloop_signal_handler handler,
		void *user_data)
{
#if !defined(INCLUDE_MEASURE_AIRTIME)
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME)	*/
	return 0;
}

void eloop_run(void)
{
	TickType_t next;
	eloop_msg_t eloop_msg;

	while (!eloop.terminate && !eloop.pending_terminate) {
		eloop_trigger_timeout();
		next = eloop_rearrange_timeout();
		//-------------------------------------------------------------//
		// README: Protected eloop.execute list with an interrupt mask
		//  due to the lack of protection.
		//-------------------------------------------------------------//
		uint32_t flags = system_irq_save();
		int ret = dl_list_empty(&eloop.execute);
		system_irq_restore(flags);

		if (!ret)
			continue;

		eloop_wait_for_signal(next);

		//---------------------------------------------------------------------//
		// README: If a wpa command is invoked via cli or api_wifi, a Message is
		//  sent through the following function.
		//   - wpa_cmd_receive() @ctrl_iface_freeRTOS.c
		//   - wpa_cli_send_and_resp() @api_wifi.c
		//---------------------------------------------------------------------//
		if (xQueueReceive(eloop_message_queue_req, &eloop_msg, 0) != pdPASS) {
			wpa_printf(MSG_DEBUG, "eloop: %s, xQueueReceive() failed", __func__);
		} else {
			if (eloop_msg.wait_rsp) {
				ctrl_iface_resp_t *resp = ctrl_iface_receive_response(eloop_msg.vif_id, "%s", eloop_msg.buf);
				if (resp) {
					if (xQueueSend(eloop_message_queue_rsp, resp, 0) == pdPASS) {
						os_free(resp);
					} else {
						wpa_printf(MSG_ERROR, "eloop: %s, xQueueSend() failed", __func__);
						CTRL_IFACE_RESP_FREE(resp);
					}
				} else {
					/* NRC: no reply (out of heap, or none made): a
					 * FAIL now, not a requester waiting its 5 s out */
					ctrl_iface_resp_t fail = { .len = -1, .msg = NULL };

					xQueueSend(eloop_message_queue_rsp, &fail, 0);
				}
			} else {
				ctrl_iface_receive(eloop_msg.vif_id, eloop_msg.buf);
			}
			os_free(eloop_msg.buf);
			os_memset(&eloop_msg, 0, sizeof(eloop_msg_t));
		}
	}
	eloop.terminate = 0;
}

void eloop_terminate(void)
{
	wpa_printf(MSG_INFO, "eloop: %s", __func__);
	eloop.terminate = 1;
	eloop_run_signal();
}

void eloop_destroy(void)
{
	struct eloop_timeout *timeout, *prev;
	struct os_reltime now;

	os_get_reltime(&now);
	dl_list_for_each_safe(timeout, prev, &eloop.timeout,
					struct eloop_timeout, list) {
		int sec, usec;
		sec = timeout->time.sec - now.sec;
		usec = timeout->time.usec - now.usec;
		if (timeout->time.usec < now.usec) {
			sec--;
			usec += 1000000;
		}
		wpa_printf(MSG_INFO, "ELOOP: remaining timeout: %d.%06d "
			"eloop_data=%p user_data=%p handler=%p",
			sec, usec, timeout->eloop_data, timeout->user_data,
			timeout->handler);
		wpa_trace_dump_funcname("eloop unregistered timeout handler",
					timeout->handler);
		wpa_trace_dump("eloop timeout", timeout);
		eloop_remove_timeout(timeout);
	}
	vSemaphoreDelete(eloop.run_signal);
	vSemaphoreDelete(eloop.timeout_list_lock);
}

int eloop_terminated(void)
{
	return 0;
}

void eloop_wait_for_read_sock(int sock)
{
}
