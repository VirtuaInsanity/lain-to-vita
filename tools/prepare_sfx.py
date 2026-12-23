#!/usr/bin/env python3
"""Import the authorized local lainTSX UI WAV files needed by the native port."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import wave

SFX_IDS = (0, 1, 6, 8, 13, 28, 29, 30, 32, 34)
MAX_INPUT = 20 * 1024**2
MAX_SECONDS = 15


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def import_sfx(public_sfx, assets, ids=SFX_IDS):
    root = public_sfx.resolve(strict=True)
    if not root.is_dir():
        raise ValueError("public/sfx must be a local directory")
    assets = assets.resolve(strict=True)
    target = assets / "sfx"
    if target.is_symlink():
        raise ValueError("asset sfx directory must not be a symlink")
    target.mkdir(exist_ok=True)
    result = {}
    for id_ in sorted(set(ids)):
        if id_ not in SFX_IDS:
            raise ValueError(f"unsupported SFX id: {id_}")
        name = f"snd_{id_}.wav"
        src = (root / name).resolve()
        out = target / name
        status = {}
        result[name] = status
        if src.parent != root or not src.is_file():
            status.update(status="skipped", reason="local file missing or outside source directory")
            continue
        if out.exists() or out.is_symlink():
            status.update(status="skipped", reason="output already exists")
            continue
        if not 0 < src.stat().st_size <= MAX_INPUT:
            status.update(status="failed", reason="input outside 20 MiB bound")
            continue
        try:
            source_sha = sha(src)
            with tempfile.TemporaryDirectory(dir=target) as tmp:
                staged = Path(tmp) / name
                subprocess.run(
                    [
                        "ffmpeg",
                        "-v",
                        "error",
                        "-xerror",
                        "-nostdin",
                        "-protocol_whitelist",
                        "file,pipe",
                        "-f",
                        "wav",
                        "-i",
                        str(src),
                        "-map",
                        "0:a:0",
                        "-vn",
                        "-sn",
                        "-dn",
                        "-ar",
                        "48000",
                        "-t",
                        str(MAX_SECONDS + 1),
                        "-c:a",
                        "pcm_s16le",
                        "-map_metadata",
                        "-1",
                        "-fflags",
                        "+bitexact",
                        "-flags:a",
                        "+bitexact",
                        "-f",
                        "wav",
                        str(staged),
                    ],
                    timeout=30,
                    check=True,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.PIPE,
                )
                with wave.open(str(staged), "rb") as pcm:
                    frames = pcm.getnframes()
                    channels = pcm.getnchannels()
                    if (
                        not 1 <= channels <= 2
                        or pcm.getframerate() != 48000
                        or pcm.getsampwidth() != 2
                        or not 1 <= frames <= 48000 * MAX_SECONDS
                        or len(pcm.readframes(frames)) != 2 * channels * frames
                    ):
                        raise ValueError("requires complete PCM16 48000 Hz mono/stereo ≤15 s")
                if sha(src) != source_sha:
                    raise ValueError("source changed during conversion")
                output_sha = sha(staged)
                out.hardlink_to(staged)
            status.update(
                status="converted",
                source_sha256=source_sha,
                output_sha256=output_sha,
                sample_rate=48000,
                channels=channels,
                frames=frames,
            )
        except (OSError, ValueError, wave.Error, subprocess.SubprocessError) as e:
            status.update(status="failed", reason=str(e))
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("public_sfx", type=Path)
    p.add_argument("asset_root", type=Path)
    p.add_argument("--id", type=int, choices=SFX_IDS, action="append")
    a = p.parse_args()
    try:
        result = import_sfx(a.public_sfx, a.asset_root, a.id or SFX_IDS)
        print(json.dumps(result, sort_keys=True))
    except (OSError, ValueError) as e:
        p.error(str(e))
    return int(any(r["status"] != "converted" for r in result.values()))


if __name__ == "__main__":
    raise SystemExit(main())
