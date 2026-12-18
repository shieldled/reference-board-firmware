# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
idf_component_register(
    SRCS "app_main.c" "config.c" "auth.c" "net.c" "dns_server.c" "dns_reply.c" "portal.c"
         "http_api.c" "http_util.c" "sn_server.c" "leds.c" "effects.c"
         "status_led.c" "button.c" "sd_card.c" "sd_replace.c" "oled.c" "slr_files.c" "slr_rec.c" "slr_play.c"
    INCLUDE_DIRS "."
    EMBED_FILES "www/index.html" "www/provision.html"
    PRIV_REQUIRES shieldnet slr esp_lcd bootloader_support esp_wifi esp_netif esp_event esp_http_server esp_timer
                  esp_app_format nvs_flash lwip esp_driver_gpio esp_mm
                  esp_driver_i2c fatfs sdmmc esp_driver_sdmmc vfs
)
