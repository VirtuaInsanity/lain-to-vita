#!/usr/bin/env python3
"""Extract exact SSkn layers from authorized local original atlas, no networking."""

import argparse, hashlib, json, re, struct
from pathlib import Path
from compose_change import read_png, ATLAS_SIZE

SPRITES = (
    ("Sskn_Background", 152, 192),
    ("Sskn_Progress_Bar", 170, 10),
    ("Sskn_Background_Text_1", 152, 39),
    ("Sskn_Background_Text_2", 152, 31),
    ("Sskn_Dango", 123, 14),
    ("Sskn_Text_Wrapper_Active", 106, 12),
    ("Sskn_Text_Wrapper_Inactive", 106, 12),
    ("Sskn_Icon", 92, 80),
    ("Sskn_Upgrade", 86, 18),
    ("Sskn_Arrow", 75, 7),
    ("Sskn_Cancel_Active", 69, 14),
    ("Sskn_Cancel_Inactive", 69, 14),
    ("Sskn_Top_Label", 61, 17),
    ("Sskn_Ok_Active", 32, 14),
    ("Sskn_Ok_Inactive", 32, 14),
    ("Sskn_Line", 29, 1),
    *((f"Sskn_Progress_Bar_Indicator_{i}", 7, 7) for i in range(1, 7)),
)


def compile_sskn(atlas, rects, textures):
    art = read_png(atlas, ATLAS_SIZE)
    m = re.fullmatch(
        r"\s*export\s+enum\s+Texture\s*\{(.*?)\}\s*;?\s*",
        textures.read_text(encoding="utf-8"),
        re.S,
    )
    if not m:
        raise ValueError("invalid enum")
    names = [x.strip() for x in m.group(1).strip().rstrip(",").split(",")]
    rows = json.loads(rects.read_text(encoding="utf-8"))
    if len(names) != len(rows) or len(set(names)) != len(names):
        raise ValueError("atlas mismatch")
    hdr = bytearray(struct.pack("<4sHH", b"LVS1", len(SPRITES), 0))
    pix = bytearray()
    for i, (name, w, h) in enumerate(SPRITES):
        r = rows[names.index(name)]
        x, y, rw, rh = (r[k] for k in ("x", "y", "w", "h"))
        if (
            any(type(v) is not int for v in (x, y, rw, rh))
            or (rw, rh) != (w, h)
            or x < 0
            or y < 0
            or x + w > 2048
            or y + h > 2048
        ):
            raise ValueError("bad source rectangle " + name)
        hdr.extend(struct.pack("<HHHHI", i, w, h, 0, 8 + 12 * len(SPRITES) + len(pix)))
        pix.extend(art.crop((x, y, x + w, y + h)).tobytes())
    return bytes(hdr + pix)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for n in ("atlas", "rects", "textures", "output"):
        p.add_argument("--" + n, type=Path, required=True)
    a = p.parse_args()
    try:
        b = compile_sskn(a.atlas, a.rects, a.textures)
        with a.output.open("xb") as f:
            f.write(b)
        print(
            json.dumps(
                dict(bytes=len(b), sha256=hashlib.sha256(b).hexdigest(), sprites=len(SPRITES))
            )
        )
    except (ValueError, IndexError, KeyError, OSError) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    main()
