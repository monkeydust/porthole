// Radar 360 photo viewer: settings, photo storage, framing and the slideshow loop.

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "app.h"
#include "cJSON.h"
#include "esp_random.h"
#include "driver/gpio.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "jpeg_decoder.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "viewer";

settings_t g_settings = {.interval_s = 15, .rotation = 1, .brightness = 80};

// ---- in-memory log, readable at GET /log (the device has no serial port) ----

#define LOG_CAP 8192
static char s_log[LOG_CAP];
static size_t s_log_len;
static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_prev_vprintf;

static int log_vprintf(const char *fmt, va_list ap)
{
    char line[192];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(line, sizeof(line), fmt, copy);
    va_end(copy);
    if (n > 0) {
        size_t len = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1;
        portENTER_CRITICAL(&s_log_mux);
        if (s_log_len + len > LOG_CAP) {
            // Drop the oldest half to make room.
            memmove(s_log, s_log + LOG_CAP / 2, s_log_len - LOG_CAP / 2);
            s_log_len -= LOG_CAP / 2;
        }
        memcpy(s_log + s_log_len, line, len);
        s_log_len += len;
        portEXIT_CRITICAL(&s_log_mux);
    }
    return s_prev_vprintf ? s_prev_vprintf(fmt, ap) : n;
}

size_t log_copy(char *out, size_t cap)
{
    portENTER_CRITICAL(&s_log_mux);
    size_t n = s_log_len < cap ? s_log_len : cap;
    memcpy(out, s_log + (s_log_len - n), n);
    portEXIT_CRITICAL(&s_log_mux);
    return n;
}

// ---- settings (own NVS namespace; the stock firmware's data is not touched) ----

static void settings_load(void)
{
    nvs_handle_t h;
    if (nvs_open("photoview", NVS_READONLY, &h) != ESP_OK) return;
    nvs_get_u32(h, "interval", &g_settings.interval_s);
    nvs_get_u8(h, "rot", &g_settings.rotation);
    nvs_get_u8(h, "bri", &g_settings.brightness);
    size_t url_len = sizeof(g_settings.url);
    if (nvs_get_str(h, "url", g_settings.url, &url_len) != ESP_OK) g_settings.url[0] = 0;
    nvs_close(h);
    if (g_settings.interval_s < 2) g_settings.interval_s = 2;
    if (g_settings.brightness < 5) g_settings.brightness = 5;
    g_settings.rotation &= 3;
}

void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open("photoview", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, "interval", g_settings.interval_s);
    nvs_set_u8(h, "rot", g_settings.rotation);
    nvs_set_u8(h, "bri", g_settings.brightness);
    nvs_set_str(h, "url", g_settings.url);
    nvs_commit(h);
    nvs_close(h);
}

// ---- storage: the 5.9 MB LittleFS partition the stock firmware uses as a cache ----

static bool s_mounted;

static esp_err_t storage_mount(void)
{
    esp_vfs_littlefs_conf_t conf = {
        .base_path = "/fs",
        .partition_label = "storage",
        .format_if_mount_failed = false, // never wipe it without being asked
    };
    esp_err_t err = esp_vfs_littlefs_register(&conf);
    s_mounted = (err == ESP_OK);
    if (s_mounted) mkdir(PHOTO_DIR, 0775);
    else ESP_LOGW(TAG, "storage not mounted: %s", esp_err_to_name(err));
    return err;
}

bool storage_mounted(void)
{
    return s_mounted;
}

esp_err_t storage_format(void)
{
    esp_err_t err = esp_littlefs_format("storage");
    if (err != ESP_OK) return err;
    if (!s_mounted) return storage_mount();
    mkdir(PHOTO_DIR, 0775);
    return ESP_OK;
}

// ---- framing: how each stored photo is placed on the round screen ----
//
// A photo is stored larger than the screen. Its frame says which part shows:
// zoom 1 scales the photo so its shorter side spans the screen, and cx/cy is
// the point of the photo (0..1) that sits at the centre of the screen. The
// frame lives in a small text file next to the photo.

