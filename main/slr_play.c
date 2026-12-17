/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "slr_play.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "board.h"
#include "config.h"
#include "leds.h"
#include "sd_card.h"
#include "slr_files.h"
#include "slr_format.h"

static const char *TAG = "slr_play";

#define PLAYER_STACK   6144
#define API_TIMEOUT_MS 5000
#define STATE_BYTES    16384                              /* 4 strips x 1024 pixels x 4 */
#define BUF_SIZE       (SLR_RECORD_MAX(4 * 1024) + 3)     /* payload + 3 alignment bytes */
#define DEFAULT_GAP_US 33000
#define LATE_US        1000000
#define MAX_WAIT_MS    (3600 * 1000)
#define SCAN_RECORDS   64
#define RTC_MAGIC      0x534C5250

enum { CMD_START, CMD_STOP };

typedef struct {
    uint32_t seq;
    uint8_t  kind;
    char     name[65];
    bool     loop;
    char     reason[24];
} cmd_t;

typedef struct {
    uint32_t     seq;
    esp_err_t    err;
    slr_layout_t got;
} reply_t;

/* Crash guard: survives a software or panic reset, not a power cycle. */
RTC_NOINIT_ATTR static uint32_t s_rtc_magic, s_rtc_playing, s_rtc_crashes;

static bool s_inited;
static TaskHandle_t s_task;
static QueueHandle_t s_cmd, s_reply;
static SemaphoreHandle_t s_api;
static uint32_t s_seq;                  /* callers, under s_api */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static slr_play_status_t s_st;          /* s_mux */

/* Player task only. */
static uint8_t *s_state;                /* the current frame, every pixel */
static uint8_t *s_buf;                  /* payload buffer, only while a file is open */
static int s_fd = -1;
static uint64_t s_off;                  /* file offset of the next read */
static slr_reader_t s_rd;
static slr_header_t s_hdr;
static bool s_loop;
static int64_t s_t_start;               /* esp_timer time of playback time 0 of this pass */
static uint32_t s_pass_frames;
static uint64_t s_last_pt, s_prev_pt;   /* playback time of the last two frames */
static bool s_end_seen;
static uint64_t s_end_pt;

/* ---- status ------------------------------------------------------------ */

static void st_begin(const char *file, bool loop)
{
    portENTER_CRITICAL(&s_mux);
    memset(&s_st, 0, sizeof(s_st));
    s_st.on = true;
    strlcpy(s_st.file, file, sizeof(s_st.file));
    s_st.loop = loop;
    portEXIT_CRITICAL(&s_mux);
}

static void st_end(const char *reason)
{
    portENTER_CRITICAL(&s_mux);
    s_st.on = false;
    strlcpy(s_st.reason, reason, sizeof(s_st.reason));
    portEXIT_CRITICAL(&s_mux);
}

static void st_count(bool frame, bool loop)
{
    portENTER_CRITICAL(&s_mux);
    s_st.frames += frame;
    s_st.loops += loop;
    portEXIT_CRITICAL(&s_mux);
}

void slr_play_get(slr_play_status_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_inited) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_st;
    portEXIT_CRITICAL(&s_mux);
}

/* ---- file reading (POSIX only: no libc buffering in between) ------------ */

/* n bytes, fewer at EOF, -1 on a read error. */
static ssize_t read_full(int fd, uint8_t *dst, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t k = read(fd, dst + got, n - got);
        if (k < 0) {
            return -1;
        }
        if (k == 0) {
            break;
        }
        got += (size_t)k;
    }
    return (ssize_t)got;
}

/* The next record header: 0 ok, 1 end of data (EOF, partial or invalid), -1 read error. */
static int next_header(int fd, uint64_t *off, slr_reader_t *rd, uint8_t rec[SLR_REC_HEADER_SIZE],
                       slr_record_t *r)
{
    ssize_t n = read_full(fd, rec, SLR_REC_HEADER_SIZE);
    if (n < 0) {
        return -1;
    }
    *off += (size_t)n;
    if (n < SLR_REC_HEADER_SIZE || slr_reader_next(rd, rec, r) != SLR_OK) {
        return 1;
    }
    return 0;
}

