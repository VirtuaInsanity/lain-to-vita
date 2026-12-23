#!/usr/bin/env python3
"""Compile just the pinned 1.5s Accela opening, using a local original atlas."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import struct
from tempfile import TemporaryDirectory
from PIL import Image

from compose_change import ATLAS_SIZE, VITA_CAPTURE_SIZE, draw, read_png

NAMES = {"Login_Intro_Accela_Animation": (240, 120), "Make_Me_Sad": (32, 40)}
FRAME_COUNT = 29


def extract(atlas, rects, enum):
    png = read_png(atlas, ATLAS_SIZE)
    rows = json.loads(rects.read_text(encoding="utf-8"))
    match = re.fullmatch(
        r"\s*export\s+enum\s+Texture\s*\{(.*?)\}\s*;?\s*", enum.read_text(encoding="utf-8"), re.S
    )
    if not match or not isinstance(rows, list):
        raise ValueError("expected generated same-revision Texture enum and rectangle list")
    names = [n.strip() for n in match[1].strip().rstrip(",").split(",")]
    if len(names) != len(rows) or len(set(names)) != len(names):
        raise ValueError("atlas metadata and generated enum disagree")
    crops = []
    for name, size in NAMES.items():
        if name not in names:
            raise ValueError("missing opening sprite " + name)
        row = rows[names.index(name)]
        if not isinstance(row, dict) or not all(type(row.get(a)) is int for a in "xywh"):
            raise ValueError("invalid rectangle for " + name)
        x, y, w, h = (row[a] for a in "xywh")
        if (w, h) != size or x < 0 or y < 0 or x + w > ATLAS_SIZE[0] or y + h > ATLAS_SIZE[1]:
            raise ValueError("unexpected pinned dimensions for " + name)
        crops.append(png.crop((x, y, x + w, y + h)))
    return crops


def boot_frames(sheet, label):
    for i in range(FRAME_COUNT):
        x, y = (i % 10) * 24, (i // 10) * 40
        canvas = Image.new("RGBA", VITA_CAPTURE_SIZE, (0, 0, 0, 255))
        draw(canvas, sheet.crop((x, y, x + 24, y + 40)), 0.0, 0.10, 5.0)
        draw(canvas, label, 0.0, -0.10, 4.0)
        yield canvas.convert("RGB").tobytes()


def prepare(atlas, rects, enum, output):
    if output.name != "boot.lvc" or output.exists() or output.is_symlink():
        raise ValueError("use a new private output file named boot.lvc")
    sheet, label = extract(atlas, rects, enum)
    with TemporaryDirectory(dir=output.parent) as tmp:
        staged = Path(tmp) / "boot.lvc"
        with staged.open("wb") as f:
            f.write(struct.pack("<4sHHIII", b"LVC2", *VITA_CAPTURE_SIZE, 60, 1, FRAME_COUNT))
            for frame in boot_frames(sheet, label):
                f.write(frame)
        output.hardlink_to(staged)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("atlas", "rects", "texture_enum", "output"):
        p.add_argument(name, type=Path)
    args = p.parse_args()
    try:
        prepare(args.atlas, args.rects, args.texture_enum, args.output)
    except (OSError, ValueError) as e:
        p.error(str(e))