frame_t frame_clamp(frame_t f)
{
    if (!(f.zoom >= FRAME_ZOOM_MIN)) f.zoom = FRAME_ZOOM_MIN;
    if (f.zoom > FRAME_ZOOM_MAX) f.zoom = FRAME_ZOOM_MAX;
    if (!(f.cx >= 0)) f.cx = 0;
    if (f.cx > 1) f.cx = 1;
    if (!(f.cy >= 0)) f.cy = 0;
    if (f.cy > 1) f.cy = 1;
    return f;
}

frame_t frame_load(const char *name)
{
    frame_t f = FRAME_DEFAULT;
    char path[112];
    snprintf(path, sizeof(path), PHOTO_DIR "/%.60s.fr", name);
    FILE *fp = fopen(path, "r");
    if (fp) {
        frame_t r;
        if (fscanf(fp, "%f %f %f", &r.zoom, &r.cx, &r.cy) == 3) f = frame_clamp(r);
        fclose(fp);
    }
    return f;
}

void frame_save(const char *name, frame_t f)
{
    char path[112];
    snprintf(path, sizeof(path), PHOTO_DIR "/%.60s.fr", name);
    FILE *fp = fopen(path, "w");
    if (!fp) return;
    fprintf(fp, "%.5f %.5f %.5f\n", f.zoom, f.cx, f.cy);
    fclose(fp);
}

// ---- the decoded photo and its rendering into the frame buffer ----

#define IMG_MAX 1024 // largest decoded width or height
static uint16_t *s_img; // decoded photo, RGB565 in wire byte order
static int s_img_w, s_img_h;
static frame_t s_frame = FRAME_DEFAULT;

typedef struct {
    uint32_t r, g, b;
} rgb_t;

// Adds one source pixel to an accumulator; outside the photo counts as black.
static inline void tap(rgb_t *acc, int x, int y, uint32_t weight)
{
    if ((unsigned)x >= (unsigned)s_img_w || (unsigned)y >= (unsigned)s_img_h) return;
    uint16_t p = s_img[y * s_img_w + x];
    uint16_t v = (uint16_t)((p >> 8) | (p << 8));
    acc->r += (v >> 11) * weight;
    acc->g += ((v >> 5) & 63) * weight;
    acc->b += (v & 31) * weight;
}

static inline uint16_t pack(const rgb_t *acc, int shift)
{
    uint16_t v = (uint16_t)(((acc->r >> shift) << 11) | ((acc->g >> shift) << 5) | (acc->b >> shift));
    return (uint16_t)((v >> 8) | (v << 8));
}

static bool s_hold_flush; // draw into the frame buffer without sending it to the screen

