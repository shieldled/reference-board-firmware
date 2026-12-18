/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/sn_server.c's start-up: the device init and its
 * unwind, the UDP bind and the mDNS record. Built with libshieldnet (device
 * sources, its POSIX OS layer) by tools/test_sn_server.py, which writes the
 * ESP-IDF stub headers this file implements. sn_rx and sn_agent are threads.
 * Linked with --wrap=socket,shieldnet_mutex_create,shieldnet_thread_create,
 * shieldnet_crit_init,shieldnet_crit_enter.
 *   sn_server_check <command>...
 *   freeport / busyport   the port sn_server_start gets: free, or bound here first
 *   failalloc <k>         the k-th heap_caps_malloc_prefer from now returns NULL
 *   kdev zero|err         the 2nd config_get_kdev gives an all-zero k_dev / ESP_FAIL
 *   failmutex             shieldnet_mutex_create returns NULL
 *   failthread            shieldnet_thread_create fails
 *   failtask <name>       xTaskCreate(<name>) fails
 *   failsocket <errno>    the next socket() fails with <errno>
 *   failmdns <k>          the k-th _sled_s3 mdns_service_add from now fails
 *   start                 sn_server_start(port, "lbl"), prints "start <rc>"
 *   ip                    sn_server_on_ip(10.0.0.2/24); the first one takes the heap baseline
 *   wait listening|failed|errno|record   up to 5 s (record: sn_server_get_info reports mdns)
 *   sleep <ms>
 *   label <s>             sn_server_set_label
 *   info                  "info running=.. listening=.. failed=.. bind_errno=.. mdns=.."
 *   mdns                  "mdns adds=.. unbound=.. ok=.. txt=.. label=.."
 *   heap                  "heap <bytes allocated now minus at the first ip>"
 *   log                   "log notstarted=<n>" */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "sodium.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"
#include "shieldnet_os.h"
#include "sn_server.h"

size_t __sanitizer_get_current_allocated_bytes(void); /* the ASan runtime's */

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static atomic_long g_alloc_fail = -1, g_mdns_fail = -1;
static atomic_int g_sock_fail, g_kdev_mode, g_kdev_calls, g_mutex_fail, g_thread_fail;
static char g_task_fail[16];
static int g_adds, g_unbound, g_ok, g_txt, g_notstarted;
static char g_label[80];

/* ---- ESP-IDF ------------------------------------------------------------ */

const char *esp_err_to_name(esp_err_t e) { return e == ESP_OK ? "ESP_OK" : "ERR"; }

void stub_log(const char *tag, const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s: %s\n", tag, line);
    if (strstr(line, "ShieldNet not started")) {
        pthread_mutex_lock(&g_m);
        g_notstarted++;
        pthread_mutex_unlock(&g_m);
    }
}

void *heap_caps_malloc_prefer(size_t size, size_t num, ...)
{
    (void)num;
    if (atomic_fetch_sub(&g_alloc_fail, 1) == 1) {
        return NULL;
    }
    return malloc(size);
}

struct stub_sem { pthread_mutex_t m; };
static struct stub_sem g_sem = { PTHREAD_MUTEX_INITIALIZER };
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *buf) { (void)buf; return &g_sem; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t w) { (void)w; pthread_mutex_lock(&s->m); return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { pthread_mutex_unlock(&s->m); return pdTRUE; }

static pthread_mutex_t g_crit = PTHREAD_MUTEX_INITIALIZER;
void stub_crit(portMUX_TYPE *m, int enter)
{
    (void)m;
    if (enter) {
        pthread_mutex_lock(&g_crit);
    } else {
        pthread_mutex_unlock(&g_crit);
    }
}

/* Static slots, not malloc: an allocation freed by the new thread would land
 * after the heap baseline. */
struct task { void (*fn)(void *); void *arg; };
static struct task g_tasks[4];
static atomic_int g_ntasks, g_started;
static void *trampoline(void *p)
{
    struct task *t = p;
    atomic_fetch_add(&g_started, 1); /* ASan's thread set-up (a malloc and its free) is done */
    t->fn(t->arg);
    return NULL;
}

BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                       TaskHandle_t *out)
{
    (void)stack; (void)prio;
    if (strcmp(name, g_task_fail) == 0) {
        return 0;
    }
    struct task *t = &g_tasks[atomic_fetch_add(&g_ntasks, 1)];
    t->fn = fn;
    t->arg = arg;
    pthread_t th;
    pthread_create(&th, NULL, trampoline, t);
    pthread_detach(th);
    if (out) {
        *out = (TaskHandle_t)(uintptr_t)1;
    }
    return pdPASS;
}

uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait) { (void)clear; usleep(wait * 1000u); return 0; }
void xTaskNotifyGive(TaskHandle_t t) { (void)t; }
void vTaskDelay(TickType_t t) { usleep(t * 1000u); }
TickType_t xTaskGetTickCount(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (TickType_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* ---- mDNS ---------------------------------------------------------------- */

esp_err_t mdns_init(void) { return ESP_OK; }
esp_err_t mdns_hostname_set(const char *h) { (void)h; return ESP_OK; }
esp_err_t mdns_instance_name_set(const char *i) { (void)i; return ESP_OK; }

esp_err_t mdns_service_add(const char *instance, const char *service, const char *proto, uint16_t port,
                           mdns_txt_item_t txt[], size_t n)
{
    (void)instance; (void)proto; (void)port; (void)txt; (void)n;
    if (strcmp(service, SN_SERVER_MDNS_SERVICE) != 0) {
        return ESP_OK;
    }
    sn_server_info_t i;
    sn_server_get_info(&i);
    bool fail = atomic_fetch_sub(&g_mdns_fail, 1) == 1;
    pthread_mutex_lock(&g_m);
    g_adds++;
    g_unbound += !i.listening;
    g_ok += !fail;
    pthread_mutex_unlock(&g_m);
    return fail ? ESP_ERR_NO_MEM : ESP_OK;
}

esp_err_t mdns_service_txt_item_set(const char *service, const char *proto, const char *key, const char *value)
{
    (void)service; (void)proto; (void)key;
    pthread_mutex_lock(&g_m);
    g_txt++;
    snprintf(g_label, sizeof(g_label), "%s", value);
    pthread_mutex_unlock(&g_m);
    return ESP_OK;
}

/* ---- the firmware's other modules ---------------------------------------- */

esp_err_t config_get_kdev(uint8_t k_dev[32], uint8_t device_id[8])
{
    int call = atomic_fetch_add(&g_kdev_calls, 1) + 1;
    memset(device_id, 0, 8);
    device_id[0] = 0x5a;
    memset(k_dev, 0x11, 32);
    if (call == 2 && atomic_load(&g_kdev_mode) == 1) {
        memset(k_dev, 0, 32);
    }
    if (call == 2 && atomic_load(&g_kdev_mode) == 2) {
        return ESP_FAIL;
    }
    return ESP_OK;
}
void config_device_id(uint8_t device_id[8]) { memset(device_id, 0, 8); device_id[0] = 0x5a; }
void leds_get_geometry(uint16_t *leds, bool *rgbw) { *leds = 16; *rgbw = false; }
void leds_set_brightness(uint8_t b) { (void)b; }
void leds_set_output_enabled(bool on) { (void)on; }
bool leds_publish(const uint8_t *px, int n) { (void)px; (void)n; return true; }
uint64_t leds_get_refreshes(void) { return 0; }
uint32_t leds_get_refresh_errors(void) { return 0; }
bool leds_get_output_enabled(void) { return true; }
uint8_t leds_get_brightness(void) { return 255; }
void slr_rec_push(const uint8_t *px, int n) { (void)px; (void)n; }
const char *net_hostname(void) { return "sled-test"; }

/* ---- libc and libshieldnet seams ----------------------------------------- */

int __real_socket(int d, int t, int p);
int __wrap_socket(int d, int t, int p)
{
    int e = atomic_exchange(&g_sock_fail, 0);
    if (e) {
        errno = e;
        return -1;
    }
    return __real_socket(d, t, p);
}

shieldnet_mutex_t *__real_shieldnet_mutex_create(void);
shieldnet_mutex_t *__wrap_shieldnet_mutex_create(void)
{
    return atomic_load(&g_mutex_fail) ? NULL : __real_shieldnet_mutex_create();
}

bool __real_shieldnet_thread_create(shieldnet_thread_fn fn, const char *name, size_t stack, void *arg, int prio,
                                    int core, shieldnet_thread_t **out);
bool __wrap_shieldnet_thread_create(shieldnet_thread_fn fn, const char *name, size_t stack, void *arg, int prio,
                                    int core, shieldnet_thread_t **out)
{
    if (atomic_load(&g_thread_fail)) {
        return false;
    }
    return __real_shieldnet_thread_create(fn, name, stack, arg, prio, core, out);
}

/* On the board an uninitialised rec_lock (a zero portMUX) spins until the
 * interrupt watchdog fires; a zeroed pthread mutex would just work. */
static shieldnet_crit_t *g_crit_ready[4];
void __real_shieldnet_crit_init(shieldnet_crit_t *c);
void __wrap_shieldnet_crit_init(shieldnet_crit_t *c)
{
    for (int i = 0; i < 4; i++) {
        if (g_crit_ready[i] == NULL || g_crit_ready[i] == c) {
            g_crit_ready[i] = c;
            break;
        }
    }
    __real_shieldnet_crit_init(c);
}
void __real_shieldnet_crit_enter(shieldnet_crit_t *c);
void __wrap_shieldnet_crit_enter(shieldnet_crit_t *c)
{
    for (int i = 0; i < 4; i++) {
        if (g_crit_ready[i] == c) {
            __real_shieldnet_crit_enter(c);
            return;
        }
    }
    fprintf(stderr, "rec_lock taken before shieldnet_crit_init\n");
    abort();
}

/* ---- commands ------------------------------------------------------------ */

static int udp_port(int keep)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_ANY) };
    socklen_t l = sizeof(a);
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || getsockname(fd, (struct sockaddr *)&a, &l) != 0) {
        perror("udp_port");
        exit(2);
    }
    if (!keep) {
        close(fd);
    }
    return ntohs(a.sin_port);
}

