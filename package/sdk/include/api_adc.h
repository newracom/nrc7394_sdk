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

#ifndef __NRC_API_NADC_H__
#define __NRC_API_NADC_H__

#ifdef __cplusplus
extern "C" {
#endif

/** @brief channel number of ADC */
typedef enum  {
#ifdef NRC7292
	ADC1 = 1,	/**< ADC channel 1 */
	ADC2,		/**< ADC channel 2 */
	ADC3,		/**< ADC channel 3 */
#else
	ADC0 = 2,	/**< ADC channel 2 */
	ADC1,		/**< ADC channel 3 */
#endif
}ADC_CH;


/**********************************************
 * @fn nrc_err_t nrc_adc_set_gpio(ADC_CH ch, uint16_t pin)
 *
 * @brief Configure a GPIO pin to be used as an ADC input channel.
 *
 * @param ch   ADC channel number to assign the GPIO pin to.
 * @param pin  GPIO pin number to be mapped for ADC input.
 *
 * @return If successful, returns NRC_SUCCESS. Otherwise, returns NRC_FAIL.
 ***********************************************/
nrc_err_t nrc_adc_set_gpio(ADC_CH ch, uint16_t pin);


/**********************************************
 * @fn nrc_err_t nrc_adc_init(bool enable)
 *
 * @brief Initialize ADC controller
 *
 * @param enable: Enable or disable ADC controller after initialized
 *
 * @note NRC7394: enables (or disables) background sampling of ADC0 and ADC1, the same as
 *       nrc_adc_enable(ADC0) and nrc_adc_enable(ADC1). The setting is kept in RAM, so call
 *       it again after every boot and deep sleep wake-up.
 *       nrc_adc_init(true) also sets GPIO17 (ADC0) and GPIO18 (ADC1) as ADC inputs, as
 *       nrc_adc_set_gpio() does, except a pin reserved by the system
 *       (nrc_gpio_is_reserved(), e.g. GPIO17 with gp17_tx_on_monitoring in the sysconfig):
 *       that pin is left as it is, with an error message, and its channel reads whatever
 *       the pin drives. nrc_adc_init(false) does not change the pins.
 *       While the platform entropy source uses the ADC (DRBG seeding by wpa_supplicant or
 *       TLS), this call, nrc_adc_set_gpio(), nrc_adc_enable() and nrc_adc_disable() wait
 *       for it from a task, at most 2 s.
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_adc_init(bool enable);


/**********************************************
 * @fn nrc_err_t nrc_adc_deinit(void)
 *
 * @brief Deinitialize ADC controller
 *
 * @note NRC7394: stops background sampling of ADC0 and ADC1.
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_adc_deinit(void);


/**********************************************
 * @fn void nrc_adc_enable(ADC_CH ch)
 *
 * @brief Enable ADC controller
 *
 * @param ch   ADC channel number to assign the GPIO pin to.
 *
 * @note NRC7394: starts background sampling of the channel. nrc_adc_set_gpio() alone does
 *       not start it. The setting is kept in RAM, so enable the channel again after every
 *       boot and deep sleep wake-up.
 *
 * @return void
 ***********************************************/
void nrc_adc_enable(ADC_CH ch);


/**********************************************
 * @fn void nrc_adc_disable(ADC_CH ch)
 *
 * @brief Disable ADC controller
 *
 * @param ch   ADC channel number to assign the GPIO pin to.
 *
 * @return  void
 ***********************************************/
void nrc_adc_disable(ADC_CH ch);


/**********************************************
 * @fn uint16_t nrc_adc_get_data(ADC_CH id)
 *
 * @brief Read the data from specific channel ID
 *
 * @param id: Channel ID
 *
 * @return ADC value
 *
 * @note NRC7394: returns the calibrated value (mV) of the latest sample. The firmware
 *       background task samples the enabled channels one at a time, about 50 ms per
 *       channel.
 *       - The first call after nrc_adc_enable() (or nrc_adc_init(true)) waits for the
 *         first sample of the channel, typically 50~150 ms and at most 300 ms, so call it
 *         from a task. Later calls return the latest sample without waiting.
 *       - 0 is returned if the channel has not been sampled since it was enabled (not
 *         enabled, no sample within 300 ms, or called from an ISR). After
 *         nrc_adc_disable(), the last sample is returned.
 *       - Inputs below the calibration range read as 0.
 ***********************************************/
uint16_t nrc_adc_get_data(ADC_CH id);

#ifdef __cplusplus
}
#endif

#endif //__NRC_API_NADC_H__