// Draws the decoded photo into the frame buffer according to s_frame.
static void render(void)
{
    uint16_t *fb = display_fb();
    memset(fb, 0, FB_BYTES);
    if (!s_img || s_img_w <= 0 || s_img_h <= 0) return;

    // Source pixels per screen pixel, in 16.16 fixed point.
    float shorter = s_img_w < s_img_h ? s_img_w : s_img_h;
    float spp = shorter / LCD_W / s_frame.zoom;
    int32_t step = (int32_t)(spp * 65536.0f);
    int32_t x0 = (int32_t)((s_frame.cx * s_img_w - (LCD_W / 2) * spp) * 65536.0f);
    int32_t y0 = (int32_t)((s_frame.cy * s_img_h - (LCD_H / 2) * spp) * 65536.0f);
    bool shrinking = spp > 1.3f;
    int32_t q = step / 4;

    for (int y = 0; y < LCD_H; y++) {
        // Only the pixels inside the round screen are worth computing.
        float dy = y - (LCD_H - 1) / 2.0f;
        float half = 181.0f * 181.0f - dy * dy;
        int reach = half > 0 ? (int)sqrtf(half) : 0;
        int xa = LCD_W / 2 - reach, xb = LCD_W / 2 + reach;
        if (xa < 0) xa = 0;
        if (xb > LCD_W) xb = LCD_W;

        int32_t sy = y0 + y * step + step / 2; // centre of this screen pixel, in source space
        uint16_t *row = fb + y * LCD_W;
        for (int x = xa; x < xb; x++) {
            int32_t sx = x0 + x * step + step / 2;
            rgb_t acc = {0, 0, 0};
            if (shrinking) {
                // Average four samples spread over the screen pixel's footprint.
                tap(&acc, (sx - q) >> 16, (sy - q) >> 16, 1);
                tap(&acc, (sx + q) >> 16, (sy - q) >> 16, 1);
                tap(&acc, (sx - q) >> 16, (sy + q) >> 16, 1);
                tap(&acc, (sx + q) >> 16, (sy + q) >> 16, 1);
                row[x] = pack(&acc, 2);
            } else {
                // Bilinear blend of the four nearest source pixels.
                int32_t fx = sx - 32768, fy = sy - 32768;
                int ix = fx >> 16, iy = fy >> 16;
                uint32_t wx = ((uint32_t)fx >> 12) & 15, wy = ((uint32_t)fy >> 12) & 15;
                tap(&acc, ix, iy, (16 - wx) * (16 - wy));
                tap(&acc, ix + 1, iy, wx * (16 - wy));
                tap(&acc, ix, iy + 1, (16 - wx) * wy);
                tap(&acc, ix + 1, iy + 1, wx * wy);
                row[x] = pack(&acc, 8);
            }
        }
    }
    if (!s_hold_flush) display_flush();
}

// Decodes a JPEG into s_img, scaling large ones down by a power of two.
static esp_err_t decode_jpeg(uint8_t *jpg, size_t len)
{
    // (s_hold_flush, above render(), lets demo mode draw a picture without showing it yet.)
    esp_jpeg_image_cfg_t cfg = {
        .indata = jpg,
        .indata_size = len,
        .outbuf = (uint8_t *)s_img,
        .outbuf_size = IMG_MAX * IMG_MAX * 2,
        .out_format = JPEG_IMAGE_FORMAT_RGB565,
        .out_scale = JPEG_IMAGE_SCALE_0,
        .flags = {.swap_color_bytes = 1}, // wire byte order for the panel
    };
    esp_jpeg_image_output_t img = {0};
    esp_err_t err = esp_jpeg_get_image_info(&cfg, &img);
    if (err != ESP_OK) return err;
    int scale = 0;
    while (scale < 3 && ((img.width >> scale) > IMG_MAX || (img.height >> scale) > IMG_MAX)) scale++;
    if ((img.width >> scale) > IMG_MAX || (img.height >> scale) > IMG_MAX) return ESP_ERR_INVALID_SIZE;

    cfg.out_scale = (esp_jpeg_image_scale_t)scale;
    cfg.priv.read = 0;
    s_img_w = s_img_h = 0;
    err = esp_jpeg_decode(&cfg, &img);
    if (err != ESP_OK) return err;
    if (!img.width || !img.height || img.width > IMG_MAX || img.height > IMG_MAX) return ESP_ERR_INVALID_SIZE;
    s_img_w = img.width;
    s_img_h = img.height;
    return ESP_OK;
}

static esp_err_t load_file(const char *name)
{
    char path[96];
    snprintf(path, sizeof(path), PHOTO_DIR "/%.60s", name);
    FILE *f = fopen(path, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > PHOTO_MAX_BYTES) {
        fclose(f);
        return ESP_ERR_INVALID_SIZE;
    }
    uint8_t *jpg = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!jpg) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    size_t got = fread(jpg, 1, size, f);
    fclose(f);
    esp_err_t err = (got == (size_t)size) ? decode_jpeg(jpg, got) : ESP_FAIL;
    free(jpg);
    return err;
}

