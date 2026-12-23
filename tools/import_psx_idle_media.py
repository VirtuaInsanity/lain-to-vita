#!/usr/bin/env python3
"""Bounded, local-only import of original PS1 INS/PO idle STR videos.

Read both user-owned raw Mode2 discs; never modify originals. No network,
no copyrighted assets in source. A Site-B duplicate is shared only after
byte-identity of ordered Mode2 sector suffixes (offset 16 onwards) is proven.
Raw full-sector hashes are retained independently, since LBA/MSF differs.
"""

import argparse, hashlib, json, os, shutil, struct, tempfile
from pathlib import Path

from import_psx_corpus import (
    OriginalDiscs,
    Source,
    MIB,
    MAX_STR_FRAMES,
    check_free,
    sha_file,
    ceildiv,
    lvc_info,
    wave_frames,
    apply_lock,
)
from prepare_psx_movie import run as decode_movie
from read_psx_disc import SECTOR, SYNC

ITEMS = tuple(f"INS{i:02}" for i in range(1, 23)) + ("PO1", "PO2")
DUPLICATES = frozenset(f"INS{i:02}" for i in range(16, 23))
MAX_BATCH = 4
MAX_RAW = 128 * MIB
MARKER_SHARED = b"LVIB1 shared\n"
MARKER_SEPARATE = b"LVIB1 separate\n"


def locate(discs, item, discno):
    if item not in ITEMS or discno not in (1, 2):
        raise ValueError("invalid original idle identity")
    # The original discs have MOVIE and MOVIE2 trees; resolve exact basename
    # once in the expected disc, never cross-disc fallback.
    matches = [p for p in discs.entries[discno] if p in (f"MOVIE/{item}.STR", f"MOVIE2/{item}.STR")]
    if len(matches) != 1:
        raise ValueError(f"disc {discno}: missing/ambiguous original {item}.STR")
    return Source(
        {"source": {"id": item, "site": "A" if discno == 1 else "B"}}, discno, matches[0], None
    )


def inspect(discs, source, raw=None):
    """Verify original exact contiguous frame IDs, raster and every chunk.

    Hash all 2352-byte sectors and the ordered bytes from offset 16 through
    sector end separately; only the physical sync/address/mode prefix is
    excluded from relocation comparison. This is deliberately conservative:
    even a difference in trailing sector checksum/ECC is treated as a split.
    """
    _, size = discs.extent(source)
    raw_size = size // 2048 * SECTOR
    if not 0 < raw_size <= MAX_RAW:
        raise ValueError("idle STR raw extent exceeds bounded limit")
    frames = {}
    raster = None
    audio = 0
    sectors = 0
    digest = hashlib.sha256()
    normalized = hashlib.sha256()
    out = raw.open("xb") if raw is not None else None
    try:
        for sector in discs.sectors(source):
            if (
                len(sector) != SECTOR
                or sector[:12] != SYNC
                or sector[15] != 2
                or sector[16:20] != sector[20:24]
            ):
                raise ValueError("invalid original Mode2 sector")
            if out is not None:
                out.write(sector)
            digest.update(sector)
            normalized.update(sector[16:])
            sectors += 1
            if sector[18] & 4:
                audio += 1
                continue
            if struct.unpack_from("<I", sector, 24)[0] != 0x80010160:
                continue
            chunk, count, frame, used, w, h = struct.unpack_from("<HHIIHH", sector, 28)
            if (
                not 0 <= frame <= MAX_STR_FRAMES
                or not 1 <= count <= 1024
                or chunk >= count
                or not 0 < used <= count * SECTOR
                or not (0 < w <= 320 and 0 < h <= 240)
            ):
                raise ValueError("invalid original STR frame/chunk/raster")
            if raster is not None and raster != (w, h):
                raise ValueError("original STR raster changes midstream")
            raster = (w, h)
            info = frames.setdefault(frame, (count, used, set()))
            if info[:2] != (count, used) or chunk in info[2]:
                raise ValueError("inconsistent/duplicate STR chunk")
            info[2].add(chunk)
    finally:
        if out is not None:
            out.close()
    if sectors * SECTOR != raw_size:
        raise ValueError("source raw extent size mismatch")
    if (
        not frames
        or len(frames) > MAX_STR_FRAMES
        or len(frames) != max(frames) - min(frames) + 1
        or any(len(chunks) != count for count, _, chunks in frames.values())
    ):
        raise ValueError("missing/discontinuous original STR frame/chunk")
    return {
        "source": discs.source_meta(source),
        "raw_sha256": digest.hexdigest(),
        "mode2_bytes_16plus_sha256": normalized.hexdigest(),
        "raw_sectors": sectors,
        "audio_sectors": audio,
        "frame_first": min(frames),
        "frame_last": max(frames),
        "frame_count": len(frames),
        "raster": list(raster),
    }


