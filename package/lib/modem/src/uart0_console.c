/*
 * uart0_console.c -- UART0 console backend
 *
 * Lives in fdk/lib/system/ so both fdk (bare-metal) and standalone (FreeRTOS)
 * share a single source file.
 *
 * Bus driver: drv_uart.h (fdk native, id-based API)
 *   drv_uart_open(drv_uart_id0)
 *   drv_uart_write(drv_uart_id0, byte)
 *   drv_uart_read(drv_uart_id0, &byte)
 *   drv_uart_ioctl(drv_uart_id0, opt, val)
 *
 * Build-time selection:
 *   SC16IS752_NO_RTOS  -> bare-metal path: putchar/getchar wrappers only;
 *                        no buffer, no task.  Used by fdk modemtest as the
 *                        default output path (before console_init).
 *   !SC16IS752_NO_RTOS -> FreeRTOS ring-buffer + drain-task path; used by
 *                        standalone.  Registered via nrc_console_register().
 *
 * Pin / baudrate defaults (override via -D in Makefile):
 *   CONFIG_UART0_CON_PIN_TX    8
 *   CONFIG_UART0_CON_PIN_RX    9
 *   CONSOLE_UART_BAUDRATE      115200   (shared with hal/nrc7394/hal_uart.h)
 */

#if defined(SC16IS752_NO_RTOS)
#include "system.h"
#endif
#include <stdint.h>
#include <stdarg.h>
#include "drv_uart.h"

#if !defined(SC16IS752_NO_RTOS)
#include "nrc_types.h"
#include "hal_uart.h"
#include "nrc_console.h"
#include "sc16is752_console.h"
#include "FreeRTOS.h"
#include "task.h"
#include "util_cmd.h"
#include "util_trace.h"

/* Weak stub: overridden by the strong definition in sc16is752_console.c when
 * the SC16 console library is linked.  Returns false otherwise so UART0 RX
 * remains active on builds without SC16 support. */
__attribute__((weak)) bool sc16is752_console_ready(void) { return false; }
#endif

/* -------------------------------------------------------------------------
 * Pin / baud defaults
 * ---------------------------------------------------------------------- */
#ifndef CONFIG_UART0_CON_PIN_TX
#define CONFIG_UART0_CON_PIN_TX   8
#endif
#ifndef CONFIG_UART0_CON_PIN_RX
#define CONFIG_UART0_CON_PIN_RX   9
#endif
#ifndef CONSOLE_UART_BAUDRATE
#define CONSOLE_UART_BAUDRATE     115200UL
#endif

/* =========================================================================
 * Common: UART0 initialisation via drv_uart
 *
 * The fdk startup code already configures UART0 before app_main(), so in
 * many cases drv_uart_open() alone is enough.  _uart0_drv_init() is called
 * once from uart0_console_init() and is safe to call redundantly.
 * ======================================================================= */

/* =========================================================================
 * NO_RTOS -- bare-metal path (fdk modemtest)
 *
 * putchar() in fdk/lib/system/system.c calls HSUART_TransferData().
 * When CONFIG_SC16IS752_CONSOLE is NOT defined, system_printf() still routes
 * through putchar() -> drv_uart_write().  This file simply exports the
 * drv_uart putchar/getchar wrappers; system.c uses them via #ifdef guard.
 * ======================================================================= */
#if defined(SC16IS752_NO_RTOS)

static bool g_uart0_opened = false;

static void _uart0_drv_init(void)
{
    if (g_uart0_opened)
        return;
    drv_uart_open(drv_uart_id0);
    drv_uart_ioctl(drv_uart_id0, DRV_UART_IOCTL_OPT_GPIO_TX, CONFIG_UART0_CON_PIN_TX);
    drv_uart_ioctl(drv_uart_id0, DRV_UART_IOCTL_OPT_GPIO_RX, CONFIG_UART0_CON_PIN_RX);
    drv_uart_ioctl(drv_uart_id0, DRV_UART_IOCTL_OPT_STARTUP, 0);
    g_uart0_opened = true;
}

void uart0_console_init_nofrtos(void)
{
    _uart0_drv_init();
}

/* Replaces HSUART_TransferData() byte-by-byte */
void uart0_console_putchar_poll(int c)
{
    drv_uart_write(drv_uart_id0, (uint32_t)(uint8_t)c);
}

/* Non-blocking: returns char or -1 */
int uart0_console_getchar_poll(void)
{
    uint32_t dat = 0;
    if (drv_uart_read(drv_uart_id0, &dat) == 0)
        return (int)(uint8_t)dat;
    return -1;
}

#endif /* SC16IS752_NO_RTOS */

