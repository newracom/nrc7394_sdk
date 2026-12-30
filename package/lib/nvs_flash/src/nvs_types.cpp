/*
 * SPDX-FileCopyrightText: 2015-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "nvs_types.hpp"
#include "nvs_page.hpp"

#define TAG "nvs"

namespace nvs {
/* zlib crc32(crc, buf, len) / Item::crc32Le(): chains across calls */
uint32_t Item::crc32Le(uint32_t crc, const uint8_t* data, size_t size)
{
    static const uint32_t table[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    crc = ~crc;
    while (size--) {
        crc ^= *data++;
        crc = (crc >> 4) ^ table[crc & 0x0f];
        crc = (crc >> 4) ^ table[crc & 0x0f];
    }
    return ~crc;
}

uint32_t Item::calculateCrc32(bool legacy) const
{
    if (legacy) {
        return Item::crc32Le(0, reinterpret_cast<const uint8_t*>(this) + offsetof(Item, data), sizeof(data));
    }
    uint32_t result = 0xffffffff;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(this);
    result = Item::crc32Le(result, p + offsetof(Item, nsIndex),
                              offsetof(Item, crc32) - offsetof(Item, nsIndex));
    result = Item::crc32Le(result, p + offsetof(Item, key), sizeof(key));
    result = Item::crc32Le(result, p + offsetof(Item, data), sizeof(data));
    return result;
}

/* strnlen() without a call: page scans run this per entry after a flash read */
static inline __attribute__((always_inline)) size_t keyLength(const char* key, size_t size)
{
    size_t n = 0;
    while (n < size && key[n] != '\0') {
        n++;
    }
    return n;
}

uint32_t Item::calculateCrc32WithoutValue() const
{
    /* bytes after the key's NUL may hold the header check: hashed as zeros */
    static const uint8_t zeros[sizeof(key)] = {0};
    uint32_t result = 0xffffffff;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(this);
    size_t n = keyLength(key, sizeof(key));
    result = Item::crc32Le(result, p + offsetof(Item, nsIndex),
                              offsetof(Item, datatype) - offsetof(Item, nsIndex));
    result = Item::crc32Le(result, p + offsetof(Item, key), n);
    result = Item::crc32Le(result, zeros, sizeof(key) - n);
    result = Item::crc32Le(result, p + offsetof(Item, chunkIndex), sizeof(chunkIndex));
    return result;
}

/*
 * Header check: CRC32 of nsIndex..chunkIndex and the key with its NUL, 16 or
 * 8 bits, where older firmware neither reads nor checks: the reserved field
 * of variable-length items, the last 2 data bytes of values up to 4 bytes and
 * of BLOB_IDX, and for 64-bit values and BLOB_IDX the last key bytes: 16 bits
 * for keys up to 12 characters, 8 bits for 13 and 14 (key[14] stays NUL),
 * none for 15. A key without NUL in those types is corrupt. All zeros or all
 * ones at a spot: no check (older writers).
 *
 * dataSpot: offset of the 2-byte spot in the data (0: none); keyWidth: bytes
 * at the end of the key (0: none). Returns false for a type without the check.
 */
inline __attribute__((always_inline))
bool Item::headerCheckSpots(size_t keyLen, size_t& dataSpot, size_t& keyWidth) const
{
    dataSpot = 0;
    keyWidth = 0;
    switch (datatype) {
    case ItemType::SZ:
    case ItemType::BLOB:
    case ItemType::BLOB_DATA:
        dataSpot = offsetof(Item, data) + 2;
        return true;
    case ItemType::U8:
    case ItemType::I8:
    case ItemType::U16:
    case ItemType::I16:
    case ItemType::U32:
    case ItemType::I32:
        dataSpot = offsetof(Item, data) + 6;
        return true;
    case ItemType::BLOB_IDX:
        dataSpot = offsetof(Item, data) + 6;
        break;
    case ItemType::U64:
    case ItemType::I64:
        break;
    default:
        return false;
    }
    if (keyLen + 4 <= sizeof(key)) {
        keyWidth = 2;
    } else if (keyLen + 2 <= sizeof(key)) {
        keyWidth = 1;
    }
    return true;
}

inline __attribute__((always_inline))
uint32_t Item::headerCrc(size_t keyLen) const
{
    const uint8_t* p = reinterpret_cast<const uint8_t*>(this);
    uint32_t c = Item::crc32Le(0, p + offsetof(Item, nsIndex), offsetof(Item, crc32) - offsetof(Item, nsIndex));
    return Item::crc32Le(c, p + offsetof(Item, key), keyLen < sizeof(key) ? keyLen + 1 : keyLen);
}

static inline uint16_t headerCheckValue(uint32_t crc, size_t width)
{
    uint16_t ones = (width == 2) ? 0xffff : 0xff;
    uint16_t v = crc & ones;
    if (v == 0) {
        v = 1;
    } else if (v == ones) {
        v = ones - 1;
    }
    return v;
}

void Item::setHeaderCheck()
{
    size_t n = keyLength(key, sizeof(key));
    size_t dataSpot, keyWidth;
    if (!headerCheckSpots(n, dataSpot, keyWidth)) {
        return;
    }
    uint32_t crc = headerCrc(n);
    if (dataSpot) {
        uint16_t v = headerCheckValue(crc, 2);
        rawData[dataSpot] = v & 0xff;
        rawData[dataSpot + 1] = v >> 8;
    }
    if (keyWidth) {
        size_t off = offsetof(Item, key) + sizeof(key) - keyWidth;
        uint16_t v = headerCheckValue(crc, keyWidth);
        rawData[off] = v & 0xff;
        if (keyWidth == 2) {
            rawData[off + 1] = v >> 8;
        }
    }
}

/* any type; the CRC once, only when a spot holds a value */
__attribute__((noinline))
bool Item::headerCheckOkAny() const
{
    size_t n = keyLength(key, sizeof(key));
    size_t dataSpot, keyWidth;
    if (!headerCheckSpots(n, dataSpot, keyWidth)) {
        return true;
    }
    bool keyHoldsCheck = datatype == ItemType::U64 || datatype == ItemType::I64 || datatype == ItemType::BLOB_IDX;
    if (keyHoldsCheck && n == sizeof(key)) {
        return false;
    }
    uint16_t ds = dataSpot ? (rawData[dataSpot] | (rawData[dataSpot + 1] << 8)) : 0;
    size_t ko = offsetof(Item, key) + sizeof(key) - keyWidth;
    uint16_t kones = (keyWidth == 2) ? 0xffff : 0xff;
    uint16_t ks = (keyWidth == 2) ? (rawData[ko] | (rawData[ko + 1] << 8)) : (keyWidth == 1) ? rawData[ko] : 0;
    bool dHas = ds != 0 && ds != 0xffff;
    bool kHas = ks != 0 && ks != kones;
    if (!dHas && !kHas) {
        return true;
    }
    uint32_t crc = headerCrc(n);
    return (!dHas || ds == headerCheckValue(crc, 2)) && (!kHas || ks == headerCheckValue(crc, keyWidth));
}

/*
 * Page scans run this per entry right after a flash read: the common types
 * (one 2-byte spot in the data) take a short path, the rest headerCheckOkAny().
 */
bool Item::headerCheckOk() const
{
    size_t spot;
    switch (datatype) {
    case ItemType::U8:
    case ItemType::I8:
    case ItemType::U16:
    case ItemType::I16:
    case ItemType::U32:
    case ItemType::I32:
        spot = offsetof(Item, data) + 6;
        break;
    case ItemType::SZ:
    case ItemType::BLOB:
    case ItemType::BLOB_DATA:
        spot = offsetof(Item, data) + 2;
        break;
    default:
        return headerCheckOkAny();
    }
    uint16_t s = rawData[spot] | (rawData[spot + 1] << 8);
    if (s == 0 || s == 0xffff) {
        return true;
    }
    return s == headerCheckValue(headerCrc(keyLength(key, sizeof(key))), 2);
}

uint32_t Item::calculateCrc32(const uint8_t* data, size_t size, bool legacy)
{
    uint32_t result = legacy ? 0 : 0xffffffff;
    result = Item::crc32Le(result, data, size);
    return result;
}

bool Item::checkHeaderConsistency(const uint8_t entryIndex, bool legacy) const
{
    // calculate and check the crc32
    if (crc32 != calculateCrc32(legacy)) {
        NVS_LOGD(TAG, "CRC32 mismatch for entry %d", entryIndex);
        return false;
    }
    if (legacy && !headerCheckOk()) {
        NVS_LOGD(TAG, "header check mismatch for entry %d", entryIndex);
        return false;
    }

    // validate the datatype and check the rest of the header fields
    switch (datatype) {
    // Entries occupying just one entry
    case ItemType::U8:
    case ItemType::I8:
    case ItemType::U16:
    case ItemType::I16:
    case ItemType::U32:
    case ItemType::I32:
    case ItemType::U64:
    case ItemType::I64: {
        if (span != 1) {
            NVS_LOGD(TAG, "Invalid span %u for datatype %#04x", (unsigned int)span, (unsigned int)datatype);
            return false;
        }
        break;
    }

    // Special case for BLOB_IDX
    case ItemType::BLOB_IDX: {
        // span must be 1
        if (span != 1) {
            NVS_LOGD(TAG, "Invalid span %u for BLOB_IDX", (unsigned int)span);
            return false;
        }

        // chunkIndex must be CHUNK_ANY
        if (chunkIndex != CHUNK_ANY) {
            NVS_LOGD(TAG, "Invalid chunk index %u for BLOB_IDX", (unsigned int)chunkIndex);
            return false;
        }

        // check maximum data length
        // the maximal data length is determined by:
        // maximum number of chunks. Chunks are stored in uin8_t, but are logically divided into two "VerOffset" ranges of values (0 based and 128 based)
        // maximum theoretical number of entries in the chunk (Page::ENTRY_COUNT - 1) and the number of bytes entry can store (Page::ENTRY_SIZE)
        const uint32_t maxDataSize = (uint32_t)((UINT8_MAX / 2) * (Page::ENTRY_COUNT - 1) * Page::ENTRY_SIZE);
        if (blobIndex.dataSize > maxDataSize) {
            NVS_LOGD(TAG, "Data size %u bytes exceeds maximum possible size %u bytes for BLOB_IDX", (unsigned int)blobIndex.dataSize, (unsigned int)maxDataSize);
            return false;
        }
        break;
    }

    // Entries with variable length data
    case ItemType::SZ:
    case ItemType::BLOB:
    case ItemType::BLOB_DATA: {
        uint16_t maxAvailableVDataSize;
        uint8_t maxAvailablePageSpan;
        uint8_t spanCalcFromLen;

        // for BLOB_DATA, chunkIndex must NOT be CHUNK_ANY as this value is used to search ALL chunks in findItem
        if (datatype == ItemType::BLOB_DATA) {
            // chunkIndex must not be CHUNK_ANY
            if (chunkIndex == CHUNK_ANY) {
                NVS_LOGD(TAG, "Invalid chunk index %u for BLOB_DATA", (unsigned int)chunkIndex);
                return false;
            }
        }

        // variable length and span checks

        //  based on the entryIndex determine the maximum variable length capacity in bytes to the end of the page
        maxAvailableVDataSize = ((Page::ENTRY_COUNT - entryIndex) - 1) * Page::ENTRY_SIZE;

        // check if the variable data length is not exceeding the maximum capacity available till the end of the page
        if (varLength.dataSize > maxAvailableVDataSize) {
            NVS_LOGD(TAG, "Variable data length %u bytes exceeds page boundary. Maximum calculated from the current entry position within page is %u bytes for datatype %#04x ", (unsigned int)varLength.dataSize, (unsigned int)maxAvailableVDataSize, (unsigned int)datatype);
            return false;
        }

        // based on the entryIndex determine the maximum possible span up to the end of the page
        maxAvailablePageSpan = Page::ENTRY_COUNT - entryIndex;

        // this check ensures no data is read beyond the end of the page
        if (span > maxAvailablePageSpan) {
            NVS_LOGD(TAG, "Span %u exceeds page boundary. Maximum calculated from the current entry position within page is %u for datatype %#04x ", (unsigned int)span, (unsigned int)maxAvailablePageSpan, (unsigned int)datatype);
            return false;
        }

        // here we have both span and varLength.dataSize within the page boundary. Check if these values are consistent
        spanCalcFromLen = (uint8_t)(((size_t) varLength.dataSize + Page::ENTRY_SIZE - 1) / Page::ENTRY_SIZE);
        spanCalcFromLen ++; // add overhead entry

        // this check ensures that the span is equal to the number of entries required to store the data plus the overhead entry
        if (span != spanCalcFromLen) {
            NVS_LOGD(TAG, "Span %i does not match span %u calculated from variable data length %u bytes for datatype %#04x", (unsigned int)span, (unsigned int)spanCalcFromLen, (unsigned int)varLength.dataSize, (unsigned int)datatype);
            return false;
        }
        break;
    }

    // Invalid datatype
    default: {
        NVS_LOGD(TAG, "Invalid datatype %#04x", (unsigned int)datatype);
        return false;
    }
    }
    return true;
}

} // namespace nvs
