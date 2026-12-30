#ifndef __HAL_LOG_H__
#define __HAL_LOG_H__

#include <stdarg.h>
#include <stdbool.h>

/* Console print level, for prints that carry a level: hal_log_printf()/
 * hal_log_vprintf(), the trace macros (V/I/E), nrc_sdk_log and libc printf()
 * (INFO). Such a print goes out when its level is at or below the current
 * level, or while a console (CLI) command or its echo is running.
 * Plain hal_uart_printf()/hal_uart_vprintf()/system_printf() have no level
 * and are not filtered. Same numbers as SDK_LOG_*.
 * Built in the standalone firmware (hal_log.c, -DINCLUDE_HAL_LOG); in the
 * others (bootloader, host mode, lmac test) every print goes out. */
#define HAL_LOG_FORCE		0	/* always printed (CPA, A(), dumps) */
#define HAL_LOG_ERROR		1
#define HAL_LOG_WARN		2
#define HAL_LOG_INFO		3
#define HAL_LOG_DEBUG		4

#if defined(INCLUDE_HAL_LOG)

void hal_log_printf(int level, const char *f, ...);
void hal_log_vprintf(int level, const char *f, va_list ap);

void hal_log_set_level(int level);
int hal_log_get_level(void);

bool hal_log_allowed(int level);

/* Leveled prints of the calling context (task or ISR) pass at every level */
void hal_log_enter(void);
void hal_log_leave(void);

#else /* !defined(INCLUDE_HAL_LOG) */

/* No console print level in this build (not the standalone firmware):
 * every print goes out */
#define hal_log_printf(level, ...)		hal_uart_printf(__VA_ARGS__)
#define hal_log_vprintf(level, f, ap)		hal_uart_vprintf(f, ap)

static inline void hal_log_set_level(int level) { (void)level; }
static inline int hal_log_get_level(void) { return HAL_LOG_DEBUG; }
static inline bool hal_log_allowed(int level) { (void)level; return true; }
static inline void hal_log_enter(void) { }
static inline void hal_log_leave(void) { }

#endif /* INCLUDE_HAL_LOG */

#endif // __HAL_LOG_H__
