#!/usr/bin/env python3
"""Read-only streaming audit of imported private native PS1 media.

Verify manifest file hashes, decode every lossless LVC3/LVC4 frame, stream WAV/FLAC PCM,
compare original slide pixels from both local discs, and check spectrum length.
No private media copied or changed. Optional metadata-only report.
"""

import argparse
from collections import Counter, defaultdict
import ctypes
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import wave

from import_psx_corpus import (
    OriginalDiscs,
    index,
    route,
    validate_completed,
    wave_frames,
    lvc_info,
    ceildiv,
    pcm_config,
    MAX_TIME,
)
from pack_lvc3 import load_lz4


def checked(condition, message):
    if not condition:
        raise ValueError(message)


def exact_read(stream, n):
    data = stream.read(n)
    checked(len(data) == n, "truncated native payload")
    return data


def audit_lvc(path, lib):
    with path.open("rb") as f:
        magic = f.read(4)
    if magic == b"LVC4":
        from pack_lvc4 import Codec, info, frames

        codec = Codec()
        digest = hashlib.sha256()
        with path.open("rb") as f:
            version, w, h, rate, den, count, offsets = info(f)
            checked(version == 4 and rate <= 30 * den, "invalid ordinary LVC4 cadence/version")
            f.seek(0)
            decoded = 0
            for rgb in frames(f, codec):
                checked(len(rgb) == w * h * 3, "wrong LVC4 RGB size")
                digest.update(rgb)
                decoded += 1
            checked(decoded == count, "missing LVC4 decoded frame")
        return {
            "raster": [w, h],
            "rate": [rate, den],
            "frames": count,
            "rgb_sha256": digest.hexdigest(),
            "version": 4,
            "duration_ms": ceildiv(count * den * 1000, rate),
        }
    w, h, rate, den, count = lvc_info(path)
    size = w * h * 3
    lib.LZ4_decompress_safe.argtypes = [
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_int,
        ctypes.c_int,
    ]
    lib.LZ4_decompress_safe.restype = ctypes.c_int
    output = ctypes.create_string_buffer(size)
    digest = hashlib.sha256()
    raw_count = compressed = 0
    with path.open("rb") as f:
        f.seek(24)
        offsets = struct.unpack("<" + "I" * (count + 1), exact_read(f, 4 * (count + 1)))
        for i in range(count):
            block = exact_read(f, offsets[i + 1] - offsets[i])
            mode, payload = block[0], block[1:]
            if mode == 0:
                checked(len(payload) == size, f"frame {i}: invalid raw RGB size")
                digest.update(payload)
                raw_count += 1
            elif mode == 1:
                checked(0 < len(payload) < size, f"frame {i}: invalid LZ4 size")
                n = lib.LZ4_decompress_safe(payload, output, len(payload), size)
                checked(n == size, f"frame {i}: bad LZ4 RGB payload")
                digest.update(output.raw)
                compressed += 1
            else:
                raise ValueError(f"frame {i}: unknown LVC3 block mode")
        checked(not f.read(1), "trailing LVC3 bytes")
    return {
        "raster": [w, h],
        "rate": [rate, den],
        "frames": count,
        "rgb_sha256": digest.hexdigest(),
        "raw_frames": raw_count,
        "compressed_frames": compressed,
        "version": 3,
        "duration_ms": ceildiv(count * den * 1000, rate),
    }


def audit_lvb(path, expected_images, original_slide, pcm_frames):
    size = path.stat().st_size
    checked(12 <= size <= 10 * 1024 * 1024, "LVB size outside native limit")
    with path.open("rb") as f:
        magic, count, rate, frames = struct.unpack("<4sHHI", exact_read(f, 12))
        checked(
            magic == b"LVB1" and 0 <= count <= 3 and rate == 60 and frames <= 216000,
            "invalid native LVB header",
        )
        checked(count == len(expected_images), "LVB slide count differs from original")
        checked(frames == ceildiv(pcm_frames, 800), "LVB spectrum length differs from PCM duration")
        records = [struct.unpack("<HHHHI", exact_read(f, 12)) for _ in range(count)]
        for i, (ident, w, h, res, offset) in enumerate(records):
            checked(
                ident == i and not res and 0 < w <= 512 and 0 < h <= 512 and offset == f.tell(),
                f"LVB slide {i}: invalid native layout",
            )
            rgba = exact_read(f, w * h * 4)
            im = original_slide(expected_images[i]).convert("RGBA")
            checked(
                im.size == (w, h) and im.tobytes() == rgba,
                f"LVB slide {i}: pixel payload differs from direct original TIM",
            )
        checked(f.tell() + frames * 15 == size, "LVB spectrum size mismatch")
        digest = hashlib.sha256()
        remaining = frames * 15
        while remaining:
            block = exact_read(f, min(remaining, 65536))
            digest.update(block)
            remaining -= len(block)
        checked(not f.read(1), "trailing LVB bytes")
    return {"slides": count, "spectrum_frames": frames, "spectrum_sha256": digest.hexdigest()}


