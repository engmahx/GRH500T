#!/usr/bin/env python3
"""
Convert a TrueType font to a C header with 1-bpp bitmap glyph data.

Usage:
    python ttf_to_c.py <font.ttf> <size_px> <output.h> <font_name>

Output:
    A C header with:
    - gui_glyph_t array (one per ASCII char 32..126)
    - uint8_t bitmap data (1 bit per pixel, MSB first, rows packed)
    - gui_font_t descriptor (height, glyph array pointer)

The 1-bpp format keeps flash/RAM tiny. The C renderer expands to RGB565
at draw time.
"""

import sys
from PIL import Image, ImageDraw, ImageFont

FIRST_CHAR = 32  # space
LAST_CHAR  = 126  # tilde


def render_glyph(font, ch, canvas_h):
    """Render a single character and return (bitmap_bytes, w, h, y_offset)."""
    # Use getbbox for accurate sizing
    bbox = font.getbbox(ch)
    if bbox is None:
        return (b'', 0, 0, 0, 0)

    x0, y0, x1, y1 = bbox
    gw = x1 - x0
    gh = y1 - y0
    if gw == 0 or gh == 0:
        adv = font.getlength(ch)
        return (b'', 0, 0, 0, int(adv))

    # Render into a tight image
    img = Image.new('L', (gw + 2, gh + 2), 0)
    draw = ImageDraw.Draw(img)
    draw.text((-x0, -y0), ch, fill=255, font=font)

    # Extract 1-bpp bitmap, MSB first
    pixels = img.load()
    w, h = img.size
    bits = []
    for row in range(h):
        for col in range(w):
            bits.append(1 if pixels[col, row] > 127 else 0)

    # Pack bits into bytes (MSB first)
    while len(bits) % 8 != 0:
        bits.append(0)
    data = bytearray()
    for i in range(0, len(bits), 8):
        b = 0
        for j in range(8):
            b = (b << 1) | bits[i + j]
        data.append(b)

    advance = int(font.getlength(ch))
    return (bytes(data), w, h, y0, advance)


def main():
    if len(sys.argv) != 5:
        print(f"Usage: {sys.argv[0]} <font.ttf> <size_px> <output.h> <font_name>")
        sys.exit(1)

    ttf_path  = sys.argv[1]
    size_px   = int(sys.argv[2])
    out_path  = sys.argv[3]
    font_name = sys.argv[4]

    font = ImageFont.truetype(ttf_path, size_px)

    # Get overall font metrics
    ascent, descent = font.getmetrics()
    line_height = ascent + descent

    glyphs = []
    all_bitmap_data = bytearray()

    for code in range(FIRST_CHAR, LAST_CHAR + 1):
        ch = chr(code)
        data, w, h, y_off, advance = render_glyph(font, ch, line_height)
        offset = len(all_bitmap_data)
        all_bitmap_data.extend(data)
        glyphs.append({
            'code': code,
            'w': w,
            'h': h,
            'y_offset': y_off,
            'advance': advance,
            'data_offset': offset,
            'data_len': len(data),
        })

    # Write C header
    guard = f"GUI_FONT_{font_name.upper()}_H"
    with open(out_path, 'w') as f:
        f.write(f"// Auto-generated from {ttf_path} at {size_px}px\n")
        f.write(f"// Do not edit — regenerate with ttf_to_c.py\n\n")
        f.write(f"#ifndef {guard}\n#define {guard}\n\n")
        f.write('#include <stdint.h>\n')
        f.write('#include "gui_font.h"\n\n')

        # Bitmap data
        f.write(f"static const uint8_t {font_name}_bitmap[] = {{\n")
        for i, b in enumerate(all_bitmap_data):
            if i % 16 == 0:
                f.write("    ")
            f.write(f"0x{b:02X},")
            if i % 16 == 15 or i == len(all_bitmap_data) - 1:
                f.write("\n")
            else:
                f.write(" ")
        f.write("};\n\n")

        # Glyph descriptors
        f.write(f"static const gui_glyph_t {font_name}_glyphs[] = {{\n")
        f.write("    // { w, h, y_offset, advance, data_offset }\n")
        for g in glyphs:
            ch = chr(g['code'])
            esc = ch if ch not in ('\\', "'") else f"\\{ch}"
            f.write(f"    {{ {g['w']:3d}, {g['h']:3d}, {g['y_offset']:3d}, "
                    f"{g['advance']:3d}, {g['data_offset']:6d} }},  // '{esc}' ({g['code']})\n")
        f.write("};\n\n")

        # Font descriptor
        f.write(f"static const gui_font_t {font_name} = {{\n")
        f.write(f"    .line_height = {line_height},\n")
        f.write(f"    .ascent      = {ascent},\n")
        f.write(f"    .first_char  = {FIRST_CHAR},\n")
        f.write(f"    .last_char   = {LAST_CHAR},\n")
        f.write(f"    .glyphs     = {font_name}_glyphs,\n")
        f.write(f"    .bitmap     = {font_name}_bitmap,\n")
        f.write("};\n\n")

        f.write(f"#endif // {guard}\n")

    total_kb = len(all_bitmap_data) / 1024
    print(f"Generated {out_path}: {len(glyphs)} glyphs, "
          f"{len(all_bitmap_data)} bytes bitmap ({total_kb:.1f} KB)")


if __name__ == "__main__":
    main()
