"""Build private LVV2 raw original name PCM bank; no invented phonemes."""

import argparse, hashlib, re, struct
from pathlib import Path
from import_psx_archive import *
from prepare_dialogue import pcm


def build(exe, bin_, voice, first, last):
    env = struct.unpack("<6f", image_read(exe, VOICE_ENV, 24))
    if env != (0.0, 5000.0, 0.0, 15000.0, 0.0, 5000.0):
        raise ValueError("unknown original voice envelope")
    names = napk(record(exe, bin_, BIN_TABLE, 0x14, 64)).split(b"\r\n")
    if names[-1] != b"":
        raise ValueError("original voice table must end CRLF")
    names = names[:-1]
    if len(names) != 639 or len(set(names)) != 639:
        raise ValueError("expected full original voice directory")
    head = bytearray(struct.pack("<4sHHII", b"LVV2", 639, 0x85F, len(first) // 2, len(last) // 2))
    payload = bytearray(first + last)
    for i, name in enumerate(names):
        if not re.fullmatch(rb"[A-Z#_-]{1,7}\.WAV", name):
            raise ValueError("invalid original key")
        raw = record(exe, voice, VOICE_TABLE, i, 639)
        if len(raw) % 2 or len(raw) > 2880000:
            raise ValueError("invalid raw PCM entry")
        head.extend(struct.pack("<8sII", name[:-4], 16 + 639 * 16 + len(payload), len(raw) // 2))
        payload.extend(raw)
    return bytes(head + payload)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for n in ("exe", "bin", "voice", "first", "last", "output"):
        p.add_argument("--" + n, type=Path, required=True)
    a = p.parse_args()
    b = build(
        a.exe.read_bytes(), a.bin.read_bytes(), a.voice.read_bytes(), pcm(a.first), pcm(a.last)
    )
    with a.output.open("xb") as f:
        f.write(b)
    print("639/639 original raw PCM entries", len(b), hashlib.sha256(b).hexdigest())
