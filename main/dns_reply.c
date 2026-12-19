/* SPDX-FileCopyrightText: 2021-2023 Espressif Systems (Shanghai) CO LTD
 * Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Rewritten from dns_server.c of the ESP-IDF captive_portal example
 * (Unlicense OR CC0-1.0, which permit relicensing under Apache-2.0). */
#include "dns_reply.h"

#include <string.h>

#define DNS_HEADER_LEN 12
#define DNS_ANSWER_LEN 16
#define DNS_FLAG_QR 0x8000
#define DNS_OPCODE_MASK 0x7800
#define DNS_FLAG_RD 0x0100
#define DNS_FLAG_CD 0x0010
#define DNS_RCODE_FORMERR 0x0001
#define QD_TYPE_A 0x0001
#define QD_CLASS_IN 0x0001
#define QD_CLASS_ANY 0x00FF
#define ANS_TTL_SEC 300

static uint16_t get16(const unsigned char *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static void put16(unsigned char *p, uint16_t v)
{
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

/* Copies the name at p to parsed as dot-separated text ("" for the root).
 * Returns the first byte after it, or NULL when it runs past end, has a label
 * over 63 bytes (or a compression pointer), or does not fit parsed_max. */
static const unsigned char *parse_dns_name(const unsigned char *p, const unsigned char *end, char *parsed,
                                           size_t parsed_max)
{
    size_t n = 0;
    for (;;) {
        if (p >= end) {
            return NULL;
        }
        size_t len = *p++;
        if (len == 0) {
            break;
        }
        size_t dot = n > 0;
        if (len > 63 || len > (size_t)(end - p) || n + dot + len + 1 > parsed_max) {
            return NULL;
        }
        if (dot) {
            parsed[n++] = '.';
        }
        memcpy(parsed + n, p, len);
        n += len;
        p += len;
    }
    parsed[n] = '\0';
    return p;
}

int dns_reply_build(const char *req, size_t req_len, char *reply, size_t reply_max, dns_reply_lookup_t lookup,
                    void *ctx)
{
    const unsigned char *in = (const unsigned char *)req;
    const unsigned char *end = in + req_len;
    unsigned char *out = (unsigned char *)reply;
    char name[128];

    if (req_len < DNS_HEADER_LEN || req_len > reply_max) {
        return -1;
    }
    uint16_t flags = get16(in + 2);
    if ((flags & (DNS_FLAG_QR | DNS_OPCODE_MASK)) != 0) {
        return 0; /* a response, or not a standard query */
    }
    uint16_t qd_count = get16(in + 4);
    if (qd_count > 1) {
        /* RFC 9619: a query with more than one question is a format error. The
         * reply is the header alone: a reply may not hold two questions either. */
        memcpy(out, in, 2); /* the ID */
        put16(out + 2, DNS_FLAG_QR | (flags & (DNS_FLAG_RD | DNS_FLAG_CD)) | DNS_RCODE_FORMERR);
        memset(out + 4, 0, DNS_HEADER_LEN - 4);
        return DNS_HEADER_LEN;
    }

    /* Every question must be complete; q ends at the end of the question section. */
    const unsigned char *q = in + DNS_HEADER_LEN;
    for (int i = 0; i < qd_count; i++) {
        q = parse_dns_name(q, end, name, sizeof(name));
        if (q == NULL || end - q < 4) {
            return -1;
        }
        q += 4;
    }

    /* The reply: header and questions, then the answers. Records after the
     * questions (an EDNS OPT) are dropped and their counts zeroed. */
    size_t reply_len = (size_t)(q - in);
    memcpy(out, in, reply_len);
    put16(out + 2, DNS_FLAG_QR | (flags & (DNS_FLAG_RD | DNS_FLAG_CD)));
    put16(out + 8, 0);
    put16(out + 10, 0);

    uint16_t an_count = 0;
    q = in + DNS_HEADER_LEN;
    for (int i = 0; i < qd_count; i++) {
        const unsigned char *qname = q;
        const unsigned char *qd = parse_dns_name(q, end, name, sizeof(name)); /* not NULL: checked above */
        uint16_t qd_type = get16(qd);
        uint16_t qd_class = get16(qd + 2);
        q = qd + 4;
        /* Only A is answered; AAAA and the rest get none, so clients fall back to A.
         * Only class IN (or ANY) has an A record here: another class gets none. */
        if (qd_type != QD_TYPE_A || (qd_class != QD_CLASS_IN && qd_class != QD_CLASS_ANY)) {
            continue;
        }
        uint32_t ip = lookup(name, ctx);
        if (ip == 0) {
            continue; /* no rule applies */
        }
        if (reply_len + DNS_ANSWER_LEN > reply_max) {
            return -1;
        }
        unsigned char *a = out + reply_len;
        put16(a, (uint16_t)(0xC000 | (qname - in))); /* the name: a pointer to the question's */
        put16(a + 2, qd_type);
        put16(a + 4, QD_CLASS_IN);
        put16(a + 6, 0);
        put16(a + 8, ANS_TTL_SEC);
        put16(a + 10, sizeof(ip));
        memcpy(a + 12, &ip, sizeof(ip));
        reply_len += DNS_ANSWER_LEN;
        an_count++;
    }
    put16(out + 6, an_count);
    return (int)reply_len;
}
