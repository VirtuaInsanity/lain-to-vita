"""Read bounded original PS-X executable archive indices and decompress local NAPK records."""

import struct, hashlib, argparse
from pathlib import Path

SITE_B_TABLE = 0x8009BD10
VOICE_TABLE = 0x80099068
BIN_TABLE = 0x80098EE8
VOICE_ENV = 0x8009D1FC


def image_read(exe, address, size):
    if len(exe) < 2048 or exe[:8] != b"PS-X EXE":
        raise ValueError("not a PS-X EXE")
    start, length = struct.unpack_from("<II", exe, 0x18)
    off = address - start
    if off < 0 or off + size > length or 2048 + length > len(exe):
        raise ValueError("original EXE address outside text area")
    return exe[2048 + off : 2048 + off + size]


def record(exe, archive, table, index, count):
    if not 0 <= index < count:
        raise ValueError("archive record out of bounds")
    sector, size = struct.unpack("<II", image_read(exe, table + index * 8, 8))
    offset = sector * 2048
    if not size or offset + size > len(archive):
        raise ValueError("archive record exceeds original file")
    return archive[offset : offset + size]


def napk(data, limit=64 * 1024 * 1024):
    if len(data) < 8 or data[:4] != b"napk":
        raise ValueError("expected original NAPK")
    n = struct.unpack_from("<I", data, 4)[0]
    if not 0 < n <= limit:
        raise ValueError("invalid decompressed length")
    out = bytearray()
    p = 8
    while len(out) < n:
        if p >= len(data):
            raise ValueError("truncated NAPK")
        f = data[p]
        p += 1
        for bit in range(8):
            if len(out) >= n:
                break
            if f & (128 >> bit):
                if p + 2 > len(data):
                    raise ValueError("truncated match")
                d, k = data[p] + 1, data[p + 1] + 3
                p += 2
                if d > len(out) or len(out) + k > n:
                    raise ValueError("invalid match bounds")
                for _ in range(k):
                    out.append(out[-d])
            else:
                if p >= len(data):
                    raise ValueError("truncated literal")
                out.append(data[p])
                p += 1
    return bytes(out)


def credits_from_disc(exe, siteb):
    from prepare_credits import build, extract_tim, IDS

    nodes = image_read(exe, 0x80073F98, 716 * 40)
    names = [
        nodes[i : i + 8].split(b"\0", 1)[0].decode("ascii")
        for i in range(0, len(nodes), 40)
        if (struct.unpack_from("<I", nodes, i + 32)[0] >> 20) & 15 == 4
    ]
    if names != [f"Dc{x:04}" for x in IDS]:
        raise ValueError("original node table does not match credit cue order")
    raw = napk(record(exe, siteb, SITE_B_TABLE, 0x22A, 558))
    extract_tim(raw)
    return raw, build(exe, raw)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for n in ["exe", "siteb", "output"]:
        p.add_argument("--" + n, type=Path, required=True)
    p.add_argument("--tim", type=Path)
    a = p.parse_args()
    raw, b = credits_from_disc(a.exe.read_bytes(), a.siteb.read_bytes())
    with a.output.open("xb") as f:
        f.write(b)
    if a.tim:
        with a.tim.open("xb") as f:
            f.write(raw)
    print(
        "original TIM",
        len(raw),
        hashlib.sha256(raw).hexdigest(),
        "native LVE",
        len(b),
        hashlib.sha256(b).hexdigest(),
    )
