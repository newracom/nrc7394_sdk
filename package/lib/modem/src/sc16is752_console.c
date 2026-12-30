/*
 * sc16is752_console.c -- NXP SC16IS750/752 UART bridge (channel A), console backend
 *
 * Bus: I2C (default) or SPI (CONFIG_SC16IS75X_CON_SPI) via the SC16IS750 library.
 *
 * Output: producers copy whole messages into a static ring (IRQs masked only
 * for the copy) and never touch the bus.  The sc16tx task is the only bus
 * owner: it drains the ring in TX-FIFO sized bursts (TXLVL) and also polls
 * RXLVL/RHR for console input, which the sc16rx task hands to the CLI.
 *
 * Ring full:
 *   task, scheduler running, IRQs enabled -> block until the drain frees space
 *   ISR / IRQs masked / scheduler suspended / pre-scheduler / sc16tx itself
 *     -> may use the last SC16_RING_RESERVE bytes; if that is full too the
 *        message is dropped and counted, then reported as one line
 *   fault handler / assert (panic) -> polled flush straight to the device
 *
 * If the chip does not answer (or its TX FIFO stalls) the drain writes to
 * UART0 instead and re-probes the chip periodically.
 */

#include "sc16is752_console.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#include "nrc_types.h"
#include "hal_uart.h"
#include "nrc_console.h"
#include "uart0_console.h"
#include "api_gpio.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "util_cmd.h"
#include "util_trace.h"
#include "system_common.h"

#ifdef CONFIG_SC16IS75X_CON_SPI
#include "api_spi.h"
#else
#include "api_i2c.h"
#endif
#include "sc16is750.h"

/* -------------------------------------------------------------------------
 * Pin / crystal / baud configuration (override via -D in Makefile)
 * ---------------------------------------------------------------------- */
#ifndef CONFIG_SC16IS75X_CON_PIN_MISO
#define CONFIG_SC16IS75X_CON_PIN_MISO   25
#endif
#ifndef CONFIG_SC16IS75X_CON_PIN_MOSI
#define CONFIG_SC16IS75X_CON_PIN_MOSI   28
#endif
#ifndef CONFIG_SC16IS75X_CON_PIN_CLK
#define CONFIG_SC16IS75X_CON_PIN_CLK    29
#endif
#ifndef CONFIG_SC16IS75X_CON_PIN_CS
#define CONFIG_SC16IS75X_CON_PIN_CS     30
#endif
#ifndef CONFIG_SC16IS75X_CON_PIN_SCL
#define CONFIG_SC16IS75X_CON_PIN_SCL    7
#endif
#ifndef CONFIG_SC16IS75X_CON_PIN_SDA
#define CONFIG_SC16IS75X_CON_PIN_SDA    6
#endif
#ifndef CONFIG_SC16IS75X_CON_I2C_ADDR
#define CONFIG_SC16IS75X_CON_I2C_ADDR   0x4d
#endif
#ifndef CONFIG_SC16IS75X_CON_I2C_CLK_HZ
#define CONFIG_SC16IS75X_CON_I2C_CLK_HZ 400000UL
#endif
#ifndef CONFIG_SC16IS75X_CON_I2C_CTRL
#define CONFIG_SC16IS75X_CON_I2C_CTRL   0
#endif
#ifndef CONFIG_SC16IS75X_CON_XTAL_HZ
#define CONFIG_SC16IS75X_CON_XTAL_HZ    14745600UL
#endif
#ifndef CONFIG_SC16IS75X_CON_BAUDRATE
#define CONFIG_SC16IS75X_CON_BAUDRATE   115200UL
#endif
#ifndef CONFIG_SC16IS75X_CON_TX_BUF_SZ
#define CONFIG_SC16IS75X_CON_TX_BUF_SZ  16384
#endif

#ifndef SC16IS752_SPI_CLOCK_HZ
#define SC16IS752_SPI_CLOCK_HZ  4000000UL
#endif

#if (CONFIG_SC16IS75X_CON_TX_BUF_SZ < 4096) || \
	(CONFIG_SC16IS75X_CON_TX_BUF_SZ & (CONFIG_SC16IS75X_CON_TX_BUF_SZ - 1))
#error "CONFIG_SC16IS75X_CON_TX_BUF_SZ must be a power of two >= 4096"
#endif

