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
/* sockfd is the request's socket (httpd_req_to_sockfd): wrong passwords are
 * throttled per client address (auth_throttle.h). On AUTH_OK writes a
 * NUL-terminated token into token (AUTH_TOKEN_HEX_LEN + 1). On
 * AUTH_THROTTLED, *retry_after_s is the seconds to wait (at least 1). Both
 * refuse a client whose connection is already gone (AUTH_THROTTLED). */
auth_result_t auth_login(int sockfd, const char *password, char *token, size_t cap, int *retry_after_s);
/* The admin password check behind both, with the same throttle. */
auth_result_t auth_verify(int sockfd, const char *password);
bool auth_check(const char *token);
void auth_logout(const char *token);
void auth_logout_all(void);
/* Opens the login window (auth_throttle.h): the board button's two short
 * presses. Needs auth_init. */
void auth_open_login_window(void);
/* The login window is open (for the status LED; takes no lock). */
bool auth_login_window_open(void);
