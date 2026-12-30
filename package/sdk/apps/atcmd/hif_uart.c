/*
 * MIT License
 *
 * Copyright (c) 2022 Newracom, Inc.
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


#include "hif.h"
#include "hal_uart.h"
#include "nrc_config.h"

/*********************************************************************************************/

#if defined(NRC7292)
#define _HIF_UART_CHANNEL				2
#define _HIF_UART_CHANNEL_MAX			4
#elif defined(NRC7394)
#define _HIF_UART_CHANNEL				1
#define _HIF_UART_CHANNEL_MAX			2
#endif


/*
 *	FIFO depth -> TX: 16x8, RX: 16x12
 * 	FIFO level -> 0:1/8, 1:1/4, 2:1/2, 3:3/4, 4:7/8
 */
#define _HIF_UART_RX_HW_FIFO_LEVEL		4
#define _HIF_UART_TX_HW_FIFO_LEVEL		0


#define _HIF_UART_HFC_DMA_RX_SW_FIFO_LIMIT	(8 * 1024)

/*********************************************************************************************/

#define _HIF_UART_REG_BASE				g_hif_uart_reg_base[g_hif_uart.channel]

#define _hif_uart_rx_dma_enable()		RegHSUART_DMACR(_HIF_UART_REG_BASE) |= BIT0
#define _hif_uart_rx_dma_disable()		RegHSUART_DMACR(_HIF_UART_REG_BASE) &= ~BIT0

#define _hif_uart_tx_dma_enable()		RegHSUART_DMACR(_HIF_UART_REG_BASE) |= BIT1
#define _hif_uart_tx_dma_disable()		RegHSUART_DMACR(_HIF_UART_REG_BASE) &= ~BIT1

#define _hif_uart_rx_int_enable()		RegHSUART_IMSC(_HIF_UART_REG_BASE) |= (IMSC_RX|IMSC_RT)
#define _hif_uart_rx_int_disable()		RegHSUART_IMSC(_HIF_UART_REG_BASE) &= ~(IMSC_RX|IMSC_RT)

#define _hif_uart_tx_int_enable()		RegHSUART_IMSC(_HIF_UART_REG_BASE) |= IMSC_TX
#define _hif_uart_tx_int_disable()		RegHSUART_IMSC(_HIF_UART_REG_BASE) &= ~IMSC_TX

#define _hif_uart_int_get_status()		RegHSUART_MIS(_HIF_UART_REG_BASE)
#define _hif_uart_int_set_status(mask)	RegHSUART_MIS(_HIF_UART_REG_BASE) |= mask

#define _hif_uart_int_clear(mask)		RegHSUART_ICR(_HIF_UART_REG_BASE) |= mask

#define _hif_uart_rx_data()				(RegHSUART_DR(_HIF_UART_REG_BASE) & 0xff)
#define _hif_uart_rx_full()				(RegHSUART_FR(_HIF_UART_REG_BASE) & FR_RXFF)
#define _hif_uart_rx_empty()			(RegHSUART_FR(_HIF_UART_REG_BASE) & FR_RXFE)

#define _hif_uart_tx_data(data)			RegHSUART_DR(_HIF_UART_REG_BASE) = data
#define _hif_uart_tx_full()				(RegHSUART_FR(_HIF_UART_REG_BASE) & FR_TXFF)
#define _hif_uart_tx_empty()			(RegHSUART_FR(_HIF_UART_REG_BASE) & FR_TXFE)

/*********************************************************************************************/

static struct
{
	uint32_t tx;
	uint32_t rx;
	uint32_t rx_isr;
} g_cmd_uart_data =
{
	.tx = 0,
	.rx = 0,
	.rx_isr = 0
};

const uint32_t g_hif_uart_reg_base[4] =
{
	HSUART0_BASE_ADDR, HSUART1_BASE_ADDR,
#if defined(NRC7292)
	HSUART2_BASE_ADDR, HSUART3_BASE_ADDR
#endif
};

/*********************************************************************************************/

static _hif_uart_t g_hif_uart =
{
	.channel = -1,
	.baudrate = -1,
	.data_bits = UART_DB8,
	.stop_bits = UART_SB1,
	.parity = UART_PB_NONE,
	.hfc = UART_HFC_DISABLE,
	.hfc_rx_irq = false
};

static void _hif_uart_init_info (_hif_uart_t *info)
{
	info->channel = -1;
	info->baudrate = -1;
	info->data_bits = UART_DB8;
	info->stop_bits = UART_SB1;
	info->parity = UART_PB_NONE;
	info->hfc = UART_HFC_DISABLE;
	info->hfc_rx_irq = false;
}

static void _hif_uart_set_info (_hif_uart_t *info)
{
	if (info)
		memcpy(&g_hif_uart, info, sizeof(_hif_uart_t));
}

void _hif_uart_get_info (_hif_uart_t *info)
{
	if (info)
		memcpy(info, &g_hif_uart, sizeof(_hif_uart_t));
}

/*********************************************************************************************/

static struct
{
	SemaphoreHandle_t rx;
	SemaphoreHandle_t tx;
} g_hif_uart_lock = 
{
	.rx = NULL,
	.tx = NULL
};

static bool _hif_uart_rx_lock (void)
{
	const int timeout_msec = 1000;

	if (!g_hif_uart_lock.rx)
	{
		g_hif_uart_lock.rx = xSemaphoreCreateMutex();
		ASSERT(g_hif_uart_lock.rx);
	}

	if (!xSemaphoreTake(g_hif_uart_lock.rx, pdMS_TO_TICKS(timeout_msec)))
	{
		_hif_error("timeout, %dms", timeout_msec);
		return false;
	}

	return true;
}

