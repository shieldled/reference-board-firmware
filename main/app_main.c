/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * ShieldLED S3 reference firmware.
 *
 * Unprovisioned: a WPA2 access point and captive portal take the Wi-Fi
 * credentials, the ShieldNet PSK (stored as k_dev only), a label and the admin
 * password, then the board restarts.
 * Provisioned: Wi-Fi station, the ShieldNet device on UDP (mDNS _sled_s3._udp)
 * and the HTTP API on port 80.
 */
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include "auth.h"
#include "button.h"
#include "config.h"
#include "http_api.h"
#include "leds.h"
#include "net.h"
#include "oled.h"
#include "portal.h"
#include "sd_card.h"
#include "slr_files.h"
#include "slr_play.h"
#include "slr_rec.h"
#include "sn_server.h"
#include "status_led.h"

static const char *TAG = "app";

static void provisioning_mode(void)
{
#if CONFIG_FW_PROV_AP_OPEN
    const char *pass = NULL;
    ESP_LOGW(TAG, "provisioning access point is OPEN (CONFIG_FW_PROV_AP_OPEN): development only");
#else
    const char *pass = config_ap_password();
#endif
    ESP_ERROR_CHECK(net_start_ap(pass));
    ESP_LOGW(TAG, "not provisioned: join Wi-Fi \"%s\" (password: %s) and open http://192.168.4.1/",
             net_ap_ssid(), pass != NULL ? pass : "none");
    ESP_ERROR_CHECK(portal_start());
}

static void station_mode(const fw_settings_t *s)
{
    esp_err_t err = net_start_sta(sn_server_on_ip);
    if (err != ESP_OK) {
        /* Offline, not a restart loop: the button's factory reset (hold
         * 5 s, button.c) needs the board to stay up. */
        ESP_LOGE(TAG, "Wi-Fi not started (%s): staying offline; hold the button 5 s for a factory reset",
                 esp_err_to_name(err));
        return;
    }
    err = sn_server_start(s->sn_port, s->label);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ShieldNet not started: %s", esp_err_to_name(err));
    }
    err = http_api_start();
    if (err != ESP_OK) {
        /* Up without the API, not a restart loop: ShieldNet and the button
         * (factory reset: hold 5 s, button.c) keep working. */
        ESP_LOGE(TAG, "HTTP API failed (%s): control page and API off or partial; ShieldNet and the button still work",
                 esp_err_to_name(err));
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(config_init());
    fw_settings_t s;
    config_get(&s);

    ESP_ERROR_CHECK(leds_start(s.leds, s.rgbw, s.brightness, s.demo, (effect_t)s.effect, s.speed));
    ESP_ERROR_CHECK(status_led_start());
    auth_init();
    ESP_ERROR_CHECK(button_start());

    slr_files_init();

#if CONFIG_FW_SD_ENABLE
    esp_err_t err = sd_card_init();
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "SD card unavailable: %s", esp_err_to_name(err));
    }
#endif

    if (config_is_provisioned()) {
        station_mode(&s);
    } else {
        provisioning_mode();
    }

#if CONFIG_FW_SD_ENABLE
    /* After Wi-Fi has started, so the recorder takes its memory second. */
    if (err == ESP_OK && config_is_provisioned() && slr_rec_init() != ESP_OK) {
        ESP_LOGW(TAG, "recording unavailable");
    }
    /* Also in setup mode: the button plays. */
    if (err == ESP_OK && slr_play_init() != ESP_OK) {
        ESP_LOGW(TAG, "playback unavailable");
    } else if (err == ESP_OK) {
        if (s.autoplay[0] == '\0') {
            ESP_LOGI(TAG, "autoplay not set");
        } else if (!sd_card_is_mounted()) {
            ESP_LOGI(TAG, "autoplay skipped: no SD card");
        } else if (s.demo) {
            ESP_LOGI(TAG, "autoplay skipped: demo mode is on");
        } else if (slr_play_crash_guard()) {
            ESP_LOGW(TAG, "autoplay skipped: 3 crashes while playing");
        } else if (slr_play_start(s.autoplay, true, NULL) != ESP_OK) {
            ESP_LOGW(TAG, "autoplay of %s failed", s.autoplay);
        }
    }
#endif

#if CONFIG_FW_OLED_ENABLE
    if (oled_start() != ESP_OK) {
        ESP_LOGI(TAG, "no OLED display");
    }
#endif
    ESP_LOGI(TAG, "free heap: internal %u (min %u), PSRAM %u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