def describe(discs, item, tmp=None):
    ns = (1, 2) if item in DUPLICATES else (2,) if item.startswith("PO") else (1,)
    refs = []
    for discno in ns:
        source = locate(discs, item, discno)
        raw = None if tmp is None else tmp / f"{item}-{discno}.str"
        refs.append(inspect(discs, source, raw))
    shared = None
    if len(refs) == 2:
        a, b = refs
        shared = (
            a["raw_sectors"] == b["raw_sectors"]
            and a["mode2_bytes_16plus_sha256"] == b["mode2_bytes_16plus_sha256"]
        )
    return {
        "format": 1,
        "id": item,
        "refs": refs,
        "duplicate_mode2_payload_identical": shared,
        "duplicate_full_raw_identical": (
            None if shared is None else refs[0]["raw_sha256"] == refs[1]["raw_sha256"]
        ),
    }


def variants(desc):
    if desc["duplicate_mode2_payload_identical"] is False:
        return [(desc["id"], 1, [desc["refs"][0]]), (desc["id"] + "-b", 2, [desc["refs"][1]])]
    return [(desc["id"], desc["refs"][0]["source"]["disc"], desc["refs"])]


def _exists(path):
    return path.exists() or path.is_symlink()


def json_bytes(v):
    return (json.dumps(v, sort_keys=True, indent=2) + "\n").encode("utf-8")


def exact_or_absent(path, payload):
    if _exists(path):
        if (
            not path.is_file()
            or path.is_symlink()
            or path.stat().st_size != len(payload)
            or path.read_bytes() != payload
        ):
            raise ValueError(f"existing original identity differs: {path.name}")
        return True
    return False


def put_exact(path, payload):
    if exact_or_absent(path, payload):
        return
    with path.open("xb") as out:
        out.write(payload)


def check_variant(root, stem, refs):
    """Never touch an unmanaged or changed existing output."""
    mf = root / f"{stem}.original-import.json"
    video = root / f"{stem}.lvc"
    audio = root / f"{stem}.wav"
    if not any(_exists(p) for p in (mf, video, audio)):
        return None
    if not mf.is_file() or mf.is_symlink() or mf.stat().st_size > MIB:
        raise ValueError(f"existing {stem} has no verified manifest; refuse overwrite")
    m = json.loads(mf.read_text(encoding="utf-8"))
    if (
        not isinstance(m, dict)
        or m.get("format") != 1
        or m.get("stem") != stem
        or m.get("refs") != refs
    ):
        raise ValueError(f"existing original source identity differs: {stem}")
    files = m.get("files")
    wanted = {video.name}
    if refs[0]["audio_sectors"]:
        wanted.add(audio.name)
    if (
        not isinstance(files, dict)
        or set(files) != wanted
        or (_exists(audio) and audio.name not in wanted)
    ):
        raise ValueError(f"invalid existing STR manifest paths: {stem}")
    for name, row in files.items():
        p = root / name
        if (
            not isinstance(row, dict)
            or not p.is_file()
            or p.is_symlink()
            or p.stat().st_size != row.get("bytes")
            or sha_file(p) != row.get("sha256")
        ):
            raise ValueError(f"changed/unverified existing STR output: {name}")
    w, h, r, d, n = lvc_info(video)
    if (
        [w, h] != refs[0]["raster"]
        or n != refs[0]["frame_count"]
        or [r, d] != m.get("video_rate")
        or n != m.get("video_frames")
    ):
        raise ValueError(f"existing STR native metadata mismatch: {stem}")
    if refs[0]["audio_sectors"] and wave_frames(audio)[0] != m.get("audio_frames"):
        raise ValueError(f"existing STR PCM metadata mismatch: {stem}")
    return m


