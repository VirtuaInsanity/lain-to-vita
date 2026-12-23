#!/usr/bin/env python3
"""Convert checked direct original sound assets to native 48kHz PCM16; no overwrite."""

import argparse, hashlib, json, subprocess, wave
from pathlib import Path

EXPECTED = "b67af2c181fb5f31c3530f9143c9184210ea71bded83bf33b8d569c006004807"


def sha(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def convert(source, out):
    manifest = json.loads((source / "sound_manifest.json").read_text())
    if manifest["source_sha256"] != EXPECTED:
        raise ValueError("wrong original source")
    allowed = {f"snd_{i}.wav": f"snd_{i}.wav" for i in range(35)}
    allowed.update({"lain_theme.wav": "site_theme.wav", "about_theme.wav": "about_theme.wav"})
    names = {a["name"] for a in manifest["assets"]}
    if not names or not names <= allowed.keys() or len(names) != len(manifest["assets"]):
        raise ValueError("invalid source asset list")
    out.mkdir(parents=True)
    results = []
    for a in manifest["assets"]:
        name = a["name"]
        src = source / name
        dst = out / allowed[name]
        if src.stat().st_size != a["size"] or sha(src) != a["sha256"]:
            raise ValueError(f"input changed: {name}")
        subprocess.run(
            [
                "ffmpeg",
                "-v",
                "error",
                "-nostdin",
                "-xerror",
                "-n",
                "-threads",
                "1",
                "-protocol_whitelist",
                "file,pipe",
                "-i",
                str(src),
                "-map",
                "0:a:0",
                "-vn",
                "-ar",
                "48000",
                "-c:a",
                "pcm_s16le",
                "-map_metadata",
                "-1",
                "-fflags",
                "+bitexact",
                "-flags:a",
                "+bitexact",
                str(dst),
            ],
            check=True,
            timeout=90,
        )
        with wave.open(str(dst), "rb") as w:
            channels = w.getnchannels()
            frames = w.getnframes()
            if (
                channels != a["channels"]
                or w.getsampwidth() != 2
                or w.getframerate() != 48000
                or abs(frames - a["frames"] * 48000 / a["rate"]) > 2
            ):
                raise ValueError("native conversion length/format mismatch")
            total = 0
            while data := w.readframes(16384):
                total += len(data)
            if total != frames * channels * 2:
                raise ValueError("truncated PCM")
        results.append(dict(name=dst.name, frames=frames, channels=channels, sha256=sha(dst)))
    (out / "native_sound_manifest.json").write_text(
        json.dumps({"source_sha256": EXPECTED, "assets": results}, indent=2)
    )
    print(json.dumps({"assets": len(results)}))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    try:
        convert(a.source, a.output)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError, wave.Error) as e:
        p.error(str(e))
