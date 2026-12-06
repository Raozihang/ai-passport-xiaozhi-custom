"""Regenerate the self-drawn Nokia-style boot animation and the boot chime.

The animation is a 240x320 pixel-art homage to the classic Nokia power-on
sequence: two forearms reach in from the sides, the hands clasp in the middle,
then the wordmark and tagline fade in. It is drawn from geometric primitives in
this script, so the repository carries no third-party image, font, video or
audio source for the boot screen.

Outputs (all Flash-mapped, no runtime decode buffer):
  components/ui/presentation/src/boot_nokia_art.inc   A4 alpha masks
  components/platform/xiaozhi/startup_chime.adpcm    IMA-ADPCM 16 kHz chime
  assets/source/boot/prepared.json                    sizes and hashes

Requires only the Python standard library; run:
  python tools/prepare_boot_assets.py [--preview DIR]
"""
from pathlib import Path
import hashlib
import json
import math
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import adpcm_codec  # noqa: E402

SOURCE = ROOT / "assets/source/boot"
ART_INC = ROOT / "components/ui/presentation/src/boot_nokia_art.inc"
CHIME_OUT = ROOT / "components/platform/xiaozhi/startup_chime.adpcm"

# Palette (single tint per A4 mask; the alpha channel carries the shape).
ARM_COLOR = 0xD8D3C6      # warm off-white forearms/hands
GRIP_COLOR = 0xE4DFD2     # clasped hands, slightly brighter
LOGO_COLOR = 0x3B72D9     # Nokia blue, lifted for a black LCD background
TAGLINE_COLOR = 0x9AA6B8  # muted steel blue

ARM_W, ARM_H = 96, 34
GRIP_W, GRIP_H = 78, 64
LOGO_BLOCK = 6
LOGO_GAP = 3
TAGLINE_BLOCK = 2
TAGLINE_GAP = 1
TAGLINE = "CONNECTING PEOPLE"


def _clamp(value, low, high):
    return low if value < low else high if value > high else value


class Mask:
    """Single-channel alpha canvas with 1 px analytic anti-aliasing."""

    def __init__(self, width, height):
        self.w, self.h = width, height
        self.a = [0.0] * (width * height)

    def _blend(self, x, y, value):
        if value <= 0.0 or x < 0 or y < 0 or x >= self.w or y >= self.h:
            return
        index = y * self.w + x
        if value > self.a[index]:
            self.a[index] = value

    def disc(self, cx, cy, radius):
        for y in range(max(0, int(cy - radius - 2)), min(self.h, int(cy + radius + 3))):
            dy = y + 0.5 - cy
            for x in range(max(0, int(cx - radius - 2)), min(self.w, int(cx + radius + 3))):
                dx = x + 0.5 - cx
                self._blend(x, y, _clamp(radius - math.hypot(dx, dy) + 0.5, 0.0, 1.0))

    def capsule(self, x0, y0, x1, y1, radius):
        dx, dy = x1 - x0, y1 - y0
        length2 = dx * dx + dy * dy
        top = int(min(y0, y1) - radius - 2)
        bottom = int(max(y0, y1) + radius + 3)
        left = int(min(x0, x1) - radius - 2)
        right = int(max(x0, x1) + radius + 3)
        for y in range(max(0, top), min(self.h, bottom)):
            for x in range(max(0, left), min(self.w, right)):
                px, py = x + 0.5 - x0, y + 0.5 - y0
                if length2:
                    t = _clamp((px * dx + py * dy) / length2, 0.0, 1.0)
                else:
                    t = 0.0
                dist = math.hypot(px - dx * t, py - dy * t)
                self._blend(x, y, _clamp(radius - dist + 0.5, 0.0, 1.0))

    def carve(self, other):
        for index, value in enumerate(other.a):
            if value > 0.0:
                self.a[index] = min(self.a[index], max(0.0, 1.0 - value))

    def a4(self):
        pixels = [int(round(_clamp(v, 0.0, 1.0) * 15.0)) for v in self.a]
        packed = bytearray()
        for index in range(0, len(pixels), 2):
            packed.append((pixels[index] << 4) | pixels[index + 1])
        return bytes(packed)

    def ppm(self, path):
        data = bytearray()
        for value in self.a:
            level = int(round(_clamp(value, 0.0, 1.0) * 255.0))
            data.extend((level, level, level))
        path.write_bytes(b"P6\n%d %d\n255\n" % (self.w, self.h) + bytes(data))


def arm_mask():
    """Forearm entering from the left, with a rounded hand/wrist at the tip."""
    mask = Mask(ARM_W, ARM_H)
    mask.capsule(-10, 17, 62, 17, 10.5)      # forearm
    mask.capsule(60, 17, 78, 17, 11.5)       # wrist
    mask.disc(78, 17, 10.5)                  # hand heel
    mask.capsule(62, 8, 78, 6, 4.2)          # thumb hint on top
    mask.capsule(80, 12, ARM_W + 2, 13, 3.6)  # finger hints; hidden by the grip
    mask.capsule(80, 17, ARM_W + 2, 18, 3.8)
    mask.capsule(80, 22, ARM_W + 2, 23, 3.4)
    return mask


