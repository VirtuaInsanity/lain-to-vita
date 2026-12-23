#!/usr/bin/env python3
"""LVC3 -> fully verified, seek-bounded, lossless LVC4 (RGB24, key interval 15)."""

import argparse, ctypes, hashlib, json, struct, tempfile
from pathlib import Path
import numpy as np
from pack_lvc3 import load_lz4

KEY = 15


class Codec:
    def __init__(self, hc=None):
        self.lib = load_lz4()
        self.hc = hc
        self.lib.LZ4_compressBound.argtypes = [ctypes.c_int]
        self.lib.LZ4_compressBound.restype = ctypes.c_int
        self.lib.LZ4_compress_default.argtypes = [
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_int,
            ctypes.c_int,
        ]
        self.lib.LZ4_compress_default.restype = ctypes.c_int
        self.lib.LZ4_decompress_safe.argtypes = [
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_int,
            ctypes.c_int,
        ]
        self.lib.LZ4_decompress_safe.restype = ctypes.c_int
        if hc:
            self.lib.LZ4_compress_HC.argtypes = [
                ctypes.c_void_p,
                ctypes.c_void_p,
                ctypes.c_int,
                ctypes.c_int,
                ctypes.c_int,
            ]
            self.lib.LZ4_compress_HC.restype = ctypes.c_int

    def encode(self, data):
        cap = self.lib.LZ4_compressBound(len(data))
        out = ctypes.create_string_buffer(cap)
        n = (
            self.lib.LZ4_compress_HC(data, out, len(data), cap, self.hc)
            if self.hc
            else self.lib.LZ4_compress_default(data, out, len(data), cap)
        )
        if n <= 0:
            raise ValueError("compression error")
        return out.raw[:n]

    def decode(self, data, size):
        if not data:
            raise ValueError("empty LZ4 payload")
        out = ctypes.create_string_buffer(size)
        if self.lib.LZ4_decompress_safe(data, out, len(data), size) != size:
            raise ValueError("invalid LZ4 payload")
        return out.raw


def array(data, w, h):
    return np.frombuffer(data, dtype=np.uint8).reshape(h, w, 3)


def planar(a):
    return a.transpose(2, 0, 1).tobytes()


def unplanar(data, w, h):
    return np.frombuffer(data, dtype=np.uint8).reshape(3, h, w).transpose(1, 2, 0)


def candidates(cur, prev, w, h, key):
    a = array(cur, w, h)
    yield 1, cur
    yield 4, planar(a)
    horiz = a.copy()
    horiz[:, 1:] = a[:, 1:] - a[:, :-1]
    yield 5, planar(horiz)
    if not key:
        b = array(prev, w, h)
        delta = a - b
        yield 2, (a ^ b).tobytes()
        yield 3, delta.tobytes()
        yield 6, planar(delta)


def reconstruct(mode, payload, prev, w, h, codec, key, version):
    size = w * h * 3
    if mode == 0:
        if len(payload) != size:
            raise ValueError("raw block size")
        return payload
    if mode not in (1, 2, 3, 4, 5, 6) or version == 3 and mode != 1 or key and mode in (2, 3, 6):
        raise ValueError("invalid block mode")
    raw = codec.decode(payload, size)
    if mode == 1:
        return raw
    if mode == 2:
        return (array(raw, w, h) ^ array(prev, w, h)).tobytes()
    if mode == 3:
        return (array(raw, w, h) + array(prev, w, h)).tobytes()
    a = unplanar(raw, w, h)
    if mode == 5:
        a = np.cumsum(a, axis=1, dtype=np.uint8)
    if mode == 6:
        a = a + array(prev, w, h)
    return a.tobytes()


