#!/usr/bin/env python3
"""Compile private original menu/font TIM + executable tables into runtime pack.
No embedded pixels, no downloaded data. Run with the user's verified disc files.
"""

import argparse, hashlib, struct
from pathlib import Path
from import_psx_archive import image_read, napk

EXE_SHA = "33e8e8f8ae7eea1a94d392dc851f639090633bcfb037de164ac5c3a39ef02f95"
BIN_SHA = "a82fa6d8b97271ac6bb6b44ed3c6c730c3fb30622a0db8f703ada8d1fa4fd132"


def sha(b):
    return hashlib.sha256(b).hexdigest()


def read_tim(raw, width, height, pals):
    if raw[:8] != struct.pack("<II", 16, 8):
        raise ValueError("not 4bpp paletted TIM")
    n, x, y, w, h = struct.unpack_from("<I4H", raw, 8)
    if (x, y, w, h, n) != (0, 480, 16, pals, 12 + 32 * pals):
        raise ValueError("CLUT mismatch")
    i = 8 + n
    size, x, y, w, h = struct.unpack_from("<I4H", raw, i)
    if (x, y, w, h, size) != (
        768,
        0,
        width // 4,
        height,
        12 + width * height // 2,
    ) or i + size != len(raw):
        raise ValueError("TIM pixel extent mismatch")
    return raw[20:i], raw[i + 12 :]


def build(exe, bin_data):
    if sha(exe) != EXE_SHA or sha(bin_data) != BIN_SHA:
        raise ValueError("verified source hashes required")

    def record(i):
        a, n = struct.unpack("<II", image_read(exe, 0x80098EE8 + i * 8, 8))
        raw = bin_data[a * 2048 : a * 2048 + n]
        if len(raw) != n:
            raise ValueError("bad BIN extent")
        return napk(raw) if i == 2 else raw

    menu, font = record(2), record(1)
    if sha(menu) != "ebc6eaf4f4a2a2613909126d1485ed84ce999921113eccd6be3e317e7717e009":
        raise ValueError("menu TIM mismatch")
    if sha(font) != "3ce4c127822e54659529ba4ebb22929e59d80be86d10817313f2164a56a561b5":
        raise ValueError("font TIM mismatch")
    mp, mt = read_tim(menu, 248, 48, 2)
    fp, ft = read_tim(font, 256, 136, 4)
    tables = (
        image_read(exe, 0x80073710, 49)
        + image_read(exe, 0x80073744, 98)
        + image_read(exe, 0x80073800, 20)
        + image_read(exe, 0x80073814, 49)
        + image_read(exe, 0x800733E8, 256)
        + image_read(exe, 0x800734E8, 256)
    )
    return b"LVMN" + mp + mt + fp + ft + tables


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("exe", "bin", "out"):
        p.add_argument(name, type=Path)
    a = p.parse_args()
    b = build(a.exe.read_bytes(), a.bin.read_bytes())
    with a.out.open("xb") as f:
        f.write(b)
    print(len(b), sha(b))


if __name__ == "__main__":
    main()
