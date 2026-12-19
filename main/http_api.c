/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "http_api.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "sodium.h"

#include "shieldnet/sn_kdf.h"

#include "auth.h"
#include "board.h"
#include "config.h"
#include "http_util.h"
#include "leds.h"
#include "net.h"
#include "sd_card.h"
#include "sd_replace.h"
#include "slr_files.h"
#include "slr_play.h"
#include "slr_rec.h"
#include "sn_server.h"

static const char *TAG = "api";

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

/* ---- open endpoints ---------------------------------------------------- */

static esp_err_t h_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    http_common_headers(req);
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                       "connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start);
}

static esp_err_t h_info(httpd_req_t *req)
{
    sn_server_info_t sn;
    sn_server_get_info(&sn);
    fw_settings_t s;
    config_get(&s);
    char service[32];
    snprintf(service, sizeof(service), "%s.%s", SN_SERVER_MDNS_SERVICE, SN_SERVER_MDNS_PROTO);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "firmware", esp_app_get_description()->version);
    cJSON_AddStringToObject(o, "idf", esp_get_idf_version());
    cJSON_AddStringToObject(o, "device_id", sn.device_id);
    cJSON_AddStringToObject(o, "hostname", net_hostname());
    cJSON_AddStringToObject(o, "label", s.label);
    cJSON_AddStringToObject(o, "mdns_service", service);
    cJSON_AddStringToObject(o, "mdns_instance", sn.instance);
    cJSON_AddNumberToObject(o, "port", sn.port);
    cJSON_AddStringToObject(o, "caps", sn.caps);
    cJSON_AddNumberToObject(o, "envelope", sn.envelope);
    cJSON_AddNumberToObject(o, "outputs", BOARD_STRIP_COUNT);
    cJSON *max = cJSON_AddObjectToObject(o, "max_leds");
    cJSON_AddNumberToObject(max, "rgb", BOARD_MAX_LEDS_RGB);
    cJSON_AddNumberToObject(max, "rgbw", BOARD_MAX_LEDS_RGBW);
    return http_send_json(req, 200, o);
}

static cJSON *record_json(bool with_name)
{
    slr_rec_status_t r;
    slr_rec_get(&r);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "on", r.on);
    if (with_name) {
        cJSON_AddStringToObject(o, "file", r.file);
    }
    cJSON_AddNumberToObject(o, "frames", r.frames);
    cJSON_AddNumberToObject(o, "dropped", r.dropped);
    cJSON_AddNumberToObject(o, "discarded", r.discarded);
    cJSON_AddNumberToObject(o, "offered", r.offered);
    cJSON_AddNumberToObject(o, "free_slots", r.free_slots);
    cJSON_AddNumberToObject(o, "max_write_ms", r.max_write_ms);
    cJSON_AddNumberToObject(o, "bytes", (double)r.bytes);
    cJSON_AddStringToObject(o, "reason", r.reason);
    return o;
}

static cJSON *playback_json(bool full)
{
    slr_play_status_t p;
    slr_play_get(&p);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "on", p.on);
    if (full) {
        cJSON_AddStringToObject(o, "file", p.file);
        cJSON_AddBoolToObject(o, "loop", p.loop);
    }
    cJSON_AddNumberToObject(o, "frames", p.frames);
    cJSON_AddNumberToObject(o, "loops", p.loops);
    cJSON_AddStringToObject(o, "reason", p.reason);
    if (full) {
        fw_settings_t s;
        config_get(&s);
        cJSON_AddStringToObject(o, "autoplay", s.autoplay);
    }
    return o;
}

