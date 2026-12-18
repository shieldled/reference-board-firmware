/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * Output path. The ESP32-S3's RMT has DMA on TX channel 3 only, so the four
 * outputs go through the LCD_CAM peripheral as an 8-bit i80 bus instead: one
 * GDMA transfer drives all four lines in parallel, lane n = output n.
 *
 * Encoding: 4 bus cycles per WS281x bit at 3.2 MHz (312.5 ns per cycle, 1.25 us
 * per bit, 800 kHz):
 *     0 -> 1000   T0H 312 ns, T0L 938 ns
 *     1 -> 1100   T1H 625 ns, T1L 625 ns
 * which is within both the WS2812B and the SK6812 timing. Each bit is 4 bytes;
 * byte 0 is 0x0F (all lanes high), byte 1 is the lanes whose bit is 1, bytes 2-3
 * are 0. The template (bytes 0, 2, 3) is written once per layout; a frame only
 * rewrites byte 1 of every bit. 300 us of zeros at the end latch the strips.
 *
 * A full frame is 1024 x 24 = 768 x 32 = 24576 bits per output: 98 KiB of DMA
 * buffer and 30.7 ms on the wire (about 32 frames/s at full length). By default
 * two buffers in PSRAM let the next frame be encoded during a transfer;
 * CONFIG_FW_LED_DMA_INTERNAL uses one in internal RAM instead (see Kconfig).
 */
#include "leds.h"

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_io_i80.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"

#include "sdkconfig.h"

#include "board.h"
#include "leds_tail.h"

static const char *TAG = "leds";

#define STRIPS          BOARD_STRIP_COUNT
#define STRIDE          BOARD_MAX_LEDS_PER_STRIP
#define PCLK_HZ         3200000
#define SLOTS_PER_BIT   4
#define RESET_BYTES     ((300 * PCLK_HZ) / 1000000)  /* 300 us low: latch */
#define BITS_MAX        (BOARD_MAX_LEDS_RGB * 24)
#define BUF_ALIGN       64
#define ALIGN_UP(x)     (((x) + BUF_ALIGN - 1) & ~(size_t)(BUF_ALIGN - 1))
#define BUF_MAX         ALIGN_UP((size_t)BITS_MAX * SLOTS_PER_BIT + RESET_BYTES)
#define IDLE_REFRESH_MS 1000
#if CONFIG_FW_LED_DMA_INTERNAL
#define NBUF 1
#else
#define NBUF 2
#endif

_Static_assert(BOARD_MAX_LEDS_RGB * 24 == BOARD_MAX_LEDS_RGBW * 32,
               "both LED types fill the same DMA buffer");
_Static_assert(STRIPS <= 8, "one i80 lane per output");

static const gpio_num_t s_gpios[STRIPS] = BOARD_STRIP_GPIOS;
static esp_lcd_panel_io_handle_t s_io;
/* Free DMA buffers: taken before encoding, given by the transfer-done ISR.
 * Transfers complete in order, so the buffers are used round robin. */
static SemaphoreHandle_t s_dma_free;
static uint8_t *s_bufs[NBUF];
static uint32_t s_buf_layout[NBUF];    /* send_bits each buffer's template is for */
static uint8_t *s_dma;                 /* the buffer being encoded */
static TaskHandle_t s_task;

/* The PIXEL source, guarded by s_fb_lock. R,G,B,W per pixel, strip-major with
 * a fixed stride. */
static SemaphoreHandle_t s_fb_lock;
static uint8_t (*s_fb)[4];
/* The controller's pixels, saved while playback owns s_fb. s_fb_lock. */
static uint8_t (*s_fb_saved)[4];
/* What the render task sends, before brightness. Render task only. */
static uint8_t (*s_out)[4];

static volatile uint16_t s_leds;
static volatile bool s_rgbw;
static volatile uint8_t s_brightness;
static volatile bool s_output = true;
static volatile bool s_demo;
static volatile bool s_playback;
static volatile uint8_t s_effect;
static volatile uint8_t s_speed;
static volatile uint32_t s_refresh_errors;

/* Transfers in flight, oldest first, for the done ISR to check that each took
 * at least its time on the wire. A shorter one means esp_lcd took a "transfer
 * done" while the DMA still held the chain: its next mount fails ("lli full",
 * logged by gdma-link) and the driver restarts the old chain, so a frame is
 * lost or torn without tx_color seeing an error. Counted as a refresh error. */