/* Reads a record's payload in chunks and checks its CRC: 0 ok, 1 end of data, -1 read error. */
static int skip_payload(int fd, uint64_t *off, const slr_record_t *r, const uint8_t rec[SLR_REC_HEADER_SIZE],
                        uint8_t *buf)
{
    uint32_t crc = slr_record_crc_start(r, rec);
    uint32_t left = r->payload_size;
    while (left > 0) {
        size_t chunk = left < SLR_RECORD_MAX(4096) ? left : SLR_RECORD_MAX(4096);
        ssize_t n = read_full(fd, buf, chunk);
        if (n < 0) {
            return -1;
        }
        *off += (size_t)n;
        if ((size_t)n < chunk) {
            return 1;
        }
        crc = slr_crc32(crc, buf, chunk);
        left -= (uint32_t)chunk;
    }
    return crc == r->crc ? 0 : 1;
}

/* ---- show lifecycle ---------------------------------------------------- */

static void end_show(const char *reason)
{
    s_rtc_playing = 0;
    if (strcmp(reason, "stopped") == 0 || strcmp(reason, "finished") == 0) {
        s_rtc_crashes = 0;
    }
    if (s_fd >= 0) {
        close(s_fd);
        s_fd = -1;
    }
    heap_caps_free(s_buf);
    s_buf = NULL;
    slr_files_lock();
    slr_files_set_busy(SLR_USER_PLAY, NULL);
    slr_files_unlock();
    leds_set_playback(false);
    st_end(reason);
    ESP_LOGI(TAG, "playback ended: %s", reason);
}

static bool start_fn(fw_settings_t *s, void *arg)
{
    (void)arg;
    s->demo = false;
    return true;
}

static void start_apply(const fw_settings_t *s, void *arg)
{
    (void)s; (void)arg;
    leds_set_playback(true);
}

static uint8_t *alloc_buf(void)
{
    const size_t size = BUF_SIZE;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= 48 * 1024 + CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL + size) {
        uint8_t *p = heap_caps_aligned_alloc(4, size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (p != NULL) {
            return p;
        }
    }
    return heap_caps_aligned_alloc(4, size, MALLOC_CAP_SPIRAM);
}

/* A failed START never stops the show that is playing: on failure the current
 * file, buffer and LED source are untouched. *why is the status reason. */
static esp_err_t start_file(const cmd_t *c, slr_layout_t *got, const char **why)
{
    if (!slr_name_valid(c->name)) {
        *why = "no such file";
        return ESP_ERR_INVALID_ARG;
    }
    if (!sd_card_is_mounted()) {
        *why = "no SD card";
        return ESP_ERR_NOT_FOUND;
    }
    char path[sizeof(SD_MOUNT_POINT) + 66];
    snprintf(path, sizeof(path), SD_MOUNT_POINT "/%s", c->name);

    slr_header_t hdr;
    uint8_t hb[SLR_HEADER_SIZE];
    esp_err_t err = ESP_OK;
    int nfd = -1;

    slr_files_lock();
    if (slr_files_user_busy(SLR_USER_REC)) {
        *why = "recording";
        err = ESP_ERR_INVALID_STATE;
    } else if ((nfd = open(path, O_RDONLY)) < 0) {
        *why = "no such file";
        err = ESP_ERR_NOT_FOUND;
    } else if (read_full(nfd, hb, sizeof(hb)) != (ssize_t)sizeof(hb) ||
               slr_header_decode(hb, sizeof(hb), &hdr) != SLR_OK) {
        *why = "not playable";
        err = ESP_ERR_INVALID_RESPONSE;
    } else if (hdr.strips != BOARD_STRIP_COUNT || hdr.rgbw != leds_get_rgbw() || hdr.leds != leds_get_count()) {
        *why = "layout mismatch";
        err = ESP_ERR_INVALID_SIZE;
        if (got != NULL) {
            got->strips = hdr.strips;
            got->rgbw = hdr.rgbw;
            got->leds = hdr.leds;
        }
    }
    slr_files_unlock();
    if (err != ESP_OK) {
        if (nfd >= 0) {
            close(nfd);
        }
        return err;
    }

    const bool buf_new = (s_buf == NULL);
    if (buf_new) {
        s_buf = alloc_buf();
        if (s_buf == NULL) {
            close(nfd);
            *why = "no memory";
            return ESP_ERR_NO_MEM;
        }
    }

    /* The first FRAME, within the first 64 records. */
    slr_reader_t nrd;
    uint64_t off = hdr.header_size;
    bool found = lseek(nfd, hdr.header_size, SEEK_SET) == (off_t)hdr.header_size;
    slr_reader_init(&nrd, &hdr);
    err = found ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
    found = false;
    for (int i = 0; err == ESP_OK && i < SCAN_RECORDS; i++) {
        uint8_t rec[SLR_REC_HEADER_SIZE];
        slr_record_t r;
        int rc = next_header(nfd, &off, &nrd, rec, &r);
        if (rc != 0 || r.type == SLR_TYPE_END) {
            break;
        }
        if (r.type == SLR_TYPE_FRAME) {
            found = true;
            break;
        }
        if (skip_payload(nfd, &off, &r, rec, s_buf) != 0) {
            break;
        }
    }
    if (err == ESP_OK && found) {
        found = lseek(nfd, hdr.header_size, SEEK_SET) == (off_t)hdr.header_size;
        slr_reader_rewind(&nrd);
    }
    if (err != ESP_OK || !found) {
        close(nfd);
        if (buf_new) {
            heap_caps_free(s_buf);
            s_buf = NULL;
        }
        *why = "not playable";
        return ESP_ERR_INVALID_RESPONSE;
    }

    /* Swap: from here on nothing can fail. */
    slr_files_lock();
    if (slr_files_user_busy(SLR_USER_REC)) {
        slr_files_unlock();
        close(nfd);
        if (buf_new) {
            heap_caps_free(s_buf);
            s_buf = NULL;
        }
        *why = "recording";
        return ESP_ERR_INVALID_STATE;
    }
    if (s_fd >= 0) {
        close(s_fd);
    }
    slr_files_set_busy(SLR_USER_PLAY, path);
    slr_files_unlock();
    s_fd = nfd;
    s_rd = nrd;
    s_hdr = hdr;
    s_off = hdr.header_size;
    return ESP_OK;
}