#if (CONFIG_SC16IS75X_CON_XTAL_HZ / (CONFIG_SC16IS75X_CON_BAUDRATE * 16)) == 0
#error "CONFIG_SC16IS75X_CON_BAUDRATE too high for CONFIG_SC16IS75X_CON_XTAL_HZ"
#endif

/* Baud divisor: XTAL / (baudrate * 16), prescaler 1 */
#define SC16_BAUD_DIVISOR  \
	((uint16_t)(CONFIG_SC16IS75X_CON_XTAL_HZ / (CONFIG_SC16IS75X_CON_BAUDRATE * 16UL)))

#define SC16_LCR_8N1      0x03
#define SC16_LCR_DLAB     0x80
#define SC16_FCR_FIFO_EN  0x01
#define SC16_FCR_RX_RST   0x02
#define SC16_FCR_TX_RST   0x04

/* SPI command byte: bit7 R/W, bit6~3 register, bit2~1 channel */
#define SC16_CH_A   0x00
#define SC16_CMD_WRITE(reg, ch)  (uint8_t)(((reg) & 0x0F) << 3 | ((ch) & 0x06))

/* -------------------------------------------------------------------------
 * Ring / task parameters
 * ---------------------------------------------------------------------- */
#define SC16_RING_SZ        ((uint32_t)CONFIG_SC16IS75X_CON_TX_BUF_SZ)
#define SC16_RING_MASK      (SC16_RING_SZ - 1)
#define SC16_RING_RESERVE   (SC16_RING_SZ / 8)
#define SC16_ATOMIC_MAX     1024	/* bounds the IRQ-off copy; longer writes are split */

#define SC16_FIFO_SZ        64
#define SC16_RXRING_SZ      256

/*
 * sc16tx runs below every Wi-Fi/LMAC/lwIP/wpa/timer task (27..31) so radio
 * work always preempts it, and above app/CLI tasks (0..3) so app load cannot
 * starve it while a high-priority producer is blocked on a full ring.
 */
#define SC16_TX_TASK_PRIO    (configMAX_PRIORITIES - 12)
#define SC16_TX_TASK_STACK   1024
#define SC16_RX_TASK_PRIO    (tskIDLE_PRIORITY + 3)
#define SC16_RX_TASK_STACK   1024

#define SC16_RX_POLL_MS      20
#define SC16_RX_FAST_MS      1	/* poll period while input is arriving (paste) */
#define SC16_RX_FAST_HOLD_MS 100
#define SC16_SPACE_WAIT_MS   10
#define SC16_TX_STALL_MS     1000
#define SC16_REPROBE_MS      5000
#define SC16_PANIC_SPIN_MAX  20000

enum {
	SC16_ST_INIT = 0,
	SC16_ST_READY,
	SC16_ST_FAILED,
};

/* =========================================================================
 * State
 * ======================================================================= */
#ifdef CONFIG_SC16IS75X_CON_SPI
static spi_device_t g_sc16_spi;
#else
static i2c_device_t g_sc16_i2c;
#endif
static SC16IS750_t  g_sc16_dev;

static void (*g_cli_rxcb)(char) = NULL;

static volatile uint8_t  g_state = SC16_ST_INIT;
static volatile bool     g_panic;
static volatile bool     g_in_flush;
static volatile bool     g_bus_busy;

static uint8_t           g_ring[SC16_RING_SZ];
static volatile uint32_t g_wr;
static volatile uint32_t g_rd;
static volatile uint32_t g_waiters;

static StaticSemaphore_t g_space_sem_buf;
static SemaphoreHandle_t g_space_sem;

static uint8_t           g_rxring[SC16_RXRING_SZ];
static volatile uint32_t g_rx_wr;
static volatile uint32_t g_rx_rd;

static StaticTask_t      g_tx_tcb;
static StackType_t       g_tx_stack[SC16_TX_TASK_STACK];
static StaticTask_t      g_rx_tcb;
static StackType_t       g_rx_stack[SC16_RX_TASK_STACK];
static TaskHandle_t      g_tx_task;
static TaskHandle_t      g_rx_task;

/* ---- Statistics -------------------------------------------------------- */
volatile uint32_t g_tx_drop_count;
static volatile uint32_t g_drop_msgs;
static uint32_t          g_drop_reported;
static volatile uint32_t g_tx_byte_count;
static volatile uint32_t g_rx_byte_count;
static volatile uint32_t g_rx_drop_count;
static volatile uint32_t g_bus_err_count;
static volatile uint32_t g_ring_peak;
static volatile uint32_t g_block_count;

