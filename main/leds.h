/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * LED engine: four outputs, WS2812B (RGB, up to 1024 LEDs each) or SK6812
 * (RGBW, up to 768 each), sent in parallel by the LCD_CAM peripheral over GDMA.
 *
 * Two sources. PIXEL: the frame buffer ShieldNet PIXEL_FRAMEs write into, shown
 * on arrival. DEMO: the effects in effects.c. Demo mode is switched only by the
 * user (button or HTTP API), never automatically.
 *
 * Every setter here changes the live state only; persisting is the caller's.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "effects.h"

typedef struct {
    uint16_t leds;
    bool     rgbw;
    uint8_t  brightness;
    bool     output_enabled;
    bool     demo;
    effect_t effect;
    uint8_t  speed;
    uint64_t refreshes;      /* frames sent to the strips */
    uint32_t refresh_errors;
} leds_state_t;

esp_err_t leds_start(uint16_t leds, bool rgbw, uint8_t brightness, bool demo, effect_t effect,
                     uint8_t speed);

void leds_get_state(leds_state_t *out);
uint16_t leds_get_count(void);
bool leds_get_rgbw(void);
uint8_t leds_get_brightness(void);
bool leds_get_output_enabled(void);
bool leds_get_demo(void);
uint64_t leds_get_refreshes(void);
uint32_t leds_get_refresh_errors(void);

/* LED type and LEDs per output (clamped to the type's maximum). Clears the
 * frame buffer: pixels are placed by the new geometry from now on. */
void leds_set_layout(bool rgbw, uint16_t leds);
void leds_set_brightness(uint8_t brightness);
void leds_set_output_enabled(bool enabled);
void leds_set_demo(bool on);
void leds_set_effect(effect_t effect, uint8_t speed);

/* A PIXEL_FRAME: num_pixels pixels of R,G,B,W in strip-major order (pixel i is
 * LED i % leds of strip i / leds). W is sent only to RGBW strips. Pixels after
 * the frame keep their value. False if the frame does not fit. */
bool leds_publish(const uint8_t *pixels, int num_pixels);
