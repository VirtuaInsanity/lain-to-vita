"""Extract authentic original About TIM records locally. No original assets bundled."""

import argparse, hashlib, struct
from pathlib import Path
from import_psx_archive import image_read, napk
from prepare_psx_special_art import EXE_SHA, BIN_SHA, tim_end


def pack(exe, bank):
    if hashlib.sha256(exe).hexdigest() != EXE_SHA or hashlib.sha256(bank).hexdigest() != BIN_SHA:
        raise ValueError("verified original EXE/BIN.BIN required")
    records = []
    for i, (w, h) in zip(range(15, 20), ((80, 512), (80, 512), (80, 512), (2, 240), (64, 64))):
        sec, size = struct.unpack("<II", image_read(exe, 0x80098EE8 + i * 8, 8))
        at = sec * 2048
        if not 0 <= at < at + size <= len(bank):
            raise ValueError("invalid record extent")
        r = napk(bank[at : at + size], 2 * 1024 * 1024)
        if tim_end(r) != len(r) or struct.unpack_from("<I", r, 4)[0] != 8:
            raise ValueError("expected exact 4bpp TIM")
        n, x, y, cw, ch = struct.unpack_from("<I4H", r, 8)
        n2, x2, y2, w2, h2 = struct.unpack_from("<I4H", r, 8 + n)
        if (cw, ch, w2, h2) != (16, 1, w, h) or n != 44 or n2 != 12 + 2 * w * h:
            raise ValueError("unexpected TIM dimensions")
        records.append(r[20:52] + r[64:])
    # Only the final uploaded strip CLUT (record 0x0f) applies to every strip.
    return (
        b"LVB1" + records[0][:32] + b"".join(x[32:] for x in records[:3]) + records[3] + records[4]
    )


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("exe", type=Path)
    p.add_argument("bank", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    data = pack(a.exe.read_bytes(), a.bank.read_bytes())
    with a.output.open("xb") as f:
        f.write(data)
    print(len(data), hashlib.sha256(data).hexdigest())
