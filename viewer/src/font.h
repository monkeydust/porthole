// Anti-aliased bitmap fonts for the name card (printable ASCII only).
#pragma once

#include <stdint.h>

typedef struct {
    uint32_t off;  // first byte of the glyph's 8-bit coverage bitmap
    uint8_t w, h;  // bitmap size
    int8_t dx, dy; // bitmap position from the pen and the top of the line
    uint8_t adv;   // pen advance
} glyph_t;

typedef struct {
    uint8_t line, ascent;
    const glyph_t *glyphs; // code points 32..126
    const uint8_t *bits;
} font_t;

extern const font_t font_big, font_mid, font_small;