#define TX_RING 4                       /* > trans_queue_depth */
static int64_t s_tx_queued[TX_RING];    /* esp_timer time it was queued */
static uint32_t s_tx_min_us[TX_RING];   /* its time on the wire, minus 10 % */
static volatile uint32_t s_tx_head, s_tx_tail;
static int64_t s_last_done;
static volatile uint32_t s_early_done;
static portMUX_TYPE s_count_mux = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_refreshes;

static void wake(void)
{
    if (s_task != NULL) {
        xTaskNotifyGive(s_task);
    }
}

static void oe_set(bool enabled)
{
    gpio_set_level(BOARD_LED_OE_GPIO, enabled ? 0 : 1); /* active low */
}

static uint16_t max_leds(bool rgbw)
{
    return rgbw ? BOARD_MAX_LEDS_RGBW : BOARD_MAX_LEDS_RGB;
}

static bool IRAM_ATTR on_trans_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e,
                                    void *ctx)
{
    (void)io; (void)e; (void)ctx;
    if (s_tx_tail != s_tx_head) {
        const uint32_t i = s_tx_tail % TX_RING;
        const int64_t now = esp_timer_get_time();
        /* It started no earlier than this, so the measured time is an upper bound. */
        const int64_t start = s_tx_queued[i] > s_last_done ? s_tx_queued[i] : s_last_done;
        if (now - start < s_tx_min_us[i]) {
            s_early_done++;
        }
        s_last_done = now;
        s_tx_tail++;
    }
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_dma_free, &woken);
    return woken == pdTRUE;
}

/* The buffer's fixed bytes for nbits bits, and zeros (the latch) after them. */
static void write_template(size_t nbits)
{
    memset(s_dma, 0, BUF_MAX);
    for (size_t k = 0; k < nbits; k++) {
        s_dma[k * SLOTS_PER_BIT] = (1u << STRIPS) - 1;
    }
}

/* Byte 1 of every bit, wire order G,R,B(,W), MSB first. */
static void encode(uint16_t leds, bool rgbw, uint8_t brightness, bool dark)
{
    static const uint8_t order_rgb[3] = { 1, 0, 2 };
    static const uint8_t order_rgbw[4] = { 1, 0, 2, 3 };
    const uint8_t *order = rgbw ? order_rgbw : order_rgb;
    const int bpp = rgbw ? 4 : 3;
    const uint32_t scale = dark ? 0 : (uint32_t)brightness + 1;
    uint8_t *p = s_dma + 1;
    for (int i = 0; i < leds; i++) {
        for (int c = 0; c < bpp; c++) {
            const int ch = order[c];
            uint32_t v[STRIPS];
            for (int s = 0; s < STRIPS; s++) {
                v[s] = (s_out[s * STRIDE + i][ch] * scale) >> 8;
            }
            for (int b = 7; b >= 0; b--) {
                uint8_t m = 0;
                for (int s = 0; s < STRIPS; s++) {
                    m |= ((v[s] >> b) & 1u) << s;
                }
                *p = m;
                p += SLOTS_PER_BIT;
            }
        }
    }
}

