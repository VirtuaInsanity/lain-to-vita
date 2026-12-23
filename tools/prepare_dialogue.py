#!/usr/bin/env python3
"""Import original web-port end scene artwork and the actual player-name voice.
Provide local authorized atlas/LAPK and audio; no networking or bundled assets.
"""

import argparse, hashlib, json, math, re, struct, subprocess, unicodedata, wave
from array import array
from pathlib import Path
from compose_change import read_png, ATLAS_SIZE

MATRIX = (
    "ッャァワラヤマハナタサカア",
    "__ィ_リ_ミヒニチシキイ",
    "゛ュゥ_ルユムフヌツスクウ",
    "゜_ェ_レ_メヘネテセケエ",
    "ーョォンロヨモホノトソコオ",
)
SPRITES = (
    ("End_Cylinder_Blue", 512, 512),
    ("End_Cylinder_2", 256, 128),
    ("End_Middle_Lain", 178, 14),
    ("End_Middle_Spritesheet", 160, 56),
    ("End_Circle_Animation", 62, 30),
    ("End_Continue_Text", 62, 7),
    ("End_End_Text", 44, 14),
)
INTRO = 3100
OUTRO = 3900
SHRINK = 2252


def compile_art(atlas, rects, textures, talk):
    art = read_png(atlas, ATLAS_SIZE)
    names = [
        x.strip()
        for x in textures.read_text(encoding="utf-8")
        .split("{", 1)[1]
        .split("}", 1)[0]
        .rstrip(",")
        .split(",")
    ]
    rows = json.loads(rects.read_text(encoding="utf-8"))
    out = []
    for name, w, h in SPRITES:
        r = rows[names.index(name)]
        x, y, rw, rh = (r[k] for k in ("x", "y", "w", "h"))
        if (w, h) != (rw, rh) or min(x, y) < 0 or x + w > 2048 or y + h > 2048:
            raise ValueError("bad art " + name)
        out.append(art.crop((x, y, x + w, y + h)))
    sheets = [read_png(talk / f"lain_talk_frames_{i}.png", (2048, 2048)) for i in range(3)]
    for i in range(63):
        j = i % 25
        x = j % 5 * 352
        y = j // 5 * 367
        out.append(sheets[i // 25].crop((x, y, x + 352, y + 367)))
    head = bytearray(struct.pack("<4sHH", b"LVD1", 70, 0))
    pix = bytearray()
    for i, img in enumerate(out):
        head.extend(struct.pack("<HHHHI", i, img.width, img.height, 0, 8 + 70 * 12 + len(pix)))
        pix.extend(img.tobytes())
    return bytes(head + pix)


def name_text(cells):
    if not 1 <= len(cells) <= 8:
        raise ValueError("invalid authorize name cells")
    expanded = []
    for c in cells:
        if c >= 128 and c <= 255:
            expanded.extend((c & 63, 39 if c >= 192 else 26))
        else:
            expanded.append(c)
    if any(not 0 <= c < 65 or MATRIX[c // 13][c % 13] == "_" for c in expanded):
        raise ValueError("invalid authorize name cells")
    s = (
        "".join(MATRIX[c // 13][c % 13] for c in expanded)
        .replace("゛", "\u3099")
        .replace("゜", "\u309a")
    )
    return unicodedata.normalize("NFC", s)


def voice_keys(cells, meta):
    name = name_text(cells)
    table = meta["translation_table"]
    keyset = set(meta["voice_file_list"])
    vowels = meta["vowels"]
    for key, text in table.items():
        name = name.replace(text, key)
    if not re.fullmatch("[A-Z#-]+", name):
        raise ValueError("name not supported by original web voice map")
    result = []
    v = ""
    i = 0
    while i < len(name):
        c = name[i]
        if c in vowels:
            if c == "-":
                key = v + "_" + v
            elif v:
                key = v + "_" + c if v + "_" + c in keyset else c
            else:
                key = c
            v = c
            i += 1
        else:
            syllable = (
                name[i : i + 3] if i + 1 < len(name) and name[i + 1] in "YH" else name[i : i + 2]
            )
            i += len(syllable)
            key = v + "_" + syllable if v and v + "_" + syllable in keyset else syllable
            v = syllable[-1]
        if key not in keyset or any(k not in table for k in key.split("_")):
            raise ValueError("voice sample unsupported " + key)
        result.append((key, "_".join(table[k] for k in key.split("_"))))
    return result


def pcm(p):
    if not p.is_file():
        raise ValueError("missing original voice " + p.name)
    b = subprocess.check_output(
        [
            "ffmpeg",
            "-v",
            "error",
            "-xerror",
            "-nostdin",
            "-protocol_whitelist",
            "file,pipe",
            "-i",
            str(p),
            "-map",
            "0:a:0",
            "-vn",
            "-ar",
            "48000",
            "-ac",
            "1",
            "-c:a",
            "pcm_s16le",
            "-f",
            "s16le",
            "-",
        ]
    )
    if not b or len(b) % 2 or len(b) > 48000 * 2 * 30:
        raise ValueError("invalid source voice")
    return b


def make_voice(cells, meta, voice, first, last, output):
    keys = voice_keys(cells, meta)
    parts = [pcm(first)]
    for key, kana in keys:
        path = voice / (kana + ".mp4")
        if not path.is_file():
            path = voice / ("voice-" + key + ".mp4")
        parts.append(pcm(path))
    speaking = b"".join(parts)
    closing = pcm(last)
    if len(closing) > OUTRO * 96:
        raise ValueError("closing clip exceeds original animation")
    while len(speaking) % 96:
        speaking += b"\0\0"
    outro = INTRO + len(speaking) // 96
    ready = outro + OUTRO + SHRINK
    mouth = bytearray()
    for off in range(0, len(speaking), 9600):
        a = array("h")
        a.frombytes(speaking[off : off + 9600])
        r = math.sqrt(sum((128 + v / 256) ** 2 for v in a) / len(a))
        mouth.append(0 if r >= 130 else 33 if r >= 129 else 32 if r > 128 else 31)
    audio = bytes(INTRO * 96) + speaking + closing + bytes((ready - outro) * 96 - len(closing))
    base = output / f"ending-name-{bytes(cells).hex()}"
    with base.with_suffix(".lvn").open("xb") as f:
        f.write(struct.pack("<4sIII", b"LVN2", outro, ready, len(mouth)) + bytes(mouth))
    with base.with_suffix(".wav").open("xb") as f:
        with wave.open(f, "wb") as w:
            w.setparams((1, 2, 48000, 0, "NONE", "not compressed"))
            w.writeframes(audio)
    print(
        name_text(cells),
        keys,
        "outro",
        outro,
        "ready",
        ready,
        "mouth",
        len(mouth),
        hashlib.sha256(audio).hexdigest(),
    )


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--atlas", type=Path, required=True)
    p.add_argument("--rects", type=Path, required=True)
    p.add_argument("--textures", type=Path, required=True)
    p.add_argument("--talk", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--voice-meta", type=Path, required=True)
    p.add_argument("--voice-dir", type=Path, required=True)
    p.add_argument("--first", type=Path, required=True)
    p.add_argument("--last", type=Path, required=True)
    p.add_argument("--name-cells", required=True)
    a = p.parse_args()
    cells = [int(x) for x in a.name_cells.split(",")]
    art = a.output / "ending.lvd"
    if not art.exists():
        b = compile_art(a.atlas, a.rects, a.textures, a.talk)
        with art.open("xb") as f:
            f.write(b)
        print("art", len(b), hashlib.sha256(b).hexdigest())
    make_voice(
        cells,
        json.loads(a.voice_meta.read_text(encoding="utf-8")),
        a.voice_dir,
        a.first,
        a.last,
        a.output,
    )
