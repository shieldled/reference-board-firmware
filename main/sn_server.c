/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * Tasks (libshieldnet README, "Integrator obligations"):
 *   sn_rx     receives datagrams and hands them to the transport (admission,
 *             then the KCP session); owns the local-prefix table, which only it
 *             changes;
 *   sn_agent  reads whole messages from the session and lets the command core
 *             answer them through g_ops; every op runs on this task, and it is
 *             the only task that binds or ends the agent;
 *   sn_tick   started by sn_device_start_tick: the transport's timers.
 *
 * Buffer sizing. The largest message is a full PIXEL_FRAME: 4 outputs x 1024
 * pixels x 4 bytes (frames are 4 bytes a pixel whatever the strip), its 28-byte
 * header and the 16-byte tag, 16428 bytes; the envelope is 16448. It spans 13
 * KCP segments (1356 bytes each at SN_WIRE_MTU 1400), so the device advertises a
 * receive window of 64 segments: about four full frames in flight, which is what
 * a 30 frames/s stream over Wi-Fi needs to survive a retransmission. lwIP's UDP
 * mailbox and the Wi-Fi RX buffers are sized for 64 datagrams to match
 * (sdkconfig.defaults). KCP segments and the agent's buffers live in PSRAM.
 */
#include "sn_server.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "sodium.h"

#include "ikcp.h"
#include "shieldnet/sn_agent_dispatch.h"
#include "shieldnet/sn_demux.h"
#include "shieldnet/sn_device.h"
#include "shieldnet_device.h"
#include "shieldnet_os.h"

#include "board.h"
#include "config.h"
#include "leds.h"
#include "net.h"
#include "slr_rec.h"

static const char *TAG = "sn";

#define FRAME_HEADER 28
#define ENVELOPE     16448
#define NET_BUF      (ENVELOPE + 64)
#define ENC_BUF      (SHIELDNET_MAX_RESPONSE_BODY + 256)
_Static_assert(FRAME_HEADER + 16 + BOARD_STRIP_COUNT * BOARD_MAX_LEDS_RGB * 4 <= ENVELOPE,
               "a full RGB frame must fit the envelope");
_Static_assert(FRAME_HEADER + 16 + BOARD_STRIP_COUNT * BOARD_MAX_LEDS_RGBW * 4 <= ENVELOPE,
               "a full RGBW frame must fit the envelope");

#define RCV_WND        64
#define KCP_INTERVAL   10
#define TICK_MS        5
#define RX_TIMEOUT_MS  100
#define AGENT_STEP_MS  100

static sn_device g_dev;
static sn_agent g_agent;
static uint8_t *g_raw, *g_dec, *g_decomp, *g_enc;
static uint8_t g_scratch[SHIELDNET_MAX_RESPONSE_BODY];

static uint8_t s_device_id[8];
static uint16_t s_port;
static char s_label[CFG_LABEL_MAX + 1];

static atomic_int g_fd = -1;
static atomic_int g_want_bind;
static atomic_int g_want_end;
static atomic_int g_bound;
static atomic_bool s_running;
static atomic_bool s_init_failed;   /* sn_rx writes it: never retried */
static atomic_int s_bind_errno;     /* sn_rx writes it: the last failed open, 0 once bound */
static TaskHandle_t s_agent_task;

/* Address handover from the event task to sn_rx. */
static portMUX_TYPE s_ip_mux = portMUX_INITIALIZER_UNLOCKED;
static esp_netif_ip_info_t s_new_ip;
static bool s_ip_changed;

/* sn_rx only. */
static sn_prefix s_local[1];
static size_t s_n_local;
static uint32_t s_ip_addr;  /* the last non-zero station address */

/* STATUS counters (be64 on the wire), written by the agent task. */
static portMUX_TYPE s_count_mux = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_frames, s_commands, s_dropped;
static volatile uint32_t s_sessions;
static volatile uint8_t s_fps = 30;
static char s_caps[64];
static char s_instance[37];

static void count(uint64_t *c)
{
    taskENTER_CRITICAL(&s_count_mux);
    (*c)++;
    taskEXIT_CRITICAL(&s_count_mux);
}

static uint64_t read_count(const uint64_t *c)
{
    taskENTER_CRITICAL(&s_count_mux);
    uint64_t v = *c;
    taskEXIT_CRITICAL(&s_count_mux);
    return v;
}