def audit_node(src, discs, folder, lib, *, manifest=None):
    manifest = (
        validate_completed(folder, discs.source_meta(src), True) if manifest is None else manifest
    )
    expected = manifest["files"]
    audio_rel = (
        f"audio/{src.id}.flac" if f"audio/{src.id}.flac" in expected else f"audio/{src.id}.wav"
    )

    def audio_frames(path):
        if path.suffix != ".flac":
            return wave_frames(path)
        from pack_pcm_flac import verify_flac

        data = verify_flac(path)
        checked(
            data["rate"] == 48000
            and data["pcm_sha256"] == manifest["audio_encoding"]["pcm_sha256"],
            "FLAC original PCM hash/rate mismatch",
        )
        return data["frames"], data["channels"]

    video_rel = f"video/{src.id}.lvc"
    report = {
        "id": src.id,
        "kind": src.kind,
        "status": "decoded",
        "duration_ms": manifest["duration_ms"],
    }
    if src.kind == "xa":
        checked(
            set(expected) == {"content.tsv", "media.lvb", audio_rel},
            "XA manifest file layout mismatch",
        )
        frames, channels = audio_frames(folder / audio_rel)
        checked(
            (frames, channels) == (manifest["audio_frames"], manifest["audio_channels"]),
            "XA WAV metadata mismatch",
        )
        n, sample_rate, per_sector = pcm_config(manifest["xa_coding"])
        checked(
            channels == n
            and abs(frames - ceildiv(manifest["xa_sectors"] * per_sector * 48000, sample_rate))
            <= 2,
            "XA PCM size differs from original sector count",
        )
        images = [i for i in src.row["source"].get("image_table_indices", []) if i is not None]
        checked(len(images) == manifest["source_slides"], "original slide count mismatch")
        report["visual"] = audit_lvb(
            folder / "media.lvb", images, lambda i: discs.slide(src, i), frames
        )
        report["audio_frames"] = frames
        report["audio_channels"] = channels
        duration = ceildiv(frames * 1000, 48000)
    else:
        checked(
            set(expected) in ({"content.tsv", video_rel}, {"content.tsv", video_rel, audio_rel}),
            "STR manifest file layout mismatch",
        )
        movie = audit_lvc(folder / video_rel, lib)
        if movie["version"] == 4:
            encoding = manifest.get("video_encoding")
            checked(
                isinstance(encoding, dict)
                and str(encoding.get("codec", "")).upper() == "LVC4"
                and encoding.get("rgb_sha256") == movie["rgb_sha256"]
                and isinstance(encoding.get("source_lvc_sha256"), str)
                and len(encoding["source_lvc_sha256"]) == 64
                and all(c in "0123456789abcdef" for c in encoding["source_lvc_sha256"]),
                "LVC4 original RGB hash/provenance mismatch",
            )
        checked(
            (movie["frames"], movie["raster"], movie["rate"])
            == (manifest["video_frames"], manifest["video_raster"], manifest["video_rate"]),
            "STR native frame/raster/rate metadata mismatch",
        )
        report["movie"] = movie
        duration = movie["duration_ms"]
        frames = 0
        if audio_rel in expected:
            frames, channels = audio_frames(folder / audio_rel)
            checked(channels == 2, "STR WAV must be stereo PCM")
            report["audio_channels"] = channels
            duration = max(duration, ceildiv(frames * 1000, 48000))
        checked(frames == manifest["audio_frames"], "STR WAV frame count mismatch")
        report["audio_frames"] = frames
    checked(
        0 < duration <= MAX_TIME and duration == manifest["duration_ms"], "native duration mismatch"
    )
    return report


