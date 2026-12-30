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

#include "nrc_sdk.h"
#include "sc16is750.h"

i2c_device_t *dev_i2c = NULL;
spi_device_t *dev_spi = NULL;
SC16IS750_t *sc16is750 = NULL;

#define SC16IS750_I2C
//#define SC16IS750_SPI

#define SC16IS750_I2C_SCL 7
#define SC16IS750_I2C_SDA 6
#define SC16IS750_I2C_CLOCK 100000
#define SC16IS750_I2C_CLOCK_SOURCE 0 /* 0:clock controller, 1:PCLK */
#define SC16IS750_BAUD_RATE 115200
#define SC16IS750_I2C_ADDRESS 0x4d

#define SC16IS750_SPI_MISO 12
#define SC16IS750_SPI_MOSI 13
#define SC16IS750_SPI_CS 14
#define SC16IS750_SPI_CLK 17
#define SC16IS750_SPI_CLOCK 400000

/* SC16IS750 (one UART) instead of SC16IS752: channel A only */
//#define SC16IS750_SINGLE

#ifdef SC16IS750_SINGLE
#define SC16IS750_CHANNELS SC16IS750_SINGLE_CHANNEL
#define SC16IS750_CH_NAME  "A"
#else
#define SC16IS750_CHANNELS SC16IS750_DUAL_CHANNEL
#define SC16IS750_CH_NAME  "A/B"
#endif

//#define SC16IS750_GPIO_TEST_ENABLE 1
#define SC16IS750_GPIO_TEST_PIN 0

#ifdef SC16IS750_GPIO_TEST_ENABLE
static void SC16IS750_GPIO_TEST(void)
{
	nrc_usr_print("SC16IS750_GPIO_TEST\n");
	int gpio = SC16IS750_GPIO_TEST_PIN;
	SC16IS750_pinMode(sc16is750, gpio, OUTPUT);
	while (1) {
		SC16IS750_digitalWrite(sc16is750, gpio, 1);
		_delay_ms(1000);
		SC16IS750_digitalWrite(sc16is750, gpio, 0);
		_delay_ms(1000);
	}
}
#else
static void SC16IS750_UART_TEST(void)
{
	nrc_usr_print("SC16IS750_UART_TEST\n");

	char buffer_A[64] = {0};
	int index_A = 0;
#ifndef SC16IS750_SINGLE
	char buffer_B[64] = {0};
	int index_B = 0;
#endif

	char c;
	int n, cnt;
	while(1) {
		/* RXLVL once per pass, then RHR per byte (read() would re-read RXLVL);
		 * at most one FIFO (64 B) so the delay below always runs */
		cnt = SC16IS750_available(sc16is750, SC16IS750_CHANNEL_A);
		if (cnt > 64)
			cnt = 64;
		for (n = 0; n < cnt; n++) {
			c = SC16IS750_ReadRegister(sc16is750, SC16IS750_CHANNEL_A, SC16IS750_REG_RHR);
			if (c < 0x20) {
				nrc_usr_print("c_A= (0x%02x)\n",c);
			} else {
				nrc_usr_print("c_A=%c(0x%02x)\n",c,c);
			}
			if (c == 0x0d) {

			} else if (c == 0x0a) {
				nrc_usr_print("[CH_A:%s]\n",buffer_A);
				index_A = 0;
				buffer_A[0] = 0;
			} else {
				if (index_A < sizeof(buffer_A)-1) {
					buffer_A[index_A++] = c;
					buffer_A[index_A] = 0;
				}
			}
		} // end CHANNEL_A

#ifndef SC16IS750_SINGLE
		cnt = SC16IS750_available(sc16is750, SC16IS750_CHANNEL_B);
		if (cnt > 64)
			cnt = 64;
		for (n = 0; n < cnt; n++) {
			c = SC16IS750_ReadRegister(sc16is750, SC16IS750_CHANNEL_B, SC16IS750_REG_RHR);
			if (c < 0x20) {
				nrc_usr_print("c_B= (0x%02x)\n",c);
			} else {
				nrc_usr_print("c_B=%c(0x%02x)\n",c,c);
			}
			if (c == 0x0d) {

			} else if (c == 0x0a) {
				nrc_usr_print("[CH_B:%s]\n",buffer_B);
				index_B = 0;
				buffer_B[0] = 0;
			} else {
				if (index_B < sizeof(buffer_B)-1) {
					buffer_B[index_B++] = c;
					buffer_B[index_B] = 0;
				}
			}
		} // end CHANNEL_B
#endif
		vTaskDelay(1);
	} // end while
}
#endif