static esp_err_t do_start(const cmd_t *c, slr_layout_t *got)
{
    const char *why = "";
    esp_err_t err = start_file(c, got, &why);
    if (err != ESP_OK) {
        if (s_fd < 0) {
            portENTER_CRITICAL(&s_mux);
            s_st.on = false;
            strlcpy(s_st.file, c->name, sizeof(s_st.file));
            s_st.frames = 0;
            s_st.loops = 0;
            strlcpy(s_st.reason, why, sizeof(s_st.reason));
            portEXIT_CRITICAL(&s_mux);
        }
        return err;
    }
    s_loop = c->loop;
    if (config_update_apply(start_fn, start_apply, NULL, NULL) != ESP_OK) {
        ESP_LOGW(TAG, "saving demo off failed; playing anyway");
        leds_set_playback(true);
    }
    leds_set_output_enabled(true);
    memset(s_state, 0, STATE_BYTES);
    s_pass_frames = 0;
    s_last_pt = s_prev_pt = 0;
    s_end_seen = false;
    s_end_pt = 0;
    st_begin(c->name, c->loop);
    s_rtc_playing = 1;
    s_t_start = esp_timer_get_time();
    ESP_LOGI(TAG, "playing %s%s", c->name, c->loop ? " (loop)" : "");
    return ESP_OK;
}

/* Handles a command and answers it. True when the show was ended or replaced. */
static bool handle_cmd(const cmd_t *c)
{
    reply_t r = { .seq = c->seq, .err = ESP_OK };
    bool changed = false;
    if (c->kind == CMD_STOP) {
        if (s_fd >= 0 && !(strcmp(c->reason, "demo") == 0 && !leds_get_demo())) {
            end_show(c->reason);
            changed = true;
        }
    } else {
        r.err = do_start(c, &r.got);
        changed = (r.err == ESP_OK);
    }
    xQueueOverwrite(s_reply, &r);
    return changed;
}

/* Waits until esp_timer time due_us; a command interrupts. True when the show
 * was ended or replaced meanwhile. */
static bool wait_until(int64_t due_us)
{
    for (;;) {
        const int64_t left_us = due_us - esp_timer_get_time();
        int64_t ms = left_us > 0 ? left_us / 1000 : 0;
        if (ms > MAX_WAIT_MS) {
            ms = MAX_WAIT_MS;
        }
        TickType_t ticks = pdMS_TO_TICKS(ms);
        if (ticks < 1) {
            ticks = 1;  /* at least one tick: a run of due frames still yields */
        }
        cmd_t c;
        if (xQueueReceive(s_cmd, &c, ticks) == pdTRUE) {
            if (handle_cmd(&c)) {
                return true;
            }
        } else if (due_us - esp_timer_get_time() <= 0) {
            return false;
        }
    }
}

