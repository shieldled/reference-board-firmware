# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for the SD recorder main/slr_rec.c: the counts it reports when a
recording ends, the END record's time, and no recording while an upload
replace is unsettled. Builds tools/slr_rec_check.c with the real slr_rec.c,
slr_files.c, sd_replace.c and the .slr codec against stub ESP-IDF headers
written here; reads the files with tools/slr.py."""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import slr  # noqa: E402

STUB = r"""#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_NOT_FINISHED 0x10C
#define ESP_ERR_NOT_ALLOWED 0x10D
#define CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL 32768
#define MALLOC_CAP_SPIRAM 1u
#define MALLOC_CAP_INTERNAL 2u
#define MALLOC_CAP_DMA 4u
void *heap_caps_malloc(size_t n, uint32_t caps);
void *heap_caps_aligned_alloc(size_t align, size_t n, uint32_t caps);
void heap_caps_free(void *p);
size_t heap_caps_get_free_size(uint32_t caps);
void stub_log(const char *tag, const char *fmt, ...);
#define ESP_LOGE(tag, fmt, ...) stub_log(tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) stub_log(tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) stub_log(tag, fmt, ##__VA_ARGS__)
uint32_t esp_random(void);
int64_t esp_timer_get_time(void);
typedef uint32_t TickType_t;
typedef long BaseType_t;
typedef unsigned long UBaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
typedef struct stub_q *QueueHandle_t;
typedef struct stub_q *SemaphoreHandle_t;
typedef void *TaskHandle_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
void stub_crit(portMUX_TYPE *m, int enter);
#define portENTER_CRITICAL(m) stub_crit((m), 1)
#define portEXIT_CRITICAL(m) stub_crit((m), 0)
void stub_abort(const char *what);
#define configASSERT(x) do { if (!(x)) stub_abort(#x); } while (0)
QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t size);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q);
void vQueueDelete(QueueHandle_t q);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateCounting(UBaseType_t max, UBaseType_t init);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
void vSemaphoreDelete(SemaphoreHandle_t s);
TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t s);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                       TaskHandle_t *out);
TickType_t xTaskGetTickCount(void);
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t);
typedef struct { void *unused; } StaticSemaphore_t;
#define xSemaphoreCreateMutexStatic(buf) ((void)(buf), xSemaphoreCreateMutex())
"""
STUB_FILES = ["esp_err.h", "esp_check.h", "esp_heap_caps.h", "esp_log.h", "esp_random.h", "esp_timer.h",
              "sdkconfig.h", "driver/gpio.h", "freertos/FreeRTOS.h", "freertos/queue.h", "freertos/semphr.h",
              "freertos/task.h"]

# Pixels per frame: 4 strips x 16 LEDs (the harness default layout). Every byte
# of a frame is the same, so LZ4 makes each frame tiny.
PX = 64
NAME = "t.slr"


class SlrRecTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="slrrec")
        inc = os.path.join(cls.dir, "stub")
        for name in STUB_FILES:
            p = os.path.join(inc, name)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w") as f:
                f.write('#include "idf_stub.h"\n')
        with open(os.path.join(inc, "idf_stub.h"), "w") as f:
            f.write(STUB)
        cls.exe = os.path.join(cls.dir, "slr_rec_check")
        cmd = ["gcc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-D_DEFAULT_SOURCE",
               "-DLZ4_FAST_DEC_LOOP=0", "-pthread", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
               "-Wl,--wrap=open,--wrap=stat,--wrap=remove,--wrap=write",
               "-I", inc, "-I", "main", "-I", "components/slr/include",
               "-I", "components/shieldnet/libshieldnet/vendor",
               "main/slr_rec.c", "main/slr_files.c", "main/sd_replace.c", "components/slr/slr_format.c",
               "components/shieldnet/libshieldnet/vendor/lz4.c", "tools/slr_rec_check.c", "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)
        cls.count = 0

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    # ---- helpers ----

    def card(self, files=()):
        SlrRecTest.count += 1
        d = os.path.join(self.dir, "c%d" % SlrRecTest.count)
        os.mkdir(d)
        for name in files:
            with open(os.path.join(d, name), "wb") as f:
                f.write(b"x")
        return d

    def run_h(self, d, *cmds):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        r = subprocess.run([self.exe, d, *map(str, cmds)], cwd=ROOT, capture_output=True, text=True, env=env,
                           timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.split("\n")

    def status(self, out):
        line = [x for x in out if x.startswith("status ")][-1]
        head, _, reason = line.partition(" reason=")
        st = dict(kv.split("=", 1) for kv in head.split()[1:])
        st["reason"] = reason
        return st

    def records(self, path):
        """(frames, end t_us or None, how the file ends)."""
        gen = slr.iter_records(path)
        frames, end_t = 0, None
        while True:
            try:
                _, typ, t_us, _, _ = next(gen)
            except StopIteration as stop:
                return frames, end_t, stop.value[0]
            if typ == slr.TYPE_FRAME:
                frames += 1
            elif typ == slr.TYPE_END:
                end_t = t_us

    def frames(self, n, t0=1_000_000, step=40_000):
        """n frames, step apart from t0, each taken by the writer before the next (none dropped)."""
        cmds = []
        for k in range(n):
            cmds += ["clock", t0 + k * step, "push", PX, k % 7 + 1, "idle"]
        return cmds

    # ---- tests ----

    def test_clean_stop_counts_match_file(self):
        d = self.card()
        out = self.run_h(d, "init", "start", NAME, *self.frames(30), "idle", "stop", "status")
        self.assertIn("stop 1", out)
        st = self.status(out)
        self.assertEqual(st["reason"], "stopped")
        frames, end_t, how = self.records(os.path.join(d, NAME))
        self.assertEqual((frames, how), (30, "complete"))
        self.assertEqual(int(st["frames"]), 30)
        self.assertEqual(int(st["bytes"]), os.path.getsize(os.path.join(d, NAME)))

    def test_write_error_counts_only_what_the_file_got(self):
        """A failed write: frames and bytes reported are those in the file, not those staged."""
        for label, fault in (("failed write", "failwrite"), ("short write", "shortwrite")):
            with self.subTest(label):
                d = self.card()
                # 1500 tiny frames cross several 16 KiB stage flushes; the 3rd write fails
                out = self.run_h(d, "init", "start", NAME, fault, 3, *self.frames(1500, step=100), "idle", "status")
                st = self.status(out)
                self.assertEqual(st["reason"], "write error")
                path = os.path.join(d, NAME)
                frames, end_t, how = self.records(path)
                self.assertIsNone(end_t)
                self.assertGreater(frames, 0)
                self.assertLess(frames, 1500)
                self.assertEqual(int(st["bytes"]), os.path.getsize(path))
                self.assertLessEqual(int(st["frames"]), frames)
                self.assertGreater(int(st["frames"]), 0)

    def test_end_is_the_stop_request_time(self):
        """The writer is busy 4 s (under the 5 s stop wait) before it takes the STOP: END keeps the stop time."""
        d = self.card()
        out = self.run_h(d, "init", "start", NAME, *self.frames(10), "idle", "hold",
                         "clock", 1_500_000, "stopbg", "clock", 5_500_000, "release", "join", "status")
        self.assertIn("stop 1", out)
        frames, end_t, how = self.records(os.path.join(d, NAME))
        self.assertEqual((frames, how), (10, "complete"))
        self.assertEqual(end_t, 500_000)

    def test_end_never_before_last_frame(self):
        """A frame stamped after the stop request (the clock here goes back to show it): END equals its time."""
        d = self.card()
        out = self.run_h(d, "init", "start", NAME, *self.frames(10), "idle", "clock", 1_100_000, "stop")
        self.assertIn("stop 1", out)
        frames, end_t, how = self.records(os.path.join(d, NAME))
        self.assertEqual((frames, how), (10, "complete"))
        self.assertEqual(end_t, 360_000)

    def test_end_on_layout_change_is_that_frame_time(self):
        d = self.card()
        out = self.run_h(d, "init", "start", NAME, *self.frames(10), "idle", "hold",
                         "layout", 3, 0, "clock", 1_700_000, "push", PX, 9, "clock", 9_000_000, "release", "idle",
                         "status")
        self.assertEqual(self.status(out)["reason"], "layout changed")
        frames, end_t, how = self.records(os.path.join(d, NAME))
        self.assertEqual((frames, how), (10, "complete"))
        self.assertEqual(end_t, 700_000)

    def test_no_start_while_upload_journal_exists(self):
        """A recording must not take the name an unsettled replace may give back."""
        d = self.card(["~upload.jnl", "~upload.old", "~upload.tmp"])
        out = self.run_h(d, "init", "start", "rec0001.slr", "status")
        self.assertIn("start %d" % 0x10D, out)
        self.assertFalse(os.path.exists(os.path.join(d, "rec0001.slr")))
        self.assertEqual(sorted(os.listdir(d)), ["~upload.jnl", "~upload.old", "~upload.tmp"])
        d = self.card(["~upload.old", "~upload.tmp"])
        out = self.run_h(d, "init", "start", "rec0001.slr", "clock", 1_000_000, "push", PX, 1, "idle", "stop")
        self.assertIn("start 0", out)
        self.assertTrue(os.path.exists(os.path.join(d, "rec0001.slr")))


if __name__ == "__main__":
    unittest.main()
