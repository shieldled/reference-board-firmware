/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "http_util.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "sodium.h"

#include "auth.h"
#include "config.h"
#include "host_check.h"
#include "net.h"
#include "sd_card.h"

static const char *TAG = "http";

/* A whole body must arrive within BODY_BASE_US plus its length at
 * BODY_MIN_RATE bytes/s, so one slow client cannot hold the single httpd task
 * by trickling bytes. */
#define BODY_BASE_US  (10 * 1000000LL)
#define BODY_MIN_RATE 8192

#define REBOOT_STACK 4096 /* as the button task, which ran the factory reset alone before */

static atomic_bool s_reboot_pending;
/* The first task in http_restart_now restarts the chip; s_erase asks it to
 * erase NVS first. */
static atomic_bool s_restart_owned;
static atomic_bool s_erase;

static const char *status_line(int status)
{
    switch (status) {
    case 200: return "200 OK";
    case 202: return "202 Accepted";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 415: return "415 Unsupported Media Type";
    case 429: return "429 Too Many Requests";
    case 503: return "503 Service Unavailable";
    default:  return "500 Internal Server Error";
    }
}

void http_common_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
}

esp_err_t http_send_json(httpd_req_t *req, int status, cJSON *obj)
{
    char *text = obj != NULL ? cJSON_PrintUnformatted(obj) : NULL;
    cJSON_Delete(obj);
    if (text == NULL) {
        httpd_resp_set_status(req, status_line(500));
        return httpd_resp_sendstr(req, "{\"error\":\"no memory\"}");
    }
    httpd_resp_set_status(req, status_line(status));
    httpd_resp_set_type(req, "application/json");
    http_common_headers(req);
    esp_err_t err = httpd_resp_sendstr(req, text);
    cJSON_free(text);
    return err;
}

esp_err_t http_send_ok(httpd_req_t *req)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    return http_send_json(req, 200, o);
}

esp_err_t http_rejected(httpd_req_t *req)
{
    /* ESP_FAIL makes httpd close the connection. Otherwise it would read and
     * discard whatever is left of the body, which a client can trickle in. */
    return req->content_len > 0 ? ESP_FAIL : ESP_OK;
}

esp_err_t http_send_error(httpd_req_t *req, int status, const char *msg)
{
    if (req->content_len > 0) {
        httpd_resp_set_hdr(req, "Connection", "close");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", msg);
    esp_err_t err = http_send_json(req, status, o);
    return err != ESP_OK ? err : http_rejected(req);
}

/* A request header for host_check: NULL when absent or empty, "" (refused)
 * when it does not fit in buf. */
static const char *hdr_value(httpd_req_t *req, const char *field, char *buf, size_t cap)
{
    size_t len = httpd_req_get_hdr_value_len(req, field);
    if (len == 0) {
        return NULL;
    }
    if (len >= cap || httpd_req_get_hdr_value_str(req, field, buf, cap) != ESP_OK) {
        return "";
    }
    return buf;
}

/* DNS rebinding (main/host_check.h): true when the request names this board.
 * Otherwise answers it, with *ret the handler's return value: in setup mode a
 * redirect to the setup page (what the captive portal answers), else 403. */
static bool host_allowed(httpd_req_t *req, esp_err_t *ret)
{
    esp_netif_ip_info_t ip;
    char ipstr[16] = "";
    if (net_get_ip(&ip)) {
        snprintf(ipstr, sizeof(ipstr), IPSTR, IP2STR(&ip.ip));
    }
    const bool setup = net_get_state() == NET_STATE_PROVISIONING;
    const host_check_names_t names = { .ip = ipstr, .name = setup ? "" : net_hostname() };
    char host[64], origin[80];
    host_check_t v = host_check(&names, hdr_value(req, "Host", host, sizeof(host)),
                                hdr_value(req, "Origin", origin, sizeof(origin)), req->method != HTTP_GET);
    if (v == HOST_CHECK_OK) {
        return true;
    }
    if (v == HOST_CHECK_BAD_HOST && setup && ipstr[0] != '\0') {
        char url[32];
        snprintf(url, sizeof(url), "http://%s/", ipstr);
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", url);
        *ret = httpd_resp_sendstr(req, "Redirecting to the setup page");
        if (*ret == ESP_OK) {
            *ret = http_rejected(req);
        }
        return false;
    }
    *ret = http_send_error(req, 403, v == HOST_CHECK_BAD_HOST ? "host not allowed" : "origin not allowed");
    return false;
}

/* Every route's handler: refuses a request that does not name this board
 * (host_allowed), then a body over the route's limit, before the route sees
 * it (a GET or a body-less POST has a limit of 0). */
static esp_err_t guard(httpd_req_t *req)
{
    const http_route_t *rt = req->user_ctx;
    esp_err_t ret;
    if (!host_allowed(req, &ret)) {
        return ret;
    }
    if (req->content_len > rt->max_body) {
        return http_send_error(req, 413, rt->max_body == 0 ? "no body expected" : "body too large");
    }
    return rt->handler(req);
}

esp_err_t http_register_routes(httpd_handle_t server, const http_route_t *routes, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        const httpd_uri_t u = {
            .uri = routes[i].uri,
            .method = routes[i].method,
            .handler = guard,
            .user_ctx = (void *)&routes[i],
        };
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &u), TAG, "URI %s", routes[i].uri);
    }
    return ESP_OK;
}