// ---- online source ----
//
// The source URL is either one picture, fetched again every interval, or a
// hosted folder (a URL ending in "/"). A folder holds index.json, a list of
// file names, and the pictures beside it; they are shown in shuffled order.

static char s_title[128];       // name of the streamed or online picture on screen
static char s_remote_for[200];  // the folder URL the list below belongs to
static cJSON *s_remote_list;
static uint16_t *s_remote_order;
static int s_remote_n, s_remote_pos;

static esp_err_t http_get(const char *url, uint8_t *buf, size_t cap, size_t *got)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) return ESP_FAIL;
    esp_err_t err = esp_http_client_open(h, 0);
    *got = 0;
    if (err == ESP_OK) {
        esp_http_client_fetch_headers(h);
        if (esp_http_client_get_status_code(h) != 200) {
            err = ESP_ERR_INVALID_RESPONSE;
        } else {
            int n = 0;
            while (*got < cap && (n = esp_http_client_read(h, (char *)buf + *got, cap - *got)) > 0) *got += n;
            if (n < 0 || *got < 4) err = ESP_FAIL;
            else if (*got >= cap) err = ESP_ERR_INVALID_SIZE;
        }
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    return err;
}

// Reads the folder's list of pictures and shuffles the order they will be shown in.
static esp_err_t remote_index(const char *base, uint8_t *scratch, size_t cap)
{
    char url[sizeof(g_settings.url) + 16];
    snprintf(url, sizeof(url), "%sindex.json", base);
    size_t got = 0;
    esp_err_t err = http_get(url, scratch, cap - 1, &got);
    if (err != ESP_OK) return err;
    scratch[got] = 0;
    cJSON *list = cJSON_Parse((const char *)scratch);
    int n = cJSON_IsArray(list) ? cJSON_GetArraySize(list) : 0;
    if (n <= 0 || n > 2000) {
        cJSON_Delete(list);
        return ESP_ERR_INVALID_RESPONSE;
    }
    uint16_t *order = malloc(n * sizeof(uint16_t));
    if (!order) {
        cJSON_Delete(list);
        return ESP_ERR_NO_MEM;
    }
    for (int i = 0; i < n; i++) order[i] = (uint16_t)i;
    for (int i = n - 1; i > 0; i--) {
        int j = esp_random() % (i + 1);
        uint16_t t = order[i];
        order[i] = order[j];
        order[j] = t;
    }
    cJSON_Delete(s_remote_list);
    free(s_remote_order);
    s_remote_list = list;
    s_remote_order = order;
    s_remote_n = n;
    s_remote_pos = 0;
    strlcpy(s_remote_for, base, sizeof(s_remote_for));
    return ESP_OK;
}

// The folder's name, taken from the end of its URL, for the name card.
const char *remote_folder(void)
{
    static char name[48];
    const char *u = g_settings.url;
    size_t end = strlen(u);
    if (!end || u[end - 1] != '/') return "";
    end--;
    size_t start = end;
    while (start > 0 && u[start - 1] != '/') start--;
    size_t n = 0;
    for (size_t i = start; i < end && n + 1 < sizeof(name); i++) name[n++] = (u[i] == '-' || u[i] == '_') ? ' ' : u[i];
    name[n] = 0;
    return name;
}