def source_audit(sources, discs, manifests):
    """Optional independent original raw-byte hash check, one scan per XA track."""
    errors = {}
    groups = defaultdict(list)
    for src in sources:
        if src.id in manifests:
            groups[(src.disc, src.entry)].append(src)
    for group in groups.values():
        hashes = {s.id: hashlib.sha256() for s in group}
        counts = Counter()
        try:
            if group[0].kind == "str":
                checked(len(group) == 1, "duplicate original STR path")
                s = group[0]
                for sector in discs.sectors(s):
                    hashes[s.id].update(sector)
            else:
                by_ch = {s.channel: s for s in group}
                checked(len(by_ch) == len(group), "duplicate original XA channel")
                for sector in discs.sectors(group[0]):
                    if sector[16] == 1 and sector[17] in by_ch and sector[18] & 4:
                        s = by_ch[sector[17]]
                        if sector[19] != manifests[s.id]["xa_coding"]:
                            errors[s.id] = "original XA coding mismatch"
                        hashes[s.id].update(sector)
                        counts[s.id] += 1
            for s in group:
                m = manifests[s.id]
                if hashes[s.id].hexdigest() != m["source_sha256"]:
                    errors[s.id] = "original raw source SHA256 mismatch"
                if s.kind == "xa" and counts[s.id] != m["xa_sectors"]:
                    errors[s.id] = "original XA sector count mismatch"
        except (OSError, ValueError, KeyError, TypeError) as exc:
            for s in group:
                errors[s.id] = str(exc)
    return errors


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("checkout", type=Path)
    p.add_argument("--disc1", type=Path, required=True)
    p.add_argument("--disc2", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--node", action="append", default=[])
    p.add_argument(
        "--verify-source",
        action="store_true",
        help="also hash exact raw sectors directly, once per physical track",
    )
    p.add_argument("--verify-exact-discs", action="store_true")
    p.add_argument("--report", type=Path, help="optional new metadata-only report (no overwrite)")
    a = p.parse_args()
    try:
        sources = [route(r) for r in index(a.checkout)["nodes"]]
        ids = {s.id: s for s in sources}
        checked(
            len(set(a.node)) == len(a.node) and set(a.node) <= ids.keys(),
            "unknown or duplicate --node",
        )
        if a.node:
            sources = [ids[id_] for id_ in a.node]
        lib = load_lz4() if any(s.kind == "str" for s in sources) else None
        reports = []
        manifests = {}
        with OriginalDiscs({1: a.disc1, 2: a.disc2}, a.verify_exact_discs) as discs:
            for i, s in enumerate(sources, 1):
                target = a.output / "nodes" / s.id
                if s.kind == "special":
                    r = {"id": s.id, "status": "special"}
                elif not target.exists() and not target.is_symlink():
                    r = {"id": s.id, "status": "not_imported"}
                else:
                    try:
                        m = validate_completed(target, discs.source_meta(s), True)
                        r = audit_node(s, discs, target, lib, manifest=m)
                        manifests[s.id] = m
                    except (
                        OSError,
                        ValueError,
                        KeyError,
                        TypeError,
                        EOFError,
                        struct.error,
                        OverflowError,
                        wave.Error,
                        subprocess.SubprocessError,
                    ) as exc:
                        r = {"id": s.id, "status": "invalid", "reason": str(exc)}
                reports.append(r)
                print(f'{i}/{len(sources)} {s.id}: {r["status"]}', file=sys.stderr, flush=True)
            if a.verify_source:
                errors = source_audit(sources, discs, manifests)
                for r in reports:
                    if r["id"] in errors:
                        r.update(status="invalid", reason=errors[r["id"]])
                    elif r["status"] == "decoded":
                        r["raw_source_verified"] = True
        result = {
            "status_counts": dict(Counter(r["status"] for r in reports)),
            "decoded_video_frames": sum(
                r.get("movie", {}).get("frames", 0) for r in reports if r["status"] == "decoded"
            ),
            "decoded_audio_frames": sum(
                r.get("audio_frames", 0) for r in reports if r["status"] == "decoded"
            ),
            "verified_original_slides": sum(
                r.get("visual", {}).get("slides", 0) for r in reports if r["status"] == "decoded"
            ),
            "nodes": reports,
        }
        encoded = json.dumps(result, sort_keys=True, indent=2) + "\n"
        if a.report:
            with a.report.open("x", encoding="utf-8") as out:
                out.write(encoded)
        print(encoded, end="")
        return (
            2
            if result["status_counts"].get("invalid") or result["status_counts"].get("not_imported")
            else 0
        )
    except (OSError, ValueError, KeyError, TypeError) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    raise SystemExit(main())
