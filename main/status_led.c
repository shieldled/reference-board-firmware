/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "status_led.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"

#include "auth.h"
#include "board.h"
#include "net.h"
#include "sn_server.h"

static const char *TAG = "status_led";
static volatile bool s_reset_pending;

#define STEP_MS 50

void status_led_set_reset_pending(bool pending)
{
    s_reset_pending = pending;
}

static bool level_at(uint32_t t_ms)
{
    if (s_reset_pending) {
        return (t_ms / 50) % 2;
    }
    if (auth_login_window_open()) {
        uint32_t phase = t_ms % 1000;
        return phase < 100 || (phase >= 200 && phase < 300);
    }
    switch (net_get_state()) {
    case NET_STATE_PROVISIONING:
        return (t_ms / 125) % 2;
    case NET_STATE_CONNECTING:
        return (t_ms / 500) % 2;
    case NET_STATE_ONLINE: {
        sn_server_info_t sn;
        sn_server_get_info(&sn);
        uint32_t phase = t_ms % 2000;
        return sn.client ? phase >= 100 : phase < 100;
    }
    default:
        return false;
    }
}

static void led_task(void *arg)
{
    (void)arg;
    uint32_t t = 0;
    for (;;) {
        gpio_set_level(BOARD_STATUS_LED_GPIO, level_at(t));
        vTaskDelay(pdMS_TO_TICKS(STEP_MS));
        t += STEP_MS;
    }
}

esp_err_t status_led_start(void)
{
    const gpio_config_t c = { .pin_bit_mask = 1ULL << BOARD_STATUS_LED_GPIO, .mode = GPIO_MODE_OUTPUT };
    ESP_RETURN_ON_ERROR(gpio_config(&c), TAG, "GPIO");
    gpio_set_level(BOARD_STATUS_LED_GPIO, 0);
    ESP_RETURN_ON_FALSE(xTaskCreate(led_task, "status_led", 3072, NULL, 2, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "task");
    return ESP_OK;
}
