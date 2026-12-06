#!/usr/bin/env python3
"""Create the merged playable BIN downloaded by FoloToy Recovery protocol 4."""
import argparse
import hashlib
import json
from pathlib import Path

from check_installer import check, partitions, verify_esp

APP_OFFSET = 0x10000
MAX_DOWNLOAD = 6_000_000  # Also fits clients that interpret MB as decimal.
# Every image the mini-program layout may add to the merged BIN. The recording
# layout flashes only imgava; petart/companion are absent and must not appear.
OPTIONAL_IMAGES = ("imgava",)


def build(directory):
    flash = json.loads((directory / "flasher_args.json").read_text())
    table = (directory / flash["partition-table"]["file"]).read_bytes()
    parts = partitions(table)
    expected = {"bootloader": 0, "partition-table": 0x8000, "app": APP_OFFSET}
    # Map every additional flashed image back to its partition label so the
    # merged image tracks the partition table instead of a hard-coded layout.
    for address, file in flash["flash_files"].items():
        offset = int(address, 0)
        if offset in expected.values():
            continue
        label = next((name for name, value in parts.items() if value[2] == offset), None)
        check(label is not None, "Flash input outside any partition")
        check(label in OPTIONAL_IMAGES, "Unexpected flash input: " + label)
        check(flash[label]["offset"] == hex(offset) and flash[label]["file"] == file,
              "Manifest disagreement for " + label)
        expected[label] = offset
    check({int(k, 0) for k in flash["flash_files"]} == set(expected.values()), "Unexpected flash inputs")
    check(parts["factory"][:3] == (0, 0, APP_OFFSET) and parts["factory"][3] <= 0x600000,
          "Invalid factory application slot")
    image = bytearray()
    payloads = {}
    for name, start in sorted(expected.items(), key=lambda item: item[1]):
        entry = flash[name]
        check(int(entry["offset"], 0) == start and flash["flash_files"][hex(start)] == entry["file"],
              "Manifest disagreement for " + name)
        data = (directory / entry["file"]).read_bytes()
        if name in ("app", "bootloader"):
            verify_esp(data)
        if name == "bootloader":
            check(b"UP held: booting permanent recovery" in data, "Missing permanent Recovery hook")
        if name == "imgava":
            end = int.from_bytes(data[8:12], "little")
            check(data[:4] == b"AVA1" and 16 <= end <= len(data) and data[end:] == b'\xff' * (len(data) - end),
                  "Invalid avatar length or padding")
            data = data[:end]
        partition_name = "factory" if name == "app" else name
        if partition_name in parts:
            check(len(data) <= parts[partition_name][3], name + " exceeds its partition")
        check(len(image) <= start, "Overlapping inputs")
        image.extend(b'\xff' * (start - len(image)))
        image.extend(data)
        payloads[name] = data
    check(len(image) < MAX_DOWNLOAD, "Mini-program download exceeds the size goal")
    return image


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path("build-miniapp"))
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    image = build(args.build_dir)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(image)
    print(f"{len(image)} bytes, SHA-256 {hashlib.sha256(image).hexdigest()}  {args.output.name}")
