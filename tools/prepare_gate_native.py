#!/usr/bin/env python3
"""Pack actual local lainTSX GaTE artwork + GLB mesh for native animation."""

from __future__ import annotations
import argparse, json, re, struct, math, hashlib
from pathlib import Path
from PIL import Image
from compose_change import read_png, ATLAS_SIZE
from prepare_title import prompt_strip

SPRITES = (
    ("Blue_Binary", 192, 32),
    ("Blue_Binary_One", 3, 8),
    ("Blue_Binary_Zero", 7, 8),
    ("Gate_Mirror", 256, 88),
    ("Gate_Pass", 119, 16),
    ("Gate_Pass_Underline", 320, 1),
    ("You_Got_An_Access_Pass", 111, 24),
    ("Change_Site_Enable", 145, 10),
    ("Left_Gate_Thing", 50, 26),
    ("Right_Gate_Thing", 50, 26),
    ("Font_1", 256, 136),
)
REVISION = "7eb05f546f8a7a797a56edc4e0ca5162ced1c4d4"
MODEL_SHA256 = "e5b831c537f24c498478deae392ba7ec1696649efe80099c804fcef53ab02392"


def load_images(atlas, rects, textures, fonts):
    art = read_png(atlas, ATLAS_SIZE)
    rows = json.loads(rects.read_text(encoding="utf-8"))
    decl = re.fullmatch(
        r"\s*export\s+enum\s+Texture\s*\{(.*?)\}\s*;?\s*",
        textures.read_text(encoding="utf-8"),
        re.S,
    )
    if not decl:
        raise ValueError("expected generated Texture enum")
    names = [x.strip() for x in decl.group(1).strip().rstrip(",").split(",")]
    if len(names) != len(rows) or len(set(names)) != len(names):
        raise ValueError("atlas/enum mismatch")
    out = []
    for name, w, h in SPRITES:
        r = rows[names.index(name)]
        x, y, rw, rh = (r[k] for k in ("x", "y", "w", "h"))
        if (
            any(type(v) is not int for v in (x, y, rw, rh))
            or (rw, rh) != (w, h)
            or x < 0
            or y < 0
            or x + w > art.width
            or y + h > art.height
        ):
            raise ValueError(f"invalid {name} rectangle")
        out.append(art.crop((x, y, x + w, y + h)))
    glyphs = json.loads(fonts.read_text(encoding="utf-8"))[1]["glyphs"]
    prompt, offset = prompt_strip(out.pop(), glyphs, "press ANY  button")
    if prompt.size != (136, 9) or offset != (64.0, 0.0):
        raise ValueError("unexpected medium font prompt geometry")
    out.append(prompt)
    return out


def load_mesh(model):
    raw = model.read_bytes()
    if hashlib.sha256(raw).hexdigest() != MODEL_SHA256:
        raise ValueError("not the pinned gate_mirror.glb")
    magic, ver, n = struct.unpack_from("<4sII", raw)
    if (magic, ver, n) != (b"glTF", 2, len(raw)):
        raise ValueError("invalid GLB")
    jn, kind = struct.unpack_from("<I4s", raw, 12)
    if kind != b"JSON":
        raise ValueError("missing GLB JSON")
    doc = json.loads(raw[20 : 20 + jn])
    bn, kind = struct.unpack_from("<I4s", raw, 20 + jn)
    if kind != b"BIN\0" or 28 + jn + bn != len(raw):
        raise ValueError("invalid GLB BIN")
    buf = raw[28 + jn :]
    p = doc["meshes"][0]["primitives"][0]
    scale = doc["nodes"][0]["scale"]

    def accessor(i, fmt, n):
        a = doc["accessors"][i]
        v = doc["bufferViews"][a["bufferView"]]
        off = v.get("byteOffset", 0) + a.get("byteOffset", 0)
        st = struct.Struct(fmt)
        if (
            a["count"] != n
            or v.get("byteStride", st.size) != st.size
            or off + st.size * n > len(buf)
        ):
            raise ValueError("invalid accessor")
        return [st.unpack_from(buf, off + j * st.size) for j in range(n)]

    pos = accessor(p["attributes"]["POSITION"], "<3f", 52)
    uv = accessor(p["attributes"]["TEXCOORD_0"], "<2f", 52)
    indices = accessor(p["indices"], "<H", 84)
    out = bytearray()
    for xyz, t in zip(pos, uv):
        vals = [x * s for x, s in zip(xyz, scale)] + list(t)
        if any(not math.isfinite(v) or abs(v) > 8 for v in vals):
            raise ValueError("invalid mirror vertex")
        out.extend(struct.pack("<5f", *vals))
    for (i,) in indices:
        if i >= 52:
            raise ValueError("invalid mirror index")
        out.extend(struct.pack("<H", i))
    return bytes(out)


def encode(images, mesh):
    hdr = bytearray(struct.pack("<4sHH", b"LVG1", len(images), 0))
    payload = bytearray()
    for i, im in enumerate(images):
        hdr.extend(struct.pack("<HHHHI", i, *im.size, 0, 8 + 12 * len(images) + len(payload)))
        payload.extend(im.tobytes())
    return bytes(hdr + payload + mesh)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for n in ("atlas", "rects", "textures", "fonts", "model", "output"):
        p.add_argument("--" + n, type=Path, required=True)
    a = p.parse_args()
    try:
        images = load_images(a.atlas, a.rects, a.textures, a.fonts)
        mesh = load_mesh(a.model)
        content = encode(images, mesh)
        with a.output.open("xb") as f:
            f.write(content)
        print(
            json.dumps(
                {
                    "revision": REVISION,
                    "bytes": len(content),
                    "sha256": hashlib.sha256(content).hexdigest(),
                    "sprites": len(images),
                    "triangles": 28,
                }
            )
        )
    except (ValueError, KeyError, IndexError, OSError, struct.error) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    main()
