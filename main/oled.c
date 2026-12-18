/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "oled.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include "board.h"
#include "config.h"
#include "font5x7.h"
#include "leds.h"
#include "net.h"
#include "sn_server.h"

static const char *TAG = "oled";

#define OLED_I2C_PORT   I2C_NUM_0
#define OLED_I2C_HZ     400000
#define OLED_ADDR_A     0x3C
#define OLED_ADDR_B     0x3D
#define OLED_WIDTH      128
#define OLED_HEIGHT     64
#define OLED_PAGES      (OLED_HEIGHT / 8)
#define CHAR_W          6
#define CHAR_H          8
#define TEXT_COLS       (OLED_WIDTH / CHAR_W)
#define TEXT_ROWS       (OLED_HEIGHT / CHAR_H)
#define REFRESH_MS      500

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static uint8_t s_fb[OLED_WIDTH * OLED_PAGES];

/* --- framebuffer --------------------------------------------------------- */

static void fb_clear(void)
{
    memset(s_fb, 0, sizeof(s_fb));
}

static void fb_set_pixel(int x, int y)
{
    if (x < 0 || x >= OLED_WIDTH || y < 0 || y >= OLED_HEIGHT) {
        return;
    }
    s_fb[(y / 8) * OLED_WIDTH + x] |= (uint8_t)(1u << (y & 7));
}

static void fb_draw_char(int x, int y, char c)
{
    if (c < FONT5X7_FIRST_CHAR || c > FONT5X7_LAST_CHAR) {
        c = '?';
    }
    const uint8_t *glyph = font5x7[c - FONT5X7_FIRST_CHAR];

    for (int col = 0; col < 5; col++) {
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; row++) {
            if (bits & (1u << row)) {
                fb_set_pixel(x + col, y + row);
            }
        }
    }
}

static void fb_draw_text(int x, int y, const char *text)
{
    while (*text != '\0') {
        fb_draw_char(x, y, *text++);
        x += CHAR_W;
        if (x + 5 > OLED_WIDTH) {
            break;
        }
    }
}

/* --- I2C / panel --------------------------------------------------------- */

static esp_err_t oled_cmd_list(const uint8_t *cmds, size_t len)
{
    uint8_t buf[32];
    if (len + 1 > sizeof(buf)) {
        return ESP_ERR_INVALID_SIZE;
    }
    buf[0] = 0x00; /* control byte: command stream */
    memcpy(&buf[1], cmds, len);
    return i2c_master_transmit(s_dev, buf, len + 1, 100);
}

static esp_err_t oled_flush(void)
{
    /* Horizontal addressing: columns 0..127, pages 0..N. */
    const uint8_t window[] = {
        0x21, 0x00, OLED_WIDTH - 1,
        0x22, 0x00, OLED_PAGES - 1,
    };
    ESP_RETURN_ON_ERROR(oled_cmd_list(window, sizeof(window)), TAG, "Window command failed");

    uint8_t buf[1 + 32];
    buf[0] = 0x40; /* control byte: data stream */

    size_t offset = 0;
    while (offset < sizeof(s_fb)) {
        size_t chunk = sizeof(s_fb) - offset;
        if (chunk > 32) {
            chunk = 32;
        }
        memcpy(&buf[1], s_fb + offset, chunk);
        ESP_RETURN_ON_ERROR(i2c_master_transmit(s_dev, buf, chunk + 1, 100), TAG, "Frame write failed");
        offset += chunk;
    }
    return ESP_OK;
}

static esp_err_t panel_init(void)
{
    const uint8_t init_cmds[] = {
        0xAE,                              /* display off */
        0xD5, 0x80,                        /* clock divide / oscillator */
        0xA8, OLED_HEIGHT == 32 ? 0x1F : 0x3F, /* multiplex ratio */
        0xD3, 0x00,                        /* display offset */
        0x40,                              /* start line 0 */
        0x8D, 0x14,                        /* charge pump on */
        0x20, 0x00,                        /* horizontal addressing mode */
        0xA1,                              /* segment remap */
        0xC8,                              /* COM scan direction remapped */
        0xDA, OLED_HEIGHT == 32 ? 0x02 : 0x12, /* COM pins config */
        0x81, 0xCF,                        /* contrast */
        0xD9, 0xF1,                        /* pre-charge period */
        0xDB, 0x40,                        /* VCOMH deselect level */
        0xA4,                              /* display follows RAM */
        0xA6,                              /* normal (not inverted) */
        0xAF,                              /* display on */
    };
    return oled_cmd_list(init_cmds, sizeof(init_cmds));
}

