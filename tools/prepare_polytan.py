#!/usr/bin/env python3
"""Build private Polytan pack of authentic atlas layers and medium-font glyphs."""

import argparse, struct, re, json, hashlib
from pathlib import Path
from compose_change import read_png, ATLAS_SIZE

SPRITES = (
    ("Polytan_Bg_Head", 128, 112),
    ("Polytan_Bg_Leg", 120, 104),
    ("Polytan_Skeleton", 128, 160),
    ("Polytan_Left_Arm", 48, 56),
    ("Polytan_Right_Arm", 56, 64),
    ("Polytan_Left_Leg", 56, 32),
    ("Polytan_Right_Leg", 48, 32),
    ("Polytan_Body", 64, 56),
    ("Polytan_Head", 80, 80),
    ("Polytan_Right_Arm_Hud", 103, 46),
    ("Polytan_Right_Leg_Hud", 89, 23),
    ("Polytan_Left_Leg_Hud", 118, 48),
    ("Polytan_Left_Arm_Hud", 111, 30),
    ("Polytan_Body_Hud", 124, 30),
    ("Polytan_Head_Hud", 130, 30),
    ("Font_3", 256, 136),
)


def compile_pack(atlas, rects, textures, fonts):
    art = read_png(atlas, ATLAS_SIZE)
    names = [
        x.strip()
        for x in textures.read_text(encoding="utf-8")
        .split("{", 1)[1]
        .split("}", 1)[0]
        .rstrip(",")
        .split(",")
    ]
    rows = json.loads(rects.read_text(encoding="utf-8"))
    glyph = json.loads(fonts.read_text(encoding="utf-8"))[1]["glyphs"]
    if len(names) != len(rows) or len(set(names)) != len(names):
        raise ValueError("invalid atlas mapping")
    head = bytearray(struct.pack("<4sHH", b"LVP1", 16, 0))
    pix = bytearray()
    for i, (name, w, h) in enumerate(SPRITES):
        r = rows[names.index(name)]
        x, y, rw, rh = (r[k] for k in ("x", "y", "w", "h"))
        if (w, h) != (rw, rh) or min(x, y) < 0 or x + w > 2048 or y + h > 2048:
            raise ValueError("bad rect " + name)
        head.extend(struct.pack("<HHHHI", i, w, h, 0, 8 + 16 * 12 + len(pix)))
        pix.extend(art.crop((x, y, x + w, y + h)).tobytes())
    for c in range(32, 127):
        g = [0, 0, 8, 8, 4] if c == 32 else glyph.get(chr(c), [0] * 5)
        if not g or not any(g):
            g = [0] * 5
        if len(g) != 5 or min(g) < 0 or g[0] + g[2] > 256 or g[1] + g[3] > 136:
            raise ValueError("bad glyph")
        pix.extend(struct.pack("<5H", *g))
    return bytes(head + pix)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for n in ["atlas", "rects", "textures", "fonts", "output"]:
        p.add_argument("--" + n, type=Path, required=True)
    a = p.parse_args()
    b = compile_pack(a.atlas, a.rects, a.textures, a.fonts)
    with a.output.open("xb") as f:
        f.write(b)
    print(len(b), hashlib.sha256(b).hexdigest())