/* The pass is over: wait for its end time, then loop or end. */
static void finish_pass(void)
{
    uint64_t gap = s_pass_frames >= 2 ? s_last_pt - s_prev_pt : DEFAULT_GAP_US;
    uint64_t pt_end = s_last_pt + gap;
    if (s_end_seen && s_end_pt > s_last_pt) {
        pt_end = s_end_pt;
    }
    if (pt_end < DEFAULT_GAP_US) {
        pt_end = DEFAULT_GAP_US;
    }
    if (wait_until(s_t_start + (int64_t)pt_end)) {
        return;
    }
    if (s_loop && s_pass_frames > 0) {
        if (lseek(s_fd, s_hdr.header_size, SEEK_SET) != (off_t)s_hdr.header_size) {
            end_show("read error");
            return;
        }
        s_off = s_hdr.header_size;
        slr_reader_rewind(&s_rd);
        memset(s_state, 0, STATE_BYTES);
        s_t_start = esp_timer_get_time();
        s_pass_frames = 0;
        s_last_pt = s_prev_pt = 0;
        s_end_seen = false;
        s_end_pt = 0;
        s_rtc_crashes = 0;
        st_count(false, true);
        return;
    }
    end_show("finished");
}

/* One record of the playing file. */
static void play_step(void)
{
    cmd_t c;
    if (xQueueReceive(s_cmd, &c, 0) == pdTRUE && handle_cmd(&c)) {
        return;
    }
    uint8_t rec[SLR_REC_HEADER_SIZE];
    slr_record_t r;
    int rc = next_header(s_fd, &s_off, &s_rd, rec, &r);
    if (rc < 0) {
        end_show("read error");
        return;
    }
    if (rc > 0) {
        finish_pass();
        return;
    }
    if (r.type == SLR_TYPE_END) {
        if (slr_record_payload(&r, rec, NULL, NULL, 0) == SLR_OK) {
            s_end_seen = true;
            s_end_pt = r.t_us - s_rd.first_t;
        }
        finish_pass();
        return;
    }
    if (r.type != SLR_TYPE_FRAME) {
        rc = skip_payload(s_fd, &s_off, &r, rec, s_buf);
        if (rc < 0) {
            end_show("read error");
        } else if (rc > 0) {
            finish_pass();
        }
        return;
    }

    const size_t align = (size_t)(s_off & 3);
    if (r.payload_size + align > BUF_SIZE) {
        finish_pass();
        return;
    }
    uint8_t *payload = s_buf + align;
    ssize_t n = read_full(s_fd, payload, r.payload_size);
    if (n < 0) {
        end_show("read error");
        return;
    }
    s_off += (size_t)n;
    /* A short frame overwrites only its prefix of the state. */
    if ((size_t)n < r.payload_size ||
        slr_record_payload(&r, rec, payload, s_state, (size_t)BOARD_STRIP_COUNT * s_hdr.leds * 4) != SLR_OK) {
        finish_pass();
        return;
    }

    const uint64_t pt = r.t_us - s_rd.first_t;
    int64_t due = s_t_start + (int64_t)pt;
    if (wait_until(due)) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    if (now - due > LATE_US) {
        s_t_start += now - due;
    }
    leds_pb_t pb = leds_publish_playback(s_state, BOARD_STRIP_COUNT * s_hdr.leds, s_hdr.leds, s_hdr.rgbw);
    if (pb == LEDS_PB_OFF) {
        end_show("demo");
        return;
    }
    if (pb == LEDS_PB_LAYOUT) {
        end_show("layout changed");
        return;
    }
    st_count(true, false);
    s_prev_pt = s_last_pt;
    s_last_pt = pt;
    s_pass_frames++;
}

static void player_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (s_fd < 0) {
            cmd_t c;
            xQueueReceive(s_cmd, &c, portMAX_DELAY);
            handle_cmd(&c);
        } else {
            play_step();
        }
    }
}

/* ---- callers ------------------------------------------------------------ */

static TickType_t time_left(TickType_t t0)
{
    TickType_t used = xTaskGetTickCount() - t0, total = pdMS_TO_TICKS(API_TIMEOUT_MS);
    return used >= total ? 0 : total - used;
}