bool sc16is752_console_ready(void) { return g_state == SC16_ST_READY; }

/* =========================================================================
 * Execution context
 * ======================================================================= */
static inline uint32_t _sc16_ipsr(void)
{
	uint32_t v;
	__asm volatile("mrs %0, ipsr" : "=r"(v));
	return v & 0x1FF;
}

static inline bool _sc16_irq_masked(void)
{
	uint32_t pm, bp;
	__asm volatile("mrs %0, primask" : "=r"(pm));
	__asm volatile("mrs %0, basepri" : "=r"(bp));
	return (pm & 1) || bp != 0;
}

/* NMI, HardFault, MemManage, BusFault, UsageFault */
static inline bool _sc16_in_fault(void)
{
	uint32_t n = _sc16_ipsr();
	return n >= 2 && n <= 6;
}

static bool _sc16_can_block(void)
{
	if (g_panic || !g_tx_task || !g_space_sem)
		return false;
	if (_sc16_ipsr() != 0 || _sc16_irq_masked())
		return false;
	if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING)
		return false;
	return xTaskGetCurrentTaskHandle() != g_tx_task;
}

/* Wake the drain where an RTOS call is legal; otherwise its poll picks it up */
static void _sc16_kick(void)
{
	uint32_t ipsr;

	if (!g_tx_task || _sc16_irq_masked() ||
	    xTaskGetSchedulerState() != taskSCHEDULER_RUNNING)
		return;

	ipsr = _sc16_ipsr();
	if (ipsr == 0) {
		if (xTaskGetCurrentTaskHandle() != g_tx_task)
			xTaskNotifyGive(g_tx_task);
	} else if (ipsr >= 16 &&
		   *(volatile uint8_t *)(0xE000E3F0UL + ipsr) >=
		   configMAX_SYSCALL_INTERRUPT_PRIORITY) {
		BaseType_t woken = pdFALSE;
		vTaskNotifyGiveFromISR(g_tx_task, &woken);
		portYIELD_FROM_ISR(woken);
	}
}

/* =========================================================================
 * Bus helpers (sc16tx task or panic flush only)
 * ======================================================================= */
#ifdef CONFIG_SC16IS75X_CON_SPI
static void _bus_init(void)
{
	memset(&g_sc16_spi, 0, sizeof(g_sc16_spi));
	g_sc16_spi.pin_miso      = CONFIG_SC16IS75X_CON_PIN_MISO;
	g_sc16_spi.pin_mosi      = CONFIG_SC16IS75X_CON_PIN_MOSI;
	g_sc16_spi.pin_cs        = CONFIG_SC16IS75X_CON_PIN_CS;
	g_sc16_spi.pin_sclk      = CONFIG_SC16IS75X_CON_PIN_CLK;
	g_sc16_spi.frame_bits    = SPI_BIT8;
	g_sc16_spi.clock         = SC16IS752_SPI_CLOCK_HZ;
	g_sc16_spi.mode          = SPI_MODE0;
	g_sc16_spi.controller    = SPI_CONTROLLER_SPI0;
	g_sc16_spi.irq_save_flag = 0;
	g_sc16_spi.isr_handler   = NULL;
	nrc_spi_master_init(&g_sc16_spi);
	nrc_spi_enable(&g_sc16_spi, true);
}
#endif /* CONFIG_SC16IS75X_CON_SPI */

/* Write n bytes to THR in one transaction (THR does not auto-increment) */
static void _fifo_write_burst(const uint8_t *buf, int n)
{
	if (n <= 0)
		return;
#ifdef CONFIG_SC16IS75X_CON_SPI
	nrc_spi_write_values(&g_sc16_spi, SC16_CMD_WRITE(SC16IS750_REG_THR, SC16_CH_A),
			     (uint8_t *)buf, n);
#else
	{
		uint8_t sub = (uint8_t)((SC16IS750_REG_THR << 3) |
					(SC16IS750_CHANNEL_A << 1));
		nrc_i2c_start(g_sc16_dev.i2c);
		nrc_i2c_writebyte(g_sc16_dev.i2c,
				  (g_sc16_dev.device_address_i2c << 1) | 0x00);
		nrc_i2c_writebyte(g_sc16_dev.i2c, sub);
		for (int i = 0; i < n; i++)
			nrc_i2c_writebyte(g_sc16_dev.i2c, buf[i]);
		nrc_i2c_stop(g_sc16_dev.i2c);
		/* Same inter-transaction settling delay as sc16is750.c */
		{ volatile uint32_t _d; for (_d = 0; _d < 1000; _d++) {} }
	}
#endif
}

