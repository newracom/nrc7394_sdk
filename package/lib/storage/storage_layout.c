/*
 * Storage layout (storage_layout.h)
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 */
#include "storage_layout.h"
#include "nrc_storage.h"
#include "storage_port.h"

#define MIN_IMAGE       0x10000u

static int aligned(uint32_t v)
{
    return (v % STORAGE_SECTOR) == 0;
}

static int overlap(uint32_t a, uint32_t an, uint32_t b, uint32_t bn)
{
    return a < b + bn && b < a + an;
}

int storage_layout_calc(const storage_memmap_t *m, storage_layout_t *l)
{
    uint32_t fw_slot, fota_slot, slot, ud, t = STORAGE_TAIL, fw_top, fota_top;
    storage_layout_t r = { 0 };

    if (m->flash_size < STORAGE_FLASH_MIN)
        return -1;
    if (!aligned(m->fw) || !aligned(m->fw_end) || !aligned(m->fota) || !aligned(m->fota_end) ||
        !aligned(m->user_data) || !aligned(m->user_data_end) || !aligned(m->user_nvs))
        return -1;
    if (!m->fw || m->fw_end <= m->fw || m->fota_end <= m->fota || m->user_data_end <= m->user_data ||
        !m->user_nvs || m->fota_end > m->flash_size || m->user_data_end > m->flash_size ||
        m->fw_end > m->flash_size || m->user_nvs + STORAGE_NVS_SIZE > m->flash_size)
        return -1;

    ud = m->user_data_end - m->user_data;
    if (ud != STORAGE_USER_FS)
        return -1;

    fw_slot = m->fw_end - m->fw;
    fota_slot = m->fota_end - m->fota;
    slot = fw_slot < fota_slot ? fw_slot : fota_slot;
    if (slot < t + MIN_IMAGE)
        return -1;

    r.user_fs_a = m->user_data;
    r.user_fs_size = ud;
    r.user_nvs_a = m->user_nvs;
    r.tail = t;
    r.image_max = slot - t;
    r.fw_tail = m->fw + r.image_max;
    r.fota_tail = m->fota + r.image_max;
    fw_top = m->fw + slot;
    fota_top = m->fota + slot;
    r.state2 = fota_top - STORAGE_SECTOR;
    r.state1 = r.state2 - STORAGE_SECTOR;
    r.user_fs_b = fw_top - STORAGE_USER_FS;
    r.sys_nvs_b = r.user_fs_b - STORAGE_SYS_NVS;
    r.cred_b = r.sys_nvs_b - STORAGE_CRED;
    r.sys_nvs_a = r.state1 - STORAGE_SYS_NVS;
    r.cred_a = r.sys_nvs_a - STORAGE_CRED;
    r.rf_cal_b = r.cred_a - STORAGE_SECTOR;
    r.sys_config_b = r.rf_cal_b - STORAGE_SECTOR;
    r.user_nvs_b = r.sys_config_b - STORAGE_NVS_SIZE;

    if (overlap(r.fw_tail, t, r.fota_tail, t) || overlap(r.fw_tail, t, m->user_data, ud) ||
        overlap(r.fota_tail, t, m->user_data, ud) || overlap(r.user_nvs_a, STORAGE_NVS_SIZE, m->user_data, ud) ||
        overlap(r.user_nvs_a, STORAGE_NVS_SIZE, r.fw_tail, t) ||
        overlap(r.user_nvs_a, STORAGE_NVS_SIZE, r.fota_tail, t))
        return -1;

    *l = r;
    return 0;
}

int storage_layout_default(uint32_t flash_size, storage_memmap_t *m)
{
    m->flash_size = flash_size;
    m->fw = 0x10000u;
    if (flash_size == 0x400000u) {
        m->fw_end = 0x1F5000u;          /* FOTA */
        m->fota = 0x1F5000u;
        m->fota_end = 0x3DA000u;        /* USER_DATA */
        m->user_data = 0x3DA000u;
        m->user_data_end = 0x3F3000u;   /* CORE_DUMP */
        m->user_nvs = 0x3F7000u;
        return 0;
    }
    if (flash_size == 0x200000u) {
        m->fw_end = 0xF5000u;           /* FW_INFO */
        m->fota = 0x100000u;
        m->fota_end = 0x1E5000u;        /* DEVICE_INFO */
        m->user_data = 0x1E6000u;
        m->user_data_end = 0x1FF000u;   /* FOTA_INFO */
        m->user_nvs = 0xFA000u;
        return 0;
    }
    return -1;
}

/* The default backup set; an app's own definition replaces it (kept out of
 * flash_pair.c, where the compiler would take this value as fixed) */
__attribute__((weak)) const uint8_t nrc_storage_backup_regions =
    (1u << NRC_STORAGE_USER_FS) | (1u << NRC_STORAGE_USER_NVS);

__attribute__((weak)) void nrc_storage_prepare_tails(void)
{
}

/* No extra firmware area; an app that declares one links its own record */
__attribute__((weak)) const ext_fw_area_t nrc_ext_fw_area = { { 0 }, 0, 0, 0, 0 };

uint32_t ext_fw_area_max(void)
{
    uint32_t a = nrc_ext_fw_area.fw_size, b = nrc_ext_fw_area.fota_size;
    return a > b ? a : b;
}