/* =========================================================================
 * RTOS path -- FreeRTOS ring-buffer + drain task (standalone)
 * ======================================================================= */
#if !defined(SC16IS752_NO_RTOS)

/* -------------------------------------------------------------------------
 * RX: ISR notifies task, task drains FIFO (no ring buffer needed)
 *
 * Flow:
 *   RX interrupt fires
 *   -> hal_uart_isr disables RX interrupt + calls uart0_console_rx_notify()
 *   -> _uart0_cli_task wakes from ulTaskNotifyTake()
 *   -> drains nrc_hsuart_getch() until empty
 *   -> re-enables RX interrupt
 * ---------------------------------------------------------------------- */
#define UART0_CLI_TASK_STACK  512
#define UART0_CLI_TASK_PRIO   (tskIDLE_PRIORITY + 3)

static volatile uint32_t g_uart0_rx_bytes = 0;
static volatile uint32_t g_uart0_rx_drop  = 0;  /* unused, kept for show() */
static TaskHandle_t      g_uart0_cli_task = NULL;

/* Stored locally to avoid coupling to hal_uart.c's g_cli_callback extern */
static void (*g_uart0_cli_cb)(char) = NULL;

/* Called from ISR -- just sends task notification */
void uart0_console_rx_notify(BaseType_t *higher_woken)
{
    if (g_uart0_cli_task)
        vTaskNotifyGiveFromISR(g_uart0_cli_task, higher_woken);
}

/* No-op stub for link compatibility */
void uart0_console_rx_enqueue(uint8_t c, BaseType_t *higher_woken)
{
    (void)c; (void)higher_woken;
}

static void _uart0_cli_task(void *arg)
{
    (void)arg;
    for (;;) {
        /* Sleep until ISR wakes us */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        char c;
        while (nrc_hsuart_getch(g_print_dev, &c)) {
            g_uart0_rx_bytes++;
            if (g_uart0_cli_cb)
                g_uart0_cli_cb(c);
        }
        /* Always re-enable RX interrupt for next byte */
        nrc_hsuart_interrupt(g_print_dev, false, true);
    }
}

/* -------------------------------------------------------------------------
 * TX ring buffer (task-drained, early-boot-safe)
 * ---------------------------------------------------------------------- */
#ifndef CONFIG_UART0_TX_BUF_SZ
#define CONFIG_UART0_TX_BUF_SZ  4096U
#endif

#define UART0_TX_TASK_STACK  512
#define UART0_TX_TASK_PRIO   (tskIDLE_PRIORITY + 2)

static uint8_t          *g_uart0_tx_buf   = NULL;
static volatile uint32_t g_uart0_tx_head  = 0;
static volatile uint32_t g_uart0_tx_tail  = 0;
static volatile uint32_t g_uart0_tx_peak  = 0;
static volatile uint32_t g_uart0_tx_bytes = 0;
static volatile uint32_t g_uart0_tx_drop  = 0;
static TaskHandle_t      g_uart0_tx_task  = NULL;

extern uint8_t g_print_dev;

static inline bool _uart0_in_isr(void)
{
    uint32_t ipsr;
    __asm volatile("MRS %0, IPSR" : "=r"(ipsr));
    return ipsr != 0;
}

static void _uart0_tx_enqueue(const char *str)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) {
        /* Pre-scheduler: write directly via HSUART */
        while (*str)
            nrc_hsuart_putch(g_print_dev, *str++);
        return;
    }

    if (!g_uart0_tx_buf)
        return;

    /*
     * taskENTER_CRITICAL() must not be called from ISR context.
     * Use the ISR-safe variant when running inside an interrupt handler.
     */
    bool in_isr = _uart0_in_isr();
    UBaseType_t saved = 0;
    if (in_isr) {
        saved = taskENTER_CRITICAL_FROM_ISR();
    } else {
        taskENTER_CRITICAL();
    }

    while (*str) {
        uint32_t next = (g_uart0_tx_tail + 1) % CONFIG_UART0_TX_BUF_SZ;
        if (next != g_uart0_tx_head) {
            g_uart0_tx_buf[g_uart0_tx_tail] = (uint8_t)*str;
            g_uart0_tx_tail = next;
        } else {
            g_uart0_tx_drop++;
        }
        str++;
    }
    {
        uint32_t used = (g_uart0_tx_tail - g_uart0_tx_head + CONFIG_UART0_TX_BUF_SZ)
                        % CONFIG_UART0_TX_BUF_SZ;
        if (used > g_uart0_tx_peak)
            g_uart0_tx_peak = used;
    }

    if (in_isr) {
        taskEXIT_CRITICAL_FROM_ISR(saved);
        if (g_uart0_tx_task) {
            BaseType_t higher_woken = pdFALSE;
            vTaskNotifyGiveFromISR(g_uart0_tx_task, &higher_woken);
            portYIELD_FROM_ISR(higher_woken);
        }
    } else {
        taskEXIT_CRITICAL();
        if (g_uart0_tx_task)
            xTaskNotifyGive(g_uart0_tx_task);
    }
}