int64_t http_body_deadline(httpd_req_t *req)
{
    return esp_timer_get_time() + BODY_BASE_US +
           (int64_t)req->content_len * 1000000LL / BODY_MIN_RATE;
}

int http_recv(httpd_req_t *req, char *buf, size_t len, int64_t deadline)
{
    for (;;) {
        if (esp_timer_get_time() >= deadline) {
            return HTTPD_SOCK_ERR_TIMEOUT;
        }
        int r = httpd_req_recv(req, buf, len);
        if (r != HTTPD_SOCK_ERR_TIMEOUT) {
            return r;
        }
    }
}

bool http_reboot_pending(httpd_req_t *req)
{
    /* One read: the button task can set the flag between two. */
    const bool pending = atomic_load(&s_reboot_pending);
    if (pending) {
        http_send_error(req, 503, "restarting");
    }
    return pending;
}

cJSON *http_read_json(httpd_req_t *req, size_t max)
{
    if (http_reboot_pending(req)) {
        return NULL;
    }
    /* Only application/json: a cross-site page cannot send that without a
     * CORS preflight, which this server never answers. */
    char type[32];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        strncasecmp(type, "application/json", 16) != 0) {
        http_send_error(req, 415, "Content-Type must be application/json");
        return NULL;
    }
    if (req->content_len == 0 || req->content_len > max) {
        http_send_error(req, req->content_len == 0 ? 400 : 413, "body missing or too large");
        return NULL;
    }
    size_t len = req->content_len;
    char *buf = malloc(len + 1);
    if (buf == NULL) {
        http_send_error(req, 500, "no memory");
        return NULL;
    }
    const int64_t deadline = http_body_deadline(req);
    size_t got = 0;
    while (got < len) {
        int r = http_recv(req, buf + got, len - got, deadline);
        if (r <= 0) {
            sodium_memzero(buf, len + 1);
            free(buf);
            return NULL; /* connection gone: nothing to answer */
        }
        got += (size_t)r;
    }
    buf[len] = '\0';
    /* An escaped NUL would end a parsed string early, and http_json_wipe would
     * leave the bytes after it in freed heap. No field needs one. */
    cJSON *obj = strstr(buf, "\\u0000") == NULL ? cJSON_ParseWithLength(buf, len) : NULL;
    sodium_memzero(buf, len + 1);
    free(buf);
    if (!cJSON_IsObject(obj)) {
        cJSON_Delete(obj);
        http_send_error(req, 400, "expected a JSON object");
        return NULL;
    }
    return obj;
}

void http_json_wipe(cJSON *obj, const char *key)
{
    /* Every member with that name: a duplicated key leaves a second copy. */
    for (cJSON *item = obj != NULL ? obj->child : NULL; item != NULL; item = item->next) {
        if (item->string != NULL && strcmp(item->string, key) == 0 && cJSON_IsString(item) &&
            item->valuestring != NULL) {
            sodium_memzero(item->valuestring, strlen(item->valuestring));
        }
    }
}

const char *http_json_str(const cJSON *obj, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

bool http_bearer(httpd_req_t *req, char *token, size_t cap)
{
    char hdr[16 + AUTH_TOKEN_HEX_LEN + 8];
    /* A truncated value is copied too: hdr is wiped on every way out. */
    bool ok = httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr)) == ESP_OK &&
              strncmp(hdr, "Bearer ", 7) == 0;
    if (ok) {
        strlcpy(token, hdr + 7, cap);
    }
    sodium_memzero(hdr, sizeof(hdr));
    return ok;
}

bool http_require_auth(httpd_req_t *req)
{
    char token[AUTH_TOKEN_HEX_LEN + 1];
    if (http_reboot_pending(req)) {
        return false;
    }
    bool ok = http_bearer(req, token, sizeof(token)) && auth_check(token);
    sodium_memzero(token, sizeof(token));
    if (ok) {
        return true;
    }
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Bearer");
    http_send_error(req, 401, "login required");
    return false;
}

void http_restart_now(bool erase)
{
    if (erase) {
        atomic_store(&s_erase, true);
    }
    atomic_store(&s_reboot_pending, true);
    if (atomic_exchange(&s_restart_owned, true)) {
        for (;;) {
            vTaskDelay(portMAX_DELAY); /* the owner restarts the chip, erasing first if asked in time */
        }
    }
    sd_card_unmount();
    if (atomic_load(&s_erase)) {
        /* The HTTP reset has answered already: this log is the only report. */
        const esp_err_t err = config_factory_reset();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "factory reset: erasing NVS failed: %s", esp_err_to_name(err));
        }
    }
    esp_restart();
}

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS((intptr_t)arg));
    http_restart_now(false);
}

void http_schedule_reboot(int ms)
{
    if (atomic_exchange(&s_reboot_pending, true)) {
        return; /* a restart is already on its way */
    }
    ESP_LOGW(TAG, "restarting in %d ms", ms);
    if (xTaskCreate(reboot_task, "reboot", REBOOT_STACK, (void *)(intptr_t)ms, 5, NULL) != pdPASS) {
        http_restart_now(false); /* no memory for a task: restart from the caller's */
    }
}

void http_schedule_factory_reset(int ms)
{
    atomic_store(&s_erase, true);
    http_schedule_reboot(ms);
}
