#!/usr/bin/env python3
"""Generate native 2bpp WenKai subsets from the actual C UI string literals.

The five source-derived faces are 2bpp: half the native glyph bytes of 4bpp,
which is the largest single contribution to the application image. The
runtime-only IPA face stays 4bpp because its thin phonetic glyphs are a small,
explicit subset where the finer antialiasing still matters.
"""
from pathlib import Path
import argparse
import hashlib
import json
import re
import subprocess
from PIL import ImageFont

ROOT = Path(__file__).resolve().parents[1]
FONT = ROOT / "assets/fonts/LXGWWenKai-Medium.ttf"
OUT = ROOT / "components/ui/presentation/src"
TOKEN = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"')
UI_BPP = 2
PHONETIC_BPP = 4

# The vocabulary service sends real IPA in the /session "p" field. Those bytes
# are runtime network data, so the UI string-literal scan can never discover
# them: enumerate the shipped word list's non-ASCII repertoire here instead
# (IPA letters plus the full-width semicolon / left quote / zero-width space
# that dirty upstream entries embed). They get their own 16px subset that the
# vocabulary page attaches as an LVGL fallback of the body face, so the shipped
# body face (and every other screen's line metrics) stays unchanged; U+200B is a
# blank zero-advance glyph. Each one is cmap-asserted by
# tests/host/ui/test_vocab_ui.c, so /ˈsɪstəm/ renders as real IPA, not "sistem".
#
# A user-supplied word book also contained characters outside the shipped list,
# which rendered as missing-glyph boxes on the device. Keep a safety margin here:
# U+0252 ɒ is standard IPA; U+04D9 ә and U+0454 є are Cyrillic lookalikes the
# backend normalizes to ə/ɛ, but offline/cached data can still carry the raw
# codepoint, so the font must be tolerant instead of relying on the normalizer.
# The rest is the common English IPA repertoire, so future word books cannot
# reintroduce boxes without another font regeneration.
PHONETIC_CHARS = (
    "ˈˌːɪəɛæʃʒɑɚɔʌʊɡɝŋθðɜʳε；‘\u200b"  # shipped cet46 repertoire
    "ɒәє"  # observed in a custom word book (ɒ IPA; ә/є normalization tolerance)
    "ɾʔʤʧɹɫˑʰʲʷɐɘɵɤɯʉɨɞɶ"  # common English IPA safety margin
)


def strings(path):
    for match in TOKEN.finditer(path.read_text()):
        value = match.group()
        if value.startswith('"'):
            # C source text is UTF-8; remove C escapes without re-decoding Chinese bytes.
            yield re.sub(r'\\(?:x[0-9a-fA-F]+|[0-7]{1,3}|.)', '', value[1:-1])


def subsets():
    files = [p for p in OUT.glob("*.c") if p.name not in ("ui_pet.c", "ui_bobo.c") and not p.name.startswith(("lv_font", "ui_font", "bobo_art"))]
    files += [ROOT / "components/app/src/app_plays.c"]
    # Protocol/intent tokens are never rendered as built-in UI copy.
    files += [p for p in (ROOT / "components/platform/xiaozhi").glob("*.c") if p.name != "xz_protocol.c"]
    text = "".join(value for p in files for value in strings(p))
    # Common punctuation appears in cloud replies even when absent from UI copy.
    text += "，。！？；：、…“”‘’（）【】《》〈〉「」『』—·～"
    text += (ROOT / "assets/fonts/FONT-LICENSES.txt").read_text()
    answers = (ROOT / "assets/source/answers.txt").read_text()
    ascii_chars = set(map(chr, range(32, 127)))
    ui = sorted({c for c in text + answers if ord(c) >= 32 and not c.isspace()} | ascii_chars)
    answer = sorted({c for c in answers if ord(c) >= 32 and not c.isspace()} | ascii_chars)
    return [("ui_font_body", 16, ui), ("ui_font_title", 20, ui), ("ui_font_caption", 14, ui),
            ("ui_font_answer", 24, answer), ("ui_font_book", 32, sorted(set("答案之书")))]


