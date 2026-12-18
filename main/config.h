/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * Persistent configuration (NVS).
 *
 * Settings live in namespace "fw". The ShieldNet key is k_dev with the
 * device_id it was derived for, in namespace "sn": the PSK is never stored
 * (transport 3.2). The admin password is stored as an Argon2id hash.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define CFG_SSID_MAX      32
#define CFG_WIFI_PASS_MAX 64
#define CFG_LABEL_MAX     63
#define CFG_AP_PASS_LEN   8  /* digits: the WPA2 minimum */

typedef struct {
    char     label[CFG_LABEL_MAX + 1];
    bool     rgbw;        /* SK6812 RGBW strips (else WS2812B RGB) */
    uint16_t leds;        /* LEDs per output, 1..config_max_leds(rgbw) */
    uint8_t  brightness;  /* 0..255 */
    uint8_t  effect;      /* demo effect id */
    uint8_t  speed;       /* demo speed, percent */
    bool     demo;        /* demo mode on */
    uint16_t sn_port;     /* ShieldNet UDP port */
    char     autoplay[65]; /* .slr file played at boot and by the button; "" = none */
} fw_settings_t;

/* NVS init (erasing an incompatible partition) and load. Call first. */
esp_err_t config_init(void);

/* Settings: a copy, and a write-through store of the whole struct. */
void config_get(fw_settings_t *out);
esp_err_t config_set(const fw_settings_t *in);
/* Read-modify-write under the settings lock: fn edits a copy, which is stored
 * (and becomes current) only if fn returns true. Returns ESP_ERR_INVALID_ARG
 * when fn refuses. *out, when given, receives the resulting settings. */
esp_err_t config_update(bool (*fn)(fw_settings_t *s, void *arg), void *arg, fw_settings_t *out);
/* Like config_update, and when the store succeeded calls apply(new settings,
 * arg) still under the settings lock, so saved and live state change together.
 * apply may take the LED frame buffer lock (lock order: settings, then that). */
esp_err_t config_update_apply(bool (*fn)(fw_settings_t *s, void *arg),
                              void (*apply)(const fw_settings_t *s, void *arg), void *arg,
                              fw_settings_t *out);

/* LEDs per output for an LED type. */
uint16_t config_max_leds(bool rgbw);

/* Station credentials. */
bool config_has_wifi(void);
esp_err_t config_get_wifi(char ssid[CFG_SSID_MAX + 1], char pass[CFG_WIFI_PASS_MAX + 1]);
esp_err_t config_set_wifi(const char *ssid, const char *pass);
/* A Wi-Fi change (PUT /api/wifi) is on trial until the new credentials get an
 * address; the ones in use before are kept as the fallback (NVS "ssid_old",
 * "wpass_old"). Setup mode stores with config_set_wifi: no fallback.
 * config_try_wifi: ESP_ERR_INVALID_ARG for bad credentials (also a
 * 64-character password that is not 64 hex digits), ESP_ERR_INVALID_STATE
 * while an earlier change is still on trial. */
esp_err_t config_try_wifi(const char *ssid, const char *pass);
/* The stored credentials are on trial. */
bool config_wifi_on_trial(void);
/* End of a trial. keep: the fallback is dropped. revert: the fallback is
 * restored and the failed SSID remembered. Both ESP_ERR_INVALID_STATE when
 * no trial is pending. */
esp_err_t config_wifi_keep(void);
esp_err_t config_wifi_revert(void);
/* The SSID of the last change that was reverted, "" if none (read at boot;
 * the next config_try_wifi erases it). */
const char *config_wifi_reverted(void);

/* ShieldNet key: k_dev and its device_id, stored together. */
bool config_has_kdev(void);
esp_err_t config_get_kdev(uint8_t k_dev[32], uint8_t device_id[8]);
esp_err_t config_set_kdev(const uint8_t k_dev[32], const uint8_t device_id[8]);

/* Admin password (HTTP API). */
bool config_has_password(void);
esp_err_t config_set_password(const char *password);
bool config_check_password(const char *password);

/* Wi-Fi credentials, k_dev and an admin password are all present. */
bool config_is_provisioned(void);

/* The per-unit provisioning AP password, generated on first use. */
const char *config_ap_password(void);

/* The device_id for this board: STA MAC followed by two zero bytes. */
void config_device_id(uint8_t device_id[8]);

/* Erase every namespace (settings, credentials, k_dev, password). */
esp_err_t config_factory_reset(void);
