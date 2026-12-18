/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/slr_rec.c (with main/slr_files.c, main/sd_replace.c
 * and the .slr codec), driven by tools/test_slr_rec.py, which writes the
 * ESP-IDF/FreeRTOS stub headers this file implements.
 *   slr_rec_check <dir> <command>...
 * The writer task is a thread; FreeRTOS queues and semaphores are a mutex and
 * a condition variable; esp_timer_get_time() is a clock only the commands
 * move. Linked with --wrap=open,stat,remove,write: "/sdcard/x" is <dir>/x, and
 * a write() can be made to fail. Commands, run in order:
 *   init                  slr_rec_init(), prints "init <code>"
 *   layout <leds> <rgbw>  what leds_get_count()/leds_get_rgbw() return
 *   clock <us>            set the clock
 *   start <name>          slr_rec_start(), prints "start <code>"
 *   push <n> <byte>       slr_rec_push() of n pixels, every byte <byte>
 *   idle                  wait until the writer waits on an empty queue
 *   hold / release        the writer takes nothing from its queue while held
 *   stop                  slr_rec_stop(), prints "stop <0|1>"
 *   stopbg / join         slr_rec_stop() on a thread: return once its item is queued / print "stop <0|1>"
 *   failwrite <k>         the k-th write() from now fails (EIO, nothing written)
 *   shortwrite <k>        the k-th write() from now writes half and returns that
 *   status                prints "status on=.. frames=.. bytes=.. reason=.." */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "leds.h"
#include "sd_card.h"
#include "slr_rec.h"

#define MOUNT "/sdcard"

static const char *g_dir;
static atomic_llong g_now;
static atomic_int g_leds = 16;
static atomic_bool g_rgbw;
static atomic_long g_write_n, g_fail_at = -1, g_short_at = -1;

/* ---- FreeRTOS: one mutex and condition variable for every queue ---------- */

struct stub_q {
    size_t size, cap, count, head;
    unsigned char *buf;
    bool big;        /* item size > 1: the recorder's work queue */
    long sends;
};

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static bool g_hold, g_waiting;
static struct stub_q *g_big;

static struct stub_q *q_new(size_t cap, size_t size, size_t count)
{
    struct stub_q *q = calloc(1, sizeof(*q));
    q->cap = cap;
    q->size = size;
    q->count = count;
    q->big = size > 1;
    q->buf = size > 0 ? calloc(cap, size) : NULL;
    if (q->big) {
        g_big = q;
    }
    return q;
}

QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t size) { return q_new(len, size, 0); }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return q_new(1, 0, 1); }
SemaphoreHandle_t xSemaphoreCreateCounting(UBaseType_t max, UBaseType_t init) { return q_new(max, 0, init); }
void vQueueDelete(QueueHandle_t q) { free(q->buf); free(q); }
void vSemaphoreDelete(SemaphoreHandle_t s) { vQueueDelete(s); }

BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    (void)wait;
    pthread_mutex_lock(&g_mu);
    BaseType_t ok = pdFALSE;
    if (q->count < q->cap) {
        if (q->size > 0) {
            memcpy(q->buf + ((q->head + q->count) % q->cap) * q->size, item, q->size);
        }
        q->count++;
        q->sends++;
        ok = pdTRUE;
        pthread_cond_broadcast(&g_cv);
    }
    pthread_mutex_unlock(&g_mu);
    return ok;
}

/* Blocks while empty (or held). Nothing moves the clock while it waits, so a
 * finite wait never times out: only a wait of 0 returns pdFALSE. */
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    pthread_mutex_lock(&g_mu);
    while (q->count == 0 || (q->big && g_hold)) {
        if (wait == 0) {
            pthread_mutex_unlock(&g_mu);
            return pdFALSE;
        }
        if (q->big) {
            g_waiting = true;
            pthread_cond_broadcast(&g_cv);
        }
        pthread_cond_wait(&g_cv, &g_mu);
        if (q->big) {
            g_waiting = false;
        }
    }
    if (q->size > 0) {
        memcpy(item, q->buf + q->head * q->size, q->size);
    }
    q->head = (q->head + 1) % q->cap;
    q->count--;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    return pdTRUE;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait) { return xQueueReceive(s, NULL, wait); }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { return xQueueSend(s, NULL, 0); }

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q)
{
    pthread_mutex_lock(&g_mu);
    UBaseType_t n = q->count;
    pthread_mutex_unlock(&g_mu);
    return n;
}

TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t s) { (void)s; return NULL; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return (TaskHandle_t)1; }
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t) { (void)t; return 0; }
TickType_t xTaskGetTickCount(void) { return (TickType_t)(atomic_load(&g_now) / 1000); }

static void (*g_task_fn)(void *);

static void *task_main(void *arg)
{
    g_task_fn(arg);
    return NULL;
}

BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                       TaskHandle_t *out)
{
    (void)name; (void)stack; (void)prio;
    pthread_t t;
    g_task_fn = fn;
    if (pthread_create(&t, NULL, task_main, arg) != 0) {
        return pdFALSE;
    }
    pthread_detach(t);
    *out = (TaskHandle_t)1;
    return pdPASS;
}

static pthread_mutex_t g_crit = PTHREAD_MUTEX_INITIALIZER;
void stub_crit(portMUX_TYPE *m, int enter)
{
    (void)m;
    enter ? pthread_mutex_lock(&g_crit) : pthread_mutex_unlock(&g_crit);
}

void stub_abort(const char *what)
{
    fprintf(stderr, "configASSERT(%s)\n", what);
    abort();
}

/* ---- the rest of ESP-IDF and the firmware --------------------------------- */

void stub_log(const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s: ", tag);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

int64_t esp_timer_get_time(void) { return atomic_load(&g_now); }
uint32_t esp_random(void) { return 0x5EED1234u; }
void *heap_caps_malloc(size_t n, uint32_t caps) { (void)caps; return malloc(n); }
void heap_caps_free(void *p) { free(p); }
size_t heap_caps_get_free_size(uint32_t caps) { (void)caps; return 1u << 30; }

void *heap_caps_aligned_alloc(size_t align, size_t n, uint32_t caps)
{
    (void)caps;
    void *p = NULL;
    return posix_memalign(&p, align < sizeof(void *) ? sizeof(void *) : align, n) == 0 ? p : NULL;
}

uint16_t leds_get_count(void) { return (uint16_t)atomic_load(&g_leds); }
bool leds_get_rgbw(void) { return atomic_load(&g_rgbw); }
bool sd_card_is_mounted(void) { return true; }

#if defined(__GLIBC__) && (__GLIBC__ < 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ < 38))
size_t strlcpy(char *dst, const char *src, size_t cap)
{
    size_t n = strlen(src);
    if (cap > 0) {
        size_t c = n < cap - 1 ? n : cap - 1;
        memcpy(dst, src, c);
        dst[c] = '\0';
    }
    return n;
}
#endif

/* ---- file calls: /sdcard is <dir>, write() faults ------------------------- */

int __real_open(const char *path, int flags, ...);
int __real_stat(const char *path, struct stat *st);
int __real_remove(const char *path);
ssize_t __real_write(int fd, const void *buf, size_t n);

static const char *map(const char *path, char *out, size_t cap)
{
    if (strncmp(path, MOUNT "/", sizeof(MOUNT)) == 0) {
        snprintf(out, cap, "%s/%s", g_dir, path + sizeof(MOUNT));
        return out;
    }
    return path;
}

int __wrap_open(const char *path, int flags, ...)
{
    char p[512];
    va_list ap;
    va_start(ap, flags);
    int mode = va_arg(ap, int);
    va_end(ap);
    return __real_open(map(path, p, sizeof(p)), flags, mode | 0600);
}

int __wrap_stat(const char *path, struct stat *st)
{
    char p[512];
    return __real_stat(map(path, p, sizeof(p)), st);
}

int __wrap_remove(const char *path)
{
    char p[512];
    return __real_remove(map(path, p, sizeof(p)));
}

ssize_t __wrap_write(int fd, const void *buf, size_t n)
{
    long k = atomic_fetch_add(&g_write_n, 1) + 1;
    if (k == atomic_load(&g_fail_at)) {
        errno = EIO;
        return -1;
    }
    if (k == atomic_load(&g_short_at) && n > 1) {
        return __real_write(fd, buf, n / 2);
    }
    return __real_write(fd, buf, n);
}

/* ---- commands --------------------------------------------------------------- */

static void wait_idle(void)
{
    pthread_mutex_lock(&g_mu);
    while (!(g_waiting && (g_big->count == 0 || g_hold))) {
        pthread_cond_wait(&g_cv, &g_mu);
    }
    pthread_mutex_unlock(&g_mu);
}

static void *stop_thread(void *arg)
{
    (void)arg;
    return (void *)(intptr_t)slr_rec_stop();
}

int main(int argc, char **argv)
{
    static uint8_t px[4096 * 4];
    pthread_t bg;
    if (argc < 2) {
        fprintf(stderr, "usage: slr_rec_check <dir> <command>...\n");
        return 2;
    }
    g_dir = argv[1];
    setvbuf(stdout, NULL, _IONBF, 0);
    for (int i = 2; i < argc; i++) {
        const char *c = argv[i];
        if (strcmp(c, "init") == 0) {
            printf("init %d\n", (int)slr_rec_init());
        } else if (strcmp(c, "layout") == 0 && i + 2 < argc) {
            atomic_store(&g_leds, atoi(argv[i + 1]));
            atomic_store(&g_rgbw, atoi(argv[i + 2]) != 0);
            i += 2;
        } else if (strcmp(c, "clock") == 0 && i + 1 < argc) {
            atomic_store(&g_now, atoll(argv[++i]));
        } else if (strcmp(c, "start") == 0 && i + 1 < argc) {
            printf("start %d\n", (int)slr_rec_start(argv[++i]));
        } else if (strcmp(c, "push") == 0 && i + 2 < argc) {
            int n = atoi(argv[i + 1]);
            memset(px, atoi(argv[i + 2]), sizeof(px));
            slr_rec_push(px, n);
            i += 2;
        } else if (strcmp(c, "idle") == 0) {
            wait_idle();
        } else if (strcmp(c, "hold") == 0 || strcmp(c, "release") == 0) {
            pthread_mutex_lock(&g_mu);
            g_hold = c[0] == 'h';
            pthread_cond_broadcast(&g_cv);
            pthread_mutex_unlock(&g_mu);
        } else if (strcmp(c, "stop") == 0) {
            printf("stop %d\n", (int)slr_rec_stop());
        } else if (strcmp(c, "stopbg") == 0) {
            pthread_mutex_lock(&g_mu);
            long before = g_big->sends;
            pthread_mutex_unlock(&g_mu);
            pthread_create(&bg, NULL, stop_thread, NULL);
            pthread_mutex_lock(&g_mu);
            while (g_big->sends == before) {
                pthread_cond_wait(&g_cv, &g_mu);
            }
            pthread_mutex_unlock(&g_mu);
        } else if (strcmp(c, "join") == 0) {
            void *r;
            pthread_join(bg, &r);
            printf("stop %d\n", (int)(intptr_t)r);
        } else if ((strcmp(c, "failwrite") == 0 || strcmp(c, "shortwrite") == 0) && i + 1 < argc) {
            long k = atomic_load(&g_write_n) + atol(argv[++i]);
            atomic_store(c[0] == 'f' ? &g_fail_at : &g_short_at, k);
        } else if (strcmp(c, "status") == 0) {
            slr_rec_status_t st;
            slr_rec_get(&st);
            printf("status on=%d frames=%u bytes=%llu reason=%s\n", st.on, (unsigned)st.frames,
                   (unsigned long long)st.bytes, st.reason[0] ? st.reason : "-");
        } else {
            fprintf(stderr, "bad command: %s\n", c);
            return 2;
        }
    }
    return 0;
}
