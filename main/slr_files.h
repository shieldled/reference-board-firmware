/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Which .slr files on the SD card are open inside the firmware. FatFs here has
 * no open-file locking (CONFIG_FATFS_FS_LOCK=0), so the HTTP file API checks
 * this before it deletes or replaces a file. */
#pragma once

#include <stdbool.h>

/* .slr names: sd_name()'s rule plus a ".slr" suffix (lower case), 5-64 chars. */
bool slr_name_valid(const char *name);

void slr_files_init(void);   /* creates the mutex; call once at boot */
void slr_files_lock(void);   /* no-ops before init */
void slr_files_unlock(void);
bool slr_files_lock_held(void); /* does the calling task hold the lock? false before init */

typedef enum { SLR_USER_REC = 0, SLR_USER_PLAY, SLR_USER_COUNT } slr_user_t;

/* With the lock held. path is "/sdcard/<name>"; NULL clears. */
void slr_files_set_busy(slr_user_t user, const char *path);
/* Is this file open by anyone? Compared the way FAT does: case-insensitively,
 * ignoring trailing dots and spaces. With the lock held. */
bool slr_files_busy(const char *path);
/* Does this user have a file open? With the lock held. */
bool slr_files_user_busy(slr_user_t user);
