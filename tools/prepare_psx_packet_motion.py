#!/usr/bin/env python3
"""Build local PS1-original packet-order sprite motion packs, not web-edited sequences.

Requires the original EXE, import_psx_lapk.py manifest and locally extracted sheets.
Writes only a newly created directory. No original copyrighted media bundled.
"""

import argparse
import hashlib
import json
import shutil
import struct
from pathlib import Path
from PIL import Image

LAPK_SHA = "9e91c5b98df4eb8b64f25c6cb0889c1adace8891763a1e46fe544b4d3f41a647"
IDLE_PACKETS = (
    8,
    16,
    8,
    34,
    8,
    35,
    8,
    36,
    8,
    37,
    8,
    38,
    8,
    43,
    8,
    45,
    8,
    46,
    8,
    47,
    8,
    48,
    8,
    49,
    8,
    50,
    8,
    33,
    8,
    39,
    8,
    40,
    8,
    41,
    8,
    42,
    8,
    44,
)
PACKET_KIND = {
    8: 13,
    16: 32,
    34: 27,
    35: 2,
    36: 28,
    37: 3,
    38: 20,
    43: 26,
    45: 23,
    46: 17,
    47: 21,
    48: 18,
    49: 19,
    50: 7,
    33: 29,
    39: 22,
    40: 25,
    41: 4,
    42: 5,
    44: 6,
}
SELECT_SETS = (
    (24, 27, 29, 25),
    (24, 27, 30, 25),
    (21, 4, 22, 9),
    (24, 31, 32, 25),
    (24, 31, 5, 25),
)
SELECT_KINDS = (14, 15, 16, 9, 10)
MOVE_SETS = ((0, 18, 1), (2, 20, 3))
MOVE_KINDS = (0, 1, 11, 12)
COUNTS = {
    0: 36,
    1: 36,
    2: 21,
    3: 27,
    4: 27,
    5: 23,
    6: 28,
    7: 35,
    9: 32,
    10: 74,
    11: 47,
    12: 47,
    13: 3,
    14: 42,
    15: 54,
    16: 40,
    17: 25,
    18: 29,
    19: 52,
    20: 35,
    21: 33,
    22: 38,
    23: 32,
    24: 53,
    25: 35,
    26: 34,
    27: 23,
    28: 33,
    29: 18,
    32: 17,
}


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def original_tables(exe):
    if len(exe) < 2048 or exe[:8] != b"PS-X EXE":
        raise ValueError("not a PS-X EXE")
    base, size = struct.unpack_from("<II", exe, 0x18)

    def read(addr, fmt):
        start = addr - base
        n = struct.calcsize(fmt)
        if start < 0 or start + n > size or 2048 + start + n > len(exe):
            raise ValueError("original packet table outside EXE")
        return struct.unpack_from(fmt, exe, 2048 + start)

    idle = read(0x800735E8, "<38h")
    select = read(0x80073658, "<20I")
    select = tuple(tuple(select[j : j + 4]) for j in range(0, 20, 4))
    move = read(0x80073634, "<6I")
    move = tuple(tuple(move[j : j + 3]) for j in range(0, 6, 3))
    vertical = read(0x800A5FD8, "<2I")
    save = read(0x800A5FE4, "<I")
    intro = read(0x800A5FEC, "<I")
    if (idle, select, move, vertical, save, intro) != (
        IDLE_PACKETS,
        SELECT_SETS,
        MOVE_SETS,
        (14, 15),
        (52,),
        (54,),
    ):
        raise ValueError("packet tables do not match verified original executable")
    return dict(idle=idle, select=select, move=move, vertical=vertical, save=save, intro=intro)


def read_manifest(manifest):
    if (
        manifest.get("source_sha256") != LAPK_SHA
        or manifest.get("exe_lapk_table_verified") is not True
        or manifest.get("counts") != [639, 63]
    ):
        raise ValueError("verified original LAPKS manifest required")
    rows = manifest.get("cells")
    if not isinstance(rows, list) or len(rows) != 1306:
        raise ValueError("unexpected original cell count")
    packets = {}
    all_ids = {"lain": set(), "talk": set()}
    prior = (-1, -1)
    for row in rows:
        entry, frame, param, kind, ident = (
            row[k] for k in ("entry", "frame", "param", "sheet", "id")
        )
        if (
            type(entry) is not int
            or type(frame) is not int
            or type(param) is not int
            or type(ident) is not int
        ):
            raise ValueError("bad original packet metadata fields")
        if (
            not 0 <= entry < 59
            or not 0 <= param <= 0xFFFFFFFF
            or kind not in all_ids
            or not 0 <= ident < manifest["counts"][kind == "talk"]
        ):
            raise ValueError("packet metadata outside valid extent")
        if (entry, frame) <= prior or frame != len(packets.get(entry, [])):
            raise ValueError("packet order/frame index mismatch")
        prior = (entry, frame)
        packets.setdefault(entry, []).append((kind, ident, param))
        all_ids[kind].add(ident)
    if (
        len(packets) != 59
        or all_ids["lain"] != set(range(639))
        or all_ids["talk"] != set(range(63))
    ):
        raise ValueError("original frame IDs incomplete")
    return packets


