/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * Station-mode HTTP API (JSON) and the control page. See README.md for the
 * endpoint list. Everything but /, /api/info, /api/status, /api/effects and
 * /api/login needs "Authorization: Bearer <token>" from /api/login.
 */
#pragma once

#include "esp_err.h"

esp_err_t http_api_start(void);