/* ---- shieldnet_device_ops_t -------------------------------------------- */

static void op_get_geometry(void *ctx, shieldnet_device_geometry_t *out)
{
    (void)ctx;
    uint16_t leds;
    bool rgbw;
    leds_get_geometry(&leds, &rgbw); /* one layout's count and type, never a mix */
    out->num_strips = BOARD_STRIP_COUNT;
    out->leds_per_strip = leds;
    out->led_bpp = rgbw ? 4 : 3; /* frames still arrive at 4 bytes a pixel */
    out->max_payload = ENVELOPE;
}

static void op_set_brightness(void *ctx, uint8_t v) { (void)ctx; leds_set_brightness(v); }
static void op_set_fps(void *ctx, uint8_t v) { (void)ctx; s_fps = v; }
/* The core only passes modes the device has: PIXEL (1). */
static int op_set_mode(void *ctx, uint8_t m) { (void)ctx; (void)m; return 0; }
static int op_set_output(void *ctx, bool on) { (void)ctx; leds_set_output_enabled(on); return 0; }
static void op_note_dropped(void *ctx) { (void)ctx; count(&s_dropped); }
static void op_note_command(void *ctx) { (void)ctx; count(&s_commands); }

/* No `pts` is advertised, so frames carry no presentation time and are shown
 * on arrival. While the user has demo mode or playback on, the output is not
 * the controller's: its frames are dropped and counted as such (spec 5.2). */
static bool op_publish(void *ctx, const uint8_t *px, int num_pixels, int64_t frame_number,
                       int64_t not_before_ns, int64_t not_after_ns)
{
    (void)ctx; (void)frame_number; (void)not_before_ns; (void)not_after_ns;
    if (!leds_publish(px, num_pixels)) {
        return false;
    }
    slr_rec_push(px, num_pixels);
    count(&s_frames);
    return true;
}

static void op_get_status(void *ctx, shieldnet_device_status_t *out)
{
    (void)ctx;
    memset(out, 0, sizeof(*out));
    out->frame_count = leds_get_refreshes(); /* output refreshes, whatever drove them */
    out->command_count = read_count(&s_commands);
    out->pixel_frames_dropped = read_count(&s_dropped);
    out->led_refresh_errors = leds_get_refresh_errors();
    out->mode = 1;
    out->connected = atomic_load(&g_bound) != 0;
    out->output_enabled = leds_get_output_enabled();
    out->brightness = leds_get_brightness();
    out->target_fps = s_fps;
}

static void op_get_tx_scratch(void *ctx, uint8_t **buf, size_t *cap)
{
    (void)ctx;
    *buf = g_scratch;
    *cap = sizeof(g_scratch);
}

static void op_emit_event(void *ctx, shieldnet_device_event_t ev, uint8_t arg)
{
    (void)ctx; (void)arg;
    ESP_LOGD(TAG, "%s", ev == SHIELDNET_EVT_FRAME_ERROR ? "malformed frame" : "unknown command");
}

static int op_send_response(void *ctx, uint8_t kind, const uint8_t *body, size_t len)
{
    (void)ctx;
    return sn_agent_respond(&g_agent, shieldnet_os_now_ms(), kind, body, len);
}

static const shieldnet_device_ops_t g_ops = {
    .get_geometry = op_get_geometry,
    .set_brightness = op_set_brightness,
    .set_fps = op_set_fps,
    .set_mode = op_set_mode,
    .set_output_enabled = op_set_output,
    .publish_pixel_frame_at = op_publish,
    .note_frame_dropped = op_note_dropped,
    .note_command = op_note_command,
    .get_status = op_get_status,
    .get_tx_scratch = op_get_tx_scratch,
    .emit_event = op_emit_event,
    .send_response = op_send_response,
};

/* ---- agent task -------------------------------------------------------- */

static void agent_end(const char *why)
{
    sn_agent_end(&g_agent);
    atomic_store(&g_bound, 0);
    ESP_LOGI(TAG, "session ended (%s)", why);
}

