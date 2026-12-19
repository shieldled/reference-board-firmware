/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/wifi_pass.h, driven by tools/test_provisioning.py.
 * Each case prints "<name>: ok" or "<name>: FAIL ..."; the last line is "ok"
 * when every case passed (exit 0), else "FAILED" (exit 1). */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "wifi_pass.h"

typedef struct {
    const char *name;
    const char *fill; /* repeated to len characters; NULL: pass NULL */
    size_t len;
    char first, last; /* if not '\0', replaces the first or last character */
    bool want;
} pass_case_t;

static const pass_case_t CASES[] = {
    { "null", NULL, 0, 0, 0, false },
    { "empty_open", "x", 0, 0, 0, true },
    { "one", "x", 1, 0, 0, false },
    { "seven", "x", 7, 0, 0, false },
    { "eight", "x", 8, 0, 0, true },
    { "sixty_three", "z", 63, 0, 0, true },
    { "sixty_three_hex", "0", 63, 0, 0, true },
    { "key_lower", "0123456789abcdef", 64, 0, 0, true },
    { "key_upper", "0123456789ABCDEF", 64, 0, 0, true },
    { "key_mixed", "aB3", 64, 0, 0, true },
    { "key_not_hex", "z", 64, 0, 0, false },
    { "key_first_not_hex", "0", 64, 'g', 0, false },
    { "key_last_not_hex", "0", 64, 0, 'g', false },
    { "key_space", "0", 64, 0, ' ', false },
    { "sixty_five_hex", "0", 65, 0, 0, false },
    { "sixty_five", "z", 65, 0, 0, false },
    { "sixty_five_last_not_hex", "0", 65, 0, 'z', false },
    { "long", "x", 128, 0, 0, false },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

int main(void)
{
    char buf[256];
    int bad = 0;
    for (size_t i = 0; i < COUNT(CASES); i++) {
        const pass_case_t *c = &CASES[i];
        const char *pass = NULL;
        if (c->fill != NULL) {
            size_t fl = strlen(c->fill);
            for (size_t j = 0; j < c->len; j++) {
                buf[j] = c->fill[j % fl];
            }
            buf[c->len] = '\0';
            if (c->first != '\0') {
                buf[0] = c->first;
            }
            if (c->last != '\0') {
                buf[c->len - 1] = c->last;
            }
            pass = buf;
        }
        bool got = wifi_pass_ok(pass);
        if (got == c->want) {
            printf("%s: ok\n", c->name);
        } else {
            printf("%s: FAIL gave %s, want %s\n", c->name, got ? "accepted" : "refused",
                   c->want ? "accepted" : "refused");
            bad++;
        }
    }
    puts(bad == 0 ? "ok" : "FAILED");
    return bad == 0 ? 0 : 1;
}
