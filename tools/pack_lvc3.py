#!/usr/bin/env python3
"""Lossless independently seekable LVC3 blocks from LVC2 RGB24; original cadence and pixels intact."""

import argparse, ctypes, ctypes.util, os, struct, tempfile
from pathlib import Path


def load_lz4():
    explicit = os.environ.get("LV_LZ4_LIBRARY")
    if explicit:
        p = Path(explicit)
        if not p.is_absolute() or not p.is_file():
            raise ValueError("LV_LZ4_LIBRARY must be an existing absolute local file path")
        p = p.resolve()
        if os.name == "nt":
            with os.add_dll_directory(str(p.parent)):
                return ctypes.CDLL(str(p))
        return ctypes.CDLL(str(p))
    name = ctypes.util.find_library("lz4")
    if not name:
        raise ValueError(
            "host liblz4 is required (or set LV_LZ4_LIBRARY to its absolute local path)"
        )
    return ctypes.CDLL(name)


def convert(source, destination):
    if destination.exists() or source.resolve() == destination.resolve():
        raise ValueError("refuse overwrite")
    lib = load_lz4()
    lib.LZ4_compressBound.argtypes = [ctypes.c_int]
    lib.LZ4_compressBound.restype = ctypes.c_int
    lib.LZ4_compress_default.argtypes = [
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_int,
        ctypes.c_int,
    ]
    lib.LZ4_compress_default.restype = ctypes.c_int
    with source.open("rb") as f:
        h = f.read(20)
        if len(h) != 20:
            raise ValueError("short LVC2")
        magic, w, h, rate, den, n = struct.unpack("<4sHHIII", h)
        size = w * h * 3
        if (
            magic != b"LVC2"
            or not 1 <= w <= 320
            or not 1 <= h <= 240
            or not 1 <= n <= 12000
            or not 1 <= den <= 100000
            or not 0 < rate <= 60 * den
        ):
            raise ValueError("not supported LVC2")
        if source.stat().st_size != 20 + size * n:
            raise ValueError("truncated original clip")
        tmp = None
        try:
            with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as out:
                tmp = Path(out.name)
                out.write(struct.pack("<4sHHIIII", b"LVC3", w, h, rate, den, n, 0))
                out.write(bytes(4 * (n + 1)))
                offsets = []
                buf = ctypes.create_string_buffer(lib.LZ4_compressBound(size))
                for i in range(n):
                    b = f.read(size)
                    if len(b) != size:
                        raise ValueError("short source frame")
                    offsets.append(out.tell())
                    length = lib.LZ4_compress_default(b, buf, size, len(buf))
                    out.write(b"\1" + buf.raw[:length] if 0 < length < size else b"\0" + b)
                offsets.append(out.tell())
                out.seek(24)
                out.write(struct.pack("<" + "I" * len(offsets), *offsets))
            tmp.replace(destination)
            tmp = None
        finally:
            if tmp is not None:
                tmp.unlink(missing_ok=True)
    print(destination.stat().st_size, source.stat().st_size)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("destination", type=Path)
    a = p.parse_args()
    convert(a.source, a.destination)
