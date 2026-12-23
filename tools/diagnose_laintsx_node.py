#!/usr/bin/env python3
"""Create one private native QA node from an authorized local lainTSX build."""

import argparse
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from clip_convert import convert
from import_content import MAX_TIME, field, webvtt
from import_laintsx import index, local

FF = ("ffmpeg", "-v", "error", "-xerror", "-nostdin", "-protocol_whitelist", "file,pipe")


def prepare(source, payload, id_, output, *, data_catalog=None, compressed_video=False):
    data = index(source) if data_catalog is None else data_catalog
    match = next((r for r in data["nodes"] if r["source"]["id"] == id_), None)
    if match is None or match["media"] is None:
        raise ValueError("expected an upstream audio/video node; special scenes not supported")
    original = match["source"]
    video = match["media"].startswith("media/movie/")
    source_media = local(payload, match["media"])
    if not source_media.is_file():
        raise ValueError(f'missing local input: {match["media"]}')
    if output.exists() or output.is_symlink():
        raise ValueError("output directory must not exist")
    # Prevent container manifests from referencing other files; accept MP4 only.
    probe = json.loads(
        subprocess.check_output(
            (
                "ffprobe",
                "-v",
                "error",
                "-protocol_whitelist",
                "file,pipe",
                "-f",
                "mov",
                "-show_format",
                "-show_streams",
                "-of",
                "json",
                str(source_media),
            ),
            timeout=120,
        )
    )
    duration = round(float(probe["format"]["duration"]) * 1000)
    if not 0 < duration <= MAX_TIME:
        raise ValueError("media duration outside native range")
    cues = []
    for lang in ("en", "ru"):
        path = local(payload, match["tracks"][lang])
        if path.is_file():
            for begin, end, caption in webvtt(
                path,
                (
                    min(MAX_TIME, duration + 200)
                    if original["name"].startswith(("TaK", "Ere"))
                    else duration
                ),
            ):
                if begin >= duration:
                    continue
                end = min(duration, end)
                cues.append(f"C\t{id_}\t{lang}\t{begin}\t{end}\t{caption}")
    if len(cues) > 512:
        raise ValueError("subtitle track exceeds native capacity")
    with TemporaryDirectory(dir=output.parent) as td:
        stage = Path(td) / "data"
        stage.mkdir()
        # Remux to a self-contained local MP4 for the video converter.
        if video:
            remuxed = Path(td) / "clip.mp4"
            subprocess.run(
                (
                    *FF,
                    "-f",
                    "mov",
                    "-i",
                    str(source_media),
                    "-map",
                    "0:v:0",
                    "-c",
                    "copy",
                    str(remuxed),
                ),
                check=True,
                timeout=120,
            )
            (stage / "video").mkdir()
            dest = stage / "video" / f"{id_}.lvc"
            if compressed_video:
                from pack_lvc3 import convert as compress

                raw = Path(td) / "raw.lvc"
                convert(remuxed, raw)
                compress(raw, dest)
            else:
                convert(remuxed, dest)
        has_audio = any(s["codec_type"] == "audio" for s in probe.get("streams", []))
        if not video or has_audio:
            (stage / "audio").mkdir()
            subprocess.run(
                (
                    *FF,
                    "-f",
                    "mov",
                    "-i",
                    str(source_media),
                    "-map",
                    "0:a:0",
                    "-ac",
                    "2",
                    "-ar",
                    "48000",
                    "-c:a",
                    "pcm_s16le",
                    str(stage / "audio" / f"{id_}.wav"),
                ),
                check=True,
                timeout=120,
            )
        title = field(original["name"], 48)
        flat_floor = max(1, original["level"])
        rows = [
            "LVCONTENT1",
            f'N\t{id_}\t{flat_floor}\t{match["world_column"]}\t{duration}\t-\t{match["kind"]}\t{title}',
            *cues,
        ]
        (stage / "content.tsv").write_text("\n".join(rows) + "\n", encoding="utf-8")
        if output.exists() or output.is_symlink():
            raise ValueError("output directory must not exist")
        output.mkdir(mode=0o700)
        for item in stage.iterdir():
            item.rename(output / item.name)
    return {
        "id": id_,
        "duration_ms": duration,
        "video": video,
        "cues": len(cues),
        "audio": has_audio,
        "video_format": "LVC3" if video and compressed_video else "LVC2" if video else None,
        "diagnostic_only": True,
        "original_site": original["site"],
        "original_level": original["level"],
        "original_world_row": match["world_row"],
        "original_slot": match["world_column"],
        "flattened_floor": flat_floor,
        "unlocks_ignored": True,
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("checkout", type=Path)
    p.add_argument("public", type=Path)
    p.add_argument("id")
    p.add_argument("output", type=Path)
    p.add_argument("--compressed-video", action="store_true")
    args = p.parse_args()
    try:
        print(
            json.dumps(
                prepare(
                    args.checkout,
                    args.public,
                    args.id,
                    args.output,
                    compressed_video=args.compressed_video,
                ),
                sort_keys=True,
            )
        )
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as err:
        p.error(str(err))


if __name__ == "__main__":
    main()
