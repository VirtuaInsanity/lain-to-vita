#!/usr/bin/env python3
"""Local original-art Site/entry pack, no media fetching or redistribution."""

import argparse, hashlib, json, math, re, struct
from pathlib import Path
from PIL import Image
from compose_change import read_png, ATLAS_SIZE

NODE_NAMES = ("Lda", "Tda", "Cou", "Dc", "Dia", "Sskn", "Generic_Node")
BASE = (
    "Main_Scene_Bg",
    "Middle_Ring",
    "Big_Hud",
    "Medium_Hud",
    "Boring_Hud",
    "Font_1",
    "Font_2",
    "Font_3",
)
RINGS = (
    "Gray_Ring_Lof",
    "Gray_Ring_Life",
    "Gray_Ring_Sides",
    "Purple_Ring_Site_A",
    "Purple_Ring_Site_B",
    "Purple_Ring_Level_Font",
)
CRYSTAL_HASH = "2718a82db07d7adc8a1a547e4c886134cc99498c6349a91eb2c1f0c41099690f"
FRAME_IDS = (636, 637, 638, 0)
W, H = 4096, 24


def get_art(atlas, rects, enum):
    image = read_png(atlas, ATLAS_SIZE)
    m = re.fullmatch(
        r"\s*export\s+enum\s+Texture\s*\{(.*?)\}\s*;?\s*", enum.read_text(encoding="utf-8"), re.S
    )
    if not m:
        raise ValueError("invalid generated enum")
    names = [x.strip() for x in m.group(1).strip().rstrip(",").split(",")]
    rows = json.loads(rects.read_text(encoding="utf-8"))
    if len(names) != len(rows) or len(set(names)) != len(names):
        raise ValueError("atlas/enum mismatch")
    out = {}
    for name in (*BASE, *RINGS, *(a + b for a in NODE_NAMES for b in ("", "_Active", "_Viewed"))):
        r = rows[names.index(name)]
        x, y, w, h = (r[k] for k in ("x", "y", "w", "h"))
        if (
            any(type(v) is not int for v in (x, y, w, h))
            or min(w, h) <= 0
            or min(x, y) < 0
            or x + w > 2048
            or y + h > 2048
        ):
            raise ValueError("bad rect " + name)
        out[name] = image.crop((x, y, x + w, y + h))
    return out


def uv(a, u, v):
    return a.getpixel(
        (
            min(a.width - 1, max(0, int(u * a.width))),
            min(a.height - 1, max(0, int((1 - v) * a.height))),
        )
    )


def local(x, n, step):
    period = n / step
    return (x % period) / period


def bake_gray(art):
    im = Image.new("RGBA", (W, H))
    for y in range(H):
        v = 1 - (y + 0.5) / H
        for x in range(W):
            u = (x + 0.5) / W
            seg = int(u * 64)
            q, el = divmod(seg, 16)
            r = local(u, 1, 64)
            if el < 8:
                if 0.35 < v < 0.65:
                    im.putpixel((x, y), (66, 66, 82, 255))
                continue
            if el in (8, 15):
                slope = (1 - r if el == 8 else r) * 0.35
                if not slope < v < 1 - slope:
                    continue
            tex = art[
                "Gray_Ring_Sides" if q % 2 else "Gray_Ring_Lof" if q == 0 else "Gray_Ring_Life"
            ]
            p = uv(tex, local(u, 8, 64), v)
            if q % 2 and p[3] < 255:
                continue
            im.putpixel((x, y), p)
    return im


