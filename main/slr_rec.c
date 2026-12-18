/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "slr_rec.h"

#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <errno.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "board.h"
#include "leds.h"
#include "sd_card.h"
#include "sd_replace.h"
#include "slr_files.h"
#include "slr_format.h"

static const char *TAG = "slr_rec";

#define REC_SLOTS        24
#define SLOT_PIXELS      4096
#define SLOT_BYTES       (SLOT_PIXELS * 4)        /* 16384 */
#define STAGE_BYTES      16384
#define ENC_BYTES        SLR_RECORD_MAX(SLOT_PIXELS)
#define SYNC_US          1000000
#define SIZE_LIMIT       0xF0000000ULL
#define WRITER_STACK     6144
#define STOP_WAIT_MS     5000
#define IO_TRIES         4

#define REASON_STOPPED   "stopped"
#define REASON_WRITE     "write error"
#define REASON_SIZE      "size limit"
#define REASON_LAYOUT    "layout changed"

enum { K_FRAME = 0, K_START, K_STOP };

typedef struct {
    uint8_t  kind;
    uint8_t  slot;
    uint32_t ticket;
    int      fd;
    void    *lz4;
    uint8_t *stage;
    char     reason[24];
    int64_t  stop_at;        /* K_STOP: esp_timer time of the stop request */
} work_t;

typedef struct {
    uint32_t gen;
    int64_t  t;
    uint16_t leds;
    uint16_t n;
    bool     rgbw;
} slot_meta_t;

static atomic_bool s_inited;
static atomic_bool s_on;
static atomic_bool s_stop_queued;
static atomic_uint s_gen;
static atomic_uint s_dropped;
static atomic_uint s_offered;
static atomic_uint s_done_ticket;
static uint32_t s_ticket;          /* under s_ctl */
static uint32_t s_queued_ticket;   /* under s_ctl */

static SemaphoreHandle_t s_ctl;
static SemaphoreHandle_t s_stop_sem;
static QueueHandle_t s_free;
static QueueHandle_t s_work;
static TaskHandle_t s_writer;

static uint8_t *s_slot_px[REC_SLOTS];  /* PSRAM, kept once allocated */
static slot_meta_t s_meta[REC_SLOTS];
static uint8_t *s_enc;                 /* PSRAM, kept once allocated */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static slr_rec_status_t s_st;          /* under s_mux; on/offered/dropped/free_slots filled by get */

/* ---- status ------------------------------------------------------------ */

static void st_add_discarded(void)
{
    portENTER_CRITICAL(&s_mux);
    s_st.discarded++;
    portEXIT_CRITICAL(&s_mux);
}

static void st_note_write_ms(uint32_t ms)
{
    portENTER_CRITICAL(&s_mux);
    if (ms > s_st.max_write_ms) {
        s_st.max_write_ms = ms;
    }
    portEXIT_CRITICAL(&s_mux);
}

static void st_set_progress(uint32_t frames, uint64_t bytes)
{
    portENTER_CRITICAL(&s_mux);
    s_st.frames = frames;
    s_st.bytes = bytes;
    portEXIT_CRITICAL(&s_mux);
}

static void st_set_reason(const char *reason)
{
    portENTER_CRITICAL(&s_mux);
    strlcpy(s_st.reason, reason, sizeof(s_st.reason));
    portEXIT_CRITICAL(&s_mux);
}

/* ---- writer task ------------------------------------------------------- */

typedef struct {
    bool     open;
    int      fd;
    void    *lz4;
    uint8_t *stage;
    size_t   stage_len;
    uint32_t gen;
    uint32_t file_id;
    uint16_t leds;
    bool     rgbw;
    bool     t0_set;
    int64_t  t0;
    uint64_t last_t;
    uint32_t frames;
    uint64_t total;          /* bytes appended so far; the file catches up at each sync */
    uint64_t written;        /* bytes write() took */
    uint32_t frames_written; /* frames wholly in those bytes */
    bool     dirty;
    int64_t  last_sync;
} wr_t;

static bool write_all(wr_t *w)
{
    if (w->stage_len == 0) {
        return true;
    }
    ssize_t r = -1;
    for (int i = 0; i < IO_TRIES; i++) {
        int64_t t = esp_timer_get_time();
        r = write(w->fd, w->stage, w->stage_len);
        st_note_write_ms((uint32_t)((esp_timer_get_time() - t) / 1000));
        if (r >= 0 || errno != ETIMEDOUT) {
            break;
        }
    }
    if (r != (ssize_t)w->stage_len) {
        ESP_LOGE(TAG, "write failed: %d of %u (errno %d)", (int)r, (unsigned)w->stage_len, errno);
        if (r > 0) {
            w->written += (uint64_t)r;
        }
        return false;
    }
    w->written += w->stage_len;
    w->frames_written = w->frames;
    w->stage_len = 0;
    return true;
}

