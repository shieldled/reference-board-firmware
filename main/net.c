/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "net.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sodium.h"

#include "config.h"
#include "http_util.h"

static const char *TAG = "net";

#define RETRY_MIN_MS 1000
#define RETRY_MAX_MS 30000
#define TRIAL_MS 60000 /* two RETRY_MAX_MS: 5-6 attempts on new credentials */

static volatile net_state_t s_state = NET_STATE_DOWN;
static esp_netif_t *s_sta;
static esp_netif_t *s_ap;
static net_ip_cb_t s_ip_cb;
static TimerHandle_t s_retry;
static esp_timer_handle_t s_trial; /* only while the credentials are on trial */
static atomic_bool s_trial_ip;     /* the trial got an address */
static bool s_trial_decided;       /* the timeout chose to revert (esp_timer task only) */
static uint32_t s_retry_ms = RETRY_MIN_MS;
static char s_hostname[32];
static char s_ap_ssid[33];
static char s_ssid[CFG_SSID_MAX + 1];
static SemaphoreHandle_t s_scan_lock;

const char *net_hostname(void)
{
    if (s_hostname[0] == '\0') {
        uint8_t m[6];
        esp_read_mac(m, ESP_MAC_WIFI_STA);
        snprintf(s_hostname, sizeof(s_hostname), "shieldled-%02x%02x%02x%02x%02x%02x",
                 m[0], m[1], m[2], m[3], m[4], m[5]);
    }
    return s_hostname;
}

const char *net_state_name(net_state_t state)
{
    switch (state) {
    case NET_STATE_PROVISIONING: return "provisioning";
    case NET_STATE_CONNECTING:   return "connecting";
    case NET_STATE_ONLINE:       return "online";
    default:                     return "down";
    }
}

net_state_t net_get_state(void) { return s_state; }
const char *net_ap_ssid(void) { return s_ap_ssid; }
const char *net_ssid(void) { return s_ssid; }

bool net_get_ip(esp_netif_ip_info_t *out)
{
    esp_netif_t *n = s_state == NET_STATE_PROVISIONING ? s_ap : s_sta;
    if (n == NULL || esp_netif_get_ip_info(n, out) != ESP_OK) {
        return false;
    }
    return out->ip.addr != 0;
}

int net_get_rssi(void)
{
    wifi_ap_record_t ap;
    if (s_state != NET_STATE_ONLINE || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return 0;
    }
    return ap.rssi;
}

static esp_err_t common_init(void)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init");
    esp_err_t err = esp_event_loop_create_default();
    ESP_RETURN_ON_FALSE(err == ESP_OK || err == ESP_ERR_INVALID_STATE, err, TAG, "event loop");
    return ESP_OK;
}

static esp_err_t wifi_init(void)
{
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "wifi init");
    /* Credentials come from our own store, not the driver's copy in NVS. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "wifi storage");
    return ESP_OK;
}

/* ---- access point ------------------------------------------------------ */

static esp_err_t configure_dhcp(void)
{
    esp_netif_ip_info_t ip;
    ESP_RETURN_ON_ERROR(esp_netif_get_ip_info(s_ap, &ip), TAG, "AP IP");
    /* The DHCP server keeps a pointer to this URI. */
    static char uri[32];
    snprintf(uri, sizeof(uri), "http://" IPSTR, IP2STR(&ip.ip));
    esp_netif_dhcps_stop(s_ap);
    uint8_t offer_dns = 1;
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER,
                                               &offer_dns, sizeof(offer_dns)), TAG, "DHCP DNS");
    esp_netif_dns_info_t dns = {0};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = ip.ip.addr;
    ESP_RETURN_ON_ERROR(esp_netif_set_dns_info(s_ap, ESP_NETIF_DNS_MAIN, &dns), TAG, "DNS");
    /* RFC 8910 option 114: where the captive portal is. */
    ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
                                               uri, strlen(uri)), TAG, "DHCP portal URI");
    return esp_netif_dhcps_start(s_ap);
}

