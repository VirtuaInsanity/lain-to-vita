#!/usr/bin/env python3
"""Build private LVT1 Boot sprites from local lainTSX atlas + metadata.

No originals are embedded in this source and no networking is performed.
"""

from __future__ import annotations
import argparse
import json
from pathlib import Path
import re
import struct

from PIL import Image
from compose_change import ATLAS_SIZE, NATIVE_SIZE, REVISION, VERTICAL_FOV, read_png

# Stable IDs by runtime contract. All records are mandatory.
STATIC = {
    9: ("Boot_Arrows", 10, 5),
    10: ("Boot_Lof", 95, 29),
    11: ("Boot_Gray_Square", 16, 16),
    12: ("Boot_Purple_Square", 16, 16),
    13: ("Boot_Thing", 320, 45),
    14: ("Dango_Text", 107, 32),
    15: ("Miso_Shio", 44, 13),
    16: ("Authorize_User_Active", 160, 25),
    17: ("Authorize_User_Inactive", 160, 25),
    18: ("Load_Data_Active", 109, 24),
    19: ("Load_Data_Inactive", 109, 24),
    20: ("Boot_Bg_Text", 128, 276),
    21: ("Make_Me_Sad", 32, 40),
    70: ("Authorize_Header", 160, 14),
    71: ("Authorize_Header_Underline", 256, 1),
    72: ("Load_Data_Header", 109, 14),
    73: ("Load_Data_Header_Underline", 256, 1),
    74: ("Prompt_Question_Container", 320, 24),
    75: ("Prompt_Answer_Container", 50, 24),
    76: ("Load_Success", 117, 8),
    77: ("Load_Fail", 103, 8),
    78: ("Authorize_Orange_Square", 16, 16),
    79: ("Authorize_Start_To_Finish", 167, 9),
    80: ("Authorize_Glass", 70, 51),
    81: ("Authorize_Glass_Underline", 152, 1),
    82: ("Authorize_Letters_Inactive", 624, 160),
    83: ("Authorize_Letters_Active", 624, 160),
    84: ("Jp_Font", 240, 96),
    85: ("Status_Container", 288, 15),
    86: ("Font_2", 256, 136),
    91: ("Loading_Accela", 240, 120),
    92: ("Life_Instinct_Function_Os", 32, 40),
}
SHEETS = (
    ("Boot_Status_Texts", 256, 64, 2, 4, 8, 1),
    ("Login_Intro_Accela_Animation", 240, 120, 10, 3, 29, 32),
)
PROMPTS = (
    (88, "Are you sure?", (-0.4, 0.055, -1.0)),
    (89, "Yes", (-0.92, -0.25, -1.0)),
    (90, "No", (0.815, -0.25, -1.0)),
)

# Local transforms, before group rotation/translation. Scales are world per
# source pixel * 1000. Parent and detailed runtime metadata follow below.
LAYERS = {
    "accela": {"id_range": [32, 60], "center": [0, 0.1, 0], "scale": 5},
    "make_me_sad": {"id": 21, "center": [0, -0.1, 0], "scale": 4},
    "gray_square": {
        "id": 11,
        "center": [0, -0.25, 0],
        "target": [0, 0, 0],
        "scale": 5,
        "render_order": 2,
        "rotation_rad_per_s": -5,
        "move_world_per_s": 0.5,
    },
    "lof": {
        "id": 10,
        "center": [0, 0, 0],
        "target": [0.4, 0.4, 0],
        "scale": 4.5,
        "move_world_per_s": 0.8,
    },
    "status": {"id_range": [1, 8], "center": [0.4, -0.4, 0], "scale": 4.35},
    "arrows": {"id": 9, "positions": [[0.16, -0.31, 0], [0.16, -0.34, 0]], "scale": 5},
    "purple_square": {"id": 12, "center": [0, -0.25, 0], "scale": 5},
    "bottom_backplate": {"id": 13, "center": [0, -0.25, 0], "scale": 4.35},
    "dango": {"id": 14, "center": [-0.4, -0.36, 0], "scale": 4.35},
    "miso": {"id": 15, "center": [0.3, -0.32, 0], "scale": 4.35},
    "authorize": {
        "active": 16,
        "inactive": 17,
        "header": 70,
        "center": [0, 0.2, 0],
        "target": [0.315, 0.425, 0],
        "scale": 4.2,
        "render_order": 999,
    },
    "load": {
        "active": 18,
        "inactive": 19,
        "header": 72,
        "center": [0, -0.2, 0],
        "target": [-0.375, -0.35, 0],
        "scale": 4.2,
        "render_order": 999,
    },
}