/******************************************************************************
 * FunctionName : user_init
 * Description  : Start Code for User Application, Initialize User function
 * Parameters   : none
 * Returns      : none
 *******************************************************************************/
void user_init(void)
{
	uint8_t address = 0;
	nrc_uart_console_enable(true);

#ifdef CONFIG_SC16IS75X_CONSOLE
	nrc_usr_print("sample_sc16is750: SC16IS75x is the console in this build, test skipped\n");
	return;
#endif

	sc16is750 = pvPortMalloc(sizeof(SC16IS750_t));
	memset(sc16is750, 0x0, sizeof(SC16IS750_t));

#ifdef SC16IS750_I2C
	dev_i2c = pvPortMalloc(sizeof(i2c_device_t));
	memset(dev_i2c, 0x0, sizeof(i2c_device_t));
	dev_i2c->pin_sda = SC16IS750_I2C_SDA;
	dev_i2c->pin_scl = SC16IS750_I2C_SCL;
	dev_i2c->clock_source = SC16IS750_I2C_CLOCK_SOURCE;
	dev_i2c->controller = I2C_MASTER_0;
	dev_i2c->clock = SC16IS750_I2C_CLOCK;
	dev_i2c->width = I2C_8BIT;
	sc16is750->protocol = SC16IS750_PROTOCOL_I2C;
	address = SC16IS750_I2C_ADDRESS;
#elif defined(SC16IS750_SPI)
	dev_spi = pvPortMalloc(sizeof(spi_device_t));
	memset(dev_spi, 0x0, sizeof(spi_device_t));
	dev_spi->pin_miso = SC16IS750_SPI_MISO;
	dev_spi->pin_mosi = SC16IS750_SPI_MOSI;
	dev_spi->pin_cs =SC16IS750_SPI_CS;
	dev_spi->pin_sclk = SC16IS750_SPI_CLK;
	dev_spi->frame_bits = SPI_BIT8;
	dev_spi->clock = SC16IS750_SPI_CLOCK;
	dev_spi->mode = SPI_MODE0;
	dev_spi->controller = SPI_CONTROLLER_SPI0;
	dev_spi->irq_save_flag = 0;
	dev_spi->isr_handler = NULL;
	sc16is750->protocol = SC16IS750_PROTOCOL_SPI;
	address = SC16IS750_SPI_CS;
#endif
	sc16is750->i2c = dev_i2c;
	sc16is750->spi = dev_spi;

#ifdef SC16IS750_I2C
	nrc_usr_print("SC16IS75x I2C%d: SCL GP%d, SDA GP%d, %d Hz (clock source %d), addr 0x%02x\n",
		      I2C_MASTER_0, SC16IS750_I2C_SCL, SC16IS750_I2C_SDA, SC16IS750_I2C_CLOCK,
		      SC16IS750_I2C_CLOCK_SOURCE, SC16IS750_I2C_ADDRESS);
#elif defined(SC16IS750_SPI)
	nrc_usr_print("SC16IS75x SPI0: MISO GP%d, MOSI GP%d, CLK GP%d, CS GP%d, %d Hz, mode 0\n",
		      SC16IS750_SPI_MISO, SC16IS750_SPI_MOSI, SC16IS750_SPI_CLK,
		      SC16IS750_SPI_CS, SC16IS750_SPI_CLOCK);
#endif
	nrc_usr_print("SC16IS75x UART " SC16IS750_CH_NAME ": %d baud, 8N1, xtal %lu Hz\n",
		      SC16IS750_BAUD_RATE, (unsigned long)SC16IS750_CRYSTCAL_FREQ);

	SC16IS750_init(sc16is750 ,sc16is750->protocol, address, SC16IS750_CHANNELS);

	SC16IS750_begin(sc16is750 ,SC16IS750_BAUD_RATE, SC16IS750_BAUD_RATE, SC16IS750_CRYSTCAL_FREQ);
	if (SC16IS750_ping(sc16is750)!=1) {
		nrc_usr_print("device not found\n");
	} else {
		nrc_usr_print("device found\n");
	}

#ifdef SC16IS750_GPIO_TEST_ENABLE
	SC16IS750_GPIO_TEST();
#else
	SC16IS750_UART_TEST();
#endif
}
