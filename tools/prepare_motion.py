#!/usr/bin/env python3
"""Private source-matched LAPK motion frames, cropped only by alpha bounding box."""

import argparse, hashlib, json, struct
from pathlib import Path
from PIL import Image
from compose_change import read_png

SOURCE_SHA256 = "6280c556eefc05a7e3e17646a513775f3e5883be26af1bf7eab8fbedb0a86238"
KINDS = (0, 1, 11, 12)
COUNTS = (36, 36, 47, 47)


def compile_motion(directory, animations, kinds=KINDS):
    raw = animations.read_bytes()
    if hashlib.sha256(raw).hexdigest() != SOURCE_SHA256:
        raise ValueError("not pinned lain_animations.json")
    source = json.loads(raw)
    seq = [source[k] for k in kinds]
    if kinds == KINDS and tuple(map(len, seq)) != COUNTS:
        raise ValueError("unexpected animation sequence lengths")
    ids = sorted({i for s in seq for i in s})
    index = {v: k for k, v in enumerate(ids)}
    atlas = {}
    groups = []
    pixels = bytearray()
    seqbytes = b"".join(
        struct.pack("<H", len(s)) + b"".join(struct.pack("<H", index[i]) for i in s) for s in seq
    )
    for i in ids:
        sheet, n = divmod(i, 25)
        x, y = n % 5 * 352, n // 5 * 367
        if sheet not in atlas:
            atlas[sheet] = read_png(directory / f"lain_frames_{sheet}.png", (2048, 2048))
        im = atlas[sheet].crop((x, y, x + 352, y + 367))
        bounds = im.getchannel("A").getbbox()
        if not bounds:
            raise ValueError(f"empty frame {i}")
        l, t, r, b = bounds
        piece = im.crop(bounds)
        offset = 8 + 16 * len(ids) + len(seqbytes) + len(pixels)
        groups.append(struct.pack("<6HI", i, l, t, r - l, b - t, 0, offset))
        pixels.extend(piece.tobytes())
    return (
        struct.pack("<4sHH", b"LVM1" if kinds == KINDS else b"LVI1", len(ids), len(kinds))
        + b"".join(groups)
        + seqbytes
        + pixels
    )


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("lapk_dir", type=Path)
    p.add_argument("animations", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument(
        "--idle-kind",
        type=int,
        choices=(23, 28, 4, 27, 26, 3, 25, 6, 2, 32, 31, 29, 22, 17, 18, 19, 20, 21, 5, 30),
    )
    a = p.parse_args()
    try:
        data = compile_motion(
            a.lapk_dir, a.animations, KINDS if a.idle_kind is None else (a.idle_kind,)
        )
        with a.output.open("xb") as f:
            f.write(data)
        print(
            json.dumps(
                dict(
                    bytes=len(data),
                    sha256=hashlib.sha256(data).hexdigest(),
                    unique=struct.unpack_from("<H", data, 4)[0],
                    counts=(
                        COUNTS
                        if a.idle_kind is None
                        else [len(json.loads(a.animations.read_bytes())[a.idle_kind])]
                    ),
                )
            )
        )
    except (OSError, ValueError, KeyError, IndexError, struct.error) as e:
        p.error(str(e))


if __name__ == "__main__":
    main()