static void _hif_uart_rx_unlock (void)
{
	ASSERT(g_hif_uart_lock.rx);
		
	if (!xSemaphoreGive(g_hif_uart_lock.rx))
		_hif_error("xSemaphoreGive() failed");
}

static bool _hif_uart_tx_lock (void)
{
	const int timeout_msec = 1000;

	if (!g_hif_uart_lock.tx)
	{
		g_hif_uart_lock.tx = xSemaphoreCreateMutex();
		ASSERT(g_hif_uart_lock.tx);
	}

	if (!xSemaphoreTake(g_hif_uart_lock.tx, pdMS_TO_TICKS(timeout_msec)))
	{
		_hif_error("timeout, %dms", timeout_msec);
		return false;
	}

	return true;
}

static void _hif_uart_tx_unlock (void)
{
	ASSERT(g_hif_uart_lock.tx);
		
	if (!xSemaphoreGive(g_hif_uart_lock.tx))
		_hif_error("xSemaphoreGive() failed");
}

static bool _hif_uart_lock (void)
{
	_hif_info("UART Lock");

	if (_hif_uart_rx_lock())
	{
		if (_hif_uart_tx_lock())
			return true;

		_hif_uart_rx_unlock();
	}

	return false;
}

static void _hif_uart_unlock (void)
{
	_hif_info("UART Unlock");

	_hif_uart_rx_unlock();
	_hif_uart_tx_unlock();
}

/*********************************************************************************************/

static _hif_fifo_t *g_hif_uart_rx_fifo = NULL;
static _hif_fifo_t *g_hif_uart_tx_fifo = NULL;

static void _hif_uart_fifo_reset (void)
{
	if (g_hif_uart_rx_fifo)
		_hif_fifo_reset(g_hif_uart_rx_fifo);

	if (g_hif_uart_tx_fifo)
		_hif_fifo_reset(g_hif_uart_tx_fifo);
}

static void _hif_uart_fifo_delete (void)
{
	if (g_hif_uart_rx_fifo)
	{
		_hif_fifo_delete(g_hif_uart_rx_fifo);
		g_hif_uart_rx_fifo = NULL;
	}

	if (g_hif_uart_tx_fifo)
	{
		_hif_fifo_delete(g_hif_uart_tx_fifo);
		g_hif_uart_tx_fifo = NULL;
	}
}

static int _hif_uart_fifo_create (_hif_info_t *info)
{
	_hif_buf_t *rx_fifo = &info->rx_fifo;
	_hif_buf_t *tx_fifo = &info->tx_fifo;

	if (rx_fifo->size > 0)
	{
		g_hif_uart_rx_fifo = _hif_fifo_create(rx_fifo->addr, rx_fifo->size);
		if (!g_hif_uart_rx_fifo)
		{
			_hif_error("RX: %p %d", rx_fifo->addr, rx_fifo->size);

			return -1;
		}
	}

	if (tx_fifo->size > 0)
	{
		g_hif_uart_tx_fifo = _hif_fifo_create(tx_fifo->addr, tx_fifo->size);
		if (!g_hif_uart_tx_fifo)
		{
			_hif_error("TX: %p %d", tx_fifo->addr, tx_fifo->size);

			_hif_uart_fifo_delete();
			return -1;
		}
	}

/*	_hif_debug("UART FIFO: rx=%p, tx=%p", g_hif_uart_rx_fifo, g_hif_uart_tx_fifo); */

	_hif_info("UART FIFO: rx=%u, tx=%u",
				g_hif_uart_rx_fifo ? g_hif_uart_rx_fifo->size : 0,
				g_hif_uart_tx_fifo ? g_hif_uart_tx_fifo->size : 0);

	return 0;
}

/*********************************************************************************************/

#define _uart_dma_read_info(fmt, ...)		//_hif_info("uart_dma_read: " fmt, ##__VA_ARGS__)
#define _uart_dma_write_info(fmt, ...)		//_hif_info("uart_dma_write: " fmt, ##__VA_ARGS__)

typedef struct
{
	int channel;

	uint32_t mem_addr;
	uint32_t mem_size;

	uint32_t slot_addr;
	uint32_t slot_size;

	uint32_t n_desc;
	dma_desc_t desc[0];
} _hif_uart_dma_t;

static _hif_uart_dma_t *g_hif_uart_rx_dma = NULL;

static inline uint32_t _hif_uart_rx_dma_done_size (_hif_uart_dma_t *uart_dma)
{
	uint32_t start_addr = uart_dma->slot_addr;
	uint32_t end_addr = _hif_dma_dest_addr(uart_dma->channel);
	uint32_t size;

	if (end_addr >= start_addr)
		size = end_addr - start_addr;
	else
	{
		uint32_t mem_start_addr = uart_dma->mem_addr;
		uint32_t mem_end_addr = uart_dma->mem_addr + uart_dma->mem_size;

		size = mem_end_addr - start_addr;
		size += end_addr - mem_start_addr;
	}

	return size;
}

