# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
"""Host tests for the ShieldNet start-up in main/sn_server.c: a port another
socket holds is reported in bind_errno and gets no mDNS record; a failed
socket() is reported the same way; every failure of the device start is
undone (heap back where it was, ASan clean) and not retried; the ShieldNet
record is added only once the port is bound, once, and sn_server_get_info's
mdns says whether it was (a record mDNS refused is not asked again; safe to
call before sn_server_start). Builds tools/sn_server_check.c with the real
sn_server.c and libshieldnet (device sources, POSIX OS layer) against stub
ESP-IDF headers written here. Needs libsodium >= 1.0.19 (libshieldnet's HKDF,
as its host/CMakeLists.txt says), found with pkg-config, ~/.local included."""

import errno
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SN = ROOT / "components" / "shieldnet" / "libshieldnet"

STUB = r"""#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
const char *esp_err_to_name(esp_err_t e);
void stub_log(const char *tag, const char *fmt, ...);
#define ESP_LOGE(tag, fmt, ...) stub_log(tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) stub_log(tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) stub_log(tag, fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) stub_log(tag, fmt, ##__VA_ARGS__)
#define ESP_RETURN_ON_ERROR(x, tag, msg) do { esp_err_t e_ = (x); if (e_ != ESP_OK) { stub_log(tag, msg); return e_; } } while (0)
#define ESP_RETURN_ON_FALSE(a, code, tag, msg) do { if (!(a)) { stub_log(tag, msg); return code; } } while (0)
#define MALLOC_CAP_8BIT (1u << 2)
#define MALLOC_CAP_SPIRAM (1u << 10)
#define MALLOC_CAP_INTERNAL (1u << 11)
void *heap_caps_malloc_prefer(size_t size, size_t num, ...);
typedef uint32_t TickType_t;
typedef long BaseType_t;
typedef unsigned long UBaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
typedef void *TaskHandle_t;
typedef struct stub_sem *SemaphoreHandle_t;
typedef struct { void *unused; } StaticSemaphore_t;
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *buf);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
void stub_crit(portMUX_TYPE *m, int enter);
#define taskENTER_CRITICAL(m) stub_crit((m), 1)
#define taskEXIT_CRITICAL(m) stub_crit((m), 0)
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                       TaskHandle_t *out);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);
void xTaskNotifyGive(TaskHandle_t t);
void vTaskDelay(TickType_t t);
TickType_t xTaskGetTickCount(void);
typedef struct { uint32_t addr; } esp_ip4_addr_t;
typedef struct { esp_ip4_addr_t ip, netmask, gw; } esp_netif_ip_info_t;
typedef struct { int unused; } wifi_ap_record_t;
typedef struct { const char *key; const char *value; } mdns_txt_item_t;
esp_err_t mdns_init(void);
esp_err_t mdns_hostname_set(const char *h);
esp_err_t mdns_instance_name_set(const char *i);
esp_err_t mdns_service_add(const char *instance, const char *service, const char *proto, uint16_t port,
                           mdns_txt_item_t txt[], size_t n);
esp_err_t mdns_service_txt_item_set(const char *service, const char *proto, const char *key, const char *value);
"""
STUB_FILES = ["esp_err.h", "esp_check.h", "esp_heap_caps.h", "esp_log.h", "esp_netif.h", "esp_wifi.h", "mdns.h",
              "driver/gpio.h", "freertos/FreeRTOS.h", "freertos/semphr.h", "freertos/task.h"]
SOCKETS = """#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
"""
# libshieldnet's device role: every src/*.c (shieldnet.cmake's SHIELDNET_SOURCES), KCP, LZ4, the POSIX OS layer.
LIB = sorted((SN / "src").glob("*.c")) + [SN / "vendor" / "ikcp.c", SN / "vendor" / "lz4.c",
                                         SN / "port" / "shieldnet_os_posix.c"]