static bool cond(const char *what)
{
    sn_server_info_t i;
    sn_server_get_info(&i);
    if (strcmp(what, "listening") == 0) return i.listening;
    if (strcmp(what, "failed") == 0) return i.failed;
    if (strcmp(what, "errno") == 0) return i.bind_errno != 0;
    if (strcmp(what, "record") == 0) return i.mdns;
    fprintf(stderr, "wait: %s?\n", what);
    exit(2);
}

static void *warm_fn(void *p) { usleep(20000); return p; }

int main(int argc, char **argv)
{
    static char out[4096];
    setvbuf(stdout, out, _IOLBF, sizeof(out));
    if (sodium_init() < 0) {
        return 2;
    }
    /* glibc keeps an exited thread's stack and its TLS block for the next
     * thread: start and reap three at once now (sn_rx, sn_agent, the tick),
     * so no thread started later allocates one after the heap baseline. */
    pthread_t warm[3];
    for (int i = 0; i < 3; i++) {
        pthread_create(&warm[i], NULL, warm_fn, NULL);
    }
    for (int i = 0; i < 3; i++) {
        pthread_join(warm[i], NULL);
    }
    int port = 0;
    size_t base = 0;
    bool have_base = false;
    for (int k = 1; k < argc; k++) {
        const char *c = argv[k];
        if (strcmp(c, "freeport") == 0) {
            port = udp_port(0);
        } else if (strcmp(c, "busyport") == 0) {
            port = udp_port(1);
        } else if (strcmp(c, "failalloc") == 0) {
            atomic_store(&g_alloc_fail, atol(argv[++k]));
        } else if (strcmp(c, "kdev") == 0) {
            atomic_store(&g_kdev_mode, strcmp(argv[++k], "zero") == 0 ? 1 : 2);
        } else if (strcmp(c, "failmutex") == 0) {
            atomic_store(&g_mutex_fail, 1);
        } else if (strcmp(c, "failthread") == 0) {
            atomic_store(&g_thread_fail, 1);
        } else if (strcmp(c, "failtask") == 0) {
            snprintf(g_task_fail, sizeof(g_task_fail), "%s", argv[++k]);
        } else if (strcmp(c, "failsocket") == 0) {
            atomic_store(&g_sock_fail, atoi(argv[++k]));
        } else if (strcmp(c, "failmdns") == 0) {
            atomic_store(&g_mdns_fail, atol(argv[++k]));
        } else if (strcmp(c, "start") == 0) {
            printf("start %d\n", (int)sn_server_start((uint16_t)port, "lbl"));
        } else if (strcmp(c, "ip") == 0) {
            if (!have_base) {
                while (atomic_load(&g_started) < atomic_load(&g_ntasks)) {
                    usleep(1000); /* sn_rx still starting: its set-up would straddle the baseline */
                }
                base = __sanitizer_get_current_allocated_bytes();
                have_base = true;
            }
            esp_netif_ip_info_t ip = { 0 };
            ip.ip.addr = inet_addr("10.0.0.2");
            ip.netmask.addr = inet_addr("255.255.255.0");
            sn_server_on_ip(&ip);
        } else if (strcmp(c, "wait") == 0) {
            const char *what = argv[++k];
            for (int i = 0; i < 500 && !cond(what); i++) {
                usleep(10000);
            }
        } else if (strcmp(c, "sleep") == 0) {
            usleep((useconds_t)atoi(argv[++k]) * 1000u);
        } else if (strcmp(c, "label") == 0) {
            sn_server_set_label(argv[++k]);
        } else if (strcmp(c, "info") == 0) {
            sn_server_info_t i;
            sn_server_get_info(&i);
            printf("info running=%d listening=%d failed=%d bind_errno=%d mdns=%d\n", i.running, i.listening,
                   i.failed, i.bind_errno, i.mdns);
        } else if (strcmp(c, "mdns") == 0) {
            pthread_mutex_lock(&g_m);
            printf("mdns adds=%d unbound=%d ok=%d txt=%d label=%s\n", g_adds, g_unbound, g_ok, g_txt, g_label);
            pthread_mutex_unlock(&g_m);
        } else if (strcmp(c, "heap") == 0) {
            printf("heap %ld\n", (long)(__sanitizer_get_current_allocated_bytes() - base));
        } else if (strcmp(c, "log") == 0) {
            pthread_mutex_lock(&g_m);
            printf("log notstarted=%d\n", g_notstarted);
            pthread_mutex_unlock(&g_m);
        } else {
            fprintf(stderr, "unknown command %s\n", c);
            return 2;
        }
    }
    fflush(stdout);
    _exit(0);
}
