/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Records the pixel frames the controller sends to a .slr file on the SD card
 * (docs/slr-format.md). slr_rec_push never blocks the ShieldNet agent task: a
 * writer task does all the file I/O. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    bool     on;
    char     file[65];      /* name only, "" when none yet */
    uint32_t frames;        /* appended; once ended, those wholly written, or fewer after a write error */
    uint32_t dropped;       /* not recorded: no free slot */
    uint32_t discarded;     /* reached the writer for no open file or an older recording */
    uint32_t offered;       /* pushes past the s_on check (reset at start) */
    uint32_t free_slots;    /* slots free now (all of them when idle) */
    uint32_t max_write_ms;  /* slowest write()/fsync() of this recording */
    uint64_t bytes;         /* appended (ahead of the file until the next sync);
                               once ended, those write() took */
    char     reason[24];    /* why the last recording ended: "stopped", "write error",
                               "size limit", "layout changed"; "" while on */
} slr_rec_status_t;

/* Creates the queues and locks; needs slr_files_init() first. Call once, with
 * a mounted card. */
esp_err_t slr_rec_init(void);

/* name NULL or "": the lowest unused rec0001.slr .. rec9999.slr.
 * ESP_ERR_INVALID_STATE: a recording (or playback) is active, or the previous
 *   recording is still stopping;
 * ESP_ERR_NOT_SUPPORTED: recording unavailable (init failed or skipped);
 * ESP_ERR_NOT_FOUND: no card;
 * ESP_ERR_INVALID_ARG: bad name;
 * ESP_ERR_NOT_FINISHED: file exists or in use, or no free automatic name;
 * ESP_ERR_NOT_ALLOWED: an interrupted upload replace is not settled
 *   (sd_replace_pending); the next upload, delete or restart retries it;
 * ESP_ERR_NO_MEM: not enough internal RAM to record safely;
 * ESP_FAIL: cannot create or hand over the file.
 * Caller rules: never call slr_rec_stop while holding slr_files_lock (the
 * writer needs that lock to finish; it configASSERTs this). sd_card_unmount
 * calls slr_rec_stop itself. */
esp_err_t slr_rec_start(const char *name);

/* Returns true once the recording's file is closed (END written unless it
 * ended on a write error), or at once when nothing is recording; false on a
 * 5 s timeout. */
bool slr_rec_stop_reason(const char *reason);
bool slr_rec_stop(void);                 /* slr_rec_stop_reason("stopped") */

/* Agent task, never blocks. */
void slr_rec_push(const uint8_t *pixels, int num_pixels);

void slr_rec_get(slr_rec_status_t *out);