static esp_err_t h_status(httpd_req_t *req)
{
    sn_server_info_t sn;
    sn_server_get_info(&sn);
    leds_state_t l;
    leds_get_state(&l);
    esp_netif_ip_info_t ip;
    char ipstr[16] = "";
    if (net_get_ip(&ip)) {
        snprintf(ipstr, sizeof(ipstr), IPSTR, IP2STR(&ip.ip));
    }

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", net_state_name(net_get_state()));
    cJSON_AddStringToObject(o, "ssid", net_ssid());
    cJSON_AddStringToObject(o, "ip", ipstr);
    cJSON_AddNumberToObject(o, "rssi", net_get_rssi());
    cJSON_AddNumberToObject(o, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(o, "free_heap", heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
    cJSON_AddNumberToObject(o, "free_internal", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "min_free_internal", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "free_psram", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    cJSON *n = cJSON_AddObjectToObject(o, "shieldnet");
    cJSON_AddBoolToObject(n, "running", sn.running);
    cJSON_AddBoolToObject(n, "listening", sn.listening);
    cJSON_AddBoolToObject(n, "failed", sn.failed);
    cJSON_AddNumberToObject(n, "bind_errno", sn.bind_errno);
    cJSON_AddBoolToObject(n, "mdns", sn.mdns);
    cJSON_AddBoolToObject(n, "client", sn.client);
    cJSON_AddNumberToObject(n, "sessions", sn.sessions);
    cJSON_AddNumberToObject(n, "frames", (double)sn.frames);
    cJSON_AddNumberToObject(n, "commands", (double)sn.commands);
    cJSON_AddNumberToObject(n, "dropped", (double)sn.dropped);
    cJSON_AddNumberToObject(n, "target_fps", sn.target_fps);
    cJSON_AddNumberToObject(n, "port", sn.port);

    cJSON *lo = cJSON_AddObjectToObject(o, "leds");
    cJSON_AddNumberToObject(lo, "outputs", BOARD_STRIP_COUNT);
    cJSON_AddStringToObject(lo, "led_type", l.rgbw ? "rgbw" : "rgb");
    cJSON_AddNumberToObject(lo, "leds", l.leds);
    cJSON_AddNumberToObject(lo, "refreshes", (double)l.refreshes);
    cJSON_AddNumberToObject(lo, "brightness", l.brightness);
    cJSON_AddBoolToObject(lo, "output_enabled", l.output_enabled);
    cJSON_AddNumberToObject(lo, "refresh_errors", l.refresh_errors);

    cJSON *d = cJSON_AddObjectToObject(o, "demo");
    cJSON_AddBoolToObject(d, "on", l.demo);
    cJSON_AddNumberToObject(d, "effect", l.effect);
    cJSON_AddStringToObject(d, "name", effects_name(l.effect));
    cJSON_AddNumberToObject(d, "speed", l.speed);

    cJSON *sd = cJSON_AddObjectToObject(o, "sd");
    cJSON_AddBoolToObject(sd, "mounted", sd_card_is_mounted());
    cJSON_AddItemToObject(o, "record", record_json(false));
    cJSON_AddItemToObject(o, "playback", playback_json(false));
    return http_send_json(req, 200, o);
}

static esp_err_t h_effects(httpd_req_t *req)
{
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < EFFECT_COUNT; i++) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddNumberToObject(e, "id", i);
        cJSON_AddStringToObject(e, "name", effects_name((effect_t)i));
        cJSON_AddItemToArray(arr, e);
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "effects", arr);
    cJSON_AddNumberToObject(o, "speed_min", EFFECT_SPEED_MIN);
    cJSON_AddNumberToObject(o, "speed_max", EFFECT_SPEED_MAX);
    return http_send_json(req, 200, o);
}

/* POST /api/login {"password"} -> {"token","expires_in"} */
static esp_err_t h_login(httpd_req_t *req)
{
    cJSON *body = http_read_json(req, 512);
    if (body == NULL) {
        return http_rejected(req);
    }
    char token[AUTH_TOKEN_HEX_LEN + 1];
    int wait_s;
    auth_result_t r = auth_login(httpd_req_to_sockfd(req), http_json_str(body, "password"), token,
                                 sizeof(token), &wait_s);
    http_json_wipe(body, "password");
    cJSON_Delete(body);
    if (r == AUTH_THROTTLED) {
        char after[12];
        snprintf(after, sizeof(after), "%d", wait_s);
        httpd_resp_set_hdr(req, "Retry-After", after);
        return http_send_error(req, 429, "too many attempts, try later");
    }
    if (r != AUTH_OK) {
        ESP_LOGW(TAG, "failed login");
        return http_send_error(req, 401, "wrong password");
    }
    /* Formatted on the stack, not through cJSON, so no heap copy of the token
     * is left behind. */
    char out[AUTH_TOKEN_HEX_LEN + 48];
    snprintf(out, sizeof(out), "{\"token\":\"%s\",\"expires_in\":%d}", token, AUTH_TOKEN_TTL_S);
    sodium_memzero(token, sizeof(token));
    httpd_resp_set_type(req, "application/json");
    http_common_headers(req);
    esp_err_t err = httpd_resp_sendstr(req, out);
    sodium_memzero(out, sizeof(out));
    return err;
}

/* ---- authenticated endpoints ------------------------------------------- */

static esp_err_t h_logout(httpd_req_t *req)
{
    char token[AUTH_TOKEN_HEX_LEN + 1];
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    if (http_bearer(req, token, sizeof(token))) {
        auth_logout(token);
    }
    sodium_memzero(token, sizeof(token));
    return http_send_ok(req);
}

static cJSON *config_json(const fw_settings_t *s)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "label", s->label);
    cJSON_AddStringToObject(o, "led_type", s->rgbw ? "rgbw" : "rgb");
    cJSON_AddNumberToObject(o, "leds", s->leds);
    cJSON_AddNumberToObject(o, "max_leds", config_max_leds(s->rgbw));
#if CONFIG_FW_API_ALLOW_PSK_CHANGE
    cJSON_AddBoolToObject(o, "psk_change", true);
#else
    cJSON_AddBoolToObject(o, "psk_change", false);
#endif
    cJSON_AddNumberToObject(o, "brightness", s->brightness);
    cJSON_AddNumberToObject(o, "port", s->sn_port);
    return o;
}