/* Copies into staging; each time it is full, writes all of it. */
static bool append(wr_t *w, const uint8_t *data, size_t len)
{
    w->total += len;
    while (len > 0) {
        size_t n = STAGE_BYTES - w->stage_len;
        if (n > len) {
            n = len;
        }
        memcpy(w->stage + w->stage_len, data, n);
        w->stage_len += n;
        data += n;
        len -= n;
        if (w->stage_len == STAGE_BYTES && !write_all(w)) {
            return false;
        }
    }
    return true;
}

static bool sync_fd(wr_t *w)
{
    for (int i = 0; i < IO_TRIES; i++) {
        int64_t t = esp_timer_get_time();
        int r = fsync(w->fd);
        st_note_write_ms((uint32_t)((esp_timer_get_time() - t) / 1000));
        if (r == 0) {
            return true;
        }
        if (errno != ETIMEDOUT) {
            break;
        }
    }
    ESP_LOGE(TAG, "fsync failed (errno %d)", errno);
    return false;
}

/* Pads to a 512-byte file boundary with one PAD record, writes all of staging
 * and syncs. Every write then starts at a 512-byte file offset. */
static bool do_sync(wr_t *w)
{
    size_t gap = (512 - w->total % 512) % 512;
    if (gap > 0 && gap < SLR_REC_HEADER_SIZE) {
        gap += 512;
    }
    if (gap > 0) {
        size_t n = slr_pad_encode(w->file_id, w->last_t, (uint32_t)(gap - SLR_REC_HEADER_SIZE), s_enc, ENC_BYTES);
        if (n != gap || !append(w, s_enc, n)) {
            return false;
        }
    }
    if (!write_all(w) || !sync_fd(w)) {
        return false;
    }
    w->dirty = false;
    w->last_sync = esp_timer_get_time();
    return true;
}

