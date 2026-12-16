/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "effects.h"

#include <stdbool.h>
#include <string.h>

#include "esp_random.h"

#include "board.h"

static const char *const s_names[EFFECT_COUNT] = {
    [EFFECT_OFF] = "Off",         [EFFECT_RAINBOW] = "Rainbow", [EFFECT_CHASE] = "Chase",
    [EFFECT_BREATHE] = "Breathe", [EFFECT_STROBE] = "Strobe",   [EFFECT_SPARKLE] = "Sparkle",
    [EFFECT_WIPE] = "Wipe",       [EFFECT_THEATER] = "Theater", [EFFECT_FIRE] = "Fire",
    [EFFECT_BOUNCE] = "Bounce",   [EFFECT_CYCLE] = "Cycle",     [EFFECT_COMET] = "Comet",
    [EFFECT_CONFETTI] = "Confetti", [EFFECT_WAVES] = "Waves", [EFFECT_POLICE] = "Police",
    [EFFECT_TEST] = "RGB test",
};

/* Sparkle and Confetti: the current level of every pixel, decayed each frame. */
static uint8_t s_sparkle[BOARD_STRIP_COUNT][BOARD_MAX_LEDS_PER_STRIP];

/* xorshift32, for per-pixel noise. esp_random() busy-waits about 22 us per call
 * on the S3: one call per pixel overruns the frame and starves the idle task. */
static uint32_t s_rng = 1;

static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

const char *effects_name(effect_t effect)
{
    return (unsigned)effect < EFFECT_COUNT ? s_names[effect] : "Unknown";
}

void effects_reset(void)
{
    memset(s_sparkle, 0, sizeof(s_sparkle));
    s_rng = esp_random() | 1; /* never 0 */
}

/* hue 0..359, sat and val 0..255; the same mapping as led_strip_set_pixel_hsv. */
static void hsv(uint8_t px[4], uint32_t h, uint32_t s, uint32_t v)
{
    h %= 360;
    uint32_t rgb_max = v;
    uint32_t rgb_min = rgb_max * (255 - s) / 255;
    uint32_t i = h / 60;
    uint32_t diff = h % 60;
    uint32_t adj = (rgb_max - rgb_min) * diff / 60;
    uint32_t r, g, b;
    switch (i) {
    case 0:  r = rgb_max;       g = rgb_min + adj; b = rgb_min;       break;
    case 1:  r = rgb_max - adj; g = rgb_max;       b = rgb_min;       break;
    case 2:  r = rgb_min;       g = rgb_max;       b = rgb_min + adj; break;
    case 3:  r = rgb_min;       g = rgb_max - adj; b = rgb_max;       break;
    case 4:  r = rgb_min + adj; g = rgb_min;       b = rgb_max;       break;
    default: r = rgb_max;       g = rgb_min;       b = rgb_max - adj; break;
    }
    px[0] = (uint8_t)r;
    px[1] = (uint8_t)g;
    px[2] = (uint8_t)b;
    px[3] = 0;
}

