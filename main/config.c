/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "config.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "sodium.h"

#include "board.h"
#include "bootloader_random.h"
#include "effects.h"

static const char *TAG = "config";

#define NS_FW "fw"
#define NS_SN "sn"

/* Argon2id cost for the admin password: about a quarter of a second on the
 * ESP32-S3 at 240 MHz, inside its internal RAM. */
#define PW_OPSLIMIT 3
#define PW_MEMLIMIT (64 * 1024)

static SemaphoreHandle_t s_lock;
static fw_settings_t s_settings;
static char s_ap_pass[CFG_AP_PASS_LEN + 1];
static SemaphoreHandle_t s_wifi_lock; /* the Wi-Fi credential keys */
static char s_ssid_bad[CFG_SSID_MAX + 1];

static void defaults(fw_settings_t *s)
{
    memset(s, 0, sizeof(*s));
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s->label, sizeof(s->label), "ShieldLED S3 %02X%02X", mac[4], mac[5]);
    s->rgbw = false;
    s->leds = CONFIG_FW_DEFAULT_LEDS;
    s->brightness = 64;
    s->effect = EFFECT_RAINBOW;
    s->speed = 100;
    s->demo = false;
    s->sn_port = CONFIG_FW_SN_PORT;
}

static void load_settings(void)
{
    defaults(&s_settings);
    nvs_handle_t h;
    if (nvs_open(NS_FW, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t len = sizeof(s_settings.label);
    char label[sizeof(s_settings.label)];
    if (nvs_get_str(h, "label", label, &len) == ESP_OK && label[0] != '\0') {
        strlcpy(s_settings.label, label, sizeof(s_settings.label));
    }
    len = sizeof(s_settings.autoplay);
    char autoplay[sizeof(s_settings.autoplay)];
    if (nvs_get_str(h, "autoplay", autoplay, &len) == ESP_OK) {
        strlcpy(s_settings.autoplay, autoplay, sizeof(s_settings.autoplay));
    }
    uint16_t v16;
    uint8_t v8;
    if (nvs_get_u8(h, "rgbw", &v8) == ESP_OK) {
        s_settings.rgbw = v8 != 0;
    }
    if (nvs_get_u16(h, "leds", &v16) == ESP_OK && v16 >= 1) {
        s_settings.leds = v16;
    }
    if (s_settings.leds > config_max_leds(s_settings.rgbw)) {
        s_settings.leds = config_max_leds(s_settings.rgbw);
    }
    if (nvs_get_u8(h, "bright", &v8) == ESP_OK) {
        s_settings.brightness = v8;
    }
    if (nvs_get_u8(h, "effect", &v8) == ESP_OK && v8 < EFFECT_COUNT) {
        s_settings.effect = v8;
    }
    if (nvs_get_u8(h, "speed", &v8) == ESP_OK && v8 >= EFFECT_SPEED_MIN && v8 <= EFFECT_SPEED_MAX) {
        s_settings.speed = v8;
    }
    if (nvs_get_u8(h, "demo", &v8) == ESP_OK) {
        s_settings.demo = v8 != 0;
    }
    if (nvs_get_u16(h, "port", &v16) == ESP_OK && v16 != 0) {
        s_settings.sn_port = v16;
    }
    len = sizeof(s_ap_pass);
    if (nvs_get_str(h, "ap_pass", s_ap_pass, &len) != ESP_OK || strlen(s_ap_pass) != CFG_AP_PASS_LEN) {
        s_ap_pass[0] = '\0';
    }
    len = sizeof(s_ssid_bad);
    if (nvs_get_str(h, "ssid_bad", s_ssid_bad, &len) != ESP_OK) {
        s_ssid_bad[0] = '\0';
    }
    nvs_close(h);
}

esp_err_t config_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition incompatible (%s), erasing", esp_err_to_name(err));
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "NVS erase failed");
        err = nvs_flash_init();
    }
    ESP_RETURN_ON_ERROR(err, TAG, "NVS init failed");
    ESP_RETURN_ON_FALSE(sodium_init() >= 0, ESP_FAIL, TAG, "libsodium init failed");
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock != NULL, ESP_ERR_NO_MEM, TAG, "no memory");
    s_wifi_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_wifi_lock != NULL, ESP_ERR_NO_MEM, TAG, "no memory");
    load_settings();
    return ESP_OK;
}

uint16_t config_max_leds(bool rgbw)
{
    return rgbw ? BOARD_MAX_LEDS_RGBW : BOARD_MAX_LEDS_RGB;
}