def compile_sequences(tables, packets):
    specs = {kind: (packet,) for packet, kind in PACKET_KIND.items()}
    specs.update(zip(SELECT_KINDS, tables["select"]))
    specs[24] = tables["save"]
    specs.update(
        {
            0: (tables["vertical"][0],),
            1: (tables["vertical"][1],),
            11: tables["move"][0],
            12: tables["move"][1],
        }
    )
    rows = {}
    for kind, packet_ids in specs.items():
        raw = [frame for packet in packet_ids for frame in packets[packet]]
        if any(sheet != "lain" for sheet, _, _ in raw) or len(raw) != COUNTS[kind]:
            raise ValueError(f"unexpected original sequence {kind}")
        rows[kind] = dict(
            packets=packet_ids,
            frames=[ident for _, ident, _ in raw],
            params=[param for _, _, param in raw],
        )
    if rows[13]["frames"] != [0, 101, 102]:
        raise ValueError("short idle packet malformed")
    if len(packets[tables["intro"][0]]) != 50 or [
        ident for _, ident, _ in packets[tables["intro"][0]]
    ] != [636] * 48 + [637, 638]:
        raise ValueError("intro packet malformed")
    return rows


def build_pack(sheets, sequences, magic):
    if magic not in (b"LVI1", b"LVM1") or len(sequences) != (1 if magic == b"LVI1" else 4):
        raise ValueError("motion pack sequence count invalid")
    if any(not 1 <= len(seq) <= 96 for seq in sequences):
        raise ValueError("motion sequence exceeds bounded runtime")
    ids = sorted({i for seq in sequences for i in seq})
    if not 1 <= len(ids) <= 192 or any(type(i) is not int or not 0 <= i < 639 for i in ids):
        raise ValueError("motion frame IDs outside limit")
    lookup = {ident: i for i, ident in enumerate(ids)}
    seqbytes = b"".join(
        struct.pack("<H", len(seq)) + b"".join(struct.pack("<H", lookup[i]) for i in seq)
        for seq in sequences
    )
    atlas = {}
    headers = []
    pixels = bytearray()
    for ident in ids:
        sheet, slot = divmod(ident, 25)
        x, y = (slot % 5) * 352, (slot // 5) * 367
        if sheet not in atlas:
            with Image.open(sheets / f"lain_frames_{sheet}.png") as im:
                if im.format != "PNG" or im.size != (2048, 2048) or getattr(im, "n_frames", 1) != 1:
                    raise ValueError("original sheet bounds invalid")
                atlas[sheet] = im.convert("RGBA")
        frame = atlas[sheet].crop((x, y, x + 352, y + 367))
        box = frame.getchannel("A").getbbox()
        if box is None:
            raise ValueError(f"empty original frame {ident}")
        l, t, r, b = box
        offset = 8 + 16 * len(ids) + len(seqbytes) + len(pixels)
        headers.append(struct.pack("<6HI", ident, l, t, r - l, b - t, 0, offset))
        pixels.extend(frame.crop(box).tobytes())
    out = (
        struct.pack("<4sHH", magic, len(ids), len(sequences))
        + b"".join(headers)
        + seqbytes
        + pixels
    )
    if len(out) > 64 * 1024 * 1024:
        raise ValueError("motion pack exceeds runtime limit")
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for arg in ("manifest", "exe", "sheets", "output"):
        ap.add_argument(arg, type=Path)
    a = ap.parse_args()
    try:
        if a.output.exists():
            raise ValueError("output must be new, no overwrite")
        original = a.exe.read_bytes()
        manifest_raw = a.manifest.read_bytes()
        manifest = json.loads(manifest_raw)
        tables = original_tables(original)
        packets = read_manifest(manifest)
        rows = compile_sequences(tables, packets)
        a.output.mkdir(parents=True)
        if shutil.disk_usage(a.output).free < 256 * 1024 * 1024:
            raise ValueError("requires 256 MiB free for original private packs")
        names = [(MOVE_KINDS, "movement.lvm", b"LVM1")] + [
            (
                (k,),
                (f"selection{k:02d}.lvi" if k in SELECT_KINDS + (24,) else f"anim{k:02d}.lvi"),
                b"LVI1",
            )
            for k in sorted(rows)
            if k not in MOVE_KINDS
        ]
        desc = []
        for kinds, name, magic in names:
            blob = build_pack(a.sheets, [rows[k]["frames"] for k in kinds], magic)
            with (a.output / name).open("xb") as target:
                target.write(blob)
            desc.append(
                dict(
                    name=name,
                    kinds=kinds,
                    size=len(blob),
                    sha256=sha(blob),
                    unique_frames=struct.unpack_from("<H", blob, 4)[0],
                    sequence_counts=[len(rows[k]["frames"]) for k in kinds],
                )
            )
        meta = dict(
            format="original-psx-packet-motion-v1",
            source_sha256=LAPK_SHA,
            source_manifest_sha256=sha(manifest_raw),
            exe_sha256=sha(original),
            tables=tables,
            weighted_idle_kinds=[PACKET_KIND[p] for p in tables["idle"]],
            original_default_packet=9,
            original_default_frames=[ident for _, ident, _ in packets[9]],
            idle_sfx={36: 20, 42: 21},
            original_intro_note="packet54 50 raw cells; site intro not generated by this tool",
            sequences=rows,
            packs=desc,
        )
        with (a.output / "original_packet_manifest.json").open("x", encoding="utf-8") as out:
            json.dump(meta, out, indent=2)
            out.write("\n")
        print(
            json.dumps(
                dict(
                    packs=len(desc),
                    bytes=sum(p["size"] for p in desc),
                    frame_refs=sum(sum(p["sequence_counts"]) for p in desc),
                    weighted_idle=meta["weighted_idle_kinds"],
                )
            )
        )
    except (OSError, ValueError, KeyError, TypeError, struct.error) as e:
        ap.error(str(e))


if __name__ == "__main__":
    main()