static esp_err_t call(uint8_t kind, const char *name, bool loop, const char *reason, slr_layout_t *got)
{
    configASSERT(xTaskGetCurrentTaskHandle() != s_task);
    configASSERT(!slr_files_lock_held());
    const TickType_t t0 = xTaskGetTickCount();
    if (xSemaphoreTake(s_api, time_left(t0)) != pdTRUE) {
        ESP_LOGW(TAG, "player busy with another caller");
        return ESP_ERR_TIMEOUT;
    }
    cmd_t c = { .seq = ++s_seq, .kind = kind, .loop = loop };
    if (name != NULL) {
        strlcpy(c.name, name, sizeof(c.name));
    }
    if (reason != NULL) {
        strlcpy(c.reason, reason, sizeof(c.reason));
    }
    esp_err_t err = ESP_ERR_TIMEOUT;
    if (xQueueSend(s_cmd, &c, time_left(t0)) == pdTRUE) {
        reply_t r;
        while (xQueueReceive(s_reply, &r, time_left(t0)) == pdTRUE) {
            if (r.seq == c.seq) {
                err = r.err;
                if (got != NULL && err == ESP_ERR_INVALID_SIZE) {
                    *got = r.got;
                }
                break;
            }
            /* A late reply to an earlier, timed-out command: dropped. */
        }
    }
    if (err == ESP_ERR_TIMEOUT) {
        ESP_LOGW(TAG, "player did not answer in %d ms", API_TIMEOUT_MS);
    }
    xSemaphoreGive(s_api);
    return err;
}

esp_err_t slr_play_start(const char *name, bool loop, slr_layout_t *got)
{
    if (!s_inited) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    return call(CMD_START, name != NULL ? name : "", loop, NULL, got);
}

bool slr_play_stop_reason(const char *reason)
{
    if (!s_inited) {
        return true;
    }
    return call(CMD_STOP, NULL, false, reason, NULL) == ESP_OK;
}

bool slr_play_stop(void)
{
    return slr_play_stop_reason("stopped");
}

void slr_play_toggle_default(void)
{
    if (!s_inited) {
        return;
    }
    configASSERT(xTaskGetCurrentTaskHandle() != s_task);
    configASSERT(!slr_files_lock_held());
    slr_play_status_t st;
    slr_play_get(&st);
    if (st.on) {
        slr_play_stop();
        return;
    }
    char name[65] = "";
    fw_settings_t s;
    config_get(&s);
    if (!sd_card_acquire()) {
        ESP_LOGI(TAG, "no SD card");
        return;
    }
    struct stat sb;
    char path[sizeof(SD_MOUNT_POINT) + 66];
    if (s.autoplay[0] != '\0' && slr_name_valid(s.autoplay)) {
        snprintf(path, sizeof(path), SD_MOUNT_POINT "/%s", s.autoplay);
        if (stat(path, &sb) == 0) {
            strlcpy(name, s.autoplay, sizeof(name));
        }
    }
    if (name[0] == '\0') {
        DIR *d = opendir(SD_MOUNT_POINT);
        if (d != NULL) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (e->d_name[0] != '~' && e->d_name[0] != '.' && slr_name_valid(e->d_name) &&
                    strcmp(e->d_name, name) > 0) {
                    strlcpy(name, e->d_name, sizeof(name));
                }
            }
            closedir(d);
        }
    }
    sd_card_release();
    if (name[0] == '\0') {
        ESP_LOGI(TAG, "no .slr file to play");
        return;
    }
    esp_err_t err = slr_play_start(name, true, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "cannot play %s: %s", name, esp_err_to_name(err));
    }
}

bool slr_play_crash_guard(void)
{
    return s_rtc_crashes >= 3;
}

esp_err_t slr_play_init(void)
{
    if (s_rtc_magic != RTC_MAGIC) {
        s_rtc_magic = RTC_MAGIC;
        s_rtc_playing = 0;
        s_rtc_crashes = 0;
    } else {
        const esp_reset_reason_t rr = esp_reset_reason();
        if ((rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT ||
             rr == ESP_RST_BROWNOUT) && s_rtc_playing) {
            s_rtc_crashes++;
        } else if (rr == ESP_RST_POWERON || rr == ESP_RST_SW || rr == ESP_RST_USB) {
            s_rtc_crashes = 0;
        }
        s_rtc_playing = 0;
    }

    /* Not malloc(): CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL would put 16 KiB in internal RAM. */
    s_state = heap_caps_calloc(1, STATE_BYTES, MALLOC_CAP_SPIRAM);
    s_cmd = xQueueCreate(1, sizeof(cmd_t));
    s_reply = xQueueCreate(1, sizeof(reply_t));
    s_api = xSemaphoreCreateMutex();
    if (s_state == NULL || s_cmd == NULL || s_reply == NULL || s_api == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(player_task, "slr_play", PLAYER_STACK, NULL, 5, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    s_inited = true;
    return ESP_OK;
}
