#!/usr/bin/env python3
"""Generate the companion home character as LVGL A4 alpha masks.

The character is **Wikipe-tan** (ウィキペたん), the Wikipedia mascot, drawn by
Kasuga~commonswiki and released under CC BY-SA 3.0.  See
``assets/licenses/LICENSE-WIKIPE-TAN.md`` for author, source URL, licence and
the full list of modifications.  The generated
``components/ui/presentation/src/ui_companion_art.inc`` is a derivative work of
that illustration and is distributed under the same CC BY-SA 3.0 licence.

How the art is produced (fully reproducible from the checked-in source):

1. crop the original head-to-waist portrait and downscale it with Lanczos,
2. classify every opaque source pixel into the flat colour families of the
   original artwork (hair, skin, navy dress, warm-white cloth, grey puzzle
   ornaments, eye white / iris, outline),
3. fold anti-aliased outline pixels into the surrounding colour so the flat
   layers tile the silhouette without seams,
4. emit one tinted A4 mask per colour region plus small drawn patches for
   blinking (eyelid arc), the mouth states and the blush; every mask is
   trimmed to its alpha bounding box and stored with x/y/w/h so the UI can
   place the layers on one canvas,
5. recolouring happens at draw time (``image_recolor``), so Flash only stores
   one 4-bit alpha plane per layer -- the whole character stays below 30 KB.

Run ``python tools/gen_companion_art.py`` to rewrite the .inc, add
``--check`` to verify the checked-in file is up to date, or ``--preview DIR``
to composite idle/blink/talk PNG previews (used by the host render tests).

Requires Pillow and numpy (same as the other tools/ asset generators).
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "assets/source/companion/wikipe-tan.png"
OUT = ROOT / "components/ui/presentation/src/ui_companion_art.inc"
LICENSE = "assets/licenses/LICENSE-WIKIPE-TAN.md"

# --------------------------------------------------------------------------
# Source framing: the full illustration is 1110x2100.  The home shows a
# head-to-waist portrait, so only this window of the original is used.
CROP = (9, 23, 1091, 1060)
# Output canvas width in pixels; height follows the crop aspect ratio.
CANVAS_W = 150
# Derived-work bookkeeping: every colour is picked from the original artwork
# (slightly lifted for the soft home skin), never invented.
COLORS = {
    "dress": (0x39406B, "maid dress / navy"),
    "hair": (0x9CC4D8, "blue hair"),
    "skin": (0xFADBBA, "face, neck and hands"),
    "apron": (0xF6F0E6, "warm-white apron and ruffles"),
    "puzzle_l": (0xD5D2C9, "puzzle ornament (left)"),
    "puzzle_r": (0xD5D2C9, "puzzle ornament (right)"),
    "puzzle_c": (0xD5D2C9, "puzzle ornament (chest)"),
    "eyes_white": (0xFFFFFF, "eye sclera / glints"),
    "eyes_open": (0x2E3352, "iris, pupil and lashes"),
    "eyes_closed": (0x2E3352, "drawn blink arc"),
    "mouth": (0xB85A6E, "neutral mouth"),
    "mouth_smile": (0xC05A70, "smiling mouth"),
    "mouth_talk": (0x8F4A5E, "talking mouth"),
    "blush": (0xF3A7AE, "cheek blush"),
}
# Rendering order (back to front).  Expression patches are toggled by the UI.
LAYER_ORDER = [
    "dress", "hair", "skin", "apron", "puzzle_l", "puzzle_r", "puzzle_c",
    "eyes_white", "eyes_open", "eyes_closed", "mouth", "mouth_smile",
    "mouth_talk", "blush",
]
FLASH_BUDGET = 30 * 1024

# Flat colour families of the original PNG (RGB prototypes, anti-aliasing is
# folded away by nearest-colour classification + outline pixel reassignment).
FAMILIES = {
    "skin": [(250, 230, 190), (230, 175, 120), (245, 210, 165)],
    "hair": [(145, 180, 195), (95, 130, 145), (207, 218, 222), (222, 233, 237)],
    "navy": [(35, 45, 75), (25, 30, 55)],
    "cloth": [(240, 235, 225), (200, 195, 185)],
    "puzzle": [(179, 179, 179), (154, 151, 146), (126, 121, 111),
               (146, 141, 131), (115, 113, 108), (180, 180, 180),
               (230, 230, 230)],
    "line": [(51, 46, 36), (50, 45, 35), (25, 30, 35), (35, 45, 35)],
    "white_eye": [(255, 255, 255)],
    "blush": [(220, 150, 125), (190, 110, 90)],
    "teal": [(73, 88, 91), (98, 113, 116)],
}

# Source-space boxes.  Eyes/mouth are redrawn patches; the puzzle ornaments are
# recoloured from their own regions so stray grey pixels elsewhere (anti-
# aliased blends) can never leak into the character.
EYE_BOXES = [(316, 312, 430, 500), (464, 330, 610, 486)]
MOUTH_BOX = (410, 488, 514, 598)
PUZZLE_BOXES = {
    "puzzle_l": (125, 55, 335, 335),
    "puzzle_r": (735, 15, 1015, 370),
    "puzzle_c": (350, 655, 600, 855),
}
SKIN_TOP = 190          # source y of the topmost visible skin (forehead)
EYE_WHITE_CODES = ("white_eye", "cloth")


def _classify(rgb: np.ndarray):
    """Nearest flat-colour family for every pixel of the source crop."""
    names = list(FAMILIES)
    protos, owner = [], []
    for group, colours in FAMILIES.items():
        for colour in colours:
            protos.append(colour)
            owner.append(names.index(group))
    protos = np.asarray(protos, np.int32)
    owner = np.asarray(owner)
    distance = ((rgb[:, :, None, :].astype(np.int32) - protos[None, None, :, :]) ** 2).sum(-1)
    return owner[distance.argmin(-1)], names


def _box_mask(shape, box):
    x0, y0, x1, y1 = box
    mask = np.zeros(shape, bool)
    mask[max(y0 - CROP[1], 0):y1 - CROP[1], max(x0 - CROP[0], 0):x1 - CROP[0]] = True
    return mask


def _open(mask: np.ndarray, radius: int = 3) -> np.ndarray:
    """Morphological opening: drop isolated anti-aliasing specks."""
    size = radius * 2 + 1
    image = Image.fromarray((mask * 255).astype(np.uint8))
    image = image.filter(ImageFilter.MinFilter(size)).filter(ImageFilter.MaxFilter(size))
    return np.asarray(image) > 127


def _shift(mask: np.ndarray, dy: int, dx: int) -> np.ndarray:
    """Shift an array by (dy, dx) without wrapping around at the borders."""
    padded = np.pad(mask, 1)
    height, width = mask.shape
    return padded[1 + dy:1 + dy + height, 1 + dx:1 + dx + width]


def _fill_holes(mask: np.ndarray, region: np.ndarray, passes: int = 400) -> np.ndarray:
    """Fill enclosed holes of ``mask`` inside ``region`` (not the outside)."""
    outside = region & ~mask
    for _ in range(passes):
        grown = outside.copy()
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            grown |= _shift(outside, dy, dx) & ~mask
        grown &= region
        if np.array_equal(grown, outside):
            break
        outside = grown
    return mask | (region & ~mask & ~outside)


def _grow_labels(codes: np.ndarray, unknown: np.ndarray, passes: int = 24) -> np.ndarray:
    """Assign each unknown pixel the label of a nearby known pixel.

    Labels are only ever taken from the original region pixels (never from
    pixels filled in an earlier pass), so a colour can never creep along the
    connected anti-aliased outline and inflate its bounding box.
    """
    filled = codes.copy()
    pending = unknown.copy()
    for _ in range(passes):
        if not pending.any():
            break
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1),
                       (1, 1), (-1, -1), (1, -1), (-1, 1)):
            source = _shift(codes, dy, dx)
            take = pending & (source > 0)
            if take.any():
                filled[take] = source[take]
                pending &= ~take
    return filled, pending


def build_layers(width: int = CANVAS_W):
    """Return ({layer: alpha array}, (width, height)) for the home character."""
    source = Image.open(SOURCE).convert("RGBA").crop(CROP)
    size = (width, max(1, round(width * source.height / source.width)))
    pixels = np.asarray(source)
    rgb = pixels[..., :3]
    alpha = pixels[..., 3].astype(np.float32) / 255.0
    opaque = pixels[..., 3] > 32
    labels, names = _classify(rgb)
    code = {name: i + 1 for i, name in enumerate(names)}

    eye_boxes = np.zeros(opaque.shape, bool)
    for box in EYE_BOXES:
        eye_boxes |= _box_mask(opaque.shape, box)
    puzzle_boxes = np.zeros(opaque.shape, bool)
    for box in PUZZLE_BOXES.values():
        puzzle_boxes |= _box_mask(opaque.shape, box)

    # Eye sclera: near-white pixels inside the two eye frames.
    eye_white = eye_boxes & opaque & np.isin(
        labels, [code[name] - 1 for name in EYE_WHITE_CODES])
    # Puzzle ornaments: grey fills inside their boxes, holes (outline, "祖")
    # filled so each ornament is one solid shape.
    puzzle = {}
    for name, box in PUZZLE_BOXES.items():
        region = _box_mask(opaque.shape, box) & opaque
        piece = region & np.isin(labels, [code["puzzle"] - 1,
                                           code["white_eye"] - 1])
        puzzle[name] = _fill_holes(_open(piece, 2), region)
    puzzle_all = np.zeros(opaque.shape, bool)
    for mask in puzzle.values():
        puzzle_all |= mask

    # Colour regions; outline pixels and colour blends are filled in later.
    def region_of(*groups):
        mask = np.isin(labels, [code[g] - 1 for g in groups]) & opaque
        return _open(mask & ~eye_white & ~puzzle_boxes & ~puzzle_all)

    hair = region_of("hair", "teal")
    skin = region_of("skin")
    dress = region_of("navy")
    cloth = region_of("cloth") & ~puzzle_boxes
    skin[:max(0, SKIN_TOP - CROP[1]), :] = False

    # Eyes: the sclera grown into a socket; the socket rim is the eyelid.
    socket = np.asarray(Image.fromarray((eye_white * 255).astype(np.uint8))
                        .filter(ImageFilter.MaxFilter(37))) > 60
    socket &= eye_boxes & opaque
    eyes_open = socket & ~eye_white & ~skin
    tongue = _box_mask(opaque.shape, MOUTH_BOX) & opaque & \
        np.isin(labels, [code["blush"] - 1])
    mouth_fill = np.asarray(Image.fromarray((tongue * 255).astype(np.uint8))
                            .filter(ImageFilter.MaxFilter(25))) > 60
    mouth_fill &= opaque
    skin = skin | socket | mouth_fill

    # Tile the silhouette: every opaque pixel gets exactly one colour class.
    ink_code = len(names) + 1
    codes = np.zeros(opaque.shape, np.uint8)
    codes[hair] = code["hair"]
    codes[skin] = code["skin"]
    codes[dress] = code["navy"]
    codes[cloth] = code["cloth"]
    codes[puzzle_all] = code["puzzle"]
    codes[eye_white] = code["white_eye"]
    codes[eyes_open] = ink_code
    unknown = opaque & (codes == 0)
    codes, pending = _grow_labels(codes, unknown)
    # Anti-aliasing specks not near any region are dropped instead of guessed.
    opaque &= codes > 0
    codes[~opaque] = 0
    if pending[opaque].any():
        raise SystemExit("companion art: unassigned opaque pixels")

    hair = codes == code["hair"]
    skin = codes == code["skin"]
    dress = codes == code["navy"]
    cloth = codes == code["cloth"]
    eyes_open = codes == ink_code
    puzzle_masks = {name: (codes == code["puzzle"]) &
                    _box_mask(opaque.shape, box)
                    for name, box in PUZZLE_BOXES.items()}

    def downscale(mask):
        data = (mask.astype(np.float32) * alpha * 255.0).clip(0, 255).astype(np.uint8)
        return np.asarray(Image.fromarray(data).resize(size, Image.LANCZOS)).copy()

    layers = {
        "dress": downscale(dress),
        "hair": downscale(hair),
        "skin": downscale(skin),
        "apron": downscale(cloth),
        "puzzle_l": downscale(puzzle_masks["puzzle_l"]),
        "puzzle_r": downscale(puzzle_masks["puzzle_r"]),
        "puzzle_c": downscale(puzzle_masks["puzzle_c"]),
        "eyes_open": downscale(eyes_open),
        "eyes_white": downscale(eye_white),
    }

    scale = width / source.width
    px = lambda x: int(round((x - CROP[0]) * scale))
    py = lambda y: int(round((y - CROP[1]) * scale))

    def drawn(draw):
        image = Image.new("L", size, 0)
        draw(ImageDraw.Draw(image))
        return np.asarray(image).copy()

    def closed_eyes(draw):
        for x0, y0, x1, y1 in EYE_BOXES:
            cx = (px(x0) + px(x1)) // 2
            cy = (py(y0) + py(y1)) // 2 + 1
            rw = max(5, (px(x1) - px(x0)) // 2 - 2)
            rh = max(2, (py(y1) - py(y0)) // 14)
            draw.arc([cx - rw, cy - rh, cx + rw, cy + rh], 200, 340,
                     fill=255, width=2)
    layers["eyes_closed"] = drawn(closed_eyes)

    mouth_cx = px((MOUTH_BOX[0] + MOUTH_BOX[2]) / 2)
    mouth_cy = py(MOUTH_BOX[1] + 33)

    def mouth_neutral(draw):
        draw.arc([mouth_cx - 5, mouth_cy - 3, mouth_cx + 5, mouth_cy + 2],
                 25, 155, fill=255, width=2)
    layers["mouth"] = drawn(mouth_neutral)

    def mouth_smile(draw):
        draw.ellipse([mouth_cx - 6, mouth_cy - 5, mouth_cx + 6, mouth_cy + 5],
                     fill=255)
        draw.rectangle([mouth_cx - 6, mouth_cy - 5, mouth_cx + 6, mouth_cy - 2],
                       fill=0)
    layers["mouth_smile"] = drawn(mouth_smile)

    def mouth_talk(draw):
        draw.ellipse([mouth_cx - 4, mouth_cy - 3, mouth_cx + 4, mouth_cy + 5],
                     fill=255)
        draw.rectangle([mouth_cx - 4, mouth_cy - 3, mouth_cx + 4, mouth_cy - 1],
                       fill=0)
    layers["mouth_talk"] = drawn(mouth_talk)

    def blush(draw):
        for sx, sy in ((356, 480), (556, 462)):
            draw.ellipse([px(sx) - 7, py(sy) - 3, px(sx) + 7, py(sy) + 3],
                         fill=200)
    layers["blush"] = drawn(blush)
    return layers, size


def pack(layer: np.ndarray):
    """Trim a layer to its alpha bbox and pack it as LVGL A4 (high nibble left)."""
    mask = layer.copy()
    mask[mask <= 8] = 0
    bbox = Image.fromarray(mask).getbbox()
    if not bbox:
        raise SystemExit("companion art: empty layer")
    x0, y0, x1, y1 = bbox
    crop = mask[y0:y1, x0:x1]
    height, width = crop.shape
    if width % 2:
        crop = np.pad(crop, ((0, 0), (0, 1)))
        width += 1
    nibbles = (crop.astype(np.uint16) * 15 + 127) // 255
    high = nibbles[:, 0::2].astype(np.uint8)
    low = nibbles[:, 1::2].astype(np.uint8)
    data = ((high << 4) | low).tobytes()
    return {"x": x0, "y": y0, "w": width, "h": height, "data": data}


def c_bytes(data: bytes, per_line: int = 40) -> str:
    return "\n".join("  " + ",".join(str(v) for v in data[i:i + per_line]) + ","
                     for i in range(0, len(data), per_line))


def generate_text(width: int = CANVAS_W) -> str:
    layers, (canvas_w, canvas_h) = build_layers(width)
    parts = [
        "/* Generated by tools/gen_companion_art.py -- companion character art.",
        " *",
        " * Character: Wikipe-tan by Kasuga~commonswiki, CC BY-SA 3.0,",
        " * source https://commons.wikimedia.org/wiki/File:Wikipe-tan_full_length.png",
        " * This file is a derivative work (crop, downscale, flat-colour",
        f" * segmentation) and is distributed under CC BY-SA 3.0 -- see",
        f" * {LICENSE} for author, source, licence text and modifications.",
        " *",
        f" * One {canvas_w}x{canvas_h} design canvas. Every layer is an LVGL A4 alpha",
        " * mask (high nibble = left pixel) trimmed to its alpha bbox and tinted at",
        " * draw time with image_recolor, so Flash stores only one 4-bit alpha",
        " * plane per colour. Positions are the trimmed top-left inside the canvas.",
        " */",
        "#pragma once",
        '#include "lvgl.h"',
        "",
        f"#define COMPANION_CANVAS_W {canvas_w}",
        f"#define COMPANION_CANVAS_H {canvas_h}",
        "",
    ]
    total = 0
    sizes = {}
    for name in LAYER_ORDER:
        color, role = COLORS[name]
        layer = pack(layers[name])
        sizes[name] = layer
        total += len(layer["data"])
        macro = name.upper()
        parts += [
            f"/* {role}: {layer['w']}x{layer['h']} at ({layer['x']},{layer['y']}) */",
            f"#define COMPANION_{macro}_X {layer['x']}",
            f"#define COMPANION_{macro}_Y {layer['y']}",
            f"#define COMPANION_{macro}_W {layer['w']}",
            f"#define COMPANION_{macro}_H {layer['h']}",
            f"#define COMPANION_{macro}_COLOR 0x{color:06X}",
            f"static const uint8_t companion_{name}_pixels[] = {{",
            c_bytes(layer["data"]),
            "};",
            f"static const lv_image_dsc_t companion_{name} = {{",
            "  .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A4,",
            f"             .w = COMPANION_{macro}_W, .h = COMPANION_{macro}_H,",
            f"             .stride = COMPANION_{macro}_W / 2}},",
            f"  .data_size = sizeof companion_{name}_pixels,",
            f"  .data = companion_{name}_pixels,",
            "};",
            "",
        ]
    parts += [f"#define COMPANION_FLASH_BYTES {total}", ""]
    if total > FLASH_BUDGET:
        raise SystemExit(f"companion art exceeds the {FLASH_BUDGET // 1024} KB "
                         f"flash budget ({total} bytes)")
    return "\n".join(parts), sizes, total, (canvas_w, canvas_h)


def write_previews(width: int = CANVAS_W, directory: Path | None = None):
    layers, size = build_layers(width)
    directory = directory or Path(".")
    directory.mkdir(parents=True, exist_ok=True)
    variants = {
        "idle": LAYER_ORDER[:7] + ["eyes_white", "eyes_open", "mouth", "blush"],
        "blink": LAYER_ORDER[:7] + ["eyes_closed", "mouth_smile", "blush"],
        "talk": LAYER_ORDER[:7] + ["eyes_white", "eyes_open", "mouth_talk", "blush"],
    }
    for variant, order in variants.items():
        image = Image.new("RGBA", size, (0, 0, 0, 0))
        for name in order:
            colour = COLORS[name][0]
            tint = Image.new("RGBA", size, ((colour >> 16) & 0xFF,
                                            (colour >> 8) & 0xFF,
                                            colour & 0xFF, 255))
            alpha = Image.fromarray(layers[name])
            image = Image.alpha_composite(
                image, Image.composite(tint, Image.new("RGBA", size, (0, 0, 0, 0)), alpha))
        background = Image.new("RGBA", size, (253, 240, 243, 255))
        background.alpha_composite(image)
        background.save(directory / f"companion-{variant}.png")
    print(f"companion previews written to {directory}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--output", type=Path, default=OUT,
                        help="path of the generated .inc file")
    parser.add_argument("--width", type=int, default=CANVAS_W,
                        help="canvas width in pixels (default %(default)s)")
    parser.add_argument("--check", action="store_true",
                        help="only verify that the checked-in .inc is current")
    parser.add_argument("--preview", type=Path, default=None,
                        help="write idle/blink/talk PNG previews to this directory")
    args = parser.parse_args(argv)

    if args.preview:
        write_previews(args.width, args.preview)
        return 0
    text, sizes, total, canvas = generate_text(args.width)
    if args.check:
        if not args.output.exists():
            raise SystemExit(f"companion art: {args.output} is missing")
        if args.output.read_text() != text:
            raise SystemExit(f"companion art: {args.output} is out of date; "
                             "run tools/gen_companion_art.py")
        print(f"companion art: {args.output} is up to date "
              f"({total} bytes, {len(sizes)} layers, {canvas[0]}x{canvas[1]})")
        return 0
    args.output.write_text(text)
    print(f"companion art: {total} bytes total -> {args.output}")
    for name in LAYER_ORDER:
        layer = sizes[name]
        print(f"  {name:12s} {layer['w']:3d}x{layer['h']:<3d} at "
              f"({layer['x']:3d},{layer['y']:3d}) {len(layer['data']):6d} B")
    print(f"  canvas {canvas[0]}x{canvas[1]}, budget {FLASH_BUDGET} B")
    return 0


if __name__ == "__main__":
    sys.exit(main())