static int _hif_uart_rx_dma_update_fifo (void)
{
	uint32_t free_size = _hif_fifo_free_size(g_hif_uart_rx_fifo);
	uint32_t done_size = _hif_uart_rx_dma_done_size(g_hif_uart_rx_dma);

	ASSERT(done_size <= free_size);

	if (g_hif_uart.hfc & UART_HFC_ENABLE && !g_hif_uart.hfc_rx_irq)
	{
		if ((free_size - done_size) < _HIF_UART_HFC_DMA_RX_SW_FIFO_LIMIT)
			nrc_hsuart_set_rts(g_hif_uart.channel, false);
		else
			nrc_hsuart_set_rts(g_hif_uart.channel, true);
	}

	if (done_size > 0)
	{
		_hif_uart_dma_t *uart_dma = g_hif_uart_rx_dma;
		uint32_t next_slot_addr;

		next_slot_addr = uart_dma->slot_addr + done_size;

		if ((next_slot_addr - uart_dma->mem_addr) >= uart_dma->mem_size)
			next_slot_addr -= uart_dma->mem_size;

		_uart_dma_read_info("0x%08X -> 0x%08X, free=%u done=%u\n",
				uart_dma->slot_addr, next_slot_addr, free_size, done_size);

		_hif_fifo_write(g_hif_uart_rx_fifo, NULL, done_size);

		uart_dma->slot_addr = next_slot_addr;
	}
		
	return done_size;
}

static void _hif_uart_rx_dma_inttc_isr (int channel)
{
	uint32_t free_size = _hif_fifo_free_size(g_hif_uart_rx_fifo);
	uint32_t done_size = _hif_uart_rx_dma_done_size(g_hif_uart_rx_dma);

	ASSERT(done_size <= free_size);

	if (g_hif_uart.hfc & UART_HFC_ENABLE && !g_hif_uart.hfc_rx_irq)
	{
		if ((free_size - done_size) < _HIF_UART_HFC_DMA_RX_SW_FIFO_LIMIT)
			nrc_hsuart_set_rts(g_hif_uart.channel, false);
	}

	g_cmd_uart_data.rx_isr += done_size;

	_hif_rx_resume_isr();
}

static void _hif_uart_rx_dma_interr_isr (int channel)
{
	_hif_info("_hif_uart_rx_dma_interr");
}

static int _hif_uart_rx_dma_register (int uart_channel, uint32_t mem_addr, uint32_t mem_size)
{
	const uint32_t slot_size = CONFIG_HIF_UART_SLOT_SIZE;
	const int hsuart_peri_id[] =
	{
		HIF_DMA_PERI_HSUART0_RX,
		HIF_DMA_PERI_HSUART1_RX,
#if defined(NRC7292)
		HIF_DMA_PERI_HSUART2_RX,
		HIF_DMA_PERI_HSUART3_RX,
#endif
	};
	_hif_uart_dma_t *uart_dma;
	dma_peri_t peri;
	dma_desc_t *desc;
	int n_desc;
	int channel;
	int err;
	int i;

	_hif_info("UART_RX_DMA: mem_addr=%p mem_size=%u slot_size=%u",
							mem_addr, mem_size, slot_size);

	n_desc = mem_size / slot_size;

	uart_dma = _hif_malloc(sizeof(_hif_uart_dma_t) + (sizeof(dma_desc_t) * n_desc));
   	if (!uart_dma)
	{
		_hif_error("malloc()");
		goto uart_rx_dma_register_fail;
	}

	memset(uart_dma, 0, sizeof(_hif_uart_dma_t));
	memset(uart_dma->desc, 0, sizeof(dma_desc_t) * n_desc);

	if (_hif_dma_peri_init(&peri, hsuart_peri_id[uart_channel],
				g_hif_uart_reg_base[uart_channel], false, false) != 0)
	{
		_hif_error("dma_peri_init()");
		goto uart_rx_dma_register_fail;
	}

	for (desc = uart_dma->desc, i = 0 ; i < n_desc ; i++)
	{
		_hif_dma_desc_init(desc + i, peri.Addr, mem_addr + (i * slot_size), slot_size);
		_hif_dma_desc_set_addr_inc(desc + i, false, true);
		_hif_dma_desc_set_width(desc + i, HIF_DMA_WIDTH_8, HIF_DMA_WIDTH_8);
		_hif_dma_desc_set_bsize(desc + i, HIF_DMA_BSIZE_1, HIF_DMA_BSIZE_128);
		_hif_dma_desc_set_inttc(desc + i, true);
		_hif_dma_desc_set_ahb_master(desc + i, HIF_DMA_AHB_M1, HIF_DMA_AHB_M2);
		_hif_dma_desc_set_protection(desc + i, false, true, true);

		if (i >= 1)
			_hif_dma_desc_link(desc + i - 1, desc + i);
	}
	_hif_dma_desc_link(desc + i -1, uart_dma->desc);

	channel = _hif_dma_get_channel(true);
	if (channel < 0)
	{
		_hif_error("dma_get_channel(), err=%d", channel);
		goto uart_rx_dma_register_fail;
	}

	err = _hif_dma_config_p2m(channel, &peri,
			_hif_uart_rx_dma_inttc_isr, _hif_uart_rx_dma_interr_isr);
	if (err)
	{
		_hif_error("dma_config_p2m(), err=%d", err);
		goto uart_rx_dma_register_fail;
	}

	err = _hif_dma_start(channel, uart_dma->desc);
	if (err)
	{
		_hif_error("dma_start(), err=%d", err);
		goto uart_rx_dma_register_fail;
	}

	uart_dma->channel = channel;
	uart_dma->mem_addr = mem_addr;
	uart_dma->mem_size = mem_size;
	uart_dma->slot_addr = mem_addr;
	uart_dma->slot_size = slot_size;
	uart_dma->n_desc = n_desc;

	g_hif_uart_rx_dma = uart_dma;

	return 0;

uart_rx_dma_register_fail:

	if (uart_dma)
		_hif_free(uart_dma);

	return -1;
}

