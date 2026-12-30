/*
 * MIT License
 *
 * Copyright (c) 2024 Newracom, Inc.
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

#ifndef __NRC_SDK_LOG_H__
#define __NRC_SDK_LOG_H__

#include <stdarg.h>
#include <stdbool.h>

#include "hal_log.h"

/**
 * SDK Log Level definitions
 *
 * Console print level, for prints that carry a level: the SDK macros
 * below, the modem trace logs, nrc_usr_print() and printf(). Such a print
 * goes out when its level is at or below this level, or while a console
 * command (or its echo) runs. nrc_usr_print() and printf() are SDK_LOG_INFO.
 * system_printf()/hal_uart_printf() and console command output have no level
 * and are always printed.
 *
 * The level is SDK_LOG_INFO at boot and can be changed at run time with
 * nrc_uart_console_set_log_level(). The wpa_supplicant console level is
 * separate (nrc_uart_console_set_wpa_log_level()).
 *
 * Usage in SDK/API code:
 *   static const char *TAG = "WIFI";
 *   SDK_LOGE(TAG, "connect failed: %d\n", ret);
 *   SDK_LOGI(TAG, "scan done, n=%d\n", n);
 *   SDK_LOGD(TAG, "freq=%u\n", freq);
 *
 * Output format:
 *   [E][WIFI] connect failed: -1
 *   [I][WIFI] scan done, n=3
 */

#define SDK_LOG_NONE    HAL_LOG_FORCE
#define SDK_LOG_ERROR   HAL_LOG_ERROR
#define SDK_LOG_WARN    HAL_LOG_WARN
#define SDK_LOG_INFO    HAL_LOG_INFO
#define SDK_LOG_DEBUG   HAL_LOG_DEBUG

/* --- Log macros ---------------------------------------------------------- */

#define SDK_LOGE(tag, fmt, ...) \
	hal_log_printf(SDK_LOG_ERROR, "[E][%s] " fmt, tag, ##__VA_ARGS__)

#define SDK_LOGW(tag, fmt, ...) \
	hal_log_printf(SDK_LOG_WARN, "[W][%s] " fmt, tag, ##__VA_ARGS__)

#define SDK_LOGI(tag, fmt, ...) \
	hal_log_printf(SDK_LOG_INFO, "[I][%s] " fmt, tag, ##__VA_ARGS__)

#define SDK_LOGD(tag, fmt, ...) \
	hal_log_printf(SDK_LOG_DEBUG, "[D][%s] " fmt, tag, ##__VA_ARGS__)

#endif /* __NRC_SDK_LOG_H__ */
