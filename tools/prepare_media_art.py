#!/usr/bin/env python3
"""Native media HUD original texture/mesh pack and optional authorized per-node slideshow/spectrum."""

import argparse, hashlib, json, struct, wave, math
from pathlib import Path
from PIL import Image
from compose_change import read_png, ATLAS_SIZE

SPRITES = (
    ("Font_1", 256, 136),
    ("Font_2", 256, 136),
    ("Font_3", 256, 136),
    ("Lof_Animation", 192, 23),
    ("Media_Progress_Bar_Container", 153, 15),
    ("Word_Background_Active", 132, 14),
    ("Word_Background_Inactive", 132, 14),
    ("Media_Node_Name_Container", 75, 15),
    ("Dark_Gray_Box", 24, 24),
    ("Light_Gray_Box", 24, 24),
    ("Audio_Orb_Orange", 12, 12),
    ("Audio_Orb_Yellow", 12, 12),
    *((f"Media_Progress_Bar_Indicator_{i}", 7, 7) for i in range(1, 7)),
)


def atlas_pack(atlas, rects, textures, fonts, model):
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
    if len(names) != len(rows) or len(set(names)) != len(names):
        raise ValueError("invalid atlas mapping")
    head = bytearray(struct.pack("<4sHH", b"LVA1", 18, 0))
    pix = bytearray()
    for i, (name, w, h) in enumerate(SPRITES):
        r = rows[names.index(name)]
        x, y, rw, rh = (r[k] for k in ("x", "y", "w", "h"))
        if (w, h) != (rw, rh) or min(x, y) < 0 or x + w > 2048 or y + h > 2048:
            raise ValueError("invalid original rect")
        head.extend(struct.pack("<HHHHI", i, w, h, 0, 8 + 18 * 12 + len(pix)))
        pix.extend(art.crop((x, y, x + w, y + h)).tobytes())
    meta = json.loads(fonts.read_text(encoding="utf-8"))
    for k in (0, 1):
        for cp in range(32, 127):
            g = meta[k]["glyphs"].get(chr(cp))
            g = [0, 0, 8, 8, 4] if cp == 32 else g
            if not g or not any(g):
                g = [0] * 5
            if len(g) != 5 or min(g) < 0 or g[0] + g[2] > 256 or g[1] + g[3] > 136:
                raise ValueError("glyph outside source atlas")
            pix.extend(struct.pack("<5H", *g))
    raw = model.read_bytes()
    if (
        hashlib.sha256(raw).hexdigest()
        != "32ece9bbc036d12a2e6fdd9194e679c0236464332af63af9401192cc2411b743"
    ):
        raise ValueError("unexpected source cut_cube.glb")
    n = struct.unpack_from("<I", raw, 12)[0]
    doc = json.loads(raw[20 : 20 + n])
    buf = raw[28 + n :]
    p = doc["meshes"][0]["primitives"][0]

    def accessor(i, fmt, count):
        a = doc["accessors"][i]
        v = doc["bufferViews"][a["bufferView"]]
        off = v.get("byteOffset", 0) + a.get("byteOffset", 0)
        s = struct.Struct(fmt)
        if a["count"] != count or v.get("byteStride", s.size) != s.size:
            raise ValueError("invalid mesh")
        return [s.unpack_from(buf, off + j * s.size) for j in range(count)]

    xyz = accessor(p["attributes"]["POSITION"], "<3f", 18)
    uv = accessor(p["attributes"]["TEXCOORD_0"], "<2f", 18)
    for v, t in zip(xyz, uv):
        if any(not math.isfinite(x) or abs(x) > 8 for x in (*v, *t)):
            raise ValueError("bad vertex")
        pix.extend(struct.pack("<5f", *v, *t))
    for (i,) in accessor(p["indices"], "<H", 24):
        if i >= 18:
            raise ValueError("bad index")
        pix.extend(struct.pack("<H", i))
    return bytes(head + pix)


def visual_pack(slides, wav):
    import numpy as np

    if len(slides) > 3:
        raise ValueError("at most three original slides")
    images = []
    for p in slides:
        with Image.open(p) as im:
            im.load()
            if not 1 <= im.width <= 512 or not 1 <= im.height <= 512:
                raise ValueError("invalid source image dimensions")
            images.append(im.convert("RGBA"))
    spectrum = bytearray()
    if wav:
        with wave.open(str(wav), "rb") as f:
            if f.getframerate() != 48000 or f.getsampwidth() != 2 or f.getnchannels() not in (1, 2):
                raise ValueError("expected native WAV")
            data = (
                np.frombuffer(f.readframes(f.getnframes()), dtype="<i2")
                .astype(np.float32)
                .reshape(-1, f.getnchannels())
                .mean(axis=1)
                / 32768
            )
        if len(data) > 48000 * 3600:
            raise ValueError("too long visualizer")
        count = (len(data) + 799) // 800
        window = np.blackman(2048)
        bins = np.arange(15) * 16
        previous = np.zeros(15)
        padded = np.pad(data, (1024, 1024))
        for i in range(count):
            x = padded[i * 800 : i * 800 + 2048]
            if len(x) < 2048:
                x = np.pad(x, (0, 2048 - len(x)))
            mag = np.abs(np.fft.rfft(x * window))[bins] / 2048
            previous = 0.8 * previous + 0.2 * mag
            db = 20 * np.log10(np.maximum(previous, 1e-12))
            spectrum.extend(np.clip((db + 100) * 255 / 70, 0, 255).astype(np.uint8).tobytes())
    else:
        count = 0
    head = bytearray(struct.pack("<4sHHI", b"LVB1", len(images), 60, count))
    pix = bytearray()
    for i, im in enumerate(images):
        head.extend(
            struct.pack("<HHHHI", i, im.width, im.height, 0, 12 + len(images) * 12 + len(pix))
        )
        pix.extend(im.tobytes())
    return bytes(head + pix + spectrum)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="mode", required=True)
    a = sub.add_parser("atlas")
    for n in ("atlas", "rects", "textures", "fonts", "model", "output"):
        a.add_argument("--" + n, type=Path, required=True)
    v = sub.add_parser("visual")
    v.add_argument("--slide", type=Path, action="append", default=[])
    v.add_argument("--wav", type=Path)
    v.add_argument("--output", type=Path, required=True)
    x = p.parse_args()
    b = (
        atlas_pack(x.atlas, x.rects, x.textures, x.fonts, x.model)
        if x.mode == "atlas"
        else visual_pack(x.slide, x.wav)
    )
    with x.output.open("xb") as f:
        f.write(b)
    print(len(b), hashlib.sha256(b).hexdigest())
