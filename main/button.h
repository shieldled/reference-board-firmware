/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * USR_BTN (GPIO4, active low):
 *   short press (< 1 s)   toggle demo mode (saved)
 *   hold 5 s, release     factory reset and restart
 */
#pragma once

#include "esp_err.h"

esp_err_t button_start(void);
