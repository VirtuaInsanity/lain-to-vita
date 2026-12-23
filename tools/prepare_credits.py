#!/usr/bin/env python3
"""Pack authentic original PS1 cue table and already extracted 24-bit NO DATA TIM.
Inputs must come from the user's authorized original disc, not a generated picture.
No copyrighted input is included in this tool.
"""

import argparse, hashlib, struct
from pathlib import Path

CUE_ADDRESS = 0x80073270
IDS = tuple(x for x in range(1001, 1059) if x != 1029)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def extract_cues(exe):
    if len(exe) < 0x800 or exe[:8] != b"PS-X EXE":
        raise ValueError("not a PS-X EXE")
    addr, size = struct.unpack_from("<II", exe, 0x18)
    pos = 0x800 + CUE_ADDRESS - addr
    if addr != 0x80010000 or pos < 0x800 or pos + 344 > 0x800 + size or 0x800 + size > len(exe):
        raise ValueError("cue table outside original image")
    return [struct.unpack_from("<xxhh", exe, pos + 6 * i) for i in range(57)]


def extract_tim(raw):
    # In original ending_movie_play the decompressed SITEB file has a 16-byte prefix.
    if raw[:4] != b"\x10\0\0\0" and raw[16:20] == b"\x10\0\0\0":
        raw = raw[16:]
    if len(raw) < 20:
        raise ValueError("short TIM")
    magic, flags, block, x, y, w, h = struct.unpack_from("<III4H", raw)
    if (
        magic != 16
        or flags != 3
        or (w, h) != (480, 240)
        or block != 12 + 320 * 240 * 3
        or len(raw) != 8 + block
    ):
        raise ValueError("expected exactly one PS1 320x240 RGB24 TIM")
    return raw[20:]


def build(exe, tim):
    cues = extract_cues(exe)
    rgb = extract_tim(tim)
    return (
        b"LVE1"
        + struct.pack("<HH", 57, 0)
        + b"".join(struct.pack("<Hhh", id, a, b) for id, (a, b) in zip(IDS, cues))
        + rgb
    )


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for n in ["exe", "tim", "output"]:
        p.add_argument("--" + n, type=Path, required=True)
    p.add_argument("--expected-exe-sha256", required=True)
    p.add_argument("--expected-tim-sha256", required=True)
    a = p.parse_args()
    e = a.exe.read_bytes()
    t = a.tim.read_bytes()
    if sha(e) != a.expected_exe_sha256.lower() or sha(t) != a.expected_tim_sha256.lower():
        p.error("local source SHA256 mismatch")
    b = build(e, t)
    with a.output.open("xb") as f:
        f.write(b)
    print(len(b), sha(b))