static void agent_task(void *arg)
{
    (void)arg;
    for (;;) {
        /* A geometry or address change: the controller's DEVICE_INFO or source
         * route is stale, so the session goes. */
        if (atomic_exchange(&g_want_end, 0) && atomic_load(&g_bound)) {
            agent_end("device changed");
        }
        /* Bind to each newly promoted session, here only, so binding and
         * stepping stay on one task. A session promoted between the exchange
         * and sn_agent_init is the one bound; its promotion sets the flag again
         * and the agent then sees it is serving the current session already. */
        if (atomic_exchange(&g_want_bind, 0) &&
            !sn_device_session_active(&g_dev, g_agent.io_st.gen)) {
            if (atomic_load(&g_bound)) {
                sn_agent_end(&g_agent);
            }
            int ok = sn_agent_init(&g_agent, &g_dev, &g_ops, g_raw, NET_BUF, g_dec, NET_BUF,
                                   g_decomp, NET_BUF, g_enc, ENC_BUF) == 0;
            atomic_store(&g_bound, ok);
            if (ok) {
                s_sessions++;
                ESP_LOGI(TAG, "session started");
            }
        }
        if (!atomic_load(&g_bound)) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(AGENT_STEP_MS));
            continue;
        }
        int r = sn_agent_step(&g_agent, shieldnet_os_now_ms(), AGENT_STEP_MS);
        if (r < 0 && r != SN_AGENT_REFUSED) { /* the stream is lost */
            agent_end("stream lost");
        }
    }
}

/* ---- receive task ------------------------------------------------------ */

static void a16_from_v4(uint8_t a16[16], uint32_t addr_be)
{
    memset(a16, 0, 16);
    a16[10] = 0xff;
    a16[11] = 0xff;
    memcpy(a16 + 12, &addr_be, 4);
}

/* The session's output sink: send to the address the session was admitted
 * from. The socket is opened once and never closed, so the fd cannot change
 * under a sender. */
static void send_to(void *ctx, const uint8_t *buf, size_t len, const uint8_t dst[18])
{
    (void)ctx;
    int fd = atomic_load(&g_fd);
    if (fd < 0) {
        return;
    }
    struct sockaddr_in to = { .sin_family = AF_INET };
    memcpy(&to.sin_addr.s_addr, dst + 12, 4);
    to.sin_port = htons((uint16_t)((dst[16] << 8) | dst[17]));
    sendto(fd, buf, len, 0, (struct sockaddr *)&to, sizeof(to));
}

/* In station mode the STA netif is the only interface (besides loopback, whose
 * sources sn_classify rejects), so the wildcard address binds one interface and
 * survives address changes. */
static int open_socket(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        atomic_store(&s_bind_errno, errno);
        ESP_LOGE(TAG, "socket failed (errno %d)", errno);
        return -1;
    }
    struct sockaddr_in a = {
        .sin_family = AF_INET,
        .sin_port = htons(s_port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    struct timeval tv = { .tv_sec = 0, .tv_usec = RX_TIMEOUT_MS * 1000 };
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0 ||
        bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        atomic_store(&s_bind_errno, errno);
        ESP_LOGE(TAG, "bind to port %u failed (errno %d)", s_port, errno);
        close(fd);
        return -1;
    }
    atomic_store(&s_bind_errno, 0);
    ESP_LOGI(TAG, "listening on UDP port %u", s_port);
    return fd;
}