static void on_ap_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    if (id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = data;
        ESP_LOGI(TAG, "client " MACSTR " joined", MAC2STR(e->mac));
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = data;
        ESP_LOGI(TAG, "client " MACSTR " left", MAC2STR(e->mac));
    }
}

esp_err_t net_start_ap(const char *pass)
{
    ESP_RETURN_ON_ERROR(common_init(), TAG, "init");
    s_ap = esp_netif_create_default_wifi_ap();
    s_sta = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_FALSE(s_ap != NULL && s_sta != NULL, ESP_FAIL, TAG, "netif");
    ESP_RETURN_ON_ERROR(wifi_init(), TAG, "wifi");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_ap_event, NULL),
                        TAG, "events");
    s_scan_lock = xSemaphoreCreateMutex();

    uint8_t m[6];
    esp_read_mac(m, ESP_MAC_WIFI_STA);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "ShieldLED-%02X%02X", m[4], m[5]);

    wifi_config_t ap = {
        .ap = {
            .channel = 1,
            .max_connection = 4,
            .pmf_cfg = { .capable = true },
        },
    };
    strlcpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = (uint8_t)strlen(s_ap_ssid);
    if (pass != NULL && pass[0] != '\0') {
        strlcpy((char *)ap.ap.password, pass, sizeof(ap.ap.password));
        /* WPA3 (SAE) for clients that have it, WPA2 for the rest. */
        ap.ap.authmode = WIFI_AUTH_WPA2_WPA3_PSK;
        ap.ap.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    } else {
        ap.ap.authmode = WIFI_AUTH_OPEN;
    }
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap), TAG, "AP config");
    sodium_memzero(&ap, sizeof(ap));
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    ESP_RETURN_ON_ERROR(configure_dhcp(), TAG, "DHCP");
    s_state = NET_STATE_PROVISIONING;
    return ESP_OK;
}

int net_scan(wifi_ap_record_t *out, int max)
{
    if (s_state != NET_STATE_PROVISIONING) {
        return 0;
    }
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    int n = 0;
    esp_err_t err = esp_wifi_scan_start(NULL, true);
    if (err == ESP_OK) {
        uint16_t count = (uint16_t)max;
        err = esp_wifi_scan_get_ap_records(&count, out);
        if (err == ESP_OK) {
            n = count;
        }
    }
    xSemaphoreGive(s_scan_lock);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "scan: %d networks", n);
    }
    return n;
}

/* ---- station ----------------------------------------------------------- */

static void retry_cb(TimerHandle_t t)
{
    (void)t;
    esp_wifi_connect();
}

/* esp_timer task: a trial ends TRIAL_MS after the start, or just after its
 * first address. NVS is written here, not on the event task. */
static void trial_end(void *arg)
{
    (void)arg;
    bool ok = atomic_load(&s_trial_ip);
    if (ok && s_trial_decided) {
        return; /* an address after the timeout chose to revert: never keep */
    }
    if (!ok) {
        s_trial_decided = true;
    }
    esp_err_t err = ok ? config_wifi_keep() : config_wifi_revert();
    if (err == ESP_ERR_INVALID_STATE) {
        return; /* the other outcome came first */
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ending the Wi-Fi trial failed: %s", esp_err_to_name(err));
        if (!ok) {
            /* NVS may be half reverted: the next boot runs the trial again. */
            http_schedule_reboot(1000);
        }
    } else if (ok) {
        ESP_LOGI(TAG, "\"%s\" works; the previous network is forgotten", s_ssid);
    } else {
        ESP_LOGW(TAG, "no address on \"%s\" in %d s; restarting on the previous network",
                 s_ssid, TRIAL_MS / 1000);
        http_schedule_reboot(1000);
    }
}

