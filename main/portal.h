/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * Provisioning captive portal, served on the access point: one form takes the
 * Wi-Fi credentials, the ShieldNet PSK (turned into k_dev at once and wiped),
 * a label and the admin password, then the board restarts as a station.
 */
#pragma once

#include "esp_err.h"

esp_err_t portal_start(void);
