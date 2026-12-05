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
esp_err_t sd_card_space(uint64_t *total, uint64_t *free_bytes);
/* Before a restart: flushes and unmounts. */
void sd_card_unmount(void);