/* --- status page ----------------------------------------------------------- */

static void line(int row, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void line(int row, const char *fmt, ...)
{
    char buf[TEXT_COLS + 1];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fb_draw_text(0, row * CHAR_H, buf);
}

static void render(uint32_t fps)
{
    fb_clear();
    esp_netif_ip_info_t ip;
    bool have_ip = net_get_ip(&ip);
    net_state_t st = net_get_state();
    line(0, "ShieldLED S3");
    if (st == NET_STATE_PROVISIONING) {
        line(1, "SETUP MODE");
        line(3, "Wi-Fi: %s", net_ap_ssid());
#if CONFIG_FW_PROV_AP_OPEN
        line(4, "Pass: (open)");
#else
        line(4, "Pass: %s", config_ap_password());
#endif
        if (have_ip) {
            line(6, "http://" IPSTR, IP2STR(&ip.ip));
        }
    } else {
        fw_settings_t s;
        config_get(&s);
        sn_server_info_t sn;
        sn_server_get_info(&sn);
        leds_state_t l;
        leds_get_state(&l);
        line(1, "%s", s.label);
        line(2, "%s %s",
             st == NET_STATE_ONLINE ? "Online" : st == NET_STATE_CONNECTING ? "Connecting" : "Wi-Fi off",
             net_ssid());
        if (have_ip) {
            line(3, IPSTR ":%u", IP2STR(&ip.ip), sn.port);
        }
        if (sn.client) {
            line(4, "Client: %lu fps", (unsigned long)fps);
        } else {
            line(4, "Client: none");
        }
        line(5, "4x%u %s br %u", l.leds, l.rgbw ? "RGBW" : "RGB", l.brightness);
        if (l.playback) {
            line(6, "Play: on");
        } else {
            line(6, "Demo: %s", l.demo ? effects_name(l.effect) : "off");
        }
        if (!l.output_enabled) {
            line(7, "Output disabled");
        }
    }
    oled_flush();
}

static void display_task(void *arg)
{
    (void)arg;
    uint64_t last_frames = 0;
    TickType_t last = xTaskGetTickCount();
    uint32_t fps = 0;
    for (;;) {
        sn_server_info_t sn;
        sn_server_get_info(&sn);
        TickType_t now = xTaskGetTickCount();
        uint32_t dt = (now - last) * portTICK_PERIOD_MS;
        if (dt >= 1000) {
            fps = (uint32_t)((sn.frames - last_frames) * 1000 / dt);
            last_frames = sn.frames;
            last = now;
        }
        render(fps);
        vTaskDelay(pdMS_TO_TICKS(REFRESH_MS));
    }
}

esp_err_t oled_start(void)
{
    const i2c_master_bus_config_t bus_config = {
        .i2c_port = OLED_I2C_PORT,
        .sda_io_num = BOARD_I2C_SDA_GPIO,
        .scl_io_num = BOARD_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &s_bus), TAG, "I2C bus");
    uint16_t addr;
    if (i2c_master_probe(s_bus, OLED_ADDR_A, 100) == ESP_OK) {
        addr = OLED_ADDR_A;
    } else if (i2c_master_probe(s_bus, OLED_ADDR_B, 100) == ESP_OK) {
        addr = OLED_ADDR_B;
    } else {
        i2c_del_master_bus(s_bus);
        s_bus = NULL;
        return ESP_ERR_NOT_FOUND;
    }
    const i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = OLED_I2C_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_bus, &dev_config, &s_dev), TAG, "I2C device");
    ESP_RETURN_ON_ERROR(panel_init(), TAG, "panel init");
    ESP_RETURN_ON_FALSE(xTaskCreate(display_task, "oled", 4096, NULL, 2, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "task");
    ESP_LOGI(TAG, "SSD1306 at 0x%02X", addr);
    return ESP_OK;
}