/* Read n bytes from RHR in one transaction (RHR does not auto-increment) */
static void _fifo_read_burst(uint8_t *buf, int n)
{
	if (n <= 0)
		return;
#ifdef CONFIG_SC16IS75X_CON_SPI
	nrc_spi_read_values(&g_sc16_spi,
			    (uint8_t)(0x80 | SC16_CMD_WRITE(SC16IS750_REG_RHR, SC16_CH_A)),
			    buf, n);
#else
	{
		uint8_t sub = (uint8_t)((SC16IS750_REG_RHR << 3) |
					(SC16IS750_CHANNEL_A << 1));
		nrc_i2c_start(g_sc16_dev.i2c);
		nrc_i2c_writebyte(g_sc16_dev.i2c,
				  (g_sc16_dev.device_address_i2c << 1) | 0x00);
		nrc_i2c_writebyte(g_sc16_dev.i2c, sub);
		/* STOP, settle, START, as sc16is750.c's register read does; without
		 * the delay the read is not addressed and RHR is not popped */
		nrc_i2c_stop(g_sc16_dev.i2c);
		{ volatile uint32_t _d; for (_d = 0; _d < 1000; _d++) {} }
		nrc_i2c_start(g_sc16_dev.i2c);
		nrc_i2c_writebyte(g_sc16_dev.i2c,
				  (g_sc16_dev.device_address_i2c << 1) | 0x01);
		for (int i = 0; i < n; i++)
			nrc_i2c_readbyte(g_sc16_dev.i2c, &buf[i], i < n - 1);
		nrc_i2c_stop(g_sc16_dev.i2c);
		{ volatile uint32_t _d; for (_d = 0; _d < 1000; _d++) {} }
	}
#endif
}

/* Free TX FIFO bytes; an out-of-range read means a bus error */
static uint32_t _sc16_tx_space(void)
{
	uint32_t v = SC16IS750_FIFOAvailableSpace(&g_sc16_dev, SC16IS750_CHANNEL_A);

	if (v > SC16_FIFO_SZ) {
		g_bus_err_count++;
		return 0;
	}
	return v;
}

/* Terminate a transaction cut short by a fault */
static void _sc16_bus_abort(void)
{
#ifndef CONFIG_SC16IS75X_CON_SPI
	nrc_i2c_stop(g_sc16_dev.i2c);
#endif
}

static void _sc16_uart0_write(const uint8_t *p, uint32_t n)
{
	while (n--)
		nrc_hsuart_putch(g_print_dev, (char)*p++);
}

/* =========================================================================
 * Chip init / probe
 * ======================================================================= */
static void _sc16_chip_init(void)
{
	SC16IS750_WriteRegister(&g_sc16_dev, SC16IS750_CHANNEL_A,
				SC16IS750_REG_LCR, SC16_LCR_DLAB | SC16_LCR_8N1);
	SC16IS750_WriteRegister(&g_sc16_dev, SC16IS750_CHANNEL_A,
				SC16IS750_REG_DLL, SC16_BAUD_DIVISOR & 0xFF);
	SC16IS750_WriteRegister(&g_sc16_dev, SC16IS750_CHANNEL_A,
				SC16IS750_REG_DLH, (SC16_BAUD_DIVISOR >> 8) & 0xFF);
	SC16IS750_WriteRegister(&g_sc16_dev, SC16IS750_CHANNEL_A,
				SC16IS750_REG_LCR, SC16_LCR_8N1);
	SC16IS750_WriteRegister(&g_sc16_dev, SC16IS750_CHANNEL_A,
				SC16IS750_REG_FCR,
				SC16_FCR_FIFO_EN | SC16_FCR_RX_RST | SC16_FCR_TX_RST);
	SC16IS750_WriteRegister(&g_sc16_dev, SC16IS750_CHANNEL_A,
				SC16IS750_REG_IER, 0x00);
	SC16IS750_WriteRegister(&g_sc16_dev, SC16IS750_CHANNEL_A,
				SC16IS750_REG_MCR, 0x00);
}

