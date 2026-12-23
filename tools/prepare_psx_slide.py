"""Decode original TIM palette/image; local NAPK archive only, no assets included."""

import struct, argparse, hashlib
from pathlib import Path
from PIL import Image
from import_psx_archive import *


def rgb555(v):
    return ((v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3)


def tim_image(raw, clut_index=0):
    if len(raw) < 20 or struct.unpack_from("<I", raw)[0] != 16:
        raise ValueError("not TIM")
    flags = struct.unpack_from("<I", raw, 4)[0]
    mode = flags & 7
    if flags & ~15 or mode > 3:
        raise ValueError("bad mode")
    at = 8
    palette = None
    if flags & 8:
        n, x, y, w, h = struct.unpack_from("<I4H", raw, at)
        if not w or not h or n != 12 + 2 * w * h or at + n > len(raw) or not 0 <= clut_index < h:
            raise ValueError("bad CLUT")
        palette = [
            rgb555(v) for v in struct.unpack_from("<" + "H" * w, raw, at + 12 + clut_index * w * 2)
        ]
        at += n
    n, x, y, w, h = struct.unpack_from("<I4H", raw, at)
    pixels = raw[at + 12 :]
    if not w or not h or n != 12 + w * h * 2 or at + n != len(raw):
        raise ValueError("bad image")
    if mode < 2:
        if palette is None or len(palette) < (16 if mode == 0 else 256):
            raise ValueError("missing palette")
        indices = [i for b in pixels for i in (b & 15, b >> 4)] if mode == 0 else pixels
        rgb = bytes(c for i in indices for c in palette[i])
        width = w * (4 if mode == 0 else 2)
    elif mode == 2:
        rgb = bytes(c for v in struct.unpack("<" + "H" * (w * h), pixels) for c in rgb555(v))
        width = w
    else:
        if w * 2 % 3:
            raise ValueError("unsupported padded RGB24 row")
        rgb = pixels
        width = w * 2 // 3
    return Image.frombytes("RGB", (width, h), rgb)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for n in ("exe", "siteb", "output"):
        p.add_argument("--" + n, type=Path, required=True)
    p.add_argument("--index", type=int, required=True)
    a = p.parse_args()
    r = record(a.exe.read_bytes(), a.siteb.read_bytes(), SITE_B_TABLE, a.index, 558)
    im = tim_image(napk(r) if r[:4] == b"napk" else r)
    with a.output.open("xb") as f:
        im.save(f, format="PNG")
    print(a.index, im.size, hashlib.sha256(im.tobytes()).hexdigest())