def route_paths(root, desc):
    split = desc["duplicate_mode2_payload_identical"]
    if split is None:
        return ()
    marker = root / f'{desc["id"]}-b.route'
    meta = root / f'{desc["id"]}.original-route.json'
    return ((meta, json_bytes(desc)), (marker, MARKER_SHARED if split else MARKER_SEPARATE))


def validate_route(root, desc):
    for p, b in route_paths(root, desc):
        exact_or_absent(p, b)
    if desc["duplicate_mode2_payload_identical"] is True:
        for p in (
            root / f'{desc["id"]}-b.lvc',
            root / f'{desc["id"]}-b.wav',
            root / f'{desc["id"]}-b.original-import.json',
        ):
            if _exists(p):
                raise ValueError("verified shared original but unmanaged Site-B output exists")


def publish_variant(root, stem, refs, raw, tmp, jar, budget, reserve, scratch_limit):
    old = check_variant(root, stem, refs)
    if old is not None:
        print(f"{stem}: already imported; original manifest and file hashes match")
        return old
    ref = refs[0]
    w, h = ref["raster"]
    rgb = ref["frame_count"] * w * h * 3
    # Conservative concurrent RGB AVI/LVC2/LVC3 + PCM and sync padding.
    audio_est = ref["audio_sectors"] * 40960 + (32 * MIB if ref["audio_sectors"] else 0)
    prior_files = sum(p.stat().st_size for p in tmp.rglob("*") if p.is_file())
    peak = prior_files + 3 * rgb + 3 * audio_est + 64 * MIB
    check_free(root, peak, reserve, scratch_limit)
    if rgb + audio_est > budget[0]:
        raise ValueError("remaining output budget too small for bounded worst-case RGB/PCM")
    decoded = tmp / f"decoded-{stem}"
    decode_movie(jar, raw, decoded)
    video = decoded / "movie.lvc"
    audio = decoded / "movie.wav"
    out_w, out_h, rate, den, count = lvc_info(video)
    if [out_w, out_h] != ref["raster"] or count != ref["frame_count"]:
        raise ValueError("decoded STR frame count/raster differs from raw source")
    if bool(ref["audio_sectors"]) != audio.is_file():
        raise ValueError("decoder omitted/added original audio stream")
    output = {f"{stem}.lvc": video}
    frames = 0
    if audio.is_file():
        frames, _ = wave_frames(audio)
        output[f"{stem}.wav"] = audio
    m = {
        "format": 1,
        "stem": stem,
        "refs": refs,
        "video_frames": count,
        "video_rate": [rate, den],
        "video_raster": [out_w, out_h],
        "audio_frames": frames,
        "duration_ms": max(ceildiv(count * den * 1000, rate), ceildiv(frames * 1000, 48000)),
        "files": {n: {"bytes": p.stat().st_size, "sha256": sha_file(p)} for n, p in output.items()},
    }
    encoded = json_bytes(m)
    total = sum(r["bytes"] for r in m["files"].values()) + len(encoded)
    if total > budget[0]:
        raise ValueError("actual original STR output exceeds remaining budget")
    # Exclusive create, no replace, no destructive path. Manifest is last;
    # interrupted copies remain visibly unmanaged and cannot be overwritten.
    for name, p in output.items():
        dst = root / name
        with p.open("rb") as inp, dst.open("xb") as out:
            shutil.copyfileobj(inp, out, 1024 * 1024)
        if sha_file(dst) != m["files"][name]["sha256"]:
            raise ValueError(f"published file hash mismatch: {name}")
    put_exact(root / f"{stem}.original-import.json", encoded)
    budget[0] -= total
    print(
        f"{stem}: original STR {count} frames, {out_w}×{out_h}, {rate}/{den} fps, {frames} PCM frames"
    )
    return m