static void _sc16_begin(void)
{
	SC16IS750_begin(&g_sc16_dev,
			(uint32_t)CONFIG_SC16IS75X_CON_BAUDRATE,
			(uint32_t)CONFIG_SC16IS75X_CON_BAUDRATE,
			(long)CONFIG_SC16IS75X_CON_XTAL_HZ);
	vTaskDelay(pdMS_TO_TICKS(10));
}

/* Bus, pins, clock and UART settings, for the boot line and "show console" */
static void _sc16_cfg_str(char *buf, int sz)
{
#ifdef CONFIG_SC16IS75X_CON_SPI
	snprintf(buf, sz, "SPI0 MISO GP%d MOSI GP%d CLK GP%d CS GP%d %lu Hz mode 0, "
		 "%lu baud, xtal %lu Hz",
		 CONFIG_SC16IS75X_CON_PIN_MISO, CONFIG_SC16IS75X_CON_PIN_MOSI,
		 CONFIG_SC16IS75X_CON_PIN_CLK, CONFIG_SC16IS75X_CON_PIN_CS,
		 (unsigned long)SC16IS752_SPI_CLOCK_HZ,
		 (unsigned long)CONFIG_SC16IS75X_CON_BAUDRATE,
		 (unsigned long)CONFIG_SC16IS75X_CON_XTAL_HZ);
#else
	snprintf(buf, sz, "I2C%d SCL GP%d SDA GP%d %lu Hz addr 0x%02x, "
		 "%lu baud, xtal %lu Hz",
		 CONFIG_SC16IS75X_CON_I2C_CTRL, CONFIG_SC16IS75X_CON_PIN_SCL,
		 CONFIG_SC16IS75X_CON_PIN_SDA,
		 (unsigned long)CONFIG_SC16IS75X_CON_I2C_CLK_HZ,
		 CONFIG_SC16IS75X_CON_I2C_ADDR,
		 (unsigned long)CONFIG_SC16IS75X_CON_BAUDRATE,
		 (unsigned long)CONFIG_SC16IS75X_CON_XTAL_HZ);
#endif
}

static void _sc16_hw_init(void)
{
	bool ok;

#ifdef CONFIG_SC16IS75X_CON_SPI
	_bus_init();
	g_sc16_dev.spi = &g_sc16_spi;
	SC16IS750_init(&g_sc16_dev, SC16IS750_PROTOCOL_SPI,
		       CONFIG_SC16IS75X_CON_PIN_CS, SC16IS750_SINGLE_CHANNEL);
#else
	g_sc16_i2c.pin_sda      = CONFIG_SC16IS75X_CON_PIN_SDA;
	g_sc16_i2c.pin_scl      = CONFIG_SC16IS75X_CON_PIN_SCL;
	g_sc16_i2c.clock_source = 0;
	g_sc16_i2c.controller   = CONFIG_SC16IS75X_CON_I2C_CTRL;
	g_sc16_i2c.clock        = CONFIG_SC16IS75X_CON_I2C_CLK_HZ;
	g_sc16_i2c.width        = 0;
	g_sc16_dev.i2c = &g_sc16_i2c;
	SC16IS750_init(&g_sc16_dev, SC16IS750_PROTOCOL_I2C,
		       CONFIG_SC16IS75X_CON_I2C_ADDR, SC16IS750_SINGLE_CHANNEL);
#endif

	/* A fresh begin (new START) recovers a slave stuck after a WDT reset */
	_sc16_begin();
	ok = SC16IS750_ping(&g_sc16_dev);
	for (int r = 1; r < 3 && !ok; r++) {
		vTaskDelay(pdMS_TO_TICKS(200));
		_sc16_begin();
		ok = SC16IS750_ping(&g_sc16_dev);
	}

	if (ok) {
		_sc16_chip_init();
		g_state = SC16_ST_READY;
	} else {
		g_bus_err_count++;
		g_state = SC16_ST_FAILED;
	}
}

/* =========================================================================
 * Ring
 * ======================================================================= */
static bool _sc16_ring_put(const char *buf, uint32_t len, uint32_t reserve)
{
	unsigned long flags = system_irq_save();
	uint32_t used = g_wr - g_rd;
	uint32_t pos, first;

	if (used + len + reserve > SC16_RING_SZ) {
		system_irq_restore(flags);
		return false;
	}

	pos = g_wr & SC16_RING_MASK;
	first = SC16_RING_SZ - pos;
	if (first > len)
		first = len;
	memcpy(&g_ring[pos], buf, first);
	memcpy(&g_ring[0], buf + first, len - first);
	__asm volatile("" ::: "memory");
	g_wr += len;

	used += len;
	if (used > g_ring_peak)
		g_ring_peak = used;
	system_irq_restore(flags);
	return true;
}