/* stop_at: the esp_timer time the recording stopped, 0 when not known. */
static void finish(wr_t *w, const char *reason, int64_t stop_at)
{
    atomic_store(&s_on, false);
    char why[24];
    strlcpy(why, reason, sizeof(why));
    bool werr = strcmp(why, REASON_WRITE) == 0;
    if (!werr) {
        uint8_t end[SLR_REC_HEADER_SIZE];
        uint64_t t = 0;
        if (w->frames > 0) {
            int64_t el = stop_at - w->t0;
            t = el > 0 && (uint64_t)el > w->last_t ? (uint64_t)el : w->last_t;
        }
        slr_end_encode(w->file_id, t, end);
        if (!append(w, end, sizeof(end)) || !write_all(w)) {
            werr = true;
        }
    }
    if (!sync_fd(w)) {
        werr = true;
    }
    if (close(w->fd) != 0) {
        werr = true;
    }
    if (werr) {
        strlcpy(why, REASON_WRITE, sizeof(why));
    }
    heap_caps_free(w->lz4);
    heap_caps_free(w->stage);
    w->lz4 = NULL;
    w->stage = NULL;
    w->stage_len = 0;
    w->open = false;
    st_set_progress(w->frames_written, w->written);
    st_set_reason(why);
    slr_files_lock();
    slr_files_set_busy(SLR_USER_REC, NULL);
    slr_files_unlock();
    ESP_LOGI(TAG, "recording ended (%s): %u frames, stack high-water %u bytes", why, (unsigned)w->frames_written,
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void on_start(wr_t *w, const work_t *it)
{
    memset(w, 0, sizeof(*w));
    w->open = true;
    w->fd = it->fd;
    w->lz4 = it->lz4;
    w->stage = it->stage;
    w->gen = atomic_load(&s_gen);
    w->file_id = esp_random();
    w->leds = leds_get_count();
    w->rgbw = leds_get_rgbw();
    w->dirty = true;
    w->last_sync = esp_timer_get_time();
    struct timeval tv;
    int64_t created_us = 0;
    if (gettimeofday(&tv, NULL) == 0 && tv.tv_sec >= 1700000000) {
        created_us = (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
    }
    uint8_t hdr[SLR_HEADER_SIZE];
    slr_header_encode(BOARD_STRIP_COUNT, w->rgbw, w->leds, created_us, w->file_id, hdr);
    if (!append(w, hdr, sizeof(hdr))) {
        finish(w, REASON_WRITE, 0);
    }
}

static void on_frame(wr_t *w, uint8_t i)
{
    const slot_meta_t *m = &s_meta[i];
    if (!w->open || m->gen != w->gen) {
        xQueueSend(s_free, &i, 0);
        st_add_discarded();
        return;
    }
    if (m->rgbw != w->rgbw || m->leds != w->leds || m->n > 4 * w->leds) {
        const int64_t at = m->t; /* the slot may be reused once it is free */
        xQueueSend(s_free, &i, 0);
        finish(w, REASON_LAYOUT, at);
        return;
    }
    if (!w->t0_set) {
        w->t0 = m->t;
        w->t0_set = true;
    }
    uint64_t t_us = m->t > w->t0 ? (uint64_t)(m->t - w->t0) : 0;
    if (t_us < w->last_t) {
        t_us = w->last_t;
    }
    w->last_t = t_us;
    size_t n = slr_frame_encode(w->file_id, t_us, s_slot_px[i], m->n, w->lz4, s_enc, ENC_BYTES);
    xQueueSend(s_free, &i, 0);
    if (n == 0 || !append(w, s_enc, n)) {
        finish(w, REASON_WRITE, 0);
        return;
    }
    w->dirty = true;
    w->frames++;
    st_set_progress(w->frames, w->total);
    if (w->total > SIZE_LIMIT) {
        finish(w, REASON_SIZE, 0);
        return;
    }
    if (esp_timer_get_time() - w->last_sync >= SYNC_US && !do_sync(w)) {
        finish(w, REASON_WRITE, 0);
    }
}

static void writer_task(void *arg)
{
    (void)arg;
    wr_t w = { 0 };
    for (;;) {
        TickType_t wait = pdMS_TO_TICKS(1000);
        if (w.open && w.dirty) {
            int64_t left = w.last_sync + SYNC_US - esp_timer_get_time();
            wait = left > 0 ? pdMS_TO_TICKS(left / 1000 + 1) : 0;
        }
        work_t it;
        if (xQueueReceive(s_work, &it, wait) != pdTRUE) {
            if (w.open && w.dirty && esp_timer_get_time() - w.last_sync >= SYNC_US && !do_sync(&w)) {
                finish(&w, REASON_WRITE, 0);
            }
            continue;
        }
        switch (it.kind) {
        case K_START:
            on_start(&w, &it);
            break;
        case K_FRAME:
            on_frame(&w, it.slot);
            break;
        case K_STOP:
            if (w.open) {
                finish(&w, it.reason, it.stop_at);
            }
            atomic_store(&s_stop_queued, false);
            atomic_store(&s_done_ticket, it.ticket);
            xSemaphoreGive(s_stop_sem);
            break;
        }
        if (w.open && w.dirty && esp_timer_get_time() - w.last_sync >= SYNC_US && !do_sync(&w)) {
            finish(&w, REASON_WRITE, 0);
        }
    }
}

/* ---- public ------------------------------------------------------------ */

esp_err_t slr_rec_init(void)
{
    s_ctl = xSemaphoreCreateMutex();
    s_stop_sem = xSemaphoreCreateCounting(16, 0);
    s_free = xQueueCreate(REC_SLOTS, sizeof(uint8_t));
    s_work = xQueueCreate(REC_SLOTS + 2, sizeof(work_t));
    if (s_ctl == NULL || s_stop_sem == NULL || s_free == NULL || s_work == NULL) {
        if (s_ctl != NULL) { vSemaphoreDelete(s_ctl); s_ctl = NULL; }
        if (s_stop_sem != NULL) { vSemaphoreDelete(s_stop_sem); s_stop_sem = NULL; }
        if (s_free != NULL) { vQueueDelete(s_free); s_free = NULL; }
        if (s_work != NULL) { vQueueDelete(s_work); s_work = NULL; }
        return ESP_ERR_NO_MEM;
    }
    for (uint8_t i = 0; i < REC_SLOTS; i++) {
        xQueueSend(s_free, &i, 0);
    }
    atomic_store(&s_inited, true);
    return ESP_OK;
}

void slr_rec_push(const uint8_t *pixels, int num_pixels)
{
    if (!atomic_load(&s_inited) || !atomic_load(&s_on)) {
        return;
    }
    atomic_fetch_add(&s_offered, 1);
    if (num_pixels <= 0 || num_pixels > SLOT_PIXELS) {
        atomic_fetch_add(&s_dropped, 1);
        return;
    }
    uint32_t gen = atomic_load(&s_gen);
    uint8_t i;
    if (xQueueReceive(s_free, &i, 0) != pdTRUE) {
        atomic_fetch_add(&s_dropped, 1);
        return;
    }
    slot_meta_t *m = &s_meta[i];
    m->gen = gen;
    m->t = esp_timer_get_time();
    m->leds = leds_get_count();
    m->rgbw = leds_get_rgbw();
    m->n = (uint16_t)num_pixels;
    memcpy(s_slot_px[i], pixels, (size_t)num_pixels * 4);
    work_t it = { .kind = K_FRAME, .slot = i };
    if (xQueueSend(s_work, &it, 0) != pdTRUE) {
        xQueueSend(s_free, &i, 0);
        atomic_fetch_add(&s_dropped, 1);
    }
}

static void free_perm(void)
{
    for (int i = 0; i < REC_SLOTS; i++) {
        heap_caps_free(s_slot_px[i]);
        s_slot_px[i] = NULL;
    }
    heap_caps_free(s_enc);
    s_enc = NULL;
}

static bool alloc_perm(void)
{
    if (s_enc != NULL) {
        return true;
    }
    s_enc = heap_caps_malloc(ENC_BYTES, MALLOC_CAP_SPIRAM);
    for (int i = 0; s_enc != NULL && i < REC_SLOTS; i++) {
        s_slot_px[i] = heap_caps_malloc(SLOT_BYTES, MALLOC_CAP_SPIRAM);
        if (s_slot_px[i] == NULL) {
            free_perm();
        }
    }
    return s_enc != NULL;
}

static esp_err_t pick_name(const char *name, char *out, size_t cap)
{
    if (name != NULL && name[0] != '\0') {
        if (!slr_name_valid(name)) {
            return ESP_ERR_INVALID_ARG;
        }
        snprintf(out, cap, "%s", name);
        return ESP_OK;
    }
    for (int i = 1; i <= 9999; i++) {
        char path[sizeof(SD_MOUNT_POINT) + 66];
        struct stat st;
        snprintf(out, cap, "rec%04d.slr", i);
        snprintf(path, sizeof(path), SD_MOUNT_POINT "/%s", out);
        if (stat(path, &st) != 0) {
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FINISHED;
}

static esp_err_t start_locked(const char *name)
{
    if (!sd_card_is_mounted()) {
        return ESP_ERR_NOT_FOUND;
    }
    if (atomic_load(&s_stop_queued)) {
        return ESP_ERR_INVALID_STATE;
    }
    slr_files_lock();
    bool busy = slr_files_user_busy(SLR_USER_REC);
    slr_files_unlock();
    if (busy) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!alloc_perm()) {
        return ESP_ERR_NO_MEM;
    }
    void *lz4 = heap_caps_aligned_alloc(8, slr_lz4_state_size(), MALLOC_CAP_SPIRAM);
    if (lz4 == NULL) {
        lz4 = heap_caps_aligned_alloc(8, slr_lz4_state_size(), MALLOC_CAP_INTERNAL);
    }
    uint8_t *stage = heap_caps_aligned_alloc(4, STAGE_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    size_t need = 48 * 1024 + CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL + (s_writer == NULL ? WRITER_STACK + 512 : 0);
    if (lz4 == NULL || stage == NULL || heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < need) {
        heap_caps_free(lz4);
        heap_caps_free(stage);
        return ESP_ERR_NO_MEM;
    }

    char file[65];
    char path[sizeof(SD_MOUNT_POINT) + 66];
    esp_err_t err = pick_name(name, file, sizeof(file));
    int fd = -1;
    if (err == ESP_OK) {
        snprintf(path, sizeof(path), SD_MOUNT_POINT "/%s", file);
        struct stat st;
        slr_files_lock();
        if (slr_files_user_busy(SLR_USER_REC) || slr_files_user_busy(SLR_USER_PLAY)) {
            err = ESP_ERR_INVALID_STATE;
        } else if (sd_replace_pending(SD_MOUNT_POINT)) {
            err = ESP_ERR_NOT_ALLOWED; /* the name may be the one the replace must give back */
        } else if (slr_files_busy(path) || stat(path, &st) == 0) {
            err = ESP_ERR_NOT_FINISHED;
        } else if ((fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0)) < 0) {
            err = ESP_FAIL;
        } else {
            slr_files_set_busy(SLR_USER_REC, path);
        }
        slr_files_unlock();
    }
    if (err != ESP_OK) {
        heap_caps_free(lz4);
        heap_caps_free(stage);
        return err;
    }

    const uint32_t prev_dropped = atomic_load(&s_dropped);
    const uint32_t prev_offered = atomic_load(&s_offered);
    atomic_store(&s_dropped, 0);
    atomic_store(&s_offered, 0);
    portENTER_CRITICAL(&s_mux);
    const slr_rec_status_t prev = s_st;
    memset(&s_st, 0, sizeof(s_st));
    strlcpy(s_st.file, file, sizeof(s_st.file));
    portEXIT_CRITICAL(&s_mux);
    atomic_fetch_add(&s_gen, 1);

    bool ok = true;
    if (s_writer == NULL) {
        ok = xTaskCreate(writer_task, "slr_rec", WRITER_STACK, NULL, 4, &s_writer) == pdPASS;
        if (!ok) {
            s_writer = NULL;
        }
    }
    if (ok) {
        work_t it = { .kind = K_START, .fd = fd, .lz4 = lz4, .stage = stage };
        if (xQueueSend(s_work, &it, pdMS_TO_TICKS(1000)) == pdTRUE) {
            atomic_store(&s_on, true);
            return ESP_OK;
        }
        err = ESP_FAIL;
    } else {
        err = ESP_ERR_NO_MEM;
    }
    close(fd);
    remove(path);
    portENTER_CRITICAL(&s_mux);
    s_st = prev;
    portEXIT_CRITICAL(&s_mux);
    atomic_store(&s_dropped, prev_dropped);
    atomic_store(&s_offered, prev_offered);
    slr_files_lock();
    slr_files_set_busy(SLR_USER_REC, NULL);
    slr_files_unlock();
    heap_caps_free(lz4);
    heap_caps_free(stage);
    return err;
}

esp_err_t slr_rec_start(const char *name)
{
    if (!atomic_load(&s_inited)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    xSemaphoreTake(s_ctl, portMAX_DELAY);
    esp_err_t err = start_locked(name);
    xSemaphoreGive(s_ctl);
    return err;
}

bool slr_rec_stop_reason(const char *reason)
{
    if (!atomic_load(&s_inited)) {
        return true;
    }
    configASSERT(!slr_files_lock_held());
    xSemaphoreTake(s_ctl, portMAX_DELAY);
    atomic_store(&s_on, false);
    const int64_t stop_at = esp_timer_get_time();
    slr_files_lock();
    bool busy = slr_files_user_busy(SLR_USER_REC);
    slr_files_unlock();
    if (!busy) {
        xSemaphoreGive(s_ctl);
        return true;
    }
    uint32_t ticket;
    if (atomic_load(&s_stop_queued)) {
        ticket = s_queued_ticket;
    } else {
        ticket = ++s_ticket;
        s_queued_ticket = ticket;
        atomic_store(&s_stop_queued, true);
        work_t it = { .kind = K_STOP, .ticket = ticket, .stop_at = stop_at };
        strlcpy(it.reason, reason != NULL ? reason : REASON_STOPPED, sizeof(it.reason));
        if (xQueueSend(s_work, &it, pdMS_TO_TICKS(1000)) != pdTRUE) {
            atomic_store(&s_stop_queued, false);
            xSemaphoreGive(s_ctl);
            return false;
        }
    }
    bool done = false;
    const TickType_t start = xTaskGetTickCount();
    const TickType_t total = pdMS_TO_TICKS(STOP_WAIT_MS);
    for (;;) {
        if (atomic_load(&s_done_ticket) >= ticket) {
            done = true;
            break;
        }
        TickType_t used = xTaskGetTickCount() - start;
        if (used >= total) {
            break;
        }
        xSemaphoreTake(s_stop_sem, total - used);
    }
    if (!done) {
        ESP_LOGW(TAG, "recording did not stop within %d ms", STOP_WAIT_MS);
    }
    xSemaphoreGive(s_ctl);
    return done;
}

bool slr_rec_stop(void)
{
    return slr_rec_stop_reason(REASON_STOPPED);
}

void slr_rec_get(slr_rec_status_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!atomic_load(&s_inited)) {
        out->free_slots = REC_SLOTS;
        return;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_st;
    portEXIT_CRITICAL(&s_mux);
    out->on = atomic_load(&s_on);
    out->dropped = atomic_load(&s_dropped);
    out->offered = atomic_load(&s_offered);
    out->free_slots = (uint32_t)uxQueueMessagesWaiting(s_free);
}
