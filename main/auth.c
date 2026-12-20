/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "auth.h"

#include <stdatomic.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "sodium.h"

#include "auth_throttle.h"
#include "config.h"

#define SLOTS 4

typedef struct {
    bool     used;
    uint8_t  token[32];
    int64_t  expires_s;
} slot_t;

static StaticSemaphore_t s_lock_buf; /* static: creating the mutex cannot fail */
static SemaphoreHandle_t s_lock;
static slot_t s_slots[SLOTS];
static auth_thr_t s_thr;
static atomic_uint s_win_until_s; /* for the status LED: the login window ends then; 0 = closed */

static int64_t now_s(void) { return esp_timer_get_time() / 1000000; }

/* app_main calls it before button_start (the button opens the login window),
 * and http_api_start again: only the first call creates the lock. */
void auth_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
}

/* Called with s_lock held, after the window may have opened or closed. */
static void show_window(void)
{
    bool is_open = auth_thr_window_open(&s_thr, now_s());
    atomic_store(&s_win_until_s, is_open ? (unsigned)(s_thr.win_from_s + AUTH_THR_WINDOW_S) : 0u);
}

/* The client's address, IPv4 mapped into IPv6. False when lwIP no longer
 * has it: the connection was reset or aborted, so no answer can reach the
 * client. Such an attempt is refused unchecked: a shared all-zero key
 * would let one host count as a second address against the budget. */
static bool peer_of(int sockfd, uint8_t addr[16])
{
    struct sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    memset(addr, 0, 16);
    if (getpeername(sockfd, (struct sockaddr *)&ss, &len) != 0) {
        return false;
    }
#if LWIP_IPV6
    if (ss.ss_family == AF_INET6) {
        memcpy(addr, &((struct sockaddr_in6 *)&ss)->sin6_addr, 16);
        return true;
    }
#endif
    if (ss.ss_family == AF_INET) {
        addr[10] = 0xff;
        addr[11] = 0xff;
        memcpy(addr + 12, &((struct sockaddr_in *)&ss)->sin_addr, 4);
        return true;
    }
    return false;
}

/* Called with s_lock held: one attempt at a time. A throttled client is
 * refused before its password is checked, even the right one; *wait_s is
 * then the wait that refused it (at least 1). */
static auth_result_t verify_locked(const uint8_t addr[16], const char *password, int *wait_s)
{
    int64_t w = auth_thr_wait(&s_thr, addr, now_s());
    if (w > 0) {
        *wait_s = (int)w;
        return AUTH_THROTTLED;
    }
    if (!config_check_password(password)) {
        auth_thr_failed(&s_thr, addr, now_s());
        show_window();
        return AUTH_BAD_PASSWORD;
    }
    auth_thr_ok(&s_thr, addr, now_s());
    show_window();
    return AUTH_OK;
}

auth_result_t auth_verify(int sockfd, const char *password)
{
    uint8_t addr[16];
    int wait_s;
    if (!peer_of(sockfd, addr)) {
        return AUTH_THROTTLED;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    auth_result_t r = verify_locked(addr, password, &wait_s);
    xSemaphoreGive(s_lock);
    return r;
}

auth_result_t auth_login(int sockfd, const char *password, char *token, size_t cap, int *retry_after_s)
{
    uint8_t addr[16];
    *retry_after_s = 1;
    if (!peer_of(sockfd, addr)) {
        return AUTH_THROTTLED;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    auth_result_t r = verify_locked(addr, password, retry_after_s);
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
        sodium_memzero(bin, sizeof(bin));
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
    sodium_memzero(bin, sizeof(bin));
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

void auth_open_login_window(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    auth_thr_open_window(&s_thr, now_s());
    show_window();
    xSemaphoreGive(s_lock);
}

bool auth_login_window_open(void)
{
    return now_s() < (int64_t)atomic_load(&s_win_until_s);
}
