/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "slr_files.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "sd_card.h"

#define PATH_CAP (sizeof(SD_MOUNT_POINT) + 66)

static StaticSemaphore_t s_lock_buf; /* static: creating the mutex cannot fail */
static SemaphoreHandle_t s_lock;
static char s_busy[SLR_USER_COUNT][PATH_CAP];

bool slr_name_valid(const char *name)
{
    if (name == NULL) {
        return false;
    }
    size_t len = strlen(name);
    if (len < 5 || len > 64 || name[0] == '.') {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        if (!isalnum((unsigned char)c) && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    return strcmp(name + len - 4, ".slr") == 0;
}

void slr_files_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
}

void slr_files_lock(void)
{
    if (s_lock != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

void slr_files_unlock(void)
{
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
}

bool slr_files_lock_held(void)
{
    return s_lock != NULL && xSemaphoreGetMutexHolder(s_lock) == xTaskGetCurrentTaskHandle();
}

void slr_files_set_busy(slr_user_t user, const char *path)
{
    if (user >= SLR_USER_COUNT) {
        return;
    }
    if (path == NULL) {
        s_busy[user][0] = '\0';
    } else {
        strlcpy(s_busy[user], path, PATH_CAP);
    }
}

static size_t fat_len(const char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '.' || s[n - 1] == ' ')) {
        n--;
    }
    return n;
}

bool slr_files_busy(const char *path)
{
    size_t n = fat_len(path);
    for (int u = 0; u < SLR_USER_COUNT; u++) {
        if (s_busy[u][0] != '\0' && fat_len(s_busy[u]) == n && strncasecmp(s_busy[u], path, n) == 0) {
            return true;
        }
    }
    return false;
}

bool slr_files_user_busy(slr_user_t user)
{
    return user < SLR_USER_COUNT && s_busy[user][0] != '\0';
}
