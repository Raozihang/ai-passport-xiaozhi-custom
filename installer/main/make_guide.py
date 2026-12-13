"""Rasterize only the labels needed by the resident installer's 240px LCD."""
from pathlib import Path
import sys

from PIL import Image, ImageDraw, ImageFont


LABELS_ZH = {
    "ota_title": ("小智在线更新", 22),
    "ota_project": ("玩法社区 · 小智 AI 对话机器人", 14),
    "ota_wifi": ("正在连接 Wi-Fi", 17),
    "ota_write": ("正在下载并安装新版", 17),
    "ota_unchanged": ("更新未完成，可稍后重试", 16),
    "ota_retry": ("网络中断，恢复后自动继续", 16),
    "ota_rescue": ("按住上键开机可用手机恢复", 15),
    "title": ("无线安装玩法", 20),
    "scan_tip": ("微信 / App 扫码直连", 16),
    "tail_prefix": ("或选设备尾号 ", 15),
    "network": ("未联网时选 2.4 GHz Wi-Fi", 14),
    "choose": ("已联网，可以选择玩法", 16),
    "install": ("点「安装到设备」，等待重启", 14),
    "power": ("请保持开机、联网", 14),
    "waiting": ("打开蓝牙，连接这张卡", 16),
    "wifi": ("正在连接 Wi-Fi", 16),
    "connecting": ("连上后即可选择玩法", 14),
    "download": ("正在安装", 16),
    "verify": ("正在校验玩法", 16),
    "done": ("安装完成", 16),
    "restart": ("卡片即将重启", 14),
    "error": ("操作失败，请在手机上重试", 15),
    "retry": ("网络不可用时可重选 Wi-Fi", 14),
    "factory_title": ("产测自检模式", 20),
    "factory_release": ("请松开确定键进入自检", 15),
}

LABELS_EN = {
    "ota_title": ("XiaoZhi Update", 20),
    "ota_project": ("FoloToy · XiaoZhi AI Chatbot", 14),
    "ota_wifi": ("Connecting to Wi-Fi", 16),
    "ota_write": ("Downloading update...", 16),
    "ota_unchanged": ("Update paused, try later", 15),
    "ota_retry": ("Offline, auto-retrying...", 15),
    "ota_rescue": ("Hold UP on boot to recover", 14),
    "title": ("Wireless Installer", 19),
    "scan_tip": ("Scan with AI Passport App", 15),
    "tail_prefix": ("or pick ID ", 15),
    "network": ("Choose 2.4 GHz Wi-Fi", 14),
    "choose": ("Online, pick a play", 15),
    "install": ("Tap Install and wait", 14),
    "power": ("Keep powered & online", 14),
    "waiting": ("Turn on Bluetooth to pair", 15),
    "wifi": ("Connecting to Wi-Fi", 15),
    "connecting": ("Pick a play once online", 14),
    "download": ("Installing...", 16),
    "verify": ("Verifying...", 16),
    "done": ("Install Complete", 16),
    "restart": ("Restarting soon...", 14),
    "error": ("Failed, retry on phone", 15),
    "retry": ("Reselect Wi-Fi if offline", 14),
    "factory_title": ("Factory Self-Test", 19),
    "factory_release": ("Release OK key to start", 15),
}

HEX_DIGITS = "0123456789ABCDEF"
TAIL_FONT_SIZE = 15


def pack_2bit(row_image):
    coverage = [(value * 3 + 127) // 255 for value in row_image.tobytes()]
    data = bytearray()
    for x in range(0, len(coverage), 4):
        a, b, c, d = coverage[x:x + 4]
        data.append((a << 6) | (b << 4) | (c << 2) | d)
    return data


def emit_array(output, name, data):
    output.append(f"static const uint8_t {name}[] = {{")
    for start in range(0, len(data), 16):
        output.append("    " + ", ".join(f"0x{byte:02x}" for byte in data[start:start + 16]) + ",")
    output.append("};")


def main(font_file, destination, lang="zh"):
    labels = LABELS_EN if lang == "en" else LABELS_ZH
    output = []
    tail_font = ImageFont.truetype(str(font_file), TAIL_FONT_SIZE)
    tail_ref_bounds = tail_font.getbbox(labels["tail_prefix"][0] + HEX_DIGITS, anchor="lt")
    tail_y_offset = max(0, (24 - tail_ref_bounds[3]) // 2)

    for name, (text, size) in labels.items():
        font = ImageFont.truetype(str(font_file), size)
        bounds = font.getbbox(text, anchor="lt")
        if bounds[2] > 208 or bounds[3] > 24:
            raise ValueError(f"Installer label exceeds its LCD row: {text} {bounds}")
        width = (bounds[2] + 3) // 4 * 4
        y_offset = tail_y_offset if name == "tail_prefix" else max(0, (24 - bounds[3]) // 2)
        row = Image.new("L", (width, 24))
        ImageDraw.Draw(row).text((0, y_offset), text, font=font, fill=255, anchor="lt")
        emit_array(output, f"bits_{name}", pack_2bit(row))
        output.append(f"static const guide_row_t row_{name} = {{bits_{name}, {width}}};")

    hex_entries = []
    for ch in HEX_DIGITS:
        bounds = tail_font.getbbox(ch, anchor="lt")
        advance = max(1, int(round(tail_font.getlength(ch))))
        width = max(4, (max(bounds[2], advance) + 3) // 4 * 4)
        if width > 16 or bounds[3] > 24:
            raise ValueError(f"Hex glyph exceeds bounds: {ch} {bounds}")
        row = Image.new("L", (width, 24))
        ImageDraw.Draw(row).text((0, tail_y_offset), ch, font=tail_font, fill=255, anchor="lt")
        emit_array(output, f"bits_hex_{ch}", pack_2bit(row))
        hex_entries.append(f"{{bits_hex_{ch}, {width}, {advance}}}")

    output.append("typedef struct { const uint8_t *bits; unsigned width; unsigned advance; } hex_glyph_t;")
    output.append("static const hex_glyph_t hex_glyphs[16] = {")
    output.append("    " + ", ".join(hex_entries))
    output.append("};")
    Path(destination).write_text("\n".join(output) + "\n")


if __name__ == "__main__":
    main(*sys.argv[1:])
