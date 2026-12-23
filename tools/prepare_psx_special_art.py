#!/usr/bin/env python3
"""Rebuild named native source atlas from owned original PS-X EXE/BIN.BIN.
Uses pinned lainTSX crop recipes + existing locally supplied jPSXdec and ImageMagick.
No web asset images, network access, or copyrighted pixels bundled here.
"""

import argparse, concurrent.futures, hashlib, json, re, shutil, struct, subprocess, tempfile
from pathlib import Path
from PIL import Image
from import_psx_archive import image_read, napk

EXE_SHA = "33e8e8f8ae7eea1a94d392dc851f639090633bcfb037de164ac5c3a39ef02f95"
BIN_SHA = "a82fa6d8b97271ac6bb6b44ed3c6c730c3fb30622a0db8f703ada8d1fa4fd132"
HASHES = {
    "sprites.json": "c93299a957d8ade954f94ac75eb9b09293e79af8d6fb553a1fcb1572a5833d61",
    "bin_bin.json": "90cf1fa8973643f7a6285f9fd54c76c0b8d0943e50380c12be385396b2c04512",
    "site_A_images.json": "ec75b30774a8916ba5c4e2cafb8793ee7fd17afab137971f40d13b99d3651d65",
    "site_B_images.json": "a07633f582eaf9a9b53a5fa2421b872f3b693a8ad7b8c28d0cbff7b078eada52",
}
TABLES = {
    "bin_bin.json": (0x80098EE8, 44),
    "site_A_images.json": (0x8009A460, 790),
    "site_B_images.json": (0x8009BD10, 558),
}
EXE_NAMES = {
    0: "main_scene_bg",
    1: "gray_ring_lof",
    2: "gray_ring_life",
    3: "gray_ring_sides",
    4: "purple_ring_site_a",
    5: "purple_ring_site_b",
    6: "middle_ring",
    7: "purple_ring_level_font",
    13: "dark_gray_box",
    14: "light_gray_box",
    15: "lda",
    16: "lda_dark",
    17: "tda",
    18: "cou",
    19: "sskn",
    20: "generic_node",
    21: "dc",
    22: "dia",
    23: "lda_gold",
    24: "lda_active",
    25: "lda_viewed",
    26: "lda_dark_viewed",
    27: "tda_viewed",
    28: "cou_viewed",
    29: "sskn_viewed",
    30: "generic_node_viewed",
    31: "dc_viewed",
    32: "dia_viewed",
    33: "gate_mirror",
    34: "gray_gradient",
}
BIN_NAMES = {
    (30, 0): "end_cylinder_2",
    (8, 0): "jp_font",
    (1, 0): "font_3",
    (1, 1): "font_2",
    (1, 2): "font_1",
    (32, 0): "polytan_body",
    (33, 0): "polytan_left_arm",
    (34, 0): "polytan_right_arm",
    (35, 0): "polytan_left_leg",
    (36, 0): "polytan_right_leg",
    (37, 0): "polytan_head",
    (38, 0): "polytan_bg_leg",
    (39, 0): "polytan_bg_head",
    (41, 0): "polytan_skeleton",
    (11, 0): "sskn_background",
}
NORMAL = "000000 5252b5 423a7b 312142 5a5ab5 a5c5c5 6b6bb5 7b7bbd 8484bd 9494bd 63738c a5a5c5 b5b5d6 c5c5e6 d6d6f7"
ACTIVE = "000000 84f7c5 429473 002929 8cf7ce ffffff 94f7d6 9cf7de a5f7e6 adf7ef 7b9494 b5fff7 cefff7 e6fff7 ffffff"
GOLD = "000000 a5a500 424200 737300 adad10 ffffc5 b5b529 bdbd42 c5c552 cece6b b5b563 d6d684 dedead efefd6 ffffff"
NODE_NAMES = ("lda", "tda", "cou", "sskn", "generic_node", "dc", "dia")
OPTIONS = {
    "-crop",
    "+append",
    "-append",
    "-flop",
    "-transparent",
    "-fill",
    "-opaque",
    "-background",
    "-fuzz",
    "-alpha",
    "-colors",
    "-colorspace",
    "-compose",
    "-composite",
    "-mode",
    "+clone",
}
WORDS = {
    "magick",
    "montage",
    "concatenate",
    "none",
    "black",
    "white",
    "background",
    "gray",
    "off",
    "copy_opacity",
    "(",
    ")",
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def load_metadata(root, name, exe=None):
    raw = (root / name).read_bytes()
    if sha(raw) != HASHES[name]:
        raise ValueError("metadata must match pinned source " + name)
    rows = json.loads(raw)
    if exe is not None:
        address, count = TABLES[name]
        if len(rows) != count:
            raise ValueError("unexpected table count")
        pairs = struct.iter_unpack("<II", image_read(exe, address, count * 8))
        if any(
            (sector * 2048, size) != (r["offset"], r["size"])
            for (sector, size), r in zip(pairs, rows)
        ):
            raise ValueError("metadata differs from original executable table " + name)
    return rows


def tim_end(raw, begin=0):
    if begin < 0 or begin + 20 > len(raw) or raw[begin : begin + 4] != b"\x10\0\0\0":
        raise ValueError("not TIM")
    flags = struct.unpack_from("<I", raw, begin + 4)[0]
    mode = flags & 7
    if flags & ~15 or mode > 3:
        raise ValueError("bad TIM flags")
    at = begin + 8
    if flags & 8:
        n, x, y, w, h = struct.unpack_from("<I4H", raw, at)
        if (
            not w
            or not h
            or x + w > 1024
            or y + h > 512
            or n != 12 + 2 * w * h
            or at + n > len(raw)
            or mode < 2
            and w < (16, 256)[mode]
        ):
            raise ValueError("bad CLUT")
        at += n
    elif mode < 2:
        raise ValueError("paletted TIM lacks CLUT")
    n, x, y, w, h = struct.unpack_from("<I4H", raw, at)
    if not w or not h or x + w > 1024 or y + h > 512 or n != 12 + 2 * w * h or at + n > len(raw):
        raise ValueError("bad TIM image bounds")
    return at + n


def scan_exe(raw):
    offsets = []
    for i in range(0, len(raw) - 19, 4):
        if raw[i : i + 4] != b"\x10\0\0\0":
            continue
        try:
            end = tim_end(raw, i)
        except (ValueError, struct.error):
            continue
        offsets.append((i, end))
    if len(offsets) != 35:
        raise ValueError(f"expected 35 original EXE TIMs, got {len(offsets)}")
    if any(a[1] > b[0] for a, b in zip(offsets, offsets[1:])):
        raise ValueError("overlapping EXE TIMs")
    return offsets


def run(argv, cwd, timeout=40):
    p = subprocess.run(
        [str(x) for x in argv],
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=timeout,
    )
    if p.returncode:
        raise ValueError(f"{argv[0]} failed: {p.stderr[-1500:].decode(errors='replace')}")
    return p


def decode_tim(raw, key, work, jar):
    end = tim_end(raw)
    if end != len(raw):
        raise ValueError("trailing TIM record bytes " + key)
    src = work / (key + ".tim")
    src.write_bytes(raw)
    run(["java", "-Xmx128m", "-jar", jar, "-f", src, "-static", "tim"], work)
    files = list(work.glob(key + "_p*.png"))
    if not files:
        raise ValueError("no decoded PNG " + key)
    outputs = {}
    for file in files:
        m = re.fullmatch(re.escape(key) + r"_p([0-9]+)\.png", file.name)
        if m is None:
            raise ValueError("unexpected TIM output name")
        n = int(m[1])
        target = work / f"{key}_p{n}.png"
        if file != target:
            file.rename(target)
        with Image.open(target) as im:
            if im.format != "PNG" or min(im.size) < 1 or max(im.size) > 2048:
                raise ValueError("bad TIM PNG")
        outputs[n] = target
    src.unlink()
    return outputs


def decode_records(items, work, jar, jobs):
    if not 1 <= jobs <= 4:
        raise ValueError("jobs must be 1..4")
    results = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = {pool.submit(decode_tim, raw, key, work, jar): key for key, raw in items}
        for f in concurrent.futures.as_completed(futures):
            results[futures[f]] = f.result()
    return results


def recolor(src, dst, palette):
    lookup = {
        tuple(bytes.fromhex(a)): tuple(bytes.fromhex(b))
        for a, b in zip(NORMAL.split(), palette.split())
    }
    with Image.open(src) as p:
        im = p.convert("RGBA")
        pixels = []
        for rgb in im.getdata():
            color = lookup.get(rgb[:3])
            if color is None:
                raise ValueError(f"unknown original node color {rgb[:3]}")
            pixels.append((*color, rgb[3]))
        im.putdata(pixels)
        im.save(dst)


def recipe_argv(command, magick):
    words = command.split(" ")
    if words[0] != "magick" or not words[-1].endswith(".png"):
        raise ValueError("bad pinned recipe")
    for w in words:
        if w in OPTIONS or w in WORDS:
            continue
        if re.fullmatch(r"[A-Za-z0-9_\.\[\]-]+\.png", w):
            continue
        if re.fullmatch(r"(?:[0-9]+x[0-9]+\+[0-9]+\+[0-9]+|#[0-9A-Fa-f]{8}|[0-9]+%?)", w):
            continue
        raise ValueError("unsupported recipe argument")
    return [magick, *words[1:]]


def pack_atlas(files, out):
    images = {}
    for f in files:
        if not f.name.endswith(".png"):
            raise ValueError("unexpected sprite file")
        name = "_".join(s[0].upper() + s[1:] for s in f.stem.split("_"))
        if name in images:
            raise ValueError("duplicate sprite")
        with Image.open(f) as im:
            images[name] = im.convert("RGBA")
    if len(images) != 172:
        raise ValueError(f"expected 172 atlas sprites, got {len(images)}")
    # Deterministic height-sorted shelf layout; no rotation, trimming, resizing.
    canvas = Image.new("RGBA", (2048, 2048))
    x = y = h = 0
    entries = []
    names = []
    for name, im in sorted(images.items(), key=lambda p: (-p[1].height, -p[1].width, p[0])):
        w, hh = im.size
        if min(w, hh) < 1 or max(w, hh) > 2048:
            raise ValueError("sprite extent invalid")
        if x + w > 2048:
            y += h
            x = h = 0
        if y + hh > 2048:
            raise ValueError("sprite atlas exceeds 2048x2048")
        canvas.paste(im, (x, y))
        entries.append(dict(x=x, y=y, w=w, h=hh))
        names.append(name)
        x += w
        h = max(h, hh)
    canvas.save(out / "game.png")
    (out / "sprite_atlas.json").write_text(json.dumps(entries), encoding="utf-8")
    (out / "textures.ts").write_text(
        "export enum Texture { " + ",".join(names) + " };\n", encoding="utf-8"
    )
    return {n: (r["w"], r["h"]) for n, r in zip(names, entries)}


def atlas(exe, bin_data, metadata, jar, out, jobs):
    if sha(exe) != EXE_SHA or sha(bin_data) != BIN_SHA:
        raise ValueError("verified original EXE/BIN.BIN required")
    rows = load_metadata(metadata, "bin_bin.json", exe)
    recipes = load_metadata(metadata, "sprites.json")
    if out.exists():
        raise ValueError("new output required")
    magick = shutil.which("magick")
    if not magick or not shutil.which("java") or not jar.is_file():
        raise ValueError("require local ImageMagick 7, Java, jPSXdec")
    offsets = scan_exe(exe)
    items = [(f"exe_{i}", exe[a:b]) for i, (a, b) in enumerate(offsets)]
    for i, e in enumerate(rows):
        if i == 20:
            continue  # voice-name index, not TIM
        a, n = e["offset"], e["size"]
        if not 0 <= a < a + n <= len(bin_data):
            raise ValueError("BIN extent invalid")
        raw = bin_data[a : a + n]
        if e["compressed"]:
            raw = napk(raw, 2 * 1024 * 1024)
        items.append((f"bin_{i}", raw))
    with tempfile.TemporaryDirectory(prefix="psx-art-", dir=out.parent) as tmp:
        w = Path(tmp)
        sprites = w / "sprites"
        sprites.mkdir()
        result = decode_records(items, w, jar, jobs)
        for i in range(35):
            src = result[f"exe_{i}"][0]
            shutil.copyfile(src, w / f"SLPS_016.03[{i}]_p00.png")
            if i in EXE_NAMES:
                shutil.copyfile(src, sprites / (EXE_NAMES[i] + ".png"))
        shutil.copyfile(result["bin_0"][0], w / "BIN.BIN[0]_p00.png")
        for (i, n), name in BIN_NAMES.items():
            shutil.copyfile(result[f"bin_{i}"][n], sprites / (name + ".png"))
        for name in NODE_NAMES:
            for label, palette in (("active", ACTIVE), ("gold", GOLD)):
                recolor(sprites / (name + ".png"), sprites / (name + "_" + label + ".png"), palette)
        for item in recipes:
            for command in item["commands"]:
                run(recipe_argv(command, magick), w)
            name = item["name"]
            if not re.fullmatch(r"[A-Za-z0-9_]+\.png", name):
                raise ValueError("unsafe sprite output name")
            shutil.copyfile(w / name, sprites / name)
        stage = w / "atlas"
        stage.mkdir()
        dims = pack_atlas(sorted(sprites.glob("*.png")), stage)
        (stage / "source_art_manifest.json").write_text(
            json.dumps(
                dict(
                    exe_sha256=EXE_SHA,
                    bin_sha256=BIN_SHA,
                    jar_sha256=sha(jar.read_bytes()),
                    metadata_sha256=HASHES,
                    images=dims,
                    decoded_records=len(result),
                ),
                indent=2,
            )
        )
        stage.rename(out)
    print(
        json.dumps(
            dict(
                sprites=len(dims),
                decoded_records=len(items),
                atlas_sha256=sha((out / "game.png").read_bytes()),
            )
        )
    )


def site_images(exe, data, metadata, jar, out, site, jobs, selected):
    if sha(exe) != EXE_SHA:
        raise ValueError("verified original executable required")
    rows = load_metadata(metadata, f"site_{site}_images.json", exe)
    if out.exists():
        raise ValueError("new output required")
    if not selected:
        selected = [i for i, e in enumerate(rows) if not e.get("skip")]
    if len(set(selected)) != len(selected):
        raise ValueError("duplicate selected image")
    items = []
    for i in selected:
        if not 0 <= i < len(rows) or rows[i].get("skip"):
            raise ValueError(f"not ordinary SITE{site} image {i}")
        e = rows[i]
        a, n = e["offset"], e["size"]
        if a + n > len(data):
            raise ValueError("SITE extent invalid")
        items.append((f"site_{i}", napk(data[a : a + n], 2 * 1024 * 1024)))
    with tempfile.TemporaryDirectory(prefix="psx-site-", dir=out.parent) as tmp:
        w = Path(tmp)
        stage = w / "images"
        stage.mkdir()
        result = decode_records(items, w, jar, jobs)
        for i in selected:
            shutil.copyfile(result[f"site_{i}"][0], stage / f"{i}.png")
        (stage / "source_image_manifest.json").write_text(
            json.dumps(
                dict(site=site, archive_sha256=sha(data), exe_sha256=EXE_SHA, indices=selected),
                indent=2,
            )
        )
        stage.rename(out)
    print(json.dumps(dict(site=site, images=len(selected))))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="mode", required=True)
    for mode, data in (("atlas", "bin"), ("site-images", "site_bin")):
        m = sub.add_parser(mode)
        for name in ("exe", data, "metadata", "jar", "output"):
            m.add_argument(name, type=Path)
        m.add_argument("--jobs", type=int, default=2)
        if mode == "site-images":
            m.add_argument("--site", choices=("A", "B"), required=True)
            m.add_argument("--index", type=int, action="append", default=[])
    a = p.parse_args()
    try:
        if (
            not a.output.parent.is_dir()
            or shutil.disk_usage(a.output.parent).free < 256 * 1024 * 1024
        ):
            raise ValueError("output parent must exist with ≥256MiB free")
        if a.mode == "atlas":
            atlas(
                a.exe.read_bytes(),
                a.bin.read_bytes(),
                a.metadata,
                a.jar.resolve(),
                a.output.resolve(),
                a.jobs,
            )
        else:
            site_images(
                a.exe.read_bytes(),
                a.site_bin.read_bytes(),
                a.metadata,
                a.jar.resolve(),
                a.output.resolve(),
                a.site,
                a.jobs,
                a.index,
            )
    except (
        OSError,
        ValueError,
        KeyError,
        IndexError,
        struct.error,
        subprocess.TimeoutExpired,
    ) as e:
        p.error(str(e))


if __name__ == "__main__":
    main()
