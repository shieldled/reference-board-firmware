/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* microSD over 4-bit SDMMC (1-bit fallback), mounted at SD_MOUNT_POINT. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define SD_MOUNT_POINT "/sdcard"

/* Powers and mounts the card when card detect says one is present;
 * ESP_ERR_NOT_FOUND (and SD_VDD off) when not. */
esp_err_t sd_card_init(void);
bool sd_card_is_mounted(void);
/* Every FatFs call outside the player and recorder tasks (and slr_rec_start,
 * which holds the recorder lock slr_rec_stop takes) sits between a true
 * sd_card_acquire() and sd_card_release(); sd_card_unmount waits for them.
 * Never blocks. False when the card is not mounted or an unmount has begun.
 * Never call sd_card_unmount while holding one: it would wait on itself. */
bool sd_card_acquire(void);
void sd_card_release(void);
esp_err_t sd_card_space(uint64_t *total, uint64_t *free_bytes);
/* Before a restart: flushes and unmounts. */
void sd_card_unmount(void);