static void _hif_uart_rx_dma_unregister (void)
{
	if (g_hif_uart_rx_dma)
	{
		_hif_dma_stop(g_hif_uart_rx_dma->channel);

		_hif_free(g_hif_uart_rx_dma);
	}
}

static int _hif_uart_dma_register (int uart_channel,
							_hif_fifo_t *rx_fifo, _hif_fifo_t *tx_fifo)
{
	_hif_dma_enable();

	if (rx_fifo)
	{
		if (g_hif_uart.hfc & UART_HFC_ENABLE && !g_hif_uart.hfc_rx_irq)
		{
			ASSERT(rx_fifo->size >= (2 * _HIF_UART_HFC_DMA_RX_SW_FIFO_LIMIT));
		}
	
		if (_hif_uart_rx_dma_register(uart_channel,	
					(uint32_t)rx_fifo->buffer, rx_fifo->size) != 0)
			return -1;
	}

/*	if (tx_fifo)
	{
		if (_hif_uart_tx_dma_register(uart_channeli, 
					(uint32_t)tx_fifo->buffer, tx_fifo->size) != 0)
			return -1; 
	} */

	_hif_uart_rx_dma_enable();
/*	_hif_uart_tx_dma_enable(); */

	return 0;
}

static void _hif_uart_dma_unregister (void)
{
	_hif_uart_rx_dma_disable();
/*	_hif_uart_tx_dma_disable(); */

	_hif_uart_rx_dma_unregister();
/*	_hif_uart_tx_dma_unregister(); */

	_hif_dma_disable();
}

/*********************************************************************************************/

static bool _hif_uart_channel_valid (int channel)
{
	if (channel != _HIF_UART_CHANNEL)
	{
		_hif_error("%d", channel);
		return false;
	}

	return true;
}

static bool _hif_uart_baudrate_valid (int baudrate)
{
	switch (baudrate)
	{
		case 9600:
		case 19200:
		case 38400:
		case 57600:
		case 115200:
		case 230400:
		case 460800:
		case 500000:
		case 576000:
		case 921600:
		case 1000000:
		case 1152000:
		case 1500000:
		case 2000000:
			break;

		default:
			return false;
	}

	return true;
}

static int _hif_uart_channel_to_vector (int channel)
{
	const int vector[4] = {
		EV_HSUART0, EV_HSUART1,
#if defined(NRC7292)
		EV_HSUART2, EV_HSUART3
#endif
	};

	return vector[channel];
}

/*********************************************************************************************/

#if 0
static int _hif_uart_getc (char *data)
{
	if (g_hif_uart.channel < 0)
		return -1;

	if (g_hif_uart_rx_fifo)
	{
		if (_hif_fifo_read(g_hif_uart_rx_fifo, data, 1) != 1)
			return -1;
	}
	else
	{
		if (_hif_uart_rx_empty())
			return -1;

		*data = _hif_uart_rx_data();
	}

	return 0;
}

static int _hif_uart_putc (char data)
{
	if (g_hif_uart.channel < 0)
		return -1;

	if (g_hif_uart_tx_fifo)
	{
		if (_hif_fifo_write(g_hif_uart_tx_fifo, &data, 1) != 1)
			return -1;
	}
	else
	{
		if (_hif_uart_tx_full())
			return -1;

		_hif_uart_tx_data(data);
	}

	return 0;
}
#endif

static int _hif_uart_read (char *buf, int len)
{
	int rx_cnt = 0;

	if (g_hif_uart.channel < 0)
		return 0;

	if (g_hif_uart_rx_fifo)
	{
		if (g_hif_uart.hfc == UART_HFC_ENABLE && g_hif_uart.hfc_rx_irq)
		{
			_hif_uart_rx_int_disable();
			rx_cnt = _hif_fifo_read(g_hif_uart_rx_fifo, buf, len);
			_hif_uart_rx_int_enable();
		}
		else
		{
			_hif_uart_rx_dma_update_fifo();
			rx_cnt = _hif_fifo_read(g_hif_uart_rx_fifo, buf, len);
		}
	}
	else
	{
		for (rx_cnt = 0 ; rx_cnt < len ; rx_cnt++)
		{
			if (_hif_uart_rx_empty())
				break;

			buf[rx_cnt] = _hif_uart_rx_data();
		}
	}

	g_cmd_uart_data.rx += rx_cnt;

	return rx_cnt;
}

static int _hif_uart_write (char *buf, int len)
{
	int tx_cnt = 0;

	if (g_hif_uart.channel < 0)
		return 0;

	if (g_hif_uart_tx_fifo)
	{
		tx_cnt = _hif_fifo_write(g_hif_uart_tx_fifo, buf, len);

		if (tx_cnt > 0)
			_hif_uart_tx_int_enable();
	}
	else
	{
		for (tx_cnt = 0 ; tx_cnt < len ; tx_cnt++)
		{
			if (_hif_uart_tx_full())
			{
/*				_hif_debug("uart_tx_full, cnt=%d", tx_cnt); */
				break;
			}

			_hif_uart_tx_data(buf[tx_cnt]);
		}
	}

	g_cmd_uart_data.tx += tx_cnt;

	return tx_cnt;
}

/*********************************************************************************************/