void config_get(fw_settings_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_settings;
    xSemaphoreGive(s_lock);
}

/* Called with s_lock held. */
static esp_err_t store(const fw_settings_t *in)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS_FW, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "label", in->label);
        if (err == ESP_OK) err = nvs_set_str(h, "autoplay", in->autoplay);
        if (err == ESP_OK) err = nvs_set_u8(h, "rgbw", in->rgbw ? 1 : 0);
        if (err == ESP_OK) err = nvs_set_u16(h, "leds", in->leds);
        if (err == ESP_OK) err = nvs_set_u8(h, "bright", in->brightness);
        if (err == ESP_OK) err = nvs_set_u8(h, "effect", in->effect);
        if (err == ESP_OK) err = nvs_set_u8(h, "speed", in->speed);
        if (err == ESP_OK) err = nvs_set_u8(h, "demo", in->demo ? 1 : 0);
        if (err == ESP_OK) err = nvs_set_u16(h, "port", in->sn_port);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err == ESP_OK) {
        s_settings = *in;
    } else {
        ESP_LOGE(TAG, "saving settings failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t config_set(const fw_settings_t *in)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = store(in);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t config_update_apply(bool (*fn)(fw_settings_t *s, void *arg),
                              void (*apply)(const fw_settings_t *s, void *arg), void *arg,
                              fw_settings_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    fw_settings_t s = s_settings;
    esp_err_t err = fn(&s, arg) ? store(&s) : ESP_ERR_INVALID_ARG;
    if (err == ESP_OK && apply != NULL) {
        apply(&s_settings, arg);
    }
    if (out != NULL) {
        *out = s_settings;
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t config_update(bool (*fn)(fw_settings_t *s, void *arg), void *arg, fw_settings_t *out)
{
    return config_update_apply(fn, NULL, arg, out);
}

/* ---- Wi-Fi credentials ------------------------------------------------- */

esp_err_t config_get_wifi(char ssid[CFG_SSID_MAX + 1], char pass[CFG_WIFI_PASS_MAX + 1])
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NS_FW, NVS_READONLY, &h), TAG, "no settings");
    size_t len = CFG_SSID_MAX + 1;
    esp_err_t err = nvs_get_str(h, "ssid", ssid, &len);
    if (err == ESP_OK) {
        len = CFG_WIFI_PASS_MAX + 1;
        err = nvs_get_str(h, "wpass", pass, &len);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            pass[0] = '\0';
            err = ESP_OK;
        }
    }
    nvs_close(h);
    if (err == ESP_OK && ssid[0] == '\0') {
        err = ESP_ERR_NOT_FOUND;
    }
    return err;
}

bool config_has_wifi(void)
{
    char ssid[CFG_SSID_MAX + 1], pass[CFG_WIFI_PASS_MAX + 1];
    bool ok = config_get_wifi(ssid, pass) == ESP_OK;
    sodium_memzero(pass, sizeof(pass));
    return ok;
}

