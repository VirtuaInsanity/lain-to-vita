"""Decode local original Lain STR with Lain-aware jPSXdec, preserve RGB and cadence in LVC3 (or LVC2).
Pass the jPSXdec jar from the authorized web-port checkout; no remote downloads or bundled jar.
"""

import argparse, subprocess, tempfile, hashlib
from pathlib import Path
from clip_convert import convert
from pack_lvc3 import convert as compress
from read_psx_disc import Disc


def run(jar, source, output, disc_entry=None, compressed=True):
    if output.exists():
        raise ValueError("output must be new")
    output = output.resolve()
    output.mkdir(parents=True)
    with tempfile.TemporaryDirectory(prefix="psx-movie-", dir=output.parent) as tmp:
        t = Path(tmp)
        raw = t / "movie.str"
        if disc_entry:
            d = Disc(source)
            try:
                with raw.open("xb") as f:
                    for sector in d.sector_iter(disc_entry):
                        f.write(sector)
            finally:
                d.close()
        else:
            raw = source.resolve()
        idx = t / "index.idx"
        subprocess.run(
            ["java", "-jar", str(jar.resolve()), "-f", str(raw), "-x", str(idx)],
            cwd=t,
            check=True,
            timeout=600,
        )
        subprocess.run(
            [
                "java",
                "-jar",
                str(jar.resolve()),
                "-x",
                str(idx),
                "-a",
                "video",
                "-dir",
                str(t),
                "-quality",
                "high",
                "-vf",
                "avi:rgb",
                "-up",
                "Lanczos3",
                "-psxav",
            ],
            cwd=t,
            check=True,
            timeout=1800,
        )
        files = list(t.rglob("*.avi"))
        if len(files) != 1:
            raise ValueError("expected exactly one original STR stream")
        avi = files[0]
        raw_lvc = t / "movie.lvc"
        if compressed:
            convert(avi, raw_lvc)
            compress(raw_lvc, output / "movie.lvc")
        else:
            convert(avi, output / "movie.lvc")
        import json

        probe = json.loads(
            subprocess.check_output(
                ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(avi)], timeout=120
            )
        )
        if any(s["codec_type"] == "audio" for s in probe["streams"]):
            subprocess.run(
                [
                    "ffmpeg",
                    "-v",
                    "error",
                    "-xerror",
                    "-nostdin",
                    "-i",
                    str(avi),
                    "-map",
                    "0:a:0",
                    "-ar",
                    "48000",
                    "-ac",
                    "2",
                    "-c:a",
                    "pcm_s16le",
                    str(output / "movie.wav"),
                ],
                check=True,
                timeout=600,
            )
        for p in sorted(output.iterdir()):
            digest = hashlib.sha256()
            with p.open("rb") as f:
                for block in iter(lambda: f.read(1024 * 1024), b""):
                    digest.update(block)
            print(p.name, p.stat().st_size, digest.hexdigest())


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--jar", type=Path, required=True)
    p.add_argument("--source", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--disc-entry")
    p.add_argument(
        "--uncompressed",
        action="store_true",
        help="output lossless LVC2 instead of LVC3 (no host liblz4 required)",
    )
    a = p.parse_args()
    run(a.jar, a.source, a.output, a.disc_entry, compressed=not a.uncompressed)
