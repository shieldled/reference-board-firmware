/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* The captive DNS reply, without sockets: dns_server.c calls it per datagram,
 * tools/test_dns.py on the host. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* The IPv4 address (network byte order) to answer an A query for name with; 0 for none. */
typedef uint32_t (*dns_reply_lookup_t)(const char *name, void *ctx);

/* Builds in reply (reply_max bytes) the reply to the query req (req_len bytes as
 * received). Returns the reply length; 0 when the query gets no reply (a response,
 * or not a standard query); -1 when it is malformed or the reply does not fit. */
int dns_reply_build(const char *req, size_t req_len, char *reply, size_t reply_max,
                    dns_reply_lookup_t lookup, void *ctx);
