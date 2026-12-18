/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * DNS rebinding: a web page on another site can point its own name at the
 * board's address, and its scripts then reach the board as if it were that
 * site, with the visitor's browser on the board's network. The browser still
 * sends that site's name in Host, and its origin in Origin. So a request is
 * served only when its Host names the board: its IPv4 address, its host name,
 * or its host name + ".local", optionally with a final "." and ":80". Names
 * ignore letter case. A request without Host (HTTP/1.0) is served: browsers always send it.
 * A request that can change state (any method but GET) whose Origin is
 * present must also name the board, as "http://" + a Host value accepted
 * above. IPv6 literals are never accepted: the board has no IPv6 address.
 * No ESP-IDF here: tools/host_check_check.c builds it on the host.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* The names the board answers to. An empty or NULL entry matches nothing. */
typedef struct {
    const char *ip;   /* dotted IPv4 address, "" while it has none */
    const char *name; /* host name (also served with ".local"); "" in setup mode */
} host_check_names_t;

typedef enum {
    HOST_CHECK_OK = 0,
    HOST_CHECK_BAD_HOST,
    HOST_CHECK_BAD_ORIGIN,
} host_check_t;

/* a[0..len) equals b[0..len), ASCII letters in any case. */
static inline bool host_check_ieq(const char *a, const char *b, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') {
            x = (unsigned char)(x - 'A' + 'a');
        }
        if (y >= 'A' && y <= 'Z') {
            y = (unsigned char)(y - 'A' + 'a');
        }
        if (x != y) {
            return false;
        }
    }
    return true;
}

/* host[0..len) is exactly s + suffix (s not empty). */
static inline bool host_check_is(const char *host, size_t len, const char *s, const char *suffix)
{
    size_t sl = s != NULL ? strlen(s) : 0, xl = strlen(suffix);
    return sl > 0 && len == sl + xl && host_check_ieq(host, s, sl) && host_check_ieq(host + sl, suffix, xl);
}

/* A Host header value ("name" or "name:port") that names the board on port 80.
 * A final "." is the same name, fully qualified ("shieldled-<mac>.local."). */
static inline bool host_check_host(const host_check_names_t *n, const char *host)
{
    const char *colon = strchr(host, ':');
    size_t len = colon != NULL ? (size_t)(colon - host) : strlen(host);
    if (colon != NULL && strcmp(colon + 1, "80") != 0) {
        return false;
    }
    if (len > 0 && host[len - 1] == '.') {
        len--;
    }
    return host_check_is(host, len, n->ip, "") || host_check_is(host, len, n->name, "") ||
           host_check_is(host, len, n->name, ".local");
}

/* An Origin header value that is the board's own origin: "http://" + host. */
static inline bool host_check_origin(const host_check_names_t *n, const char *origin)
{
    return strlen(origin) >= 7 && host_check_ieq(origin, "http://", 7) && host_check_host(n, origin + 7);
}

/* host, origin: the header values, NULL when absent (an over-long value is
 * passed as "", which is refused). state_changing: the method is not GET. */
static inline host_check_t host_check(const host_check_names_t *n, const char *host, const char *origin,
                                      bool state_changing)
{
    if (host != NULL && !host_check_host(n, host)) {
        return HOST_CHECK_BAD_HOST;
    }
    if (state_changing && origin != NULL && !host_check_origin(n, origin)) {
        return HOST_CHECK_BAD_ORIGIN;
    }
    return HOST_CHECK_OK;
}