static void _sc16_count_drop(uint32_t len)
{
	unsigned long flags = system_irq_save();
	g_tx_drop_count += len;
	g_drop_msgs++;
	system_irq_restore(flags);
}

static void _sc16_consume(uint32_t rd, uint32_t n)
{
	unsigned long flags = system_irq_save();
	if (!g_panic && g_rd == rd)
		g_rd = rd + n;
	system_irq_restore(flags);

	g_tx_byte_count += n;
	if (g_waiters)
		xSemaphoreGive(g_space_sem);
}

/* Polled flush of everything queued; IRQs stay masked throughout */
static void _sc16_panic_flush(void)
{
	unsigned long flags;
	uint32_t spins = 0;

	if (g_in_flush)
		return;

	flags = system_irq_save();
	g_in_flush = true;

	if (g_bus_busy) {
		_sc16_bus_abort();
		g_bus_busy = false;
	}

	while (g_rd != g_wr) {
		uint32_t rd = g_rd;
		uint32_t pos = rd & SC16_RING_MASK;
		uint32_t n = g_wr - rd;

		if (n > SC16_RING_SZ - pos)
			n = SC16_RING_SZ - pos;

		if (g_state == SC16_ST_READY && spins < SC16_PANIC_SPIN_MAX) {
			uint32_t space = _sc16_tx_space();

			if (space == 0) {
				spins++;
				continue;
			}
			spins = 0;
			if (n > space)
				n = space;
			_fifo_write_burst(&g_ring[pos], (int)n);
		} else {
			_sc16_uart0_write(&g_ring[pos], n);
		}
		g_tx_byte_count += n;
		g_rd = rd + n;
	}

	g_in_flush = false;
	system_irq_restore(flags);
}

static void _sc16_put_msg(const char *buf, uint32_t len)
{
	bool waiting = false;
	bool queued = false;

	if (!g_panic && _sc16_can_block()) {
		while (!(queued = _sc16_ring_put(buf, len, SC16_RING_RESERVE))) {
			if (g_panic)
				break;
			if (!waiting) {
				unsigned long flags = system_irq_save();
				g_waiters++;
				g_block_count++;
				system_irq_restore(flags);
				waiting = true;
			}
			_sc16_kick();
			xSemaphoreTake(g_space_sem, pdMS_TO_TICKS(SC16_SPACE_WAIT_MS));
		}
		if (waiting) {
			unsigned long flags = system_irq_save();
			g_waiters--;
			system_irq_restore(flags);
		}
		if (queued)
			return;
	}

	if (_sc16_ring_put(buf, len, 0))
		return;
	if (g_panic) {
		_sc16_panic_flush();
		if (_sc16_ring_put(buf, len, 0))
			return;
	}
	_sc16_count_drop(len);
}

/* =========================================================================
 * Public TX output
 * ======================================================================= */
void sc16is752_console_write(const char *buf, int len)
{
	if (!buf || len <= 0)
		return;

	if (!g_panic && _sc16_in_fault())
		g_panic = true;

	while (len > 0) {
		uint32_t n = (uint32_t)len > SC16_ATOMIC_MAX ?
			     SC16_ATOMIC_MAX : (uint32_t)len;
		_sc16_put_msg(buf, n);
		buf += n;
		len -= (int)n;
	}

	if (g_panic)
		_sc16_panic_flush();
	else
		_sc16_kick();
}

void sc16is752_console_output(const char *str)
{
	if (!str)
		return;
	sc16is752_console_write(str, (int)strlen(str));
}

static void _sc16_panic(void)
{
	g_panic = true;
	_sc16_panic_flush();
}

/* =========================================================================
 * Drain task (sole bus owner) and RX dispatch task
 * ======================================================================= */
