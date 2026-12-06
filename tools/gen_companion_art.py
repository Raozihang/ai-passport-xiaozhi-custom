#!/usr/bin/env python3
"""Generate the companion home character layers as LVGL A4 masks.

This is deliberately a *placeholder* character: soft anime half-body shapes
drawn with Pillow and stored as 4bpp alpha masks. The UI code only knows the
symbols in ``ui_companion_art.inc``, so the art can be replaced later by
regenerating this file (or swapping the .inc) without touching the layout,
navigation or expression state machine.

Every layer shares one 140x140 design canvas and is trimmed to its visible
bounding box. Layers are tinted at draw time with image_recolor, so a layer
costs only (w*h/2) bytes of Flash. The whole placeholder set stays below 15 KB.
"""
from pathlib import Path
import argparse

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "components/ui/presentation/src/ui_companion_art.inc"
SCALE = 4
CANVAS = 140
DESIGN = 150.0  # original drawing coordinates are authored on a 150 grid
W = CANVAS * SCALE
P = (CANVAS / DESIGN) * SCALE


def canvas():
    return Image.new("L", (W, W), 0)


def down(image):
    return image.resize((CANVAS, CANVAS), Image.LANCZOS)


def ellipse(draw, x0, y0, x1, y1, value=255):
    draw.ellipse([x0 * P, y0 * P, x1 * P, y1 * P], fill=value)


def rrect(draw, x0, y0, x1, y1, r, value=255):
    draw.rounded_rectangle([x0 * P, y0 * P, x1 * P, y1 * P], radius=r * P, fill=value)


def arc(draw, x0, y0, x1, y1, start, end, width):
    draw.arc([x0 * P, y0 * P, x1 * P, y1 * P], start=start, end=end, fill=255,
             width=int(width * P))


def build_layers():
    layers = {}

    # Hair mass: round head silhouette plus long twin side locks and shoulders.
    image = canvas()
    d = ImageDraw.Draw(image)
    ellipse(d, 29, 8, 121, 98)
    rrect(d, 18, 50, 50, 146, 16)
    rrect(d, 100, 50, 132, 146, 16)
    rrect(d, 38, 96, 112, 142, 22)
    layers["body"] = down(image)  # placeholder silhouette tinted as hair

    # Face (skin) over the silhouette.
    image = canvas()
    d = ImageDraw.Draw(image)
    ellipse(d, 44, 20, 106, 96)
    layers["face"] = down(image)

    # Scalloped fringe.
    image = canvas()
    d = ImageDraw.Draw(image)
    ellipse(d, 40, 12, 110, 55)
    for cx in (46, 60, 75, 90, 104):
        ellipse(d, cx - 9, 36, cx + 9, 58)
    layers["bangs"] = down(image)

    # Dress / shoulders.
    image = canvas()
    d = ImageDraw.Draw(image)
    rrect(d, 30, 116, 120, 150, 22)
    layers["dress"] = down(image)

    # Eyes: two wide anime eyes.
    image = canvas()
    d = ImageDraw.Draw(image)
    ellipse(d, 51, 62, 69, 82)
    ellipse(d, 81, 62, 99, 82)
    layers["eyes_open"] = down(image)

    # Listening / happy eyes: two closed upward arcs.
    image = canvas()
    d = ImageDraw.Draw(image)
    for cx in (60, 90):
        arc(d, cx - 10, 62, cx + 10, 80, 200, 340, 4)
    layers["eyes_soft"] = down(image)

    # Small white glints over the open eyes.
    image = canvas()
    d = ImageDraw.Draw(image)
    ellipse(d, 53, 64, 58, 69)
    ellipse(d, 83, 64, 88, 69)
    layers["glint"] = down(image)

    # Mouth: neutral and smiling.
    image = canvas()
    d = ImageDraw.Draw(image)
    ellipse(d, 70, 98, 80, 104)
    layers["mouth"] = down(image)
    image = canvas()
    d = ImageDraw.Draw(image)
    arc(d, 66, 92, 84, 106, 20, 160, 4)
    layers["mouth_smile"] = down(image)

    # Blush.
    image = canvas()
    d = ImageDraw.Draw(image)
    ellipse(d, 44, 86, 62, 96)
    ellipse(d, 88, 86, 106, 96)
    layers["blush"] = down(image)
    return layers


