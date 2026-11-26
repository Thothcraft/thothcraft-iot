#!/usr/bin/env python3
"""Flash a sysbuild dfu_application.zip to a CV1/Omi pendant over BLE SMP.

Uploads each image listed in the zip's manifest.json via mcuboot's SMP
(image_management UPLOAD), marks them pending, then resets — mcuboot swaps
them in on boot.

    python tools/cv1_dfu.py --address C2:1D:AF:39:0D:14 \
        --dfu v2.9.0/build/dfu_application.zip
"""
from __future__ import annotations

import argparse
import asyncio
import hashlib
import json
import sys
import zipfile

import bleak
from smpclient import SMPClient
from smpclient.requests.image_management import (
    ImageStatesRead, ImageStatesWrite, ImageUploadWrite)
from smpclient.requests.os_management import ResetWrite
from smpclient.transport.ble import SMPBLETransport

CHUNK = 400  # SMP request payload per write — conservative for default MTU


async def upload(client: SMPClient, image_index: int, data: bytes) -> None:
    sha = hashlib.sha256(data).digest()
    off = 0
    while off < len(data):
        chunk = data[off:off + CHUNK]
        req = ImageUploadWrite(
            off=off, data=chunk,
            image=image_index if off == 0 else None,
            len=len(data) if off == 0 else None,
            sha=sha if off == 0 else None)
        rep = await client.request(req, timeout_s=30)
        if rep.off is not None and rep.off != off + len(chunk):
            raise RuntimeError(
                f"image {image_index}: device has off={rep.off}, "
                f"sent off+{len(chunk)}={off + len(chunk)}")
        off += len(chunk)
        if off % (CHUNK * 50) < CHUNK:
            print(f"  image {image_index}: {off}/{len(data)}", flush=True)


async def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--address", required=True)
    ap.add_argument("--dfu", required=True, help="dfu_application.zip")
    args = ap.parse_args()

    with zipfile.ZipFile(args.dfu) as zf:
        manifest = json.loads(zf.read("manifest.json"))
        images = [(int(f["image_index"]), zf.read(f["file"]))
                  for f in manifest["files"]]
    print(f"{[f'image {i}: {len(d)}B' for i, d in images]} -> {args.address}")

    transport = SMPBLETransport()
    client = SMPClient(transport, args.address, timeout_s=10.0)
    async with client:
        try:
            states = await client.request(ImageStatesRead(), timeout_s=10)
            print("current images:", getattr(states, "images", states))
        except Exception as exc:
            print("image state read skipped:", exc)

        for idx, data in images:
            print(f"uploading image {idx} ({len(data)} bytes)...")
            await upload(client, idx, data)
            print(f"image {idx} uploaded")

        # mark every uploaded image pending (test) so mcuboot swaps on reset
        for idx, data in images:
            sha = hashlib.sha256(data).digest()
            try:
                await client.request(
                    ImageStatesWrite(hash=sha, confirm=False), timeout_s=10)
            except Exception as exc:
                print(f"mark pending image {idx}: {exc}")

        print("resetting — mcuboot will swap the images on boot")
        try:
            await client.request(ResetWrite(), timeout_s=5)
        except Exception:
            pass  # device drops the link on reset — expected
    return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
