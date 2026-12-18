// Flash backup tool for the GeekMagic Radar 360.
//
// Joins Wi-Fi using the credentials the stock firmware left in NVS (if any),
// always brings up its own access point as a fallback, and serves the raw
// flash contents over HTTP. It writes nothing to flash except what the Wi-Fi
// driver itself stores (PHY calibration), and never erases NVS.
//
//   GET  /                     device, partition and OTA-slot info
//   GET  /flash?off=..&len=..  raw flash bytes (default: whole chip)
//   GET  /sha?off=..&len=..    SHA-256 of that range, computed on the device
//   POST /boot-other           boot the other OTA slot (the stock image)
//   POST /reboot               plain restart

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_flash.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/sha256.h"
#include "nvs_flash.h"

#define AP_SSID "radar-backup"
#define AP_PASS "radarbackup360"
#define STA_MAX_RETRY 8
#define CHUNK 16384

// Optional compile-time fallback credentials (-DFALLBACK_SSID=... -DFALLBACK_PASS=...).
#ifndef FALLBACK_SSID
#define FALLBACK_SSID ""
#endif
#ifndef FALLBACK_PASS
#define FALLBACK_PASS ""
#endif

static const char *TAG = "dumper";
static esp_netif_t *s_sta_netif;
static bool s_nvs_ok;
static bool s_have_sta;
static bool s_sta_from_nvs;
static int s_sta_retries;
static char s_sta_ssid[33];

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_have_sta) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        // Stop retrying after a while so station scans don't disturb the fallback AP.
        if (s_have_sta && s_sta_retries++ < STA_MAX_RETRY) esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_sta_retries = 0;
    }
}

static void wifi_start(void)
{
    esp_err_t err = nvs_flash_init();
    s_nvs_ok = (err == ESP_OK);
    if (!s_nvs_ok) ESP_LOGW(TAG, "nvs init failed (%s); leaving NVS untouched", esp_err_to_name(err));

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta_netif = esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta_netif, "radar-backup");

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = s_nvs_ok;
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL);

    // Pick up whatever station config the stock firmware stored, then switch to
    // RAM storage so nothing we set below is written back over it.
    wifi_config_t sta = {0};
    if (s_nvs_ok && esp_wifi_get_config(WIFI_IF_STA, &sta) == ESP_OK && sta.sta.ssid[0]) {
        s_sta_from_nvs = true;
    } else if (FALLBACK_SSID[0]) {
        memset(&sta, 0, sizeof(sta));
        strlcpy((char *)sta.sta.ssid, FALLBACK_SSID, sizeof(sta.sta.ssid));
        strlcpy((char *)sta.sta.password, FALLBACK_PASS, sizeof(sta.sta.password));
    }
    s_have_sta = sta.sta.ssid[0] != 0;
    strlcpy(s_sta_ssid, (const char *)sta.sta.ssid, sizeof(s_sta_ssid));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);

    wifi_config_t ap = {0};
    strlcpy((char *)ap.ap.ssid, AP_SSID, sizeof(ap.ap.ssid));
    strlcpy((char *)ap.ap.password, AP_PASS, sizeof(ap.ap.password));
    ap.ap.ssid_len = strlen(AP_SSID);
    ap.ap.channel = 1;
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    if (s_have_sta) esp_wifi_set_config(WIFI_IF_STA, &sta);
    ESP_ERROR_CHECK(esp_wifi_start());
}

static size_t appendf(char *buf, size_t cap, size_t pos, const char *fmt, ...)
{
    if (pos >= cap) return pos;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + pos, cap - pos, fmt, ap);
    va_end(ap);
    if (n < 0) return pos;
    pos += (size_t)n;
    return pos < cap ? pos : cap - 1;
}

static const char *ota_state_name(esp_ota_img_states_t s)
{
    switch (s) {
    case ESP_OTA_IMG_NEW: return "NEW";
    case ESP_OTA_IMG_PENDING_VERIFY: return "PENDING_VERIFY";
    case ESP_OTA_IMG_VALID: return "VALID";
    case ESP_OTA_IMG_INVALID: return "INVALID";
    case ESP_OTA_IMG_ABORTED: return "ABORTED";
    case ESP_OTA_IMG_UNDEFINED: return "UNDEFINED";
    default: return "?";
    }
}

