#!/usr/bin/env python3
"""Offline original LAPKS.BIN -> source-ID sprite sheets and bounded private motion packs.

Uses the same Lain-aware jPSXdec CLI and ImageMagick alpha recipe as lainTSX's
pinned extract_lapks.mjs. No authored sprite pixels are included. Supply your own
disc extraction and locally existing decoder; the output must not already exist.
"""

import argparse, concurrent.futures, hashlib, json, os, shutil, struct, subprocess, tempfile
from dataclasses import dataclass
from pathlib import Path
from PIL import Image

LAPK_SIZE = 13_936_640
LAPK_SHA = "9e91c5b98df4eb8b64f25c6cb0889c1adace8891763a1e46fe544b4d3f41a647"
TALK = {7, 53, 55, 56, 57, 58}
IDLE = (23, 28, 4, 27, 26, 3, 25, 6, 2, 32, 31, 29, 22, 17, 18, 19, 20, 21, 5, 30)
SELECT = (9, 10, 14, 15, 16, 24)
EXPECTED = (639, 63)
MAX_CELLS = 4096


@dataclass(frozen=True)
class Cell:
    entry: int
    frame: int
    width: int
    height: int
    xpos: int
    ypos: int
    bitstream: bytes
    mask: bytes
    param: int = 0


def sha(b):
    return hashlib.sha256(b).hexdigest()


def mask_decode(raw, expected):
    """LAPK mask LZSS: u32 output size; flag bits MSB to LSB; 1=distance+length."""
    if len(raw) < 4 or struct.unpack_from("<I", raw)[0] != expected or expected > 1024 * 1024:
        raise ValueError("mask decoded size mismatch")
    p = 4
    out = bytearray()
    while len(out) < expected:
        if p >= len(raw):
            raise ValueError("truncated mask flags")
        flags = raw[p]
        p += 1
        for bit in range(7, -1, -1):
            if len(out) == expected:
                break
            if flags & (1 << bit):
                if p + 2 > len(raw):
                    raise ValueError("truncated mask backreference")
                off, n = raw[p] + 1, raw[p + 1] + 3
                p += 2
                if off > len(out):
                    raise ValueError("mask backward distance out of bounds")
                # Reference LainCompress writes into a fixed-size buffer, so the
                # final backreference may end beyond its logical output.
                for _ in range(min(n, expected - len(out))):
                    out.append(out[-off])
            else:
                if p >= len(raw):
                    raise ValueError("truncated mask literal")
                out.append(raw[p])
                p += 1
    return bytes(out)


