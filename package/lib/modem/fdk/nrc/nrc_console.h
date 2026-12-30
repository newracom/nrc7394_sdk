/*
 * nrc_console.h -- Console backend ops abstraction
 *
 * Decouples hal_uart_printf() from any specific console implementation.
 * A backend (UART0 buffered, SC16IS752, ...) registers a console_ops_t
 * table at init time.  All output is then dispatched through g_ops.
 *
 * Backend registration:
 *   uart0_console.c   calls nrc_console_register(&uart0_console_ops)
 *   sc16is752_console.c calls nrc_console_register(&sc16is752_console_ops)
 *
 * If no backend is registered, nrc_console_output() returns false and
 * the caller (hal_uart_printf) falls back to direct nrc_hsuart_str().
 */

#ifndef __NRC_CONSOLE_H__
#define __NRC_CONSOLE_H__

#include <stdarg.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Backend ops table
 * ---------------------------------------------------------------------- */
typedef struct {
    /** Write a NUL-terminated string to the console output channel.
     *  Must tolerate NULL str gracefully. */
    void (*output)(const char *str);

    /** Write len bytes (no NUL required). Preferred over output() when
     *  available -- avoids strlen() and copy overhead. */
    void (*write)(const char *buf, int len);

    /** Called once from standalone_main() (before vTaskStartScheduler()).
     *  Creates any RTOS tasks; output queued so far is drained by them.
     *  May be NULL if not needed. */
    void (*late_init)(void);

    /** CLI "show" handler -- prints backend statistics. May be NULL. */
    int  (*show)(void);

    /** CLI "reset" handler -- clears statistics. May be NULL. */
    void (*reset)(void);

    /** Fatal path (fault/assert): flush everything queued with polled I/O
     *  and keep all later output synchronous. May be NULL. */
    void (*panic)(void);

    /** Human-readable backend name (e.g. "UART0", "SC16IS752"). */
    const char *name;
} console_ops_t;

/* -------------------------------------------------------------------------
 * Public API
 * ---------------------------------------------------------------------- */

/**
 * @brief  Register the active console backend.
 *
 *         Called by uart0_console_init() or console_init() to install the
 *         ops table for the selected backend.  Passing NULL unregisters any
 *         current backend (output falls through to direct HW in hal_uart_printf).
 */
void nrc_console_register(const console_ops_t *ops);

/**
 * @brief  Dispatch a string to the currently registered backend.
 *
 * @return true  if a backend was registered and output() was called.
 *         false if no backend is registered (caller should fall back to HW).
 */
bool nrc_console_output(const char *str);

/**
 * @brief  Write len bytes to the registered backend (no NUL required).
 *
 *         Calls ops->write() if available, otherwise falls back to
 *         ops->output() via NUL-terminated chunks.
 *
 * @return true  if a backend handled the data.
 *         false if no backend is registered.
 */
bool nrc_console_write(const char *buf, int len);

/**
 * @brief  Forward to ops->late_init() if registered.
 *         Call once from standalone_main().
 */
void nrc_console_late_init(void);

/**
 * @brief  Forward to ops->panic() if registered.
 *         Call from fault/assert paths before halting, with IRQs masked.
 */
void nrc_console_panic(void);

/**
 * @brief  Return the currently registered ops table, or NULL.
 */
const console_ops_t *nrc_console_get_ops(void);

/**
 * @brief  Format and send one message (per-call buffer, CLI output callback,
 *         backend, UART0 before a backend is up). The print API overrides
 *         call it after their own filter.
 */
void nrc_console_vprintf(const char *f, va_list ap);

#ifdef __cplusplus
}
#endif

#endif /* __NRC_CONSOLE_H__ */
