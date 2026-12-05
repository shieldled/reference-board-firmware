/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * HTTP API sessions: POST /api/login trades the admin password for a random
 * bearer token, held in RAM only (a reboot logs everyone out).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define AUTH_TOKEN_HEX_LEN 64
#define AUTH_TOKEN_TTL_S   (12 * 3600)

typedef enum {
    AUTH_OK = 0,
    AUTH_BAD_PASSWORD,
    AUTH_THROTTLED, /* too many failures: wait */
} auth_result_t;

void auth_init(void);
/* On AUTH_OK writes a NUL-terminated token into token (AUTH_TOKEN_HEX_LEN + 1). */
auth_result_t auth_login(const char *password, char *token, size_t cap);
/* The admin password check behind both, with the same throttle. */
auth_result_t auth_verify(const char *password);
/* Seconds until another attempt is accepted (0 = now). */
int auth_retry_after(void);
bool auth_check(const char *token);
void auth_logout(const char *token);
void auth_logout_all(void);
