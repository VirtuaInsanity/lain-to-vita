#!/usr/bin/env python3
"""Compile the user's local, authorized Site A/B JSON; does not fetch any files."""

import argparse
import json
from pathlib import Path
import struct


def compile_catalog(a, b):
    nodes = []
    for site, path, floors, expected in ((0, a, 23, 453), (1, b, 14, 263)):
        layout = json.loads(Path(path).read_text(encoding="utf-8"))
        if not isinstance(layout, list) or len(layout) != floors:
            raise ValueError("incorrect site floor count")
        start = len(nodes)
        for floor, rows in enumerate(layout):
            if not isinstance(rows, list) or len(rows) != 3:
                raise ValueError("expected three rows per floor")
            for row, cells in enumerate(rows):
                if not isinstance(cells, list) or len(cells) != 8:
                    raise ValueError("expected eight columns per row")
                for col, node in enumerate(cells):
                    if node is None:
                        continue
                    pos = (2 - row) * 8 + col
                    ident = f'{floor:02}{pos:02}{"ab"[site]}'
                    if (node["id"], node["site"], node["level"], node["position"]) != (
                        ident,
                        "AB"[site],
                        floor,
                        pos,
                    ):
                        raise ValueError(f"mismatched coordinates: {ident}")
                    nodes.append((site, floor, pos, node))
        if len(nodes) - start != expected:
            raise ValueError("incorrect site node count")
    nodes.sort(key=lambda row: row[:3])
    indices = {n["id"]: i for i, (*_, n) in enumerate(nodes)}
    if len({n["name"] for *_, n in nodes}) != len(nodes):
        raise ValueError("ambiguous word ordering: duplicate name")
    out = bytearray(b"LST2" + struct.pack("<H", len(nodes)))

    def field(value, size, nullable=False):
        if value is None and nullable:
            return bytes(size)
        if (
            not isinstance(value, str)
            or not value
            or any(ord(ch) < 32 or ord(ch) == 127 for ch in value)
        ):
            raise ValueError("invalid text field")
        data = value.encode("utf-8")
        if len(data) >= size:
            raise ValueError("text field too long")
        return data.ljust(size, b"\0")

    for site, floor, pos, n in nodes:
        kind, upgrade, final, trigger = (
            n[k]
            for k in (
                "type",
                "upgrade_requirement",
                "required_final_video_viewcount",
                "triggers_final_video",
            )
        )
        if (
            kind not in (0, 2, 3, 4, 5, 6, 7, 8, 9)
            or upgrade not in range(7)
            or final not in range(6)
            or trigger not in (0, 1)
        ):
            raise ValueError("invalid node flags")
        requires = indices[n["unlocked_by"]] if n["unlocked_by"] is not None else 65535
        if len(n["words"]) != 3:
            raise ValueError("expected three words")
        out.extend(
            struct.pack(
                "<8BH",
                site,
                floor,
                pos,
                kind,
                upgrade,
                final,
                trigger,
                int("XA" in n["media_file"]),
                requires,
            )
        )
        out.extend(field(n["name"], 16))
        for word in n["words"]:
            out.extend(field(word, 32, True))
        protocol = n["protocol_lines"]
        if not isinstance(protocol, list) or len(protocol) != 3:
            raise ValueError("expected three protocol lines")
        for line in protocol:
            out.extend(field(line, 16, True))
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("site_a")
    parser.add_argument("site_b")
    parser.add_argument("out")
    args = parser.parse_args()
    try:
        data = compile_catalog(args.site_a, args.site_b)
        Path(args.out).write_bytes(data)
    except (KeyError, TypeError, ValueError, OSError) as exc:
        parser.exit(2, f"catalog not written: {exc}\n")
    print(f"716 nodes, {len(data)} bytes")


if __name__ == "__main__":
    main()
