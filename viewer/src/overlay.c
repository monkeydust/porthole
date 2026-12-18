// The name card: the picture's name drawn over a dimmed copy of the picture,
// wrapped so every line stays inside the round screen.

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "font.h"

#define CENTRE 180
#define SAFE_R 164 // text stays inside this radius
#define GAP 10     // space between the name and the line under it
#define MAX_LINES 6

typedef struct {
    uint16_t start, len;
    bool dots; // cut short: draw "..." after it
} span_t;

static int text_width(const font_t *f, const char *s, size_t n)
{
    int w = 0;
    for (size_t i = 0; i < n; i++) w += f->glyphs[(uint8_t)s[i] - 32].adv;
    return w;
}

// Width available to a line of text occupying rows y0..y1.
static int chord(int y0, int y1)
{
    int d = abs(y0 - CENTRE) > abs(y1 - CENTRE) ? abs(y0 - CENTRE) : abs(y1 - CENTRE);
    if (d >= SAFE_R) return 0;
    return (int)(2.0f * sqrtf((float)(SAFE_R * SAFE_R - d * d)));
}

// Keeps printable ASCII, turns everything else into spaces and collapses runs of them.
static size_t clean(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (; *in && n + 1 < cap; in++) {
        unsigned char c = (unsigned char)*in;
        if (c >= 0x80 && (c & 0xC0) == 0x80) continue; // tail of a multi-byte character
        char ch = (c > 32 && c < 127 && c != '_') ? (char)c : ' ';
        if (ch == ' ' && (n == 0 || out[n - 1] == ' ')) continue;
        out[n++] = ch;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    return n;
}

// Breaks `s` into `lines` lines centred on the screen as a block of `block_h`
// rows. Returns false if the text does not fit, unless `cut` allows shortening.
static bool wrap(const font_t *f, const char *s, size_t n, int lines, int block_h, bool cut, span_t *out)
{
    int top = CENTRE - block_h / 2;
    size_t pos = 0;
    for (int i = 0; i < lines; i++) {
        int limit = chord(top + i * f->line, top + (i + 1) * f->line);
        while (pos < n && s[pos] == ' ') pos++;
        size_t end = pos, fit = pos;
        // Take whole words while they fit.
        while (end < n) {
            size_t word = end;
            while (word < n && s[word] == ' ') word++;
            while (word < n && s[word] != ' ') word++;
            if (text_width(f, s + pos, word - pos) > limit) break;
            end = fit = word;
        }
        if (fit == pos && pos < n) { // one word wider than the line: split it
            while (fit < n && s[fit] != ' ' && text_width(f, s + pos, fit + 1 - pos) <= limit) fit++;
            if (fit == pos) return false;
        }
        out[i] = (span_t){(uint16_t)pos, (uint16_t)(fit - pos), false};
        pos = fit;
        if (i == lines - 1) {
            while (pos < n && s[pos] == ' ') pos++;
            if (pos < n) {
                if (!cut) return false;
                int dots = text_width(f, "...", 3);
                while (out[i].len && text_width(f, s + out[i].start, out[i].len) + dots > limit) out[i].len--;
                out[i].dots = true;
            }
        }
    }
    return true;
}

static int s_clip_y0, s_clip_y1 = LCD_H; // rows text may touch

static void draw_text(const font_t *f, const char *s, size_t n, int x, int y, int r, int g, int b)
{
    uint16_t *fb = display_fb();
    for (size_t i = 0; i < n; i++) {
        const glyph_t *gl = &f->glyphs[(uint8_t)s[i] - 32];
        const uint8_t *src = f->bits + gl->off;
        for (int gy = 0; gy < gl->h; gy++) {
            int py = y + gl->dy + gy;
            if (py < s_clip_y0 || py >= s_clip_y1) continue;
            for (int gx = 0; gx < gl->w; gx++) {
                int px = x + gl->dx + gx, a = src[gy * gl->w + gx];
                if (!a || px < 0 || px >= LCD_W) continue;
                uint16_t *p = &fb[py * LCD_W + px], v = __builtin_bswap16(*p);
                int pr = v >> 11, pg = (v >> 5) & 63, pb = v & 31;
                pr += ((r >> 3) - pr) * a / 255;
                pg += ((g >> 2) - pg) * a / 255;
                pb += ((b >> 3) - pb) * a / 255;
                *p = __builtin_bswap16((uint16_t)((pr << 11) | (pg << 5) | pb));
            }
        }
        x += gl->adv;
    }
}

static void draw_centred(const font_t *f, const char *s, size_t n, bool dots, int y, int r, int g, int b)
{
    int w = text_width(f, s, n) + (dots ? text_width(f, "...", 3) : 0), x = CENTRE - w / 2;
    draw_text(f, s, n, x, y, r, g, b);
    if (dots) draw_text(f, "...", 3, x + text_width(f, s, n), y, r, g, b);
}

// Breaks `s` into lines no wider than `limit`; returns how many (at most `max`).
static int wrap_fixed(const font_t *f, const char *s, size_t n, int limit, span_t *out, int max)
{
    size_t pos = 0;
    int lines = 0;
    while (lines < max) {
        while (pos < n && s[pos] == ' ') pos++;
        if (pos >= n) break;
        size_t end = pos, fit = pos;
        while (end < n) {
            size_t word = end;
            while (word < n && s[word] == ' ') word++;
            while (word < n && s[word] != ' ') word++;
            if (text_width(f, s + pos, word - pos) > limit) break;
            end = fit = word;
        }
        if (fit == pos) { // one word wider than the line: split it
            while (fit < n && s[fit] != ' ' && text_width(f, s + pos, fit + 1 - pos) <= limit) fit++;
            if (fit == pos) break;
        }
        out[lines++] = (span_t){(uint16_t)pos, (uint16_t)(fit - pos), false};
        pos = fit;
    }
    return lines;
}

// The card being shown, laid out once by overlay_prepare().
#define SCROLL_VISIBLE 4 // lines on screen at once when the name scrolls
#define SCROLL_MAX 16
static char s_title[128], s_sub[64];
static size_t s_sub_len;
static bool s_sub_dots;
static span_t s_spans[SCROLL_MAX];
static const font_t *s_font;
static int s_lines, s_top, s_sub_y, s_window; // s_window: rows the name may occupy (0 = no scrolling)

// Lays the card out. Returns how far the name has to scroll, in rows; 0 when it all fits.
int overlay_prepare(const char *title_in, const char *sub_in)
{
    size_t tn = clean(title_in, s_title, sizeof(s_title));
    s_sub_len = clean(sub_in ? sub_in : "", s_sub, sizeof(s_sub));
    if (!tn) tn = clean("Untitled", s_title, sizeof(s_title));
    int sub_h = s_sub_len ? GAP + font_small.line : 0;

    // The largest type that fits: big on up to three lines, else smaller on up to five.
    static const struct {
        const font_t *font;
        int max;
    } tries[] = {{&font_big, 3}, {&font_mid, 5}};
    s_font = NULL;
    s_window = 0;
    for (size_t t = 0; t < 2 && !s_font; t++) {
        for (int n = 1; n <= tries[t].max; n++) {
            if (wrap(tries[t].font, s_title, tn, n, n * tries[t].font->line + sub_h, false, s_spans)) {
                s_font = tries[t].font;
                s_lines = n;
                break;
            }
        }
    }
    if (!s_font) {
        // Too long: a window of a few lines that the name scrolls through.
        s_font = &font_mid;
        s_window = SCROLL_VISIBLE * s_font->line;
        s_top = CENTRE - (s_window + sub_h) / 2;
        s_lines = wrap_fixed(s_font, s_title, tn, chord(s_top, s_top + s_window), s_spans, SCROLL_MAX);
        if (s_lines <= SCROLL_VISIBLE) s_window = 0; // it fits after all
    }
    int block = (s_window ? s_window : s_lines * s_font->line) + sub_h;
    s_top = CENTRE - block / 2;
    s_sub_y = s_top + block - font_small.line;
    s_sub_dots = false;
    if (s_sub_len) {
        int limit = chord(s_sub_y, s_sub_y + font_small.line);
        while (s_sub_len && text_width(&font_small, s_sub, s_sub_len) + (s_sub_dots ? text_width(&font_small, "...", 3) : 0) > limit) {
            s_sub_len--;
            s_sub_dots = true;
        }
    }
    return s_window ? (s_lines - SCROLL_VISIBLE) * s_font->line : 0;
}

// Dims the picture in the frame buffer and draws the card, scrolled up by `scroll` rows.
void overlay_paint(int scroll)
{
    uint16_t *fb = display_fb();
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        uint16_t v = __builtin_bswap16(fb[i]);
        int r = (v >> 11) * 9 >> 5, g = ((v >> 5) & 63) * 9 >> 5, b = (v & 31) * 9 >> 5;
        fb[i] = __builtin_bswap16((uint16_t)((r << 11) | (g << 5) | b));
    }
    if (s_window) {
        s_clip_y0 = s_top;
        s_clip_y1 = s_top + s_window;
    }
    for (int i = 0; i < s_lines; i++) {
        int y = s_top + i * s_font->line - (s_window ? scroll : 0);
        if (y + s_font->line <= s_clip_y0 || y >= s_clip_y1) continue;
        draw_centred(s_font, s_title + s_spans[i].start, s_spans[i].len, s_spans[i].dots, y, 255, 255, 255);
    }
    s_clip_y0 = 0;
    s_clip_y1 = LCD_H;
    if (s_sub_len) draw_centred(&font_small, s_sub, s_sub_len, s_sub_dots, s_sub_y, 111, 211, 255);
}