// Fetches the next picture from the online source.
static esp_err_t load_remote(void)
{
    uint8_t *jpg = heap_caps_malloc(PHOTO_MAX_BYTES, MALLOC_CAP_SPIRAM);
    if (!jpg) return ESP_ERR_NO_MEM;
    static char url[700]; // only the slideshow task comes here
    char title[sizeof(s_title)] = "";
    const char *base = g_settings.url;
    size_t base_len = strlen(base);
    esp_err_t err = ESP_OK;
    if (base_len && base[base_len - 1] == '/') {
        if (strcmp(s_remote_for, base) != 0 || s_remote_pos >= s_remote_n) err = remote_index(base, jpg, PHOTO_MAX_BYTES);
        if (err == ESP_OK) {
            cJSON *item = cJSON_GetArrayItem(s_remote_list, s_remote_order[s_remote_pos++]);
            const char *name = cJSON_IsString(item) ? item->valuestring : "";
            // The file name goes into the URL percent-encoded, and onto the name card without its extension.
            size_t n = strlcpy(url, base, sizeof(url));
            for (const unsigned char *p = (const unsigned char *)name; *p && n + 4 < sizeof(url); p++) {
                if (isalnum(*p) || *p == '-' || *p == '.' || *p == '_') url[n++] = (char)*p;
                else n += snprintf(url + n, 4, "%%%02X", *p);
            }
            url[n] = 0;
            strlcpy(title, name, sizeof(title));
            char *dot = strrchr(title, '.');
            if (dot) *dot = 0;
            if (!name[0] || strchr(name, '/')) err = ESP_ERR_INVALID_RESPONSE;
        } else {
            s_remote_for[0] = 0; // read the list again next time
        }
    } else {
        strlcpy(url, base, sizeof(url));
    }
    size_t got = 0;
    if (err == ESP_OK) err = http_get(url, jpg, PHOTO_MAX_BYTES, &got);
    if (err == ESP_OK) err = decode_jpeg(jpg, got);
    if (err == ESP_OK) strlcpy(s_title, title, sizeof(s_title));
    free(jpg);
    return err;
}
// ---- slideshow ----

static TaskHandle_t s_show_task;
static volatile bool s_demo; // demo mode: name, then picture, then the next one
static portMUX_TYPE s_req_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_refresh_only;
static char s_current[64];

// Requests from the web interface, picked up by the slideshow task.
static bool s_req_frame;     // new frame for the photo on screen
static frame_t s_req_frame_value;
static char s_req_show[64];  // photo to bring on screen now
static bool s_req_show_has_frame;

const char *slideshow_current(void)
{
    return s_current;
}

void slideshow_next(void)
{
    if (s_show_task) xTaskNotifyGive(s_show_task);
}

// Re-sends the current frame, for example after the rotation setting changes.
void slideshow_refresh(void)
{
    s_refresh_only = true;
    if (s_show_task) xTaskNotifyGive(s_show_task);
}

// Applies a frame to a photo straight away. If the photo is not the one on
// screen it is brought up, so the screen always shows what is being framed.
void slideshow_set_frame(const char *name, frame_t f)
{
    portENTER_CRITICAL(&s_req_mux);
    s_req_frame_value = f;
    if (strcmp(name, s_current) == 0) {
        s_req_frame = true;
    } else {
        strlcpy(s_req_show, name, sizeof(s_req_show));
        s_req_show_has_frame = true;
    }
    portEXIT_CRITICAL(&s_req_mux);
    if (s_show_task) xTaskNotifyGive(s_show_task);
}

// Brings a photo on screen now, with its saved frame.
void slideshow_show(const char *name)
{
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(s_req_show, name, sizeof(s_req_show));
    s_req_show_has_frame = false;
    portEXIT_CRITICAL(&s_req_mux);
    if (s_show_task) xTaskNotifyGive(s_show_task);
}

// A photo streamed from another computer. It is shown straight away and never
// stored; the slideshow resumes when no new one arrives within the hold time.
static uint8_t *s_push;
static size_t s_push_len;
static uint32_t s_push_hold_s;
static char s_push_title[128];

// Takes ownership of `jpg` (heap memory). A NULL photo ends the stream now.
void slideshow_push(uint8_t *jpg, size_t len, uint32_t hold_s, const char *title)
{
    if (s_demo && jpg) { // demo mode runs from the device's own sources
        free(jpg);
        return;
    }
    uint8_t *old;
    portENTER_CRITICAL(&s_req_mux);
    old = s_push;
    s_push = jpg;
    s_push_len = len;
    s_push_hold_s = hold_s;
    strlcpy(s_push_title, title ? title : "", sizeof(s_push_title));
    portEXIT_CRITICAL(&s_req_mux);
    free(old); // an earlier photo that was never shown
    if (s_show_task) xTaskNotifyGive(s_show_task);
}