void effects_render(effect_t effect, uint32_t frame, int strips, int count, int stride,
                    uint8_t (*out)[4])
{
    const uint8_t full = 255;
    for (int s = 0; s < strips; s++) {
        uint8_t (*px)[4] = out + s * stride;
        switch (effect) {
        case EFFECT_RAINBOW: {
            uint32_t base = (frame * 3u) % 360u;
            for (int i = 0; i < count; i++) {
                hsv(px[i], base + (uint32_t)i * 360u / (uint32_t)count, 255, full);
            }
            break;
        }
        case EFFECT_CHASE: {
            int head = (int)(frame % (uint32_t)count);
            uint32_t hue = frame * 4u + (uint32_t)s * 45u;
            for (int i = 0; i < count; i++) {
                int behind = (head - i + count) % count;
                uint8_t v = behind == 0 ? full : behind == 1 ? full / 3 : behind == 2 ? full / 10 : 0;
                hsv(px[i], hue, 255, v);
            }
            break;
        }
        case EFFECT_BREATHE: {
            const uint32_t period = 150; /* 3 s at 20 ms per frame */
            uint32_t t = frame % period;
            uint32_t tri = t < period / 2 ? t : period - t;
            uint8_t v = (uint8_t)(tri * full / (period / 2));
            for (int i = 0; i < count; i++) {
                hsv(px[i], 180, 255, v);
            }
            break;
        }
        case EFFECT_STROBE: {
            uint8_t v = ((frame / 5) % 2) == 0 ? full : 0; /* 100 ms on/off */
            for (int i = 0; i < count; i++) {
                px[i][0] = px[i][1] = px[i][2] = v;
                px[i][3] = 0;
            }
            break;
        }
        case EFFECT_SPARKLE:
            for (int i = 0; i < count; i++) {
                if ((rnd() & 0x1F) == 0) {
                    s_sparkle[s][i] = full;
                } else {
                    s_sparkle[s][i] = (uint8_t)(s_sparkle[s][i] * 7u / 8u);
                }
                px[i][0] = px[i][1] = px[i][2] = s_sparkle[s][i];
                px[i][3] = 0;
            }
            break;
        case EFFECT_WIPE: {
            uint32_t step = frame / 4;
            uint32_t cycle = (uint32_t)count + 3;
            int lit = (int)(step % cycle);
            if (lit > count) {
                lit = count;
            }
            uint32_t hue = (step / cycle) * 36u + (uint32_t)s * 20u;
            for (int i = 0; i < count; i++) {
                hsv(px[i], hue, 255, i < lit ? full : 0);
            }
            break;
        }
        case EFFECT_THEATER: {
            int offset = (int)((frame / 6) % 3);
            uint32_t hue = (frame / 6) * 10u + (uint32_t)s * 30u;
            for (int i = 0; i < count; i++) {
                hsv(px[i], hue, 255, (i % 3) == offset ? full : 0);
            }
            break;
        }
        case EFFECT_FIRE:
            for (int i = 0; i < count; i++) {
                uint32_t r = rnd();
                hsv(px[i], (r >> 8) % 25, 255, (uint8_t)(128 + (r % 128)));
            }
            break;
        case EFFECT_BOUNCE: {
            int head = 0;
            if (count > 1) {
                int span = count - 1;
                int pos = (int)((frame / 2) % (uint32_t)(2 * span));
                head = pos <= span ? pos : 2 * span - pos;
            }
            uint32_t hue = (frame / 2) * 5u + (uint32_t)s * 45u;
            for (int i = 0; i < count; i++) {
                int d = head > i ? head - i : i - head;
                hsv(px[i], hue, 255, d == 0 ? full : d == 1 ? full / 3 : 0);
            }
            break;
        }
        case EFFECT_CYCLE: {
            uint32_t hue = frame * 2u + (uint32_t)s * 20u;
            for (int i = 0; i < count; i++) {
                hsv(px[i], hue, 255, full);
            }
            break;
        }
        case EFFECT_COMET: {
            int tail = count / 6 < 3 ? 3 : count / 6 > 40 ? 40 : count / 6;
            int head = (int)(frame % (uint32_t)count);
            uint32_t hue = frame * 2u + (uint32_t)s * 45u;
            for (int i = 0; i < count; i++) {
                int behind = (head - i + count) % count;
                uint32_t left = behind < tail ? (uint32_t)(tail - behind) : 0;
                hsv(px[i], hue, 255, (uint8_t)(full * left * left / (uint32_t)(tail * tail)));
            }
            break;
        }
        case EFFECT_CONFETTI:
            for (int i = 0; i < count; i++) {
                if ((rnd() & 0x3F) == 0) {
                    s_sparkle[s][i] = full;
                } else {
                    s_sparkle[s][i] = (uint8_t)(s_sparkle[s][i] * 15u / 16u);
                }
                hsv(px[i], (uint32_t)i * 97u + (uint32_t)s * 53u + frame / 2u, 255, s_sparkle[s][i]);
            }
            break;
        case EFFECT_WAVES:
            for (int i = 0; i < count; i++) {
                uint32_t phase = ((uint32_t)i * 64u / 3u + frame * 6u) & 511u; /* 24 LEDs a wave */
                uint32_t tri = phase < 256 ? phase : 511 - phase;
                hsv(px[i], 190u + (uint32_t)s * 25u + tri / 8u, 255, (uint8_t)(tri * tri / 255u));
            }
            break;
        case EFFECT_POLICE: {
            uint32_t step = (frame / 4) % 12; /* 80 ms steps */
            bool red = step == 0 || step == 2, blue = step == 6 || step == 8;
            for (int i = 0; i < count; i++) {
                bool first = count == 1 ? step < 6 : i < count / 2; /* one LED: red, then blue */
                px[i][0] = first && red ? full : 0;
                px[i][1] = 0;
                px[i][2] = !first && blue ? full : 0;
                px[i][3] = 0;
            }
            break;
        }
        case EFFECT_TEST: {
            /* red, green, blue, W alone (dark on RGB strips), then R+G+B white: 1 s each */
            uint32_t c = (frame / 50) % 5;
            for (int i = 0; i < count; i++) {
                px[i][0] = c == 0 || c == 4 ? full : 0;
                px[i][1] = c == 1 || c == 4 ? full : 0;
                px[i][2] = c == 2 || c == 4 ? full : 0;
                px[i][3] = c == 3 ? full : 0;
            }
            break;
        }
        case EFFECT_OFF:
        default:
            memset(px, 0, (size_t)count * 4);
            break;
        }
    }
}
