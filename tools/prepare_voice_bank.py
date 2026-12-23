#!/usr/bin/env python3
"""Local original voice corpus importer; no network fetch and no source media in release."""

import argparse, json, struct, hashlib, re
from pathlib import Path
from prepare_dialogue import pcm


def build(meta, source, first, last):
    keys = meta["voice_file_list"]
    table = meta["translation_table"]
    if len(keys) > 700 or len(keys) != len(set(keys)):
        raise ValueError("invalid source voice table")
    a, b = pcm(first), pcm(last)
    head = bytearray(struct.pack("<4sHHII", b"LVV1", len(keys), 48000, len(a) // 2, len(b) // 2))
    payload = bytearray(a + b)
    results = {}
    for key in keys:
        if not re.fullmatch("[A-Z#_-]{1,7}", key):
            raise ValueError("bad source sample key " + key)
        parts = key.split("_")
        aliases = {"#": "ッ", "ZYA": "ジャ", "ZYO": "ジョ", "ZYU": "ジュ"}
        kana = "_".join(table.get(p, aliases.get(p, "")) for p in parts)
        candidates = [source / (key + ext) for ext in (".mp4", ".wav")] + [
            source / ("voice-" + key + ".mp4")
        ]
        if key == "#":
            candidates.append(source / "voice-HASH.mp4")
        if kana and all(table.get(p, aliases.get(p)) for p in parts):
            candidates.extend([source / (kana + ext) for ext in (".mp4", ".wav")])
        p = next((p for p in candidates if p.is_file()), None)
        if p:
            data = pcm(p)
            offset = 16 + 16 * len(keys) + len(payload)
            head.extend(struct.pack("<8sII", key.encode(), offset, len(data) // 2))
            payload.extend(data)
            results[key] = {"frames": len(data) // 2, "sha256": hashlib.sha256(data).hexdigest()}
        else:
            head.extend(struct.pack("<8sII", key.encode(), 0, 0))
            results[key] = None
    if len(head) + len(payload) > 128 * 1024 * 1024:
        raise ValueError("voice bank exceeds size cap")
    return bytes(head + payload), results


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for n in ("meta", "source", "first", "last", "output"):
        p.add_argument("--" + n, type=Path, required=True)
    p.add_argument("--require-all", action="store_true")
    a = p.parse_args()
    b, report = build(json.loads(a.meta.read_text()), a.source, a.first, a.last)
    missing = [k for k, v in report.items() if v is None]
    if a.require_all and missing:
        p.error(f"{len(missing)} original samples missing; no output created")
    with a.output.open("xb") as f:
        f.write(b)
    print(
        json.dumps(
            dict(
                available=len(report) - len(missing),
                declared=len(report),
                missing=missing,
                sha256=hashlib.sha256(b).hexdigest(),
            )
        )
    )