// ---- name card ----

#define INFO_MS 4000        // how long the name stays up
#define DEMO_CARD_MS 2000   // demo mode: the name, on its own
#define DEMO_PHOTO_MS 3000  // demo mode: then the picture
#define INFO_STAY_MS 6000   // the picture then stays at least this long
#define INFO_PAUSE_MS 1800  // a scrolling name rests this long at each end
#define INFO_SCROLL_PX_S 28 // and moves this many rows a second
#define BUTTON_GPIO 38      // active low

static volatile bool s_req_info;
static int64_t s_protect_until; // esp_timer time; the picture is not replaced before this

static volatile bool s_info_up; // the name is on screen now

void slideshow_info(void)
{
    if (s_info_up) return; // presses while the name is up are ignored
    s_req_info = true;
    if (s_show_task) xTaskNotifyGive(s_show_task);
}

static int64_t protect_until(void)
{
    portENTER_CRITICAL(&s_req_mux);
    int64_t t = s_protect_until;
    portEXIT_CRITICAL(&s_req_mux);
    return t;
}

uint32_t slideshow_busy_s(void)
{
    int64_t left = protect_until() - esp_timer_get_time();
    return left > 0 ? (uint32_t)((left + 999999) / 1000000) : 0;
}

// What the name card and the web page call the picture on screen.
const char *slideshow_title(void)
{
    static char local[64];
    if (strcmp(s_current, "stream") == 0) return s_title[0] ? s_title : "Streamed photo";
    if (strcmp(s_current, "remote") == 0) return s_title[0] ? s_title : "Online photo";
    if (!s_current[0]) return "Test pattern";
    strlcpy(local, s_current, sizeof(local));
    char *dot = strrchr(local, '.');
    if (dot) *dot = 0;
    return local;
}

// Puts the name over the picture for a few seconds, then restores the picture.
static void show_info(uint32_t card_ms, uint32_t stay_ms)
{
    static uint16_t *backup;
    if (!backup) backup = heap_caps_malloc(FB_BYTES, MALLOC_CAP_SPIRAM);
    if (!backup) return;
    bool streamed = strcmp(s_current, "stream") == 0;
    const char *sub = streamed ? stream_folder() : strcmp(s_current, "remote") == 0 ? remote_folder() : s_current[0] ? "On the device" : "";
    // A name too long for the screen scrolls: a pause, the scroll, another pause.
    int range = overlay_prepare(slideshow_title(), sub);
    int64_t scroll_us = range * 1000000LL / INFO_SCROLL_PX_S;
    int64_t total_us = range ? 2 * INFO_PAUSE_MS * 1000LL + scroll_us : card_ms * 1000LL;
    portENTER_CRITICAL(&s_req_mux);
    s_protect_until = esp_timer_get_time() + total_us + stay_ms * 1000LL;
    portEXIT_CRITICAL(&s_req_mux);
    s_info_up = true;
    s_req_info = false;
    memcpy(backup, display_fb(), FB_BYTES);
    int64_t start = esp_timer_get_time();
    int drawn = -1;
    for (;;) {
        int64_t t = esp_timer_get_time() - start;
        if (t >= total_us) break;
        int64_t into = t - INFO_PAUSE_MS * 1000LL;
        int scroll = !range || into <= 0 ? 0 : into >= scroll_us ? range : (int)(into * INFO_SCROLL_PX_S / 1000000);
        if (scroll != drawn) {
            memcpy(display_fb(), backup, FB_BYTES);
            overlay_paint(scroll);
            display_flush();
            drawn = scroll;
        }
        vTaskDelay(pdMS_TO_TICKS(range ? 10 : 50));
    }
    memcpy(display_fb(), backup, FB_BYTES);
    display_flush();
    s_info_up = false;
}

