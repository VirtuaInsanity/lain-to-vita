#!/usr/bin/env python3
"""Render original test-build LiveArea art using DejaVu Sans Mono."""

from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

root = Path(__file__).resolve().parents[1] / "packaging" / "sce_sys"
live = root / "livearea" / "contents"
live.mkdir(parents=True, exist_ok=True)
font = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"


def art(size, label, sub, large, small, path):
    im = Image.new("RGB", size, "#0f1b28")
    draw = ImageDraw.Draw(im)
    w, h = size
    for y in range(5, h, 5):
        draw.line((0, y, w, y), fill="#162433")
    draw.rectangle((3, 3, w - 4, h - 4), outline="#59a4b8", width=2)
    draw.text(
        (w / 2, h / 2 - 9), label, anchor="mm", fill="#edf8fc", font=ImageFont.truetype(font, large)
    )
    draw.text(
        (w / 2, h / 2 + large * 0.8),
        sub,
        anchor="mm",
        fill="#8fe1f5",
        font=ImageFont.truetype(font, small),
    )
    im.quantize(colors=24).save(path, optimize=True)


art((128, 128), "QA", "TEST", 46, 17, root / "icon0.png")
art((840, 500), "PORT LAB", "NATIVE MEDIA TEST", 70, 23, live / "bg.png")
art((280, 158), "QA TEST", "START", 36, 16, live / "startup.png")
(live / "template.xml").write_text(
    """<?xml version="1.0" encoding="utf-8"?>
<livearea style="a1" format-ver="01.00" content-rev="1">
  <livearea-background><image>bg.png</image></livearea-background>
  <gate><startup-image>startup.png</startup-image></gate>
</livearea>
""",
    encoding="utf-8",
)
