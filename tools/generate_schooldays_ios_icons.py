#!/usr/bin/env python3
"""Convert an approved School Days icon (.png or .ico) into iOS AppIcon PNGs.

Preserves the exact artwork without redesigning it. Supports both PNG inputs
(such as the extracted retail SchoolDays.png) and ICO inputs containing either
PNG or 32bpp BI_RGB DIB entries (such as retail SchoolDays.ico or repo
assets/SchoolDays.ico). Uses Pillow when available, or macOS sips as fallback.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

IOS_ICON_SIZES = {
    "KotonohaIcon76.png": 76,
    "KotonohaIcon120.png": 120,
    "KotonohaIcon152.png": 152,
    "KotonohaIcon167.png": 167,
    "KotonohaIcon180.png": 180,
    "KotonohaIcon1024.png": 1024,
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def encode_rgba_png(width: int, height: int, rgba: bytes) -> bytes:
    """Minimal pure-Python RGBA PNG encoder for DIB-in-ICO extraction."""
    def chunk(tag: bytes, payload: bytes) -> bytes:
        body = tag + payload
        return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    rows = bytearray()
    stride = width * 4
    for y in range(height):
        rows.append(0)
        rows.extend(rgba[y * stride : (y + 1) * stride])
    idat = zlib.compress(bytes(rows), 9)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def extract_best_png_from_source(source: Path) -> bytes:
    raw = source.read_bytes()
    if raw[:8] == b"\x89PNG\r\n\x1a\n":
        return raw
    if len(raw) >= 22 and raw[:4] == b"\x00\x00\x01\x00":
        count = struct.unpack_from("<H", raw, 4)[0]
        best = None
        for i in range(count):
            off_entry = 6 + i * 16
            if off_entry + 16 > len(raw):
                break
            w, h, _, _, _, _, length, offset = struct.unpack_from("<BBBBHHII", raw, off_entry)
            w = w or 256
            h = h or 256
            if offset + length > len(raw) or length < 8:
                continue
            dim = max(w, h)
            if best is None or dim >= best[0]:
                best = (dim, raw[offset : offset + length])
        if best is None:
            raise ValueError(f"No valid icon entry found in ICO: {source}")
        payload = best[1]
        if payload[:8] == b"\x89PNG\r\n\x1a\n":
            return payload
        # 32bpp uncompressed BI_RGB DIB
        if len(payload) >= 40:
            hdr_size, width, height_double, _, bpp, compression = struct.unpack_from("<IiiHHI", payload, 0)
            height = abs(height_double) // 2
            if hdr_size >= 40 and compression == 0 and bpp == 32 and width > 0 and height > 0:
                pixel_bytes = width * height * 4
                if hdr_size + pixel_bytes <= len(payload):
                    pixels = payload[hdr_size : hdr_size + pixel_bytes]
                    rgba = bytearray(pixel_bytes)
                    for y in range(height):
                        src_y = (height - 1 - y) if height_double > 0 else y
                        for x in range(width):
                            si = (src_y * width + x) * 4
                            di = (y * width + x) * 4
                            rgba[di + 0] = pixels[si + 2]
                            rgba[di + 1] = pixels[si + 1]
                            rgba[di + 2] = pixels[si + 0]
                            rgba[di + 3] = pixels[si + 3]
                    return encode_rgba_png(width, height, bytes(rgba))
        raise ValueError(f"Unsupported ICO image encoding in: {source}")
    raise ValueError(f"Unsupported icon source format (expected PNG or ICO): {source}")


def resize_with_pillow(base_png: bytes, out_dir: Path) -> dict[str, str]:
    from PIL import Image

    hashes: dict[str, str] = {}
    with Image.open(io.BytesIO(base_png)) as img:
        rgba = img.convert("RGBA")
        # iOS AppIcons must be opaque; flatten any corner alpha onto white
        # without altering visible foreground artwork pixels.
        bg = Image.new("RGBA", rgba.size, (255, 255, 255, 255))
        flat = Image.alpha_composite(bg, rgba).convert("RGB")
        resample = Image.Resampling.LANCZOS if hasattr(Image, "Resampling") else Image.LANCZOS
        for filename, size in IOS_ICON_SIZES.items():
            resized = flat.resize((size, size), resample)
            dest = out_dir / filename
            resized.save(dest, format="PNG", optimize=True)
            hashes[filename] = sha256_bytes(dest.read_bytes())
    return hashes


def resize_with_sips(base_png: bytes, out_dir: Path) -> dict[str, str]:
    sips = shutil.which("sips")
    if not sips:
        raise RuntimeError("Neither Pillow (PIL) nor macOS sips is available to generate iOS icons")
    hashes: dict[str, str] = {}
    with tempfile.TemporaryDirectory() as tmp:
        src_png = Path(tmp) / "source.png"
        src_png.write_bytes(base_png)
        for filename, size in IOS_ICON_SIZES.items():
            dest = out_dir / filename
            subprocess.run(
                [sips, "-z", str(size), str(size), "-s", "format", "png", str(src_png), "--out", str(dest)],
                check=True,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
            )
            hashes[filename] = sha256_bytes(dest.read_bytes())
    return hashes


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True, help="Approved PNG or ICO icon source")
    parser.add_argument("--out", type=Path, required=True, help="Output directory for KotonohaIcon*.png")
    parser.add_argument("--manifest", type=Path, help="Optional JSON manifest path recording source/output SHA-256")
    args = parser.parse_args()

    if not args.source.is_file():
        print(f"error: Icon source not found: {args.source}", file=sys.stderr)
        return 1

    args.out.mkdir(parents=True, exist_ok=True)
    source_sha = sha256_bytes(args.source.read_bytes())
    base_png = extract_best_png_from_source(args.source)
    try:
        hashes = resize_with_pillow(base_png, args.out)
        backend = "pillow"
    except ImportError:
        hashes = resize_with_sips(base_png, args.out)
        backend = "sips"

    if args.manifest:
        args.manifest.parent.mkdir(parents=True, exist_ok=True)
        args.manifest.write_text(
            json.dumps(
                {
                    "source": args.source.name,
                    "source_sha256": source_sha,
                    "extracted_png_sha256": sha256_bytes(base_png),
                    "backend": backend,
                    "outputs": hashes,
                },
                indent=2,
            )
            + "\n",
            encoding="utf-8",
        )
    print(f"[SchoolDays/iOSIcon] Generated {len(hashes)} icons from {args.source.name} ({backend})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
