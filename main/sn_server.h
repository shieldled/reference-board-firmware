/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * The ShieldNet device: admission and the session (libshieldnet), the command
 * core through our ops table, and the mDNS record (_sled_s3._udp).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_netif.h"

#define SN_SERVER_MDNS_SERVICE "_sled_s3"
#define SN_SERVER_MDNS_PROTO   "_udp"

typedef struct {
    bool     running;       /* device initialised with a usable k_dev */
    bool     listening;     /* socket bound */
    bool     failed;        /* device not initialised: not retried until a restart */
    int      bind_errno;    /* errno of the last failed socket or bind, 0 once bound */
    bool     mdns;          /* the _sled_s3 record is published (never retried if refused) */
    bool     client;        /* a session is being served */
    uint32_t sessions;      /* sessions served since boot */
    uint64_t frames;        /* PIXEL_FRAMEs accepted */
    uint64_t commands;
    uint64_t dropped;
    uint8_t  target_fps;
    uint16_t port;
    uint32_t envelope;      /* largest message accepted (DEVICE_INFO) */
    char     device_id[17]; /* hex */
    char     caps[64];
    char     instance[37];  /* mDNS instance name (UUID) */
} sn_server_info_t;

/* Loads k_dev and starts the receive task, which initialises the device and
 * binds the socket once the station has an address. Fails without a k_dev. */
esp_err_t sn_server_start(uint16_t port, const char *label);

/* net.c's address callback. */
void sn_server_on_ip(const esp_netif_ip_info_t *ip);

void sn_server_get_info(sn_server_info_t *out);

/* Ends the current session (if any), from the agent task: call after a change
 * that makes the controller's DEVICE_INFO stale (LED type or count). */
void sn_server_end_session(void);

/* Rewrites the mDNS TXT `label`. */
void sn_server_set_label(const char *label);