def parse_lapk(data, entries):
    prior = 0
    total = 0
    for idx, e in enumerate(entries):
        off, length = e["offset"], e["size"]
        if (
            not isinstance(off, int)
            or not isinstance(length, int)
            or not prior <= off
            or not 12 <= length
            or off + length > len(data)
        ):
            raise ValueError("LAPK table extent invalid")
        prior = off + length
        blob = memoryview(data)[off : off + length]
        if bytes(blob[:4]) != b"lapk":
            raise ValueError(f"LAPK magic invalid at {idx}")
        body_size, count = struct.unpack_from("<II", blob, 4)
        table = 12 + 12 * count
        end = 8 + body_size
        if count < 1 or total + count > MAX_CELLS or not table < end <= length:
            raise ValueError("LAPK header bounds invalid")
        total += count
        headers = [struct.unpack_from("<IHHI", blob, 12 + 12 * i) for i in range(count)]
        offsets = [h[0] for h in headers] + [end - table]
        if offsets[0] != 0 or any(a >= b for a, b in zip(offsets, offsets[1:])):
            raise ValueError("LAPK cell extent invalid")
        for i, (_, nx, ny, param) in enumerate(headers):
            cell = blob[table + offsets[i] : table + offsets[i + 1]]
            if len(cell) < 20:
                raise ValueError("truncated LAPK cell")
            w, h, cq, lq, img_size, rlc = struct.unpack_from("<HHHHII", cell)
            if (
                not 1 <= w <= 352
                or not 1 <= h <= 367
                or w % 4
                or cq > 127
                or lq > 127
                or rlc > 65535
            ):
                raise ValueError(f"LAPK dimensions/quantizer invalid {idx}:{i}")
            pos = 16 + img_size - 4
            if img_size < 4 or pos + 4 > len(cell):
                raise ValueError("LAPK bitstream extent invalid")
            bs = struct.pack("<BBHHH", cq, lq, 0x3800, rlc, 0) + bytes(cell[16:pos])
            mask = mask_decode(cell[pos:], w * h // 4)
            # Same coordinate formula as original web extractor.
            x, y = 164 - nx, 351 - ny
            if not (-w < x < 352 and -h < y < 367):
                raise ValueError(f"invisible offscreen cell {idx}:{i}")
            yield Cell(idx, i, w, h, x, y, bs, mask, param)


def run(cmd, cwd=None):
    p = subprocess.run(
        [str(x) for x in cmd], cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=40
    )
    if p.returncode:
        raise ValueError(f"{cmd[0]} failed: {p.stderr[-1000:].decode(errors='replace')}")
    return p


def decode(cell, key, work, jar):
    # Output file is named after the input bitstream by the jPSXdec static mode.
    stem = work / key
    bs = stem.with_suffix(".bs")
    bs.write_bytes(cell.bitstream)
    png = stem.with_suffix(".png")
    run(
        [
            "java",
            "-Xmx128m",
            "-jar",
            jar,
            "-f",
            bs,
            "-static",
            "bs",
            "-dim",
            f"{cell.width}x{cell.height}",
            "-up",
            "Lanczos3",
        ],
        cwd=work,
    )
    if not png.is_file():
        raise ValueError(f"decoder did not produce {png.name}")
    with Image.open(png) as im:
        if im.size != (cell.width, cell.height):
            raise ValueError("decoded frame dimensions mismatch")
    bs.unlink()
    return sha(png.read_bytes()), png


def alpha_composite(cell, png, work, magick):
    if not magick:
        # Portable fallback for systems without ImageMagick. The unpacked
        # original 2-bit mask is MSB first; alpha levels match the IM recipe.
        with Image.open(png) as src:
            image = src.convert("RGBA")
        levels = bytes(((b >> shift) & 3) * 85 for b in cell.mask for shift in (6, 4, 2, 0))
        image.putalpha(Image.frombytes("L", (cell.width, cell.height), levels))
        canvas = Image.new("RGBA", (352, 367))
        canvas.alpha_composite(image, (cell.xpos, cell.ypos))
        return canvas
    stem = work / f"{cell.entry}_{cell.frame}"
    mask = stem.with_suffix(".gray")
    mask.write_bytes(cell.mask)
    out = stem.with_suffix(".png")
    run(
        [
            magick,
            "-background",
            "none",
            "(",
            "xc:none",
            "-extent",
            "352x367",
            ")",
            "(",
            png,
            "(",
            "-depth",
            "2",
            "-size",
            f"{cell.width}x{cell.height}",
            mask,
            "-alpha",
            "off",
            ")",
            "-compose",
            "copy-opacity",
            "-composite",
            ")",
            "-geometry",
            f"{cell.xpos:+d}{cell.ypos:+d}",
            "-compose",
            "over",
            "-composite",
            out,
        ],
        cwd=work,
    )
    mask.unlink()
    with Image.open(out) as im:
        if im.size != (352, 367):
            raise ValueError("composite dimensions mismatch")
        return im.convert("RGBA")


def verify_exe_table(exe, entries):
    raw = exe.read_bytes()
    if len(raw) < 2048 or raw[:8] != b"PS-X EXE":
        raise ValueError("not PS-X EXE")
    load, declared = struct.unpack_from("<II", raw, 0x18)
    pos = 2048 + 0x80098D10 - load
    if not 2048 <= pos or pos + 59 * 8 > len(raw) or pos + 59 * 8 > 2048 + declared:
        raise ValueError("original LAPK file table outside executable")
    expected = [
        dict(offset=o * 2048, size=s) for o, s in struct.iter_unpack("<II", raw[pos : pos + 59 * 8])
    ]
    if entries != expected:
        raise ValueError("original executable LAPK table disagrees with pinned metadata")


def extract(lapk, table, jar, out, jobs=2, exe=None):
    if out.exists():
        raise ValueError("output already exists, no overwrite")
    if not 1 <= jobs <= 4:
        raise ValueError("jobs must be 1..4")
    if lapk.stat().st_size != LAPK_SIZE or sha(lapk.read_bytes()) != LAPK_SHA:
        raise ValueError("source LAPKS.BIN does not match verified original discs")
    entries = json.loads(table.read_text())
    cells = list(parse_lapk(lapk.read_bytes(), entries))
    if len(entries) != 59:
        raise ValueError("unexpected LAPK entry count")
    if exe is not None:
        verify_exe_table(exe, entries)
    magick = shutil.which("magick")
    if not shutil.which("java") or not jar.is_file():
        raise ValueError("require local java and Lain-aware jPSXdec jar")
    # Deduplicate bitstreams before expensive JVM calls, but keep decoded-PNG
    # deduplication in original frame order, as upstream does.
    keys = [sha(struct.pack("<HH", c.width, c.height) + c.bitstream) for c in cells]
    unique = {}
    for key, c in zip(keys, cells):
        unique.setdefault(key, c)
    out.parent.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(out.parent).free < 512 * 1024 * 1024:
        raise ValueError("require 512 MiB working disk reserve")
    with tempfile.TemporaryDirectory(prefix=".lapk-decode-", dir=out.parent) as tmp:
        tmp = Path(tmp)
        work = tmp / "bitstreams"
        work.mkdir()
        stage = tmp / "sheets"
        stage.mkdir()
        alpha = tmp / "alpha"
        alpha.mkdir()
        decoded = {}
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            futures = {pool.submit(decode, c, k, work, jar): k for k, c in unique.items()}
            for n, f in enumerate(concurrent.futures.as_completed(futures), 1):
                decoded[futures[f]] = f.result()
                if n % 64 == 0:
                    print(f"Decoded {n}/{len(unique)} distinct bitstreams", flush=True)
        seen = {}
        counts = [0, 0]
        sheets = [None, None]
        manifest = []
        for i, (c, k) in enumerate(zip(cells, keys)):
            digest, png = decoded[k]
            if digest in seen:
                kind, index = seen[digest]
            else:
                kind = int(c.entry in TALK)
                index = counts[kind]
                counts[kind] += 1
                seen[digest] = (kind, index)
                slot = index % 25
                if slot == 0:
                    sheets[kind] = Image.new("RGBA", (2048, 2048))
                image = alpha_composite(c, png, alpha, magick)
                # Copy pixels including alpha, not alpha-over again.
                sheets[kind].paste(image, ((slot % 5) * 352, (slot // 5) * 367))
                if slot == 24:
                    name = ("lain_talk_frames" if kind else "lain_frames") + f"_{index//25}.png"
                    sheets[kind].save(stage / name)
                    sheets[kind] = None
            manifest.append(
                dict(
                    entry=c.entry,
                    frame=c.frame,
                    param=c.param,
                    sheet="talk" if kind else "lain",
                    id=index,
                    decoded_png_sha256=digest,
                )
            )
        if tuple(counts) != EXPECTED:
            raise ValueError(f"unexpected source frame ID counts {counts}, expected {EXPECTED}")
        for kind, sheet in enumerate(sheets):
            if sheet is not None:
                name = (
                    "lain_talk_frames" if kind else "lain_frames"
                ) + f"_{(counts[kind]-1)//25}.png"
                sheet.save(stage / name)
        (stage / "lapk_manifest.json").write_text(
            json.dumps(
                {
                    "source_sha256": LAPK_SHA,
                    "decoder_jar_sha256": sha(jar.read_bytes()),
                    "exe_lapk_table_verified": exe is not None,
                    "alpha_backend": "imagemagick" if magick else "pillow",
                    "counts": counts,
                    "cells": manifest,
                },
                indent=2,
            )
            + "\n"
        )
        stage.rename(out)
    print(
        json.dumps(
            {
                "cells": len(cells),
                "distinct_bitstreams": len(unique),
                "original_ids": counts,
                "sheets": len(list(out.glob("*.png"))),
            }
        )
    )


def pack(sheetdir, animations, out):
    from prepare_motion import compile_motion, KINDS

    if out.exists():
        raise ValueError("pack output already exists")
    out.mkdir(parents=True)
    rows = []
    try:
        for kinds, name in (
            [(KINDS, "movement.lvm")]
            + [((k,), f"anim{k:02d}.lvi") for k in IDLE]
            + [((k,), f"selection{k:02d}.lvi") for k in SELECT]
        ):
            blob = compile_motion(sheetdir, animations, kinds)
            (out / name).write_bytes(blob)
            rows.append(
                dict(
                    name=name,
                    kinds=kinds,
                    size=len(blob),
                    sha256=sha(blob),
                    frames=struct.unpack_from("<H", blob, 4)[0],
                )
            )
        (out / "pack_manifest.json").write_text(json.dumps(rows, indent=2) + "\n")
    except Exception:
        # Only new location is created by this tool; preserve partials for diagnosis.
        raise
    print(json.dumps({"packs": len(rows), "bytes": sum(x["size"] for x in rows)}))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sp = ap.add_subparsers(dest="mode", required=True)
    p = sp.add_parser("extract")
    for s in ("lapk", "table", "jar", "output"):
        p.add_argument(s, type=Path)
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument(
        "--exe",
        type=Path,
        help="verify all 59 original file-table entries in the extracted executable",
    )
    p = sp.add_parser("pack")
    for s in ("sheets", "animations", "output"):
        p.add_argument(s, type=Path)
    a = ap.parse_args()
    try:
        if a.mode == "extract":
            extract(
                a.lapk.resolve(),
                a.table.resolve(),
                a.jar.resolve(),
                a.output.resolve(),
                a.jobs,
                a.exe,
            )
        else:
            pack(a.sheets.resolve(), a.animations.resolve(), a.output.resolve())
    except (OSError, ValueError, struct.error, subprocess.TimeoutExpired) as e:
        ap.error(str(e))


if __name__ == "__main__":
    main()