WRAP = "-Wl,--wrap=socket,--wrap=shieldnet_mutex_create,--wrap=shieldnet_thread_create," \
       "--wrap=shieldnet_crit_init,--wrap=shieldnet_crit_enter"
FLAGS = ["-std=c11", "-O1", "-g", "-D_DEFAULT_SOURCE", "-DSN_SEND_QUEUE_MAX=6144", "-DLZ4_FAST_DEC_LOOP=0",
         "-pthread", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]


def sodium():
    """(cflags, libs) for libsodium >= 1.0.19, or None."""
    env = dict(os.environ)
    env["PKG_CONFIG_PATH"] = os.path.expanduser("~/.local/lib/pkgconfig") + ":" + env.get("PKG_CONFIG_PATH", "")

    def pc(*args):
        return subprocess.run(["pkg-config", *args, "libsodium"], capture_output=True, text=True, env=env)
    try:
        if pc("--atleast-version=1.0.19").returncode != 0:
            return None
    except FileNotFoundError:
        return None
    libdir = pc("--variable=libdir").stdout.strip()
    return pc("--cflags").stdout.split(), pc("--libs").stdout.split() + ["-Wl,-rpath," + libdir]


SODIUM = sodium()

# Each injection, and the reason device_init logs for it.
STAGES = [
    (["failalloc", 1], "no memory for the session buffers"),
    (["failalloc", 4], "no memory for the session buffers"),
    (["kdev", "err"], "no usable k_dev"),
    (["kdev", "zero"], "sn_device_init_kdev failed"),
    (["failmutex"], "sn_device_locks_init failed"),
    (["failthread"], "tick task failed"),
    (["failtask", "sn_agent"], "agent task failed"),
]