static void on_sta_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        s_retry_ms = RETRY_MIN_MS;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        bool was_online = s_state == NET_STATE_ONLINE;
        s_state = NET_STATE_CONNECTING;
        if (was_online && s_ip_cb != NULL) {
            s_ip_cb(NULL);
        }
        ESP_LOGW(TAG, "disconnected (reason %d), retrying in %lu ms", e->reason,
                 (unsigned long)s_retry_ms);
        xTimerChangePeriod(s_retry, pdMS_TO_TICKS(s_retry_ms), 0);
        xTimerStart(s_retry, 0);
        s_retry_ms = s_retry_ms * 2 > RETRY_MAX_MS ? RETRY_MAX_MS : s_retry_ms * 2;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        ESP_LOGI(TAG, "online: " IPSTR "/" IPSTR, IP2STR(&e->ip_info.ip), IP2STR(&e->ip_info.netmask));
        if (s_trial != NULL && !atomic_exchange(&s_trial_ip, true)) {
            /* trial_end keeps the credentials, on the esp_timer task. */
            esp_timer_stop(s_trial);
            esp_timer_start_once(s_trial, 1000);
        }
        s_state = NET_STATE_ONLINE;
        if (s_ip_cb != NULL) {
            s_ip_cb(&e->ip_info);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        s_state = NET_STATE_CONNECTING;
        if (s_ip_cb != NULL) {
            s_ip_cb(NULL);
        }
    }
}

esp_err_t net_start_sta(net_ip_cb_t cb)
{
    char pass[CFG_WIFI_PASS_MAX + 1];
    ESP_RETURN_ON_ERROR(config_get_wifi(s_ssid, pass), TAG, "no credentials");
    s_ip_cb = cb;
    ESP_RETURN_ON_ERROR(common_init(), TAG, "init");
    s_sta = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_FALSE(s_sta != NULL, ESP_FAIL, TAG, "netif");
    esp_netif_set_hostname(s_sta, net_hostname());
    ESP_RETURN_ON_ERROR(wifi_init(), TAG, "wifi");
    s_retry = xTimerCreate("wifi_retry", pdMS_TO_TICKS(RETRY_MIN_MS), pdFALSE, NULL, retry_cb);
    ESP_RETURN_ON_FALSE(s_retry != NULL, ESP_ERR_NO_MEM, TAG, "timer");
    if (config_wifi_on_trial()) {
        const esp_timer_create_args_t ta = { .callback = trial_end, .name = "wifi_trial" };
        ESP_RETURN_ON_ERROR(esp_timer_create(&ta, &s_trial), TAG, "trial timer");
    }
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_sta_event, NULL),
                        TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_sta_event, NULL),
                        TAG, "events");

    /* The driver's fields need no terminator when full: a 32-byte SSID or a
     * 64-hex-digit WPA key fills them exactly. */
    wifi_config_t sta = {0};
    memcpy(sta.sta.ssid, s_ssid, strnlen(s_ssid, sizeof(sta.sta.ssid)));
    memcpy(sta.sta.password, pass, strnlen(pass, sizeof(sta.sta.password)));
    sta.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta.sta.pmf_cfg.capable = true;
    sodium_memzero(pass, sizeof(pass));
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta);
    sodium_memzero(&sta, sizeof(sta));
    if (err != ESP_OK && s_trial != NULL && config_wifi_revert() == ESP_OK) {
        /* No file is open yet: the recorder and player start after this. */
        ESP_LOGW(TAG, "the Wi-Fi driver refused \"%s\" (%s); restarting on the previous network",
                 s_ssid, esp_err_to_name(err));
        esp_restart();
    }
    ESP_RETURN_ON_ERROR(err, TAG, "STA config");
    s_state = NET_STATE_CONNECTING;
    if (s_trial != NULL) {
        ESP_LOGW(TAG, "\"%s\" is on trial: without an address in %d s, the previous network comes back",
                 s_ssid, TRIAL_MS / 1000);
        ESP_RETURN_ON_ERROR(esp_timer_start_once(s_trial, (uint64_t)TRIAL_MS * 1000), TAG, "trial timer");
    }
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    /* Power save costs throughput and adds latency jitter to frames. */
    esp_wifi_set_ps(WIFI_PS_NONE);
    ESP_LOGI(TAG, "joining \"%s\" as %s", s_ssid, net_hostname());
    return ESP_OK;
}
