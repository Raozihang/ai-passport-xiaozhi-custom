#!/usr/bin/env python3
"""Generate the LVGL bitmap assets for the XiaoZhi "name card" page.

Source art (supplied by the product owner):
  assets/card/avatar.jpg      512x512 cat avatar
  assets/card/wechat-qr.png   502x503 personal WeChat add-friend QR (QR version 5,
                              37 modules, rounded module style, WeChat logo)
Output:
  components/ui/presentation/src/ui_card_assets.inc

The generated C arrays stay in Flash (.rodata) and are referenced by
components/ui/presentation/src/ui_card.c:

  avatar  72x72  LV_COLOR_FORMAT_RGB565A8  (RGB565 plane, then circular A8 mask)
          = 72*72*2 + 72*72 = 15,552 bytes
  qr     129x129 LV_COLOR_FORMAT_RGB565    (little-endian RGB565, white/black)
          = 129*129*2 = 33,282 bytes

Both arrays are plain Flash constants; the LVGL decoder uses them in place, so
drawing the page allocates no image RAM. The QR is stored as RGB565 (rather than
a smaller indexed format) because the C3 has no PSRAM: indexed variable images
are decoded through a temporary ARGB8888 draw buffer at render time.

The QR is sampled on the source module grid (37x37) and redrawn as crisp 3x3
pixel modules with a 3-module white quiet zone, so a phone camera sees clean
black/white squares instead of the source's blurred rounded modules. The white
QR tile is inset 9 px inside a translucent rounded card on the page.

Usage:
  python tools/gen_card_assets.py            # regenerate the .inc
  python tools/gen_card_assets.py --check    # verify the tracked .inc is current
  python tools/gen_card_assets.py --preview-dir DIR   # also write PNG previews
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
SOURCE_AVATAR = ROOT / "assets/card/avatar.jpg"
SOURCE_QR = ROOT / "assets/card/wechat-qr.png"
OUT = ROOT / "components/ui/presentation/src/ui_card_assets.inc"

AVATAR_SIZE = 72
AVATAR_SUPERSAMPLE = 4
AVATAR_RGB_BYTES = AVATAR_SIZE * AVATAR_SIZE * 2

# QR version 5 has 37 modules; the source art is a 37x37 WeChat QR.
QR_MODULES = 37
QR_QUIET_MODULES = 3
QR_SCALE = 3
QR_SIZE = (QR_MODULES + 2 * QR_QUIET_MODULES) * QR_SCALE  # 129
QR_STRIDE = QR_SIZE * 2

# Little-endian RGB565 black/white, the same native layout LVGL expects for
# LV_COLOR_FORMAT_RGB565 on this display (swap_bytes is handled by the port).
QR_WHITE = 0xFFFF
QR_BLACK = 0x0000


def emit_array(ctype: str, name: str, values: list[int] | bytes, per_line: int = 16,
               suffix: str = "") -> str:
    data = bytes(values)
    rows = [", ".join(f"0x{n:02x}" for n in data[i:i + per_line])
            for i in range(0, len(data), per_line)]
    return (f"static const {ctype} {name}[]{suffix} = {{\n"
            + ",\n".join("    " + row for row in rows) + "\n};\n")


def avatar_asset() -> tuple[str, bytes, bytes]:
    """Return (comment, rgb565_le, alpha) for a circular 72x72 avatar."""
    src = Image.open(SOURCE_AVATAR).convert("RGB")
    side = min(src.size)
    left = (src.width - side) // 2
    top = (src.height - side) // 2
    art = src.crop((left, top, left + side, top + side)).resize(
        (AVATAR_SIZE, AVATAR_SIZE), Image.Resampling.LANCZOS)

    # Anti-aliased circle: draw a 4x mask, then box-filter it down.
    big = AVATAR_SIZE * AVATAR_SUPERSAMPLE
    mask = Image.new("L", (big, big), 0)
    ImageDraw.Draw(mask).ellipse((0, 0, big - 1, big - 1), fill=255)
    alpha = np.asarray(mask.resize((AVATAR_SIZE, AVATAR_SIZE), Image.Resampling.BOX),
                       dtype=np.uint8)

    rgb = np.asarray(art, dtype=np.uint16)
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    packed = (((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)).astype("<u2")
    comment = (f"/* {SOURCE_AVATAR.name}: {AVATAR_SIZE}x{AVATAR_SIZE} "
               f"RGB565 + circular A8 mask. */\n")
    return comment, packed.tobytes(), alpha.tobytes()


def qr_pixel_matrix() -> tuple[np.ndarray, str]:
    """Sample the source QR on its module grid; return (dark[37,37], detail)."""
    gray = np.asarray(Image.open(SOURCE_QR).convert("L"), dtype=np.float32)
    binary = gray < 128

    ys, xs = np.nonzero(binary)
    x0, x1, y0, y1 = int(xs.min()), int(xs.max()), int(ys.min()), int(ys.max())
    content = x1 - x0 + 1

    # Locate the horizontal centre rows of the top-left finder pattern. Their
    # run pattern is dark(1 module) white(1) dark(3) white(1) dark(1) = 7
    # modules. Rows through the rounded finder corners are noisier, so use the
    # median of every matching row instead of the first one.
    candidates: list[float] = []
    for y in range(y0, min(y0 + 200, binary.shape[0])):
        row = binary[y, x0:x1 + 1]
        runs: list[tuple[bool, int]] = []
        value, start = bool(row[0]), 0
        for i in range(1, row.size):
            if bool(row[i]) != value:
                runs.append((value, i - start))
                value, start = bool(row[i]), i
        runs.append((value, row.size - start))
        # The finder centre row starts with a white margin then five runs.
        first_dark = next((i for i, (value, _) in enumerate(runs) if value), None)
        if first_dark is None or len(runs) < first_dark + 5:
            continue
        widths = [length for _, length in runs[first_dark:first_dark + 5]]
        candidate = sum(widths) / 7.0
        inner = widths[2] / 3.0
        edge = (widths[0] + widths[1] + widths[3] + widths[4]) / 4.0
        if abs(inner - candidate) / candidate < 0.12 and abs(edge - candidate) / candidate < 0.18:
            candidates.append((candidate * 2 + inner) / 3.0)
    if not candidates:
        raise SystemExit("could not detect the source QR module pitch")
    module = float(np.median(candidates))
    modules = round(content / module)
    if modules != QR_MODULES:
        raise SystemExit(f"source QR changed: {modules} modules, expected {QR_MODULES}")

    pitch_x, pitch_y = content / modules, (y1 - y0 + 1) / modules
    window = max(1, int(min(pitch_x, pitch_y) * 0.35))
    dark = np.zeros((modules, modules), dtype=bool)
    for j in range(modules):
        cy = int(round(y0 + (j + 0.5) * pitch_y))
        for i in range(modules):
            cx = int(round(x0 + (i + 0.5) * pitch_x))
            patch = gray[cy - window:cy + window + 1, cx - window:cx + window + 1]
            dark[j, i] = patch.mean() < 128
    # Timing pattern rows/columns must alternate; a misaligned grid fails here.
    if not (np.array_equal(dark[6, 8:modules - 8], ~dark[6, 9:modules - 7]) and
            np.array_equal(dark[8:modules - 8, 6], ~dark[9:modules - 7, 6])):
        raise SystemExit("sampled module grid does not reproduce the QR timing pattern")
    return dark, f"module pitch {module:.2f}px, {modules}x{modules} modules"


def qr_asset(dark: np.ndarray) -> tuple[str, bytes]:
    """Return (comment, little-endian RGB565 white/black QR bitmap)."""
    side = (QR_MODULES + 2 * QR_QUIET_MODULES) * QR_SCALE
    pixels = np.full((side, side), QR_WHITE, dtype="<u2")
    for y in range(side):
        row = y // QR_SCALE - QR_QUIET_MODULES
        if row < 0 or row >= QR_MODULES:
            continue
        for x in range(side):
            column = x // QR_SCALE - QR_QUIET_MODULES
            if 0 <= column < QR_MODULES and dark[row, column]:
                pixels[y, x] = QR_BLACK

    comment = (f"/* {SOURCE_QR.name}: QR version 5 sampled at module centres, "
               f"redrawn {QR_MODULES}x{QR_MODULES} modules at {QR_SCALE}px "
               f"with a {QR_QUIET_MODULES}-module quiet zone -> {side}x{side}. */\n")
    return comment, pixels.tobytes()


def render() -> tuple[str, dict[str, bytes]]:
    avatar_comment, avatar_rgb, avatar_alpha = avatar_asset()
    dark, detail = qr_pixel_matrix()
    qr_comment, qr_data = qr_asset(dark)
    avatar = avatar_rgb + avatar_alpha
    source = (f"/* Generated by tools/gen_card_assets.py. Do not edit.\n"
              f" * avatar: {SOURCE_AVATAR.relative_to(ROOT).as_posix()} "
              f"({hashlib.sha256(SOURCE_AVATAR.read_bytes()).hexdigest()[:16]})\n"
              f" * qr:     {SOURCE_QR.relative_to(ROOT).as_posix()} "
              f"({hashlib.sha256(SOURCE_QR.read_bytes()).hexdigest()[:16]}); {detail}\n"
              f" * Regenerate with: python tools/gen_card_assets.py\n */\n")
    body = (source
            + "\n/* RGB565 pixels are read as 16-bit words; keep the Flash arrays 4-byte\n"
              " * aligned (LV_ATTRIBUTE_MEM_ALIGN is empty in this Kconfig). */\n"
              "#if defined(__GNUC__)\n"
              "#define UI_CARD_CONST_ALIGN __attribute__((aligned(4)))\n"
              "#else\n"
              "#define UI_CARD_CONST_ALIGN\n"
              "#endif\n"
            + f"\n#define UI_CARD_AVATAR_SIZE {AVATAR_SIZE}\n"
            + f"#define UI_CARD_QR_SIZE {QR_SIZE}\n"
            + f"\n{avatar_comment}"
            + emit_array("uint8_t", "ui_card_avatar", avatar, suffix=" UI_CARD_CONST_ALIGN")
            + f"\n#define UI_CARD_AVATAR_RGB565_BYTES {len(avatar_rgb)}\n"
            + f"\n{qr_comment}"
            + emit_array("uint8_t", "ui_card_qr", qr_data, suffix=" UI_CARD_CONST_ALIGN"))
    return body, {"avatar": avatar, "rgb_bytes": str(len(avatar_rgb)).encode(),
                  "qr": qr_data}


def previews(assets: dict[str, bytes], directory: Path) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    rgb_bytes = int(assets["rgb_bytes"])
    avatar_bytes = assets["avatar"]
    rgb = np.frombuffer(avatar_bytes[:rgb_bytes], dtype="<u2").reshape(AVATAR_SIZE, AVATAR_SIZE)
    r = (((rgb >> 11) & 0x1F).astype(np.uint32) * 255 // 31).astype(np.uint8)
    g = (((rgb >> 5) & 0x3F).astype(np.uint32) * 255 // 63).astype(np.uint8)
    b = ((rgb & 0x1F).astype(np.uint32) * 255 // 31).astype(np.uint8)
    alpha = np.frombuffer(avatar_bytes[rgb_bytes:], dtype=np.uint8).reshape(AVATAR_SIZE, AVATAR_SIZE)
    avatar = Image.fromarray(np.dstack((r, g, b, alpha)), "RGBA")
    avatar.save(directory / "card-avatar.png")

    qr = assets["qr"]
    pixels = np.frombuffer(qr, dtype="<u2").reshape(QR_SIZE, QR_SIZE)
    image = Image.fromarray(np.where(pixels == QR_WHITE, 255, 0).astype(np.uint8), "L")
    image.save(directory / "card-qr.png")
    image.resize((QR_SIZE * 4, QR_SIZE * 4), Image.Resampling.NEAREST).save(
        directory / "card-qr-4x.png")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="fail if the tracked .inc is stale")
    parser.add_argument("--preview-dir", type=Path, help="write PNG previews for review")
    args = parser.parse_args()

    text, assets = render()
    if args.check:
        if not OUT.is_file() or OUT.read_text(encoding="utf-8") != text:
            raise SystemExit(f"{OUT.relative_to(ROOT)} is stale; run tools/gen_card_assets.py")
        print(f"{OUT.relative_to(ROOT)} is current "
              f"({len(assets['avatar']) + len(assets['qr'])} data bytes)")
    else:
        OUT.write_text(text, encoding="utf-8")
        print(f"wrote {OUT.relative_to(ROOT)}: avatar {len(assets['avatar'])} bytes, "
              f"qr {len(assets['qr'])} bytes")
    if args.preview_dir:
        previews(assets, args.preview_dir)
        print(f"previews in {args.preview_dir}")


if __name__ == "__main__":
    main()
