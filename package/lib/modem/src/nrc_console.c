/*
 * nrc_console.c -- Console backend ops dispatcher
 *
 * Tiny dispatch layer: all output from hal_uart_printf() flows through
 * nrc_console_output() which calls the registered backend's output().
 *
 * A backend registers itself by calling nrc_console_register(&xxx_ops)
 * during its init function.  If no backend is registered, nrc_console_output()
 * returns false so that hal_uart_printf() can fall back to direct HW output.
 */

#include <stddef.h>
#include <string.h>
#include "nrc_console.h"
#if defined(INCLUDE_USE_CLI)
#include "util_cmd.h"
#include "util_trace.h"
#endif

static const console_ops_t * volatile g_ops = NULL;

void nrc_console_register(const console_ops_t *ops)
{
    g_ops = ops;
}

bool nrc_console_output(const char *str)
{
    if (!g_ops || !g_ops->output)
        return false;
    g_ops->output(str);
    return true;
}

bool nrc_console_write(const char *buf, int len)
{
    int off = 0;

    if (!g_ops || !buf || len <= 0)
        return false;

    if (g_ops->write) {
        g_ops->write(buf, len);
        return true;
    }

    /* Fallback: NUL-terminate in 256-byte chunks and route via output(). */
    if (!g_ops->output)
        return false;

    while (off < len) {
        int n = len - off;
        if (n > 256) n = 256;
        char chunk[257];
        memcpy(chunk, buf + off, n);
        chunk[n] = '\0';
        g_ops->output(chunk);
        off += n;
    }
    return true;
}

void nrc_console_late_init(void)
{
    if (g_ops && g_ops->late_init)
        g_ops->late_init();
}

void nrc_console_panic(void)
{
    const console_ops_t *ops = g_ops;

    if (ops && ops->panic)
        ops->panic();
}

const console_ops_t *nrc_console_get_ops(void)
{
    return g_ops;
}

/* -------------------------------------------------------------------------
 * Strong overrides of the weak UART0 console in hal_uart.c / syscalls.c.
 * This file is built with the application only when a console backend is
 * selected, so the modem library keeps its plain UART0 console.
 * ---------------------------------------------------------------------- */
#if defined(CONFIG_NRC_CONSOLE)
#include <stdarg.h>
#include <stdio.h>
#include <errno.h>
#include "system.h"
#include "system_common.h"
#include "hal_uart.h"

extern void (*user_cli_output_callback)(const char *data);
extern bool sc16is752_console_enabled(void);
extern bool hal_uart_is_print_enabled(void);

/* Set while the CLI handles input; CONFIG_APP_LOG_ONLY prints only then */
static volatile bool g_cli_ctx = false;

void nrc_cli_context_set(bool active)
{
    g_cli_ctx = active;
}

/* libc printf gate; a HAL with a console print level provides its own */
__attribute__((weak)) bool hal_uart_is_write_enabled(void)
{
    return hal_uart_is_print_enabled();
}

/* LF to CRLF on output; same default as syscalls.c, for HALs without it */
__attribute__((weak)) bool hal_uart_is_crlf_enabled(void)
{
    return false;
}

/* In place, as hal_uart.c does for UART0: CR before every bare LF, cut at
 * the buffer end */
static void _crlf_expand(char *buf, size_t sz)
{
    size_t len = strlen(buf), extra, i, src, dst;

    for (;;) {
        extra = 0;
        for (i = 0; i < len; i++)
            if (buf[i] == '\n' && (i == 0 || buf[i - 1] != '\r'))
                extra++;
        if (len + extra < sz || len == 0)
            break;
        buf[--len] = '\0';
    }

    src = len;
    dst = len + extra;
    buf[dst] = '\0';
    while (src > 0) {
        char c = buf[--src];

        buf[--dst] = c;
        if (c == '\n' && (src == 0 || buf[src - 1] != '\r'))
            buf[--dst] = '\r';
    }
}

/* Formats into a per-call buffer and sends it: the core every print API
 * ends in once its own filter has passed */
