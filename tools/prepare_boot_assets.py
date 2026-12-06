"""Regenerate the colour-lite Nokia-style boot art and the boot chime.

The hand/clasp masks are *not* redrawn by this script.  They were matted from
real footage once (catalogue, sizes and rest positions in
``assets/source/boot/a4/manifest.json``) and are committed here as LVGL A4
binaries; the planner only repacks those bytes into the Flash-mapped C include.
Every hand and the clasp are drawn as two stacked A4 masks (calibrated skin base
+ shadow), so the entering hands are already in colour and the 60 ms cross-fade
to the clasp never changes tint; the wordmark/tagline are the public-domain
Wikimedia text logo.  ``git diff`` must be empty after a run.

Outputs (all Flash-mapped, no runtime decode buffer):
  components/ui/presentation/src/boot_nokia_art.inc   A4 alpha masks
  components/platform/xiaozhi/startup_chime.adpcm    IMA-ADPCM 16 kHz chime
  assets/source/boot/prepared.json                    sizes, colours, hashes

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

A4_DIR = ROOT / "assets/source/boot/a4"
MANIFEST = A4_DIR / "manifest.json"
ART_INC = ROOT / "components/ui/presentation/src/boot_nokia_art.inc"
CHIME_OUT = ROOT / "components/platform/xiaozhi/startup_chime.adpcm"

# Palette: one tint per A4 mask, applied at draw time with image_recolor.
SKIN_COLOR = 0xE8C1B0        # hand / clasp base layer, calibrated against the footage
SHADOW_COLOR = 0x8C5340      # hand / clasp shadow layer
LOGO_COLOR = 0x124191        # Nokia blue
TAGLINE_COLOR = 0x555555     # CONNECTING PEOPLE grey

# (symbol, source A4 basename, colour role).  Draw order is chosen in ui_boot.c;
# each base is immediately followed by its shadow so the two never separate.
ENTRIES = (
    ("hand_l", "hand_l_base", "skin"),
    ("hand_l_shadow", "hand_l_shadow", "shadow"),
    ("hand_r", "hand_r_base", "skin"),
    ("hand_r_shadow", "hand_r_shadow", "shadow"),
    ("clasp", "clasp_base", "skin"),
    ("clasp_shadow", "clasp_shadow", "shadow"),
    ("logo", "logo", "logo"),
    ("tagline", "tagline", "tagline"),
)
COLORS = {
    "skin": SKIN_COLOR,
    "shadow": SHADOW_COLOR,
    "logo": LOGO_COLOR,
    "tagline": TAGLINE_COLOR,
}
COLOR_MACRO = {
    "skin": "BOOT_SKIN_COLOR",
    "shadow": "BOOT_SHADOW_COLOR",
    "logo": "BOOT_LOGO_COLOR",
    "tagline": "BOOT_TAGLINE_COLOR",
}
# The frame the masks were composed for (240x320, 30 fps, 3.2 s).
SCREEN_W, SCREEN_H = 240, 320
TIMELINE_MS = {
    "hand_l_in": 100,
    "hand_r_in": 190,
    "hands_rest": 1150,
    "crossfade": [1160, 1220],
    "logo_in": [1700, 2130],
    "tagline_in": [2030, 2460],
    "hold": [2460, 3200],
}
SOURCES = {
    "hand_masks": {
        "reference": "bilibili BV12Gx56DEbo, first 4 s (fan-made Nokia power-on remix)",
        "frames": "f032 (t=1.07 s) for hand_l/hand_r, f048 (t=1.60 s) for clasp",
        "licence": "NOT a free licence: personal-device homage only. Replace the hand "
                   "masks before any public firmware distribution.",
    },
    "logo_masks": {
        "file": "File:Nokia Connecting People.svg",
        "page": "https://commons.wikimedia.org/wiki/File:Nokia_Connecting_People.svg",
        "licence": "Public domain (pure-text logo); Nokia is a trademark used for a "
                   "non-commercial personal-device homage only.",
    },
    "matting": "white matte: soft luminance threshold, morphological open/close, hole fill, "
               "largest component, interior alpha forced to 1, A4 alpha snap",
    "trimming": "fully transparent rows of the preview sprites are trimmed; BOOT_*_DESIGN_* "
                "and BOOT_*_CROP_TOP in the generated include map the Flash mask back onto "
                "the preview design box, so the visible composition is unchanged while the "
                "transient A8 decode stays inside the 40 KiB LVGL pool",
    "preview": "the source preview work tree (storyboard-color.png, preview.gif, report.md) "
               "is intentionally not committed",
}


def _clamp(value, low, high):
    return low if value < low else high if value > high else value


def load_manifest():
    return json.loads(MANIFEST.read_text(encoding="utf-8"))


def load_mask(entry, manifest):
    """Read one committed A4 mask, validate it and trim fully transparent rows.

    The preview sprites were padded to a fixed design box (e.g. 152x131) whose
    top rows are empty.  LVGL expands an A4 mask to A8 into the 40 KiB manager
    pool for every draw, so the all-zero rows are trimmed here: the on-screen
    pixel placement is unchanged (the rest position moves down by the trim), but
    Flash and the transient decode footprint are smaller.
    """
    symbol, source, _role = entry
    meta = manifest[source]
    width, height = int(meta["w"]), int(meta["h"])
    data = (A4_DIR / f"{source}.a4").read_bytes()
    if width % 2:
        raise SystemExit(f"{source}: A4 width {width} must be even for stride = w/2")
    expected = (width // 2) * height
    if len(data) != expected:
        raise SystemExit(f"{source}: {len(data)} bytes, expected {expected} for {width}x{height}")
    if len(data) != int(meta["bytes"]):
        raise SystemExit(f"{source}: manifest says {meta['bytes']} bytes, file has {len(data)}")
    if not any(data):
        raise SystemExit(f"{source}: all-transparent A4 mask")
    stride = width // 2
    rows = [y for y in range(height) if any(data[y * stride:(y + 1) * stride])]
    if not rows:
        raise SystemExit(f"{source}: no visible row")
    top, bottom = rows[0], rows[-1]
    trimmed = data[top * stride:(bottom + 1) * stride]
    pos = (int(meta["pos"][0]), int(meta["pos"][1]) + top)
    return {
        "symbol": symbol,
        "source": source,
        "w": width,
        "h": bottom - top + 1,
        "pos": pos,
        "data": trimmed,
        "sha256": hashlib.sha256(trimmed).hexdigest(),
        "source_sha256": hashlib.sha256(data).hexdigest(),
        "design": {"w": width, "h": height, "x": int(meta["pos"][0]), "y": int(meta["pos"][1])},
        "crop_top": top,
        "crop_bottom": height - 1 - bottom,
        "source_bytes": len(data),
    }


def unpack_a4(mask):
    """Yield one alpha nibble per pixel, high nibble = left pixel."""
    width, height, data = mask["w"], mask["h"], mask["data"]
    for y in range(height):
        row = data[y * (width // 2):(y + 1) * (width // 2)]
        for byte in row:
            yield byte >> 4
            yield byte & 0x0F


def c_bytes(data, per_line=32):
    lines = []
    for index in range(0, len(data), per_line):
        lines.append("  " + ",".join(str(v) for v in data[index:index + per_line]) + ",")
    return "\n".join(lines)


def emit_inc(masks):
    parts = [
        "/* Generated by tools/prepare_boot_assets.py; do not edit by hand.",
        " * Nokia-style colour-lite boot art, 240x320.  Masks are LVGL A4",
        " * (high nibble = left pixel) and are tinted at draw time with",
        " * image_recolor, so the animation needs no decoded frame buffer.",
        " * Both hands and the clasp are two stacked masks (skin base + shadow),",
        " * so the colour entry is already the final look.  Fully transparent top",
        " * rows of the preview sprites are trimmed: BOOT_*_W/H/X/Y describe the",
        " * Flash mask, BOOT_*_DESIGN_X/Y and BOOT_*_CROP_TOP map it back onto the",
        " * preview design box. */",
        "",
        "#pragma once",
        '#include "lvgl.h"',
        "",
    ]
    for mask in masks:
        prefix = "BOOT_" + mask["symbol"].upper()
        design = mask["design"]
        parts += [
            f"/* preview sprite {design['w']}x{design['h']} at "
            f"({design['x']},{design['y']}); {mask['crop_top']} transparent top "
            f"row(s) trimmed -> {mask['w']}x{mask['h']} at "
            f"({mask['pos'][0]},{mask['pos'][1]}) */",
            f"#define {prefix}_W {mask['w']}",
            f"#define {prefix}_H {mask['h']}",
            f"#define {prefix}_X ({mask['pos'][0]})",
            f"#define {prefix}_Y ({mask['pos'][1]})",
            f"#define {prefix}_CROP_TOP {mask['crop_top']}",
            f"#define {prefix}_DESIGN_W {design['w']}",
            f"#define {prefix}_DESIGN_H {design['h']}",
            f"#define {prefix}_DESIGN_X ({design['x']})",
            f"#define {prefix}_DESIGN_Y ({design['y']})",
        ]
    parts.append("")
    for role, color in COLORS.items():
        parts.append(f"#define {COLOR_MACRO[role]} 0x{color:06X}")
    parts += ["", f"#define BOOT_CANVAS_W {SCREEN_W}", f"#define BOOT_CANVAS_H {SCREEN_H}", ""]
    for mask in masks:
        parts += [
            f"static const uint8_t boot_{mask['symbol']}_pixels[] = {{",
            c_bytes(mask["data"]),
            "};",
            f"static const lv_image_dsc_t boot_{mask['symbol']} = {{",
            f"  .header = {{.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_A4,",
            f"             .w = {mask['w']}, .h = {mask['h']}, .stride = {mask['w'] // 2}}},",
            f"  .data_size = sizeof boot_{mask['symbol']}_pixels,",
            f"  .data = boot_{mask['symbol']}_pixels,",
            "};",
            "",
        ]
    return "\n".join(parts)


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


def emit_preview(masks, target):
    target.mkdir(parents=True, exist_ok=True)
    for mask in masks:
        levels = [int(round(v / 15.0 * 255.0)) for v in unpack_a4(mask)]
        data = bytearray()
        for level in levels:
            data.extend((level, level, level))
        (target / f"{mask['symbol']}.ppm").write_bytes(
            b"P6\n%d %d\n255\n" % (mask["w"], mask["h"]) + bytes(data))


def main():
    manifest = load_manifest()
    masks = [load_mask(entry, manifest) for entry in ENTRIES]
    missing = sorted(set(manifest) - {entry[1] for entry in ENTRIES})
    if missing:
        print("unused preview masks (kept as source only): " + ", ".join(missing))

    ART_INC.write_text(emit_inc(masks), encoding="utf-8")

    pcm = chime_pcm()
    encoded = adpcm_codec.encode(pcm)
    CHIME_OUT.write_bytes(encoded)
    decoded = adpcm_codec.decode(encoded)
    noise = sum((a - b) ** 2 for a, b in zip(pcm, decoded)) / len(pcm)
    power = sum(a * a for a in pcm) / len(pcm)

    art_bytes = sum(len(mask["data"]) for mask in masks)
    meta = {
        "animation": "Nokia-style colour-lite power-on, 240x320, 3.2 s, white "
                     "background; real-footage hand masks (skin+shadow colour "
                     "entrance), calibrated skin+shadow clasp, public-domain text "
                     "wordmark",
        "source": SOURCES,
        "masks": {
            mask["symbol"]: {
                "source": mask["source"] + ".a4",
                "source_size": [mask["design"]["w"], mask["design"]["h"]],
                "source_pos": [mask["design"]["x"], mask["design"]["y"]],
                "crop_top": mask["crop_top"],
                "crop_bottom": mask["crop_bottom"],
                "flash_size": [mask["w"], mask["h"]],
                "flash_pos": list(mask["pos"]),
                "stride": mask["w"] // 2,
                "a4_bytes": len(mask["data"]),
                "source_a4_bytes": mask["source_bytes"],
                "sha256": mask["sha256"],
                "source_sha256": mask["source_sha256"],
            }
            for mask in masks
        },
        "colors": {role: f"#{color:06X}" for role, color in COLORS.items()},
        "timeline_ms": TIMELINE_MS,
        "flash": {
            "masks_total_bytes": art_bytes,
            "source_masks_total_bytes": sum(mask["source_bytes"] for mask in masks),
            "previous_masks_total_bytes": 37615,
            "increment_bytes": art_bytes - 37615,
        },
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
    (ROOT / "assets/source/boot/prepared.json").write_text(
        json.dumps(meta, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({k: meta[k] for k in ("masks", "colors", "flash")},
                     ensure_ascii=False, indent=2))

    if "--preview" in sys.argv:
        target = Path(sys.argv[sys.argv.index("--preview") + 1])
        emit_preview(masks, target)
        print(f"preview masks written to {target}")


if __name__ == "__main__":
    main()