static void *psram_malloc(size_t size)
{
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

/* How far device_init got before it failed. */
typedef enum { INIT_BUFFERS, INIT_LOCKS, INIT_TICK } init_stage_t;

/* Undoes a device_init that failed at `stage`: the tick stopped, the keys
 * wiped, the locks and the session buffers freed. Before sn_device_locks_init
 * there is nothing to wipe (sn_device_init_kdev fails before it copies a key)
 * and sn_device_wipe must not run: it takes rec_lock, which
 * sn_device_locks_init initialises. */
static int device_init_failed(init_stage_t stage, const char *why)
{
    ESP_LOGE(TAG, "%s: ShieldNet not started, not retried until a restart", why);
    if (stage >= INIT_TICK) {
        sn_device_stop_tick();
    }
    if (stage >= INIT_LOCKS) {
        sn_device_wipe(&g_dev);
        sn_device_locks_free(&g_dev);
    }
    free(g_raw);
    free(g_dec);
    free(g_decomp);
    free(g_enc);
    g_raw = g_dec = g_decomp = g_enc = NULL;
    return -1;
}

static int device_init(void)
{
    g_raw = psram_malloc(NET_BUF);
    g_dec = psram_malloc(NET_BUF);
    g_decomp = psram_malloc(NET_BUF);
    g_enc = psram_malloc(ENC_BUF);
    if (!g_raw || !g_dec || !g_decomp || !g_enc) {
        return device_init_failed(INIT_BUFFERS, "no memory for the session buffers");
    }
    /* KCP segments (up to RCV_WND x ~1.4 KB per session, two sessions during a
     * takeover) go to PSRAM rather than internal RAM. */
    ikcp_allocator(psram_malloc, free);

    uint8_t k_dev[32], device_id[8];
    if (config_get_kdev(k_dev, device_id) != ESP_OK) {
        return device_init_failed(INIT_BUFFERS, "no usable k_dev");
    }
    /* Start-up secrets from the CSPRNG at every start, never stored
     * (transport 3.4, 3.5). Wi-Fi is up, so the hardware RNG is seeded by RF
     * noise. The epoch's top 8 bits must be clear. */
    uint8_t cookie_secret[32], epoch[8];
    randombytes_buf(cookie_secret, sizeof(cookie_secret));
    do {
        randombytes_buf(epoch, sizeof(epoch));
        epoch[0] = 0;
    } while (sodium_is_zero(epoch, sizeof(epoch)));

    int rc = sn_device_init_kdev(&g_dev, k_dev, device_id, cookie_secret, epoch, s_local,
                                 s_n_local, shieldnet_os_now_ms64());
    sodium_memzero(k_dev, sizeof(k_dev));
    sodium_memzero(cookie_secret, sizeof(cookie_secret));
    if (rc != 0) {
        return device_init_failed(INIT_BUFFERS, "sn_device_init_kdev failed");
    }
    if (sn_device_locks_init(&g_dev) != 0) {
        return device_init_failed(INIT_LOCKS, "sn_device_locks_init failed");
    }
    sn_device_set_send_to(&g_dev, send_to, NULL);
    sn_kcp_tuning t = SN_KCP_TUNING_DEFAULT;
    t.rcv_wnd = RCV_WND;
    t.interval = KCP_INTERVAL;
    sn_device_set_tuning(&g_dev, t);
    if (sn_device_start_tick(&g_dev, TICK_MS) != 0) {
        return device_init_failed(INIT_LOCKS, "tick task failed");
    }
    if (xTaskCreate(agent_task, "sn_agent", 12288, NULL, 5, &s_agent_task) != pdPASS) {
        return device_init_failed(INIT_TICK, "agent task failed");
    }
    return 0;
}

/* Applies an address change on this task (sn_classify, sn_handle_init and
 * sn_handle_finish read the table unlocked from here). */
static void apply_ip(const esp_netif_ip_info_t *ip)
{
    if (ip->ip.addr == 0) {
        /* Keep the old prefix: with an empty table the own-address and
         * broadcast checks would be skipped. Nothing arrives without an
         * address anyway, and a reconnect to the same address keeps the
         * session. */
        return;
    }
    if (s_ip_addr != 0 && ip->ip.addr != s_ip_addr) {
        sn_server_end_session(); /* the session's route went with the old address */
    }
    s_ip_addr = ip->ip.addr;
    a16_from_v4(s_local[0].a16, ip->ip.addr);
    s_local[0].is_v4 = 1;
    s_local[0].bits = __builtin_popcount(ip->netmask.addr);
    s_n_local = 1;
    if (atomic_load(&s_running)) {
        g_dev.local = s_local;
        g_dev.n_local = s_n_local;
    } else if (!atomic_load(&s_init_failed)) {
        if (device_init() != 0) {
            atomic_store(&s_init_failed, true); /* fail closed; GET /api/status reports it */
            return;
        }
        atomic_store(&s_running, true);
    }
}

static void mdns_advertise(void);

static void rx_task(void *arg)
{
    (void)arg;
    static uint8_t buf[2048];
    TickType_t last_open_try = 0;
    for (;;) {
        bool changed;
        esp_netif_ip_info_t ip;
        taskENTER_CRITICAL(&s_ip_mux);
        changed = s_ip_changed;
        ip = s_new_ip;
        s_ip_changed = false;
        taskEXIT_CRITICAL(&s_ip_mux);
        if (changed) {
            apply_ip(&ip);
        }

        int fd = atomic_load(&g_fd);
        if (fd < 0) {
            /* Open once the device runs; retry every second if it fails (a busy
             * port, no free socket). */
            if (atomic_load(&s_running) &&
                xTaskGetTickCount() - last_open_try >= pdMS_TO_TICKS(1000)) {
                last_open_try = xTaskGetTickCount();
                fd = open_socket();
                atomic_store(&g_fd, fd);
                if (fd >= 0) {
                    mdns_advertise();
                }
            }
            vTaskDelay(pdMS_TO_TICKS(RX_TIMEOUT_MS));
            continue;
        }
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        int n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &flen);
        if (n <= 0 || from.sin_family != AF_INET || s_n_local == 0) {
            continue;
        }
        uint8_t a16[16];
        a16_from_v4(a16, from.sin_addr.s_addr);
        uint16_t sport = ntohs(from.sin_port);
        uint64_t now = shieldnet_os_now_ms64();
        switch (sn_classify(SN_ROLE_DEVICE, 1, a16, s_local, s_n_local, buf, (size_t)n)) {
        case SN_CLASS_INIT: { /* INIT -> RETRY, stateless */
            uint8_t out[SN_RETRY_LEN];
            if (sn_handle_init(&g_dev, buf, (size_t)n, a16, sport, now, out) == SN_RETRY_LEN) {
                sendto(fd, out, sizeof(out), 0, (struct sockaddr *)&from, flen);
            }
            break;
        }
        case SN_CLASS_FINISH: { /* FINISH -> ADMIT */
            uint8_t out[SN_ADMIT_LEN];
            if (sn_handle_finish(&g_dev, buf, (size_t)n, a16, sport, now, out) == SN_ADMIT_LEN) {
                sendto(fd, out, sizeof(out), 0, (struct sockaddr *)&from, flen);
            }
            break;
        }
        case SN_CLASS_ENVELOPE:
            /* PROMOTED: a client just took control; the agent binds to it. */
            if (sn_handle_envelope(&g_dev, buf, (size_t)n, a16, sport, now) == SN_ENV_PROMOTED) {
                atomic_store(&g_want_bind, 1);
                xTaskNotifyGive(s_agent_task);
            }
            break;
        default:
            break;
        }
    }
}

