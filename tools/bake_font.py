#!/usr/bin/env python3
"""Bake selected DejaVu Sans Mono glyphs into 11 x 20 one-bit masks."""

import argparse
from PIL import Image, ImageDraw, ImageFont

parser = argparse.ArgumentParser()
parser.add_argument("font")
parser.add_argument("output", type=argparse.FileType("w"))
args = parser.parse_args()
font = ImageFont.truetype(args.font, 17)
extra = (
    0xA0,
    0xAB,
    0xBB,
    0xE0,
    0xE9,
    0x2013,
    0x2014,
    0x2018,
    0x2019,
    0x201C,
    0x201D,
    0x2026,
    0x2116,
    0x2212,
)
points = (*range(32, 127), *range(0x400, 0x460), *extra)
print("/* Embedded bitmap subset of DejaVu Sans Mono; see FONT-LICENSE.txt. */", file=args.output)
print("static const uint16_t glyph_rows[][20] = {", file=args.output)
for cp in points:
    image = Image.new("L", (11, 20))
    ImageDraw.Draw(image).text((0, 16), chr(cp), font=font, fill=255, anchor="ls")
    rows = [sum(1 << x for x in range(11) if image.getpixel((x, y)) >= 105) for y in range(20)]
    print("    {" + ",".join(f"0x{row:x}" for row in rows) + "},", file=args.output)
print("};", file=args.output)
