/**
 * gui_font.c — 1-bpp bitmap font renderer for RGB565 frame buffers.
 */
#include "gui_font.h"
#include <string.h>

void gui_draw_text(uint8_t *fb, int fb_w,
                   int x, int y,
                   const char *text,
                   const gui_font_t *font,
                   uint16_t color_rgb565)
{
    if (!fb || !text || !font) return;

    uint8_t c_hi = (color_rgb565 >> 8) & 0xFF;
    uint8_t c_lo = color_rgb565 & 0xFF;

    int cursor_x = x;

    for (; *text; text++) {
        int ch = (unsigned char)*text;
        if (ch < font->first_char || ch > font->last_char) {
            cursor_x += font->ascent / 2;  // fallback advance for unknown chars
            continue;
        }

        const gui_glyph_t *g = &font->glyphs[ch - font->first_char];
        if (g->w == 0 || g->h == 0) {
            cursor_x += g->advance;
            continue;
        }

        const uint8_t *bmp = &font->bitmap[g->data_offset];
        int bit_idx = 0;

        for (int row = 0; row < g->h; row++) {
            int py = y + g->y_offset + row;
            for (int col = 0; col < g->w; col++) {
                int px = cursor_x + col;

                // Read 1-bpp pixel (MSB first)
                int byte_idx = bit_idx / 8;
                int bit_pos  = 7 - (bit_idx % 8);
                int pixel    = (bmp[byte_idx] >> bit_pos) & 1;
                bit_idx++;

                if (pixel) {
                    int offset = (py * fb_w + px) * 2;
                    fb[offset]     = c_hi;
                    fb[offset + 1] = c_lo;
                }
            }
        }

        cursor_x += g->advance;
    }
}

int gui_text_width(const char *text, const gui_font_t *font)
{
    if (!text || !font) return 0;
    int w = 0;
    for (; *text; text++) {
        int ch = (unsigned char)*text;
        if (ch < font->first_char || ch > font->last_char) {
            w += font->ascent / 2;
            continue;
        }
        w += font->glyphs[ch - font->first_char].advance;
    }
    return w;
}
