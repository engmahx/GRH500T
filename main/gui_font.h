/**
 * gui_font.h — Bitmap font types for the IMGUI text renderer.
 *
 * Fonts are 1 bit-per-pixel, pre-rendered from TrueType at compile time.
 * Use gui_draw_text() to blit text into an RGB565 frame buffer.
 */
#ifndef GUI_FONT_H
#define GUI_FONT_H

#include <stdint.h>
#include <stdbool.h>

// One glyph descriptor (ASCII chars 32..126)
typedef struct {
    uint8_t  w;            // bitmap width  in pixels
    uint8_t  h;            // bitmap height in pixels
    int8_t   y_offset;     // vertical offset from top of line (baseline alignment)
    uint8_t  advance;      // horizontal advance to next char
    uint32_t data_offset;  // byte offset into the font's bitmap array
} gui_glyph_t;

// Font descriptor
typedef struct {
    uint8_t            line_height;  // total line height in pixels
    uint8_t            ascent;       // pixels above baseline
    uint8_t            first_char;   // first ASCII code (32)
    uint8_t            last_char;    // last  ASCII code (126)
    const gui_glyph_t *glyphs;      // glyph array [last_char - first_char + 1]
    const uint8_t     *bitmap;       // packed 1-bpp bitmap data
} gui_font_t;

// ── Text drawing API ─────────────────────────────────────────────────────────

/**
 * Draw a null-terminated string into an RGB565 frame buffer.
 *
 * @param fb           RGB565 frame buffer (DISPLAY_W * DISPLAY_H * 2 bytes)
 * @param fb_w         frame buffer width in pixels
 * @param x, y         top-left corner of the first character
 * @param text         null-terminated ASCII string
 * @param font         font descriptor
 * @param color_rgb565 text color in RGB565 format
 */
void gui_draw_text(uint8_t *fb, int fb_w,
                   int x, int y,
                   const char *text,
                   const gui_font_t *font,
                   uint16_t color_rgb565);

/**
 * Measure text width in pixels (without drawing).
 */
int gui_text_width(const char *text, const gui_font_t *font);

#endif // GUI_FONT_H
