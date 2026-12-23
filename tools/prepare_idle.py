"""Prepare individually selected private original idle clips and orb atlas sprite."""

import argparse, json, struct, re, subprocess, tempfile
from pathlib import Path
from PIL import Image
from clip_convert import convert
from pack_lvc3 import convert as compress


def prepare(public, output, movies, atlas=None, rects=None, textures=None):
    folder = output / "special" / "idle"
    folder.mkdir(parents=True, exist_ok=True)
    if atlas:
        names = [
            n.strip()
            for n in textures.read_text().split("{", 1)[1].split("}", 1)[0].rstrip(",").split(",")
        ]
        r = json.loads(rects.read_text())[names.index("Orb")]
        assert (r["w"], r["h"]) == (64, 64)
        with Image.open(atlas) as im:
            assert im.size == (2048, 2048)
            rgba = im.convert("RGBA").crop((r["x"], r["y"], r["x"] + 64, r["y"] + 64)).tobytes()
        with (folder / "orb.lvo").open("xb") as f:
            f.write(struct.pack("<4sHH", b"LVO1", 64, 64) + rgba)
    for name in movies:
        if not re.fullmatch(r"INS(0[1-9]|1[0-9]|2[0-2])|PO[12]", name):
            raise ValueError("unknown idle movie")
        source = public / "media" / "movie" / f"{name}.STR[0].mp4"
        if not source.is_file():
            raise FileNotFoundError(source)
        probe = json.loads(
            subprocess.check_output(
                ["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(source)]
            )
        )
        with tempfile.TemporaryDirectory() as td:
            raw = Path(td) / "raw.lvc"
            clip = Path(td) / "video.mp4"
            ff = [
                "ffmpeg",
                "-v",
                "error",
                "-xerror",
                "-nostdin",
                "-protocol_whitelist",
                "file,pipe",
                "-i",
                str(source),
            ]
            subprocess.run([*ff, "-map", "0:v:0", "-c", "copy", str(clip)], check=True)
            convert(clip, raw)
            compress(raw, folder / f"{name}.lvc")
            if any(s["codec_type"] == "audio" for s in probe["streams"]):
                subprocess.run(
                    [
                        *ff,
                        "-map",
                        "0:a:0",
                        "-ac",
                        "2",
                        "-ar",
                        "48000",
                        "-c:a",
                        "pcm_s16le",
                        "-n",
                        str(folder / f"{name}.wav"),
                    ],
                    check=True,
                )


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("public", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--movie", action="append", default=[])
    for k in ("atlas", "rects", "textures"):
        p.add_argument("--" + k, type=Path)
    a = p.parse_args()
    if any((a.atlas, a.rects, a.textures)) and not all((a.atlas, a.rects, a.textures)):
        p.error("provide all three atlas inputs")
    prepare(a.public, a.output, a.movie, a.atlas, a.rects, a.textures)