static void button_task(void *arg)
{
    gpio_config_t io = {.pin_bit_mask = 1ULL << BUTTON_GPIO, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&io);
    int stable = 1, changed = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(15));
        int level = gpio_get_level(BUTTON_GPIO);
        if (level == stable) {
            changed = 0;
        } else if (++changed >= 3) { // held for 45 ms: a real press or release
            stable = level;
            changed = 0;
            if (level == 0) slideshow_info();
        }
    }
}

// Demo mode walks through the pictures: each one's name, then the picture for a few seconds.
void slideshow_demo(bool on)
{
    s_demo = on;
    if (s_show_task) xTaskNotifyGive(s_show_task);
}

bool slideshow_demo_on(void)
{
    return s_demo;
}

static bool is_jpg(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && n < sizeof(s_current) && strcasecmp(name + n - 4, ".jpg") == 0;
}

// Picks the file that sorts after `last`, wrapping to the first one.
static bool pick_next(const char *last, char *out, size_t cap)
{
    DIR *d = opendir(PHOTO_DIR);
    if (!d) return false;
    char first[64] = "", next[64] = "";
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!is_jpg(e->d_name)) continue;
        if (!first[0] || strcmp(e->d_name, first) < 0) strlcpy(first, e->d_name, sizeof(first));
        if (strcmp(e->d_name, last) > 0 && (!next[0] || strcmp(e->d_name, next) < 0)) strlcpy(next, e->d_name, sizeof(next));
    }
    closedir(d);
    const char *pick = next[0] ? next : first;
    if (!pick[0]) return false;
    strlcpy(out, pick, cap);
    return true;
}

