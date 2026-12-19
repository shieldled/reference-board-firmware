/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/dns_reply.c, driven by tools/test_dns.py.
 *   dns_check <query as hex> [reply_max]
 * Prints "lookup [<name>]" per lookup call, then "ret <n>", then "reply <hex>"
 * when n > 0. Every name is answered with 192.168.4.1 except "none.test".
 * The reply buffer is reply_max bytes (default REPLY_MAX), so ASan reports
 * any write past it.
 * The query sits in a buffer of exactly its length, so ASan reports any read
 * past the received bytes. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dns_reply.h"

#define REPLY_MAX 256 /* DNS_MAX_LEN in main/dns_server.c */

static uint32_t lookup(const char *name, void *ctx)
{
    static const unsigned char ap[4] = {192, 168, 4, 1};
    uint32_t ip;
    (void)ctx;
    printf("lookup [%s]\n", name);
    if (strcmp(name, "none.test") == 0) {
        return 0;
    }
    memcpy(&ip, ap, sizeof(ip));
    return ip;
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3 || strlen(argv[1]) % 2 != 0) {
        fprintf(stderr, "usage: dns_check <hex> [reply_max]\n");
        return 2;
    }
    size_t reply_max = argc == 3 ? strtoul(argv[2], NULL, 10) : REPLY_MAX;
    size_t n = strlen(argv[1]) / 2;
    char *req = malloc(n > 0 ? n : 1);
    char *reply = malloc(reply_max);
    if (req == NULL || reply == NULL) {
        return 2;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(argv[1] + 2 * i, "%2x", &v) != 1) {
            return 2;
        }
        req[i] = (char)v;
    }
    int r = dns_reply_build(req, n, reply, reply_max, lookup, NULL);
    printf("ret %d\n", r);
    if (r > 0) {
        printf("reply ");
        for (int i = 0; i < r; i++) {
            printf("%02x", (unsigned char)reply[i]);
        }
        printf("\n");
    }
    free(req);
    free(reply);
    return 0;
}
