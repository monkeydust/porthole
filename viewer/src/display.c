// Round 360x360 panel (Galaxycore GC9B71/GC9B72 family) on 1-bit SPI.
//
// Pin map and init sequence are from the open-source radar360-pv2ksm and
// esphome-geekmagic-radar-360 projects (both MIT), which extracted them from
// the stock firmware. CS is tied low on the board, so there is no CS pin.

#include <string.h>

#include "app.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PIN_SCLK 12
#define PIN_MOSI 11
#define PIN_DC 13
#define PIN_RST 8
#define PIN_BL 5 // active low
#define SPI_HZ (40 * 1000 * 1000)
#define ROWS_PER_TX 16
#define TX_BYTES (LCD_W * 2 * ROWS_PER_TX)

static const char *TAG = "display";
static spi_device_handle_t s_spi;
static uint16_t *s_fb;
static uint8_t *s_tx; // DMA-capable scratch buffer

// {command, parameter count, parameters...}; terminated by 0xFF 0xFF.
static const uint8_t init_cmds[] = {
    0xFE, 0,
    0xEF, 0,
    0x80, 1, 0x19,
    0x82, 1, 0x09,
    0x83, 1, 0x03,
    0x88, 1, 0x00,
    0x89, 1, 0x38,
    0x8A, 1, 0x40,
    0x8B, 1, 0x0A,
    0x8C, 1, 0x00,
    0x81, 1, 0xFF,
    0x84, 1, 0xFF,
    0x85, 1, 0xFF,
    0x86, 1, 0xFF,
    0x87, 1, 0xFF,
    0x8E, 1, 0xFF,
    0x8F, 1, 0xFF,
    0x98, 1, 0x3E,
    0x99, 1, 0x3E,
    0x7D, 1, 0x72,
    0x70, 10, 0x02, 0x03, 0x03, 0x06, 0x03, 0x03, 0x09, 0x07, 0x09, 0x03,
    0x90, 4, 0x06, 0x06, 0x01, 0x01,
    0x93, 3, 0x02, 0xFF, 0x00,
    0xCB, 1, 0x02,
    0xFB, 2, 0x00, 0x00,
    0xF6, 1, 0xC0,
    0x6C, 7, 0x00, 0x00, 0x22, 0x00, 0xCC, 0x04, 0x58,
    0xAA, 2, 0x0B, 0x00,
    0xEC, 1, 0x07,
    0xF9, 1, 0x40,
    0xEB, 2, 0x01, 0x67,
    0x74, 6, 0x01, 0x60, 0x00, 0x00, 0x00, 0x00,
    0xB5, 3, 0x14, 0x14, 0x14,
    0x6E, 32, 0x0B, 0x0B, 0x09, 0x09, 0x13, 0x13, 0x11, 0x11, 0x16, 0x15, 0x01, 0x04, 0x00, 0x0D, 0x1D, 0x00,
              0x00, 0x1D, 0x0D, 0x00, 0x04, 0x08, 0x15, 0x16, 0x12, 0x12, 0x14, 0x14, 0x0A, 0x0A, 0x0C, 0x0C,
    0x60, 4, 0x38, 0x1C, 0x13, 0x56,
    0x61, 4, 0xF8, 0x0A, 0x13, 0x56,
    0x62, 4, 0xF8, 0x0B, 0x13, 0x56,
    0x63, 4, 0x38, 0x1C, 0x13, 0x56,
    0x64, 6, 0x38, 0x20, 0x72, 0xF8, 0x13, 0x56,
    0x65, 6, 0x78, 0x1A, 0x70, 0x0B, 0x56, 0x13,
    0x66, 6, 0x38, 0x24, 0x72, 0xFC, 0x13, 0x56,
    0x68, 7, 0xB3, 0x08, 0x0E, 0x08, 0x0E, 0x0A, 0x0A,
    0x69, 7, 0xB3, 0x08, 0x0E, 0x08, 0x0E, 0x0A, 0x0A,
    0x6A, 2, 0x00, 0x00,
    0x3A, 1, 0x05,
    0x36, 1, 0x00,
    0x7C, 2, 0xB6, 0x29,
    0xAC, 1, 0x40,
    0xC3, 1, 0x1A,
    0xC4, 1, 0x24,
    0xC9, 1, 0x2F,
    0xF0, 6, 0x11, 0x17, 0x08, 0x06, 0x05, 0x38,
    0xF1, 6, 0x4D, 0x72, 0x72, 0x2D, 0x34, 0x8F,
    0xF2, 6, 0x11, 0x17, 0x08, 0x06, 0x05, 0x38,
    0xF3, 6, 0x4D, 0x72, 0x72, 0x2D, 0x34, 0x8F,
    0xB4, 1, 0x0A,
    0x35, 1, 0x00,
    0xFE, 0,
    0xEE, 0,
    0xFF, 0xFF,
};

static void tx(const uint8_t *data, size_t len, int dc)
{
    if (!len) return;
    gpio_set_level(PIN_DC, dc);
    spi_transaction_t t = {.length = len * 8, .tx_buffer = data};
    spi_device_polling_transmit(s_spi, &t);
}