static void show_task(void *arg)
{
    s_img = heap_caps_malloc(IMG_MAX * IMG_MAX * 2, MALLOC_CAP_SPIRAM);
    char last[64] = "";
    bool remote_on_screen = false;
    for (;;) {
        int64_t loop_start = esp_timer_get_time();
        char name[64] = "";
        bool shown = false;

        // A photo the web interface asked for takes priority over the normal order.
        char want[64];
        bool want_frame;
        frame_t want_frame_value;
        portENTER_CRITICAL(&s_req_mux);
        strlcpy(want, s_req_show, sizeof(want));
        want_frame = s_req_show_has_frame;
        want_frame_value = s_req_frame_value;
        s_req_show[0] = 0;
        s_req_frame = false;
        uint8_t *push = s_push;
        size_t push_len = s_push_len;
        uint32_t wait_ms = g_settings.interval_s * 1000;
        uint32_t push_hold_s = s_push_hold_s;
        char push_title[sizeof(s_push_title)];
        strlcpy(push_title, s_push_title, sizeof(push_title));
        s_push = NULL;
        portEXIT_CRITICAL(&s_req_mux);
        bool demo = s_demo;
        if (demo && push) {
            free(push);
            push = NULL;
        }
        s_hold_flush = demo; // in demo mode the name goes up before the picture does

        // A streamed photo goes straight to the screen.
        if (push) {
            esp_err_t err = s_img ? decode_jpeg(push, push_len) : ESP_ERR_NO_MEM;
            free(push);
            if (err == ESP_OK) {
                s_frame = (frame_t)FRAME_DEFAULT;
                render();
                strlcpy(s_title, push_title, sizeof(s_title));
                strlcpy(s_current, "stream", sizeof(s_current));
                shown = true;
                remote_on_screen = false;
                wait_ms = (push_hold_s ? push_hold_s : g_settings.interval_s) * 1000;
            } else {
                ESP_LOGW(TAG, "streamed photo failed: %s", esp_err_to_name(err));
            }
        }

        if (!shown && s_img && !want[0] && g_settings.url[0] && net_sta_connected()) {
            esp_err_t err = load_remote();
            if (err == ESP_OK) {
                s_frame = (frame_t)FRAME_DEFAULT;
                render();
                strlcpy(s_current, "remote", sizeof(s_current));
                shown = remote_on_screen = true;
            } else {
                ESP_LOGW(TAG, "remote photo failed: %s", esp_err_to_name(err));
            }
        }
        // On-device photos: the requested one, or the next in order.
        if (!shown && s_img && s_mounted) {
            if (want[0]) strlcpy(name, want, sizeof(name));
            if (name[0] || pick_next(last, name, sizeof(name))) {
                esp_err_t err = load_file(name);
                if (err == ESP_OK) {
                    s_frame = (want[0] && want_frame) ? want_frame_value : frame_load(name);
                    render();
                    strlcpy(s_current, name, sizeof(s_current));
                    shown = true;
                    remote_on_screen = false;
                } else {
                    ESP_LOGW(TAG, "cannot show %s: %s", name, esp_err_to_name(err));
                }
                strlcpy(last, name, sizeof(last));
            }
        }
        // Nothing to show: keep the last remote photo if there is one, else the test pattern.
        if (!shown && !(g_settings.url[0] && remote_on_screen)) {
            s_current[0] = 0;
            last[0] = 0;
            remote_on_screen = false;
            display_test_pattern();
        }

        // Wait out the interval. Refresh and re-framing requests redraw and restart the wait.
        s_hold_flush = false;
        if (demo) {
            // The picture stays up while the next one is fetched, so take that time off the wait.
            uint32_t load_ms = (uint32_t)((esp_timer_get_time() - loop_start) / 1000);
            if (shown) show_info(DEMO_CARD_MS, 0); // leaves the picture on screen
            wait_ms = load_ms + 300 < DEMO_PHOTO_MS ? DEMO_PHOTO_MS - load_ms : 300;
        }
        int64_t until = esp_timer_get_time() + wait_ms * 1000LL;
        for (;;) {
            int64_t left = until - esp_timer_get_time();
            if (left <= 0) break;
            uint32_t woke = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(left / 1000) + 1);
            if (!woke) continue; // the time check above ends the wait
            if (s_refresh_only) {
                s_refresh_only = false;
                display_flush();
                continue;
            }
            if (s_req_info) {
                // Show the name, then give the picture its time back.
                show_info(INFO_MS, INFO_STAY_MS);
                if (until < protect_until()) until = protect_until();
                continue;
            }
            bool reframe;
            portENTER_CRITICAL(&s_req_mux);
            reframe = s_req_frame;
            s_req_frame = false;
            if (reframe) s_frame = s_req_frame_value;
            portEXIT_CRITICAL(&s_req_mux);
            if (reframe && shown) {
                render();
                until = esp_timer_get_time() + wait_ms * 1000LL;
                continue;
            }
            // A streamed photo arriving just after the name was shown waits its turn.
            portENTER_CRITICAL(&s_req_mux);
            bool only_push = s_push != NULL && !s_req_show[0];
            portEXIT_CRITICAL(&s_req_mux);
            if (only_push && esp_timer_get_time() < protect_until()) {
                until = protect_until();
                continue;
            }
            break;
        }
    }
}

void app_main(void)
{
    s_prev_vprintf = esp_log_set_vprintf(log_vprintf);

    esp_err_t err = nvs_flash_init();
    // NVS also holds the stock firmware's settings, so it is never erased here.
    if (err != ESP_OK) ESP_LOGW(TAG, "nvs init failed: %s", esp_err_to_name(err));
    settings_load();
    stream_init();

    // Network and web server first: whatever happens to the display or storage,
    // the device stays reachable for an update or a switch back to stock.
    net_start();
    web_start();

    storage_mount();
    if (display_init() == ESP_OK) {
        xTaskCreate(show_task, "show", 16384, NULL, 4, &s_show_task); // HTTPS fetches run on this stack
        xTaskCreate(button_task, "button", 4096, NULL, 3, NULL); // logging from a task needs the room
    }
    ESP_LOGI(TAG, "ready; psram free %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
