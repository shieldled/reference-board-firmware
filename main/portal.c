/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "portal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "sodium.h"

#include "shieldnet/sn_kdf.h"

#include "config.h"
#include "dns_server.h"
#include "http_util.h"
#include "net.h"
#include "wifi_pass.h"

static const char *TAG = "portal";

extern const char provision_html_start[] asm("_binary_provision_html_start");
extern const char provision_html_end[] asm("_binary_provision_html_end");

static char s_url[32];

static esp_err_t h_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    http_common_headers(req);
    return httpd_resp_send(req, provision_html_start, provision_html_end - provision_html_start);
}

static esp_err_t h_info(httpd_req_t *req)
{
    uint8_t id[8];
    char hex[17];
    config_device_id(id);
    sodium_bin2hex(hex, sizeof(hex), id, sizeof(id));
    fw_settings_t s;
    config_get(&s);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "firmware", esp_app_get_description()->version);
    cJSON_AddStringToObject(o, "device_id", hex);
    cJSON_AddStringToObject(o, "hostname", net_hostname());
    cJSON_AddStringToObject(o, "label", s.label);
    cJSON_AddStringToObject(o, "state", net_state_name(net_get_state()));
    return http_send_json(req, 200, o);
}

static esp_err_t h_scan(httpd_req_t *req)
{
    /* On the heap, not static: a provisioned device never pays for it. */
    const int max = 20;
    wifi_ap_record_t *recs = calloc(max, sizeof(*recs));
    if (recs == NULL) {
        return http_send_error(req, 500, "no memory");
    }
    int n = net_scan(recs, max);
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        if (recs[i].ssid[0] == '\0') {
            continue;
        }
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", (const char *)recs[i].ssid);
        cJSON_AddNumberToObject(o, "rssi", recs[i].rssi);
        cJSON_AddBoolToObject(o, "secure", recs[i].authmode != WIFI_AUTH_OPEN);
        cJSON_AddItemToArray(arr, o);
    }
    free(recs);
    cJSON *root = cJSON_CreateObject();
    cJSON_AddItemToObject(root, "networks", arr);
    return http_send_json(req, 200, root);
}