static void _hif_uart_rx_isr (void)
{
	int fifo_size = _hif_fifo_free_size(g_hif_uart_rx_fifo);
	int i;

	for (i = 0 ; i < fifo_size ; i++)
	{
		if (_hif_uart_rx_empty())
			break;

		_hif_fifo_putc(g_hif_uart_rx_fifo, _hif_uart_rx_data());
	}

	g_cmd_uart_data.rx_isr += i;

	_hif_rx_resume_isr();
}

#if 0
static void _hif_uart_tx_isr (void)
{
	static char buf[16 + 1];
	static unsigned int size = 0;
	static unsigned int cnt = 0;
	int i;

	if (g_hif_uart_tx_fifo)
	{
		if (cnt >= size)
		{
			cnt = 0;
			size = _hif_fifo_read(g_hif_uart_tx_fifo, buf, sizeof(buf));
			if (size == 0)
			{
				_hif_uart_tx_int_disable();
				return;
			}
		}

		for (i = 0 ; i < (size - cnt) ; i++)
		{
			if (_hif_uart_tx_full())
				break;

			_hif_uart_tx_data(buf[cnt + i]);
		}

		cnt += i;

		_hif_uart_tx_int_enable();
	}
}
#endif

static void _hif_uart_isr (int vector)
{
	if (g_hif_uart.channel > 0)
	{
		static volatile uint32_t status;

		status = _hif_uart_int_get_status();

/*		_hif_debug("uart_int: 0x%08X", status); */

		_hif_uart_int_clear(status & (ICR_RT|ICR_RX|ICR_TX));

		if (status & (MIS_RX|MIS_RT))
			_hif_uart_rx_isr();

/*		if (status & MIS_TX)
			_hif_uart_tx_isr(); */
	}
}

/*********************************************************************************************/

#define _hif_uart_pin_info(fmt, ...)	/* _hif_info("[%s] " fmt, __func__, ##__VA_ARGS__) */

typedef struct
{
	int8_t txd;
	int8_t rxd;
	int8_t rts;
	int8_t cts;
} _hif_uart_pin_t;

#if defined(NRC7292)
static const _hif_uart_pin_t g_hif_uart_pin[_HIF_UART_CHANNEL_MAX] =
{
	[0] = {  4,  5, -1, -1 },
	[1] = { -1, -1, -1, -1 },
	[2] = {  0,  1,  2,  3 },
	[3] = {  6,  7, -1, -1 },
};
#elif defined(NRC7394)
static const _hif_uart_pin_t g_hif_uart_pin[_HIF_UART_CHANNEL_MAX] =
{
	[0] = {  8,  9, -1, -1 },
	[1] = { 12, 13, 20, 14 },
};
#endif

static int _hif_uart_pin_enable(int channel, enum uart_hardware_flow_control hfc)
{
	const _hif_uart_pin_t *uart_pin = &g_hif_uart_pin[channel];
	int8_t txd = uart_pin->txd;
	int8_t rxd = uart_pin->rxd;
	int8_t rts = uart_pin->rts;
	int8_t cts = uart_pin->cts;
	gpio_io_t alt = { .word = 0 };
	uio_sel_t uio = { .word = 0 };

	/* Validate TX/RX pins */
	if (!(txd >= 0 && txd < GPIO_MAX) || !(rxd >= 0 && rxd < GPIO_MAX))
	{
		_hif_error("UART%d: invalid, TXD=%d, RXD=%d", channel, txd, rxd);
		return -1;
	}

	if (!(rts >= -1 && rts < GPIO_MAX) || !(cts >= -1 && cts < GPIO_MAX))
	{
		_hif_error("UART%d: invalid, RTS=%d, CTS=%d", channel, rts, cts);
		return -1;
	}
	else if (hfc && (rts == -1 || cts == -1))
	{
		_hif_error("UART%d: Not supported, RTS=%d, CTS=%d", channel, rts, cts); 
		return -1;
	}

#if defined(NRC7394)
	/*
	 * NOTE: Only 56 pin package is supported.
	 */
	_hif_uart_pin_info("PKG_OPT: 0x%08X", RegSCFG_PKG_OPT);

	if (!(RegSCFG_PKG_OPT & 0x1))
	{
		/*
		 * Access key is required as 0xCA78 on [31:16] to change [0] value.
		 */
		RegSCFG_PKG_OPT = (0xCA78 << 16) | 0x1;

		_hif_uart_pin_info("PKG_OPT: 0x%08X", RegSCFG_PKG_OPT);
	}
#endif

	/*
	 * On EEPROM-equipped boards these RTS/CTS GPIOs double as EEPROM pin-mux, so when
	 * hfc is off they must be left as-is instead of being forced into UART/GPIO mode.
	 */
	bool is_eeprom = (nrc_config_get_config_location() == CONFIG_IN_EEPROM);

	/*
	 * Configure GPIO_ALT0 register to enable alternate function for UART pins.
	 */
	nrc_gpio_get_alt(&alt);
	_hif_uart_pin_info("GET_ALT: 0x%08X", alt.word);
	alt.word |= (1 << txd) | (1 << rxd);
	if (rts >= 0)
	{
		if (hfc)
			alt.word |= (1 << rts);
		else if (!is_eeprom)
			alt.word &= ~(1 << rts);
	}
	if (cts >= 0)
	{
		if (hfc)
			alt.word |= (1 << cts);
		else if (!is_eeprom)
			alt.word &= ~(1 << cts);
	}
	_hif_uart_pin_info("SET_ALT: 0x%08X", alt.word);
	nrc_gpio_set_alt(&alt);

	/*
	 * Configure UIO_SEL_UARTx register to select the appropriate pins for UART functionality.
	 */
	nrc_gpio_get_uio_sel(UIO_SEL_UART0 + channel, &uio);
	_hif_uart_pin_info("GET_UIO: 0x%08X", uio.word);
	uio.bit.sel7_0 = txd;
	uio.bit.sel15_8 = rxd;
	if (hfc || !is_eeprom)
	{
		uio.bit.sel23_16 = (rts == -1) ? 0xFF : rts;
		uio.bit.sel31_24 = (cts == -1) ? 0xFF : cts;
	}
	_hif_uart_pin_info("SET_UIO: 0x%08X", uio.word);
	nrc_gpio_set_uio_sel(UIO_SEL_UART0 + channel, &uio);

	if (!hfc && !is_eeprom)
	{
		gpio_io_t pu = { .word = 0 };
		gpio_io_t dir = { .word = 0 };

		/*
		 * Configure RTS as output and CTS as input.
		 */
		nrc_gpio_get_dir(&dir);
		_hif_uart_pin_info("GET_DIR: 0x%08X", dir.word);
		if (rts >= 0)
			dir.word |= (1 << rts);
		if (cts >= 0)
			dir.word &= ~(1 << cts);
		_hif_uart_pin_info("SET_DIR: 0x%08X", dir.word);
		nrc_gpio_config_dir(&dir);

		/* Set RTS high to tell remote device to stop sending data */
		if (rts >= 0)
			nrc_gpio_outb(rts, 1);

		/* Enable CTS pull-up */
		if (cts >= 0)
		{
			nrc_gpio_get_pullup(&pu);
			_hif_uart_pin_info("GET_PU: 0x%08X", pu.word);
			pu.word |= (1 << cts);
			_hif_uart_pin_info("SET_PU: 0x%08X", pu.word);
			nrc_gpio_config_pullup(&pu);
		}
	}

	return 0;
}


