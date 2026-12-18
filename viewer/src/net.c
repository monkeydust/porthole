// Wi-Fi: joins the network the stock firmware was configured for, and brings
// up a fallback access point whenever the station link is down.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs.h"

#define AP_SSID "radar-photos"
#define AP_PASS "radarphotos360"
#define HOSTNAME "radar"
#define FAILS_BEFORE_AP 4

// The stock firmware keeps its settings as one blob in NVS (namespace
// radar_cfg, key settings). The Wi-Fi name and password sit at fixed offsets
// in it; this layout was read from the 0.4.51 flash backup.
#define STOCK_SSID_OFF 8
#define STOCK_SSID_LEN 33
#define STOCK_PASS_OFF 41
#define STOCK_PASS_LEN 65

static const char *TAG = "net";
static esp_netif_t *s_sta;
static char s_ssid[STOCK_SSID_LEN];
static char s_pass[STOCK_PASS_LEN];
static bool s_connected;
static bool s_ap_up;
static int s_fails;
static esp_timer_handle_t s_retry;

static bool load_stock_credentials(void)
{
    nvs_handle_t h;
    if (nvs_open("radar_cfg", NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = 0;
    bool ok = false;
    if (nvs_get_blob(h, "settings", NULL, &len) == ESP_OK && len >= STOCK_PASS_OFF + STOCK_PASS_LEN && len <= 8192) {
        uint8_t *blob = malloc(len);
        if (blob && nvs_get_blob(h, "settings", blob, &len) == ESP_OK) {
            memcpy(s_ssid, blob + STOCK_SSID_OFF, STOCK_SSID_LEN - 1);
            memcpy(s_pass, blob + STOCK_PASS_OFF, STOCK_PASS_LEN - 1);
            ok = s_ssid[0] != 0;
        }
        free(blob);
    }
    nvs_close(h);
    return ok;
}

static void set_ap(bool up)
{
    if (up == s_ap_up) return;
    s_ap_up = up;
    esp_wifi_set_mode(up ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    ESP_LOGI(TAG, "fallback access point %s", up ? "up" : "down");
}

static void retry_cb(void *arg)
{
    esp_wifi_connect();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_ssid[0]) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        if (!s_ssid[0]) return;
        if (++s_fails >= FAILS_BEFORE_AP) set_ap(true);
        // Slow retries once the access point is up, so scans don't disturb its clients.
        esp_timer_stop(s_retry);
        esp_timer_start_once(s_retry, (s_ap_up ? 30 : 3) * 1000000ULL);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        s_fails = 0;
        set_ap(false);
        ESP_LOGI(TAG, "joined %s", s_ssid);
    }
}

const char *net_ssid(void)
{
    return s_ssid;
}

bool net_sta_connected(void)
{
    return s_connected;
}

void net_ip_str(char *out, size_t cap)
{
    esp_netif_ip_info_t ip = {0};
    if (s_sta) esp_netif_get_ip_info(s_sta, &ip);
    snprintf(out, cap, IPSTR, IP2STR(&ip.ip));
}

void net_start(void)
{
    bool have = load_stock_credentials();
    if (!have) ESP_LOGW(TAG, "no stored Wi-Fi credentials; access point only");

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, HOSTNAME);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    // Keep our Wi-Fi configuration out of NVS so the stock firmware's data stays as it was.
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);

    const esp_timer_create_args_t targs = {.callback = retry_cb, .name = "wifi_retry"};
    esp_timer_create(&targs, &s_retry);

    wifi_config_t ap = {0};
    strlcpy((char *)ap.ap.ssid, AP_SSID, sizeof(ap.ap.ssid));
    strlcpy((char *)ap.ap.password, AP_PASS, sizeof(ap.ap.password));
    ap.ap.ssid_len = strlen(AP_SSID);
    ap.ap.channel = 1;
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;

    // Start with the access point up; it is dropped once the station link has an address.
    s_ap_up = true;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    if (have) {
        wifi_config_t sta = {0};
        strlcpy((char *)sta.sta.ssid, s_ssid, sizeof(sta.sta.ssid));
        strlcpy((char *)sta.sta.password, s_pass, sizeof(sta.sta.password));
        esp_wifi_set_config(WIFI_IF_STA, &sta);
    }
    ESP_ERROR_CHECK(esp_wifi_start());

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(HOSTNAME);
        mdns_instance_name_set("Radar 360 photo viewer");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
}
