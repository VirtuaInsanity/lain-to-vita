#!/usr/bin/env python3
"""Compile existing native special packs from the direct original TIM atlas and original LAPK sheets.
Uses pinned public source metadata/GLB geometry (not a claim of raw PS1 GPU model equivalence).
No media download or overwrite. Output is a private staging special directory.
"""

import argparse, hashlib, json, re, struct
from pathlib import Path
from PIL import Image
import prepare_title, prepare_hub, prepare_gate_native, prepare_sskn, prepare_polytan, prepare_media_art, prepare_dialogue, prepare_boot, compose_change


def produce(atlasdir, lapk, reference, out):
    if out.exists():
        raise ValueError("output must be new")
    atlas = atlasdir / "game.png"
    rects = atlasdir / "sprite_atlas.json"
    textures = atlasdir / "textures.ts"
    meta = json.loads((atlasdir / "source_art_manifest.json").read_text(encoding="utf-8"))
    if len(meta["images"]) != 172 or meta["decoded_records"] != 78:
        raise ValueError("direct source art manifest required")
    d = json.loads((lapk / "lapk_manifest.json").read_text(encoding="utf-8"))
    if d["counts"] != [639, 63] or not d["exe_lapk_table_verified"]:
        raise ValueError("direct verified source LAPK sheets required")
    src = reference / "src" / "static"
    fonts = src / "json" / "fonts.json"
    models = src / "models"
    out.mkdir(parents=True)
    rows = []

    def save(name, data):
        with (out / name).open("xb") as f:
            f.write(data)
        rows.append(dict(name=name, size=len(data), sha256=hashlib.sha256(data).hexdigest()))
        print(name, len(data), rows[-1]["sha256"], flush=True)

    im = prepare_title.sprites_from_atlas(atlas, rects, textures)
    assets, _ = prepare_title.pack_assets(im, fonts)
    save("title.lvt", prepare_title.encode(assets))
    gate = prepare_gate_native.load_images(atlas, rects, textures, fonts)
    save(
        "gate.lvg",
        prepare_gate_native.encode(gate, prepare_gate_native.load_mesh(models / "gate_mirror.glb")),
    )
    save("sskn.lvs", prepare_sskn.compile_sskn(atlas, rects, textures))
    save("polytan.lvp", prepare_polytan.compile_pack(atlas, rects, textures, fonts))
    save(
        "media.lva",
        prepare_media_art.atlas_pack(atlas, rects, textures, fonts, models / "cut_cube.glb"),
    )
    save("ending.lvd", prepare_dialogue.compile_art(atlas, rects, textures, lapk))
    h = argparse.Namespace(
        atlas=atlas,
        rects=rects,
        textures=textures,
        fonts=fonts,
        site_a=src / "json" / "site_a.json",
        site_b=src / "json" / "site_b.json",
        model=models / "crystal.glb",
        lapk_dir=lapk,
    )
    save("hub.lvh", prepare_hub.compile_hub(h))
    art = compose_change.from_atlas(atlas, rects, textures)
    for site in ("a", "b"):
        name = f"change-{site}.lvc"
        compose_change.write_capture(
            out / name, compose_change.compose(art, site, compose_change.VITA_CAPTURE_SIZE)
        )
        data = (out / name).read_bytes()
        rows.append(dict(name=name, size=len(data), sha256=hashlib.sha256(data).hexdigest()))
    prepare_boot.prepare(atlas, rects, textures, out / "boot.lvc")
    data = (out / "boot.lvc").read_bytes()
    rows.append(dict(name="boot.lvc", size=len(data), sha256=hashlib.sha256(data).hexdigest()))
    names = [
        n.strip()
        for n in textures.read_text(encoding="utf-8")
        .split("{", 1)[1]
        .split("}", 1)[0]
        .rstrip(",")
        .split(",")
    ]
    # Atlas generator includes whitespace after last enum; strip each name.
    r = json.loads(rects.read_text(encoding="utf-8"))[names.index("Orb")]
    with Image.open(atlas) as a:
        if (r["w"], r["h"]) != (64, 64):
            raise ValueError("original orb dimensions mismatch")
        orb = a.convert("RGBA").crop((r["x"], r["y"], r["x"] + 64, r["y"] + 64))
    (out / "idle").mkdir()
    save("idle/orb.lvo", struct.pack("<4sHH", b"LVO1", 64, 64) + orb.tobytes())
    (out / "special_manifest.json").write_text(
        json.dumps(
            dict(
                atlas_source=meta,
                lapk_source=d["source_sha256"],
                classification="direct original TIM/LAPK; pinned web source scene-layout/mesh geometry; not raw PS1 framebuffer equivalence",
                packs=rows,
            ),
            indent=2,
        ),
        encoding="utf-8",
    )
    print(json.dumps(dict(packs=len(rows), bytes=sum(r["size"] for r in rows))), flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("atlas", "lapk", "reference", "output"):
        p.add_argument(name, type=Path)
    a = p.parse_args()
    try:
        produce(a.atlas, a.lapk, a.reference, a.output)
    except (OSError, ValueError, KeyError, IndexError, struct.error) as e:
        p.error(str(e))