PALETTE = {
    "body": (0xA9785C, "hair / silhouette"),
    "face": (0xFFE3D2, "skin"),
    "bangs": (0xC79C7E, "fringe highlight"),
    "dress": (0xFFFBF5, "dress"),
    "eyes_open": (0x5A4A78, "open eyes"),
    "eyes_soft": (0x5A4A78, "closed eyes"),
    "glint": (0xFFFFFF, "eye glint"),
    "mouth": (0xC05A70, "mouth"),
    "mouth_smile": (0xC05A70, "smile"),
    "blush": (0xF4A9BB, "blush"),
}


def packed(layer):
    bbox = layer.getbbox()
    if not bbox:
        raise SystemExit("empty companion layer")
    x0, y0, x1, y1 = bbox
    crop = layer.crop(bbox)
    width, height = crop.size
    if width % 2:
        padded = Image.new("L", (width + 1, height), 0)
        padded.paste(crop, (0, 0))
        crop, width = padded, width + 1
    values = crop.tobytes()
    data = bytearray()
    for y in range(height):
        row = values[y * width:(y + 1) * width]
        for x in range(0, width, 2):
            high = (row[x] * 15 + 127) // 255
            low = (row[x + 1] * 15 + 127) // 255
            data.append((high << 4) | low)
    return {"x": x0, "y": y0, "w": width, "h": height, "data": bytes(data)}


def c_bytes(data, per_line=40):
    return "\n".join("  " + ",".join(str(v) for v in data[i:i + per_line]) + ","
                     for i in range(0, len(data), per_line))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, default=OUT)
    args = parser.parse_args()
    layers = build_layers()
    parts = [
        "/* Generated by tools/gen_companion_art.py -- placeholder companion art.",
        " *",
        " * One 140x140 design canvas, LVGL A4 masks (high nibble = left pixel),",
        " * tinted at draw time with image_recolor. Replace this file (or rerun the",
        " * generator) to swap the character without touching layout/navigation.",
        " * First version: flat placeholder for the redrawn art in the next pass. */",
        "#pragma once",
        '#include "lvgl.h"',
        "",
        "#define COMPANION_CANVAS 140",
        "",
    ]
    total = 0
    for name, (color, role) in PALETTE.items():
        layer = packed(layers[name])
        total += len(layer["data"])
        parts += [
            f"/* {role}: {layer['w']}x{layer['h']} at ({layer['x']},{layer['y']}) */",
            f"#define COMPANION_{name.upper()}_X {layer['x']}",
            f"#define COMPANION_{name.upper()}_Y {layer['y']}",
            f"#define COMPANION_{name.upper()}_W {layer['w']}",
            f"#define COMPANION_{name.upper()}_H {layer['h']}",
            f"#define COMPANION_{name.upper()}_COLOR 0x{color:06X}",
            f"static const uint8_t companion_{name}_pixels[] = {{",
            c_bytes(layer["data"]),
            "};",
            f"static const lv_image_dsc_t companion_{name} = {{",
            "  .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A4,",
            f"             .w = COMPANION_{name.upper()}_W, .h = COMPANION_{name.upper()}_H,",
            f"             .stride = COMPANION_{name.upper()}_W / 2}},",
            f"  .data_size = sizeof companion_{name}_pixels,",
            f"  .data = companion_{name}_pixels,",
            "};",
            "",
        ]
    parts += [f"#define COMPANION_FLASH_BYTES {total}", ""]
    args.output.write_text("\n".join(parts))
    sizes = {name: len(packed(layers[name])["data"]) for name in PALETTE}
    print(f"companion art: {total} bytes total -> {args.output}")
    for name, size in sizes.items():
        print(f"  {name:12s} {size:5d} B")
    if total > 15 * 1024:
        raise SystemExit("companion placeholder art exceeds the 15 KB budget")


if __name__ == "__main__":
    main()
