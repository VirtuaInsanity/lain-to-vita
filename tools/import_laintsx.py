#!/usr/bin/env python3
"""Index a user-provided, authorized local lainTSX checkout/build; never downloads."""

import argparse
from collections import Counter
import json
from pathlib import Path
import re

LANGUAGES = ("en", "es-ES", "de", "fr", "ja", "ko", "pt-BR", "ru", "zh-CN")
KINDS = {
    0: "Lda",
    2: "Tda",
    3: "Cou",
    4: "Dc",
    5: "Dia",
    6: "Tak",
    7: "Sskn",
    8: "Gate",
    9: "Polytan",
}
SPECIAL = {7, 8, 9}
LAYOUT = ("site_a.json", "site_b.json")
SAFE_MEDIA = re.compile(r"[A-Za-z0-9_.]+\[[0-9]+\]")
SAFE_NAME = re.compile(r"[A-Za-z0-9_#-]+")
SAFE_ID = re.compile(r"[0-9]{4}[ab]")


def local(root, relative):
    root = root.resolve()
    p = (root / relative).resolve()
    if root not in p.parents:
        raise ValueError(f"path escapes the local directory: {relative}")
    return p


def index(source, payload=None):
    """Preserve original source order/records, plus source and world coordinates."""
    records = []
    ids = set()
    positions = set()
    for site, filename, level_count in zip("AB", LAYOUT, (23, 14)):
        path = local(source, "src/static/json/" + filename)
        with path.open(encoding="utf-8") as f:
            levels = json.load(f)
        if len(levels) != level_count:
            raise ValueError(f"{site}: unexpected level count {len(levels)}")
        for level, rows in enumerate(levels):
            if len(rows) != 3 or any(len(row) != 8 for row in rows):
                raise ValueError(f"{site}:{level}: expected 3 by 8")
            for row, entries in enumerate(rows):
                for col, node in enumerate(entries):
                    if node is None:
                        continue
                    id_ = node["id"]
                    pos = node["position"]
                    type_ = node["type"]
                    name = node["name"]
                    media = node["media_file"]
                    if (
                        not SAFE_ID.fullmatch(id_)
                        or not id_.endswith(site.lower())
                        or id_ in ids
                        or node["site"] != site
                        or node["level"] != level
                        or type(pos) is not int
                        or not 0 <= pos < 24
                        or (site, level, pos) in positions
                        or type_ not in KINDS
                        or not SAFE_NAME.fullmatch(name)
                        or not SAFE_MEDIA.fullmatch(media)
                    ):
                        raise ValueError(f"{site}:{level}:{row}:{col}: unexpected source metadata")
                    ids.add(id_)
                    positions.add((site, level, pos))
                    # MediaScene uses media_file.includes("XA"), while TaK always selects audio.
                    group = "audio" if type_ == 6 or "XA" in media else "movie"
                    media_path = f"media/{group}/{media}.mp4" if type_ not in SPECIAL else None
                    tracks = (
                        {lang: f"webvtt/{lang}/{name}.vtt" for lang in LANGUAGES}
                        if media_path
                        else {}
                    )
                    catalog = {
                        "source": node,
                        "source_row": row,
                        "source_column": col,
                        "world_row": pos // 8,
                        "world_column": pos % 8,
                        "kind": KINDS[type_],
                        "media": media_path,
                        "tracks": tracks,
                    }
                    if payload is not None:
                        catalog["media_present"] = (
                            media_path is not None and local(payload, media_path).is_file()
                        )
                        catalog["tracks_present"] = [
                            lang for lang, p in tracks.items() if local(payload, p).is_file()
                        ]
                    records.append(catalog)
    unresolved = sorted(
        {
            r["source"]["unlocked_by"]
            for r in records
            if r["source"]["unlocked_by"] is not None and r["source"]["unlocked_by"] not in ids
        }
    )
    return {
        "format": "lain-vita-source-index-v1",
        "site_levels": {"A": 23, "B": 14},
        "unresolved_prerequisites": unresolved,
        "nodes": records,
    }


def audit(catalog):
    records = catalog["nodes"]
    return {
        "nodes": len(records),
        "site_nodes": dict(Counter(r["source"]["site"] for r in records)),
        "kinds": dict(Counter(r["kind"] for r in records)),
        "audio": sum((r["media"] or "").startswith("media/audio/") for r in records),
        "movie": sum((r["media"] or "").startswith("media/movie/") for r in records),
        "reversed_source_world_rows": sum(r["source_row"] != r["world_row"] for r in records),
        "unresolved_prerequisite_count": len(catalog["unresolved_prerequisites"]),
        "checked_local_payload": bool(records and "media_present" in records[0]),
        "media_present": sum(r.get("media_present", False) for r in records),
        "tracks_present": dict(Counter(x for r in records for x in r.get("tracks_present", []))),
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("checkout", type=Path)
    p.add_argument("--public", type=Path, help="optional local public/ or deployed build root")
    p.add_argument(
        "--index",
        type=Path,
        help="optional PRIVATE output containing original node metadata; must not exist",
    )
    args = p.parse_args()
    try:
        catalog = index(args.checkout, args.public)
        if args.index:
            encoded = json.dumps(catalog, ensure_ascii=False, indent=2) + "\n"
            with args.index.open("x", encoding="utf-8", newline="\n") as output:
                output.write(encoded)
        print(json.dumps(audit(catalog), sort_keys=True))
    except (OSError, ValueError, TypeError, KeyError) as e:
        p.error(str(e))


if __name__ == "__main__":
    main()