@unittest.skipUnless(SODIUM, "libsodium >= 1.0.19 not found by pkg-config (libshieldnet's host requirement)")
class SnServerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="snserver")
        inc = os.path.join(cls.dir, "stub")
        for name in STUB_FILES:
            p = os.path.join(inc, name)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w") as f:
                f.write('#include "idf_stub.h"\n')
        with open(os.path.join(inc, "idf_stub.h"), "w") as f:
            f.write(STUB)
        os.makedirs(os.path.join(inc, "lwip"))
        with open(os.path.join(inc, "lwip", "sockets.h"), "w") as f:
            f.write(SOCKETS)
        cflags, libs = SODIUM
        sn_inc = ["-I", str(SN / "include"), "-I", str(SN / "include" / "shieldnet"), "-I", str(SN / "port"),
                  "-I", str(SN / "vendor")]
        obj = os.path.join(cls.dir, "obj")
        os.mkdir(obj)
        # libshieldnet as its own build compiles it (no -Werror: the vendored KCP warns)
        r = subprocess.run(["gcc", *FLAGS, *cflags, *sn_inc, "-I", str(SN / "src"), "-c", *map(str, LIB)],
                           cwd=obj, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("libshieldnet build failed:\n" + r.stderr)
        cls.exe = os.path.join(cls.dir, "sn_server_check")
        objs = sorted(str(p) for p in Path(obj).glob("*.o"))
        cmd = ["gcc", *FLAGS, "-Wall", "-Wextra", "-Werror", WRAP, *cflags, "-I", inc, "-I", "main", *sn_inc,
               "main/sn_server.c", "tools/sn_server_check.c", *objs, *libs, "-o", cls.exe]
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("harness build failed:\n" + r.stderr)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def run_h(self, *cmds):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
        r = subprocess.run([self.exe, *map(str, cmds)], cwd=ROOT, capture_output=True, text=True, env=env,
                           timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.split("\n"), r.stderr

    def lines(self, out, head):
        """Every `head k=v ...` line as a dict."""
        return [dict(kv.split("=", 1) for kv in x.split()[1:]) for x in out if x.startswith(head + " ")]

    # ---- tests ----

    def test_bound_port_advertised_once(self):
        out, _ = self.run_h("freeport", "start", "ip", "wait", "listening", "sleep", 1500, "info", "mdns")
        self.assertEqual(self.lines(out, "info"),
                         [{"running": "1", "listening": "1", "failed": "0", "bind_errno": "0", "mdns": "1"}])
        m = self.lines(out, "mdns")[0]
        self.assertEqual((m["adds"], m["unbound"], m["ok"]), ("1", "0", "1"))

    def test_busy_port_reports_bind_errno_without_record(self):
        """Plan 012 operator case 3 on the host: errno 98 here, 112 on lwIP."""
        out, err = self.run_h("busyport", "start", "ip", "wait", "errno", "sleep", 1500, "label", "bb", "info",
                              "mdns")
        self.assertEqual(self.lines(out, "info"),
                         [{"running": "1", "listening": "0", "failed": "0", "bind_errno": str(errno.EADDRINUSE),
                           "mdns": "0"}])
        m = self.lines(out, "mdns")[0]
        self.assertEqual((m["adds"], m["txt"]), ("0", "0"))
        self.assertGreaterEqual(err.count("failed (errno %d)" % errno.EADDRINUSE), 2)  # retried every second

    def test_socket_failure_reported_then_cleared(self):
        out, _ = self.run_h("freeport", "failsocket", errno.EMFILE, "start", "ip", "wait", "errno", "info",
                            "wait", "listening", "wait", "record", "info")
        self.assertEqual(self.lines(out, "info"),
                         [{"running": "1", "listening": "0", "failed": "0", "bind_errno": str(errno.EMFILE),
                           "mdns": "0"},
                          {"running": "1", "listening": "1", "failed": "0", "bind_errno": "0", "mdns": "1"}])

    def test_label_rewrites_published_record(self):
        out, _ = self.run_h("freeport", "start", "ip", "wait", "record", "label", "bench", "mdns")
        m = self.lines(out, "mdns")[0]
        self.assertEqual((m["adds"], m["txt"], m["label"]), ("1", "1", "bench"))

    def test_failed_start_is_undone_and_not_retried(self):
        """Plan 012 operator cases 5-7 on the host: each stage of device_init failing."""
        for inject, why in STAGES:
            with self.subTest(inject=inject):
                out, err = self.run_h("freeport", *inject, "start", "ip", "wait", "failed", "sleep", 300, "ip",
                                      "sleep", 500, "info", "mdns", "heap", "log")
                self.assertIn(why + ": ShieldNet not started", err)
                self.assertEqual(self.lines(out, "info"),
                                 [{"running": "0", "listening": "0", "failed": "1", "bind_errno": "0",
                                   "mdns": "0"}])
                self.assertIn("heap 0", out)  # every buffer, lock, signal and thread the start made is gone
                self.assertEqual(self.lines(out, "log"), [{"notstarted": "1"}])  # the second address: no retry
                self.assertEqual(self.lines(out, "mdns")[0]["adds"], "0")

    def test_refused_record_reported_not_retried(self):
        # refused once: mdns stays false while the port is bound, and the record is not asked for again
        out, err = self.run_h("freeport", "failmdns", 1, "start", "ip", "wait", "listening", "sleep", 1500, "info",
                              "mdns")
        self.assertEqual(self.lines(out, "info"),
                         [{"running": "1", "listening": "1", "failed": "0", "bind_errno": "0", "mdns": "0"}])
        m = self.lines(out, "mdns")[0]
        self.assertEqual((m["adds"], m["unbound"], m["ok"]), ("1", "0", "0"))
        self.assertEqual(err.count("mDNS service failed"), 1)

    def test_info_before_start(self):
        # setup mode, or Wi-Fi not started: no sn_server_start, but the OLED task still reads the status
        out, _ = self.run_h("info")
        self.assertEqual(self.lines(out, "info"),
                         [{"running": "0", "listening": "0", "failed": "0", "bind_errno": "0", "mdns": "0"}])


if __name__ == "__main__":
    unittest.main()
