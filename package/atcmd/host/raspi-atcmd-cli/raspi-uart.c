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


#include <termios.h>
#include <sys/mman.h>

#include "raspi-hif.h"

#define raspi_uart_info(fmt, ...)		/* log_info(fmt, ##__VA_ARGS__) */
#define raspi_uart_error(fmt, ...)		log_error(fmt, ##__VA_ARGS__)

/**********************************************************************************************/

static int raspi_model (void)
{
	const char *str_file = "/proc/device-tree/model";
	char model[64];
	FILE *fp;
	int ret;

	fp = fopen(str_file, "rb");
	if (!fp)
	{
		raspi_uart_error("%s, open(), %s\n", strerror(errno), str_file);
		return -errno;
	}

	memset(model, 0, sizeof(model));
	fread(model, 1, sizeof(model), fp);

	raspi_uart_info("model: %s\n", model);

	if (strstr(model, "Raspberry Pi 3"))
		ret = 3;
	else if (strstr(model, "Raspberry Pi 4"))
		ret = 4;
	else if (strstr(model, "Raspberry Pi 5"))
		ret = 5;
	else 
		ret = -1;
		
	fclose(fp);

	return ret;
}

static int raspi_gpio_base (uint32_t *addr)
{
	const char *str_file = "/proc/device-tree/soc/ranges";
	char buf[4];
	FILE *fp;

	fp = fopen(str_file, "rb");
	if (!fp)
	{
		raspi_uart_error("%s, open(), %s\n", strerror(errno), str_file);
		return -errno;
	}

	switch (raspi_model())
	{
		case 3:
			fseek(fp, 4, SEEK_SET);
			break;

		case 4:
		case 5:
			fseek(fp, 8, SEEK_SET);
			break;

		default:
			raspi_uart_error("unknown model\n");
			fclose(fp);
			return -1;
	}

	memset(buf, 0, sizeof(buf));
	fread(buf, 1, sizeof(buf), fp);

	*addr = (buf[0] << 24) | (buf[1] << 16) | (buf[2] << 8) | (buf[3] << 0);
	*addr += 0x200000; /* gpio offset */

	fclose(fp);

	raspi_uart_info("addr=%X\n", *addr);

	return 0;
}

static int raspi_gpio_mmap (unsigned gpio_base, void **gpio_map)
{
	const char *str_file = "/dev/mem";
	void *addr;
	int fd;

	fd = open(str_file, O_RDWR|O_SYNC);
	if (fd < 0)
	{
		raspi_uart_error("%s, open(), %s\n", strerror(errno), str_file);
		return -errno;
	}

	addr = mmap(NULL, 4 * 1024, PROT_READ|PROT_WRITE, MAP_SHARED, fd, gpio_base);
	if (addr == MAP_FAILED)
	{
		close(fd);

		raspi_uart_error("%s, mmap()\n", strerror(errno));
		return -errno;
	}

	*gpio_map = addr;

	close(fd);

	return 0;
}

static int raspi_gpio_unmap (void *gpio_map)
{
	if (munmap(gpio_map, 4 * 1024) < 0)
	{
		raspi_uart_error("%s, munmap()\n", strerror(errno));
		return -errno;
	}

	return 0;
}

static int raspi_uart_rts_cts_config (bool enable)
{
	const int CTS0 = 16; /* GPIO16, UART0_CTS */
	const int RTS0 = 17; /* GPIO17, UART0_RTS */
	const int GPFSEL1 = (0x04 / 4); /* GPIO Function Select 1 */
	volatile uint32_t *gpio_regs = NULL;
	volatile uint32_t gpio_base;
	int ret = 0;

	ret = raspi_gpio_base((uint32_t *)&gpio_base);
	if (ret != 0)
		goto exit; 

	ret = raspi_gpio_mmap(gpio_base, (void **)&gpio_regs);
	if (ret != 0)
		goto exit;

	raspi_uart_info("UART RTS/CTS: %s\n", enable ? "enable" : "disable");

	if (enable)
	{
		/* set CTS0 and RTS0 to alt3 function */
	   	gpio_regs[GPFSEL1] |= (7 << ((CTS0 % 10) * 3)) | (7 << ((RTS0 % 10) * 3));
	}
   	else
	{
		const int GPSET0 = 0x1C / 4; /* GPIO Pin Output Set 0 */

		/* set CTS0 to input and RTS0 to output */
		gpio_regs[GPFSEL1] &= ~(7 << ((CTS0 % 10) * 3));
		gpio_regs[GPFSEL1] &= ~(7 << ((RTS0 % 10) * 3));
		gpio_regs[GPFSEL1] |= (1 << ((RTS0 % 10) * 3));

		/* set RTS0 to high */
		gpio_regs[GPSET0] |= (1 << RTS0);

		/* set CTS0 to pull-up */
		switch (raspi_model())
		{
			case 3:
			{
				const int GPPUD = (0x94 / 4); /* GPIO Pin Pull-up/down Enable */
				const int GPPUDCLK0 = (0x98 / 4); /* GPIO Pin Pull-up/down Enable Clock 0 */

				gpio_regs[GPPUD] = 2; /* enable pull-up control */
				usleep(150);
				gpio_regs[GPPUDCLK0] = (1 << CTS0); /* assert clock on CTS0 pin */
				usleep(150);
				gpio_regs[GPPUD] = 0x00; /* disable pull-up/down */
				gpio_regs[GPPUDCLK0] = 0x00; /* remove clock */
				break;
			}

			case 4:
			case 5:
			{
				const int GPIO_PUP_PDN_CNTRL_REG1 = (0xE8 / 4); /* GPIO Pull-up/down Control Register 0 */

				gpio_regs[GPIO_PUP_PDN_CNTRL_REG1] &= ~(3 << ((CTS0 % 16) * 2)); /* clear pull-up/down control */
				gpio_regs[GPIO_PUP_PDN_CNTRL_REG1] |= (1 << ((CTS0 % 16) * 2)); /* enable pull-up control */
				break;
			}
		}
	}

exit:

	if (gpio_regs)
		raspi_gpio_unmap((void *)gpio_regs);

	return 0;
}

