/*
 * sc16is752_console.h -- NXP SC16IS752 dual UART bridge, console backend (SPI or I2C)
 *
 * Provides a drop-in replacement (and runtime-switchable alternative) for the
 * chip-native UART0 console path used in standalone_xip.
 *
 */

#ifndef __SC16IS752_CONSOLE_H__
#define __SC16IS752_CONSOLE_H__

#include <stdint.h>
#include <stdbool.h>

#include "nrc_console.h"

#ifdef __cplusplus
extern "C" {
#endif


/* -------------------------------------------------------------------------
 * API
 * ---------------------------------------------------------------------- */

bool sc16is752_console_enabled(void);

#ifdef CONFIG_SC16IS75X_CONSOLE
void console_init(int uart_vector, void (*cli_rxcb)(char));
void sc16is752_console_output(const char *str);
void sc16is752_console_write(const char *buf, int len);
bool sc16is752_console_ready(void);

/** Bytes dropped because the ring was full in a context that cannot block. */
extern volatile uint32_t g_tx_drop_count;

/** ops table -- registered with nrc_console_register() on init success. */
extern const console_ops_t sc16is752_console_ops;
#endif /* CONFIG_SC16IS75X_CONSOLE */


#ifdef __cplusplus
}
#endif

#endif /* __SC16IS752_CONSOLE_H__ */