def info(f):
    header = f.read(24)
    if len(header) != 24:
        raise ValueError("short header")
    magic, w, h, rate, den, n, flags = struct.unpack("<4sHHIIII", header)
    if (
        magic not in (b"LVC3", b"LVC4")
        or flags != (KEY if magic == b"LVC4" else 0)
        or not (
            1 <= w <= 320
            and 1 <= h <= 240
            and 1 <= den <= 100000
            and 0 < rate <= 60 * den
            and 1 <= n <= 12000
        )
    ):
        raise ValueError("invalid clip header")
    tab = f.read(4 * (n + 1))
    if len(tab) != 4 * (n + 1):
        raise ValueError("truncated offsets")
    offsets = struct.unpack(f"<{n+1}I", tab)
    f.seek(0, 2)
    if (
        offsets[0] != 24 + 4 * (n + 1)
        or offsets[-1] != f.tell()
        or offsets[-1] > 2147483647
        or any(not 1 <= b - a <= w * h * 3 + 1 for a, b in zip(offsets, offsets[1:]))
    ):
        raise ValueError("invalid offset table")
    return magic[-1] - 48, w, h, rate, den, n, offsets


def frames(f, codec):
    ver, w, h, rate, den, n, offsets = info(f)
    prev = None
    for i in range(n):
        f.seek(offsets[i])
        block = f.read(offsets[i + 1] - offsets[i])
        if len(block) != offsets[i + 1] - offsets[i]:
            raise ValueError("truncated block")
        prev = reconstruct(block[0], block[1:], prev, w, h, codec, i % KEY == 0, ver)
        yield prev


def convert(source, destination, hc=None):
    if (
        destination.exists()
        or destination.is_symlink()
        or source.resolve() == destination.resolve()
    ):
        raise ValueError("refuse overwrite")
    codec = Codec(hc)
    tmp = None
    digest = hashlib.sha256()
    counts = [0] * 7
    try:
        with source.open("rb") as f:
            ver, w, h, rate, den, n, _ = info(f)
            if ver != 3:
                raise ValueError("source must be LVC3")
            f.seek(0)
            with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as out:
                tmp = Path(out.name)
                out.write(struct.pack("<4sHHIIII", b"LVC4", w, h, rate, den, n, KEY))
                out.write(bytes(4 * (n + 1)))
                offsets = []
                prev = None
                for i, cur in enumerate(frames(f, codec)):
                    digest.update(cur)
                    key = i % KEY == 0
                    best = bytes([0]) + cur
                    for mode, payload in candidates(cur, prev, w, h, key):
                        packed = codec.encode(payload)
                        if len(packed) + 1 < len(best):
                            best = bytes([mode]) + packed
                    if reconstruct(best[0], best[1:], prev, w, h, codec, key, 4) != cur:
                        raise ValueError("candidate verification failed")
                    counts[best[0]] += 1
                    offsets.append(out.tell())
                    out.write(best)
                    prev = cur
                if len(offsets) != n:
                    raise ValueError("missing source frames")
                offsets.append(out.tell())
                out.seek(24)
                out.write(struct.pack(f"<{n+1}I", *offsets))
        verified = hashlib.sha256()
        count = 0
        # Independently read staged file and original again, compare every frame.
        with source.open("rb") as sf, tmp.open("rb") as tf:
            if info(sf)[1:6] != info(tf)[1:6]:
                raise ValueError("frame metadata differs")
            sf.seek(0)
            tf.seek(0)
            for old, new in zip(frames(sf, codec), frames(tf, codec)):
                if old != new:
                    raise ValueError("full staged byte verification failed")
                verified.update(new)
                count += 1
        if count != n or verified.digest() != digest.digest():
            raise ValueError("frame SHA or count mismatch")
        # Atomic no-overwrite publication (same filesystem).
        destination.hardlink_to(tmp)
        tmp.unlink()
        tmp = None
        result = dict(
            frames=n,
            sha256=digest.hexdigest(),
            source_bytes=source.stat().st_size,
            output_bytes=destination.stat().st_size,
            modes=counts,
            hc=hc,
            key_interval=KEY,
        )
        print(json.dumps(result), flush=True)
        return result
    finally:
        if tmp is not None:
            tmp.unlink(missing_ok=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("destination", type=Path)
    p.add_argument("--hc", type=int, choices=(3, 9))
    a = p.parse_args()
    try:
        convert(a.source, a.destination, a.hc)
    except (OSError, ValueError) as e:
        p.error(str(e))