static esp_err_t h_config_get(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    fw_settings_t s;
    config_get(&s);
    return http_send_json(req, 200, config_json(&s));
}

/* Reads an optional integer member in [lo, hi]; false only when present and
 * invalid. */
static bool opt_int(const cJSON *body, const char *key, int lo, int hi, int *out, bool *present)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(body, key);
    *present = item != NULL;
    if (item == NULL) {
        return true;
    }
    /* Range first: converting an out-of-range double to int is undefined. */
    if (!cJSON_IsNumber(item) || !(item->valuedouble >= lo && item->valuedouble <= hi) ||
        item->valuedouble != (double)(int)item->valuedouble) {
        return false;
    }
    *out = (int)item->valuedouble;
    return true;
}

/* PUT /api/config {"label","led_type","leds","brightness","port"}, every member
 * optional. A new LED type without "leds" clamps the count to the type's
 * maximum; an explicit count above it is refused. */
typedef struct {
    const cJSON *body;
    const char *problem;
    bool geometry_changed;
    bool bright_given;
} config_req_t;

static bool apply_config(fw_settings_t *s, void *arg)
{
    config_req_t *r = arg;
    int leds = s->leds, bright = s->brightness, port = s->sn_port;
    bool has_leds, has_bright, has_port;
    bool rgbw = s->rgbw;
    const cJSON *label = cJSON_GetObjectItemCaseSensitive(r->body, "label");
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(r->body, "led_type");
    if (type != NULL) {
        if (cJSON_IsString(type) && strcmp(type->valuestring, "rgb") == 0) {
            rgbw = false;
        } else if (cJSON_IsString(type) && strcmp(type->valuestring, "rgbw") == 0) {
            rgbw = true;
        } else {
            r->problem = "led_type: \"rgb\" or \"rgbw\"";
            return false;
        }
    }
    const int max = config_max_leds(rgbw);
    if (!opt_int(r->body, "leds", 1, max, &leds, &has_leds)) {
        r->problem = rgbw ? "leds: 1-768 for rgbw" : "leds: 1-1024 for rgb";
        return false;
    }
    if (!has_leds && leds > max) {
        leds = max;
    }
    if (!opt_int(r->body, "brightness", 0, 255, &bright, &has_bright)) {
        r->problem = "brightness: 0-255";
        return false;
    }
    if (!opt_int(r->body, "port", 1, 65535, &port, &has_port)) {
        r->problem = "port: 1-65535";
        return false;
    }
    if (label != NULL && (!cJSON_IsString(label) || label->valuestring[0] == '\0' ||
                          strlen(label->valuestring) > CFG_LABEL_MAX)) {
        r->problem = "label: 1-63 bytes";
        return false;
    }
    if (label != NULL) {
        strlcpy(s->label, label->valuestring, sizeof(s->label));
    }
    r->geometry_changed = rgbw != s->rgbw || leds != s->leds;
    r->bright_given = has_bright;
    s->rgbw = rgbw;
    s->leds = (uint16_t)leds;
    s->brightness = (uint8_t)bright;
    s->sn_port = (uint16_t)port;
    return true;
}

static esp_err_t h_config_put(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    cJSON *body = http_read_json(req, 1024);
    if (body == NULL) {
        return http_rejected(req);
    }
    config_req_t r = { .body = body };
    fw_settings_t s;
    esp_err_t err = config_update(apply_config, &r, &s);
    cJSON_Delete(body);
    if (err == ESP_ERR_INVALID_ARG) {
        return http_send_error(req, 400, r.problem);
    }
    if (err != ESP_OK) {
        return http_send_error(req, 500, "saving failed");
    }
    if (r.geometry_changed && !slr_rec_stop_reason("layout changed")) {
        ESP_LOGW(TAG, "recording did not stop on a layout change");
    }
    if (r.geometry_changed && !slr_play_stop_reason("layout changed")) {
        ESP_LOGW(TAG, "playback did not stop on a layout change");
    }
    leds_set_layout(s.rgbw, s.leds);
    if (r.bright_given) {
        /* Otherwise a controller's SET_BRIGHTNESS stays in effect. */
        leds_set_brightness(s.brightness);
    }
    sn_server_set_label(s.label);
    if (r.geometry_changed) {
        /* The controller's DEVICE_INFO no longer describes the strips. */
        sn_server_end_session();
    }
    sn_server_info_t sn;
    sn_server_get_info(&sn); /* the port ShieldNet was started with */
    cJSON *o = config_json(&s);
    cJSON_AddBoolToObject(o, "restart_required", s.sn_port != sn.port);
    return http_send_json(req, 200, o);
}

static cJSON *demo_json(void)
{
    leds_state_t l;
    leds_get_state(&l);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "on", l.demo);
    cJSON_AddNumberToObject(o, "effect", l.effect);
    cJSON_AddStringToObject(o, "name", effects_name(l.effect));
    cJSON_AddNumberToObject(o, "speed", l.speed);
    return o;
}

static esp_err_t h_demo_get(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    return http_send_json(req, 200, demo_json());
}