def bake_purple(art, site, level):
    im = Image.new("RGBA", (W, H))
    tex = art["Purple_Ring_Site_" + site]
    font = art["Purple_Ring_Level_Font"]
    offsets = (0.031, 0.026, 0.0218, 0.0176, 0.0131, 0.009, 0.005, 0.001, 0.039, 0.035)
    for y in range(H):
        v = 1 - (y + 0.5) / H
        for x in range(W):
            u = (x + 0.5) / W
            el = int(u * 256) % 128
            one = local(u, 1, 256)
            two = local(u, 2, 256)
            p = None
            sample_tex = False
            if el < 111 and v > 0.8:
                p = (83, 83, 178, 255)
            elif el == 111:
                if v > 0.8 or 1 - v < 1 - 0.8 * (1 - one) - 0.6:
                    p = (83, 83, 178, 255)
            elif 110 < el < 113:
                val = 1 - 0.8 * one
                if val - 0.4 < v < val:
                    p = (83, 83, 178, 255)
            elif 112 < el < 116 and v < 0.2:
                p = (83, 83, 178, 255)
            elif 115 < el < 118:
                if (v < 0.2 and two < 0.4) or v < 1 - 0.8 * (1 - two):
                    sample_tex = True
            elif 117 < el < 124:
                sample_tex = True
            elif el in (124, 125):
                off = offsets[level // 10 if el == 124 else level % 10]
                p = uv(
                    font,
                    1 - local(0.5 - ((u - off + (0.004 if el == 124 else 0)) % 0.5), 11, 256),
                    v,
                )
            elif 125 < el < 128 and v > 0.8 * two:
                sample_tex = True
            if sample_tex:
                p = uv(tex, 1 - local(0.5 - ((u + 0.172) % 0.5), 12, 256), v)
            if p:
                im.putpixel((x, y), p)
    return im


def frame(directory, index):
    im = read_png(directory / f"lain_frames_{index//25}.png", (2048, 2048))
    n = index % 25
    x = n % 5 * 352
    y = n // 5 * 367
    return im.crop((x, y, x + 352, y + 367))


def metadata(fonts, site_a, site_b, model):
    data = json.loads(fonts.read_text(encoding="utf-8"))
    out = bytearray()
    for k in (0, 1):
        for code in range(32, 127):
            v = data[k]["glyphs"].get(chr(code))
            if code == 32:
                v = [0, 0, 8, 8, 4]
            if not v or not any(v):
                v = [0, 0, 0, 0, 0]
            if (
                len(v) != 5
                or any(type(x) is not int or x < 0 or x > 256 for x in v)
                or v[0] + v[2] > 256
                or v[1] + v[3] > 136
            ):
                raise ValueError("invalid font glyph")
            out.extend(struct.pack("<5H", *v))
    nodes = []
    for i, p in enumerate((site_a, site_b)):
        for floor, rows in enumerate(json.loads(p.read_text(encoding="utf-8"))):
            for row in rows:
                for n in row:
                    if n:
                        nodes.append((i, floor, n["position"], n["id"], n["title"]))
    nodes.sort()
    if len(nodes) != 716:
        raise ValueError("expected 716 nodes")
    for site, floor, pos, key, title in nodes:
        b = title.encode("ascii", "replace")
        if key != f'{floor:02}{pos:02}{"ab"[site]}' or len(b) > 63:
            raise ValueError("invalid node title")
        out.extend(key.encode() + b.ljust(64, b"\0"))
    raw = model.read_bytes()
    if hashlib.sha256(raw).hexdigest() != CRYSTAL_HASH:
        raise ValueError("unexpected crystal model")
    jn = struct.unpack_from("<I", raw, 12)[0]
    doc = json.loads(raw[20 : 20 + jn])
    buf = raw[28 + jn :]
    for i in range(12):
        out.extend(struct.pack("<3f", *struct.unpack_from("<3f", buf, i * 12)))
    out.extend(buf[384:408])
    return bytes(out)


def compile_hub(a):
    art = get_art(a.atlas, a.rects, a.textures)
    ims = [art[k] for k in BASE] + [
        art[n + s] for n in NODE_NAMES for s in ("", "_Active", "_Viewed")
    ]
    ims.extend(frame(a.lapk_dir, i) for i in FRAME_IDS)
    ims.append(bake_gray(art))
    ims.extend(
        bake_purple(art, site, floor)
        for site, count in [("A", 23), ("B", 14)]
        for floor in range(count)
    )
    assert len(ims) == 71
    data = bytearray(struct.pack("<4sHH", b"LVH1", len(ims), 0))
    pix = bytearray()
    for i, im in enumerate(ims):
        data.extend(struct.pack("<HHHHI", i, *im.size, 0, 8 + 12 * len(ims) + len(pix)))
        pix.extend(im.tobytes())
    return bytes(data + pix + metadata(a.fonts, a.site_a, a.site_b, a.model))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for n in (
        "atlas",
        "rects",
        "textures",
        "fonts",
        "site-a",
        "site-b",
        "model",
        "lapk-dir",
        "output",
    ):
        p.add_argument("--" + n, type=Path, required=True)
    a = p.parse_args()
    try:
        out = compile_hub(a)
        with a.output.open("xb") as f:
            f.write(out)
        print(
            json.dumps(
                dict(
                    bytes=len(out),
                    sha256=hashlib.sha256(out).hexdigest(),
                    sprites=71,
                    original_frames=list(FRAME_IDS),
                )
            )
        )
    except (KeyError, IndexError, OSError, ValueError, struct.error) as e:
        p.error(str(e))


if __name__ == "__main__":
    main()
