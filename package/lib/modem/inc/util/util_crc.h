#ifndef UTIL_CRC_H
#define UTIL_CRC_H

#include "system.h"

uint32_t util_crc_compute_crc32(uint8_t *data, uint32_t length);
uint8_t util_crc_compute_crc7(const uint8_t *data, int len);
uint32_t reverse_32(uint32_t data);

/* Incremental CRC32: feed chunks via _update() (start with crc=0xFFFFFFFF),
 * then _final() on the result - same output as util_crc_compute_crc32() on
 * one contiguous buffer, but works when the data isn't contiguous (e.g. a
 * length header plus a separate data buffer) without copying both into one
 * buffer first. */
uint32_t util_crc_crc32_update(uint32_t crc, const uint8_t *data, uint32_t length);
uint32_t util_crc_crc32_final(uint32_t crc);

#endif /* UTIL_CRC_H */
