/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Plays .slr recordings (docs/slr-format.md) from the SD card on the LED
 * strips, with their recorded timing: the third LED source (leds.h). One task
 * ("slr_play") owns the playback file, the LED source and the status; the
 * functions below send it a command and wait for the answer (5 s at most).
 *
 * Caller rules: never call slr_play_* (except slr_play_get) from the player
 * task, from inside a config_update callback, or while holding
 * slr_files_lock, the LED frame buffer lock or the config lock: START and the
 * end of a show take all three. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct { uint8_t strips; bool rgbw; uint16_t leds; } slr_layout_t;

typedef struct {
    bool     on;
    char     file[65];     /* name, not path; "" when none */
    bool     loop;
    uint32_t frames;       /* published since start */
    uint32_t loops;        /* completed passes */
    char     reason[24];   /* why it ended or why the last start failed: "stopped", "finished",
                              "demo", "layout changed", "read error", "no such file",
                              "layout mismatch", "recording", "not playable",
                              "no memory", "no SD card"; "" while on */
} slr_play_status_t;

/* Needs slr_files_init(), a mounted card and leds_start(). Call once. */
esp_err_t slr_play_init(void);

/* ESP_ERR_NOT_SUPPORTED not initialised; ESP_ERR_INVALID_ARG bad name;
 * ESP_ERR_NOT_FOUND no card or no such file; ESP_ERR_INVALID_STATE recording;
 * ESP_ERR_INVALID_SIZE file layout != strips (then *got, when not NULL, is the
 * file's layout); ESP_ERR_INVALID_RESPONSE not a .slr file or no FRAME in it;
 * ESP_ERR_NO_MEM no buffer for the payload;
 * ESP_ERR_TIMEOUT no answer within 5 s (the START may still happen later).
 * Playing another file stops the current one first; a failed start leaves the
 * current show playing. Turns demo off and the LED output on. */
esp_err_t slr_play_start(const char *name, bool loop, slr_layout_t *got);

/* true once the file is closed; false on timeout. Exception: reason "demo"
 * while demo is off (a START after the demo request already won) replies true
 * and playback goes on. */
bool slr_play_stop_reason(const char *reason);
bool slr_play_stop(void);                       /* slr_play_stop_reason("stopped") */

void slr_play_get(slr_play_status_t *out);

/* Button: stop if playing; else play (loop) the autoplay file if it is set
 * and exists, else the last *.slr in the card root by strcmp order. */
void slr_play_toggle_default(void);

/* True: skip autoplay at boot, because 3 consecutive crash or brownout resets
 * happened while a show was playing. Valid after slr_play_init. */
bool slr_play_crash_guard(void);
