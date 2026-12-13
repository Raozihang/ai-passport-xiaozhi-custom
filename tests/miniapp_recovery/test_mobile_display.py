"""Run the resident installer's actual LCD renderer with a synchronous mock panel."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
import unittest

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]


def rgb565_be_to_png(raw_path: Path, png_path: Path):
    data = raw_path.read_bytes()
    assert len(data) == 240 * 320 * 2
    rgb = bytearray(240 * 320 * 3)
    for i, (pixel,) in enumerate(struct.iter_unpack('>H', data)):
        r = ((pixel >> 11) & 0x1f) * 255 // 31
        g = ((pixel >> 5) & 0x3f) * 255 // 63
        b = (pixel & 0x1f) * 255 // 31
        rgb[i * 3:i * 3 + 3] = bytes((r, g, b))
    Image.frombytes('RGB', (240, 320), bytes(rgb)).save(png_path)


def decode_qr_macos(png_path: Path):
    if sys.platform != 'darwin':
        return None
    swift_code = (
        'import Foundation, CoreImage\n'
        'let url = URL(fileURLWithPath: CommandLine.arguments[1])\n'
        'guard let img = CIImage(contentsOf: url),\n'
        '      let det = CIDetector(ofType: CIDetectorTypeQRCode, context: nil, '
        'options: [CIDetectorAccuracy: CIDetectorAccuracyHigh]) else { exit(2) }\n'
        'let msgs = det.features(in: img).compactMap { ($0 as? CIQRCodeFeature)?.messageString }\n'
        'for m in msgs { print(m) }\n'
    )
    proc = subprocess.run(['swift', '-', str(png_path)], input=swift_code,
                          text=True, capture_output=True, check=False)
    if proc.returncode != 0:
        return None
    lines = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
    return lines[0] if lines else ''


class MobileDisplay(unittest.TestCase):
    def test_universal_qr_and_status_transitions(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            for header in ('ui_min.h', 'bsp_display.h', 'esp_lcd_panel_io.h', 'esp_lcd_panel_ops.h',
                           'esp_mac.h', 'freertos/FreeRTOS.h', 'freertos/semphr.h', 'freertos/task.h'):
                target = path / header
                target.parent.mkdir(exist_ok=True)
                target.touch()
            src = ROOT / 'installer/main'
            subprocess.run([sys.executable, str(src / 'make_guide.py'),
                            str(ROOT / 'assets/fonts/LXGWWenKai-Medium.ttf'), str(path / 'mobile_guide.h')], check=True)
            exe = path / 'display'
            subprocess.run(['cc', '-std=c11', '-Wall', '-Werror', '-I', str(path), '-I', str(src),
                            str(src / 'qrcodegen.c'),
                            str(Path(__file__).with_name('mobile_display_test.c')), '-o', str(exe)], check=True)
            raw_preview = Path(os.environ['INSTALLER_PREVIEW_RGB565']) if os.environ.get('INSTALLER_PREVIEW_RGB565') else (path / 'preview.rgb565')
            subprocess.run([str(exe), str(raw_preview)], check=True)
            png_preview = path / 'preview.png'
            rgb565_be_to_png(raw_preview, png_preview)
            if os.environ.get('INSTALLER_PREVIEW_PNG'):
                Path(os.environ['INSTALLER_PREVIEW_PNG']).write_bytes(png_preview.read_bytes())
            decoded = decode_qr_macos(png_preview)
            if decoded is not None:
                self.assertEqual(decoded, 'https://ai-passport.folotoy.cn/install/98c377f5df90')
