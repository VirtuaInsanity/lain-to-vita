#!/usr/bin/env python3
"""Convert locally owned/cleared video to an uncompressed LVC1 flipbook."""

import argparse
from pathlib import Path
from fractions import Fraction
import json
import struct
import subprocess
import tempfile

W, H, FPS, LIMIT = 160, 90, 12, 12000
SIZE = W * H * 2


def header(frames):
    return struct.pack("<4sBBBBI", b"LVC1", W, H, FPS, 0, frames)


def convert(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if not source.is_file() or source == destination:
        raise ValueError("Use a regular local file and a different output path")
    if destination.suffix.lower() != ".lvc":
        raise ValueError("Output must end in .lvc")
    # V2 keeps encoded raster, exact nominal cadence and RGB888. Reject
    # overspec instead of silently discarding image detail or frames.
    probe = subprocess.run(
        [
            "ffprobe",
            "-v",
            "error",
            "-protocol_whitelist",
            "file,pipe",
            "-select_streams",
            "v:0",
            "-show_entries",
            "stream=width,height,avg_frame_rate,r_frame_rate,sample_aspect_ratio",
            "-of",
            "json",
            str(source),
        ],
        capture_output=True,
        check=True,
    )
    streams = json.loads(probe.stdout)["streams"]
    if not streams:
        raise ValueError("No video stream")
    stream = streams[0]
    width, height = stream["width"], stream["height"]
    rate = Fraction(stream["avg_frame_rate"])
    if not (
        1 <= width <= 320 and 1 <= height <= 240 and 0 < rate <= 30 and rate.denominator <= 100000
    ):
        raise ValueError("LVC2 requires 320x240 or smaller and cadence at most 30 fps")
    if stream.get("sample_aspect_ratio") not in (None, "N/A", "1:1"):
        raise ValueError("LVC2 requires square pixels")
    if rate != Fraction(stream["r_frame_rate"]):
        raise ValueError("LVC2 requires constant-rate video")
    size = width * height * 3
    limit = min(LIMIT, (2147483647 - 20) // size)

    def high_header(frames):
        return struct.pack(
            "<4sHHIII", b"LVC2", width, height, rate.numerator, rate.denominator, frames
        )

    tmp = None
    try:
        with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as out:
            tmp = Path(out.name)
            out.write(high_header(0))
            cmd = [
                "ffmpeg",
                "-v",
                "error",
                "-xerror",
                "-nostdin",
                "-noautorotate",
                "-protocol_whitelist",
                "file,pipe",
                "-i",
                str(source),
                "-map",
                "0:v:0",
                "-an",
                "-sn",
                "-dn",
                "-fps_mode",
                "passthrough",
                "-pix_fmt",
                "rgb24",
                "-frames:v",
                str(limit + 1),
                "-f",
                "rawvideo",
                "pipe:1",
            ]
            frames = 0
            with subprocess.Popen(cmd, stdout=subprocess.PIPE) as process:
                try:
                    while data := process.stdout.read(size):
                        if len(data) != size or frames >= limit:
                            raise ValueError("Invalid frame or clip exceeds format size limits")
                        out.write(data)
                        frames += 1
                    if process.wait() or not frames:
                        raise ValueError("FFmpeg could not convert a video track")
                finally:
                    if process.poll() is None:
                        process.kill()
            out.seek(0)
            out.write(high_header(frames))
        tmp.replace(destination)
    finally:
        if tmp is not None:
            tmp.unlink(missing_ok=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        convert(args.source, args.output)
    except (ValueError, OSError, ZeroDivisionError, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))
