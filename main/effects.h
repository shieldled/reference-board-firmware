/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * Demo effects, rendered into an RGB buffer at full brightness; the LED
 * engine applies the global brightness.
 */
#pragma once

#include <stdint.h>

typedef enum {
    EFFECT_OFF = 0,
    EFFECT_RAINBOW,
    EFFECT_CHASE,
    EFFECT_BREATHE,
    EFFECT_STROBE,
    EFFECT_SPARKLE,
    EFFECT_WIPE,
    EFFECT_THEATER,
    EFFECT_FIRE,
    EFFECT_BOUNCE,
    EFFECT_CYCLE,
    EFFECT_COMET,
    EFFECT_CONFETTI,
    EFFECT_WAVES,
    EFFECT_POLICE,
    EFFECT_TEST,
    EFFECT_COUNT,
} effect_t;

#define EFFECT_FRAME_MS   20   /* at 100 % speed */
#define EFFECT_SPEED_MIN  20
#define EFFECT_SPEED_MAX  200

const char *effects_name(effect_t effect);

/* Renders frame `frame` of `effect` for `strips` strips of `count` LEDs into
 * out[strip * stride + led] as R,G,B,W (W is 0 except in RGB test). Call effects_reset when
 * the effect or the count changes (it clears the sparkle state). */
void effects_render(effect_t effect, uint32_t frame, int strips, int count, int stride,
                    uint8_t (*out)[4]);
void effects_reset(void);
