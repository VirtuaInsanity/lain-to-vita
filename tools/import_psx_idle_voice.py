#!/usr/bin/env python3
"""Import exact original Site B standalone idle voices (private discs only)."""

import argparse, json, struct, tempfile
from pathlib import Path
from import_psx_archive import image_read
from import_psx_corpus import (
    OriginalDiscs,
    Source,
    check_free,
    extract_xa_group,
    build_audio,
    validate_completed,
    apply_lock,
    MIB,
)

BASE = 0x800A5F7C
SLIDES = 0x800731F8
MEDIA = 0x80071A68
NODES = 0x80073F98
ITEMS = tuple(f"BV{i:02}" for i in range(10))
NAMES = (
    "GaTE01",
    "GaTE02",
    "GaTE03",
    "GaTE04",
    "P2-01",
    "P2-02",
    "P2-03",
    "P2-04",
    "P2-05",
    "P2-06",
)
TRIPLES = (
    (220, 232, 132),
    (122, 136, 464),
    (394, 389, 401),
    (387, 345, 350),
    (353, 333, 320),
    (294, 296, 298),
    (297, 289, 283),
    (218, 209, 234),
    (217, 214, 228),
    (224, 212, 242),
)


def table(exe):
    bases = struct.unpack("<3H", image_read(exe, BASE, 6))
    if bases != (169, 699, 0):
        raise ValueError("original idle voice bases differ")
    out = {}
    for i, item in enumerate(ITEMS):
        mid = bases[1] + i
        triple = struct.unpack("<3H", image_read(exe, SLIDES + 60 + i * 6, 6))
        track, channel, _, _ = struct.unpack("<4H", image_read(exe, MEDIA + mid * 8, 8))
        node = image_read(exe, NODES + mid * 40, 40)
        name = node[:8].split(b"\0", 1)[0].decode("ascii")
        if (track, channel, triple, name, struct.unpack_from("<H", node, 28)[0]) != (
            21,
            i + 5,
            TRIPLES[i],
            NAMES[i],
            mid,
        ):
            raise ValueError(f"original idle voice identity differs: {item}")
        row = {
            "source": {
                "id": item,
                "name": name,
                "site": "B",
                "level": 1,
                "type": 3,
                "image_table_indices": list(triple),
            },
            "world_column": 0,
            "kind": "audio",
        }
        out[item] = Source(row, 2, "XA/LAIN21.XA", channel)
    return out


def run(discs, root, items, apply, limit, reserve, scratch_limit):
    sources = table(discs.exes[2])
    if table(discs.exes[1]) != sources:
        raise ValueError("disc executables disagree")
    selected = [sources[i] for i in items]
    report = {
        s.id: {**discs.source_meta(s), "slides": s.row["source"]["image_table_indices"]}
        for s in selected
    }
    if not apply:
        return report
    if root.is_symlink():
        raise ValueError("refuse symlink root")
    root.mkdir(parents=True, exist_ok=True)
    with apply_lock(root):
        for folder in (root / "special", root / "special" / "idle"):
            if folder.is_symlink():
                raise ValueError("refuse symlink output")
            folder.mkdir(exist_ok=True)
        idle = root / "special" / "idle"
        pending = []
        budget = [limit]
        for s in selected:
            target = idle / s.id
            if target.exists() or target.is_symlink():
                mf = validate_completed(target, discs.source_meta(s), True)
                if mf.get("source_slides") != 3:
                    raise ValueError("existing original slideshow differs")
                report[s.id]["status"] = "already_complete"
            else:
                pending.append(s)
        if pending:
            _, size = discs.extent(pending[0])
            raw_peak = size // 2048 * 2352
            check_free(root, raw_peak, reserve, scratch_limit)
            with tempfile.TemporaryDirectory(prefix="idle-voice-", dir=idle) as td:
                work = Path(td)
                extracted = extract_xa_group(discs, pending, work)
                for s in pending:
                    raw, count, code, digest = extracted[s.id]
                    staging = work / f"{s.id}.partial"
                    staging.mkdir()
                    mf = build_audio(
                        s,
                        raw,
                        count,
                        code,
                        digest,
                        staging,
                        discs,
                        None,
                        idle / s.id,
                        budget,
                        reserve,
                        scratch_limit - raw_peak,
                    )
                    report[s.id].update(status="imported", duration_ms=mf["duration_ms"])
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("disc1", "disc2", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--item", action="append", choices=ITEMS, required=True)
    p.add_argument("--apply", action="store_true")
    p.add_argument("--verify-exact-disc", action="store_true")
    p.add_argument("--max-output-mib", type=int, default=256)
    p.add_argument("--reserve-mib", type=int, default=512)
    p.add_argument("--scratch-limit-mib", type=int, default=3072)
    a = p.parse_args()
    if (
        not 1 <= len(a.item) <= 4
        or len(set(a.item)) != len(a.item)
        or min(a.max_output_mib, a.reserve_mib, a.scratch_limit_mib) <= 0
    ):
        p.error("1–4 distinct items and positive budgets required")
    with OriginalDiscs({1: a.disc1, 2: a.disc2}, a.verify_exact_disc) as discs:
        result = run(
            discs,
            a.output,
            a.item,
            a.apply,
            a.max_output_mib * MIB,
            a.reserve_mib * MIB,
            a.scratch_limit_mib * MIB,
        )
    print(json.dumps(result, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