static void _hif_uart_pin_disable (int channel)
{
	int uio_sel_uart = UIO_SEL_UART0 + channel;
	int8_t *uart_pins = (int8_t *)&g_hif_uart_pin[channel];
	gpio_io_t gpio;
	uio_sel_t uio;
	int i;

	/* Retrieve current GPIO and UIO settings */
	nrc_gpio_get_alt(&gpio);
	nrc_gpio_get_uio_sel(uio_sel_uart, &uio);
	_hif_uart_pin_info("GPIO_ALT0: 0x%08X, UIO_SEL_UART%d: 0x%08X", gpio.word, channel, uio.word);

	/* Disable UART pins */
	for (i = 0 ; i < 4 ; i++)
	{
		if (uart_pins[i] == -1)
			continue;

		gpio.word &= ~(1 << uart_pins[i]);
	}
	uio.word = 0xFFFFFFFF;

	/* Apply the updated settings */
	nrc_gpio_set_alt(&gpio);
	nrc_gpio_set_uio_sel(uio_sel_uart, &uio);

	/* Retrieve the updated GPIO and UIO settings */ 
	nrc_gpio_get_alt(&gpio);
	nrc_gpio_get_uio_sel(uio_sel_uart, &uio);
	_hif_uart_pin_info("GPIO_ALT0: 0x%08X, UIO_SEL_UART%d: 0x%08X", gpio.word, channel, uio.word);
	
	nrc_gpio_get_dir(&gpio);
	_hif_uart_pin_info("GPIO_DIR: 0x%08X", gpio.word);
	nrc_gpio_in(&gpio);
	_hif_uart_pin_info("GPIO_DATA: 0x%08X", gpio.word);

}

static int _hif_uart_enable (_hif_uart_t *uart)
{
	bool tx_irq = false;
	bool rx_irq = true;

	if (!uart)
		return -1;

	switch (uart->hfc)
	{
		case UART_HFC_DISABLE:
		case UART_HFC_CTS_ENABLE:
		case UART_HFC_RTS_ENABLE:
			break;

		case UART_HFC_ENABLE:
			if (!uart->hfc_rx_irq)
				uart->hfc = UART_HFC_CTS_ENABLE;
			break;

		default:
			_hif_error("invalid hfc (%d)", uart->hfc);
			return -1;
	}

	_hif_info("UART Enable: channel=%d badurate=%d data=%d stop=%d parity=%s fifo=%d,%d hfc=%s",
			uart->channel, uart->baudrate, uart->data_bits + 5, uart->stop_bits + 1,
			uart->parity == UART_PB_ODD ? "odd" : (uart->parity == UART_PB_EVEN ? "even" : "none"),
			_HIF_UART_RX_HW_FIFO_LEVEL, _HIF_UART_TX_HW_FIFO_LEVEL,	str_hif_uart_hfc(uart->hfc));

#if 0
	nrc_hsuart_init(uart->channel, uart->data_bits, uart->baudrate, uart->stop_bits, uart->parity,
						uart->hfc, UART_FIFO_ENABLE);
#else
	nrc_hsuart_common_init(uart->channel, uart->data_bits, uart->baudrate, uart->stop_bits, uart->parity,
						uart->hfc, UART_FIFO_ENABLE, -1, -1, -1, -1);
#endif

	nrc_hsuart_fifo_level(uart->channel, _HIF_UART_TX_HW_FIFO_LEVEL, _HIF_UART_RX_HW_FIFO_LEVEL);

	if (uart->hfc == UART_HFC_DISABLE || !uart->hfc_rx_irq)
	{
		tx_irq = false;
		rx_irq = false;
	}

	_hif_info("UART Enable: rx_irq=%s tx_irq=%s", rx_irq ? "on" : "off", tx_irq ? "on" : "off");

	nrc_hsuart_int_clr(uart->channel, true, true, true); /* tx_empty, rx_done, rx_timeout */
	nrc_hsuart_interrupt(uart->channel, tx_irq, rx_irq); /* tx_empty, rx_done & rx_timeout */

	if (tx_irq || rx_irq)
	{
		system_register_isr(_hif_uart_channel_to_vector(uart->channel), _hif_uart_isr);
		system_irq_unmask(_hif_uart_channel_to_vector(uart->channel));
	}

	if(_hif_uart_pin_enable(uart->channel, uart->hfc) < 0){
		_hif_info("Failed to configure UART pins");
		return -1;
	}

	_hif_uart_set_info(uart);

	return 0;
}

