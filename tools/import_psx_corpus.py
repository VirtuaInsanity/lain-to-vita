#!/usr/bin/env python3
"""Import original, locally owned PS1 node media into a private Vita archive.

Default is read-only catalog/inventory planning. Apply deliberately in bounded
batches; source files are opened only for reading, and completed nodes are never
overwritten. Requires the separately obtained local reference checkout and, for
STR, its local Lain-aware jPSXdec jar.
"""

import argparse
from collections import defaultdict, Counter
from contextlib import ExitStack, contextmanager
from dataclasses import dataclass
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import wave

from compile_site import compile_catalog
from import_content import MAX_TIME, field, webvtt
from import_laintsx import index, local, LAYOUT, SAFE_ID
from import_psx_archive import record, napk, SITE_B_TABLE
from read_psx_disc import Disc, SECTOR

SITE_INFO = {
    "A": (1, "SLPS_016.03", "SITEA.BIN", 0x8009A460, 790),
    "B": (2, "SLPS_016.04", "SITEB.BIN", SITE_B_TABLE, 558),
}
EXE_SHA = "33e8e8f8ae7eea1a94d392dc851f639090633bcfb037de164ac5c3a39ef02f95"
VERIFIED_DISC_SHA = {
    1: "8d5945945a23551a92edf10a2f852946ae579906faa4a015213afdb3aeb0ca14",
    2: "a7393736ec32cc6d834c33ad6f7ca7b6f4b9847e032f1f7a7a2c3fb891bb0aa6",
}
MIB = 1024 * 1024
MAX_BATCH = 8
MANIFEST = "original-import.json"
AUDIO_RE = re.compile(r"LAIN(\d\d)\.XA\[(\d{1,2})\]")
VIDEO_RE = re.compile(r"(F\d{3})\.STR\[0\]")
MAX_STR_FRAMES = 12000
FF = ("ffmpeg", "-v", "error", "-xerror", "-nostdin", "-protocol_whitelist", "file,pipe")


