#!/usr/bin/env python3
"""Generate src/ui/avg_font.c: the average sign (U+00D8) in Montserrat Medium.

LVGL's built-in Montserrat carries ASCII, the degree sign and a bullet only.
The shot review's legend wants an average sign, so this emits one tiny LVGL
font per enabled Montserrat size holding just that glyph, each falling back to
the built-in font of the same size for everything else. Line height and
baseline are copied from the built-in font so a label's metrics do not move.

Needs Pillow (FreeType) and LVGL's own Montserrat-Medium.ttf, which ships in
the lvgl package PlatformIO downloads:

    python3 tools/gen_avg_font.py .pio/libdeps/sim/lvgl

Before writing, it rasterises "A" and compares it with the bytes in LVGL's
built-in font: the two must agree (same box and advance, at most a few edge
pixels a step or two apart), or the glyph would not match the face around it. The output is source and is committed (like
LVGL's own font files and saver_art.h); re-run this by hand only when the size
set in lv_conf.h / font_dp() changes. The build never runs it.
"""
import re
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

SIZES = [14, 16, 20, 24, 28, 32, 36, 40, 48]  # mirrors font_dp() in widgets.cpp
CODEPOINT = 0xD8
# Measuring size for unhinted advances: the face's units per em, so one pixel
# is one font unit and the result does not depend on the FreeType version.
BIG = 1000
OUT = Path(__file__).resolve().parent.parent / "src" / "ui" / "avg_font.c"


def rasterise(font, big, size, ch):
    """Return (adv_w_16ths, box_w, box_h, ofs_x, ofs_y, nibbles) for one glyph.

    The advance comes from the face at a large size, scaled down: at the
    target size FreeType's hinting rounds it to a whole pixel, and LVGL
    stores the unhinted advance in sixteenths.
    """
    x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")  # relative to the baseline origin
    w, h = x1 - x0, y1 - y0
    img = Image.new("L", (w, h), 0)
    ImageDraw.Draw(img).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")
    nibbles = [(v + 8) // 17 for v in img.tobytes()]  # 0..255 -> 0..15, rounded
    return round(big.getlength(ch) / BIG * size * 16), w, h, x0, -y1, nibbles


def pack(nibbles):
    """LVGL fmt_txt, 4 bpp, uncompressed: one continuous nibble stream."""
    if len(nibbles) % 2:
        nibbles = nibbles + [0]
    return [(nibbles[i] << 4) | nibbles[i + 1] for i in range(0, len(nibbles), 2)]


def builtin(lvgl, size):
    """Line height, baseline and the 'A' glyph of LVGL's built-in font."""
    src = (lvgl / "src" / "font" / f"lv_font_montserrat_{size}.c").read_text()
    line_height = int(re.search(r"\.line_height = (\d+)", src).group(1))
    base_line = int(re.search(r"\.base_line = (\d+)", src).group(1))
    body = re.search(r'/\* U\+0041 "A" \*/(.*?)/\* U\+0042', src, re.S).group(1)
    a_bytes = [int(b, 16) for b in re.findall(r"0x[0-9a-fA-F]+", body)]
    # 'A' is glyph id 34 (0x41 - 0x20 + 1); its descriptor is the 35th entry.
    dsc = re.findall(r"\{\.bitmap_index = \d+, \.adv_w = (\d+), \.box_w = (\d+), "
                     r"\.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}", src)[34]
    return line_height, base_line, a_bytes, tuple(int(v) for v in dsc)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    lvgl = Path(sys.argv[1])
    ttf = lvgl / "scripts" / "built_in_font" / "Montserrat-Medium.ttf"
    out = [
        "/* The average sign (U+00D8) in Montserrat Medium, one font per enabled",
        " * Montserrat size, each falling back to LVGL's built-in font of that size.",
        " *",
        " * This is source, kept in git like LVGL's own font files. It was written by",
        " * tools/gen_avg_font.py, which is run by hand only when the size set in",
        " * lv_conf.h / font_dp() changes; the build does not regenerate it. */",
        "",
        '#include "lvgl.h"',
        "",
    ]
    big = ImageFont.truetype(str(ttf), BIG)
    for size in SIZES:
        font = ImageFont.truetype(str(ttf), size)
        line_height, base_line, a_bytes, a_dsc = builtin(lvgl, size)

        # Self-check against LVGL's own rasterisation of the same face.
        adv, w, h, ox, oy, nib = rasterise(font, big, size, "A")
        if (adv, w, h, ox, oy) != a_dsc:
            sys.exit(f"size {size}: 'A' metrics {(adv, w, h, ox, oy)} != built-in {a_dsc}")
        ref = [n for b in a_bytes for n in (b >> 4, b & 15)][: w * h]
        diffs = [abs(a - b) for a, b in zip(nib, ref)]
        worst = max(diffs)
        off = sum(d > 1 for d in diffs)
        # A handful of edge pixels may round differently; more than that, or a
        # visible step, means this is not the same rasterisation.
        if worst > 4 or off * 50 > len(diffs):
            sys.exit(f"size {size}: 'A' differs from the built-in font "
                     f"(worst {worst}/15, {off} of {len(diffs)} pixels off by more than 1)")

        adv, w, h, ox, oy, nib = rasterise(font, big, size, chr(CODEPOINT))
        data = pack(nib)
        n = f"avg_{size}"
        out += [
            f"/* ---- {size} px: box {w}x{h} ---- */",
            f"static LV_ATTRIBUTE_LARGE_CONST const uint8_t {n}_bitmap[] = {{",
        ]
        for i in range(0, len(data), 12):
            out.append("    " + " ".join(f"0x{b:02x}," for b in data[i:i + 12]))
        out += [
            "};",
            f"static const lv_font_fmt_txt_glyph_dsc_t {n}_glyphs[] = {{",
            "    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},",
            f"    {{.bitmap_index = 0, .adv_w = {adv}, .box_w = {w}, .box_h = {h}, "
            f".ofs_x = {ox}, .ofs_y = {oy}}},",
            "};",
            f"static const lv_font_fmt_txt_cmap_t {n}_cmaps[] = {{",
            f"    {{.range_start = {CODEPOINT}, .range_length = 1, .glyph_id_start = 1,",
            "     .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0,",
            "     .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},",
            "};",
            f"static const lv_font_fmt_txt_dsc_t {n}_dsc = {{",
            f"    .glyph_bitmap = {n}_bitmap,",
            f"    .glyph_dsc = {n}_glyphs,",
            f"    .cmaps = {n}_cmaps,",
            "    .kern_dsc = NULL,",
            "    .kern_scale = 0,",
            "    .cmap_num = 1,",
            "    .bpp = 4,",
            "    .kern_classes = 0,",
            "    .bitmap_format = 0,",
            "};",
            f"const lv_font_t apollo_font_avg_{size} = {{",
            "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,",
            "    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,",
            f"    .line_height = {line_height},",
            f"    .base_line = {base_line},",
            "    .subpx = LV_FONT_SUBPX_NONE,",
            "    .underline_position = -1,",
            "    .underline_thickness = 1,",
            f"    .dsc = &{n}_dsc,",
            f"    .fallback = &lv_font_montserrat_{size},",
            "};",
            "",
        ]
        print(f"{size:>2} px: glyph {w}x{h}, {len(data)} bytes; 'A' check: worst {worst}/15, "
              f"{off} of {len(diffs)} pixels off by more than 1")
    OUT.write_text("\n".join(out))
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