def mirror_mask(mask):
    flipped = Mask(mask.w, mask.h)
    for y in range(mask.h):
        for x in range(mask.w):
            flipped.a[y * mask.w + x] = mask.a[y * mask.w + (mask.w - 1 - x)]
    return flipped


def grip_mask():
    """Two hands clasped in the middle; the forearms continue the arm masks."""
    mask = Mask(GRIP_W, GRIP_H)
    mask.capsule(-10, 32, 22, 32, 11.5)      # left forearm stump
    mask.capsule(GRIP_W + 10, 32, GRIP_W - 22, 32, 11.5)  # right forearm stump
    mask.disc(33, 30, 13.5)                  # left palm
    mask.disc(45, 34, 13.5)                  # right palm
    mask.capsule(28, 21, 54, 18, 4.6)        # left fingers wrap over
    mask.capsule(27, 27, 57, 25, 4.8)
    mask.capsule(27, 33, 56, 32, 4.6)
    mask.capsule(46, 43, 20, 46, 4.6)        # right fingers wrap under
    mask.capsule(47, 48, 22, 50, 4.4)
    mask.capsule(28, 24, 38, 13, 4.6)        # left thumb
    mask.capsule(50, 41, 40, 52, 4.6)        # right thumb
    # Cut narrow slots so the interlocked fingers still read at 1:1.
    slots = Mask(GRIP_W, GRIP_H)
    slots.capsule(20, 24.5, 44, 23.0, 1.05)
    slots.capsule(20, 30.5, 42, 29.5, 1.05)
    slots.capsule(36, 46.5, 56, 45.5, 1.05)
    slots.capsule(34, 40.5, 56, 40.0, 1.05)
    mask.carve(slots)
    return mask


# 5x7 pixel glyphs; only the characters used by the boot screen.
GLYPHS = {
    " ": ["     "] * 7,
    "A": [" XXX ", "X   X", "X   X", "XXXXX", "X   X", "X   X", "X   X"],
    "C": [" XXXX", "X    ", "X    ", "X    ", "X    ", "X    ", " XXXX"],
    "E": ["XXXXX", "X    ", "X    ", "XXXX ", "X    ", "X    ", "XXXXX"],
    "G": [" XXXX", "X    ", "X    ", "X  XX", "X   X", "X   X", " XXXX"],
    "I": ["XXXXX", "  X  ", "  X  ", "  X  ", "  X  ", "  X  ", "XXXXX"],
    "K": ["X   X", "X  X ", "X X  ", "XX   ", "X X  ", "X  X ", "X   X"],
    "L": ["X    ", "X    ", "X    ", "X    ", "X    ", "X    ", "XXXXX"],
    "N": ["X   X", "XX  X", "X X X", "X  XX", "X   X", "X   X", "X   X"],
    "O": [" XXX ", "X   X", "X   X", "X   X", "X   X", "X   X", " XXX "],
    "P": ["XXXX ", "X   X", "X   X", "XXXX ", "X    ", "X    ", "X    "],
    "T": ["XXXXX", "  X  ", "  X  ", "  X  ", "  X  ", "  X  ", "  X  "],
}


def text_mask(text, block, gap):
    cell_w, cell_h = 5 * block, 7 * block
    width = len(text) * cell_w + (len(text) - 1) * gap
    mask = Mask(width, cell_h)
    for index, char in enumerate(text):
        glyph = GLYPHS[char]
        x0 = index * (cell_w + gap)
        for row, line in enumerate(glyph):
            for column, on in enumerate(line):
                if on == " ":
                    continue
                for by in range(block):
                    y = row * block + by
                    for bx in range(block):
                        mask._blend(x0 + column * block + bx, y, 1.0)
    return mask


def chime_pcm():
    """Original four-note bell arpeggio (~1.6 s), self-composed, 16 kHz mono."""
    rate = 16000
    total = int(1.62 * rate)
    samples = [0.0] * total
    notes = ((523.25, 0.00, 0.55), (659.25, 0.14, 0.55),
             (783.99, 0.28, 0.55), (1046.50, 0.44, 0.75))
    for freq, start_s, amp in notes:
        start = int(start_s * rate)
        length = min(total - start, int(1.15 * rate))
        for i in range(length):
            t = i / rate
            attack = 1.0 - math.exp(-t / 0.005)
            body = math.sin(2 * math.pi * freq * t)
            body += 0.32 * math.sin(4 * math.pi * freq * t)
            body += 0.10 * math.sin(6 * math.pi * freq * t)
            samples[start + i] += amp * attack * math.exp(-t / 0.32) * body * 0.45
        # A quiet octave-below layer gives the short chime some body.
        for i in range(length):
            t = i / rate
            samples[start + i] += amp * 0.20 * (1.0 - math.exp(-t / 0.008)) * \
                math.exp(-t / 0.30) * math.sin(math.pi * freq * t)
    peak = max(abs(v) for v in samples) or 1.0
    gain = 0.58 * 32767.0 / peak
    pcm = [int(round(_clamp(v * gain, -32768.0, 32767.0))) for v in samples]
    while len(pcm) % 2:
        pcm.append(0)
    return pcm


