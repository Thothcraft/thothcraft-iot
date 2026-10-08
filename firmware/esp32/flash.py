#!/usr/bin/env python3
"""Flash a Thoth ESP32-C6 image (built or prebuilt) with esptool.

Usage:
    python flash.py --port COM10 --image csi_send
    python flash.py --port /dev/ttyACM0 --image csi_recv --build-dir firmware/csi_recv/build

Offsets: bootloader 0x0, partition-table 0xa000, app 0x20000 (dio/80m/2MB).
"""
import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
IMAGES = {
    "csi_send": "csi_send.bin",
    "csi_recv": "csi_recv.bin",
}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True, help="serial port, e.g. COM10 or /dev/ttyACM0")
    ap.add_argument("--image", required=True, choices=sorted(IMAGES))
    ap.add_argument("--build-dir", default=None,
                    help="project build/ dir; defaults to prebuilt/<image>")
    args = ap.parse_args()

    root = Path(args.build_dir) if args.build_dir else ROOT / "prebuilt" / args.image
    bootloader = root / ("bootloader/bootloader.bin" if args.build_dir else "bootloader.bin")
    partition = root / ("partition_table/partition-table.bin" if args.build_dir
                        else "partition-table.bin")
    app = root / IMAGES[args.image]
    for p in (bootloader, partition, app):
        if not p.is_file():
            print(f"missing {p}", file=sys.stderr)
            return 1

    cmd = [
        sys.executable, "-m", "esptool", "--chip", "esp32c6",
        "--port", args.port, "--baud", "460800",
        "--before", "default_reset", "--after", "hard_reset",
        "write_flash", "-z",
        "--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", "2MB",
        "0x0", str(bootloader),
        "0xa000", str(partition),
        "0x20000", str(app),
    ]
    print("+", " ".join(cmd))
    return subprocess.call(cmd)


if __name__ == "__main__":
    sys.exit(main())
