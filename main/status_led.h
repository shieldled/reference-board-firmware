/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * GPIO5 status LED patterns:
 *   provisioning   fast blink (4 Hz)
 *   connecting     blink (1 Hz)
 *   online         short flash every 2 s
 *   client         on, with a short dark blip every 2 s
 *   login window   two short flashes every second while it is open
 *   factory reset  very fast flicker while the button is held past 5 s
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

esp_err_t status_led_start(void);
void status_led_set_reset_pending(bool pending);