/* Returns true when input arrived */
static bool _sc16_rx_poll(void)
{
	uint8_t buf[SC16_FIFO_SZ];
	uint32_t avail, i;
	bool got = false;

	g_bus_busy = true;
	avail = SC16IS750_FIFOAvailableData(&g_sc16_dev, SC16IS750_CHANNEL_A);
	g_bus_busy = false;
	if (avail > SC16_FIFO_SZ) {
		g_bus_err_count++;
		return false;
	}
	if (avail == 0)
		return false;

	g_bus_busy = true;
	_fifo_read_burst(buf, (int)avail);
	g_bus_busy = false;

	for (i = 0; i < avail; i++) {
		g_rx_byte_count++;
		if (g_rx_wr - g_rx_rd >= SC16_RXRING_SZ) {
			g_rx_drop_count++;
			continue;
		}
		g_rxring[g_rx_wr & (SC16_RXRING_SZ - 1)] = buf[i];
		__asm volatile("" ::: "memory");
		g_rx_wr++;
		got = true;
	}

	if (got && g_rx_task)
		xTaskNotifyGive(g_rx_task);
	return true;
}

static void _sc16_report_drops(void)
{
	uint32_t dropped = g_tx_drop_count;
	char msg[64];
	int len;

	if (dropped == g_drop_reported)
		return;

	len = snprintf(msg, sizeof(msg), "\r\n[console] %lu bytes dropped\r\n",
		       (unsigned long)(dropped - g_drop_reported));
	if (len > 0 && len < (int)sizeof(msg) &&
	    _sc16_ring_put(msg, (uint32_t)len, 0))
		g_drop_reported = dropped;
}

static void _sc16_tx_task(void *arg)
{
	TickType_t last_rx, last_probe, stall_since = 0, rx_seen = 0;
	bool stalled = false, rx_fast = false;

	(void)arg;
	_sc16_hw_init();
	{
		char cfg[112], msg[176];
		int len;

		_sc16_cfg_str(cfg, sizeof(cfg));
		len = snprintf(msg, sizeof(msg), "\r\n[console] SC16IS75x %s: %s\r\n", cfg,
			       g_state == SC16_ST_READY ? "ready" : "no response, output on UART0");
		if (len > 0 && len < (int)sizeof(msg))
			_sc16_ring_put(msg, (uint32_t)len, 0);
	}
	last_rx = last_probe = xTaskGetTickCount();

	for (;;) {
		TickType_t now = xTaskGetTickCount();
		TickType_t rx_period;
		uint32_t rd, avail, pos, n;

		if (g_panic) {
			vTaskDelay(pdMS_TO_TICKS(1000));
			continue;
		}

		if (rx_fast && now - rx_seen >= pdMS_TO_TICKS(SC16_RX_FAST_HOLD_MS))
			rx_fast = false;
		rx_period = pdMS_TO_TICKS(rx_fast ? SC16_RX_FAST_MS : SC16_RX_POLL_MS);

		if (g_state == SC16_ST_READY) {
			if (now - last_rx >= rx_period) {
				last_rx = now;
				if (_sc16_rx_poll()) {
					rx_fast = true;
					rx_seen = now;
				}
			}
		} else if (now - last_probe >= pdMS_TO_TICKS(SC16_REPROBE_MS)) {
			last_probe = now;
			g_bus_busy = true;
			if (SC16IS750_ping(&g_sc16_dev)) {
				_sc16_chip_init();
				stalled = false;
				g_state = SC16_ST_READY;
			}
			g_bus_busy = false;
		}

		_sc16_report_drops();

		rd = g_rd;
		avail = g_wr - rd;
		if (avail == 0) {
			ulTaskNotifyTake(pdTRUE, rx_period);
			continue;
		}

		pos = rd & SC16_RING_MASK;
		n = SC16_RING_SZ - pos;
		if (n > avail)
			n = avail;

		if (g_state == SC16_ST_READY) {
			uint32_t space;

			g_bus_busy = true;
			space = _sc16_tx_space();
			g_bus_busy = false;
			if (space == 0) {
				if (!stalled) {
					stalled = true;
					stall_since = now;
				} else if (now - stall_since >= pdMS_TO_TICKS(SC16_TX_STALL_MS)) {
					/* Chip gone or stuck: keep draining via UART0 */
					stalled = false;
					g_bus_err_count++;
					g_state = SC16_ST_FAILED;
					last_probe = now;
				}
				vTaskDelay(1);
				continue;
			}
			stalled = false;
			if (n > space)
				n = space;
			g_bus_busy = true;
			_fifo_write_burst(&g_ring[pos], (int)n);
			g_bus_busy = false;
		} else {
			if (n > SC16_FIFO_SZ)
				n = SC16_FIFO_SZ;
			_sc16_uart0_write(&g_ring[pos], n);
		}

		_sc16_consume(rd, n);
		/* Bus I/O is polled: give lower-priority tasks (WDT) a slice */
		vTaskDelay(1);
	}
}