def sprites_from_atlas(atlas: Path, rects: Path, enum_path: Path) -> dict[str, Image.Image]:
    art = read_png(atlas, ATLAS_SIZE)
    rows = json.loads(rects.read_text(encoding="utf-8"))
    declaration = re.fullmatch(
        r"\s*export\s+enum\s+Texture\s*\{(.*?)\}\s*;?\s*",
        enum_path.read_text(encoding="utf-8"),
        re.S,
    )
    if declaration is None or not isinstance(rows, list):
        raise ValueError("expected generated texture enum and atlas rectangle list")
    names = [n.strip() for n in declaration.group(1).strip().rstrip(",").split(",")]
    if (
        len(rows) != len(names)
        or len(set(names)) != len(names)
        or any(not re.fullmatch(r"[A-Za-z_]\w*", n, re.ASCII) for n in names)
    ):
        raise ValueError("texture enum and atlas row order do not match")
    indices = {name: i for i, name in enumerate(names)}
    wanted = list(STATIC.values()) + [(name, w, h) for name, w, h, *_ in SHEETS]
    out = {}
    for name, width, height in wanted:
        if name not in indices:
            raise ValueError(f"missing title sprite: {name}")
        r = rows[indices[name]]
        if not isinstance(r, dict) or any(type(r.get(k)) is not int for k in ("x", "y", "w", "h")):
            raise ValueError(f"invalid rectangle: {name}")
        x, y, w, h = (r[k] for k in ("x", "y", "w", "h"))
        if (w, h) != (width, height) or x < 0 or y < 0 or x + w > art.width or y + h > art.height:
            raise ValueError(f"rectangle does not match pinned dimensions: {name}")
        # No trimming/rotation/resizing or alpha/color normalization: just RGBA.
        out[name] = art.crop((x, y, x + w, y + h))
    return out


def prompt_strip(
    font: Image.Image, glyphs: dict, text: str
) -> tuple[Image.Image, tuple[float, float]]:
    def dims(ch):
        if ch == " ":
            return None, 0, 8, 8, 4
        v = glyphs.get(ch)
        if not isinstance(v, list) or len(v) != 5 or any(type(x) is not int for x in v):
            raise ValueError(f"invalid big-font metadata for {ch!r}")
        x, y, w, h, b = v
        if (
            min(x, y) < 0
            or min(w, h) < 1
            or x + w > font.width
            or y + h > font.height
            or not 0 <= b <= h
        ):
            raise ValueError(f"glyph outside orange font: {ch!r}")
        return x, y, w, h, b

    pieces = [dims(c) for c in text]
    base = pieces[0][4] - pieces[0][3] / 2
    left = -pieces[0][2] / 2
    # Use untrimmed native glyph cells; colored edges/partially transparent
    # pixels remain intact. Offsets are in exact source-pixel units.
    placements = []
    for x, y, w, h, b in pieces:
        if x is not None:
            top = h - b + base
            placements.append((font.crop((x, y, x + w, y + h)), left, top))
        left += w
    x_min = min(x for _, x, _ in placements)
    x_max = max(x + img.width for img, x, _ in placements)
    y_max = max(y for _, _, y in placements)
    y_min = min(y - img.height for img, _, y in placements)
    img = Image.new("RGBA", (int(x_max - x_min), int(y_max - y_min)))
    for glyph, x, y in placements:
        img.paste(glyph, (int(x - x_min), int(y_max - y)))
    return img, ((x_min + x_max) / 2, (y_min + y_max) / 2)


def pack_assets(
    images: dict[str, Image.Image], fonts: Path
) -> tuple[dict[int, Image.Image], list[dict]]:
    packed = {i: images[name] for i, (name, _, _) in STATIC.items()}
    for name, w, h, cols, rows, count, first in SHEETS:
        fw, fh = w // cols, h // rows
        for i in range(count):
            x = i % cols * fw
            y = i // cols * fh
            packed[first + i] = images[name].crop((x, y, x + fw, y + fh))
    meta = json.loads(fonts.read_text(encoding="utf-8"))
    if (
        not isinstance(meta, list)
        or not meta
        or not isinstance(meta[0], dict)
        or not isinstance(meta[0].get("glyphs"), dict)
    ):
        raise ValueError("invalid pinned fonts.json glyph map")
    prompt_info = []
    for i, text, at in PROMPTS:
        packed[i], off = prompt_strip(images["Font_2"], meta[0]["glyphs"], text)
        prompt_info.append(
            {
                "id": i,
                "text": text,
                "first_glyph_center": at,
                "center_delta_source_pixels": off,
                "scale": 7,
            }
        )
    return dict(sorted(packed.items())), prompt_info


def encode(assets: dict[int, Image.Image]) -> bytes:
    items = sorted(assets.items())
    offset = 8 + 12 * len(items)
    records = []
    payload = []
    for i, img in items:
        data = img.tobytes()
        records.append(struct.pack("<HHHHI", i, img.width, img.height, 0, offset))
        payload.append(data)
        offset += len(data)
    return b"".join([struct.pack("<4sHH", b"LVT1", len(items), 0), *records, *payload])


