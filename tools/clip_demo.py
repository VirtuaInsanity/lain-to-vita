#!/usr/bin/env python3
"""Generate the original eight-second signal-window animation."""

from math import sin, cos, hypot, atan2
from pathlib import Path
from struct import pack_into
from clip_convert import W, H, FPS, SIZE, header


def generate(path):
    n = 8 * FPS
    with path.open("wb") as out:
        out.write(header(n))
        for k in range(n):
            t = k / FPS
            frame = bytearray(SIZE)
            for y in range(H):
                for x in range(W):
                    dx, dy = x - W / 2, y - H / 2
                    d = hypot(dx, dy)
                    a = atan2(dy, dx)
                    grid = 3 if x % 16 == 0 or y % 15 == 0 else 0
                    glow = max(0, 1 - abs(d - 24 - 3 * sin(t * 2)) / 3)
                    beam = (0.5 + 0.5 * cos(a - 1.9 * t)) ** 14 if 9 < d < 34 else 0
                    trace = (
                        1
                        if abs(dy - 8 * sin(dx * 0.18 - t * 5) * max(0, 1 - abs(dx) / 62)) < 0.8
                        else 0
                    )
                    grit = ((x * 11 + y * 17 + k * 13) ^ (x * y)) & 3
                    r = int(1 + glow * 5 + beam * 8 + trace * 4)
                    g = int(4 + grit + grid + glow * 31 + beam * 12 + trace * 13)
                    b = int(5 + grit + grid + glow * 12 + beam * 5 + trace * 5)
                    pack_into("<H", frame, (y * W + x) * 2, r << 11 | g << 5 | b)
            out.write(frame)


if __name__ == "__main__":
    generate(Path(__file__).resolve().parents[1] / "data/video/window.lvc")
