/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Shared by the provisioning portal and the station HTTP API. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "esp_http_server.h"

#define HTTP_JSON_MAX 2048

/* Sends obj (and frees it) with the given status code. */
esp_err_t http_send_json(httpd_req_t *req, int status, cJSON *obj);
esp_err_t http_send_ok(httpd_req_t *req);
esp_err_t http_send_error(httpd_req_t *req, int status, const char *msg);

/* Reads and parses a JSON object body of at most max bytes. The raw body is
 * wiped before it is freed: request bodies carry passwords and the PSK. NULL
 * after sending the error response itself. */
cJSON *http_read_json(httpd_req_t *req, size_t max);

/* Wipes a parsed string member in place (before cJSON_Delete). */
void http_json_wipe(cJSON *obj, const char *key);
/* A string member, or NULL. */
const char *http_json_str(const cJSON *obj, const char *key);

/* Bearer token check; on failure sends 401 and returns false. */
bool http_require_auth(httpd_req_t *req);
/* The bearer token of the request, or false. */
bool http_bearer(httpd_req_t *req, char *token, size_t cap);

/* A route: its handler runs only for a body of at most max_body bytes. The
 * table must outlive the server (httpd keeps a pointer to each entry). */
typedef struct {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *req);
    size_t max_body;
} http_route_t;
esp_err_t http_register_routes(httpd_handle_t server, const http_route_t *routes, size_t n);

/* What a handler returns after an error response (http_send_error returns it
 * already): with a request body, ESP_FAIL, so httpd closes the connection
 * rather than draining the unread body. */
esp_err_t http_rejected(httpd_req_t *req);

/* Restarts the chip after ms, from a task of its own, so the response gets
 * out first and the caller never waits for the SD card. From then on every
 * authenticated or body-carrying request answers 503. A restart already
 * scheduled or under way wins: a later call changes nothing. */
void http_schedule_reboot(int ms);
/* The same, and the restart erases NVS (factory reset) after the card is
 * unmounted. */
void http_schedule_factory_reset(int ms);
/* Unmounts the card, erases NVS if erase is true or a factory reset was asked
 * for before this point, and restarts; never returns. The first task to get
 * here does it; a later caller waits for that restart, and its erase still
 * happens if the first has not yet checked for one. Every restart after boot
 * comes through here, so none cuts an erase short. */
void http_restart_now(bool erase);
/* Sends 503 and returns true once a restart is scheduled. */
bool http_reboot_pending(httpd_req_t *req);
/* When the request's whole body must have arrived (esp_timer time, us). */
int64_t http_body_deadline(httpd_req_t *req);
/* httpd_req_recv, retrying receive timeouts until the deadline; past it,
 * HTTPD_SOCK_ERR_TIMEOUT. */
int http_recv(httpd_req_t *req, char *buf, size_t len, int64_t deadline);

/* Security headers for every response. */
void http_common_headers(httpd_req_t *req);
