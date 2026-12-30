/*
 * uart0_console.h -- UART0 console backend interface
 *
 * Shared between fdk (bare-metal / SC16IS752_NO_RTOS) and
 * standalone (FreeRTOS).  FreeRTOS types are guarded.
 */

#ifndef __UART0_CONSOLE_H__
#define __UART0_CONSOLE_H__

#include <stdint.h>

#if !defined(SC16IS752_NO_RTOS)
#include "nrc_console.h"
#include "FreeRTOS.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---- RTOS path (standalone) ------------------------------------------- */
#if !defined(SC16IS752_NO_RTOS)

/** Ops table registered with nrc_console_register() by uart0_console_init(). */
extern const console_ops_t uart0_console_ops;

/** Initialise UART0 buffered console backend (create tasks, alloc ring buf). */
void uart0_console_init(void (*cli_callback)(char));

/** Notify RX task from ISR (ISR has disabled RX interrupt). */
void uart0_console_rx_notify(BaseType_t *higher_woken);
/** No-op stub kept for link compatibility. */
void uart0_console_rx_enqueue(uint8_t c, BaseType_t *higher_woken);

#endif /* !SC16IS752_NO_RTOS */

/* ---- NO_RTOS path (fdk modemtest) ------------------------------------- */
#if defined(SC16IS752_NO_RTOS)

/** Open drv_uart and configure GPIO pins (called once from app_main). */
void uart0_console_init_nofrtos(void);

/** Write one byte to UART0 TX via drv_uart_write(). */
void uart0_console_putchar_poll(int c);

/** Non-blocking read: returns char (0-255) or -1 if RX FIFO empty. */
int  uart0_console_getchar_poll(void);

#endif /* SC16IS752_NO_RTOS */

#ifdef __cplusplus
}
#endif

#endif /* __UART0_CONSOLE_H__ */
