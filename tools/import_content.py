#!/usr/bin/env python3
"""Convert local, rights-cleared JSON + WebVTT to the Vita LVCONTENT1 format."""

import argparse
import json
from pathlib import Path
import re
import tempfile
import unicodedata

MAX_TIME = 3_600_000
NODE_ID = re.compile(r"(?!-$)[A-Za-z0-9_-]{1,20}")
KINDS = re.compile(r"[A-Za-z]{1,12}")
STAMP = r"(?:[0-9]{2}:)?[0-9]{2}:[0-9]{2}\.[0-9]{3}"
TIMING = re.compile(rf"({STAMP})[ \t]+-->[ \t]+({STAMP})")


def require(check, message):
    if not check:
        raise ValueError(message)


def field(text, limit):
    require(
        isinstance(text, str)
        and text.strip() == text
        and text
        and not any(unicodedata.category(c).startswith("C") for c in text)
        and len(text.encode("utf-8")) <= limit,
        f"invalid text field (max {limit} bytes)",
    )
    return text


def read_limited(path):
    require(path.is_file(), f"not a regular file: {path}")
    with path.open("rb") as stream:
        data = stream.read(262145)
    require(len(data) <= 262144, f"file too large: {path}")
    require(b"\0" not in data, f"NUL bytes in {path}")
    return data.decode("utf-8-sig")


def milliseconds(s):
    head, ms = s.split(".")
    *hours, minute, second = map(int, head.split(":"))
    require(minute < 60 and second < 60, "invalid VTT timestamp")
    return ((hours[0] if hours else 0) * 3600 + minute * 60 + second) * 1000 + int(ms)


def webvtt(path, duration):
    src = read_limited(path).replace("\r\n", "\n").replace("\r", "\n")
    parts = re.split(r"\n(?:[ \t]*\n)+", src.strip("\n"))
    require(parts[0] == "WEBVTT", f"{path}: expected a plain WEBVTT header")
    cues = []
    until = 0
    for part in parts[1:]:
        lines = part.split("\n")
        if lines[0] == "NOTE" or lines[0].startswith(("NOTE ", "NOTE\t")):
            continue
        if len(lines) >= 3 and "-->" not in lines[0]:
            lines.pop(0)
        match = TIMING.fullmatch(lines[0])
        require(match and len(lines) > 1, f"{path}: invalid cue timing or missing payload")
        start, end = map(milliseconds, match.groups())
        require(
            until <= start < end <= duration, f"{path}: overlapping, unsorted, or out-of-range cue"
        )
        caption = " ".join(line.strip() for line in lines[1:])
        require(not any(tag in caption for tag in "<>&"), f"{path}: markup/entities unsupported")
        cues.append((start, end, field(caption, 768)))
        until = end
    return cues


def compile_manifest(manifest):
    def matches(regex, s):
        return isinstance(s, str) and regex.fullmatch(s)

    def integer(n, lower, upper):
        return type(n) is int and lower <= n <= upper

    data = json.loads(read_limited(manifest))
    require(isinstance(data, dict) and set(data) == {"nodes"}, "expected a nodes object")
    rows = data["nodes"]
    require(isinstance(rows, list) and 1 <= len(rows) <= 64, "expected 1..64 nodes")
    base = manifest.resolve().parent
    nodes, occupied = {}, set()
    for raw in rows:
        require(
            isinstance(raw, dict)
            and set(raw)
            == {"id", "floor", "slot", "duration_ms", "requires", "kind", "title", "subtitles"},
            "invalid node keys",
        )
        id_, floor, slot, duration, gate, kind, title, subs = (
            raw[k]
            for k in (
                "id",
                "floor",
                "slot",
                "duration_ms",
                "requires",
                "kind",
                "title",
                "subtitles",
            )
        )
        require(matches(NODE_ID, id_) and id_ not in nodes, "invalid or duplicate node id")
        require(
            integer(floor, 1, 22) and integer(slot, 0, 7) and (floor, slot) not in occupied,
            f"{id_}: bad or duplicate position",
        )
        require(integer(duration, 1, MAX_TIME), f"{id_}: invalid duration")
        require(gate == "-" or matches(NODE_ID, gate), f"{id_}: invalid unlock id")
        require(matches(KINDS, kind), f"{id_}: invalid kind")
        require(isinstance(subs, dict) and set(subs) <= {"en", "ru"}, f"{id_}: only en/ru accepted")
        nodes[id_] = (floor, slot, duration, gate, kind, field(title, 48), subs)
        occupied.add((floor, slot))
    for id_ in nodes:
        trail = {id_}
        gate = nodes[id_][3]
        while gate != "-":
            require(gate in nodes and gate not in trail, f"{id_}: unknown or cyclic unlock {gate}")
            trail.add(gate)
            gate = nodes[gate][3]
    output = ["LVCONTENT1"]
    ordered = sorted(nodes, key=lambda k: nodes[k][:2])
    for id_ in ordered:
        output.append("\t".join(map(str, ("N", id_, *nodes[id_][:-1]))))
    count = 0
    for id_ in ordered:
        for language, filename in sorted(nodes[id_][-1].items()):
            require(
                isinstance(filename, str) and "\\" not in filename and ":" not in filename,
                f"{id_}: expected local relative VTT path",
            )
            rel = Path(filename)
            require(
                not rel.is_absolute() and ".." not in rel.parts and rel.suffix.lower() == ".vtt",
                f"{id_}: expected local relative VTT path",
            )
            path = (base / rel).resolve()
            require(base in path.parents, f"{id_}: VTT path escapes manifest directory")
            for start, end, caption in webvtt(path, nodes[id_][2]):
                count += 1
                require(count <= 512, "more than 512 cues")
                output.append("\t".join(map(str, ("C", id_, language, start, end, caption))))
    return ("\n".join(output) + "\n").encode("utf-8")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("manifest", type=Path)
    p.add_argument("output", type=Path)
    args = p.parse_args()
    if args.output.suffix != ".tsv" or args.output.resolve() == args.manifest.resolve():
        p.error("output must be a separate .tsv file")
    try:
        compiled = compile_manifest(args.manifest)
        # Refuse replacement to prevent accidental clobbering of existing content files.
        with tempfile.TemporaryDirectory(dir=args.output.parent) as folder:
            staging = Path(folder) / "content.tsv"
            staging.write_bytes(compiled)
            args.output.hardlink_to(staging)
    except (OSError, ValueError) as e:
        p.error(str(e))


if __name__ == "__main__":
    main()
