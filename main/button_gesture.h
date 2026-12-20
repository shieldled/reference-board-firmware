/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * The user button's gestures, from debounced presses and releases (times in
 * ms, from main/button.c's poll loop):
 *   short press (under BTN_SHORT_MAX_MS)  demo mode, once BTN_GAP_MS have
 *                                         passed with no second press
 *   two short presses, the second one     the login window (auth_throttle.h)
 *     down within BTN_GAP_MS of the
 *     first one's release
 *   hold of BTN_SHORT_MAX_MS or more      playback
 *   hold of BTN_RESET_HOLD_MS or more     factory reset
 * A hold counts alone: a short press just before it is dropped.
 * No ESP-IDF here: tools/button_gesture_check.c builds it on the host.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BTN_SHORT_MAX_MS  1000
#define BTN_RESET_HOLD_MS 5000
#define BTN_GAP_MS        400

typedef enum { BTN_NONE, BTN_DEMO, BTN_LOGIN, BTN_PLAY, BTN_RESET } btn_action_t;

/* All zero: nothing pending. */
typedef struct {
    bool     tap;    /* a short press waits for a second one */
    bool     second; /* the press now down came within BTN_GAP_MS of one */
    uint32_t tap_ms; /* when the waiting short press was released */
} btn_gesture_t;

/* The button went down at now_ms. */
static inline btn_action_t btn_down(btn_gesture_t *g, uint32_t now_ms)
{
    bool late = g->tap && now_ms - g->tap_ms >= BTN_GAP_MS;
    g->second = g->tap && !late;
    g->tap = false;
    return late ? BTN_DEMO : BTN_NONE;
}

/* The button came up at now_ms after held_ms down. */
static inline btn_action_t btn_up(btn_gesture_t *g, uint32_t held_ms, uint32_t now_ms)
{
    bool second = g->second;
    g->second = false;
    if (held_ms >= BTN_RESET_HOLD_MS) {
        return BTN_RESET;
    }
    if (held_ms >= BTN_SHORT_MAX_MS) {
        return BTN_PLAY;
    }
    if (second) {
        return BTN_LOGIN;
    }
    g->tap = true;
    g->tap_ms = now_ms;
    return BTN_NONE;
}

/* Each poll while the button is up. */
static inline btn_action_t btn_idle(btn_gesture_t *g, uint32_t now_ms)
{
    if (g->tap && now_ms - g->tap_ms >= BTN_GAP_MS) {
        g->tap = false;
        return BTN_DEMO;
    }
    return BTN_NONE;
}
