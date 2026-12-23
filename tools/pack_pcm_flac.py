#!/usr/bin/env python3
"""Create lossless local FLAC candidates; exact PCM16 hash verification, no input overwrite."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import threading
import wave


def sha_file(p):
    h = hashlib.sha256()
    with p.open("rb") as f:
        for b in iter(lambda: f.read(1024 * 1024), b""):
            h.update(b)
    return h.hexdigest()


def wave_pcm(path):
    with wave.open(str(path), "rb") as f:
        ch, rate, n = f.getnchannels(), f.getframerate(), f.getnframes()
        if (
            ch not in (1, 2)
            or rate not in (44100, 48000)
            or f.getsampwidth() != 2
            or not 0 < n <= 172800000
        ):
            raise ValueError("unsupported native PCM WAV")
        h = hashlib.sha256()
        actual = 0
        while b := f.readframes(65536):
            h.update(b)
            actual += len(b)
        if actual != n * ch * 2:
            raise ValueError("truncated WAV payload")
    return {"rate": rate, "channels": ch, "frames": n, "pcm_sha256": h.hexdigest()}


def flac_shape(path):
    with path.open("rb") as f:
        h = f.read(42)
        if len(h) != 42 or h[:4] != b"fLaC" or h[4] & 127 or int.from_bytes(h[5:8], "big") != 34:
            raise ValueError("invalid native FLAC streaminfo")
        p = h[8:]
        low, high = struct.unpack_from(">HH", p)
        packed = int.from_bytes(p[10:18], "big")
        rate = packed >> 44
        ch = ((packed >> 41) & 7) + 1
        bits = ((packed >> 36) & 31) + 1
        frames = packed & 0xFFFFFFFFF
        if (
            not 16 <= low <= high <= 16384
            or rate not in (44100, 48000)
            or ch not in (1, 2)
            or bits != 16
            or not 0 < frames <= 172800000
        ):
            raise ValueError("FLAC shape outside native bound")
        last = h[4] & 128
        at = 42
        blocks = 1
        size = path.stat().st_size
        while not last:
            hdr = f.read(4)
            blocks += 1
            if len(hdr) != 4 or blocks > 64:
                raise ValueError("invalid FLAC metadata")
            last = hdr[0] & 128
            kind = hdr[0] & 127
            n = int.from_bytes(hdr[1:], "big")
            at += 4 + n
            if kind not in range(1, 7) or at > 1024 * 1024 or at >= size:
                raise ValueError("FLAC metadata outside native bounds")
            f.seek(n, 1)
        if at >= size:
            raise ValueError("missing FLAC audio frames")
    return {"rate": rate, "channels": ch, "frames": frames}


def verify_flac(path, *, scratch=None):
    shape = flac_shape(path)
    del scratch  # deprecated compatibility argument; verification now streams without raw scratch
    need = shape["frames"] * shape["channels"] * 2
    h = hashlib.sha256()
    actual = 0
    cmd = [
        "ffmpeg",
        "-v",
        "error",
        "-xerror",
        "-nostdin",
        "-threads",
        "1",
        "-protocol_whitelist",
        "file,pipe",
        "-i",
        str(path),
        "-map",
        "0:a:0",
        "-c:a",
        "pcm_s16le",
        "-f",
        "s16le",
        "pipe:1",
    ]
    with subprocess.Popen(cmd, stdout=subprocess.PIPE) as process:
        timed_out = threading.Event()

        def expire():
            timed_out.set()
            if process.poll() is None:
                process.kill()

        timer = threading.Timer(600, expire)
        timer.daemon = True
        timer.start()
        try:
            for b in iter(lambda: process.stdout.read(65536), b""):
                actual += len(b)
                if actual > need:
                    raise ValueError("FLAC independent decoder exceeded expected PCM size")
                h.update(b)
            status = process.wait()
            if timed_out.is_set():
                raise subprocess.TimeoutExpired(cmd, 600)
            if status:
                raise subprocess.CalledProcessError(status, cmd)
        finally:
            timer.cancel()
            if process.poll() is None:
                process.kill()
    if actual != need:
        raise ValueError("FLAC independent PCM size mismatch")
    return {**shape, "pcm_sha256": h.hexdigest()}


def convert(source, destination, *, level=8):
    source, destination = Path(source), Path(destination)
    if (
        not source.is_file()
        or source.is_symlink()
        or destination.exists()
        or destination.is_symlink()
    ):
        raise ValueError("source must be regular WAV and output new FLAC")
    if (
        source.suffix.lower() != ".wav"
        or destination.suffix.lower() != ".flac"
        or not 0 <= level <= 8
    ):
        raise ValueError("expected WAV source, FLAC destination and level 0..8")
    expected = wave_pcm(source)
    source_hash = sha_file(source)
    need = expected["frames"] * expected["channels"] * 2
    if shutil.disk_usage(destination.parent).free < 2 * need + 32 * 1024 * 1024:
        raise ValueError("insufficient candidate scratch space")
    with tempfile.TemporaryDirectory(prefix="flac-candidate-", dir=destination.parent) as temp:
        out = Path(temp) / "audio.flac"
        subprocess.run(
            [
                "ffmpeg",
                "-v",
                "error",
                "-xerror",
                "-nostdin",
                "-threads",
                "1",
                "-protocol_whitelist",
                "file,pipe",
                "-i",
                str(source),
                "-map",
                "0:a:0",
                "-c:a",
                "flac",
                "-sample_fmt",
                "s16",
                "-compression_level",
                str(level),
                "-map_metadata",
                "-1",
                "-fflags",
                "+bitexact",
                "-flags:a",
                "+bitexact",
                str(out),
            ],
            check=True,
            timeout=600,
        )
        observed = verify_flac(out)
        if observed != expected or sha_file(source) != source_hash:
            raise ValueError("lossless verification or immutable input check failed")
        if destination.exists() or destination.is_symlink():
            raise ValueError("refuse overwrite")
        size = out.stat().st_size
        source_size = source.stat().st_size
        info = {
            **observed,
            "source_wav_sha256": source_hash,
            "source_bytes": source_size,
            "flac_bytes": size,
            "flac_sha256": sha_file(out),
            "savings_bytes": source_size - size,
        }
        if size >= source_size:
            return {**info, "status": "kept_wav_no_gain"}
        out.rename(destination)
        return {**info, "status": "converted"}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("destination", type=Path)
    p.add_argument("--level", type=int, default=8)
    a = p.parse_args()
    try:
        print(json.dumps(convert(a.source, a.destination, level=a.level), sort_keys=True))
    except (OSError, ValueError, subprocess.SubprocessError, wave.Error) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    main()