static void render_task(void *arg)
{
    (void)arg;
    uint32_t frame = 0;
    int last_effect = -1;
    uint16_t last_leds = 0;
    int next_buf = 0;
    bool oe = false;
    uint32_t early_seen = 0;
    leds_tail_t tail = leds_tail_boot(BITS_MAX); /* after a restart the strips may show any length */
    TickType_t next = xTaskGetTickCount();

    for (;;) {
        if (s_demo) {
            uint32_t frame_ms = (EFFECT_FRAME_MS * 100u) / (s_speed ? s_speed : 100);
            next += pdMS_TO_TICKS(frame_ms);
            TickType_t now = xTaskGetTickCount();
            if ((int32_t)(next - now) > 0) {
                ulTaskNotifyTake(pdTRUE, next - now);
            } else {
                next = now;
            }
        } else {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(IDLE_REFRESH_MS));
            next = xTaskGetTickCount();
        }

        const bool demo = s_demo, output = s_output;
        uint16_t leds;
        bool rgbw;
        xSemaphoreTake(s_fb_lock, portMAX_DELAY);
        leds = s_leds;
        rgbw = s_rgbw;
        if (!demo) {
            memcpy(s_out, s_fb, (size_t)STRIPS * STRIDE * 4);
        }
        xSemaphoreGive(s_fb_lock);
        if (demo) {
            int effect = s_effect;
            if (effect != last_effect || leds != last_leds) {
                effects_reset();
                last_effect = effect;
            }
            effects_render((effect_t)effect, frame++, STRIPS, leds, STRIDE, s_out);
        } else {
            last_effect = -1;
        }

        last_leds = leds;

        /* A buffer is the DMA's until its transfer is done. */
        xSemaphoreTake(s_dma_free, portMAX_DELAY);
        s_dma = s_bufs[next_buf];
        const size_t nbits = (size_t)leds * (rgbw ? 32 : 24);
        const bool reach = output || oe; /* OE enabled for this frame: it reaches the strips */
        const size_t send_bits = leds_tail_send_bits(&tail, nbits, reach);
        if (leds_tail_retemplate(s_buf_layout[next_buf], send_bits, nbits)) {
            write_template(send_bits);
            s_buf_layout[next_buf] = (uint32_t)send_bits;
        }
        /* Disabled output: send black, then release OE. The LEDs latch, so
         * releasing OE alone would leave them lit. */
        if (output && !oe) {
            oe_set(true);
            oe = true;
        }
        encode(leds, rgbw, s_brightness, !output);
        size_t len = ALIGN_UP(send_bits * SLOTS_PER_BIT + RESET_BYTES);
        const uint32_t slot = s_tx_head % TX_RING;
        s_tx_queued[slot] = esp_timer_get_time();
        s_tx_min_us[slot] = (uint32_t)(((uint64_t)len * 1000000u / PCLK_HZ) * 9 / 10);
        s_tx_head++;
        const bool sent = esp_lcd_panel_io_tx_color(s_io, -1, s_dma, len) == ESP_OK;
        leds_tail_after(&tail, nbits, sent && oe); /* with OE released the strips see nothing */
        if (!sent) {
            s_tx_head--;
            s_refresh_errors++;
            xSemaphoreGive(s_dma_free);
            continue;
        }
        next_buf = (next_buf + 1) % NBUF;
        if (s_early_done != early_seen) {
            early_seen = s_early_done;
            ESP_LOGW(TAG, "LED transfer finished early (%" PRIu32 " so far): a frame was lost or torn",
                     early_seen);
        }
        taskENTER_CRITICAL(&s_count_mux);
        s_refreshes++;
        taskEXIT_CRITICAL(&s_count_mux);
        if (!output && oe) {
            for (int i = 0; i < NBUF; i++) { /* every transfer, the black one last, is out */
                xSemaphoreTake(s_dma_free, portMAX_DELAY);
            }
            for (int i = 0; i < NBUF; i++) {
                xSemaphoreGive(s_dma_free);
            }
            oe_set(false);
            oe = false;
        }
    }
}

