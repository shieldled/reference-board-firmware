/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Optional SSD1306 128x64 status display (I2C, address 0x3C or 0x3D). */
#pragma once

#include "esp_err.h"

/* ESP_ERR_NOT_FOUND when no panel answers; the firmware runs without it. */
esp_err_t oled_start(void);
