/*
 * LittleFS on the mirrored USER_FS region: the A/B root check.
 *
 * Copyright (c) 2026 Newracom, Inc.
 * SPDX-License-Identifier: MIT
 */
#ifndef STORAGE_LFS_H
#define STORAGE_LFS_H

#include <stdbool.h>
#include "lfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Before a mount: where the root pair differs between the copies, take the
 *  valid, newer block and repair the other copy */
void storage_lfs_root_check(const struct lfs_config *cfg);

/** Once, after the root check: A may hold writes of an older firmware (B was
 *  behind it or is being built from it) */
bool storage_lfs_older_writes(void);

#ifdef __cplusplus
}
#endif

#endif /* STORAGE_LFS_H */
