/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * The Wi-Fi password rule, in one place for config_set_wifi (main/config.c,
 * also behind PUT /api/wifi) and the setup handler (main/portal.c, which
 * checks before it stores anything). Empty: an open network. 8-63
 * characters: a WPA passphrase. 64 characters: a WPA key, which the Wi-Fi
 * driver may refuse at boot unless all 64 are hex digits. NULL is refused.
 * CFG_WIFI_PASS_MAX (main/config.h, 64) holds the longest.
 * No ESP-IDF here: tools/wifi_pass_check.c builds it on the host.
 */
#pragma once

#include <stdbool.h>
#include <string.h>

#define WIFI_PASS_MIN     8
#define WIFI_PASS_KEY_LEN 64

static inline bool wifi_pass_ok(const char *pass)
{
    if (pass == NULL) {
        return false;
    }
    size_t len = strlen(pass);
    return len == 0 || (len >= WIFI_PASS_MIN && len < WIFI_PASS_KEY_LEN) ||
           (len == WIFI_PASS_KEY_LEN && strspn(pass, "0123456789abcdefABCDEF") == WIFI_PASS_KEY_LEN);
}