static void cmd(uint8_t c, const uint8_t *params, size_t n)
{
    s_tx[0] = c;
    tx(s_tx, 1, 0);
    if (n) {
        memcpy(s_tx, params, n);
        tx(s_tx, n, 1);
    }
}

void display_set_brightness(uint8_t percent)
{
    if (percent > 100) percent = 100;
    // Active low: full duty on the pin means the backlight is off.
    uint32_t duty = 1023 - (1023 * (uint32_t)percent) / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

uint16_t *display_fb(void)
{
    return s_fb;
}

esp_err_t display_init(void)
{
    s_fb = heap_caps_calloc(1, FB_BYTES, MALLOC_CAP_SPIRAM);
    s_tx = heap_caps_malloc(TX_BYTES, MALLOC_CAP_DMA);
    if (!s_fb || !s_tx) {
        ESP_LOGE(TAG, "no memory for frame buffer (fb=%p tx=%p)", s_fb, s_tx);
        return ESP_ERR_NO_MEM;
    }

    gpio_config_t out = {.pin_bit_mask = (1ULL << PIN_DC) | (1ULL << PIN_RST), .mode = GPIO_MODE_OUTPUT};
    gpio_config(&out);

    spi_bus_config_t bus = {
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = TX_BYTES,
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) return err;
    spi_device_interface_config_t dev = {
        .clock_speed_hz = SPI_HZ,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 1,
    };
    err = spi_bus_add_device(SPI2_HOST, &dev, &s_spi);
    if (err != ESP_OK) return err;

    gpio_set_level(PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    for (const uint8_t *p = init_cmds; !(p[0] == 0xFF && p[1] == 0xFF); p += 2 + p[1]) cmd(p[0], p + 2, p[1]);
    cmd(0x11, NULL, 0); // sleep out
    vTaskDelay(pdMS_TO_TICKS(120));
    cmd(0x29, NULL, 0); // display on
    vTaskDelay(pdMS_TO_TICKS(20));

    display_flush(); // black frame before the backlight comes on

    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&timer);
    ledc_channel_config_t ch = {
        .gpio_num = PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 1023, // off
    };
    ledc_channel_config(&ch);
    display_set_brightness(g_settings.brightness);
    ESP_LOGI(TAG, "panel ready");
    return ESP_OK;
}

// Sends the frame buffer, rotated by g_settings.rotation quarter turns clockwise.
void display_flush(void)
{
    if (!s_fb) return;
    static const uint8_t full[4] = {0, 0, (LCD_W - 1) >> 8, (LCD_W - 1) & 0xFF};
    cmd(0x2A, full, 4);
    cmd(0x2B, full, 4);
    cmd(0x2C, NULL, 0);

    const int rot = g_settings.rotation & 3;
    const int m = LCD_W - 1;
    for (int y0 = 0; y0 < LCD_H; y0 += ROWS_PER_TX) {
        uint16_t *dst = (uint16_t *)s_tx;
        for (int y = y0; y < y0 + ROWS_PER_TX; y++) {
            for (int x = 0; x < LCD_W; x++) {
                int sx, sy;
                switch (rot) {
                case 1: sx = y; sy = m - x; break;
                case 2: sx = m - x; sy = m - y; break;
                case 3: sx = m - y; sy = x; break;
                default: sx = x; sy = y; break;
                }
                *dst++ = s_fb[sy * LCD_W + sx];
            }
        }
        tx(s_tx, TX_BYTES, 1);
    }
}

static inline uint16_t wire565(int r, int g, int b)
{
    uint16_t v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    return (uint16_t)((v >> 8) | (v << 8));
}

// Orientation and colour check: a white arrow pointing up, and three squares
// that should read red, green, blue from left to right.
void display_test_pattern(void)
{
    if (!s_fb) return;
    for (int y = 0; y < LCD_H; y++)
        for (int x = 0; x < LCD_W; x++) s_fb[y * LCD_W + x] = wire565(10, 20 + y / 6, 40 + y / 4);

    // Arrow head: triangle with its tip at (180, 60) and base at y = 140.
    for (int y = 60; y < 140; y++) {
        int half = (y - 60) * 50 / 80;
        for (int x = 180 - half; x <= 180 + half; x++) s_fb[y * LCD_W + x] = wire565(255, 255, 255);
    }
    // Arrow shaft.
    for (int y = 140; y < 200; y++)
        for (int x = 168; x <= 192; x++) s_fb[y * LCD_W + x] = wire565(255, 255, 255);

    for (int y = 230; y < 280; y++) {
        for (int x = 0; x < 50; x++) {
            s_fb[y * LCD_W + 85 + x] = wire565(255, 0, 0);
            s_fb[y * LCD_W + 155 + x] = wire565(0, 255, 0);
            s_fb[y * LCD_W + 225 + x] = wire565(0, 0, 255);
        }
    }
    display_flush();
}