/* ---- mDNS -------------------------------------------------------------- */

/* s_label and s_mdns_sn, shared by sn_server_set_label (HTTP task) and
 * mdns_advertise (sn_rx). */
static StaticSemaphore_t s_mdns_lock_buf;
static SemaphoreHandle_t s_mdns_lock;
static bool s_mdns_up;  /* mdns_init succeeded; set before sn_rx starts */
static atomic_bool s_mdns_sn; /* the ShieldNet record is published; set under s_mdns_lock, read
                               * without it by sn_server_get_info (no lock before sn_server_start) */

/* The ShieldNet instance name: a canonical UUID whose last six bytes are the
 * first six of device_id (application 8), so a controller reads the
 * device_id it must dial from discovery. The other ten bytes are a hash of
 * them, with the version 8 and RFC 9562 variant bits: stable across restarts
 * and unique on the link. */
static void make_instance_name(void)
{
    if (!sodium_is_zero(s_device_id + 6, 2)) {
        ESP_LOGW(TAG, "device_id does not end in 00 00: discovery cannot carry it");
    }
    static const char ctx[] = "shieldled/s3/mdns-instance";
    uint8_t h[crypto_hash_sha256_BYTES], u[16];
    crypto_hash_sha256_state st;
    crypto_hash_sha256_init(&st);
    crypto_hash_sha256_update(&st, (const uint8_t *)ctx, sizeof(ctx) - 1);
    crypto_hash_sha256_update(&st, s_device_id, 6);
    crypto_hash_sha256_final(&st, h);
    memcpy(u, h, 10);
    memcpy(u + 10, s_device_id, 6);
    u[6] = (u[6] & 0x0f) | 0x80;
    u[8] = (u[8] & 0x3f) | 0x80;
    snprintf(s_instance, sizeof(s_instance),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", u[0], u[1],
             u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14],
             u[15]);
}

static void mdns_start(void)
{
    make_instance_name();
    shieldnet_device_geometry_t geo;
    op_get_geometry(NULL, &geo);
    if (!shieldnet_device_caps_str(&g_ops, &geo, s_caps, sizeof(s_caps))) {
        s_caps[0] = '\0';
    }
    if (mdns_init() != ESP_OK) {
        ESP_LOGE(TAG, "mDNS init failed");
        return;
    }
    s_mdns_up = true;
    mdns_hostname_set(net_hostname());
    mdns_instance_name_set(s_instance);
    mdns_service_add(net_hostname(), "_http", "_tcp", 80, NULL, 0);
}

