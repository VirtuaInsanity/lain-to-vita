#!/usr/bin/env python3
"""Compile user-authorized local WebVTT translations, no download or media redistribution."""

import argparse, hashlib, html, json, re, struct, subprocess
from pathlib import Path

MAGIC = b"LVSUB1\0\0"
REV = "ac8ce93cf163d1abce65ba1719d8f60c352a918c"
NAME = re.compile(r"[A-Za-z0-9#_-]{1,15}\Z")
TIMING = re.compile(
    r"^((?:\d{2}:)?\d{2}:\d{2}\.\d{3})\s*-->\s*((?:\d{2}:)?\d{2}:\d{2}\.\d{3})(?:\s.*)?$"
)
TAG = re.compile(r'</?(?:b|i|u|span(?:\s+class="note-caption")?)>', re.I)
MAX_TEXT = 4095


def stamp(value):
    a = value.split(":")
    sec, frac = a[-1].split(".")
    h = int(a[0]) if len(a) == 3 else 0
    m = int(a[-2])
    s = int(sec)
    if m >= 60 or s >= 60:
        raise ValueError("invalid timestamp")
    return ((h * 60 + m) * 60 + s) * 1000 + int(frac)


def parse(path):
    src = path.read_text(encoding="utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
    parts = re.split(r"\n[ \t]*\n+", src.strip())
    if not parts or not parts[0].startswith("WEBVTT"):
        raise ValueError(f"{path}: missing WebVTT header")
    cues = []
    bad = []
    overlap = []
    for index, block in enumerate(parts[1:], 1):
        lines = block.splitlines()
        if not lines or lines[0].startswith("NOTE"):
            continue
        i = next((i for i, x in enumerate(lines) if "-->" in x), -1)
        m = TIMING.fullmatch(lines[i]) if i >= 0 else None
        if not m:
            bad.append({"cue": index, "reason": "timing syntax"})
            continue
        try:
            a, b = map(stamp, m.groups())
        except ValueError:
            bad.append({"cue": index, "reason": "timestamp"})
            continue
        if a >= b or b > 3600000:
            bad.append({"cue": index, "reason": "time range", "start": a, "end": b})
            continue
        # Strip only known presentation markup, retain wording and line breaks.
        value = html.unescape(TAG.sub("", "\n".join(lines[i + 1 :]).strip()))
        value = "".join(c for c in value if c == "\n" or ord(c) >= 32)
        if not value or len(value.encode("utf-8")) > MAX_TEXT:
            bad.append({"cue": index, "reason": "empty or oversized text"})
            continue
        if cues and a < cues[-1][1]:
            overlap.append({"cue": index, "start": a, "previous_end": cues[-1][1]})
        cues.append((a, b, value))
    if any(cues[i][0] < cues[i - 1][0] for i in range(1, len(cues))):
        raise ValueError(f"{path}: unsorted cue starts")
    return cues, bad, overlap


def build(source, output, report, allow_unpinned=False):
    try:
        rev = subprocess.check_output(
            ["git", "-C", str(source), "rev-parse", "HEAD"], text=True, stderr=subprocess.DEVNULL
        ).strip()
    except (OSError, subprocess.CalledProcessError):
        rev = None
    if rev != REV and not allow_unpinned:
        raise ValueError(
            "source must be the pinned lainvtt commit; --allow-unpinned only for user-approved local test inputs"
        )
    entries = []
    all_cues = []
    text = bytearray()
    detail = {}
    for lang, langid in [("en", 0), ("ru", 1)]:
        d = source / lang
        if not d.is_dir():
            raise ValueError(f"missing {lang} folder")
        files = sorted(d.glob("*.vtt"))
        langdetail = {
            "source_files": len(files),
            "tracks": 0,
            "cues": 0,
            "excluded": [],
            "invalid_cues": [],
            "overlaps": [],
            "sha256": {},
        }
        for p in files:
            key = p.stem
            if key == "Notes":
                langdetail["excluded"].append(
                    {"name": key, "reason": "translation notes, not a playable timed audio track"}
                )
                continue
            if not NAME.fullmatch(key):
                raise ValueError(f"invalid track name {key}")
            cues, bad, overlap = parse(p)
            if bad:
                langdetail["invalid_cues"].append({"track": key, "details": bad})
            if overlap:
                langdetail["overlaps"].append({"track": key, "details": overlap})
            if not cues:
                langdetail["excluded"].append({"name": key, "reason": "no valid cues"})
                continue
            langdetail["sha256"][key] = hashlib.sha256(p.read_bytes()).hexdigest()
            entries.append((key, langid, cues))
            langdetail["tracks"] += 1
            langdetail["cues"] += len(cues)
        detail[lang] = langdetail
    index = []
    for key, langid, cues in sorted(entries, key=lambda e: (e[0], e[1])):
        first = len(all_cues)
        for a, b, value in cues:
            data = value.encode("utf-8") + b"\0"
            all_cues.append(struct.pack("<III", a, b, len(text)))
            text.extend(data)
        index.append(struct.pack("<16sB3xII", key.encode("ascii"), langid, first, len(cues)))
    packed = (
        struct.pack("<8sIIII", MAGIC, len(index), len(all_cues), len(text), 0)
        + b"".join(index)
        + b"".join(all_cues)
        + text
    )
    if len(packed) > 16 * 1024 * 1024:
        raise ValueError("pack size exceeds native bound")
    if output.exists() or report.exists():
        raise FileExistsError("refuse replacing existing output/report")
    output.parent.mkdir(parents=True, exist_ok=True)
    report.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(packed)
    report.write_text(
        json.dumps(
            {
                "source": "https://github.com/laingame-net/lainvtt",
                "pinned_commit": rev,
                "attribution": "Original web project 3d.laingame.net translation and timing teams; see https://3d.laingame.net/ credits. No transcript redistribution license located; private user-owned pack only.",
                "languages": detail,
                "track_entries": len(index),
                "cues": len(all_cues),
                "bytes": len(packed),
                "sha256": hashlib.sha256(packed).hexdigest(),
            },
            ensure_ascii=False,
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    return len(index), len(all_cues), len(packed)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", required=True, type=Path)
    p.add_argument("--output", required=True, type=Path)
    p.add_argument("--manifest", required=True, type=Path)
    p.add_argument("--allow-unpinned", action="store_true")
    a = p.parse_args()
    print("entries, cues, bytes:", *build(a.source, a.output, a.manifest, a.allow_unpinned))