/* PUT /api/demo {"on","effect","speed"}, every member optional. */
static bool apply_demo(fw_settings_t *s, void *arg)
{
    const cJSON *body = arg;
    int effect = s->effect, speed = s->speed;
    bool has_effect, has_speed;
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(body, "on");
    if (!opt_int(body, "effect", 0, EFFECT_COUNT - 1, &effect, &has_effect) ||
        !opt_int(body, "speed", EFFECT_SPEED_MIN, EFFECT_SPEED_MAX, &speed, &has_speed) ||
        (on != NULL && !cJSON_IsBool(on))) {
        return false;
    }
    if (on != NULL) {
        s->demo = cJSON_IsTrue(on);
    }
    s->effect = (uint8_t)effect;
    s->speed = (uint8_t)speed;
    return true;
}

/* Live demo changes with the saved one, under the config lock. */
static void apply_demo_live(const fw_settings_t *s, void *arg)
{
    (void)arg;
    leds_set_effect((effect_t)s->effect, s->speed);
    leds_set_demo(s->demo);
}

static esp_err_t h_demo_put(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    cJSON *body = http_read_json(req, 512);
    if (body == NULL) {
        return http_rejected(req);
    }
    fw_settings_t s;
    esp_err_t err = config_update_apply(apply_demo, apply_demo_live, body, &s);
    cJSON_Delete(body);
    if (err == ESP_ERR_INVALID_ARG) {
        return http_send_error(req, 400, "on: boolean, effect: 0-15, speed: 20-200");
    }
    if (err != ESP_OK) {
        return http_send_error(req, 500, "saving failed");
    }
    if (s.demo) {
        slr_play_stop_reason("demo");
    }
    return http_send_json(req, 200, demo_json());
}

/* PUT /api/wifi, PUT /api/psk and POST /api/factory-reset need the admin
 * password again ("current"), checked and throttled as in PUT /api/password:
 * a token seen on the wire (plain HTTP) cannot move, re-key or wipe the
 * board. Wipes "current". On false the error has been sent: the caller wipes
 * its own secrets, deletes body and returns http_rejected(req). */
static bool password_confirmed(httpd_req_t *req, cJSON *body)
{
    auth_result_t ar = auth_verify(httpd_req_to_sockfd(req), http_json_str(body, "current"));
    http_json_wipe(body, "current");
    if (ar == AUTH_THROTTLED) {
        http_send_error(req, 429, "too many attempts, try later");
    } else if (ar != AUTH_OK) {
        http_send_error(req, 403, "current password is wrong");
    }
    return ar == AUTH_OK;
}

/* PUT /api/wifi {"ssid","password","current"}: stored, then restart. */
static esp_err_t h_wifi(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    cJSON *body = http_read_json(req, 512);
    if (body == NULL) {
        return http_rejected(req);
    }
    if (!password_confirmed(req, body)) {
        http_json_wipe(body, "password");
        cJSON_Delete(body);
        return http_rejected(req);
    }
    const char *ssid = http_json_str(body, "ssid");
    const char *pass = http_json_str(body, "password");
    /* Omitted: an open network. Present but not a string: refused. */
    bool typed = pass != NULL || cJSON_GetObjectItemCaseSensitive(body, "password") == NULL;
    esp_err_t err = typed ? config_set_wifi(ssid, pass != NULL ? pass : "") : ESP_ERR_INVALID_ARG;
    http_json_wipe(body, "password");
    cJSON_Delete(body);
    if (err == ESP_ERR_INVALID_ARG) {
        return http_send_error(req, 400, "ssid: 1-32 characters, password: empty, 8-63 characters or 64 hex digits");
    }
    if (err != ESP_OK) {
        return http_send_error(req, 500, "saving failed");
    }
    http_schedule_reboot(1000);
    return http_send_ok(req);
}

/* PUT /api/psk {"psk":"<64 hex>","current"}: a new k_dev, then restart. */
static esp_err_t h_psk(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
#if !CONFIG_FW_API_ALLOW_PSK_CHANGE
    return http_send_error(req, 403, "PSK changes over HTTP are disabled; factory reset instead");
#else
    cJSON *body = http_read_json(req, 512);
    if (body == NULL) {
        return http_rejected(req);
    }
    if (!password_confirmed(req, body)) {
        http_json_wipe(body, "psk");
        cJSON_Delete(body);
        return http_rejected(req);
    }
    const char *hex = http_json_str(body, "psk");
    uint8_t psk[32], k_dev[32], device_id[8];
    size_t len = 0;
    config_device_id(device_id);
    int rc = hex != NULL && strlen(hex) == 64
                 ? sodium_hex2bin(psk, sizeof(psk), hex, 64, NULL, &len, NULL)
                 : -1;
    http_json_wipe(body, "psk");
    cJSON_Delete(body);
    if (rc != 0 || len != sizeof(psk) || sn_provision_kdev(psk, device_id, k_dev) != 0) {
        sodium_memzero(psk, sizeof(psk));
        return http_send_error(req, 400, "psk: 64 hexadecimal digits");
    }
    esp_err_t err = config_set_kdev(k_dev, device_id);
    sodium_memzero(k_dev, sizeof(k_dev));
    if (err != ESP_OK) {
        return http_send_error(req, 500, "saving failed");
    }
    ESP_LOGW(TAG, "ShieldNet key changed; restarting");
    http_schedule_reboot(1000);
    return http_send_ok(req);
#endif
}