/* The ShieldNet record, from sn_rx once the socket is bound: never one for a
 * port nobody listens on. */
static void mdns_advertise(void)
{
    if (!s_mdns_up) {
        return;
    }
    xSemaphoreTake(s_mdns_lock, portMAX_DELAY);
    mdns_txt_item_t txt[] = {
        { "type", "LedMatrix" },
        { "label", s_label },
        { "caps", s_caps },
    };
    if (mdns_service_add(s_instance, SN_SERVER_MDNS_SERVICE, SN_SERVER_MDNS_PROTO, s_port, txt,
                         sizeof(txt) / sizeof(txt[0])) == ESP_OK) {
        s_mdns_sn = true;
        ESP_LOGI(TAG, "mDNS: %s.%s.%s port %u, caps=%s", s_instance, SN_SERVER_MDNS_SERVICE,
                 SN_SERVER_MDNS_PROTO, s_port, s_caps);
    } else {
        ESP_LOGE(TAG, "mDNS service failed");
    }
    xSemaphoreGive(s_mdns_lock);
}

void sn_server_set_label(const char *label)
{
    xSemaphoreTake(s_mdns_lock, portMAX_DELAY);
    strlcpy(s_label, label, sizeof(s_label));
    if (s_mdns_sn) {
        mdns_service_txt_item_set(SN_SERVER_MDNS_SERVICE, SN_SERVER_MDNS_PROTO, "label", s_label);
    }
    xSemaphoreGive(s_mdns_lock);
}

/* ---- public ------------------------------------------------------------ */

void sn_server_on_ip(const esp_netif_ip_info_t *ip)
{
    taskENTER_CRITICAL(&s_ip_mux);
    if (ip != NULL) {
        s_new_ip = *ip;
    } else {
        memset(&s_new_ip, 0, sizeof(s_new_ip));
    }
    s_ip_changed = true;
    taskEXIT_CRITICAL(&s_ip_mux);
}

void sn_server_end_session(void)
{
    atomic_store(&g_want_end, 1);
    if (s_agent_task != NULL) {
        xTaskNotifyGive(s_agent_task);
    }
}

esp_err_t sn_server_start(uint16_t port, const char *label)
{
    s_mdns_lock = xSemaphoreCreateMutexStatic(&s_mdns_lock_buf); /* before any return: HTTP sets the label */
    uint8_t k_dev[32], mac_id[8];
    esp_err_t err = config_get_kdev(k_dev, s_device_id);
    sodium_memzero(k_dev, sizeof(k_dev));
    ESP_RETURN_ON_ERROR(err, TAG, "not provisioned");
    config_device_id(mac_id);
    if (memcmp(mac_id, s_device_id, sizeof(mac_id)) != 0) {
        /* k_dev is bound to the device_id it was derived for; keep that one. */
        ESP_LOGW(TAG, "stored device_id differs from this board's MAC");
    }
    s_port = port;
    strlcpy(s_label, label, sizeof(s_label));
    mdns_start();
    ESP_RETURN_ON_FALSE(xTaskCreate(rx_task, "sn_rx", 8192, NULL, 7, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "rx task");
    return ESP_OK;
}

void sn_server_get_info(sn_server_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->running = atomic_load(&s_running);
    out->listening = atomic_load(&g_fd) >= 0;
    out->failed = atomic_load(&s_init_failed);
    out->bind_errno = atomic_load(&s_bind_errno);
    out->mdns = atomic_load(&s_mdns_sn);
    out->client = atomic_load(&g_bound) != 0;
    out->sessions = s_sessions;
    out->frames = read_count(&s_frames);
    out->commands = read_count(&s_commands);
    out->dropped = read_count(&s_dropped);
    out->target_fps = s_fps;
    out->port = s_port;
    out->envelope = ENVELOPE;
    for (int i = 0; i < 8; i++) {
        snprintf(out->device_id + 2 * i, 3, "%02x", s_device_id[i]);
    }
    strlcpy(out->caps, s_caps, sizeof(out->caps));
    strlcpy(out->instance, s_instance, sizeof(out->instance));
}
