#!/usr/bin/env python3
"""Embed runtime assets/ and optional overlay/ directly into Linux ELF and macOS
Mach-O executables using the KTNH_ASSETS_V1 container read by
games/school-days/src/SchoolDaysEmbeddedAssets.cpp.

On macOS .app bundles (--format macos-app), this tool also:
  - optionally generates a multi-resolution Apple .icns icon at
    Contents/Resources/icon.icns from a PNG/ICO source,
  - removes redundant Contents/Resources/assets/ so assets/ is not exposed,
  - inserts KTNH_ASSETS_V1 inside __LINKEDIT right before LC_CODE_SIGNATURE,
  - updates Contents/_CodeSignature/CodeResources, and
  - regenerates a valid Apple ad-hoc LC_CODE_SIGNATURE (CodeDirectory v20400,
    SHA-256 page hashes) verifiable with `codesign --verify --deep --strict`.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import math
import plistlib
import shutil
import stat
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

PACK_MAGIC = b"KTNH_ASSETS_V1\x00\x00"
TRAILER_SIZE = 36

MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
LC_CODE_SIGNATURE = 0x1D

CSMAGIC_EMBEDDED_SIGNATURE = 0xFADE0CC0
CSMAGIC_CODEDIRECTORY = 0xFADE0C02
CSMAGIC_REQUIREMENTS = 0xFADE0C01
CSMAGIC_BLOBWRAPPER = 0xFADE0B01

CSSLOT_CODEDIRECTORY = 0x0
CSSLOT_REQUIREMENTS = 0x2
CSSLOT_SIGNATURESLOT = 0x10000

CS_ADHOC = 0x00000002
CS_EXECSEG_MAIN_BINARY = 0x1
PAGE_SIZE = 4096
PAGE_SHIFT = 12


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def collect_entries(
    assets_dir: Path,
    overlay_dir: Path | None = None,
    extra_files: list[tuple[str, bytes]] | None = None,
    exclude_names: set[str] | None = None,
) -> list[tuple[str, bytes]]:
    exclude = {x.lower() for x in (exclude_names or set())}
    entries: dict[str, bytes] = {}
    if not assets_dir.is_dir():
        raise ValueError(f"Assets directory not found: {assets_dir}")
    for path in sorted(assets_dir.rglob("*"), key=lambda p: p.relative_to(assets_dir).as_posix()):
        if not path.is_file():
            continue
        if path.is_symlink():
            raise ValueError(f"Symlink not allowed in embedded assets: {path}")
        rel = path.relative_to(assets_dir).as_posix()
        if rel.lower() in exclude:
            continue
        entries[rel] = path.read_bytes()

    if overlay_dir is not None:
        if not overlay_dir.is_dir():
            raise ValueError(f"Overlay directory not found: {overlay_dir}")
        for path in sorted(overlay_dir.rglob("*"), key=lambda p: p.relative_to(overlay_dir).as_posix()):
            if not path.is_file():
                continue
            if path.is_symlink():
                raise ValueError(f"Symlink not allowed in embedded overlay: {path}")
            rel = "overlay/" + path.relative_to(overlay_dir).as_posix()
            entries[rel] = path.read_bytes()

    for logical, data in extra_files or []:
        norm = logical.replace("\\", "/").lstrip("/")
        entries[norm] = data

    if not entries:
        raise ValueError("Refusing to create empty KTNH_ASSETS_V1 pack")
    return sorted(entries.items(), key=lambda kv: kv[0])


def build_pack_blob(entries: list[tuple[str, bytes]]) -> bytes:
    chunks: list[bytes] = []
    for logical, raw in entries:
        if not logical or "\\" in logical or ":" in logical or logical.startswith("/"):
            raise ValueError(f"Invalid logical path: {logical}")
        parts = logical.split("/")
        if any(p in ("", ".", "..") for p in parts):
            raise ValueError(f"Unsafe logical path: {logical}")
        if not raw:
            raise ValueError(f"Empty file not supported in embedded pack: {logical}")
        path_bytes = logical.encode("utf-8")
        comp = zlib.compress(raw, level=9)
        chunks.append(struct.pack("<IQQ", len(path_bytes), len(raw), len(comp)))
        chunks.append(path_bytes)
        chunks.append(comp)
    payload = b"".join(chunks)
    payload_crc = zlib.crc32(payload) & 0xFFFFFFFF
    header16 = struct.pack("<IIQ", len(entries), payload_crc, len(payload))
    header_crc = zlib.crc32(header16) & 0xFFFFFFFF
    trailer = header16 + struct.pack("<I", header_crc) + PACK_MAGIC
    assert len(trailer) == TRAILER_SIZE
    return payload + trailer


def parse_pack_at_end(blob: bytes, end_offset: int) -> list[tuple[str, int, int]]:
    if end_offset < TRAILER_SIZE:
        raise ValueError("File smaller than KTNH_ASSETS_V1 trailer")
    trailer = blob[end_offset - TRAILER_SIZE : end_offset]
    if trailer[20:36] != PACK_MAGIC:
        raise ValueError("KTNH_ASSETS_V1 magic not found")
    entry_count, expected_payload_crc, payload_bytes, expected_header_crc = struct.unpack(
        "<IIQI", trailer[:20]
    )
    if (zlib.crc32(trailer[:16]) & 0xFFFFFFFF) != expected_header_crc:
        raise ValueError("Trailer CRC32 mismatch")
    start = end_offset - TRAILER_SIZE - payload_bytes
    if start < 0:
        raise ValueError("Payload bounds out of range")
    payload = blob[start : end_offset - TRAILER_SIZE]
    if (zlib.crc32(payload) & 0xFFFFFFFF) != expected_payload_crc:
        raise ValueError("Payload CRC32 mismatch")
    cursor = 0
    out: list[tuple[str, int, int]] = []
    for _ in range(entry_count):
        path_len, raw_size, comp_size = struct.unpack_from("<IQQ", payload, cursor)
        cursor += 20
        logical = payload[cursor : cursor + path_len].decode("utf-8")
        cursor += path_len
        comp = payload[cursor : cursor + comp_size]
        cursor += comp_size
        raw = zlib.decompress(comp)
        if len(raw) != raw_size:
            raise ValueError(f"Decompressed size mismatch for {logical}")
        out.append((logical, raw_size, comp_size))
    if cursor != len(payload):
        raise ValueError("Trailing bytes in payload")
    return out


def strip_existing_trailer_if_present(data: bytes) -> bytes:
    if len(data) >= TRAILER_SIZE and data[-16:] == PACK_MAGIC:
        _, _, payload_bytes, _ = struct.unpack("<IIQI", data[-TRAILER_SIZE : -16])
        cut = len(data) - TRAILER_SIZE - payload_bytes
        if cut > 0:
            return data[:cut]
    return data


def embed_into_elf(elf_path: Path, pack_blob: bytes) -> None:
    raw = elf_path.read_bytes()
    if not raw.startswith(b"\x7fELF"):
        raise ValueError(f"Not an ELF executable: {elf_path}")
    base = strip_existing_trailer_if_present(raw)
    elf_path.write_bytes(base + pack_blob)
    mode = elf_path.stat().st_mode
    try:
        elf_path.chmod(mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    except OSError:
        pass


def build_icns_from_image(source_path: Path) -> bytes:
    """Create a valid multi-resolution Apple .icns container from PNG or ICO."""
    # Standard PNG-backed Apple ICNS chunk types (macOS 10.7+ / macOS 15 native).
    icns_types = [
        (b"ic11", 32),    # 16x16@2x
        (b"ic12", 64),    # 32x32@2x
        (b"ic07", 128),   # 128x128
        (b"ic13", 256),   # 128x128@2x
        (b"ic08", 256),   # 256x256
        (b"ic14", 512),   # 256x256@2x
        (b"ic09", 512),   # 512x512
        (b"ic10", 1024),  # 512x512@2x
    ]
    png_cache: dict[int, bytes] = {}
    try:
        from PIL import Image

        raw = source_path.read_bytes()
        with Image.open(io.BytesIO(raw)) as opened:
            img = opened.convert("RGBA")
        resampling = getattr(Image, "Resampling", Image)
        for _, size in icns_types:
            if size not in png_cache:
                resized = img.resize((size, size), resampling.LANCZOS)
                buf = io.BytesIO()
                resized.save(buf, format="PNG", optimize=True)
                png_cache[size] = buf.getvalue()
    except ImportError:
        # Built-in macOS sips fallback when Pillow is not installed (e.g. CI).
        with tempfile.TemporaryDirectory() as tmp:
            base_png = Path(tmp) / "base.png"
            subprocess.run(
                ["sips", "-s", "format", "png", str(source_path), "--out", str(base_png)],
                check=True,
                capture_output=True,
            )
            for _, size in icns_types:
                if size not in png_cache:
                    out_png = Path(tmp) / f"icon_{size}.png"
                    subprocess.run(
                        ["sips", "-z", str(size), str(size), str(base_png), "--out", str(out_png)],
                        check=True,
                        capture_output=True,
                    )
                    png_cache[size] = out_png.read_bytes()

    chunks = [
        ostype + struct.pack(">I", 8 + len(png_cache[size])) + png_cache[size]
        for ostype, size in icns_types
    ]
    body = b"".join(chunks)
    return b"icns" + struct.pack(">I", 8 + len(body)) + body


def parse_macho64_layout(data: bytes) -> dict[str, int]:
    if len(data) < 32:
        raise ValueError("Mach-O file too small")
    magic, cputype, _, _, ncmds, _, _, _ = struct.unpack_from("<IIIIIIII", data, 0)
    if magic != MH_MAGIC_64:
        raise ValueError(f"Expected 64-bit little-endian Mach-O (0xfeedfacf), got {hex(magic)}")
    info: dict[str, int] = {
        "cputype": cputype,
        "ncmds": ncmds,
        "text_fileoff": 0,
        "text_filesize": 0,
        "linkedit_cmd_off": -1,
        "linkedit_fileoff": 0,
        "linkedit_filesize": 0,
        "codesig_cmd_off": -1,
        "codesig_dataoff": 0,
        "codesig_datasize": 0,
    }
    off = 32
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == LC_SEGMENT_64:
            segname = data[off + 8 : off + 24].split(b"\x00", 1)[0].decode("ascii", "ignore")
            _, _, fileoff, filesize = struct.unpack_from("<QQQQ", data, off + 24)
            if segname == "__TEXT":
                info["text_fileoff"] = fileoff
                info["text_filesize"] = filesize
            elif segname == "__LINKEDIT":
                info["linkedit_cmd_off"] = off
                info["linkedit_fileoff"] = fileoff
                info["linkedit_filesize"] = filesize
        elif cmd == LC_CODE_SIGNATURE:
            dataoff, datasize = struct.unpack_from("<II", data, off + 8)
            info["codesig_cmd_off"] = off
            info["codesig_dataoff"] = dataoff
            info["codesig_datasize"] = datasize
        off += cmdsize
    if info["linkedit_cmd_off"] < 0:
        raise ValueError("Mach-O missing __LINKEDIT segment")
    if info["codesig_cmd_off"] < 0:
        raise ValueError("Mach-O missing LC_CODE_SIGNATURE load command")
    return info


def build_adhoc_superblob(
    code_bytes: bytes,
    identifier: str,
    exec_seg_base: int,
    exec_seg_limit: int,
    info_plist_bytes: bytes | None = None,
    code_resources_bytes: bytes | None = None,
) -> bytes:
    """Build an Apple-spec ad-hoc CS_SuperBlob (CodeDirectory v20400, SHA-256)."""
    code_limit = len(code_bytes)
    n_code_slots = math.ceil(code_limit / PAGE_SIZE)

    req_blob = struct.pack(">III", CSMAGIC_REQUIREMENTS, 12, 0)
    sig_blob = struct.pack(">II", CSMAGIC_BLOBWRAPPER, 8)
    req_hash = hashlib.sha256(req_blob).digest()

    if info_plist_bytes is not None and code_resources_bytes is not None:
        n_special_slots = 3
        special_hashes = (
            hashlib.sha256(code_resources_bytes).digest()
            + req_hash
            + hashlib.sha256(info_plist_bytes).digest()
        )
    else:
        n_special_slots = 2
        special_hashes = req_hash + (b"\x00" * 32)

    ident_bytes = identifier.encode("utf-8") + b"\x00"
    ident_offset = 88  # Fixed size of CodeDirectory v20400 header
    hash_offset = ident_offset + len(ident_bytes) + n_special_slots * 32

    code_hashes = bytearray(n_code_slots * 32)
    for i in range(n_code_slots):
        page = code_bytes[i * PAGE_SIZE : min((i + 1) * PAGE_SIZE, code_limit)]
        code_hashes[i * 32 : (i + 1) * 32] = hashlib.sha256(page).digest()

    cd_len = hash_offset + len(code_hashes)
    cd_header = struct.pack(
        ">IIIIIIIIIBBBBIIIIQQQQ",
        CSMAGIC_CODEDIRECTORY,
        cd_len,
        0x20400,
        CS_ADHOC,
        hash_offset,
        ident_offset,
        n_special_slots,
        n_code_slots,
        code_limit,
        32,         # hashSize (SHA-256)
        2,          # hashType (CS_HASHTYPE_SHA256)
        0,          # platform
        PAGE_SHIFT, # pageSize (2^12 = 4096)
        0,          # spare2
        0,          # scatterOffset
        0,          # teamOffset
        0,          # spare3
        0,          # codeLimit64
        exec_seg_base,
        exec_seg_limit,
        CS_EXECSEG_MAIN_BINARY,
    )
    assert len(cd_header) == 88
    cd_blob = cd_header + ident_bytes + special_hashes + bytes(code_hashes)
    assert len(cd_blob) == cd_len

    # SuperBlob header: 12 bytes + 3 * 8 bytes = 36 bytes
    off0 = 36
    off1 = off0 + len(cd_blob)
    off2 = off1 + len(req_blob)
    total_len = off2 + len(sig_blob)
    superblob = (
        struct.pack(">III", CSMAGIC_EMBEDDED_SIGNATURE, total_len, 3)
        + struct.pack(">II", CSSLOT_CODEDIRECTORY, off0)
        + struct.pack(">II", CSSLOT_REQUIREMENTS, off1)
        + struct.pack(">II", CSSLOT_SIGNATURESLOT, off2)
        + cd_blob
        + req_blob
        + sig_blob
    )
    assert len(superblob) == total_len
    return superblob


def embed_into_macho64(
    macho_path: Path,
    pack_blob: bytes,
    identifier: str,
    info_plist_bytes: bytes | None = None,
    code_resources_bytes: bytes | None = None,
) -> None:
    raw = macho_path.read_bytes()
    layout = parse_macho64_layout(raw)

    # Cut right before existing LC_CODE_SIGNATURE (and strip any prior pack).
    base = strip_existing_trailer_if_present(raw[: layout["codesig_dataoff"]])

    # Pad BEFORE pack_blob so that (len(base) + pre_pad + len(pack_blob)) is
    # 16-byte aligned; then new_dataoff points to the EXACT end of pack_blob!
    new_dataoff = align_up(len(base) + len(pack_blob), 16)
    pre_pad = new_dataoff - len(base) - len(pack_blob)
    code_buf = bytearray(base + (b"\x00" * pre_pad) + pack_blob)
    assert len(code_buf) == new_dataoff

    # First pass to compute exact aligned signature size.
    dummy_sig = build_adhoc_superblob(
        bytes(code_buf),
        identifier,
        layout["text_fileoff"],
        layout["text_filesize"],
        info_plist_bytes,
        code_resources_bytes,
    )
    new_datasize = align_up(len(dummy_sig), 16)
    new_total_size = new_dataoff + new_datasize
    new_linkedit_filesize = new_total_size - layout["linkedit_fileoff"]
    # Apple Silicon requires 16 KiB page-aligned vmsize (safe on x86_64 too).
    new_linkedit_vmsize = align_up(new_linkedit_filesize, 0x4000)

    # Patch LC_SEGMENT_64(__LINKEDIT) and LC_CODE_SIGNATURE in page 0 BEFORE
    # computing the final page SHA-256 hashes!
    le_off = layout["linkedit_cmd_off"]
    struct.pack_into("<Q", code_buf, le_off + 32, new_linkedit_vmsize)
    struct.pack_into("<Q", code_buf, le_off + 48, new_linkedit_filesize)
    cs_off = layout["codesig_cmd_off"]
    struct.pack_into("<II", code_buf, cs_off + 8, new_dataoff, new_datasize)

    final_sig = build_adhoc_superblob(
        bytes(code_buf),
        identifier,
        layout["text_fileoff"],
        layout["text_filesize"],
        info_plist_bytes,
        code_resources_bytes,
    )
    assert len(final_sig) == len(dummy_sig)
    sig_pad = new_datasize - len(final_sig)
    macho_path.write_bytes(bytes(code_buf) + final_sig + (b"\x00" * sig_pad))
    mode = macho_path.stat().st_mode
    try:
        macho_path.chmod(mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    except OSError:
        pass


def update_macos_code_resources(app_dir: Path) -> bytes:
    """Update Contents/_CodeSignature/CodeResources preserving Frameworks seals
    while resealing Contents/Resources/ after removing Resources/assets/ and
    replacing Resources/icon.icns."""
    contents = app_dir / "Contents"
    cr_path = contents / "_CodeSignature" / "CodeResources"
    if not cr_path.is_file():
        raise ValueError(f"Missing existing CodeResources in {app_dir}")
    cr = plistlib.loads(cr_path.read_bytes())

    # Preserve existing Frameworks/ (and any other non-Resources) entries intact.
    files = {
        k: v
        for k, v in cr.get("files", {}).items()
        if not k.startswith("Resources/")
    }
    files2 = {
        k: v
        for k, v in cr.get("files2", {}).items()
        if not k.startswith("Resources/")
    }

    resources_dir = contents / "Resources"
    if resources_dir.is_dir():
        for path in sorted(resources_dir.rglob("*")):
            if not path.is_file() or path.is_symlink():
                continue
            rel = path.relative_to(contents).as_posix()
            data = path.read_bytes()
            h1 = hashlib.sha1(data).digest()
            h2 = hashlib.sha256(data).digest()
            files[rel] = h1
            files2[rel] = {"hash": h1, "hash2": h2}

    cr["files"] = dict(sorted(files.items()))
    cr["files2"] = dict(sorted(files2.items()))
    xml_bytes = plistlib.dumps(cr, fmt=plistlib.FMT_XML, sort_keys=True)
    cr_path.write_bytes(xml_bytes)
    return xml_bytes


def embed_into_macos_app(
    app_dir: Path,
    pack_blob: bytes,
    icon_source: Path | None = None,
) -> None:
    contents = app_dir / "Contents"
    info_plist_path = contents / "Info.plist"
    if not info_plist_path.is_file():
        raise ValueError(f"Not a valid macOS .app bundle: {app_dir}")
    info_bytes = info_plist_path.read_bytes()
    info = plistlib.loads(info_bytes)
    exe_name = info.get("CFBundleExecutable", "SchoolDays")
    bundle_id = info.get("CFBundleIdentifier", "me.hirameki.kotonoha.schooldays")
    exe_path = contents / "MacOS" / exe_name
    if not exe_path.is_file():
        raise ValueError(f"Executable missing inside .app: {exe_path}")

    resources_dir = contents / "Resources"
    # Remove exposed/redundant Resources/assets/ because assets/ now live inside
    # the Mach-O executable itself.
    res_assets = resources_dir / "assets"
    if res_assets.exists():
        shutil.rmtree(res_assets)

    if icon_source is not None:
        icns_bytes = build_icns_from_image(icon_source)
        icon_name = info.get("CFBundleIconFile", "icon.icns")
        if not icon_name.endswith(".icns"):
            icon_name += ".icns"
        resources_dir.mkdir(parents=True, exist_ok=True)
        (resources_dir / icon_name).write_bytes(icns_bytes)

    cr_bytes = update_macos_code_resources(app_dir)
    embed_into_macho64(
        exe_path,
        pack_blob,
        identifier=bundle_id,
        info_plist_bytes=info_bytes,
        code_resources_bytes=cr_bytes,
    )


def inspect_target(target: Path) -> None:
    if target.is_dir() and (target / "Contents" / "Info.plist").is_file():
        info = plistlib.loads((target / "Contents" / "Info.plist").read_bytes())
        exe = target / "Contents" / "MacOS" / info.get("CFBundleExecutable", "SchoolDays")
        data = exe.read_bytes()
        layout = parse_macho64_layout(data)
        entries = parse_pack_at_end(data, layout["codesig_dataoff"])
    else:
        data = target.read_bytes()
        if data[:4] == b"\xcf\xfa\xed\xfe":
            layout = parse_macho64_layout(data)
            entries = parse_pack_at_end(data, layout["codesig_dataoff"])
        else:
            entries = parse_pack_at_end(data, len(data))
    total_raw = sum(r for _, r, _ in entries)
    total_comp = sum(c for _, _, c in entries)
    print(
        f"OK KTNH_ASSETS_V1 in {target}: {len(entries)} entries, "
        f"raw={total_raw:,} B, compressed={total_comp:,} B"
    )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--format",
        choices=("elf", "macho", "macos-app", "inspect"),
        required=True,
    )
    parser.add_argument("--target", type=Path, required=True)
    parser.add_argument("--assets", type=Path)
    parser.add_argument("--overlay", type=Path)
    parser.add_argument("--icon-source", type=Path)
    parser.add_argument("--window-icon-png", type=Path)
    parser.add_argument("--identifier", default="me.hirameki.kotonoha.schooldays")
    parser.add_argument("--exclude", action="append", default=[])
    args = parser.parse_args()

    if args.format == "inspect":
        inspect_target(args.target)
        return

    if not args.assets:
        raise SystemExit("--assets is required for embedding")
    extra: list[tuple[str, bytes]] = []
    if args.window_icon_png:
        extra.append(("SchoolDays.png", args.window_icon_png.read_bytes()))
    entries = collect_entries(
        args.assets,
        overlay_dir=args.overlay,
        extra_files=extra,
        exclude_names=set(args.exclude),
    )
    pack_blob = build_pack_blob(entries)

    if args.format == "elf":
        embed_into_elf(args.target, pack_blob)
    elif args.format == "macho":
        embed_into_macho64(args.target, pack_blob, identifier=args.identifier)
    elif args.format == "macos-app":
        embed_into_macos_app(args.target, pack_blob, icon_source=args.icon_source)

    inspect_target(args.target)


if __name__ == "__main__":
    main()
