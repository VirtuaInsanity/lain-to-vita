#!/usr/bin/env python3
"""Convert a private capture of the official ChangeSite scene (target A or B)."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile

from prepare_gate import convert, digest, inspect_clip, probe_capture


def prepare_change(source, special, target, revision, note, purpose):
    source = source.resolve()
    target = target.lower()
    if target not in ("a", "b"):
        raise ValueError("target must be Site A or Site B")
    if purpose != "synthetic-test" and not re.fullmatch(r"[0-9a-f]{40}", revision):
        raise ValueError("canonical capture must identify the upstream 40-digit git commit")
    special.mkdir(exist_ok=True)
    output = special / f"change-{target}.lvc"
    receipt = special / f"change-{target}.json"
    if any(p.exists() or p.is_symlink() for p in (output, receipt)):
        raise ValueError("existing special-scene pack is not overwritten")
    observed = probe_capture(source)
    hash_before = digest(source)
    with tempfile.TemporaryDirectory(dir=special) as temp:
        clip = Path(temp) / output.name
        meta = Path(temp) / receipt.name
        convert(source, clip)
        facts = inspect_clip(clip, 100)
        if observed != facts["frames"] or hash_before != digest(source):
            raise ValueError("capture changed during conversion or frames were dropped")
        if facts["frames"] * facts["fps_den"] * 1000 < facts["fps_num"] * 3500:
            raise ValueError("ChangeSite capture must cover at least 3500 ms")
        report = {
            "format": "lain-change-site-capture-v1",
            "target": target,
            "classification": purpose,
            "upstream_revision": revision,
            "capture_note": note,
            "source_sha256": hash_before,
            "clip_sha256": digest(clip),
            **facts,
        }
        meta.write_text(
            json.dumps(report, sort_keys=True, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
        receipt.hardlink_to(meta)
        try:
            output.hardlink_to(clip)
        except OSError:
            receipt.unlink()
            raise
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("special", type=Path)
    p.add_argument("--target", choices=("a", "b"), required=True)
    p.add_argument("--revision", required=True)
    p.add_argument("--capture-note", required=True)
    p.add_argument("--synthetic-test", action="store_true")
    a = p.parse_args()
    try:
        result = prepare_change(
            a.source,
            a.special,
            a.target,
            a.revision,
            a.capture_note,
            "synthetic-test" if a.synthetic_test else "operator-declared-original",
        )
    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        ZeroDivisionError,
        subprocess.SubprocessError,
    ) as exc:
        p.error(str(exc))
    print(json.dumps(result, sort_keys=True))


if __name__ == "__main__":
    main()