static void _hif_uart_disable (void)
{
	if (_hif_uart_channel_valid(g_hif_uart.channel))
	{
		int channel = g_hif_uart.channel;

		_hif_info("UART Disable: channel=%d", channel);

		nrc_hsuart_interrupt(channel, false, false); 	/* tx_en, rx_rt_en */
		nrc_hsuart_int_clr(channel, true, true, true); 	/* tx_int, rx_int, rt_int */

		/* system_irq_mask(_hif_uart_channel_to_vector(channel)); */
		system_register_isr(_hif_uart_channel_to_vector(channel), NULL);

		_hif_uart_pin_disable(channel);

		_hif_uart_init_info(&g_hif_uart);
	}
}

/*********************************************************************************************/

static int _hif_uart_open (_hif_info_t *info)
{
	if (info)
	{
		switch (info->type)
		{
			case _HIF_TYPE_UART:
			case _HIF_TYPE_UART_HFC:
				{
					_hif_uart_t *uart = &info->uart;

					_hif_info("UART Open: channel=%d baudrate=%d hfc=%s rx_irq=%s",
							uart->channel, uart->baudrate, 
							str_hif_uart_hfc(uart->hfc), uart->hfc_rx_irq ? "on" : "off");

					if (!_hif_uart_channel_valid(uart->channel))
						goto uart_open_fail;

					if (!_hif_uart_baudrate_valid(uart->baudrate))
						goto uart_open_fail;

					if (_hif_uart_fifo_create(info) != 0 || _hif_uart_enable(uart) != 0)
						goto uart_open_fail;

					if (uart->hfc == UART_HFC_DISABLE || !uart->hfc_rx_irq)
					{
						if (_hif_uart_dma_register(uart->channel, g_hif_uart_rx_fifo, g_hif_uart_tx_fifo) != 0)
							goto uart_open_fail;
					}

					_hif_info("UART Open: success");

					return 0;
				}

			default:
				break;
		}
	}

uart_open_fail:

	_hif_info("UART Open: fail");
				
	return -1;
}

static void _hif_uart_close (void)
{
	if (_hif_uart_channel_valid(g_hif_uart.channel))
	{
		_hif_info("UART Close: channel=%d", g_hif_uart.channel);

		_hif_uart_dma_unregister();

		_hif_uart_disable();

		_hif_uart_fifo_delete();
	}
}

static int _hif_uart_change (_hif_uart_t *new)
{
	_hif_uart_t old;

	if (new)
	{
		if (!_hif_uart_channel_valid(new->channel))
			_hif_info("UART Change: invalid channel=%d", new->channel);
		else if (!_hif_uart_baudrate_valid(new->baudrate))
			_hif_info("UART Change: invalid baudrate=%d", new->baudrate);
		else
		{
			_hif_uart_get_info(&old);

			_hif_info("UART Change:");
			_hif_info(" - channel: %d->%d", old.channel, new->channel);
			_hif_info(" - baudrate: %d->%d", old.baudrate, new->baudrate);
			_hif_info(" - data bits: %d->%d", old.data_bits, new->data_bits);
			_hif_info(" - stop  bits: %d->%d", old.stop_bits, new->stop_bits);
			_hif_info(" - parity: %d->%d", old.parity, new->parity);
			_hif_info(" - hfc: %d->%d", old.hfc, new->hfc);
			_hif_info(" - rx_irq: %d->%d", old.hfc_rx_irq, new->hfc_rx_irq);

			if (old.hfc == UART_HFC_DISABLE || !old.hfc_rx_irq)
				_hif_uart_dma_unregister();

			_hif_uart_disable();
			_hif_uart_fifo_reset();

			if (_hif_uart_enable(new) == 0)
			{
				int ret = 0;

				if (new->hfc == UART_HFC_DISABLE || !new->hfc_rx_irq)
					ret = _hif_uart_dma_register(new->channel, g_hif_uart_rx_fifo, g_hif_uart_tx_fifo);

				if (ret == 0)
				{
					if (new->hfc & UART_HFC_ENABLE)
						_hif_set_type(_HIF_TYPE_UART_HFC);
					else
						_hif_set_type(_HIF_TYPE_UART);

					_hif_info("UART Change: success");
	
					return 0;
				}

				_hif_uart_disable();
			}

			_hif_uart_enable(&old);

			if (old.hfc == UART_HFC_DISABLE || !old.hfc_rx_irq)
				_hif_uart_dma_register(old.channel, g_hif_uart_rx_fifo, g_hif_uart_tx_fifo);

			_hif_info("UART Change: fail");

			return -1;
		}
	}

	return -2; /* invalid */
}

/*********************************************************************************************/

