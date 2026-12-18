/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * LED engine: four outputs, WS2812B (RGB, up to 1024 LEDs each) or SK6812
 * (RGBW, up to 768 each), sent in parallel by the LCD_CAM peripheral over GDMA.
 *
 * Three sources. PIXEL: the frame buffer ShieldNet PIXEL_FRAMEs write into, shown
 * on arrival. DEMO: the effects in effects.c. PLAYBACK: a .slr recording from
 * the SD card (slr_play.c), written into the same frame buffer. Demo and
 * playback are switched by the user (button, HTTP API, boot autoplay) and each
 * turns the other off. Only slr_play.c may call leds_set_playback(true).
 * Neither setter may be called before leds_start or with the frame buffer lock
 * held; both may be called with the config lock held (lock order: config lock,
 * then the frame buffer lock).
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
    bool     playback;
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
/* The LED count and type together, read under the frame buffer lock: never one
 * layout's count with another's type. For a reader that needs both. */
void leds_get_geometry(uint16_t *leds, bool *rgbw);
uint8_t leds_get_brightness(void);
bool leds_get_output_enabled(void);
bool leds_get_demo(void);
bool leds_get_playback(void);
uint64_t leds_get_refreshes(void);
uint32_t leds_get_refresh_errors(void);

/* LED type and LEDs per output (clamped to the type's maximum). Clears the
 * frame buffer: pixels are placed by the new geometry from now on. */
void leds_set_layout(bool rgbw, uint16_t leds);
void leds_set_brightness(uint8_t brightness);
void leds_set_output_enabled(bool enabled);
void leds_set_demo(bool on);
/* Turning it on saves and clears the controller's pixels, turns demo off. Turning
 * it off (or demo on) puts the controller's pixels back. */
void leds_set_playback(bool on);
void leds_set_effect(effect_t effect, uint8_t speed);

/* A PIXEL_FRAME: num_pixels pixels of R,G,B,W in strip-major order (pixel i is
 * LED i % leds of strip i / leds). W is sent only to RGBW strips. Pixels after
 * the frame keep their value. False if the frame does not fit, or if demo or
 * playback is on (both checked under the lock). */
bool leds_publish(const uint8_t *pixels, int num_pixels);

typedef enum { LEDS_PB_OK, LEDS_PB_OFF, LEDS_PB_LAYOUT } leds_pb_t;
/* Publishes only while playback is on and the layout is still leds/rgbw, both
 * checked under the lock. */
leds_pb_t leds_publish_playback(const uint8_t *pixels, int num_pixels, uint16_t leds, bool rgbw);