/* PUT /api/password {"current","new"}: every session is logged out. */
static esp_err_t h_password(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    cJSON *body = http_read_json(req, 512);
    if (body == NULL) {
        return http_rejected(req);
    }
    const char *cur = http_json_str(body, "current");
    const char *new_pw = http_json_str(body, "new");
    int status = 200;
    const char *msg = NULL;
    /* Throttled like /api/login: a stolen token is no password oracle. */
    auth_result_t ar = auth_verify(httpd_req_to_sockfd(req), cur);
    if (ar == AUTH_THROTTLED) {
        status = 429;
        msg = "too many attempts, try later";
    } else if (ar != AUTH_OK) {
        status = 403;
        msg = "current password is wrong";
    } else if (config_set_password(new_pw) != ESP_OK) {
        status = 400;
        msg = "new: 8-128 characters";
    }
    http_json_wipe(body, "current");
    http_json_wipe(body, "new");
    cJSON_Delete(body);
    if (msg != NULL) {
        return http_send_error(req, status, msg);
    }
    auth_logout_all();
    return http_send_ok(req);
}

static esp_err_t h_reboot(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    http_schedule_reboot(1000);
    return http_send_ok(req);
}

/* POST /api/factory-reset {"current"}: erase NVS, restart in setup mode. */
static esp_err_t h_factory_reset(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    cJSON *body = http_read_json(req, 512);
    if (body == NULL) {
        return http_rejected(req);
    }
    if (!password_confirmed(req, body)) {
        cJSON_Delete(body);
        return http_rejected(req);
    }
    cJSON_Delete(body);
    http_schedule_factory_reset(1000);
    return http_send_ok(req);
}

/* ---- SD card files ----------------------------------------------------- */

#define SD_PREFIX   "/api/sd/"
#define SD_NAME_MAX 64
#define SD_TMP      SD_MOUNT_POINT "/" SD_REPLACE_TMP
#if CONFIG_FW_SD_ENABLE
#define SD_MAX_BODY ((size_t)CONFIG_FW_SD_MAX_UPLOAD_KB * 1024)
#else
#define SD_MAX_BODY ((size_t)1024 * 1024) /* no card: every SD request gets 503 */
#endif