def sha_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha_file(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for part in iter(lambda: f.read(1024 * 1024), b""):
            h.update(part)
    return h.hexdigest()


def ceildiv(a, b):
    return (a + b - 1) // b


@dataclass(frozen=True)
class Source:
    row: dict
    disc: int
    entry: str | None
    channel: int | None

    @property
    def id(self):
        return self.row["source"]["id"]

    @property
    def site(self):
        return self.row["source"]["site"]

    @property
    def kind(self):
        return "special" if self.entry is None else "xa" if self.channel is not None else "str"


def route(row):
    """Use source site, not first matching filename on either disc."""
    n = row["source"]
    site = n["site"]
    if site not in SITE_INFO or not SAFE_ID.fullmatch(n["id"]):
        raise ValueError("invalid source identity")
    disc = SITE_INFO[site][0]
    if row["media"] is None:
        return Source(row, disc, None, None)
    media = n["media_file"]
    audio = AUDIO_RE.fullmatch(media)
    if audio:
        track, ch = map(int, audio.groups())
        if not (1 <= track <= 13 if site == "A" else 14 <= track <= 21) or not 0 <= ch < 32:
            raise ValueError(f"{n['id']}: original XA does not belong to site {site}")
        return Source(row, disc, f"XA/LAIN{track:02}.XA", ch)
    video = VIDEO_RE.fullmatch(media)
    if video:
        return Source(row, disc, f"MOVIE/{video.group(1)}.STR", None)
    raise ValueError(f"{n['id']}: unsupported media format {media}")


class OriginalDiscs:
    """Cache ISO directory metadata and original archive table per opened disc."""

    def __init__(self, paths, verify_exact=False):
        self.discs = {}
        self.entries = {}
        self.exes = {}
        self.archives = {}
        try:
            for site, (discno, exe_name, site_name, *_rest) in SITE_INFO.items():
                if verify_exact and sha_file(paths[discno]) != VERIFIED_DISC_SHA[discno]:
                    raise ValueError(f"disc {discno}: full original image SHA256 mismatch")
                d = Disc(paths[discno])
                self.discs[discno] = d
                entries = {}
                for name, start, size in d.list():
                    if name in entries:
                        raise ValueError(f"duplicate ISO path {name}")
                    if not 0 < size <= d.n * 2048 or start + ceildiv(size, 2048) > d.n:
                        raise ValueError(f"invalid ISO extent {name}")
                    entries[name] = (start, size)
                self.entries[discno] = entries
                if exe_name not in entries or site_name not in entries:
                    raise ValueError(f"disc {discno} missing original {site} identity")
                lba, size = entries[exe_name]
                if size != 618496:
                    raise ValueError(f"disc {discno}: unexpected PS-X EXE size")
                exe = d.read(lba, size)
                if sha_bytes(exe) != EXE_SHA:
                    raise ValueError(f"disc {discno}: original PS-X EXE hash mismatch")
                self.exes[discno] = exe
        except Exception:
            self.close()
            raise

    def close(self):
        for disc in self.discs.values():
            disc.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def extent(self, source):
        # No cross-disc fallback, even if an identically named item is present.
        extent = self.entries[source.disc].get(source.entry)
        if extent is None:
            raise ValueError(f"{source.id}: missing {source.entry} on original disc {source.disc}")
        lba, size = extent
        if size % 2048:
            raise ValueError(f"{source.id}: source media extent not sector-aligned")
        return lba, size

    def sectors(self, source):
        lba, size = self.extent(source)
        for i in range(lba, lba + size // 2048):
            yield self.discs[source.disc].raw(i)

    def source_meta(self, source):
        lba, size = self.extent(source)
        return {
            "disc": source.disc,
            "disc_sectors": self.discs[source.disc].n,
            "site": source.site,
            "entry": source.entry,
            "lba": lba,
            "logical_size": size,
            "channel": source.channel,
            "exe_sha256": EXE_SHA,
        }

    def slide(self, source, image_id):
        from prepare_psx_slide import tim_image

        discno, _, site_name, table, count = SITE_INFO[source.site]
        if image_id is None or type(image_id) is not int:
            raise ValueError("invalid image index")
        if discno not in self.archives:
            lba, size = self.entries[discno][site_name]
            if size > 64 * MIB:
                raise ValueError("original site archive too large")
            self.archives[discno] = self.discs[discno].read(lba, size)
        raw = record(self.exes[discno], self.archives[discno], table, image_id, count)
        return tim_image(napk(raw) if raw[:4] == b"napk" else raw)


def plan(sources, discs=None):
    rows = []
    for src in sources:
        r = {
            "id": src.id,
            "site": src.site,
            "disc": src.disc,
            "entry": src.entry,
            "channel": src.channel,
            "kind": src.kind,
        }
        if src.entry and discs is not None:
            try:
                lba, size = discs.extent(src)
                r.update(status="present", lba=lba, logical_size=size)
            except ValueError as exc:
                r.update(status="missing", reason=str(exc))
        else:
            r["status"] = "special" if src.entry is None else "not_checked"
        rows.append(r)
    return {
        "counts": dict(Counter(r["kind"] for r in rows)),
        "statuses": dict(Counter(r["status"] for r in rows)),
        "nodes": rows,
    }


def check_free(path, need, reserve, scratch_limit):
    if need > scratch_limit:
        raise ValueError(f"predicted peak {ceildiv(need, MIB)} MiB exceeds --scratch-limit-mib")
    if shutil.disk_usage(path).free < need + reserve:
        raise ValueError(f"need {ceildiv(need, MIB)} MiB plus free-space reserve")


def output_entries(folder):
    return {
        str(p.relative_to(folder).as_posix()): {"bytes": p.stat().st_size, "sha256": sha_file(p)}
        for p in sorted(folder.rglob("*"))
        if p.is_file() and p.name != MANIFEST
    }


def validate_completed(folder, source_meta, verify=False):
    """Never overwrite an unrecognized or changed prior node directory."""
    if not folder.is_dir() or folder.is_symlink():
        raise ValueError(f"invalid existing node directory {folder.name}")
    mf = folder / MANIFEST
    if not mf.is_file() or mf.is_symlink() or mf.stat().st_size > MIB:
        raise ValueError(f"no trusted import manifest in existing node {folder.name}")
    manifest = json.loads(mf.read_text(encoding="utf-8"))
    if not isinstance(manifest, dict):
        raise ValueError(f"invalid import manifest object: {folder.name}")
    if type(manifest.get("duration_ms")) is not int or not 0 < manifest["duration_ms"] <= MAX_TIME:
        raise ValueError(f"invalid import manifest duration: {folder.name}")
    expected = manifest.get("files")
    if (
        manifest.get("format") != 1
        or manifest.get("id") != folder.name
        or manifest.get("source") != source_meta
        or not isinstance(expected, dict)
        or not expected
        or not re.fullmatch("[0-9a-f]{64}", manifest.get("source_sha256", ""))
    ):
        raise ValueError(f"existing node metadata differs: {folder.name}")
    wav_rel, flac_rel = f"audio/{folder.name}.wav", f"audio/{folder.name}.flac"
    valid_paths = {"content.tsv", "media.lvb", wav_rel, flac_rel, f"video/{folder.name}.lvc"}
    if (
        "content.tsv" not in expected
        or set(expected) - valid_paths
        or not any(p.startswith(("audio/", "video/")) for p in expected)
        or (wav_rel in expected and flac_rel in expected)
    ):
        raise ValueError(f"invalid manifest paths: {folder.name}")
    if flac_rel in expected:
        encoding = manifest.get("audio_encoding")
        if (
            not isinstance(encoding, dict)
            or encoding.get("codec") != "flac"
            or not all(
                isinstance(encoding.get(k), str) and re.fullmatch("[0-9a-f]{64}", encoding[k])
                for k in ("pcm_sha256", "source_wav_sha256")
            )
        ):
            raise ValueError(f"invalid FLAC provenance metadata: {folder.name}")
    for rel, desc in expected.items():
        p = folder / rel
        if (
            not p.is_file()
            or p.is_symlink()
            or p.resolve() != folder.resolve() / rel
            or not isinstance(desc, dict)
            or p.stat().st_size != desc.get("bytes")
            or not re.fullmatch("[0-9a-f]{64}", desc.get("sha256", ""))
        ):
            raise ValueError(f"existing file missing or changed: {folder.name}/{rel}")
        if verify and sha_file(p) != desc["sha256"]:
            raise ValueError(f"existing file hash mismatch: {folder.name}/{rel}")
    return manifest


def audit_completed(sources, discs, nodes, verify):
    rows = []
    for s in sources:
        if s.kind == "special":
            rows.append({"id": s.id, "status": "special"})
            continue
        target = nodes / s.id
        if not target.exists() and not target.is_symlink():
            rows.append({"id": s.id, "status": "not_imported"})
            continue
        try:
            manifest = validate_completed(target, discs.source_meta(s), verify)
            rows.append(
                {
                    "id": s.id,
                    "status": "hash_verified" if verify else "metadata_verified",
                    "duration_ms": manifest["duration_ms"],
                }
            )
        except (OSError, ValueError, KeyError, TypeError) as exc:
            rows.append({"id": s.id, "status": "invalid", "reason": str(exc)})
    return {"statuses": dict(Counter(r["status"] for r in rows)), "nodes": rows}


def choose(sources, named, count, nodes, discs):
    by_id = {s.id: s for s in sources}
    if named:
        if len(set(named)) != len(named) or set(named) - by_id.keys():
            raise ValueError("unknown or duplicate --node identifiers")
        return [by_id[id_] for id_ in named]
    selected = []
    for s in sources:
        if s.kind == "special":
            continue
        target = nodes / s.id
        if target.exists() or target.is_symlink():
            validate_completed(target, discs.source_meta(s))
        else:
            selected.append(s)
            if len(selected) >= count:
                break
    return selected


def pcm_config(coding):
    """CD-XA 4-/8-bit, mono/stereo, full/half sample rate."""
    if coding & ~0x55:
        raise ValueError(f"unsupported XA coding byte: {coding:#x}")
    channels = 2 if coding & 1 else 1
    rate = 18900 if coding & 4 else 37800
    samples = 4032 // (2 if coding & 16 else 1) // channels
    return channels, rate, samples


def wave_frames(path):
    with wave.open(str(path), "rb") as wav:
        if (
            wav.getframerate() != 48000
            or wav.getsampwidth() != 2
            or wav.getnchannels() not in (1, 2)
        ):
            raise ValueError("not 48 kHz PCM16 mono/stereo")
        frames, channels = wav.getnframes(), wav.getnchannels()
        if not 0 < frames <= MAX_TIME * 48:
            raise ValueError("invalid audio duration")
        actual = 0
        while True:
            block = wav.readframes(65536)
            if not block:
                break
            actual += len(block)
        if actual != frames * channels * 2:
            raise ValueError("truncated WAV")
    return frames, channels


def lvc_info(path):
    with path.open("rb") as f:
        h = f.read(24)
        if len(h) != 24:
            raise ValueError("short LVC")
        magic, w, h, rate, den, count, reserved = struct.unpack("<4sHHIIII", h)
        if (
            magic != b"LVC3"
            or reserved
            or not 0 < count <= MAX_STR_FRAMES
            or not (0 < w <= 320 and 0 < h <= 240 and 0 < den and 0 < rate <= 30 * den)
        ):
            raise ValueError("expected valid LVC3")
        raw_offsets = f.read(4 * (count + 1))
        if len(raw_offsets) != 4 * (count + 1):
            raise ValueError("truncated LVC3 offset table")
        offsets = struct.unpack("<" + "I" * (count + 1), raw_offsets)
        if (
            offsets[0] != 24 + 4 * (count + 1)
            or offsets[-1] != path.stat().st_size
            or any(not 0 < b - a <= 1 + w * h * 3 for a, b in zip(offsets, offsets[1:]))
        ):
            raise ValueError("invalid LVC3 offsets")
        return w, h, rate, den, count


def content_tsv(source, staging, duration, public):
    n = source.row["source"]
    title = field(n["name"], 48)
    rows = [
        "LVCONTENT1",
        "\t".join(
            map(
                str,
                (
                    "N",
                    source.id,
                    max(1, n["level"]),
                    source.row["world_column"],
                    duration,
                    "-",
                    source.row["kind"],
                    title,
                ),
            )
        ),
    ]
    imported = []
    if public is not None:
        for lang in ("en", "ru"):
            track = local(public, source.row["tracks"][lang])
            if not track.is_file():
                continue
            # TaK/Ere transcript tails can extend slightly after audio; preserve
            # exact extant intervals except a narrowly bounded trailing clamp.
            limit = min(MAX_TIME, duration + 200) if n["type"] == 6 else duration
            for begin, end, caption in webvtt(track, limit):
                if begin < duration:
                    rows.append(f"C\t{source.id}\t{lang}\t{begin}\t{min(duration,end)}\t{caption}")
            imported.append(lang)
    if len(rows) - 2 > 512:
        raise ValueError("subtitle cue capacity exceeded")
    (staging / "content.tsv").write_text("\n".join(rows) + "\n", encoding="utf-8")
    return imported


def finish_node(src, staging, target, discs, digest, duration, public, extras, budget):
    if not 0 < duration <= MAX_TIME:
        raise ValueError("media duration outside native range")
    captions = content_tsv(src, staging, duration, public)
    entries = output_entries(staging)
    total = sum(x["bytes"] for x in entries.values())
    manifest = {
        "format": 1,
        "id": src.id,
        "source": discs.source_meta(src),
        "source_sha256": digest,
        "duration_ms": duration,
        "subtitle_languages": captions,
        "files": entries,
        **extras,
    }
    encoded = json.dumps(manifest, sort_keys=True, indent=2) + "\n"
    total += len(encoded.encode("utf-8"))
    if total > budget[0]:
        raise ValueError("remaining --max-output-mib budget exceeded")
    (staging / MANIFEST).write_text(encoded, encoding="utf-8")
    if target.exists() or target.is_symlink():
        raise ValueError("refuse overwrite")
    staging.rename(target)
    budget[0] -= total
    return manifest


def extract_xa_group(discs, group, scratch):
    """One bounded traversal per requested XA file; preserve per-channel order."""
    if (
        not group
        or len(group) > MAX_BATCH
        or any(s.kind != "xa" for s in group)
        or len({(s.disc, s.entry) for s in group}) != 1
        or len({s.channel for s in group}) != len(group)
    ):
        raise ValueError("invalid XA group")
    channels = {s.channel: s for s in group}
    counts = defaultdict(int)
    coding = {}
    hashes = {s.id: hashlib.sha256() for s in group}
    with ExitStack() as stack:
        outputs = {
            ch: stack.enter_context((scratch / f"{s.id}.str").open("xb"))
            for ch, s in channels.items()
        }
        for sector in discs.sectors(group[0]):
            ch = sector[17]
            if sector[16] != 1 or ch not in channels or not sector[18] & 4:
                continue
            code = sector[19]
            pcm_config(code)
            if ch in coding and coding[ch] != code:
                raise ValueError(f"{channels[ch].id}: XA coding changes mid-stream")
            coding[ch] = code
            outputs[ch].write(sector)
            hashes[channels[ch].id].update(sector)
            counts[ch] += 1
    for ch in channels:
        if not counts[ch]:
            raise ValueError(f"{channels[ch].id}: original XA channel has no audio sectors")
    return {
        s.id: (
            scratch / f"{s.id}.str",
            counts[s.channel],
            coding[s.channel],
            hashes[s.id].hexdigest(),
        )
        for s in group
    }


def build_audio(
    src, raw, count, code, digest, staging, discs, public, target, budget, reserve, limit
):
    from prepare_media_art import visual_pack

    channels, rate, per_sector = pcm_config(code)
    predicted_frames = ceildiv(count * per_sector * 48000, rate)
    if predicted_frames > MAX_TIME * 48:
        raise ValueError("XA duration exceeds native maximum")
    peak = predicted_frames * 2 * channels + 32 * MIB
    if predicted_frames * 2 * channels > budget[0]:
        raise ValueError("remaining --max-output-mib budget too small for original XA PCM")
    check_free(staging.parent, peak, reserve, limit)
    audio = staging / "audio"
    audio.mkdir()
    wav = audio / f"{src.id}.wav"
    subprocess.run(
        (
            *FF,
            "-f",
            "psxstr",
            "-i",
            str(raw),
            "-map",
            "0:a:0",
            "-ac",
            str(channels),
            "-ar",
            "48000",
            "-c:a",
            "pcm_s16le",
            str(wav),
        ),
        check=True,
        timeout=600,
    )
    frames, actual_channels = wave_frames(wav)
    if actual_channels != channels or abs(frames - predicted_frames) > 2:
        raise ValueError("decoded XA PCM frame count/channel mismatch")
    images = src.row["source"].get("image_table_indices", [])
    slides = []
    if any(v is None and any(x is not None for x in images[i + 1 :]) for i, v in enumerate(images)):
        raise ValueError("non-contiguous source slide positions")
    # Keep slide order exactly as recorded in original EXE-backed source graph.
    with tempfile.TemporaryDirectory(prefix="slides-", dir=staging.parent) as td:
        for i in images:
            if i is not None:
                img = discs.slide(src, i)
                p = Path(td) / f"{len(slides)}.png"
                img.save(p, format="PNG")
                slides.append(p)
        (staging / "media.lvb").write_bytes(visual_pack(slides, wav))
    return finish_node(
        src,
        staging,
        target,
        discs,
        digest,
        ceildiv(frames * 1000, 48000),
        public,
        {
            "audio_frames": frames,
            "audio_channels": channels,
            "xa_sectors": count,
            "xa_coding": code,
            "source_slides": len(slides),
        },
        budget,
    )


def inspect_str(discs, src, raw):
    """Exact original sector stream; verify frame IDs and raster before decoding."""
    frames = set()
    raster = None
    audio = 0
    digest = hashlib.sha256()
    with raw.open("xb") as f:
        for sector in discs.sectors(src):
            f.write(sector)
            digest.update(sector)
            if sector[18] & 4:
                audio += 1
            if struct.unpack_from("<I", sector, 24)[0] == 0x80010160:
                fr = struct.unpack_from("<I", sector, 32)[0]
                wh = struct.unpack_from("<HH", sector, 40)
                if not 0 <= fr <= MAX_STR_FRAMES or not (0 < wh[0] <= 320 and 0 < wh[1] <= 240):
                    raise ValueError("original STR frame index/raster exceeds native limit")
                if raster is not None and raster != wh:
                    raise ValueError("original STR raster changes mid-stream")
                raster = wh
                frames.add(fr)
    if (
        not frames
        or raster is None
        or len(frames) > MAX_STR_FRAMES
        or len(frames) != max(frames) - min(frames) + 1
    ):
        raise ValueError("unsupported or discontinuous original STR frame sequence")
    return len(frames), raster, audio, digest.hexdigest()


def build_video(src, staging, discs, public, target, budget, reserve, limit, jar):
    from prepare_psx_movie import run as decode_movie

    if jar is None or not jar.is_file():
        raise ValueError("STR import requires the local Lain-aware --jar")
    _, size = discs.extent(src)
    raw_size = size // 2048 * SECTOR
    check_free(staging.parent, raw_size, reserve, limit)
    with tempfile.TemporaryDirectory(prefix="str-", dir=staging.parent) as td:
        tmp = Path(td)
        raw = tmp / "movie.str"
        n, wh, audio_sectors, digest = inspect_str(discs, src, raw)
        # RGB AVI, raw LVC2 and resulting LVC3 coexist. XA worst case:
        # 4-bit mono half-rate, expanded to two PCM16 channels, plus A/V padding.
        rgb_size = n * wh[0] * wh[1] * 3
        audio_size = audio_sectors * 40960 + 32 * MIB
        peak = raw_size + 3 * rgb_size + 3 * audio_size + 64 * MIB
        check_free(staging.parent, peak, reserve, limit)
        decoded = tmp / "native"
        decode_movie(jar, raw, decoded)
        w, h, rate, den, count = lvc_info(decoded / "movie.lvc")
        if (w, h) != wh or count != n:
            raise ValueError("decoder frame count/raster differs from original STR")
        video = staging / "video"
        video.mkdir()
        (decoded / "movie.lvc").rename(video / f"{src.id}.lvc")
        duration = ceildiv(count * den * 1000, rate)
        audio_frames = 0
        if (decoded / "movie.wav").is_file():
            audio_frames, _ = wave_frames(decoded / "movie.wav")
            duration = max(duration, ceildiv(audio_frames * 1000, 48000))
            (staging / "audio").mkdir()
            (decoded / "movie.wav").rename(staging / "audio" / f"{src.id}.wav")
        elif audio_sectors:
            raise ValueError("decoder omitted original STR audio")
    return finish_node(
        src,
        staging,
        target,
        discs,
        digest,
        duration,
        public,
        {
            "video_frames": count,
            "video_raster": [w, h],
            "video_rate": [rate, den],
            "audio_frames": audio_frames,
        },
        budget,
    )


@contextmanager
def apply_lock(root):
    lock = root / ".original-import.lock"
    fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    os.close(fd)
    try:
        yield
    finally:
        lock.unlink()


def ensure_catalog(root, checkout):
    expected = compile_catalog(*(local(checkout, "src/static/json/" + n) for n in LAYOUT))
    target = root / "site.bin"
    if target.exists() or target.is_symlink():
        if target.is_symlink() or target.read_bytes() != expected:
            raise ValueError("existing site.bin differs from pinned graph")
    else:
        with target.open("xb") as f:
            f.write(expected)


def apply(
    sources,
    named,
    count,
    discs,
    checkout,
    root,
    public,
    jar,
    output_limit,
    reserve,
    scratch_limit,
    verify,
):
    if root.is_symlink():
        raise ValueError("output root must not be a symlink")
    root.mkdir(parents=True, exist_ok=True)
    with apply_lock(root):
        ensure_catalog(root, checkout)
        nodes = root / "nodes"
        if nodes.is_symlink():
            raise ValueError("nodes directory must not be a symlink")
        nodes.mkdir(exist_ok=True)
        selected = choose(sources, named, count, nodes, discs)
        groups = defaultdict(list)
        statuses = {}
        budget = [output_limit]
        for s in selected:
            if s.kind == "special":
                statuses[s.id] = {
                    "status": "special",
                    "reason": "native specialized scene, no node media",
                }
            elif (nodes / s.id).exists() or (nodes / s.id).is_symlink():
                validate_completed(nodes / s.id, discs.source_meta(s), verify or bool(named))
                statuses[s.id] = {"status": "already_complete"}
            elif s.kind == "xa":
                groups[(s.disc, s.entry)].append(s)
            else:
                with tempfile.TemporaryDirectory(prefix=f".{s.id}-", dir=nodes) as td:
                    staging = Path(td) / "node"
                    staging.mkdir()
                    manifest = build_video(
                        s, staging, discs, public, nodes / s.id, budget, reserve, scratch_limit, jar
                    )
                    statuses[s.id] = {"status": "imported", "duration_ms": manifest["duration_ms"]}
        for group in groups.values():
            # Selected channels occupy at most the original XA file extent.
            _, size = discs.extent(group[0])
            raw_peak = size // 2048 * SECTOR
            check_free(root, raw_peak, reserve, scratch_limit)
            with tempfile.TemporaryDirectory(prefix="xa-", dir=nodes) as td:
                scratch = Path(td)
                extracted = extract_xa_group(discs, group, scratch)
                for s in group:
                    with tempfile.TemporaryDirectory(prefix=f".{s.id}-", dir=nodes) as nt:
                        staging = Path(nt) / "node"
                        staging.mkdir()
                        raw, sectors, code, digest = extracted[s.id]
                        manifest = build_audio(
                            s,
                            raw,
                            sectors,
                            code,
                            digest,
                            staging,
                            discs,
                            public,
                            nodes / s.id,
                            budget,
                            reserve,
                            scratch_limit - raw_peak,
                        )
                        statuses[s.id] = {
                            "status": "imported",
                            "duration_ms": manifest["duration_ms"],
                        }
                    raw.unlink()
        return {
            "selected_nodes": len(selected),
            "statuses": statuses,
            "output_bytes": output_limit - budget[0],
        }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("checkout", type=Path, help="local authorized lainTSX reference checkout")
    p.add_argument("--disc1", type=Path)
    p.add_argument("--disc2", type=Path)
    p.add_argument("--output", type=Path, help="private native archive destination (apply only)")
    p.add_argument("--public", type=Path, help="optional authorized local subtitle root")
    p.add_argument("--jar", type=Path, help="local Lain-aware jPSXdec jar")
    p.add_argument("--node", action="append", default=[])
    p.add_argument("--next", type=int, help="select at most 1..8 unimported nodes")
    p.add_argument(
        "--apply", action="store_true", help="write selected private media (default read-only)"
    )
    p.add_argument(
        "--audit-existing",
        action="store_true",
        help="read-only completeness audit of private node archive",
    )
    p.add_argument(
        "--verify-existing",
        action="store_true",
        help="hash all selected completed files (or all files during --audit-existing)",
    )
    p.add_argument(
        "--verify-exact-discs",
        action="store_true",
        help="optional full SHA256 check of the two verified original BIN images",
    )
    p.add_argument("--max-output-mib", type=int, default=1024)
    p.add_argument("--scratch-limit-mib", type=int, default=4096)
    p.add_argument("--reserve-mib", type=int, default=512)
    a = p.parse_args()
    if bool(a.disc1) != bool(a.disc2):
        p.error("provide both original discs or neither for a catalog-only plan")
    if a.node and a.next is not None:
        p.error("--node and --next are mutually exclusive")
    if a.next is not None and not 1 <= a.next <= MAX_BATCH:
        p.error("--next must be 1..8")
    if a.apply and len(a.node) > MAX_BATCH:
        p.error("apply at most 8 selected nodes per run")
    if any(n <= 0 for n in (a.max_output_mib, a.scratch_limit_mib, a.reserve_mib)):
        p.error("positive resource limits required")
    if a.audit_existing and (a.apply or a.next is not None or not a.disc1 or a.output is None):
        p.error(
            "--audit-existing needs both original discs and --output, is read-only, and cannot use --next"
        )
    if a.verify_exact_discs and not a.disc1:
        p.error("--verify-exact-discs needs both original discs")
    if a.apply and (not a.disc1 or a.output is None):
        p.error("--apply requires both original discs and --output")
    try:
        sources = [route(r) for r in index(a.checkout)["nodes"]]
        ids = {s.id: s for s in sources}
        if len(set(a.node)) != len(a.node) or set(a.node) - ids.keys():
            raise ValueError("unknown or duplicate --node identifiers")
        with ExitStack() as stack:
            discs = (
                stack.enter_context(OriginalDiscs({1: a.disc1, 2: a.disc2}, a.verify_exact_discs))
                if a.disc1
                else None
            )
            if a.audit_existing:
                chosen = [ids[i] for i in a.node] if a.node else sources
                report = audit_completed(chosen, discs, a.output / "nodes", a.verify_existing)
            elif a.apply:
                report = apply(
                    sources,
                    a.node,
                    a.next or 1,
                    discs,
                    a.checkout,
                    a.output,
                    a.public,
                    a.jar,
                    a.max_output_mib * MIB,
                    a.reserve_mib * MIB,
                    a.scratch_limit_mib * MIB,
                    a.verify_existing,
                )
            else:
                if a.next is not None:
                    if discs is None or a.output is None:
                        raise ValueError("dry-run --next needs both discs and --output")
                    chosen = choose(sources, (), a.next, a.output / "nodes", discs)
                else:
                    chosen = [ids[i] for i in a.node] if a.node else sources
                report = plan(chosen, discs)
            print(json.dumps(report, sort_keys=True, indent=2))
            if a.audit_existing and report["statuses"].get("invalid"):
                return 2
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    raise SystemExit(main())
