/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "sd_card.h"

#include <stdatomic.h>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#include "board.h"
#include "sd_replace.h"
#include "slr_play.h"
#include "slr_rec.h"

static const char *TAG = "sd";

#define POWER_SETTLE_MS 100

static sdmmc_card_t *s_card;
#define SD_MOUNTED   0
#define SD_CLOSING   1
#define SD_UNMOUNTED 2
static atomic_int s_state = SD_UNMOUNTED;
#define SD_USERS_WAIT_MS 3000
static atomic_int s_users; /* acquired, not yet released */

static void power(bool on)
{
    const gpio_config_t c = { .pin_bit_mask = 1ULL << BOARD_SD_PWR_EN_GPIO, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&c);
    gpio_set_level(BOARD_SD_PWR_EN_GPIO, on ? 0 : 1); /* active low */
}

static bool card_present(void)
{
    const gpio_config_t c = {
        .pin_bit_mask = 1ULL << BOARD_SD_CD_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&c);
    return gpio_get_level(BOARD_SD_CD_GPIO) == 0; /* active low */
}

static esp_err_t mount(int width)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = width;
    slot.clk = BOARD_SD_CLK_GPIO;
    slot.cmd = BOARD_SD_CMD_GPIO;
    slot.d0 = BOARD_SD_D0_GPIO;
    slot.d1 = BOARD_SD_D1_GPIO;
    slot.d2 = BOARD_SD_D2_GPIO;
    slot.d3 = BOARD_SD_D3_GPIO;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    const esp_vfs_fat_sdmmc_mount_config_t mc = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot, &mc, &s_card);
    if (err != ESP_OK) {
        s_card = NULL;
    }
    return err;
}

esp_err_t sd_card_init(void)
{
    if (atomic_load(&s_state) == SD_MOUNTED) {
        return ESP_OK;
    }
    if (!card_present()) {
        power(false);
        ESP_LOGI(TAG, "no card");
        return ESP_ERR_NOT_FOUND;
    }
    power(true);
    vTaskDelay(pdMS_TO_TICKS(POWER_SETTLE_MS));
    esp_err_t err = mount(4);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "4-bit mount failed (%s), trying 1-bit", esp_err_to_name(err));
        err = mount(1);
    }
    if (err != ESP_OK) {
        power(false);
        ESP_LOGE(TAG, "mount failed: %s", esp_err_to_name(err));
        return err;
    }
    /* Before the card is visible to anyone: finish an upload a power cut interrupted. */
    sd_replace_result_t rr = sd_replace_recover(SD_MOUNT_POINT);
    if (rr == SD_REPLACE_RECOVERED) {
        ESP_LOGW(TAG, "interrupted upload recovered");
    } else if (rr != SD_REPLACE_OK) {
        ESP_LOGE(TAG, "interrupted upload NOT recovered: check the card on a PC");
    }
    atomic_store(&s_state, SD_MOUNTED);
    ESP_LOGI(TAG, "mounted at %s", SD_MOUNT_POINT);
    sdmmc_card_print_info(stdout, s_card);
    return ESP_OK;
}

void sd_card_unmount(void)
{
    int exp = SD_MOUNTED;
    if (!atomic_compare_exchange_strong(&s_state, &exp, SD_CLOSING)) {
        for (int i = 0; i < 3000 && atomic_load(&s_state) == SD_CLOSING; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        return;
    }
    bool p = slr_play_stop();
    bool r = slr_rec_stop();
    /* HTTP transfers stop at their next chunk once s_state leaves SD_MOUNTED;
     * a client stalled in a receive or send holds on longer. */
    int n = atomic_load(&s_users);
    for (int i = 0; i < SD_USERS_WAIT_MS / 10 && n != 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
        n = atomic_load(&s_users);
    }
    bool u = n == 0;
    if (!p || !r || !u) {
        ESP_LOGW(TAG, "SD file still open; not unmounting");
        atomic_store(&s_state, SD_UNMOUNTED);
        return;
    }
    esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, s_card);
    s_card = NULL;
    atomic_store(&s_state, SD_UNMOUNTED);
}

bool sd_card_is_mounted(void)
{
    return atomic_load(&s_state) == SD_MOUNTED;
}

bool sd_card_acquire(void)
{
    atomic_fetch_add(&s_users, 1);
    if (atomic_load(&s_state) != SD_MOUNTED) {
        atomic_fetch_sub(&s_users, 1);
        return false;
    }
    return true;
}

void sd_card_release(void)
{
    int was = atomic_fetch_sub(&s_users, 1);
    configASSERT(was > 0);
}

esp_err_t sd_card_space(uint64_t *total, uint64_t *free_bytes)
{
    ESP_RETURN_ON_FALSE(atomic_load(&s_state) == SD_MOUNTED, ESP_ERR_INVALID_STATE, TAG, "not mounted");
    return esp_vfs_fat_info(SD_MOUNT_POINT, total, free_bytes);
}