def run(
    disc1,
    disc2,
    output,
    items,
    jar=None,
    apply=False,
    verify_exact=False,
    output_limit=1024 * MIB,
    reserve=512 * MIB,
    scratch_limit=3072 * MIB,
):
    if not 1 <= len(items) <= MAX_BATCH or len(set(items)) != len(items) or set(items) - set(ITEMS):
        raise ValueError(f"select one to {MAX_BATCH} distinct INS01..22/PO1..2 items")
    root = output.resolve() / "special" / "idle"
    if apply and (jar is None or not jar.is_file()):
        raise ValueError("apply requires the existing local Lain-aware --jar")
    if min(output_limit, reserve, scratch_limit) <= 0:
        raise ValueError("resource limits must be positive")
    with OriginalDiscs({1: disc1, 2: disc2}, verify_exact) as discs:
        if not apply:
            return [describe(discs, item) for item in items]
        root.mkdir(parents=True, exist_ok=True)
        results = []
        budget = [output_limit]
        with apply_lock(root):
            for item in items:
                ns = (1, 2) if item in DUPLICATES else (2,) if item.startswith("PO") else (1,)
                raw_need = sum(discs.extent(locate(discs, item, n))[1] // 2048 * SECTOR for n in ns)
                if raw_need > 2 * MAX_RAW:
                    raise ValueError("selected raw STR extent too large")
                check_free(root, raw_need, reserve, scratch_limit)
                with tempfile.TemporaryDirectory(prefix=".idle-str-", dir=root) as td:
                    tmp = Path(td)
                    desc = describe(discs, item, tmp)
                    validate_route(root, desc)
                    plans = variants(desc)
                    for stem, n, refs in plans:
                        check_variant(root, stem, refs)
                    # A proven divergent marker must precede publication of
                    # common or B-only media. Interrupted imports fail closed.
                    if desc["duplicate_mode2_payload_identical"] is False:
                        for p, b in route_paths(root, desc):
                            put_exact(p, b)
                    for stem, n, refs in plans:
                        publish_variant(
                            root,
                            stem,
                            refs,
                            tmp / f"{item}-{n}.str",
                            tmp,
                            jar,
                            budget,
                            reserve,
                            scratch_limit,
                        )
                    if desc["duplicate_mode2_payload_identical"] is True:
                        for p, b in route_paths(root, desc):
                            put_exact(p, b)
                    results.append(desc)
        return results


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for n in ("disc1", "disc2", "output"):
        p.add_argument("--" + n, type=Path, required=True)
    p.add_argument("--item", action="append", choices=ITEMS, required=True)
    p.add_argument("--jar", type=Path)
    p.add_argument("--apply", action="store_true")
    p.add_argument("--verify-exact-disc", action="store_true")
    p.add_argument("--max-output-mib", type=int, default=1024)
    p.add_argument("--reserve-mib", type=int, default=512)
    p.add_argument("--scratch-limit-mib", type=int, default=3072)
    a = p.parse_args()
    try:
        print(
            json.dumps(
                run(
                    a.disc1,
                    a.disc2,
                    a.output,
                    a.item,
                    a.jar,
                    a.apply,
                    a.verify_exact_disc,
                    a.max_output_mib * MIB,
                    a.reserve_mib * MIB,
                    a.scratch_limit_mib * MIB,
                ),
                indent=2,
                sort_keys=True,
            )
        )
    except (ValueError, OSError) as e:
        p.error(str(e))