def phonetic_subset():
    # Runtime-only face, never part of the source-derived "ui" subset: the
    # vocabulary phonetic label points a body-face copy at it via LVGL's
    # fallback chain. 16px matches the phonetic label absolutely; no other size
    # carries IPA, which is what keeps the application-size growth bounded.
    return ("ui_font_ipa", 16, sorted(set(PHONETIC_CHARS)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--uncompressed", action="store_true", help="generate an uncompressed reference for pixel comparison")
    parser.add_argument("--output-dir", type=Path, help="write a comparison font set outside the firmware source tree")
    args = parser.parse_args()
    output_dir = args.output_dir or OUT
    output_dir.mkdir(parents=True, exist_ok=True)
    manifest = {"family": "Passport UI", "source_family": "LXGW WenKai Medium", "source_version": "1.522",
                "license": "SIL OFL 1.1 (font data only)", "notices": "assets/fonts/FONT-LICENSES.txt",
                "bpp": UI_BPP, "phonetic_bpp": PHONETIC_BPP,
                "compression": "none" if args.uncompressed else "lossless-rle",
                "source_sha256": hashlib.sha256(FONT.read_bytes()).hexdigest(), "fonts": []}
    ui_fonts = subsets()
    for name, size, chars in ui_fonts + [phonetic_subset()]:
        bpp = PHONETIC_BPP if name == "ui_font_ipa" else UI_BPP
        destination = output_dir / (name + ".c")
        if args.check:
            code = destination.read_text()
            actual = {int(x, 16) for x in re.findall(r'UI_CMAP U\+([0-9A-F]+)', code)}
            missing = set(map(ord, chars)) - actual
            if missing:
                raise SystemExit(f"{name}: missing {''.join(map(chr, sorted(missing)))}")
            if not re.search(rf'\.bpp\s*=\s*{bpp}\b', code):
                raise SystemExit(f"{name}: expected genuine {bpp}bpp glyphs")
            if not args.uncompressed and not re.search(r'\.bitmap_format\s*=\s*[12]', code):
                raise SystemExit(f"{name}: expected lossless compressed glyphs")
        else:
            probe = ImageFont.truetype(str(FONT), size)
            unknown = bytes(probe.getmask(chr(0x10FFFF)))
            for char in chars:
                # U+200B is intentionally blank: its glyph has zero advance and
                # no pixels, exactly what the dirty phonetic entries need.
                if char == "\u200b":
                    continue
                if not char.isspace() and bytes(probe.getmask(char)) == unknown:
                    raise SystemExit(f"Source font lacks U+{ord(char):04X}")
            # Pass repository-relative paths so the converter's "Opts:" comment is
            # identical on every platform; the data itself does not depend on them.
            font_arg = FONT.relative_to(ROOT).as_posix()
            if destination.resolve().is_relative_to(ROOT):
                output_arg = destination.resolve().relative_to(ROOT).as_posix()
            else:
                output_arg = str(destination)
            subprocess.run(["npx", "--yes", "lv_font_conv@1.5.3", "--font", font_arg,
                "--size", str(size), "--bpp", str(bpp), *(["--no-compress"] if args.uncompressed else []), "--no-kerning",
                "--format", "lvgl", "--lv-include", "lvgl.h", "--symbols", "".join(chars),
                "--output", output_arg], cwd=str(ROOT), check=True)
            code = destination.read_text().replace(str(ROOT) + "/", "")
            if not args.uncompressed:
                code = code.replace('#include "lvgl.h"', '#include "lvgl.h"\n#if !LV_USE_FONT_COMPRESSED\n#error "AI PASSPORT fonts require lossless font decoding"\n#endif')
            if name in ("ui_font_body", "ui_font_title", "ui_font_caption"):
                fallback = "lv_font_cn_24" if name == "ui_font_title" else "lv_font_cn_16"
                code = code.replace('#include "lvgl.h"', '#include "lvgl.h"\nLV_FONT_DECLARE(' + fallback + ');')
                code = code.replace('.fallback = NULL', '.fallback = &' + fallback)
            if name == "ui_font_title":
                # Match the full native20 nickname repertoire, including its
                # tallest supplementary-plane glyph; never scale the bitmap.
                code = re.sub(r'\.line_height\s*=\s*\d+', '.line_height = 22', code)
                code = re.sub(r'\.base_line\s*=\s*\d+', '.base_line = 4', code)
            attribution = ('/* Passport UI: native bitmap derivative; source attribution only:\n'
                ' * LXGW WenKai Medium v1.522. Copyright 2021-2026 LXGW\n'
                ' * (https://github.com/lxgw/LxgwWenKai).\n'
                ' * Copyright 2020 The Klee Project Authors\n'
                ' * (https://github.com/fontworks-fonts/Klee).\n'
                ' * This font data is distributed under SIL OFL 1.1.\n'
                ' * Full notices: assets/fonts/FONT-LICENSES.txt; embedded in passport_font_notices.\n'
                ' * OFL applies to font data, not the rest of the firmware.\n'
                ' */\n')
            destination.write_text(attribution + "\n".join(f"/* UI_CMAP U+{ord(c):04X} */" for c in chars) + "\n" + code)
        if name == "ui_font_ipa":
            manifest["phonetic_font"] = {
                "name": name, "size": size, "glyphs": len(chars), "bpp": bpp,
                "codepoints": [ord(c) for c in chars],
                "note": "runtime IPA fallback for the vocabulary phonetic label; not a source-derived UI subset",
            }
        else:
            manifest["fonts"].append({"name": name, "size": size, "glyphs": len(chars), "bpp": bpp,
                                      "codepoints": [ord(c) for c in chars]})
        print(f"{name}: {size}px, genuine {bpp}bpp, {len(chars)} codepoints")
    if not args.check:
        manifest_path = output_dir / "ui-fonts.json" if args.output_dir else ROOT / "assets/fonts/ui-fonts.json"
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    main()