void nrc_console_vprintf(const char *f, va_list ap)
{
    char buf[PRINT_BUFFER_SIZE];

    vsnprintf(buf, sizeof(buf), f, ap);
    if (hal_uart_is_crlf_enabled())
        _crlf_expand(buf, sizeof(buf));

    if (user_cli_output_callback) {
        user_cli_output_callback(buf);
        return;
    }

    /* Direct UART0 only before a backend is up and SC16 is not the console */
    if (nrc_console_output(buf) || sc16is752_console_enabled())
        return;
    nrc_hsuart_str(g_print_dev, buf);
}

/* Filter of the plain hal_uart print API. A HAL with a console print level
 * funnels into hal_log_vprintf(): override that instead, gated by its
 * hal_log_allowed(level), and drop these three. */
static bool _print_allowed(void)
{
    if (user_cli_output_callback)
        return true;
    if (!hal_uart_is_print_enabled())
        return false;
#if defined(CONFIG_APP_LOG_ONLY)
    return g_cli_ctx;
#else
    return true;
#endif
}

void hal_uart_printf(const char *f, ...)
{
    va_list ap;

    if (!f || !_print_allowed())
        return;

    va_start(ap, f);
    nrc_console_vprintf(f, ap);
    va_end(ap);
}

void hal_uart_vprintf(const char *f, va_list ap)
{
    if (!f || !_print_allowed())
        return;

    nrc_console_vprintf(f, ap);
}

void hal_user_printf(const char *f, ...)
{
    va_list ap;

    if (!f)
        return;

    va_start(ap, f);
    nrc_console_vprintf(f, ap);
    va_end(ap);
}

void hal_user_vprintf(const char *f, va_list ap)
{
    if (!f)
        return;

    nrc_console_vprintf(f, ap);
}

static void _write_out(const char *p, int n)
{
    if (!nrc_console_write(p, n) && !sc16is752_console_enabled()) {
        for (int i = 0; i < n; i++)
            nrc_hsuart_putch(g_print_dev, p[i]);
    }
}

int _write(int handle, char *data, int size)
{
#if defined(CONFIG_APP_LOG_ONLY)
    return -1;
#else
    static char prev;
    int start = 0;

    if (!hal_uart_is_write_enabled())
        return 0;

    if (handle != 1 && handle != 2) {
        errno = EBADF;
        return -1;
    }

    if (size <= 0)
        return 0;

    /* LF to CRLF across calls, as syscalls.c does for UART0 */
    if (hal_uart_is_crlf_enabled()) {
        for (int i = 0; i < size; i++) {
            if (data[i] == '\n' && (i ? data[i - 1] : prev) != '\r') {
                if (i > start)
                    _write_out(data + start, i - start);
                _write_out("\r", 1);
                start = i;
            }
        }
    }
    _write_out(data + start, size - start);
    prev = data[size - 1];
    return size;
#endif
}
#endif /* CONFIG_NRC_CONSOLE */

/* -------------------------------------------------------------------------
 * CLI -- "show console" / "reset console"
 * Dispatches to the currently registered backend's show()/reset().
 * ---------------------------------------------------------------------- */
#if defined(INCLUDE_USE_CLI)
static int cmd_show_console(cmd_tbl_t *t, int argc, char *argv[])
{
    const console_ops_t *ops = g_ops;
    if (!ops) {
        CPA("console: no backend registered\n");
        return CMD_RET_FAILURE;
    }
    CPA("console backend: %s\n", ops->name ? ops->name : "?");
    if (ops->show)
        return ops->show();
    CPA("(no statistics available)\n");
    return CMD_RET_SUCCESS;
}

SUBCMD_MAND(show,
    console,
    cmd_show_console,
    "show active console backend statistics",
    "show console");

static int cmd_reset_console(cmd_tbl_t *t, int argc, char *argv[])
{
    const console_ops_t *ops = g_ops;
    if (!ops) {
        CPA("console: no backend registered\n");
        return CMD_RET_FAILURE;
    }
    if (ops->reset)
        ops->reset();
    CPA("console statistics cleared (%s)\n", ops->name ? ops->name : "?");
    return CMD_RET_SUCCESS;
}

SUBCMD_MAND(reset,
    console,
    cmd_reset_console,
    "clear active console backend statistics",
    "reset console");
#endif /* INCLUDE_USE_CLI */
