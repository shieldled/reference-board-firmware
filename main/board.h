/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * ESP32-S3-WROOM-1 reference board: every pin the firmware uses.
 * GPIO33-37 are the module's octal PSRAM and are not used.
 */
#pragma once

#include "driver/gpio.h"

/* Status LED, active high. */
#define BOARD_STATUS_LED_GPIO   GPIO_NUM_5

/* USR_BTN, active low, external pull-up. */
#define BOARD_BUTTON_GPIO       GPIO_NUM_4

/* Four WS2812B (RGB) or SK6812 (RGBW) outputs, driven in parallel by the
 * LCD_CAM peripheral over GDMA (8-bit i80 bus, lanes 0-3). The two limits give
 * the same bit count per output: 1024 x 24 = 768 x 32. */
#define BOARD_STRIP_COUNT       4
#define BOARD_STRIP_GPIOS       { GPIO_NUM_9, GPIO_NUM_10, GPIO_NUM_11, GPIO_NUM_12 }
#define BOARD_MAX_LEDS_RGB      1024
#define BOARD_MAX_LEDS_RGBW     768
#define BOARD_MAX_LEDS_PER_STRIP BOARD_MAX_LEDS_RGB /* buffer stride */

/* The i80 driver insists on a GPIO for every data line, D/C and WR. The four
 * unused data lines, D/C and WR are all given this one pin, which is released
 * (reset to an input) as soon as the bus exists, so none of those signals
 * leaves the chip. Pick a pin nothing is connected to. */
#define BOARD_LCD_SPARE_GPIO    GPIO_NUM_21

/* WS2812 level-shifter output enable, active low, external pull-up. */
#define BOARD_LED_OE_GPIO       GPIO_NUM_13

/* microSD: SD_VDD P-MOSFET gate (active low), card detect (active low),
 * 4-bit SDMMC. */
#define BOARD_SD_PWR_EN_GPIO    GPIO_NUM_14
#define BOARD_SD_CD_GPIO        GPIO_NUM_1
#define BOARD_SD_CLK_GPIO       GPIO_NUM_40
#define BOARD_SD_CMD_GPIO       GPIO_NUM_41
#define BOARD_SD_D0_GPIO        GPIO_NUM_39
#define BOARD_SD_D1_GPIO        GPIO_NUM_38
#define BOARD_SD_D2_GPIO        GPIO_NUM_2
#define BOARD_SD_D3_GPIO        GPIO_NUM_42

/* SSD1306 OLED on I2C. */
#define BOARD_I2C_SCL_GPIO      GPIO_NUM_17
#define BOARD_I2C_SDA_GPIO      GPIO_NUM_18
