#!/usr/bin/env python3
"""Create a private native archive from local authorized lainTSX files."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

from compile_site import compile_catalog
from diagnose_laintsx_node import prepare
from import_laintsx import index, local, LAYOUT


def fit_estimate(input_media, video):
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
                str(input_media),
            ),
            timeout=120,
        )
    )
    seconds = float(probe["format"]["duration"])
    out = 0
    for stream in probe["streams"]:
        if stream["codec_type"] == "audio":
            out += int(seconds * 192000) + 4096
            break
    if video:
        import math
        from fractions import Fraction

        s = next(s for s in probe["streams"] if s["codec_type"] == "video")
        out += 20 + int(s["width"]) * int(s["height"]) * 3 * math.ceil(
            seconds * float(Fraction(s["avg_frame_rate"]))
        )
    return out


def run(
    checkout,
    payload,
    output,
    selection=(),
    all_present=False,
    dry_run=False,
    compressed_video=False,
    media_visuals=False,
):
    catalog = index(checkout, payload)
    by_id = {r["source"]["id"]: r for r in catalog["nodes"]}
    bad = set(selection) - by_id.keys()
    if bad:
        raise ValueError("unknown node IDs: " + ", ".join(sorted(bad)))
    if all_present:
        selection = tuple(r["source"]["id"] for r in catalog["nodes"] if r["media_present"])
    report = {
        "catalog_nodes": len(by_id),
        "selected_nodes": len(set(selection)),
        "present_media_nodes": sum(r["media_present"] for r in catalog["nodes"]),
        "dry_run": dry_run,
        "nodes": {},
        "input_bytes": 0,
        "estimated_output_bytes": 0,
    }
    if not dry_run:
        data = compile_catalog(*(local(checkout, "src/static/json/" + name) for name in LAYOUT))
        output.mkdir(mode=0o700)
        (output / "site.bin").write_bytes(data)
        (output / "nodes").mkdir()
    for i, id_ in enumerate(sorted(set(selection)), 1):
        if not dry_run:
            print(f"[{i}/{report['selected_nodes']}] {id_}", file=sys.stderr, flush=True)
        r = by_id[id_]
        status = {"available_subtitles": r["tracks_present"]}
        report["nodes"][id_] = status
        if not r["media"]:
            status.update(status="skipped", reason="special scene")
            continue
        if not r["media_present"]:
            status.update(status="skipped", reason="local media missing")
            continue
        media = local(payload, r["media"])
        status["input_bytes"] = media.stat().st_size
        report["input_bytes"] += status["input_bytes"]
        video = r["media"].startswith("media/movie/")
        try:
            estimated = fit_estimate(media, video)
            report["estimated_output_bytes"] += estimated
            status["estimated_output_bytes"] = estimated
            if dry_run:
                status["status"] = "available"
                continue
            required = estimated * (2 if video and compressed_video else 1) + 64 * 1024 * 1024
            if required > shutil.disk_usage(output).free:
                raise ValueError("estimated output plus 64 MiB reserve will not fit")
            dst = output / "nodes" / id_
            meta = prepare(
                checkout, payload, id_, dst, data_catalog=catalog, compressed_video=compressed_video
            )
            if media_visuals and not video:
                # All original slides or none; never shift missing positions.
                from prepare_media_art import visual_pack

                original = r["source"]
                paths = [
                    local(payload, f'media-background-images/{original["site"].lower()}/{k}.png')
                    for k in original.get("image_table_indices", [])
                    if k is not None
                ]
                missing = [p.name for p in paths if not p.is_file()]
                slides = [] if missing else paths
                visual = visual_pack(slides, dst / "audio" / f"{id_}.wav")
                (dst / "media.lvb").write_bytes(visual)
                meta.update(
                    original_slides=len(slides),
                    missing_original_slides=missing,
                    source_spectrum=True,
                )
            for key in ("diagnostic_only", "flattened_floor", "unlocks_ignored"):
                meta.pop(key, None)
            status.update(status="converted", **meta)
        except (KeyError, ValueError, StopIteration, OSError, subprocess.SubprocessError) as e:
            status.update(status="failed", reason=str(e))
    if not dry_run:
        (output / "import-report.json").write_text(
            json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("checkout", type=Path)
    p.add_argument("public", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--node", action="append", default=[])
    p.add_argument("--all-present", action="store_true")
    p.add_argument("--dry-run", action="store_true")
    p.add_argument("--compressed-video", action="store_true")
    p.add_argument("--media-visuals", action="store_true")
    args = p.parse_args()
    if args.node and args.all_present:
        p.error("--node and --all-present are mutually exclusive")
    try:
        report = run(
            args.checkout,
            args.public,
            args.output,
            args.node,
            args.all_present,
            args.dry_run,
            args.compressed_video,
            args.media_visuals,
        )
        print(json.dumps(report, sort_keys=True))
    except (OSError, ValueError, KeyError) as err:
        p.error(str(err))
    return int(any(r["status"] in ("failed", "skipped") for r in report["nodes"].values()))


if __name__ == "__main__":
    raise SystemExit(main())
