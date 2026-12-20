/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "button.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"

#include "auth.h"
#include "board.h"
#include "button_gesture.h"
#include "config.h"
#include "http_util.h"
#include "leds.h"
#include "slr_play.h"
#include "status_led.h"

static const char *TAG = "button";

#define POLL_MS       10
#define DEBOUNCE_MS   30

static bool pressed(void)
{
    return gpio_get_level(BOARD_BUTTON_GPIO) == 0;
}

static bool flip_demo(fw_settings_t *s, void *arg)
{
    (void)arg;
    s->demo = !s->demo;
    return true;
}

static void flip_demo_live(const fw_settings_t *s, void *arg)
{
    (void)arg;
    leds_set_effect((effect_t)s->effect, s->speed);
    leds_set_demo(s->demo);
}

static void toggle_demo(void)
{
    fw_settings_t s;
    esp_err_t err = config_update_apply(flip_demo, flip_demo_live, NULL, &s);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "demo mode not changed: %s", esp_err_to_name(err));
        return;
    }
    if (s.demo) {
        slr_play_stop_reason("demo");
    }
    ESP_LOGI(TAG, "demo mode %s", s.demo ? "on" : "off");
}

/* The gestures are in button_gesture.h. */
static void act(btn_action_t a)
{
    switch (a) {
    case BTN_DEMO:
        toggle_demo();
        break;
    case BTN_LOGIN:
        auth_open_login_window();
        ESP_LOGI(TAG, "login window open");
        break;
    case BTN_PLAY:
        slr_play_toggle_default();
        ESP_LOGI(TAG, "stack high-water mark %u bytes",
                 (unsigned)uxTaskGetStackHighWaterMark(NULL));
        break;
    case BTN_RESET:
        ESP_LOGW(TAG, "factory reset");
        http_restart_now(true);
        break;
    case BTN_NONE:
        break;
    }
}

static void button_task(void *arg)
{
    (void)arg;
    bool stable = pressed(), candidate = stable;
    TickType_t candidate_since = xTaskGetTickCount(), pressed_since = 0;
    /* A button held through boot does nothing until it is released. */
    bool armed = !stable;
    btn_gesture_t g = { 0 };

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        bool now = pressed();
        TickType_t tick = xTaskGetTickCount();
        uint32_t ms = tick * portTICK_PERIOD_MS;
        if (now != candidate) {
            candidate = now;
            candidate_since = tick;
        } else if (candidate != stable && tick - candidate_since >= pdMS_TO_TICKS(DEBOUNCE_MS)) {
            stable = candidate;
            if (stable) {
                pressed_since = tick;
                act(btn_down(&g, ms));
            } else if (armed) {
                act(btn_up(&g, (tick - pressed_since) * portTICK_PERIOD_MS, ms));
            } else {
                armed = true;
            }
        }
        if (!stable) {
            act(btn_idle(&g, ms));
        }
        status_led_set_reset_pending(armed && stable &&
                                     (tick - pressed_since) * portTICK_PERIOD_MS >= BTN_RESET_HOLD_MS);
    }
}

esp_err_t button_start(void)
{
    const gpio_config_t c = {
        .pin_bit_mask = 1ULL << BOARD_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&c), TAG, "GPIO");
    ESP_RETURN_ON_FALSE(xTaskCreate(button_task, "button", 4096, NULL, 5, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "task");
    return ESP_OK;
}
