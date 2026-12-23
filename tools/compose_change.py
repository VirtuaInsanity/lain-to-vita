#!/usr/bin/env python3
"""Compose the pinned lainTSX Change Site frame from private local inputs.

No asset downloading, disc processing, generated replacements or user data in
the project. The caller is responsible for using rights-cleared source pixels.
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import re
import struct

from PIL import Image, ImageOps

REVISION = "7eb05f546f8a7a797a56edc4e0ca5162ced1c4d4"
ATLAS_SIZE = (2048, 2048)
NATIVE_SIZE = (800, 600)
VITA_CAPTURE_SIZE = (320, 240)
VERTICAL_FOV = 55.0
# Case-sensitive generated enum, world-space center x/y, scale factor.
# All planes lie at z=-1. Equal depth follows creation order except Disc,
# whose renderOrder=9999 puts it at the end of the transparent pass.
BASE_LAYERS = (
    ("Disc_Lof", 0.05, 0.35, 4.0),
    ("Disc_Change_Site", 0.0, 0.20, 4.0),
    ("Disc_Line", 0.0, 0.15, 4.0),
    ("Disc_Line", 0.0, 0.13, 4.0),
    ("Disc_Checking_In_Progress", 0.0, -0.10, 4.5),
    ("Disc_Slope_Line", 0.0, -0.30, 4.5),
    ("Disc_Slope_Line", 0.0, -0.32, 4.5),
)
LINE_LAYERS = tuple(("Disc_Line", 0.0, -0.285 + 0.02 * i, 4.5) for i in range(8))
# x, y, width, height, append a horizontal mirror (extract_sprites.mjs/sprites.json).
CUTS = {
    "Disc_Lof": (104, 115, 95, 29, False),
    "Disc_Change_Site": (0, 26, 132, 17, False),
    "Disc_Line": (0, 80, 144, 1, True),
    "Disc_Checking_In_Progress": (0, 90, 217, 17, False),
    "Disc_Slope_Line": (0, 144, 144, 5, True),
    "Disc": (0, 115, 102, 27, False),
    "Disc_1": (161, 51, 20, 27, False),
    "Disc_2": (188, 51, 20, 27, False),
}
EXPECTED = {name: (w * (1 + mirror), h) for name, (_, _, w, h, mirror) in CUTS.items()}


def read_png(path: Path, required: tuple[int, int] | None = None) -> Image.Image:
    with Image.open(path) as img:
        if img.format != "PNG" or (required is not None and img.size != required):
            raise ValueError(f"unexpected PNG format or size: {path}")
        if getattr(img, "n_frames", 1) != 1:
            raise ValueError(f"animated PNG is not supported: {path}")
        return img.convert("RGBA")


def from_atlas(atlas: Path, rects: Path, texture_enum: Path) -> dict[str, Image.Image]:
    image = read_png(atlas, ATLAS_SIZE)
    rows = json.loads(rects.read_text(encoding="utf-8"))
    spec = re.fullmatch(
        r"\s*export\s+enum\s+Texture\s*\{(.*?)\}\s*;?\s*",
        texture_enum.read_text(encoding="utf-8"),
        re.S,
    )
    if spec is None or not isinstance(rows, list):
        raise ValueError("expected upstream generated texture enum and atlas list")
    names = [name.strip() for name in spec.group(1).strip().rstrip(",").split(",")]
    if (
        len(names) != len(rows)
        or len(names) != len(set(names))
        or any(not re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", name) for name in names)
    ):
        raise ValueError("texture enum does not match the atlas rectangle order")
    indices = {name: i for i, name in enumerate(names)}
    result = {}
    for name, dims in EXPECTED.items():
        if name not in indices:
            raise ValueError(f"missing Change Site texture: {name}")
        row = rows[indices[name]]
        if not isinstance(row, dict) or any(
            type(row.get(k)) is not int for k in ("x", "y", "w", "h")
        ):
            raise ValueError(f"invalid atlas rectangle: {name}")
        x, y, w, h = (row[k] for k in ("x", "y", "w", "h"))
        if (w, h) != dims or x < 0 or y < 0 or x + w > ATLAS_SIZE[0] or y + h > ATLAS_SIZE[1]:
            raise ValueError(f"atlas rectangle inconsistent with pinned source: {name}")
        result[name] = image.crop((x, y, x + w, y + h))
    return result


def from_sheet(sheet: Path) -> dict[str, Image.Image]:
    image = read_png(sheet)
    if image.width != 256 or not 149 <= image.height <= 256:
        raise ValueError("unexpected bin_24_p0.png dimensions")
    result = {}
    for name, (x, y, w, h, mirror) in CUTS.items():
        piece = image.crop((x, y, x + w, y + h))
        if mirror:
            wide = Image.new("RGBA", (w * 2, h))
            wide.paste(piece)
            wide.paste(ImageOps.mirror(piece), (w, 0))
            piece = wide
        result[name] = piece
    return result


def draw(canvas: Image.Image, texture: Image.Image, x: float, y: float, scale: float) -> None:
    """Sample nearest texel at each raster pixel-center of a front-facing plane."""
    width, height = canvas.size
    f = height / (2 * math.tan(math.radians(VERTICAL_FOV) / 2))
    factor = f * scale / 1000
    left = width / 2 + f * x - texture.width * factor / 2
    top = height / 2 - f * y - texture.height * factor / 2
    x0, y0 = max(0, math.ceil(left - 0.5)), max(0, math.ceil(top - 0.5))
    x1 = min(width, math.ceil(left + texture.width * factor - 0.5))
    y1 = min(height, math.ceil(top + texture.height * factor - 0.5))
    if x1 <= x0 or y1 <= y0:
        return
    xs = [
        min(texture.width - 1, max(0, math.floor((i + 0.5 - left) / factor))) for i in range(x0, x1)
    ]
    ys = [
        min(texture.height - 1, max(0, math.floor((j + 0.5 - top) / factor))) for j in range(y0, y1)
    ]
    raw = texture.load()
    layer = Image.new("RGBA", (len(xs), len(ys)))
    layer.putdata([raw[m, n] for n in ys for m in xs])
    canvas.alpha_composite(layer, (x0, y0))


def compose(
    textures: dict[str, Image.Image], site: str, size: tuple[int, int] = VITA_CAPTURE_SIZE
) -> Image.Image:
    if site not in ("a", "b") or size not in (NATIVE_SIZE, VITA_CAPTURE_SIZE):
        raise ValueError("invalid site or non-4:3 resolution")
    canvas = Image.new("RGBA", size, (255,) * 4)
    disc = "Disc_1" if site == "a" else "Disc_2"
    for name, x, y, scale in (
        *BASE_LAYERS,
        *LINE_LAYERS,
        (disc, 0.25, -0.24, 4.5),
        ("Disc", -0.05, -0.24, 4.5),
    ):
        draw(canvas, textures[name], x, y, scale)
    return canvas.convert("RGB")


def write_capture(output: Path, picture: Image.Image) -> None:
    if picture.size != VITA_CAPTURE_SIZE:
        raise ValueError("LVC2 requires the 320x240 Vita frame")
    # The actual source scene is static for 3.5 s. Two identical frames/s
    # retain the entire hold without filling a memory card with duplicates.
    hdr = struct.pack("<4sHHIII", b"LVC2", *picture.size, 2, 1, 7)
    frame = picture.tobytes()
    with output.open("xb") as f:
        f.write(hdr)
        for _ in range(7):
            f.write(frame)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    sources = parser.add_mutually_exclusive_group(required=True)
    sources.add_argument("--atlas", type=Path, help="local generated src/static/sprites/game.png")
    sources.add_argument(
        "--sheet", type=Path, help="local authorized bin_24_p0.png (already extracted)"
    )
    parser.add_argument("--rects", type=Path)
    parser.add_argument("--textures", type=Path)
    parser.add_argument("--site", choices=("a", "b", "both"), required=True)
    parser.add_argument(
        "--out-dir", type=Path, required=True, help="private runtime special directory"
    )
    parser.add_argument(
        "--reference-png", action="store_true", help="also output private 800x600 PNG(s)"
    )
    args = parser.parse_args()
    if bool(args.atlas) != bool(args.rects and args.textures) or (
        args.sheet and (args.rects or args.textures)
    ):
        parser.error("--atlas requires both --rects and --textures")
    try:
        images = (
            from_atlas(args.atlas, args.rects, args.textures)
            if args.atlas
            else from_sheet(args.sheet)
        )
        sites = ("a", "b") if args.site == "both" else (args.site,)
        args.out_dir.mkdir(parents=True, exist_ok=True)
        for site in sites:
            capture = args.out_dir / f"change-{site}.lvc"
            preview = args.out_dir / f"change-{site}.png"
            if capture.exists() or (args.reference_png and preview.exists()):
                raise ValueError(f"refusing to replace existing media for Site {site.upper()}")
        for site in sites:
            write_capture(args.out_dir / f"change-{site}.lvc", compose(images, site))
            if args.reference_png:
                with (args.out_dir / f"change-{site}.png").open("xb") as f:
                    compose(images, site, NATIVE_SIZE).save(f, "PNG")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