const char *str_hif_uart_hfc (enum uart_hardware_flow_control hfc)
{
	switch (hfc)
	{
		case UART_HFC_DISABLE: return "off";
		case UART_HFC_CTS_ENABLE: return "cts";
		case UART_HFC_RTS_ENABLE: return "rts";
		case UART_HFC_ENABLE: return "rts/cts";
		default: return "?";
	}
};

void hif_uart_get_info (_hif_uart_t *info)
{
	_hif_uart_get_info(info);
}

int hif_uart_open (_hif_info_t *info)
{
	int ret = -1;

	if (_hif_uart_lock())
	{
		ret = _hif_uart_open(info);

		_hif_uart_unlock();
	}

	return ret;
}

void hif_uart_close (void)
{
	if (_hif_uart_lock())
	{
		_hif_uart_close();

		_hif_uart_unlock();
	}
}

int hif_uart_change (_hif_uart_t *new)
{
	int ret = -1;

	if (_hif_uart_lock())
	{
		ret = _hif_uart_change(new);

		_hif_uart_unlock();
	}

	return ret;
}

int hif_uart_read (char *buf, int len)
{
	int ret = 0;

	if (_hif_uart_rx_lock())
	{
		ret = _hif_uart_read(buf, len);

		_hif_uart_rx_unlock();
	}

	return ret;
}

int hif_uart_write (char *buf, int len)
{
	int ret = 0;

	if (_hif_uart_tx_lock())
	{
		ret = _hif_uart_write(buf, len);

		_hif_uart_tx_unlock();
	}

	return ret;
}

/*********************************************************************************************/

#if defined(CONFIG_ATCMD_CLI)

static int cmd_atcmd_uart_fifo (cmd_tbl_t *t, int argc, char *argv[])
{
	int ret = CMD_RET_SUCCESS;
	int i;

	switch (argc)
	{
		case 0:
			if (g_hif_uart_rx_fifo)
				_hif_printf(" - RX : size=%u fill=%u free=%u\n", 
						_hif_fifo_size(g_hif_uart_rx_fifo),
						_hif_fifo_fill_size(g_hif_uart_rx_fifo), 
						_hif_fifo_free_size(g_hif_uart_rx_fifo));

			if (g_hif_uart_tx_fifo)
				_hif_printf(" - TX : size=%u fill=%u free=%u\n", 
						_hif_fifo_size(g_hif_uart_tx_fifo),
						_hif_fifo_fill_size(g_hif_uart_tx_fifo), 
						_hif_fifo_free_size(g_hif_uart_tx_fifo));
			break;

		default:
			ret = CMD_RET_USAGE;
	}

	return ret;
}

static int cmd_atcmd_uart_data (cmd_tbl_t *t, int argc, char *argv[])
{
	int ret = CMD_RET_SUCCESS;
	int i;

	switch (argc)
	{
		case 1:
			if (strcmp(argv[0], "clear") != 0)
			{
				ret = CMD_RET_USAGE;
				break;

			}

			g_cmd_uart_data.tx = 0;
			g_cmd_uart_data.rx = 0;
			g_cmd_uart_data.rx_isr = 0;

		case 0:
			_hif_printf(" tx=%u rx=%u/%u\n", g_cmd_uart_data.tx, g_cmd_uart_data.rx, g_cmd_uart_data.rx_isr);
			break;

		default:
			ret = CMD_RET_USAGE;
	}

	return ret;
}

#if !defined(CONFIG_ATCMD_CLI_MINIMUM)
static int cmd_atcmd_uart_config (cmd_tbl_t *t, int argc, char *argv[])
{
	_hif_uart_t uart;

	_hif_uart_get_info(&uart);

	switch (argc)
	{
		case 0:
			_hif_printf(" - channel: %d\n", uart.channel);
			_hif_printf(" - baudrate: %d\n", uart.baudrate);
			_hif_printf(" - data bits: %d\n", uart.data_bits);
			_hif_printf(" - stop bits: %d\n", uart.stop_bits);
			_hif_printf(" - parity: %d\n", uart.parity);
			_hif_printf(" - hfc: %d\n", uart.hfc);
			break;

		default:
			return CMD_RET_USAGE;
	}

	return CMD_RET_SUCCESS;
}
#endif /* #if !defined(CONFIG_ATCMD_CLI_MINIMUM) */

static int cmd_atcmd_uart (cmd_tbl_t *t, int argc, char *argv[])
{
	int ret = CMD_RET_USAGE;

	if (argc >= 2)
	{
		if (strcmp(argv[1], "fifo") == 0)
			ret = cmd_atcmd_uart_fifo(t, argc - 2, argv + 2);
		else if (strcmp(argv[1], "data") == 0)
			ret = cmd_atcmd_uart_data(t, argc - 2, argv + 2);
#if !defined(CONFIG_ATCMD_CLI_MINIMUM)
		else if (strcmp(argv[1], "config") == 0)		
			ret = cmd_atcmd_uart_config(t, argc - 2, argv + 2);
#endif		
		else if (strcmp(argv[1], "help") == 0)
		{
			_hif_printf("atcmd uart fifo\n");
			_hif_printf("atcmd uart data [clear]\n");
#if !defined(CONFIG_ATCMD_CLI_MINIMUM)
			_hif_printf("atcmd uart config\n");
#endif
			return CMD_RET_SUCCESS;
		}
	}

	return ret;
}

SUBCMD_MAND(atcmd,
		uart,
		cmd_atcmd_uart,
		"atcmd_uart",
		"atcmd uart help");

#endif /* #if defined(CONFIG_ATCMD_CLI) */