static void _sc16_rx_task(void *arg)
{
	(void)arg;
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		while (g_rx_rd != g_rx_wr) {
			char c = (char)g_rxring[g_rx_rd & (SC16_RXRING_SZ - 1)];

			g_rx_rd++;
			if (g_cli_rxcb) {
				nrc_cli_context_set(true);
				g_cli_rxcb(c);
				nrc_cli_context_set(false);
			}
		}
	}
}

/* =========================================================================
 * Init / ops
 * ======================================================================= */
static void _sc16_late_init(void);
static int  _sc16_show(void);
static void _sc16_reset(void);

const console_ops_t sc16is752_console_ops = {
	.output    = sc16is752_console_output,
	.write     = sc16is752_console_write,
	.late_init = _sc16_late_init,
	.show      = _sc16_show,
	.reset     = _sc16_reset,
	.panic     = _sc16_panic,
	.name      = "SC16IS75x",
};

/* Strong override of the weak UART0-only hal_uart_init() */
void hal_uart_init(int vector, void (*cli_callback)(char))
{
	console_init(vector, cli_callback);
}

void console_init(int uart_vector, void (*cli_rxcb)(char))
{
	g_cli_rxcb = cli_rxcb;

	/* UART0 first: it is the fallback output if the chip is absent */
	hal_uart_init_uart0(uart_vector, cli_rxcb);

	if (!sc16is752_console_enabled())
		return;

	if (!g_space_sem)
		g_space_sem = xSemaphoreCreateBinaryStatic(&g_space_sem_buf);

	/* Output is queued from here on; the chip is set up later by sc16tx */
	nrc_console_register(&sc16is752_console_ops);
}

/* Creates the tasks only; bus/chip access starts in sc16tx after the
 * scheduler runs, once all GPIO/RF init is done. */
static void _sc16_late_init(void)
{
	if (!sc16is752_console_enabled() || g_tx_task)
		return;

	g_rx_task = xTaskCreateStatic(_sc16_rx_task, "sc16rx",
				      SC16_RX_TASK_STACK, NULL, SC16_RX_TASK_PRIO,
				      g_rx_stack, &g_rx_tcb);
	g_tx_task = xTaskCreateStatic(_sc16_tx_task, "sc16tx",
				      SC16_TX_TASK_STACK, NULL, SC16_TX_TASK_PRIO,
				      g_tx_stack, &g_tx_tcb);
}

static int _sc16_show(void)
{
	static const char *st[] = { "init", "SC16IS75x", "UART0 (SC16IS75x not responding)" };
	uint32_t used = g_wr - g_rd;
	char cfg[112];

	_sc16_cfg_str(cfg, sizeof(cfg));
	CPA("SC16IS75x console status\n");
	CPA("  output    : %s\n", st[g_state <= SC16_ST_FAILED ? g_state : 0]);
	CPA("  config    : %s\n", cfg);
	CPA("  TX bytes  : %lu\n", (unsigned long)g_tx_byte_count);
	CPA("  TX buf    : %lu / %lu bytes used, peak %lu\n", (unsigned long)used,
		(unsigned long)SC16_RING_SZ, (unsigned long)g_ring_peak);
	CPA("  TX blocked: %lu\n", (unsigned long)g_block_count);
	CPA("  TX drop   : %lu bytes / %lu msgs\n", (unsigned long)g_tx_drop_count,
		(unsigned long)g_drop_msgs);
	CPA("  RX bytes  : %lu (drop %lu)\n", (unsigned long)g_rx_byte_count,
		(unsigned long)g_rx_drop_count);
	CPA("  bus err   : %lu\n", (unsigned long)g_bus_err_count);
	return CMD_RET_SUCCESS;
}

static void _sc16_reset(void)
{
	unsigned long flags = system_irq_save();

	g_tx_drop_count = 0;
	g_drop_reported = 0;
	g_drop_msgs     = 0;
	g_ring_peak     = g_wr - g_rd;
	system_irq_restore(flags);

	g_tx_byte_count = 0;
	g_rx_byte_count = 0;
	g_rx_drop_count = 0;
	g_bus_err_count = 0;
	g_block_count   = 0;
}