static void _uart0_tx_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
        while (g_uart0_tx_head != g_uart0_tx_tail) {
            uint8_t c = g_uart0_tx_buf[g_uart0_tx_head];
            g_uart0_tx_head = (g_uart0_tx_head + 1) % CONFIG_UART0_TX_BUF_SZ;
            nrc_hsuart_putch(g_print_dev, (char)c);
            g_uart0_tx_bytes++;
        }
    }
}

/* ---- ops callbacks ----------------------------------------------------- */
static void _uart0_late_init(void)
{
    if (!g_uart0_tx_buf || g_uart0_tx_task)
        return;
    xTaskCreate(_uart0_tx_task, "u0tx",
                UART0_TX_TASK_STACK, NULL, UART0_TX_TASK_PRIO,
                &g_uart0_tx_task);
    if (g_uart0_tx_task)
        xTaskNotifyGive(g_uart0_tx_task);
}

static int _uart0_show(void)
{
    uint32_t buf_sz = g_uart0_tx_buf ? CONFIG_UART0_TX_BUF_SZ : 0;
    uint32_t used   = g_uart0_tx_buf ?
        (g_uart0_tx_tail - g_uart0_tx_head + CONFIG_UART0_TX_BUF_SZ)
        % CONFIG_UART0_TX_BUF_SZ : 0;

    CPA("UART0 console status\n");
    CPA("  baudrate  : %lu\n",  (unsigned long)CONSOLE_UART_BAUDRATE);
    CPA("  TX bytes  : %lu\n",  (unsigned long)g_uart0_tx_bytes);
    CPA("  TX drop   : %lu\n",  (unsigned long)g_uart0_tx_drop);
    CPA("  TX buf    : %lu / %lu bytes used\n",
        (unsigned long)used, (unsigned long)buf_sz);
    CPA("  TX peak   : %lu / %lu bytes\n",
        (unsigned long)g_uart0_tx_peak, (unsigned long)buf_sz);
    CPA("  RX bytes  : %lu\n",  (unsigned long)g_uart0_rx_bytes);
    return CMD_RET_SUCCESS;
}

static void _uart0_reset(void)
{
    g_uart0_tx_bytes = 0;
    g_uart0_tx_drop  = 0;
    g_uart0_tx_peak  = 0;
    g_uart0_rx_bytes = 0;
}

const console_ops_t uart0_console_ops = {
    .output    = _uart0_tx_enqueue,
    .late_init = _uart0_late_init,
    .show      = _uart0_show,
    .reset     = _uart0_reset,
    .name      = "UART0",
};

/* ---- Public init ------------------------------------------------------- */
void uart0_console_init(void (*cli_callback)(char))
{
    g_uart0_cli_cb = cli_callback;

    if (cli_callback && g_uart0_cli_task == NULL) {
        xTaskCreate(_uart0_cli_task, "uart0cli",
                    UART0_CLI_TASK_STACK, NULL, UART0_CLI_TASK_PRIO,
                    &g_uart0_cli_task);
    }

    if (!sc16is752_console_enabled()) {
        if (!g_uart0_tx_buf) {
            g_uart0_tx_buf = pvPortMalloc(CONFIG_UART0_TX_BUF_SZ);
            if (g_uart0_tx_buf)
                g_uart0_tx_head = g_uart0_tx_tail = 0;
        }
        nrc_console_register(&uart0_console_ops);
    }
}

#if defined(CONFIG_NRC_UART0_CONSOLE)
/* Strong overrides of the weak UART0 console in hal_uart.c */
void hal_uart_init(int vector, void (*cli_callback)(char))
{
    hal_uart_init_uart0(vector, cli_callback);
    uart0_console_init(cli_callback);
}

void hal_uart_isr(int vector)
{
    enum nrc_uart_interrupt_e type = nrc_hsuart_interrupt_type(g_print_dev);

    (void)vector;
    if (type == UART_INT_RX_DONE || type == UART_INT_TIMEOUT) {
        BaseType_t higher_woken = pdFALSE;

        /* RX task drains the FIFO and re-enables the interrupt */
        nrc_hsuart_interrupt(g_print_dev, false, false);
        uart0_console_rx_notify(&higher_woken);
        portYIELD_FROM_ISR(higher_woken);
    }
}
#endif

#endif /* !SC16IS752_NO_RTOS */
