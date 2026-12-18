// Controls for streaming photos from a folder on a PC.
//
// The device only holds the settings. A streamer program on the PC polls
// GET /api/stream, follows what it finds, pushes photos to POST /stream, and
// reports back (which folders exist, how many photos, any problem) through
// POST /api/stream-status. The device never connects to the PC.

#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"

typedef struct {
    uint8_t on;
    uint8_t zoom;       // 0 = whole photo fits the circle, 100 = fills the screen
    uint8_t blur;       // surround: 0 black, 1 blurred copy of the photo
    uint8_t by_name;    // order: 0 shuffle, 1 by file name
    uint8_t subfolders; // include photos in subfolders
    char folder[200];   // path below the parent folder set on the PC; "" is the parent itself
} stream_cfg_t;

static stream_cfg_t s_cfg = {.zoom = 100, .subfolders = 1};
static uint32_t s_boot;     // changes every start, so the PC notices a restart
static uint32_t s_rev = 1;  // bumps when a setting changes
static uint32_t s_next;     // bumps when "next photo now" is pressed

// Last report from the PC streamer, kept as the JSON text it sent.
static char s_agent[4096];
static int64_t s_agent_at; // esp_timer time of that report; 0 = never

void stream_init(void)
{
    s_boot = esp_random();
    nvs_handle_t h;
    if (nvs_open("photoview", NVS_READONLY, &h) != ESP_OK) return;
    stream_cfg_t c;
    size_t len = sizeof(c);
    if (nvs_get_blob(h, "stream", &c, &len) == ESP_OK && len == sizeof(c)) {
        c.folder[sizeof(c.folder) - 1] = 0;
        if (c.zoom > 100) c.zoom = 100;
        s_cfg = c;
    }
    nvs_close(h);
}

static void stream_save(void)
{
    nvs_handle_t h;
    if (nvs_open("photoview", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "stream", &s_cfg, sizeof(s_cfg));
    nvs_commit(h);
    nvs_close(h);
}

// Reads a small request body into a NUL-terminated buffer.
static bool read_body(httpd_req_t *req, char *buf, size_t cap)
{
    size_t len = req->content_len, got = 0;
    if (len >= cap) return false;
    while (got < len) {
        int n = httpd_req_recv(req, buf + got, len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return false;
        got += n;
    }
    buf[got] = 0;
    return true;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t r = httpd_resp_sendstr(req, text);
    free(text);
    return r;
}

static esp_err_t stream_get(httpd_req_t *req)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "on", s_cfg.on);
    cJSON_AddStringToObject(o, "folder", s_cfg.folder);
    cJSON_AddNumberToObject(o, "zoom", s_cfg.zoom);
    cJSON_AddStringToObject(o, "background", s_cfg.blur ? "blur" : "black");
    cJSON_AddStringToObject(o, "order", s_cfg.by_name ? "name" : "shuffle");
    cJSON_AddBoolToObject(o, "subfolders", s_cfg.subfolders);
    cJSON_AddNumberToObject(o, "interval", g_settings.interval_s);
    cJSON_AddNumberToObject(o, "boot", s_boot);
    cJSON_AddNumberToObject(o, "rev", s_rev);
    cJSON_AddNumberToObject(o, "next", s_next);
    cJSON_AddBoolToObject(o, "showing", strcmp(slideshow_current(), "stream") == 0);
    cJSON_AddStringToObject(o, "title", slideshow_title());
    cJSON_AddNumberToObject(o, "busy_s", slideshow_busy_s());
    cJSON_AddBoolToObject(o, "demo", slideshow_demo_on());
    if (s_agent_at) {
        cJSON *agent = cJSON_Parse(s_agent);
        if (agent) cJSON_AddItemToObject(o, "agent", agent);
        cJSON_AddNumberToObject(o, "agent_age_s", (double)((esp_timer_get_time() - s_agent_at) / 1000000));
    }
    return send_json(req, o);
}

// Changes settings from the device's web page. Only the fields present are applied.
static esp_err_t stream_post(httpd_req_t *req)
{
    char body[700];
    if (!read_body(req, body, sizeof(body))) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad request");
    cJSON *o = cJSON_Parse(body);
    if (!o) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad JSON");

    bool changed = false;
    const cJSON *v;
    if (cJSON_IsBool(v = cJSON_GetObjectItem(o, "on"))) {
        s_cfg.on = cJSON_IsTrue(v);
        changed = true;
        if (!s_cfg.on) slideshow_push(NULL, 0, 0, NULL); // hand the screen back straight away
    }
    if (cJSON_IsString(v = cJSON_GetObjectItem(o, "folder")) && strlen(v->valuestring) < sizeof(s_cfg.folder)) {
        strlcpy(s_cfg.folder, v->valuestring, sizeof(s_cfg.folder));
        changed = true;
    }
    if (cJSON_IsNumber(v = cJSON_GetObjectItem(o, "zoom"))) {
        int z = v->valueint;
        s_cfg.zoom = z < 0 ? 0 : (z > 100 ? 100 : z);
        changed = true;
    }
    if (cJSON_IsString(v = cJSON_GetObjectItem(o, "background"))) {
        s_cfg.blur = strcmp(v->valuestring, "blur") == 0;
        changed = true;
    }
    if (cJSON_IsString(v = cJSON_GetObjectItem(o, "order"))) {
        s_cfg.by_name = strcmp(v->valuestring, "name") == 0;
        changed = true;
    }
    if (cJSON_IsBool(v = cJSON_GetObjectItem(o, "subfolders"))) {
        s_cfg.subfolders = cJSON_IsTrue(v);
        changed = true;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItem(o, "next"))) s_next++;
    cJSON_Delete(o);

    if (changed) {
        s_rev++;
        stream_save();
    }
    return stream_get(req);
}

// Report from the PC streamer. Stored as sent, once it is known to be valid JSON.
static esp_err_t status_post(httpd_req_t *req)
{
    static char body[sizeof(s_agent)];
    if (!read_body(req, body, sizeof(body))) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "report too large");
    cJSON *o = cJSON_Parse(body);
    if (!cJSON_IsObject(o)) {
        cJSON_Delete(o);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad JSON");
    }
    cJSON_Delete(o);
    strlcpy(s_agent, body, sizeof(s_agent));
    s_agent_at = esp_timer_get_time();
    return httpd_resp_sendstr(req, "ok");
}

const char *stream_folder(void)
{
    return s_cfg.folder;
}

void stream_register(void *server)
{
    static const httpd_uri_t routes[] = {
        {.uri = "/api/stream", .method = HTTP_GET, .handler = stream_get},
        {.uri = "/api/stream", .method = HTTP_POST, .handler = stream_post},
        {.uri = "/api/stream-status", .method = HTTP_POST, .handler = status_post},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) httpd_register_uri_handler((httpd_handle_t)server, &routes[i]);
}
