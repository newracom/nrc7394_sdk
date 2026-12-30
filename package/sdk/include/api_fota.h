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

#ifndef __NRC_FOTA_API_H__
#define __NRC_FOTA_API_H__

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	uint32_t fw_length;
	uint32_t crc;
	uint32_t ready;
} FOTA_INFO;


/**********************************************
 * @fn bool nrc_fota_is_support(void)
 *
 * @brief check flash is able to support fota
 *
 * @return True or False
 ***********************************************/
bool nrc_fota_is_support(void);

/**********************************************
 * @fn nrc_err_t nrc_fota_write(uint32_t dst, uint8_t *src, uint32_t len)
 *
 * @brief write len size from src to dst in fota memory area
 *
 * @param dst: offset from fota_memory start address
 *
 * @param src: source address
 *
 * @param len: source data length
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_fota_write(uint32_t dst, uint8_t *src, uint32_t len);

/**********************************************
 * @fn nrc_err_t nrc_fota_erase(void)
 *
 * @brief erase FOTA area
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_fota_erase(void);

/**********************************************
 * @fn nrc_err_t nrc_fota_erase_range(uint32_t dst, uint32_t len)
 *
 * @brief erase only [dst, dst+len) of the FOTA area, instead of the whole
 *        region like nrc_fota_erase(). dst/len should be sector-aligned
 *        (see SF_SECTOR_SIZE). Lets a caller erase-as-it-writes (e.g. one
 *        sector right before each write) instead of one big upfront erase,
 *        which keeps each erase call - and the interrupt-disabled window
 *        it takes - short.
 *
 * @param dst: offset from fota_memory start address
 *
 * @param len: length to erase
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_fota_erase_range(uint32_t dst, uint32_t len);

/**********************************************
 * @fn nrc_err_t nrc_fota_set_info(uint32_t len, uint32_t crc)
 *
 * @brief set fota binary information (binary length and crc)
 *
 * @param len: binary size
 *
 * @param crc: crc value for binary
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_fota_set_info(uint32_t len, uint32_t crc);

/**********************************************
 * @fn nrc_err_t nrc_fota_update_done(void)
 *
 * @brief Updated firmware and reboot
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_fota_update_done(void);

/**********************************************
 * @fn nrc_err_t nrc_fota_update_done_bootloader(FOTA_INFO* fw_info)
 *
 * @brief Updated bootloader and reboot
 *
 * @param fw_info: fota binary information (binary length and crc)
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_fota_update_done_bootloader(FOTA_INFO* fw_info);

/**********************************************
 * @fn nrc_err_t nrc_fota_cal_crc(uint8_t* data, uint32_t len, uint32_t *crc)
 *
 * @brief calculate crc32 value
 *
 * @param data: data address
 *
 * @param len: length for crc
 *
 * @param crc: calculated crc value
 *
 * @return If success, then NRC_SUCCESS. Otherwise, NRC_FAIL is returned.
 ***********************************************/
nrc_err_t nrc_fota_cal_crc(uint8_t* data, uint32_t len, uint32_t *crc);

/**********************************************
 * @fn bool nrc_fota_current_fw_crc_matches(uint32_t crc)
 *
 * @brief compare a given crc against the crc of the firmware currently
 *        flashed/running (as recorded in FW_INFO on serial flash)
 *
 * @param crc: crc value to compare against
 *
 * @return true if they match. false otherwise, including if FW_INFO looks
 *         unprogrammed/invalid (a match can't be confirmed then).
 ***********************************************/
bool nrc_fota_current_fw_crc_matches(uint32_t crc);

/**********************************************
 * @fn bool nrc_fota_get_current_fw_info(uint32_t *fw_length, uint32_t *crc)
 *
 * @brief get length/crc of the firmware currently flashed/running (as
 *        recorded in FW_INFO on serial flash)
 *
 * @param fw_length: currently running firmware's length
 *
 * @param crc: currently running firmware's crc
 *
 * @return true if success. false otherwise, including if FW_INFO looks
 *         unprogrammed/invalid.
 ***********************************************/
bool nrc_fota_get_current_fw_info(uint32_t *fw_length, uint32_t *crc);

#ifdef __cplusplus
}
#endif

#endif // __NRC_FOTA_API_H__
