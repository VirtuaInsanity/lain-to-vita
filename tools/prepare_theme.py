#!/usr/bin/env python3
"""Convert authorized local lain_theme.mp4 to PCM16 stereo 48kHz for Vita BGM."""

import argparse, hashlib, json, subprocess, tempfile, wave
from pathlib import Path


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    try:
        if a.output.exists() or a.output.is_symlink():
            raise ValueError("refusing to overwrite")
        if not a.source.is_file() or not 0 < a.source.stat().st_size <= 64 * 1024**2:
            raise ValueError("invalid source size")
        with tempfile.TemporaryDirectory(dir=a.output.parent) as td:
            out = Path(td) / "site_theme.wav"
            subprocess.run(
                [
                    "ffmpeg",
                    "-v",
                    "error",
                    "-nostdin",
                    "-xerror",
                    "-protocol_whitelist",
                    "file,pipe",
                    "-i",
                    str(a.source),
                    "-map",
                    "0:a:0",
                    "-vn",
                    "-ar",
                    "48000",
                    "-ac",
                    "2",
                    "-t",
                    "601",
                    "-c:a",
                    "pcm_s16le",
                    "-map_metadata",
                    "-1",
                    "-fflags",
                    "+bitexact",
                    "-flags:a",
                    "+bitexact",
                    str(out),
                ],
                check=True,
                timeout=90,
            )
            with wave.open(str(out), "rb") as w:
                if (
                    w.getframerate() != 48000
                    or w.getnchannels() != 2
                    or w.getsampwidth() != 2
                    or not 1 <= w.getnframes() <= 600 * 48000
                ):
                    raise ValueError("invalid converted BGM")
                frames = w.getnframes()
                got = 0
                while True:
                    data = w.readframes(16384)
                    if not data:
                        break
                    got += len(data)
                if got != frames * 4:
                    raise ValueError("truncated BGM")
            a.output.hardlink_to(out)
        print(
            json.dumps(
                dict(
                    frames=frames,
                    seconds=frames / 48000,
                    sha256=hashlib.sha256(a.source.read_bytes()).hexdigest(),
                )
            )
        )
    except (OSError, ValueError, subprocess.SubprocessError, wave.Error) as e:
        p.error(str(e))


if __name__ == "__main__":
    main()