/* A file in the card's root: [A-Za-z0-9._-], 1-64 characters, no leading dot. */
static bool sd_name(httpd_req_t *req, char *path, size_t cap)
{
    const char *name = req->uri + strlen(SD_PREFIX);
    size_t len = strcspn(name, "?#");
    if (len == 0 || len > SD_NAME_MAX || name[0] == '.') {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        if (!isalnum((unsigned char)c) && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    snprintf(path, cap, SD_MOUNT_POINT "/%.*s", (int)len, name);
    return true;
}

/* On true, the caller must sd_card_release(). */
static bool sd_ready(httpd_req_t *req)
{
    if (!http_require_auth(req)) {  /* also refuses once a restart is pending */
        return false;
    }
    if (!sd_card_acquire()) {
        http_send_error(req, 503, "no SD card");
        return false;
    }
    return true;
}

static esp_err_t sd_list(httpd_req_t *req)
{
    DIR *dir = opendir(SD_MOUNT_POINT);
    if (dir == NULL) {
        return http_send_error(req, 500, "cannot read the card");
    }
    cJSON *arr = cJSON_CreateArray();
    struct dirent *e;
    char path[sizeof(SD_MOUNT_POINT) + 1 + 256];
    while (sd_card_is_mounted() && (e = readdir(dir)) != NULL) {
        if (e->d_name[0] == '~' || e->d_name[0] == '.') {
            continue;
        }
        snprintf(path, sizeof(path), SD_MOUNT_POINT "/%s", e->d_name);
        struct stat st;
        if (stat(path, &st) != 0) {
            continue;
        }
        cJSON *f = cJSON_CreateObject();
        cJSON_AddStringToObject(f, "name", e->d_name);
        cJSON_AddBoolToObject(f, "dir", S_ISDIR(st.st_mode));
        cJSON_AddNumberToObject(f, "size", (double)st.st_size);
        cJSON_AddItemToArray(arr, f);
    }
    closedir(dir);
    if (!sd_card_is_mounted()) {
        cJSON_Delete(arr);
        return http_send_error(req, 503, "no SD card");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "files", arr);
    uint64_t total = 0, free_b = 0;
    if (sd_card_space(&total, &free_b) == ESP_OK) {
        cJSON_AddNumberToObject(o, "total", (double)total);
        cJSON_AddNumberToObject(o, "free", (double)free_b);
    }
    return http_send_json(req, 200, o);
}

static esp_err_t h_sd_list(httpd_req_t *req)
{
    if (!sd_ready(req)) {
        return http_rejected(req);
    }
    esp_err_t err = sd_list(req);
    sd_card_release();
    return err;
}

static esp_err_t sd_get(httpd_req_t *req)
{
    char path[sizeof(SD_MOUNT_POINT) + 2 + SD_NAME_MAX];
    if (!sd_name(req, path, sizeof(path))) {
        return http_send_error(req, 400, "bad file name");
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return http_send_error(req, 404, "no such file");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    http_common_headers(req);
    static char chunk[4096];
    size_t n;
    esp_err_t err = ESP_OK;
    while (err == ESP_OK && (n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        err = sd_card_is_mounted() ? httpd_resp_send_chunk(req, chunk, n) : ESP_FAIL;
    }
    if (err == ESP_OK && ferror(f)) {
        err = ESP_FAIL;
    }
    fclose(f);
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    return err;
}

static esp_err_t h_sd_get(httpd_req_t *req)
{
    if (!sd_ready(req)) {
        return http_rejected(req);
    }
    esp_err_t err = sd_get(req);
    sd_card_release();
    return err;
}

static esp_err_t sd_put(httpd_req_t *req)
{
    char path[sizeof(SD_MOUNT_POINT) + 2 + SD_NAME_MAX];
    if (!sd_name(req, path, sizeof(path))) {
        return http_send_error(req, 400, "bad file name");
    }
    if (req->content_len > SD_MAX_BODY) {
        return http_send_error(req, 413, "file too large");
    }
    slr_files_lock();
    bool in_use = slr_files_busy(path);
    /* Before SD_TMP is rewritten: finish a replace a failed upload left behind. */
    bool stuck = sd_replace_recover(SD_MOUNT_POINT) == SD_REPLACE_STUCK;
    slr_files_unlock();
    if (in_use) {
        return http_send_error(req, 409, "file in use");
    }
    if (stuck) {
        return http_send_error(req, 500, "interrupted upload not recovered");
    }
    struct stat st;
    if (stat(path, &st) == 0 && !S_ISREG(st.st_mode)) {
        return http_send_error(req, 409, "not a file");
    }
    /* Into a temporary file first, so a failed upload leaves the old file. */
    FILE *f = fopen(SD_TMP, "wb");
    if (f == NULL) {
        return http_send_error(req, 500, "cannot write the card");
    }
    static char chunk[4096];
    size_t left = req->content_len;
    const int64_t deadline = http_body_deadline(req);
    bool ok = true;
    while (ok && left > 0) {
        size_t want = left < sizeof(chunk) ? left : sizeof(chunk);
        int r;
        do {
            r = esp_timer_get_time() < deadline ? httpd_req_recv(req, chunk, want) : HTTPD_SOCK_ERR_TIMEOUT;
        } while (r == HTTPD_SOCK_ERR_TIMEOUT && sd_card_is_mounted() && esp_timer_get_time() < deadline);
        ok = r > 0 && sd_card_is_mounted() && fwrite(chunk, 1, (size_t)r, f) == (size_t)r;
        if (ok) {
            left -= (size_t)r;
        }
    }
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        remove(SD_TMP);
        return http_send_error(req, 500, "upload failed");
    }
    if (!sd_card_is_mounted()) {
        remove(SD_TMP);
        return http_send_error(req, 503, "no SD card");
    }
    /* sd_replace_commit journals the swap; sd_replace_recover (at mount
     * and above) finishes it after a power cut. */
    slr_files_lock();
    if (slr_files_busy(path)) {
        remove(SD_TMP);
        slr_files_unlock();
        return http_send_error(req, 409, "file in use");
    }
    sd_replace_result_t rr = sd_replace_commit(SD_MOUNT_POINT, path + sizeof(SD_MOUNT_POINT));
    slr_files_unlock();
    if (rr == SD_REPLACE_NOT_FILE) {
        return http_send_error(req, 409, "not a file");
    }
    if (rr != SD_REPLACE_OK) {
        return http_send_error(req, 500, "rename failed");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddNumberToObject(o, "bytes", (double)req->content_len);
    return http_send_json(req, 200, o);
}

static esp_err_t h_sd_put(httpd_req_t *req)
{
    if (!sd_ready(req)) {
        return http_rejected(req);
    }
    esp_err_t err = sd_put(req);
    sd_card_release();
    return err;
}

static esp_err_t sd_delete(httpd_req_t *req)
{
    char path[sizeof(SD_MOUNT_POINT) + 2 + SD_NAME_MAX];
    if (!sd_name(req, path, sizeof(path))) {
        return http_send_error(req, 400, "bad file name");
    }
    slr_files_lock();
    if (slr_files_busy(path)) {
        slr_files_unlock();
        return http_send_error(req, 409, "file in use");
    }
    /* After a replace cut inside a FAT rename, the name may share its clusters with a ~ name. */
    if (sd_replace_recover(SD_MOUNT_POINT) == SD_REPLACE_STUCK) {
        slr_files_unlock();
        return http_send_error(req, 500, "interrupted upload not recovered");
    }
    int rc = remove(path);
    slr_files_unlock();
    if (rc != 0) {
        return http_send_error(req, 404, "no such file");
    }
    return http_send_ok(req);
}

static esp_err_t h_sd_delete(httpd_req_t *req)
{
    if (!sd_ready(req)) {
        return http_rejected(req);
    }
    esp_err_t err = sd_delete(req);
    sd_card_release();
    return err;
}

/* ---- recording --------------------------------------------------------- */

static esp_err_t h_record_get(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    return http_send_json(req, 200, record_json(true));
}

/* PUT /api/record {"on": bool, "name": "<name>.slr"?} */
static esp_err_t h_record_put(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    cJSON *body = http_read_json(req, 512);
    if (body == NULL) {
        return http_rejected(req);
    }
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(body, "on");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(body, "name");
    if (!cJSON_IsBool(on) || (name != NULL && !cJSON_IsString(name))) {
        cJSON_Delete(body);
        return http_send_error(req, 400, "on: boolean, name: <name>.slr");
    }
    if (cJSON_IsTrue(on)) {
        if (!sd_card_is_mounted()) {
            cJSON_Delete(body);
            return http_send_error(req, 503, "no SD card");
        }
        if (leds_get_demo()) {
            cJSON_Delete(body);
            return http_send_error(req, 409, "demo mode is on");
        }
        esp_err_t err = slr_rec_start(name != NULL ? name->valuestring : NULL);
        cJSON_Delete(body);
        switch (err) {
        case ESP_OK:
            break;
        case ESP_ERR_NOT_SUPPORTED:
            return http_send_error(req, 503, "recording unavailable");
        case ESP_ERR_INVALID_ARG:
            return http_send_error(req, 400, "bad file name");
        case ESP_ERR_NOT_FOUND:
            return http_send_error(req, 503, "no SD card");
        case ESP_ERR_NO_MEM:
            return http_send_error(req, 503, "not enough memory to record");
        case ESP_ERR_INVALID_STATE:
            return http_send_error(req, 409, "busy: recording or playback in progress");
        case ESP_ERR_NOT_FINISHED:
            return http_send_error(req, 409, "file exists or in use");
        case ESP_ERR_NOT_ALLOWED:
            return http_send_error(req, 500, "interrupted upload not recovered");
        default:
            return http_send_error(req, 500, "cannot create the file");
        }
    } else {
        cJSON_Delete(body);
        if (!slr_rec_stop()) {
            return http_send_error(req, 500, "recording did not stop in time");
        }
    }
    return http_send_json(req, 200, record_json(true));
}

/* ---- playback ---------------------------------------------------------- */

static esp_err_t h_playback_get(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    return http_send_json(req, 200, playback_json(true));
}

static bool set_autoplay(fw_settings_t *s, void *arg)
{
    strlcpy(s->autoplay, (const char *)arg, sizeof(s->autoplay));
    return true;
}

/* PUT /api/playback {"on": bool, "name": "<name>.slr", "loop": bool, "autoplay": "<name>.slr" or ""} */
static esp_err_t h_playback_put(httpd_req_t *req)
{
    if (!http_require_auth(req)) {
        return http_rejected(req);
    }
    cJSON *body = http_read_json(req, 512);
    if (body == NULL) {
        return http_rejected(req);
    }
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(body, "on");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(body, "name");
    const cJSON *loop = cJSON_GetObjectItemCaseSensitive(body, "loop");
    const cJSON *autoplay = cJSON_GetObjectItemCaseSensitive(body, "autoplay");
    if ((on != NULL && !cJSON_IsBool(on)) || (name != NULL && !cJSON_IsString(name)) ||
        (loop != NULL && !cJSON_IsBool(loop)) || (autoplay != NULL && !cJSON_IsString(autoplay))) {
        cJSON_Delete(body);
        return http_send_error(req, 400, "on: boolean, name: <name>.slr, loop: boolean, autoplay: <name>.slr or \"\"");
    }
    const bool start = cJSON_IsTrue(on);
    if (start && name == NULL) {
        cJSON_Delete(body);
        return http_send_error(req, 400, "name: <name>.slr");
    }
    if (autoplay != NULL && autoplay->valuestring[0] != '\0' && !slr_name_valid(autoplay->valuestring)) {
        cJSON_Delete(body);
        return http_send_error(req, 400, "bad autoplay name");
    }
    char file[65] = "", auto_name[65] = "";
    if (name != NULL && strlcpy(file, name->valuestring, sizeof(file)) >= sizeof(file)) {
        file[0] = '\0'; /* too long: refused below as a bad file name */
    }
    if (autoplay != NULL) {
        strlcpy(auto_name, autoplay->valuestring, sizeof(auto_name));
    }
    const bool has_autoplay = autoplay != NULL;
    const bool want_loop = loop == NULL || cJSON_IsTrue(loop);
    const bool has_on = on != NULL;
    cJSON_Delete(body);

    if (has_autoplay && config_update(set_autoplay, auto_name, NULL) != ESP_OK) {
        return http_send_error(req, 500, "saving failed");
    }
    if (start) {
        if (!sd_card_is_mounted()) {
            return http_send_error(req, 503, "no SD card");
        }
        slr_layout_t got = { 0 };
        switch (slr_play_start(file, want_loop, &got)) {
        case ESP_OK:
            break;
        case ESP_ERR_NOT_SUPPORTED:
            return http_send_error(req, 503, "playback unavailable");
        case ESP_ERR_INVALID_ARG:
            return http_send_error(req, 400, "bad file name");
        case ESP_ERR_NOT_FOUND:
            return http_send_error(req, sd_card_is_mounted() ? 404 : 503,
                                   sd_card_is_mounted() ? "no such file" : "no SD card");
        case ESP_ERR_INVALID_STATE:
            return http_send_error(req, 409, "recording in progress");
        case ESP_ERR_INVALID_SIZE: {
            char msg[96];
            snprintf(msg, sizeof(msg), "recording is for %u x %u %s, the strips are %d x %u %s",
                     (unsigned)got.strips, (unsigned)got.leds, got.rgbw ? "RGBW" : "RGB",
                     BOARD_STRIP_COUNT, (unsigned)leds_get_count(), leds_get_rgbw() ? "RGBW" : "RGB");
            return http_send_error(req, 409, msg);
        }
        case ESP_ERR_INVALID_RESPONSE:
            return http_send_error(req, 400, "not a playable .slr file");
        case ESP_ERR_NO_MEM:
            return http_send_error(req, 503, "not enough memory to play");
        default:
            return http_send_error(req, 500, "player not responding");
        }
    } else if (has_on && !slr_play_stop()) {
        return http_send_error(req, 500, "player not responding");
    }
    return http_send_json(req, 200, playback_json(true));
}

/* ---- server ------------------------------------------------------------ */

static const http_route_t s_routes[] = {
    { "/", HTTP_GET, h_root, 0 },
    { "/api/info", HTTP_GET, h_info, 0 },
    { "/api/status", HTTP_GET, h_status, 0 },
    { "/api/effects", HTTP_GET, h_effects, 0 },
    { "/api/login", HTTP_POST, h_login, HTTP_JSON_MAX },
    { "/api/logout", HTTP_POST, h_logout, 0 },
    { "/api/config", HTTP_GET, h_config_get, 0 },
    { "/api/config", HTTP_PUT, h_config_put, HTTP_JSON_MAX },
    { "/api/demo", HTTP_GET, h_demo_get, 0 },
    { "/api/demo", HTTP_PUT, h_demo_put, HTTP_JSON_MAX },
    { "/api/wifi", HTTP_PUT, h_wifi, HTTP_JSON_MAX },
    { "/api/psk", HTTP_PUT, h_psk, HTTP_JSON_MAX },
    { "/api/password", HTTP_PUT, h_password, HTTP_JSON_MAX },
    { "/api/reboot", HTTP_POST, h_reboot, 0 },
    { "/api/factory-reset", HTTP_POST, h_factory_reset, HTTP_JSON_MAX },
    { "/api/record", HTTP_GET, h_record_get, 0 },
    { "/api/record", HTTP_PUT, h_record_put, HTTP_JSON_MAX },
    { "/api/playback", HTTP_GET, h_playback_get, 0 },
    { "/api/playback", HTTP_PUT, h_playback_put, HTTP_JSON_MAX },
    { "/api/sd", HTTP_GET, h_sd_list, 0 },
    { SD_PREFIX "*", HTTP_GET, h_sd_get, 0 },
    { SD_PREFIX "*", HTTP_PUT, h_sd_put, SD_MAX_BODY },
    { SD_PREFIX "*", HTTP_DELETE, h_sd_delete, 0 },
};

esp_err_t http_api_start(void)
{
    auth_init();
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = sizeof(s_routes) / sizeof(s_routes[0]);
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true;
    /* httpd serves one request at a time: a stalled client blocks it for at
     * most this long per receive or send. */
    cfg.recv_wait_timeout = 1;
    cfg.send_wait_timeout = 1;
    /* Argon2id verification needs about 5 KiB of blocks on the stack, on top
     * of httpd and the handler: 8 KiB overflowed. Internal RAM, because
     * handlers write NVS (flash writes stop the cache, and PSRAM with it). */
    cfg.stack_size = 16384;
    httpd_handle_t server = NULL;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &cfg), TAG, "HTTP server");
    ESP_RETURN_ON_ERROR(http_register_routes(server, s_routes, sizeof(s_routes) / sizeof(s_routes[0])),
                        TAG, "routes");
    ESP_LOGI(TAG, "HTTP API on port 80");
    return ESP_OK;
}
