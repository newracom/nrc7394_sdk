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

#ifndef __NRC_API_UART_H__
#define __NRC_API_UART_H__

#ifdef __cplusplus
extern "C" {
#endif

#include "nrc_types.h"

typedef enum  {
	NRC_UART_INT_TIMEOUT,
	NRC_UART_INT_RX_DONE,
	NRC_UART_INT_TX_EMPTY,
	NRC_UART_INT_MAX
} NRC_UART_INT_TYPE;

/* (Note) The following UART channels are not available for user use in EVK */
/* UART3 is dedicated for console in NRC7292 EVK  */
/* UART0 is dedicated for console in NRC7394 EVK  */
typedef enum  {
	NRC_UART_CH0 = 0,	/**< Channel 0	*/
	NRC_UART_CH1 = 1,	/**< Channel 1	*/
#ifdef NRC7292
	NRC_UART_CH2 = 2,	/**< Channel 2	*/
	NRC_UART_CH3 = 3,	/**< Channel 3	*/
#endif
} NRC_UART_CHANNEL;

/** @brief data bit	*/
typedef enum  {
	NRC_UART_DB5 = 0,	/**< Data bit 5	*/
	NRC_UART_DB6 = 1,	/**< Data bit 6	*/
	NRC_UART_DB7 = 2,	/**< Data bit 7	*/
	NRC_UART_DB8 = 3,	/**< Data bit 8	*/
} NRC_UART_DATA_BIT;

/** @brief stop bit	*/
typedef enum  {
	NRC_UART_SB1 = 0,	/**< Stop bit 1	*/
	NRC_UART_SB2 = 1,	/**< Stop bit 2	*/
} NRC_UART_STOP_BIT;

/** @brief parity bit	*/
typedef enum {
	NRC_UART_PB_NONE = 0,	/**< Parity bit none	*/
	NRC_UART_PB_ODD  = 1,	/**< Odd Parity bit	*/
	NRC_UART_PB_EVEN = 2,	/**< Even Parity bit	*/
} NRC_UART_PARITY_BIT;

/** @brief Flow control	*/
typedef enum  {
	NRC_UART_HFC_DISABLE = 0,	/**< Disable of flow control	*/
	NRC_UART_HFC_CTS_ENABLE = (1 << 0), /**< Enable of flow control	(CTS only)*/
	NRC_UART_HFC_RTS_ENABLE = (1 << 1), /**< Enable of flow control	(RTS only)*/
	NRC_UART_HFC_ENABLE = (NRC_UART_HFC_CTS_ENABLE | NRC_UART_HFC_RTS_ENABLE)	/**< Enable of flow control	*/
} NRC_UART_HW_FLOW_CTRL;

/** @brief FIFO	*/
typedef enum  {
	NRC_UART_FIFO_DISABLE,	/**< Disable FIFO	*/
	NRC_UART_FIFO_ENABLE,	/**< Enable FIFO	*/
} NRC_UART_FIFO;

/**********************************************
 * @struct NRC_UART_CONFIG
 * @brief UART configuration parameters
 ***********************************************/
typedef struct {
	int ch;                                /**< Channel number */
	int tx;                                /**< TX GPIO pin number. If -1, uses default value in EVK */
	int rx;                                /**< RX GPIO pin number. If -1, uses default value in EVK */
	int rts;                               /**< RTS GPIO pin number. If -1, uses default value in EVK (only applicable if HW flow control is enabled) */
	int cts;                               /**< CTS GPIO pin number. If -1, uses default value in EVK (only applicable if HW flow control is enabled) */
	NRC_UART_DATA_BIT db;                  /**< Data bit */
	int br;                                /**< Baud rate */
	NRC_UART_STOP_BIT stop_bit;            /**< Stop bit */
	NRC_UART_PARITY_BIT parity_bit;        /**< Parity bit */
	NRC_UART_HW_FLOW_CTRL hw_flow_ctrl;    /**< HW flow control. If enabled, CTS and RTS GPIOs are used */
	NRC_UART_FIFO fifo;                    /**< FIFO */
} NRC_UART_CONFIG;

/**********************************************
 * @fn nrc_err_t nrc_uart_set_config(NRC_UART_CONFIG *conf)
 *
 * @brief set UART configuration
 *
 * @param conf: configuration
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_set_config(NRC_UART_CONFIG *conf);


/**********************************************
 * @fn nrc_err_t nrc_uart_set_channel(int ch)
 *
 * @brief Check whether the UART channel can be used by the application
 *        (it fails for the console UART while the console is enabled).
 *        No setting is stored.
 *
 * @param ch channel number
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_set_channel(int ch);


/**********************************************
 * @fn nrc_err_t nrc_uart_get_interrupt_type(int ch, NRC_UART_INT_TYPE *type)
 *
 * @brief get interrupt status
 *
 * @param ch: channel number
 *
 * @param type: interrupt type
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_get_interrupt_type(int ch, NRC_UART_INT_TYPE *type);


/**********************************************
 * @fn nrc_err_t nrc_uart_set_interrupt(int ch, bool tx_en, bool rx_en)
 *
 * @brief set UART interrupt
 *
 * @param ch: channel number
 *
 * @param tx_en: TX enable flag
 *
 * @param rx_en: RX enable flag
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_set_interrupt(int ch, bool tx_en, bool rx_en);


/**********************************************
 * @fn nrc_err_t nrc_uart_clear_interrupt(int ch, bool tx_int, bool rx_int , bool timeout_int )
 *
 * @brief clear UART interrupt
 *
 * @param ch: channel number
 *
 * @param tx_int: TX interrupt
 *
 * @param rx_int: RX interrupt
 *
 * @param timeout_int TIMEOUT interrupt
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_clear_interrupt(int ch, bool tx_int, bool rx_int , bool timeout_int );


/**********************************************
 * @fn nrc_err_t nrc_uart_put(int ch, char data)
 *
 * @brief put a character data
 *
 * @param ch: channel number
 *
 * @param data: data put
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_put(int ch, char data);


/**********************************************
 * @fn nrc_err_t nrc_uart_get(int ch, char *data)
 *
 * @brief get a character data
 *
 * @param ch: channel number
 *
 * @param data: A pointer to get data
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_get(int ch, char *data);


/**********************************************
 * @fn nrc_err_t nrc_uart_register_interrupt_handler(int ch, intr_handler_fn cb)
 *
 * @brief register user callback for UART input
 *
 * @param ch: channel number
 *
 * @param cb: user handler for UART input
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_register_interrupt_handler(int ch, intr_handler_fn cb);


/**********************************************
 * @fn nrc_err_t nrc_uart_console_enable(bool enabled)
 *
 * @brief Turn the UART console on or off as a whole.
 *        Off: nothing is printed at any log level (SDK, modem, wpa_supplicant,
 *        printf(), console command output, fault dumps) and console input is ignored.
 *        On: console input is handled and logs follow the console log level
 *        (nrc_uart_console_set_log_level()); console command output is
 *        always printed.
 *
 * @param enabled: true to turn the console on, false to turn it off
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_console_enable(bool enabled);


/**********************************************
 * @fn bool nrc_uart_console_is_enabled(void)
 *
 * @brief Check whether the UART console is on.
 *
 * @return true if the console is on, false if it is off
 ***********************************************/
bool nrc_uart_console_is_enabled(void);


/**********************************************
 * @fn nrc_err_t nrc_uart_console_set_log_level(int level)
 *
 * @brief Set the console log level of the SDK logs (nrc_sdk_log, nrc_usr_print()),
 *        the modem trace logs and printf().
 *        A print goes out when its level is at or below this level.
 *        The default is SDK_LOG_INFO. The wpa_supplicant level is not changed;
 *        use nrc_uart_console_set_wpa_log_level() for it.
 *
 * @param level: SDK_LOG_NONE, SDK_LOG_ERROR, SDK_LOG_WARN, SDK_LOG_INFO or SDK_LOG_DEBUG
 *        SDK_LOG_NONE does not silence the console: forced prints
 *        (asserts, dumps) still go out.
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_console_set_log_level(int level);


/**********************************************
 * @fn int nrc_uart_console_get_log_level(void)
 *
 * @brief Get the console log level of the SDK and modem.
 *
 * @return The current level (SDK_LOG_NONE .. SDK_LOG_DEBUG)
 ***********************************************/
int nrc_uart_console_get_log_level(void);


/**********************************************
 * @fn nrc_err_t nrc_uart_console_set_wpa_log_level(int level)
 *
 * @brief Set the console log level of wpa_supplicant (wpa_debug_level).
 *        Same as the CLI "wpa LOG_LEVEL". The default is SDK_LOG_INFO.
 *
 * @param level: SDK_LOG_NONE, SDK_LOG_ERROR, SDK_LOG_WARN, SDK_LOG_INFO or SDK_LOG_DEBUG
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_uart_console_set_wpa_log_level(int level);


/**********************************************
 * @fn int nrc_uart_console_get_wpa_log_level(void)
 *
 * @brief Get the console log level of wpa_supplicant.
 *
 * @return The current level (SDK_LOG_NONE .. SDK_LOG_DEBUG)
 ***********************************************/
int nrc_uart_console_get_wpa_log_level(void);

#ifdef __cplusplus
}
#endif

#endif /* __NRC_API_UART_H__ */