def c_bytes(data, per_line=32):
    lines = []
    for index in range(0, len(data), per_line):
        lines.append("  " + ",".join(str(v) for v in data[index:index + per_line]) + ",")
    return "\n".join(lines)


def emit_inc(masks):
    parts = [
        "/* Generated by tools/prepare_boot_assets.py; do not edit by hand.",
        " * Self-drawn Nokia-style boot art: one A4 alpha mask per Flash sprite.",
        " * Colors are applied at draw time with image_recolor; no full-screen",
        " * frame buffer and no runtime image decoding. */",
        "",
        '#pragma once',
        '#include "lvgl.h"',
        "",
        f"#define BOOT_ARM_W {ARM_W}",
        f"#define BOOT_ARM_H {ARM_H}",
        f"#define BOOT_GRIP_W {GRIP_W}",
        f"#define BOOT_GRIP_H {GRIP_H}",
    ]
    logo_w, logo_h = masks["logo"].w, masks["logo"].h
    tag_w, tag_h = masks["tagline"].w, masks["tagline"].h
    parts += [
        f"#define BOOT_LOGO_W {logo_w}",
        f"#define BOOT_LOGO_H {logo_h}",
        f"#define BOOT_TAGLINE_W {tag_w}",
        f"#define BOOT_TAGLINE_H {tag_h}",
        f"#define BOOT_ARM_COLOR 0x{ARM_COLOR:06X}",
        f"#define BOOT_GRIP_COLOR 0x{GRIP_COLOR:06X}",
        f"#define BOOT_LOGO_COLOR 0x{LOGO_COLOR:06X}",
        f"#define BOOT_TAGLINE_COLOR 0x{TAGLINE_COLOR:06X}",
        "",
    ]
    for name, mask in masks.items():
        data = mask.a4()
        parts += [
            f"static const uint8_t boot_{name}_pixels[] = {{",
            c_bytes(data),
            "};",
            f"static const lv_image_dsc_t boot_{name} = {{",
            f"  .header = {{.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A4,",
            f"             .w = {mask.w}, .h = {mask.h}, .stride = {mask.w // 2}}},",
            f"  .data_size = sizeof boot_{name}_pixels,",
            f"  .data = boot_{name}_pixels,",
            "};",
            "",
        ]
    return "\n".join(parts)


def main():
    arm_l = arm_mask()
    arm_r = mirror_mask(arm_l)
    masks = {
        "arm_l": arm_l,
        "arm_r": arm_r,
        "grip": grip_mask(),
        "logo": text_mask("NOKIA", LOGO_BLOCK, LOGO_GAP),
        "tagline": text_mask(TAGLINE, TAGLINE_BLOCK, TAGLINE_GAP),
    }
    ART_INC.write_text(emit_inc(masks))

    pcm = chime_pcm()
    encoded = adpcm_codec.encode(pcm)
    CHIME_OUT.write_bytes(encoded)
    decoded = adpcm_codec.decode(encoded)
    noise = sum((a - b) ** 2 for a, b in zip(pcm, decoded)) / len(pcm)
    power = sum(a * a for a in pcm) / len(pcm)
    meta = {
        "animation": "self-drawn Nokia-style pixel art (two hands clasped, NOKIA "
                     "wordmark, CONNECTING PEOPLE tagline); no third-party image source",
        "masks": {name: {"size": [mask.w, mask.h], "a4_bytes": len(mask.a4())}
                  for name, mask in masks.items()},
        "logo_block": LOGO_BLOCK,
        "tagline": TAGLINE,
        "colors": {"arm": f"#{ARM_COLOR:06X}", "grip": f"#{GRIP_COLOR:06X}",
                   "logo": f"#{LOGO_COLOR:06X}", "tagline": f"#{TAGLINE_COLOR:06X}"},
        "chime": {
            "source": "self-composed four-note bell arpeggio; synthesized here, no recorded audio",
            "sample_rate": 16000,
            "samples": len(pcm),
            "duration_ms": len(pcm) * 1000 // 16000,
            "encoded_bytes": len(encoded),
            "encoded_sha256": hashlib.sha256(encoded).hexdigest(),
            "pcm_sha256": hashlib.sha256(struct.pack("<%dh" % len(pcm), *pcm)).hexdigest(),
            "snr_db": round(10 * math.log10(power / noise), 2) if noise else None,
        },
    }
    (SOURCE / "prepared.json").write_text(json.dumps(meta, indent=2) + "\n")
    print(json.dumps(meta, ensure_ascii=False, indent=2))

    if "--preview" in sys.argv:
        target = Path(sys.argv[sys.argv.index("--preview") + 1])
        target.mkdir(parents=True, exist_ok=True)
        for name, mask in masks.items():
            mask.ppm(target / f"{name}.ppm")


if __name__ == "__main__":
    main()