static esp_err_t info_get(httpd_req_t *req)
{
    const size_t cap = 6144;
    char *b = malloc(cap);
    if (!b) return httpd_resp_send_500(req);
    size_t p = 0;

    const esp_app_desc_t *d = esp_app_get_description();
    uint32_t chip_size = 0;
    esp_flash_get_size(NULL, &chip_size);
    p = appendf(b, cap, p, "radar360 flash backup tool\nproject=%s version=%s idf=%s\n", d->project_name, d->version, d->idf_ver);
    p = appendf(b, cap, p, "flash_size=0x%x\nnvs_ok=%d\n", (unsigned)chip_size, s_nvs_ok);

    esp_netif_ip_info_t ip = {0};
    esp_netif_get_ip_info(s_sta_netif, &ip);
    p = appendf(b, cap, p, "sta_ssid=%s sta_from_nvs=%d sta_ip=" IPSTR "\n", s_sta_ssid, s_sta_from_nvs, IP2STR(&ip.ip));

    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    p = appendf(b, cap, p, "running=%s boot=%s\n", run ? run->label : "?", boot ? boot->label : "?");

    p = appendf(b, cap, p, "\npartitions:\n");
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
    for (esp_partition_iterator_t i = it; i; i = esp_partition_next(i)) {
        const esp_partition_t *pt = esp_partition_get(i);
        p = appendf(b, cap, p, "  %-12s type=0x%02x sub=0x%02x off=0x%06x size=0x%06x", pt->label, pt->type, pt->subtype,
                    (unsigned)pt->address, (unsigned)pt->size);
        if (pt->type == ESP_PARTITION_TYPE_APP) {
            esp_ota_img_states_t st;
            esp_app_desc_t ad;
            if (esp_ota_get_state_partition(pt, &st) == ESP_OK) p = appendf(b, cap, p, " state=%s", ota_state_name(st));
            if (esp_ota_get_partition_description(pt, &ad) == ESP_OK)
                p = appendf(b, cap, p, " app=%s %s", ad.project_name, ad.version);
        }
        p = appendf(b, cap, p, "\n");
    }

    httpd_resp_set_type(req, "text/plain");
    esp_err_t r = httpd_resp_send(req, b, p);
    free(b);
    return r;
}

// Parses off/len from the query string, clamped to the chip size.
static bool parse_range(httpd_req_t *req, uint32_t *off, uint32_t *len)
{
    uint32_t chip_size = 0;
    if (esp_flash_get_size(NULL, &chip_size) != ESP_OK) return false;
    *off = 0;
    *len = chip_size;
    char q[96], v[24];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
        if (httpd_query_key_value(q, "off", v, sizeof(v)) == ESP_OK) *off = strtoul(v, NULL, 0);
        if (httpd_query_key_value(q, "len", v, sizeof(v)) == ESP_OK) *len = strtoul(v, NULL, 0);
        else *len = chip_size > *off ? chip_size - *off : 0;
    }
    if (*off >= chip_size) return false;
    if (*len > chip_size - *off) *len = chip_size - *off;
    return *len > 0;
}

static esp_err_t flash_get(httpd_req_t *req)
{
    uint32_t off, len;
    if (!parse_range(req, &off, &len)) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad range");
    uint8_t *buf = malloc(CHUNK);
    if (!buf) return httpd_resp_send_500(req);

    httpd_resp_set_type(req, "application/octet-stream");
    esp_err_t r = ESP_OK;
    while (len && r == ESP_OK) {
        uint32_t n = len < CHUNK ? len : CHUNK;
        r = esp_flash_read(NULL, buf, off, n);
        if (r == ESP_OK) r = httpd_resp_send_chunk(req, (const char *)buf, n);
        off += n;
        len -= n;
    }
    free(buf);
    // On a read error, drop the connection so the client sees a truncated body
    // instead of a body that looks complete.
    if (r != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t sha_get(httpd_req_t *req)
{
    uint32_t off, len;
    if (!parse_range(req, &off, &len)) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad range");
    uint8_t *buf = malloc(CHUNK);
    if (!buf) return httpd_resp_send_500(req);

    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    esp_err_t r = ESP_OK;
    uint32_t o = off, l = len;
    while (l && r == ESP_OK) {
        uint32_t n = l < CHUNK ? l : CHUNK;
        r = esp_flash_read(NULL, buf, o, n);
        if (r == ESP_OK) mbedtls_sha256_update(&ctx, buf, n);
        o += n;
        l -= n;
    }
    uint8_t dig[32];
    mbedtls_sha256_finish(&ctx, dig);
    mbedtls_sha256_free(&ctx);
    free(buf);
    if (r != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "flash read failed");

    char out[160];
    int p = snprintf(out, sizeof(out), "off=0x%x len=0x%x sha256=", (unsigned)off, (unsigned)len);
    for (int i = 0; i < 32; i++) p += snprintf(out + p, sizeof(out) - p, "%02x", dig[i]);
    out[p++] = '\n';
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, out, p);
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    httpd_resp_sendstr(req, "restarting\n");
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static esp_err_t boot_other_post(httpd_req_t *req)
{
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    if (!other) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no other slot");
    // esp_ota_set_boot_partition verifies the image in that slot before switching.
    esp_err_t err = esp_ota_set_boot_partition(other);
    if (err != ESP_OK) {
        char msg[96];
        snprintf(msg, sizeof(msg), "cannot boot %s: %s", other->label, esp_err_to_name(err));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, msg);
    }
    char msg[64];
    snprintf(msg, sizeof(msg), "booting %s\n", other->label);
    httpd_resp_sendstr(req, msg);
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

void app_main(void)
{
    wifi_start();

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.send_wait_timeout = 30;
    httpd_handle_t srv = NULL;
    ESP_ERROR_CHECK(httpd_start(&srv, &cfg));

    static const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = info_get},
        {.uri = "/flash", .method = HTTP_GET, .handler = flash_get},
        {.uri = "/sha", .method = HTTP_GET, .handler = sha_get},
        {.uri = "/reboot", .method = HTTP_POST, .handler = reboot_post},
        {.uri = "/boot-other", .method = HTTP_POST, .handler = boot_other_post},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) httpd_register_uri_handler(srv, &routes[i]);
    ESP_LOGI(TAG, "ready");
}
