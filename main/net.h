/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * Wi-Fi: the provisioning access point, or the station link.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_netif.h"
#include "esp_wifi.h"

typedef enum {
    NET_STATE_DOWN = 0,
    NET_STATE_PROVISIONING, /* access point up, waiting for the form */
    NET_STATE_CONNECTING,   /* station, no address */
    NET_STATE_ONLINE,       /* station with an address */
} net_state_t;

/* Called from the event task when the station gets (ip != NULL) or loses
 * (ip == NULL) its address. */
typedef void (*net_ip_cb_t)(const esp_netif_ip_info_t *ip);

/* Provisioning: AP+STA (STA only to scan). pass NULL or "" = open network. */
esp_err_t net_start_ap(const char *pass);
/* Station with the stored credentials; reconnects forever. Credentials on
 * trial (config_try_wifi) that get no address in 60 s, or that the driver
 * refuses, are replaced by the previous ones, and the board restarts. */
esp_err_t net_start_sta(net_ip_cb_t cb);

net_state_t net_get_state(void);
const char *net_state_name(net_state_t state);
bool net_get_ip(esp_netif_ip_info_t *out);
int net_get_rssi(void);
const char *net_ap_ssid(void);
const char *net_ssid(void);

/* "shieldled-" + the 12 hex digits of the STA MAC: DHCP and mDNS host name,
 * mDNS instance name. */
const char *net_hostname(void);

/* Blocking scan (provisioning only). Returns how many records were written. */
int net_scan(wifi_ap_record_t *out, int max);
