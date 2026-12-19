/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/host_check.h, driven by tools/test_host_check.py.
 *   host_check_check host     Host values, station and setup mode
 *   host_check_check origin   Origin values
 *   host_check_check verdict  both headers, present or absent, by method
 * Each case prints "<name>: ok" or "<name>: FAIL ..."; the last line is "ok"
 * when every case passed (exit 0), else "FAILED" (exit 1). */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "host_check.h"

static const host_check_names_t STA = { "192.168.1.50", "shieldled-aabbccddeeff" };
static const host_check_names_t SETUP = { "192.168.4.1", "" };
static const host_check_names_t NOIP = { "", "shieldled-aabbccddeeff" };

typedef struct {
    const char *name;
    const host_check_names_t *n;
    const char *value;
    bool want;
} value_case_t;

static const value_case_t HOSTS[] = {
    { "ip", &STA, "192.168.1.50", true },
    { "ip_port", &STA, "192.168.1.50:80", true },
    { "name", &STA, "shieldled-aabbccddeeff", true },
    { "name_port", &STA, "shieldled-aabbccddeeff:80", true },
    { "local", &STA, "shieldled-aabbccddeeff.local", true },
    { "local_port", &STA, "shieldled-aabbccddeeff.local:80", true },
    { "local_case", &STA, "ShieldLED-AABBCCDDEEFF.LOCAL", true },
    { "other_name", &STA, "evil.example", false },
    { "name_then_domain", &STA, "shieldled-aabbccddeeff.evil.example", false },
    { "name_shorter", &STA, "shieldled-aabbccddeef", false },
    { "name_longer", &STA, "shieldled-aabbccddeeff0", false },
    { "local_dot", &STA, "shieldled-aabbccddeeff.local.", true },
    { "local_dot_port", &STA, "shieldled-aabbccddeeff.local.:80", true },
    { "name_dot", &STA, "shieldled-aabbccddeeff.", true },
    { "local_dot_twice", &STA, "shieldled-aabbccddeeff.local..", false },
    { "dot_alone", &STA, ".", false },
    { "local_twice", &STA, "shieldled-aabbccddeeff.local.local", false },
    { "local_alone", &STA, ".local", false },
    { "ip_shorter", &STA, "192.168.1.5", false },
    { "ip_longer", &STA, "192.168.1.500", false },
    { "ip_local", &STA, "192.168.1.50.local", false },
    { "port_8080", &STA, "192.168.1.50:8080", false },
    { "port_8", &STA, "192.168.1.50:8", false },
    { "port_800", &STA, "192.168.1.50:800", false },
    { "port_empty", &STA, "192.168.1.50:", false },
    { "port_twice", &STA, "192.168.1.50:80:80", false },
    { "ipv6", &STA, "[fe80::1]", false },
    { "ipv6_mapped", &STA, "[::ffff:192.168.1.50]:80", false },
    { "empty", &STA, "", false },
    { "port_only", &STA, ":80", false },
    { "noip_name", &NOIP, "shieldled-aabbccddeeff", true },
    { "noip_empty", &NOIP, "", false },
    { "noip_port_only", &NOIP, ":80", false },
    { "setup_ip", &SETUP, "192.168.4.1", true },
    { "setup_ip_port", &SETUP, "192.168.4.1:80", true },
    { "setup_name", &SETUP, "shieldled-aabbccddeeff", false },
    { "setup_local", &SETUP, ".local", false },
    { "setup_name_local", &SETUP, "shieldled-aabbccddeeff.local", false },
    { "setup_empty", &SETUP, "", false },
    { "setup_port_only", &SETUP, ":80", false },
    { "setup_probe", &SETUP, "connectivitycheck.gstatic.com", false },
};

static const value_case_t ORIGINS[] = {
    { "ip", &STA, "http://192.168.1.50", true },
    { "ip_port", &STA, "http://192.168.1.50:80", true },
    { "local", &STA, "http://shieldled-aabbccddeeff.local", true },
    { "scheme_case", &STA, "HTTP://shieldled-aabbccddeeff.local", true },
    { "local_dot", &STA, "http://shieldled-aabbccddeeff.local.", true },
    { "setup_ip", &SETUP, "http://192.168.4.1", true },
    { "null", &STA, "null", false },
    { "https", &STA, "https://192.168.1.50", false },
    { "file_scheme", &STA, "file://192.168.1.50", false },
    { "other", &STA, "http://evil.example", false },
    { "name_then_domain", &STA, "http://shieldled-aabbccddeeff.local.evil.example", false },
    { "path", &STA, "http://192.168.1.50/", false },
    { "port_8080", &STA, "http://192.168.1.50:8080", false },
    { "no_scheme", &STA, "192.168.1.50", false },
    { "scheme_only", &STA, "http://", false },
    { "short", &STA, "http:", false },
    { "empty", &STA, "", false },
    { "setup_other", &SETUP, "http://evil.example", false },
};