def geometry(assets: dict[int, Image.Image], prompt_info: list[dict]) -> dict:
    return {
        "upstream_revision": REVISION,
        "projection": {
            "viewport": NATIVE_SIZE,
            "vertical_fov_degrees": VERTICAL_FOV,
            "centered_camera_looking_negative_z": True,
        },
        "hierarchy": {
            "accela_group": {
                "position": [0, 0, -1],
                "duration_ms": 1500,
                "children": ["accela", "make_me_sad"],
            },
            "post_accela_group": {
                "position": [0, 0, -1],
                "children": [
                    "distorted_scroll",
                    "regular_scroll",
                    "gray_square",
                    "lof",
                    "bottom_group",
                    "authorize",
                    "load",
                    "prompt",
                    "status_popup",
                    "load_underline",
                ],
            },
            "bottom_group": {
                "children": [
                    "arrows",
                    "status",
                    "purple_square",
                    "bottom_backplate",
                    "dango",
                    "miso",
                ],
                "fade_out_opacity_per_s": 4,
            },
            "regular_scroll": {
                "id": 20,
                "pivot": [-0.2, 0, 0],
                "rotation_z": -0.1,
                "opacity": 0.5,
                "scale": 4,
                "top_initial_y": -1.3,
                "scroll_world_per_s": 0.4,
                "wrap_local_y": 1.2,
            },
            "distorted_scroll": {
                "id": 20,
                "pivot": [-0.2, 0, 0],
                "rotation_z": 0.5,
                "opacity": 0.5,
                "scale": 5,
                "scale_x_divisor": 2.5,
                "top_initial_y": -2.3,
                "scroll_world_per_s": 0.8,
                "wrap_local_y": 1.2,
            },
            "prompt": {
                "position": [0, 0.05, 0],
                "question": {"id": 74, "scale": 4.35, "opacity": 0.5, "center": [0, 0, 0]},
                "answer": {
                    "id": 75,
                    "scale": 4.35,
                    "opacity": 0.5,
                    "yes": [-0.425, -0.15, 0],
                    "no": [0.425, -0.15, 0],
                },
                "glyph_runs": prompt_info,
            },
            "status_popup": {
                "position": [0, -0.25, 0],
                "scale": 4,
                "duration_ms": 1000,
                "background": 85,
                "success": 76,
                "failure": 77,
            },
            "loading": {
                "position": [0, 0, -3],
                "delay_ms_range": [200, 800],
                "background": {"color": [0, 0, 0], "world_size": [20, 20], "render_order": -2},
                "accela": {
                    "id": 91,
                    "center": [0, 0.25, 0],
                    "scale": 15,
                    "render_order": -1,
                    "rows": 3,
                    "columns": 10,
                    "frame_count": 29,
                    "fps": 60,
                },
                "label": {"id": 92, "center": [0, -0.4, 0], "scale": 15},
            },
            "load_underline": {
                "id": 73,
                "center": [-0.11, -0.39, 0],
                "scale": 4.35,
                "render_order": 999,
            },
            "name_selection": {
                "position": [0, 0, -1],
                "grid": {
                    "pivot": [0.1, 0, -0.3],
                    "rotation_xyz": [-0.9, 0, -0.4],
                    "rows": 5,
                    "columns": 13,
                    "initial_row_col": [1, 7],
                    "scale": 4.35,
                    "back": {"id": 82, "opacity": 0.6},
                    "front": {"id": 83, "scale": 8, "offset": [0.02, 0.01, 0.02]},
                },
                "glass": {"id": 80, "center": [0.075, -0.03, 0], "scale": 4.35},
                "glass_underline": {"id": 81, "center": [-0.4, -0.136, 0], "scale": 4.35},
                "orange_square": {"id": 78, "center": [-0.11, -0.09, 0], "scale": 4.35},
                "entered_name": {"id": 84, "starting_center": [-0.185, -0.09, 0], "scale": 4.5},
                "authorize_underline": {"id": 71, "center": [0.11, 0.38, 0], "scale": 4.35},
                "start_to_finish": {"id": 79, "center": [0.28, 0.34, 0], "scale": 4.35},
            },
        },
        "layers": LAYERS,
        "state": {
            "status_frames_since_post_accela_ms": [0, 900, 1200, 1500, 1600, 2100, 2400, 2500],
            "arrow_change_when_time_mod_5_equals_zero_probability": 0.4,
            "intro_fps": 60,
        },
        "sprites": [{"id": i, "width": im.width, "height": im.height} for i, im in assets.items()],
    }


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("atlas", "rects", "textures", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--fonts", type=Path, help="pinned fonts.json; default near atlas rects")
    p.add_argument("--geometry", type=Path, help="optional private transformations JSON")
    a = p.parse_args()
    try:
        images = sprites_from_atlas(a.atlas, a.rects, a.textures)
        assets, info = pack_assets(images, a.fonts or a.rects.with_name("fonts.json"))
        if a.output.exists() or (a.geometry and a.geometry.exists()) or a.output == a.geometry:
            raise ValueError("refusing to overwrite existing output")
        with a.output.open("xb") as f:
            f.write(encode(assets))
        if a.geometry:
            with a.geometry.open("x", encoding="utf-8") as f:
                json.dump(geometry(assets, info), f, ensure_ascii=False, indent=2)
                f.write("\n")
    except (OSError, ValueError) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    main()