esp_err_t config_set_wifi(const char *ssid, const char *pass)
{
    ESP_RETURN_ON_FALSE(ssid != NULL && ssid[0] != '\0' && strlen(ssid) <= CFG_SSID_MAX,
                        ESP_ERR_INVALID_ARG, TAG, "bad SSID");
    ESP_RETURN_ON_FALSE(pass != NULL && strlen(pass) <= CFG_WIFI_PASS_MAX &&
                        (pass[0] == '\0' || strlen(pass) >= 8),
                        ESP_ERR_INVALID_ARG, TAG, "bad Wi-Fi password");
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NS_FW, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_str(h, "ssid", ssid);
    if (err == ESP_OK) err = nvs_set_str(h, "wpass", pass);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

/* ---- Wi-Fi change on trial -------------------------------------------- */

/* "ssid_old" marks a trial. It is written after "wpass_old" and erased
 * before it, and every sequence below is ordered so that a power cut leaves
 * either a trial or credentials that have had an address. */
static bool on_trial(nvs_handle_t h)
{
    size_t len = 0;
    return nvs_get_str(h, "ssid_old", NULL, &len) == ESP_OK;
}

bool config_wifi_on_trial(void)
{
    nvs_handle_t h;
    if (nvs_open(NS_FW, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    bool t = on_trial(h);
    nvs_close(h);
    return t;
}

esp_err_t config_try_wifi(const char *ssid, const char *pass)
{
    ESP_RETURN_ON_FALSE(ssid != NULL && ssid[0] != '\0' && strlen(ssid) <= CFG_SSID_MAX,
                        ESP_ERR_INVALID_ARG, TAG, "bad SSID");
    ESP_RETURN_ON_FALSE(pass != NULL && strlen(pass) <= CFG_WIFI_PASS_MAX &&
                        (pass[0] == '\0' || strlen(pass) >= 8),
                        ESP_ERR_INVALID_ARG, TAG, "bad Wi-Fi password");
    /* 64 characters are a WPA key, not a passphrase: the driver may refuse
     * anything but hex at boot. */
    ESP_RETURN_ON_FALSE(strlen(pass) < CFG_WIFI_PASS_MAX ||
                        strspn(pass, "0123456789abcdefABCDEF") == CFG_WIFI_PASS_MAX,
                        ESP_ERR_INVALID_ARG, TAG, "Wi-Fi password: 64 characters must be hex");
    char old_ssid[CFG_SSID_MAX + 1], old_pass[CFG_WIFI_PASS_MAX + 1];
    xSemaphoreTake(s_wifi_lock, portMAX_DELAY);
    esp_err_t err = config_get_wifi(old_ssid, old_pass);
    nvs_handle_t h;
    if (err == ESP_OK) err = nvs_open(NS_FW, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (on_trial(h)) {
            err = ESP_ERR_INVALID_STATE;
        }
        if (err == ESP_OK) err = nvs_set_str(h, "wpass_old", old_pass);
        if (err == ESP_OK) err = nvs_set_str(h, "ssid_old", old_ssid);
        if (err == ESP_OK) err = nvs_set_str(h, "ssid", ssid);
        if (err == ESP_OK) err = nvs_set_str(h, "wpass", pass);
        if (err == ESP_OK) {
            err = nvs_erase_key(h, "ssid_bad");
            if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        }
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGive(s_wifi_lock);
    sodium_memzero(old_pass, sizeof(old_pass));
    return err;
}

esp_err_t config_wifi_keep(void)
{
    xSemaphoreTake(s_wifi_lock, portMAX_DELAY);
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS_FW, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_key(h, "ssid_old");
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_ERR_INVALID_STATE;
        if (err == ESP_OK) err = nvs_erase_key(h, "wpass_old");
        if (err == ESP_OK) {
            /* After the trial keys: a cut before this leaves only a stale notice. */
            esp_err_t e2 = nvs_erase_key(h, "ssid_bad");
            if (e2 == ESP_OK) s_ssid_bad[0] = '\0';
        }
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGive(s_wifi_lock);
    return err;
}

esp_err_t config_wifi_revert(void)
{
    char ssid[CFG_SSID_MAX + 1], old_ssid[CFG_SSID_MAX + 1], old_pass[CFG_WIFI_PASS_MAX + 1];
    xSemaphoreTake(s_wifi_lock, portMAX_DELAY);
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS_FW, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        size_t len = sizeof(old_ssid);
        err = nvs_get_str(h, "ssid_old", old_ssid, &len);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_ERR_INVALID_STATE;
        len = sizeof(old_pass);
        if (err == ESP_OK) err = nvs_get_str(h, "wpass_old", old_pass, &len);
        len = sizeof(ssid);
        if (err == ESP_OK) err = nvs_get_str(h, "ssid", ssid, &len);
        if (err == ESP_OK) err = nvs_set_str(h, "ssid_bad", ssid);
        if (err == ESP_OK) err = nvs_set_str(h, "ssid", old_ssid);
        if (err == ESP_OK) err = nvs_set_str(h, "wpass", old_pass);
        if (err == ESP_OK) err = nvs_erase_key(h, "ssid_old");
        if (err == ESP_OK) err = nvs_erase_key(h, "wpass_old");
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGive(s_wifi_lock);
    sodium_memzero(old_pass, sizeof(old_pass));
    return err;
}

const char *config_wifi_reverted(void)
{
    return s_ssid_bad;
}

/* ---- k_dev ------------------------------------------------------------- */

static bool kdev_usable(const uint8_t k[32])
{
    uint8_t ff[32];
    memset(ff, 0xFF, sizeof(ff));
    return !sodium_is_zero(k, 32) && sodium_memcmp(k, ff, 32) != 0;
}

esp_err_t config_get_kdev(uint8_t k_dev[32], uint8_t device_id[8])
{
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NS_SN, NVS_READONLY, &h), TAG, "no key");
    size_t klen = 32, ilen = 8;
    esp_err_t err = nvs_get_blob(h, "k_dev", k_dev, &klen);
    if (err == ESP_OK) err = nvs_get_blob(h, "dev_id", device_id, &ilen);
    nvs_close(h);
    if (err == ESP_OK && (klen != 32 || ilen != 8 || !kdev_usable(k_dev))) {
        err = ESP_ERR_INVALID_STATE;
    }
    if (err != ESP_OK) {
        sodium_memzero(k_dev, 32);
    }
    return err;
}

bool config_has_kdev(void)
{
    uint8_t k[32], id[8];
    bool ok = config_get_kdev(k, id) == ESP_OK;
    sodium_memzero(k, sizeof(k));
    return ok;
}

esp_err_t config_set_kdev(const uint8_t k_dev[32], const uint8_t device_id[8])
{
    ESP_RETURN_ON_FALSE(kdev_usable(k_dev), ESP_ERR_INVALID_ARG, TAG, "unusable k_dev");
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NS_SN, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_blob(h, "k_dev", k_dev, 32);
    if (err == ESP_OK) err = nvs_set_blob(h, "dev_id", device_id, 8);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

/* ---- admin password ---------------------------------------------------- */

bool config_has_password(void)
{
    nvs_handle_t h;
    if (nvs_open(NS_FW, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = 0;
    bool ok = nvs_get_str(h, "pwhash", NULL, &len) == ESP_OK && len > 1;
    nvs_close(h);
    return ok;
}

esp_err_t config_set_password(const char *password)
{
    ESP_RETURN_ON_FALSE(password != NULL && strlen(password) >= 8 && strlen(password) <= 128,
                        ESP_ERR_INVALID_ARG, TAG, "password must be 8-128 characters");
    char hash[crypto_pwhash_STRBYTES];
    ESP_RETURN_ON_FALSE(crypto_pwhash_str_alg(hash, password, strlen(password), PW_OPSLIMIT,
                                              PW_MEMLIMIT, crypto_pwhash_ALG_ARGON2ID13) == 0,
                        ESP_ERR_NO_MEM, TAG, "password hashing failed");
    nvs_handle_t h;
    ESP_RETURN_ON_ERROR(nvs_open(NS_FW, NVS_READWRITE, &h), TAG, "nvs open");
    esp_err_t err = nvs_set_str(h, "pwhash", hash);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

bool config_check_password(const char *password)
{
    char hash[crypto_pwhash_STRBYTES];
    size_t len = sizeof(hash);
    nvs_handle_t h;
    if (password == NULL || nvs_open(NS_FW, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_get_str(h, "pwhash", hash, &len);
    nvs_close(h);
    if (err != ESP_OK) {
        return false;
    }
    return crypto_pwhash_str_verify(hash, password, strlen(password)) == 0;
}

/* ---- misc -------------------------------------------------------------- */

bool config_is_provisioned(void)
{
    return config_has_wifi() && config_has_kdev() && config_has_password();
}

const char *config_ap_password(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ap_pass[0] == '\0') {
        /* Digits only, to be typed on a phone. 10^8 is weak against offline
         * guessing from a captured WPA2 handshake; WPA3 clients are not
         * exposed to that (net.c runs the AP in WPA2/WPA3 mixed mode). */
        static const char alphabet[] = "0123456789";
        /* Wi-Fi is not up yet: without the RF the hardware RNG needs this
         * entropy source to be truly random (esp_random.h). */
        bootloader_random_enable();
        for (int i = 0; i < CFG_AP_PASS_LEN; i++) {
            s_ap_pass[i] = alphabet[randombytes_uniform(sizeof(alphabet) - 1)];
        }
        bootloader_random_disable();
        s_ap_pass[CFG_AP_PASS_LEN] = '\0';
        nvs_handle_t h;
        if (nvs_open(NS_FW, NVS_READWRITE, &h) == ESP_OK) {
            if (nvs_set_str(h, "ap_pass", s_ap_pass) == ESP_OK) {
                nvs_commit(h);
            }
            nvs_close(h);
        }
    }
    xSemaphoreGive(s_lock);
    return s_ap_pass;
}

void config_device_id(uint8_t device_id[8])
{
    memset(device_id, 0, 8);
    esp_read_mac(device_id, ESP_MAC_WIFI_STA);
}

esp_err_t config_factory_reset(void)
{
    /* Erasing the partition (not the namespaces) erases the flash pages, so the
     * old k_dev does not survive in a stale NVS entry. */
    ESP_LOGW(TAG, "factory reset: erasing NVS");
    return nvs_flash_erase();
}