static void *alloc_prefer_psram(size_t size)
{
    return heap_caps_calloc_prefer(1, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static esp_err_t bus_init(void)
{
    esp_lcd_i80_bus_handle_t bus;
    esp_lcd_i80_bus_config_t bus_cfg = {
        .dc_gpio_num = BOARD_LCD_SPARE_GPIO,
        .wr_gpio_num = BOARD_LCD_SPARE_GPIO,
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .bus_width = 8,
        .max_transfer_bytes = BUF_MAX,
        .dma_burst_size = 64,
    };
    for (int i = 0; i < 8; i++) {
        bus_cfg.data_gpio_nums[i] = i < STRIPS ? s_gpios[i] : BOARD_LCD_SPARE_GPIO;
    }
    ESP_RETURN_ON_ERROR(esp_lcd_new_i80_bus(&bus_cfg, &bus), TAG, "i80 bus");
    /* D4-D7, D/C and WR all landed on the spare pin; release it. */
    gpio_reset_pin(BOARD_LCD_SPARE_GPIO);

    const esp_lcd_panel_io_i80_config_t io_cfg = {
        .cs_gpio_num = -1,
        .pclk_hz = PCLK_HZ,
        .trans_queue_depth = 2,
        .on_color_trans_done = on_trans_done,
        .lcd_cmd_bits = 8,  /* unused: every transfer is sent with command -1 */
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i80(bus, &io_cfg, &s_io), TAG, "i80 io");

    for (int i = 0; i < NBUF; i++) {
#if CONFIG_FW_LED_DMA_INTERNAL
        s_bufs[i] = esp_lcd_i80_alloc_draw_buffer(s_io, BUF_MAX, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#else
        s_bufs[i] = esp_lcd_i80_alloc_draw_buffer(s_io, BUF_MAX, MALLOC_CAP_SPIRAM);
#endif
        ESP_RETURN_ON_FALSE(s_bufs[i] != NULL, ESP_ERR_NO_MEM, TAG, "DMA buffer %d (%u bytes)", i,
                            (unsigned)BUF_MAX);
        s_buf_layout[i] = UINT32_MAX;
    }
    return ESP_OK;
}

esp_err_t leds_start(uint16_t leds, bool rgbw, uint8_t brightness, bool demo, effect_t effect,
                     uint8_t speed)
{
    s_rgbw = rgbw;
    s_leds = leds < 1 ? 1 : leds > max_leds(rgbw) ? max_leds(rgbw) : leds;
    s_brightness = brightness;
    s_demo = demo;
    s_effect = (uint8_t)effect;
    s_speed = speed;

    /* OE released (high) before the pin becomes an output: no glitch. */
    gpio_set_level(BOARD_LED_OE_GPIO, 1);
    const gpio_config_t oe_conf = { .pin_bit_mask = 1ULL << BOARD_LED_OE_GPIO, .mode = GPIO_MODE_OUTPUT };
    ESP_RETURN_ON_ERROR(gpio_config(&oe_conf), TAG, "OE GPIO");

    s_fb_lock = xSemaphoreCreateMutex();
    s_dma_free = xSemaphoreCreateCounting(NBUF, NBUF);
    s_fb = alloc_prefer_psram((size_t)STRIPS * STRIDE * 4);
    s_fb_saved = heap_caps_calloc(1, (size_t)STRIPS * STRIDE * 4, MALLOC_CAP_SPIRAM);
    s_out = alloc_prefer_psram((size_t)STRIPS * STRIDE * 4);
    ESP_RETURN_ON_FALSE(s_fb_lock && s_dma_free && s_fb && s_fb_saved && s_out, ESP_ERR_NO_MEM, TAG, "no memory");
    ESP_RETURN_ON_ERROR(bus_init(), TAG, "output bus");

    ESP_RETURN_ON_FALSE(xTaskCreate(render_task, "leds", 4096, NULL, 6, &s_task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "render task");
    wake(); /* first frame now: after a soft reset the strips still show the old image */
    ESP_LOGI(TAG, "%d outputs x %u %s LEDs (GDMA, %d x %u-byte buffer in %s), brightness %u, demo %s",
             STRIPS, s_leds, rgbw ? "RGBW" : "RGB", NBUF, (unsigned)BUF_MAX,
             esp_ptr_internal(s_bufs[0]) ? "internal RAM" : "PSRAM", brightness, demo ? "on" : "off");
    return ESP_OK;
}

void leds_get_state(leds_state_t *out)
{
    out->brightness = s_brightness;
    out->output_enabled = s_output;
    xSemaphoreTake(s_fb_lock, portMAX_DELAY);
    out->leds = s_leds;
    out->rgbw = s_rgbw;
    out->demo = s_demo;
    out->playback = s_playback;
    xSemaphoreGive(s_fb_lock);
    out->effect = (effect_t)s_effect;
    out->speed = s_speed;
    out->refreshes = leds_get_refreshes();
    out->refresh_errors = leds_get_refresh_errors();
}

uint16_t leds_get_count(void) { return s_leds; }
bool leds_get_rgbw(void) { return s_rgbw; }
uint8_t leds_get_brightness(void) { return s_brightness; }
bool leds_get_output_enabled(void) { return s_output; }
bool leds_get_demo(void) { return s_demo; }
bool leds_get_playback(void) { return s_playback; }
uint32_t leds_get_refresh_errors(void) { return s_refresh_errors + s_early_done; }

uint64_t leds_get_refreshes(void)
{
    taskENTER_CRITICAL(&s_count_mux);
    uint64_t v = s_refreshes;
    taskEXIT_CRITICAL(&s_count_mux);
    return v;
}

void leds_set_layout(bool rgbw, uint16_t leds)
{
    uint16_t max = max_leds(rgbw);
    leds = leds < 1 ? 1 : leds > max ? max : leds;
    xSemaphoreTake(s_fb_lock, portMAX_DELAY);
    if (leds != s_leds || rgbw != s_rgbw) {
        memset(s_fb, 0, (size_t)STRIPS * STRIDE * 4);
        memset(s_fb_saved, 0, (size_t)STRIPS * STRIDE * 4);
        s_leds = leds;
        s_rgbw = rgbw;
    }
    xSemaphoreGive(s_fb_lock);
    wake();
}

void leds_set_brightness(uint8_t brightness)
{
    s_brightness = brightness;
    wake();
}

void leds_set_output_enabled(bool enabled)
{
    s_output = enabled;
    wake();
}

/* Playback ends: the controller's pixels come back. s_fb_lock held. */
static void playback_off_locked(void)
{
    if (s_playback) {
        memcpy(s_fb, s_fb_saved, (size_t)STRIPS * STRIDE * 4);
        s_playback = false;
    }
}

void leds_set_demo(bool on)
{
    configASSERT(s_fb_lock);
    configASSERT(xSemaphoreGetMutexHolder(s_fb_lock) != xTaskGetCurrentTaskHandle());
    xSemaphoreTake(s_fb_lock, portMAX_DELAY);
    if (s_demo != on) {
        ESP_LOGI(TAG, "demo mode %s", on ? "on" : "off");
    }
    if (on) {
        playback_off_locked();
    }
    s_demo = on;
    xSemaphoreGive(s_fb_lock);
    wake();
}

void leds_set_playback(bool on)
{
    configASSERT(s_fb_lock);
    configASSERT(xSemaphoreGetMutexHolder(s_fb_lock) != xTaskGetCurrentTaskHandle());
    xSemaphoreTake(s_fb_lock, portMAX_DELAY);
    if (on) {
        if (!s_playback) {
            memcpy(s_fb_saved, s_fb, (size_t)STRIPS * STRIDE * 4);
            memset(s_fb, 0, (size_t)STRIPS * STRIDE * 4);
            s_playback = true;
            ESP_LOGI(TAG, "playback on");
        }
        s_demo = false;
    } else if (s_playback) {
        playback_off_locked();
        ESP_LOGI(TAG, "playback off");
    }
    xSemaphoreGive(s_fb_lock);
    wake();
}

void leds_set_effect(effect_t effect, uint8_t speed)
{
    if ((unsigned)effect < EFFECT_COUNT) {
        s_effect = (uint8_t)effect;
    }
    if (speed >= EFFECT_SPEED_MIN && speed <= EFFECT_SPEED_MAX) {
        s_speed = speed;
    }
    wake();
}

/* Copies the frame into s_fb. s_fb_lock held. False if it does not fit. */
static bool publish_locked(const uint8_t *pixels, int num_pixels)
{
    const int leds = s_leds;
    if (num_pixels < 0 || num_pixels > STRIPS * leds) {
        return false;
    }
    for (int i = 0; i < num_pixels; i++) {
        memcpy(s_fb[(i / leds) * STRIDE + i % leds], &pixels[4 * i], 4);
    }
    return true;
}

bool leds_publish(const uint8_t *pixels, int num_pixels)
{
    xSemaphoreTake(s_fb_lock, portMAX_DELAY);
    const bool ok = !s_demo && !s_playback && publish_locked(pixels, num_pixels);
    xSemaphoreGive(s_fb_lock);
    if (ok) {
        wake();
    }
    return ok;
}

leds_pb_t leds_publish_playback(const uint8_t *pixels, int num_pixels, uint16_t leds, bool rgbw)
{
    leds_pb_t r = LEDS_PB_OK;
    xSemaphoreTake(s_fb_lock, portMAX_DELAY);
    if (!s_playback) {
        r = LEDS_PB_OFF;
    } else if (leds != s_leds || rgbw != s_rgbw || !publish_locked(pixels, num_pixels)) {
        r = LEDS_PB_LAYOUT;
    }
    xSemaphoreGive(s_fb_lock);
    if (r == LEDS_PB_OK) {
        wake();
    }
    return r;
}

void leds_get_geometry(uint16_t *leds, bool *rgbw)
{
    xSemaphoreTake(s_fb_lock, portMAX_DELAY);
    *leds = s_leds;
    *rgbw = s_rgbw;
    xSemaphoreGive(s_fb_lock);
}