typedef struct {
    const char *name;
    const char *host;   /* NULL: absent */
    const char *origin; /* NULL: absent */
    bool state_changing;
    host_check_t want;
} verdict_case_t;

#define GOOD_HOST "192.168.1.50"
#define BAD_HOST "evil.example"
#define GOOD_ORIGIN "http://shieldled-aabbccddeeff.local"
#define BAD_ORIGIN "http://evil.example"

static const verdict_case_t VERDICTS[] = {
    { "get_no_headers", NULL, NULL, false, HOST_CHECK_OK },
    { "get_good_host", GOOD_HOST, NULL, false, HOST_CHECK_OK },
    { "get_bad_host", BAD_HOST, NULL, false, HOST_CHECK_BAD_HOST },
    { "get_bad_origin", GOOD_HOST, BAD_ORIGIN, false, HOST_CHECK_OK },
    { "post_no_headers", NULL, NULL, true, HOST_CHECK_OK },
    { "post_good_host_no_origin", GOOD_HOST, NULL, true, HOST_CHECK_OK },
    { "post_good_both", GOOD_HOST, GOOD_ORIGIN, true, HOST_CHECK_OK },
    { "post_bad_origin", GOOD_HOST, BAD_ORIGIN, true, HOST_CHECK_BAD_ORIGIN },
    { "post_null_origin", GOOD_HOST, "null", true, HOST_CHECK_BAD_ORIGIN },
    { "post_bad_host_good_origin", BAD_HOST, GOOD_ORIGIN, true, HOST_CHECK_BAD_HOST },
    { "post_bad_both", BAD_HOST, BAD_ORIGIN, true, HOST_CHECK_BAD_HOST },
    { "post_no_host_bad_origin", NULL, BAD_ORIGIN, true, HOST_CHECK_BAD_ORIGIN },
    { "post_no_host_good_origin", NULL, GOOD_ORIGIN, true, HOST_CHECK_OK },
    { "get_long_host", "", NULL, false, HOST_CHECK_BAD_HOST },
    { "post_long_origin", GOOD_HOST, "", true, HOST_CHECK_BAD_ORIGIN },
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int run_values(const value_case_t *c, size_t n, bool origin)
{
    int bad = 0;
    for (size_t i = 0; i < n; i++) {
        bool got = origin ? host_check_origin(c[i].n, c[i].value) : host_check_host(c[i].n, c[i].value);
        if (got == c[i].want) {
            printf("%s: ok\n", c[i].name);
        } else {
            printf("%s: FAIL \"%s\" gave %s, want %s\n", c[i].name, c[i].value, got ? "accepted" : "refused",
                   c[i].want ? "accepted" : "refused");
            bad++;
        }
    }
    return bad;
}

static int run_verdicts(void)
{
    static const char *const NAME[] = { "ok", "bad host", "bad origin" };
    int bad = 0;
    for (size_t i = 0; i < COUNT(VERDICTS); i++) {
        const verdict_case_t *c = &VERDICTS[i];
        host_check_t got = host_check(&STA, c->host, c->origin, c->state_changing);
        if (got == c->want) {
            printf("%s: ok\n", c->name);
        } else {
            printf("%s: FAIL gave %s, want %s\n", c->name, NAME[got], NAME[c->want]);
            bad++;
        }
    }
    return bad;
}

int main(int argc, char **argv)
{
    int bad;
    if (argc == 2 && strcmp(argv[1], "host") == 0) {
        bad = run_values(HOSTS, COUNT(HOSTS), false);
    } else if (argc == 2 && strcmp(argv[1], "origin") == 0) {
        bad = run_values(ORIGINS, COUNT(ORIGINS), true);
    } else if (argc == 2 && strcmp(argv[1], "verdict") == 0) {
        bad = run_verdicts();
    } else {
        fprintf(stderr, "usage: host_check_check host|origin|verdict\n");
        return 2;
    }
    puts(bad == 0 ? "ok" : "FAILED");
    return bad == 0 ? 0 : 1;
}