static bool is_hex64(const char *s)
{
    if (s == NULL || strlen(s) != 64) {
        return false;
    }
    for (int i = 0; i < 64; i++) {
        if (!isxdigit((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

static void wipe_secrets(cJSON *body)
{
    http_json_wipe(body, "psk");
    http_json_wipe(body, "wifi_password");
    http_json_wipe(body, "admin_password");
}

/* POST /api/provision
 * {"ssid","wifi_password","psk":"<64 hex>","label","admin_password"} */
static bool set_label(fw_settings_t *s, void *arg)
{
    strlcpy(s->label, arg, sizeof(s->label));
    return true;
}

static esp_err_t h_provision(httpd_req_t *req)
{
    cJSON *body = http_read_json(req, HTTP_JSON_MAX);
    if (body == NULL) {
        return http_rejected(req);
    }
    const char *ssid = http_json_str(body, "ssid");
    const char *wpass = http_json_str(body, "wifi_password");
    const char *psk_hex = http_json_str(body, "psk");
    const char *label = http_json_str(body, "label");
    const char *admin = http_json_str(body, "admin_password");
    /* Omitted: an open network. Present but not a string: refused. */
    bool wpass_typed = wpass != NULL || cJSON_GetObjectItemCaseSensitive(body, "wifi_password") == NULL;
    if (wpass == NULL) {
        wpass = "";
    }

    const char *problem = NULL;
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > CFG_SSID_MAX) {
        problem = "ssid: 1-32 characters";
    } else if (!wpass_typed || !wifi_pass_ok(wpass)) {
        problem = "wifi_password: empty (open network), 8-63 characters or 64 hex digits";
    } else if (!is_hex64(psk_hex)) {
        problem = "psk: 64 hexadecimal digits";
    } else if (admin == NULL || strlen(admin) < 8 || strlen(admin) > 128) {
        problem = "admin_password: 8-128 characters";
    } else if (label != NULL && strlen(label) > CFG_LABEL_MAX) {
        problem = "label: at most 63 bytes";
    }
    if (problem != NULL) {
        wipe_secrets(body);
        cJSON_Delete(body);
        return http_send_error(req, 400, problem);
    }

    /* PSK -> k_dev, and every copy of the PSK erased, before anything else
     * (transport 3.2). sn_provision_kdev wipes psk whatever it returns. */
    uint8_t psk[32], k_dev[32], device_id[8];
    size_t len = 0;
    config_device_id(device_id);
    int rc = sodium_hex2bin(psk, sizeof(psk), psk_hex, 64, NULL, &len, NULL);
    http_json_wipe(body, "psk");
    if (rc != 0 || len != sizeof(psk) || sn_provision_kdev(psk, device_id, k_dev) != 0) {
        sodium_memzero(psk, sizeof(psk));
        wipe_secrets(body);
        cJSON_Delete(body);
        return http_send_error(req, 400, "psk rejected");
    }

    /* First: a hash an unfinished factory reset left behind (partitions.md)
     * would make the board provisioned, with that old password, as soon as
     * Wi-Fi and k_dev are stored below. */
    esp_err_t err = config_clear_password();
    if (err == ESP_OK) err = config_set_kdev(k_dev, device_id);
    sodium_memzero(k_dev, sizeof(k_dev));
    if (err == ESP_OK) err = config_set_wifi(ssid, wpass);
    if (err == ESP_OK && label != NULL && label[0] != '\0') {
        fw_settings_t s;
        err = config_update(set_label, (void *)label, &s);
    }
    /* Last: config_is_provisioned() needs pwhash, so a failure above leaves
     * the board in setup mode. */
    if (err == ESP_OK) err = config_set_password(admin);
    wipe_secrets(body);
    cJSON_Delete(body);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "storing the configuration failed: %s", esp_err_to_name(err));
        return http_send_error(req, 500, "storing the configuration failed");
    }

    ESP_LOGI(TAG, "provisioned; restarting as a station");
    char hex[17];
    sodium_bin2hex(hex, sizeof(hex), device_id, sizeof(device_id));
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", true);
    cJSON_AddStringToObject(o, "device_id", hex);
    cJSON_AddStringToObject(o, "hostname", net_hostname());
    http_schedule_reboot(2000);
    return http_send_json(req, 200, o);
}

/* Captive-portal probes and unknown paths: to the form. */
static esp_err_t h_redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", s_url);
    return httpd_resp_sendstr(req, "Redirecting to the setup page");
}

static esp_err_t h_not_found(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", s_url);
    /* iOS only detects the portal if the reply has a body. */
    esp_err_t r = httpd_resp_sendstr(req, "Redirecting to the setup page");
    return r != ESP_OK ? r : http_rejected(req);
}

static const http_route_t s_routes[] = {
    { "/", HTTP_GET, h_root, 0 },
    { "/api/info", HTTP_GET, h_info, 0 },
    { "/api/scan", HTTP_GET, h_scan, 0 },
    { "/api/provision", HTTP_POST, h_provision, HTTP_JSON_MAX },
    { "/generate_204", HTTP_GET, h_redirect, 0 },
    { "/gen_204", HTTP_GET, h_redirect, 0 },
    { "/hotspot-detect.html", HTTP_GET, h_redirect, 0 },
    { "/connecttest.txt", HTTP_GET, h_redirect, 0 },
    { "/ncsi.txt", HTTP_GET, h_redirect, 0 },
    { "/canonical.html", HTTP_GET, h_redirect, 0 },
    { "/success.txt", HTTP_GET, h_redirect, 0 },
};

esp_err_t portal_start(void)
{
    esp_netif_ip_info_t ip;
    ESP_RETURN_ON_FALSE(net_get_ip(&ip), ESP_FAIL, TAG, "AP has no address");
    snprintf(s_url, sizeof(s_url), "http://" IPSTR "/", IP2STR(&ip.ip));

    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = sizeof(s_routes) / sizeof(s_routes[0]) + 2;
    cfg.lru_purge_enable = true;
    /* httpd serves one request at a time: a stalled client blocks it for at
     * most this long per receive or send. */
    cfg.recv_wait_timeout = 1;
    cfg.send_wait_timeout = 1;
    cfg.stack_size = 16384; /* Argon2id hashing and the key derivation: see http_api.c */
    httpd_handle_t server = NULL;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &cfg), TAG, "HTTP server");
    ESP_RETURN_ON_ERROR(http_register_routes(server, s_routes, sizeof(s_routes) / sizeof(s_routes[0])),
                        TAG, "routes");
    ESP_RETURN_ON_ERROR(httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, h_not_found), TAG, "404");

    dns_server_config_t dns = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    ESP_RETURN_ON_FALSE(start_dns_server(&dns) != NULL, ESP_FAIL, TAG, "DNS server");
    ESP_LOGI(TAG, "setup page at %s", s_url);
    return ESP_OK;
}
