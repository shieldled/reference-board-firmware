/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "auth.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "sodium.h"

#include "config.h"

#define SLOTS 4
/* After FREE_FAILURES wrong passwords, each further attempt waits a delay that
 * doubles up to MAX_DELAY_S. */
#define FREE_FAILURES 3
#define MAX_DELAY_S   300

typedef struct {
    bool     used;
    uint8_t  token[32];
    int64_t  expires_s;
} slot_t;

static StaticSemaphore_t s_lock_buf; /* static: creating the mutex cannot fail */
static SemaphoreHandle_t s_lock;
static slot_t s_slots[SLOTS];
static int s_failures;
static int64_t s_next_try_s;

static int64_t now_s(void) { return esp_timer_get_time() / 1000000; }

void auth_init(void)
{
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
}

int auth_retry_after(void)
{
    int64_t d = s_next_try_s - now_s();
    return d > 0 ? (int)d : 0;
}

/* Called with s_lock held: one attempt at a time. */
static auth_result_t verify_locked(const char *password)
{
    if (auth_retry_after() > 0) {
        return AUTH_THROTTLED;
    }
    if (!config_check_password(password)) {
        s_failures++;
        if (s_failures >= FREE_FAILURES) {
            int shift = s_failures - FREE_FAILURES;
            int delay = shift > 8 ? MAX_DELAY_S : (1 << shift);
            s_next_try_s = now_s() + (delay > MAX_DELAY_S ? MAX_DELAY_S : delay);
        }
        return AUTH_BAD_PASSWORD;
    }
    s_failures = 0;
    s_next_try_s = 0;
    return AUTH_OK;
}

auth_result_t auth_verify(const char *password)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    auth_result_t r = verify_locked(password);
    xSemaphoreGive(s_lock);
    return r;
}

auth_result_t auth_login(const char *password, char *token, size_t cap)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    auth_result_t r = verify_locked(password);
    if (r != AUTH_OK) {
        xSemaphoreGive(s_lock);
        return r;
    }
    int64_t now = now_s();
    int pick = 0;
    for (int i = 0; i < SLOTS; i++) {
        if (!s_slots[i].used || s_slots[i].expires_s <= now) {
            pick = i;
            break;
        }
        if (s_slots[i].expires_s < s_slots[pick].expires_s) {
            pick = i; /* evict the oldest */
        }
    }
    s_slots[pick].used = true;
    randombytes_buf(s_slots[pick].token, sizeof(s_slots[pick].token));
    s_slots[pick].expires_s = now + AUTH_TOKEN_TTL_S;
    sodium_bin2hex(token, cap, s_slots[pick].token, sizeof(s_slots[pick].token));
    xSemaphoreGive(s_lock);
    return AUTH_OK;
}

static int find(const char *token)
{
    uint8_t bin[32];
    size_t len = 0;
    if (token == NULL || strlen(token) != AUTH_TOKEN_HEX_LEN ||
        sodium_hex2bin(bin, sizeof(bin), token, AUTH_TOKEN_HEX_LEN, NULL, &len, NULL) != 0 ||
        len != sizeof(bin)) {
        return -1;
    }
    int64_t now = now_s();
    int found = -1;
    for (int i = 0; i < SLOTS; i++) {
        if (s_slots[i].used && s_slots[i].expires_s > now &&
            sodium_memcmp(s_slots[i].token, bin, sizeof(bin)) == 0) {
            found = i;
        }
    }
    return found;
}

bool auth_check(const char *token)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = find(token) >= 0;
    xSemaphoreGive(s_lock);
    return ok;
}

void auth_logout(const char *token)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = find(token);
    if (i >= 0) {
        sodium_memzero(&s_slots[i], sizeof(s_slots[i]));
    }
    xSemaphoreGive(s_lock);
}

void auth_logout_all(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    sodium_memzero(s_slots, sizeof(s_slots));
    xSemaphoreGive(s_lock);
}
