// Shared declarations for the Radar 360 photo viewer.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define LCD_W 360
#define LCD_H 360
#define FB_BYTES (LCD_W * LCD_H * 2)

#define PHOTO_DIR "/fs/photos"
#define PHOTO_MAX_BYTES (400 * 1024)

typedef struct {
    uint32_t interval_s; // seconds per photo
    uint8_t rotation;    // 0-3, quarter turns clockwise
    uint8_t brightness;  // 5-100 percent
    // Optional remote source: fetched once per interval, expected to return a
    // baseline JPEG no larger than the screen. Empty means on-device photos only.
    char url[200];
} settings_t;

extern settings_t g_settings;
void settings_save(void);

// How a stored photo is placed on the screen. Zoom 1 makes the photo's shorter
// side span the screen; cx/cy (0..1) is the point of the photo at screen centre.
typedef struct {
    float zoom, cx, cy;
} frame_t;
#define FRAME_DEFAULT {1.0f, 0.5f, 0.5f}
#define FRAME_ZOOM_MIN 0.3f
#define FRAME_ZOOM_MAX 6.0f
frame_t frame_clamp(frame_t f);
frame_t frame_load(const char *name);
void frame_save(const char *name, frame_t f);
void slideshow_set_frame(const char *name, frame_t f);
void slideshow_show(const char *name);
void slideshow_push(uint8_t *jpg, size_t len, uint32_t hold_s, const char *title);
// Shows the name of the picture on screen for a few seconds (the button does this).
void slideshow_info(void);
const char *slideshow_title(void);
void slideshow_demo(bool on);
bool slideshow_demo_on(void);
const char *remote_folder(void);
// Seconds for which the picture on screen should not be replaced yet.
uint32_t slideshow_busy_s(void);

// overlay.c: the name card. Prepare lays it out and returns how many rows the
// name must scroll (0 if it fits); paint dims the frame buffer and draws it.
int overlay_prepare(const char *title, const char *sub);
void overlay_paint(int scroll);

// display.c
esp_err_t display_init(void);
void display_set_brightness(uint8_t percent);
// The frame buffer holds RGB565 pixels already in wire (big-endian) byte order.
uint16_t *display_fb(void);
void display_flush(void);
void display_test_pattern(void);

// net.c
void net_start(void);
const char *net_ssid(void);
bool net_sta_connected(void);
void net_ip_str(char *out, size_t cap);

// main.c
bool storage_mounted(void);
esp_err_t storage_format(void);
void slideshow_next(void);
void slideshow_refresh(void);
const char *slideshow_current(void);
size_t log_copy(char *out, size_t cap);

// web.c
void web_start(void);

// stream.c
void stream_init(void);
void stream_register(void *server);
const char *stream_folder(void);
