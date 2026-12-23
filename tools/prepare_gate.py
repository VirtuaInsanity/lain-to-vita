#!/usr/bin/env python3
"""Validate and compile a private canonical Gate capture, never download it."""

import argparse
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from clip_convert import convert

HDR = struct.Struct("<4sHHIII")
MAX_SECONDS = 60
MAX_INPUT = 128 * 1024**2
MAX_OUTPUT = 256 * 1024**2


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def inspect_clip(path, ready_ms):
    """Return exact raster/cadence; ready must refer to a captured time."""
    with path.open("rb") as f:
        raw = f.read(HDR.size)
    if len(raw) != HDR.size:
        raise ValueError("incomplete LVC2 header")
    magic, w, h, num, den, count = HDR.unpack(raw)
    if (
        magic != b"LVC2"
        or not 1 <= w <= 320
        or not 1 <= h <= 240
        or not num
        or not den
        or num > 30 * den
        or den > 100000
        or count < 2
        or count * den > num * MAX_SECONDS
    ):
        raise ValueError("invalid special scene LVC2 bounds")
    exact_size = HDR.size + w * h * 3 * count
    if exact_size > MAX_OUTPUT or path.stat().st_size != exact_size:
        raise ValueError("truncated, trailing, or oversized LVC2 data")
    if type(ready_ms) is not int or ready_ms < 100 or ready_ms * num > (count - 1) * den * 1000:
        raise ValueError(
            "ready boundary must be at least 100 ms and no later than the last frame timestamp"
        )
    return {
        "width": w,
        "height": h,
        "fps_num": num,
        "fps_den": den,
        "frames": count,
        "last_frame_ms_floor": (count - 1) * den * 1000 // num,
    }


def probe_capture(path):
    if (
        path.suffix.lower() != ".mp4"
        or not path.is_file()
        or not 0 < path.stat().st_size <= MAX_INPUT
    ):
        raise ValueError("supply a local MP4 regular file up to 128 MiB")
    probe = json.loads(
        subprocess.check_output(
            [
                "ffprobe",
                "-v",
                "error",
                "-protocol_whitelist",
                "file,pipe",
                "-f",
                "mov",
                "-show_entries",
                "stream=codec_type,width,height,avg_frame_rate,r_frame_rate,time_base,start_pts,duration,sample_aspect_ratio",
                "-of",
                "json",
                str(path),
            ],
            timeout=30,
        )
    )
    streams = probe["streams"]
    if len(streams) != 1 or streams[0].get("codec_type") != "video":
        raise ValueError(
            "capture must contain exactly one video stream, with no duplicated ambient audio"
        )
    stream = streams[0]
    fps = Fraction(stream["avg_frame_rate"])
    if (
        not 0 < fps <= 30
        or fps != Fraction(stream["r_frame_rate"])
        or fps.denominator > 100000
        or not 0 < Fraction(stream["duration"]) <= MAX_SECONDS
        or not 1 <= stream["width"] <= 320
        or not 1 <= stream["height"] <= 240
        or stream.get("sample_aspect_ratio") not in (None, "N/A", "1:1")
    ):
        raise ValueError(
            "capture requires square pixels, native raster ≤320×240, CFR ≤30 FPS, ≤60 seconds"
        )
    timing = json.loads(
        subprocess.check_output(
            [
                "ffprobe",
                "-v",
                "error",
                "-protocol_whitelist",
                "file,pipe",
                "-f",
                "mov",
                "-select_streams",
                "v:0",
                "-show_entries",
                "frame=best_effort_timestamp",
                "-of",
                "json",
                str(path),
            ],
            timeout=30,
        )
    )["frames"]
    frames = [f["best_effort_timestamp"] for f in timing]
    step = 1 / (fps * Fraction(stream["time_base"]))
    if (
        len(frames) < 2
        or frames[0] != 0
        or any(b <= a for a, b in zip(frames, frames[1:]))
        or any(abs(t - i * step) > 1 for i, t in enumerate(frames))
    ):
        raise ValueError("frame timestamps must start at zero and follow uninterrupted CFR order")
    if HDR.size + len(frames) * stream["width"] * stream["height"] * 3 > MAX_OUTPUT:
        raise ValueError("special scene exceeds 256 MiB")
    return len(frames)


def prepare(source, special, level, ready, revision, note, purpose, loop=None):
    source = source.resolve()
    if level not in (1, 2, 3, 4):
        raise ValueError("gate level must be 1..4")
    if purpose != "synthetic-test" and not re.fullmatch(r"[0-9a-f]{40}", revision):
        raise ValueError("canonical capture must identify the upstream 40-digit git commit")
    basename = f"gate-{level}"
    special.mkdir(exist_ok=True)
    outputs = tuple(special / f"{basename}.{suffix}" for suffix in ("lvc", "ready", "json"))
    if any(p.exists() or p.is_symlink() for p in outputs):
        raise ValueError("existing special-scene pack is not overwritten")
    count = probe_capture(source)
    before = digest(source)
    with tempfile.TemporaryDirectory(dir=special) as temp:
        build = [Path(temp) / p.name for p in outputs]
        convert(source, build[0])
        facts = inspect_clip(build[0], ready)
        if count != facts["frames"] or before != digest(source):
            raise ValueError("capture changed during conversion or frames were dropped")
        if loop is not None:
            first, last = loop
            if not ready <= first < last <= facts["last_frame_ms_floor"]:
                raise ValueError(
                    "loop must start at or after ready and end by the last captured frame"
                )
        report = {
            "format": "lain-gate-capture-v1",
            "gate_level": level,
            "classification": purpose,
            "upstream_revision": revision,
            "ready_ms": ready,
            "capture_note": note,
            "loop_ms": loop,
            "source_sha256": before,
            "clip_sha256": digest(build[0]),
            **facts,
        }
        marker = (ready, *loop) if loop is not None else (ready,)
        build[1].write_text(" ".join(map(str, marker)) + "\n", encoding="ascii")
        build[2].write_text(
            json.dumps(report, sort_keys=True, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
        # The runtime sees a complete clip whenever a ready marker is installed.
        created = []
        try:
            for i in (0, 2, 1):
                outputs[i].hardlink_to(build[i])
                created.append(outputs[i])
        except OSError:
            for p in created:
                p.unlink()
            raise
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="locally authorized MP4 capture")
    parser.add_argument("special", type=Path, help="private special/ directory; parent must exist")
    parser.add_argument("--level", type=int, choices=(1, 2, 3, 4), required=True)
    parser.add_argument(
        "--ready-ms", type=int, required=True, help="first time the mirror/prompt group is ready"
    )
    parser.add_argument("--revision", required=True)
    parser.add_argument("--loop-ms", type=int, nargs=2, metavar=("START", "END"))
    parser.add_argument("--capture-note", required=True)
    parser.add_argument("--synthetic-test", action="store_true")
    arg = parser.parse_args()
    try:
        print(
            json.dumps(
                prepare(
                    arg.source,
                    arg.special,
                    arg.level,
                    arg.ready_ms,
                    arg.revision,
                    arg.capture_note,
                    "synthetic-test" if arg.synthetic_test else "operator-declared-original",
                    arg.loop_ms,
                ),
                sort_keys=True,
            )
        )
    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        ZeroDivisionError,
        subprocess.SubprocessError,
    ) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