static int raspi_uart_rts_cts_enable (void)
{
	return raspi_uart_rts_cts_config(true);
}

static int raspi_uart_rts_cts_disable (void)
{
	return raspi_uart_rts_cts_config(false);
}

/**********************************************************************************************/

static int g_raspi_uart_comfd = -1;
static bool g_raspi_uart_rts_cts = false;

static unsigned int raspi_uart_baudrate_to_flag (uint32_t baudrate)
{
	switch (baudrate)
	{
/*		case 1200: 	return B1200;
		case 2400: 	return B2400;
		case 4800: 	return B4800; */
		case 9600: 	return B9600;
		case 19200: 	return B19200;
		case 38400: 	return B38400;
		case 57600: 	return B57600;
		case 115200: 	return B115200;
		case 230400:	return B230400;
		case 460800:	return B460800;
		case 500000:	return B500000;
		case 576000:	return B576000;
		case 921600:	return B921600;
		case 1000000:	return B1000000;
		case 1152000:	return B1152000;
		case 1500000:	return B1500000;
		case 2000000:	return B2000000;
/*		case 2500000:	return B2500000;
		case 3000000:	return B3000000;
		case 3500000:	return B3500000;
		case 4000000:	return B4000000; */
		default:		return B0;
	}
}

int raspi_uart_open (char *device, uint32_t baudrate, bool rts_cts)
{
	struct termios oldtio, newtio;
	int flag_baudrate;
	int comfd;
	int err;

	raspi_uart_info("uart_open: device=%s baudrate=%u rts/cts=%s\n",
						device, baudrate, rts_cts ? "on" : "off");

	flag_baudrate = raspi_uart_baudrate_to_flag(baudrate);
	if (flag_baudrate == B0)
	{
		raspi_uart_error("%s, baudrate=%u\n", strerror(EINVAL), baudrate);
		return -EINVAL;
	}

/*	comfd = open(device, O_RDWR | O_NOCTTY); */
	comfd = open(device, O_RDWR | O_NOCTTY | O_NONBLOCK);
/*	comfd = open(device, O_RDWR | O_NOCTTY | O_NDELAY); */
	if (comfd < 0)
	{
		raspi_uart_error("%s, open()\n", strerror(errno));
		return -errno;
	}

	if (rts_cts)
		err = raspi_uart_rts_cts_enable();
	else
		err = raspi_uart_rts_cts_disable();

	if (err)
		return err;

	tcgetattr(comfd,&oldtio); /* save current port settings */

	newtio.c_cflag = CS8 | CLOCAL | CREAD | (rts_cts ? CRTSCTS : 0);
	newtio.c_cflag |= flag_baudrate;
	newtio.c_iflag = IGNPAR;
	newtio.c_oflag = 0;
	newtio.c_lflag = 0;
	newtio.c_cc[VMIN]=1;
	newtio.c_cc[VTIME]=0;
	tcflush(comfd, TCIOFLUSH);
	tcsetattr(comfd,TCSAFLUSH,&newtio);

	g_raspi_uart_comfd = comfd;
	g_raspi_uart_rts_cts = rts_cts;

	return 0;
}

void raspi_uart_close (void)
{
	raspi_uart_info("uart_close\n");

	if (g_raspi_uart_comfd >= 0)
		close(g_raspi_uart_comfd);

	if (g_raspi_uart_rts_cts)
		raspi_uart_rts_cts_disable();

	g_raspi_uart_comfd = -1;
	g_raspi_uart_rts_cts = false;
}

int raspi_uart_read (char *buf, int len)
{
	int ret = -ENODEV;

	if (g_raspi_uart_comfd >= 0)
	{
		ret = read(g_raspi_uart_comfd, buf, len);
		if (ret < 0)
			ret = -errno;
	}

	return ret;
}

int raspi_uart_write (char *buf, int len)
{
	int ret = -ENODEV;

	if (g_raspi_uart_comfd >= 0)
	{
		ret = write(g_raspi_uart_comfd, buf, len);
		if (ret < 0)
			ret = -errno;
	}

	return ret;
}

