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

/* Restarts the chip after ms, so the response gets out first. From then on
 * every authenticated or body-carrying request answers 503. */
void http_schedule_reboot(int ms);
/* Sends 503 and returns true once a restart is scheduled. */
bool http_reboot_pending(httpd_req_t *req);
/* httpd_req_recv, giving up after a bounded number of receive timeouts. */
int http_recv(httpd_req_t *req, char *buf, size_t len);

/* Security headers for every response. */
void http_common_headers(httpd_req_t *req);
