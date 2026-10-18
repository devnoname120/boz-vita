#!/usr/bin/env python3
"""Inspect Marmalade .group.bin files from BOZ resources.

This is intentionally an inspector/carver, not a full Marmalade resource
decompiler. BOZ's .group.bin files are serialized CIwResGroup objects. Their
texture payloads are usually CIwTexture/CIwImage object data, not loose PNG/PVR
files, so a full texture exporter needs the Marmalade serializers or a runtime
dump hook. This script helps locate resource names and carve obvious embedded
standalone files when signatures are present.
"""

from __future__ import annotations

import argparse
import dataclasses
import os
import re
import struct
from pathlib import Path
from typing import Iterable


MARMALADE_BINARY_MAGIC = 0x3D


@dataclasses.dataclass(frozen=True)
class FoundString:
    offset: int
    encoding: str
    text: str


@dataclasses.dataclass(frozen=True)
class Blob:
    offset: int
    kind: str
    size: int | None


def iter_files(paths: Iterable[Path]) -> Iterable[Path]:
    for path in paths:
        if path.is_dir():
            yield from sorted(path.rglob("*.group.bin"))
            yield from sorted(
                p for p in path.rglob("*.bin") if not p.name.endswith(".group.bin")
            )
        elif path.is_file():
            yield path


def extract_ascii_strings(data: bytes, min_len: int) -> list[FoundString]:
    out: list[FoundString] = []
    start: int | None = None

    for i, value in enumerate(data):
        if 32 <= value <= 126:
            if start is None:
                start = i
        else:
            if start is not None and i - start >= min_len:
                out.append(
                    FoundString(start, "ascii", data[start:i].decode("ascii", "replace"))
                )
            start = None

    if start is not None and len(data) - start >= min_len:
        out.append(
            FoundString(start, "ascii", data[start:].decode("ascii", "replace"))
        )
    return out


def extract_utf16le_strings(data: bytes, min_len: int) -> list[FoundString]:
    out: list[FoundString] = []
    start: int | None = None
    chars: list[int] = []

    for i in range(0, len(data) - 1, 2):
        value = data[i] | (data[i + 1] << 8)
        if 32 <= value <= 126:
            if start is None:
                start = i
            chars.append(value)
        else:
            if start is not None and len(chars) >= min_len:
                out.append(
                    FoundString(start, "utf16le", "".join(chr(c) for c in chars))
                )
            start = None
            chars = []

    if start is not None and len(chars) >= min_len:
        out.append(FoundString(start, "utf16le", "".join(chr(c) for c in chars)))
    return out


def unique_strings(strings: Iterable[FoundString]) -> list[FoundString]:
    seen: set[tuple[str, str]] = set()
    out: list[FoundString] = []
    for item in sorted(strings, key=lambda s: (s.offset, s.encoding, s.text)):
        key = (item.encoding, item.text)
        if key in seen:
            continue
        seen.add(key)
        out.append(item)
    return out


def find_png_end(data: bytes, start: int) -> int | None:
    marker = b"IEND"
    pos = data.find(marker, start + 8)
    if pos < 0:
        return None
    return pos + 8


def find_jpeg_end(data: bytes, start: int) -> int | None:
    pos = data.find(b"\xff\xd9", start + 2)
    if pos < 0:
        return None
    return pos + 2


def find_gif_end(data: bytes, start: int) -> int | None:
    pos = data.find(b"\x3b", start + 13)
    if pos < 0:
        return None
    return pos + 1


def find_blobs(data: bytes) -> list[Blob]:
    signatures: list[tuple[str, bytes, str]] = [
        ("png", b"\x89PNG\r\n\x1a\n", "bounded"),
        ("jpg", b"\xff\xd8\xff", "bounded"),
        ("gif", b"GIF87a", "bounded"),
        ("gif", b"GIF89a", "bounded"),
        ("dds", b"DDS ", "header-size"),
        ("pvr3", b"PVR\x03", "unknown-size"),
        ("pvr3", b"\x03PVR", "unknown-size"),
        ("pvr2", b"PVR!", "unknown-size"),
        ("gzip", b"\x1f\x8b\x08", "unknown-size"),
        ("zip", b"PK\x03\x04", "unknown-size"),
    ]

    blobs: list[Blob] = []
    for kind, sig, mode in signatures:
        pos = 0
        while True:
            pos = data.find(sig, pos)
            if pos < 0:
                break

            size: int | None = None
            if kind == "png":
                end = find_png_end(data, pos)
                size = None if end is None else end - pos
            elif kind == "jpg":
                end = find_jpeg_end(data, pos)
                size = None if end is None else end - pos
            elif kind == "gif":
                end = find_gif_end(data, pos)
                size = None if end is None else end - pos
            elif kind == "dds" and pos + 20 <= len(data):
                # DDS has a 4-byte magic followed by a 124-byte header.
                header_size = struct.unpack_from("<I", data, pos + 4)[0]
                if header_size == 124:
                    size = 128

            blobs.append(Blob(pos, kind, size))
            pos += max(1, len(sig))

    return sorted(blobs, key=lambda b: (b.offset, b.kind))


def carve_blobs(data: bytes, blobs: Iterable[Blob], out_dir: Path, stem: str) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    counts: dict[str, int] = {}
    for blob in blobs:
        if blob.size is None:
            continue
        counts[blob.kind] = counts.get(blob.kind, 0) + 1
        name = f"{stem}_{blob.offset:08x}_{counts[blob.kind]:03d}.{blob.kind}"
        (out_dir / name).write_bytes(data[blob.offset : blob.offset + blob.size])


def looks_like_path(text: str) -> bool:
    lowered = text.lower()
    return (
        "/" in text
        or "\\" in text
        or lowered.endswith((".group", ".group.bin", ".png", ".pvr", ".bmp", ".tga", ".jpg", ".jpeg", ".swf.bin"))
    )


def print_file_report(
    path: Path,
    data: bytes,
    strings: list[FoundString],
    blobs: list[Blob],
    grep: re.Pattern[str] | None,
    max_strings: int,
) -> None:
    header = data[:4]
    magic = header[0] if header else None
    version = ".".join(str(b) for b in header[1:4]) if len(header) >= 4 else "?"
    print(f"\n{path}")
    print(f"  size: {len(data)}")
    if magic == MARMALADE_BINARY_MAGIC:
        print(f"  marmalade_binary_header: magic=0x{magic:02x} version={version}")
    else:
        print(f"  marmalade_binary_header: not detected")

    path_strings = [s for s in strings if looks_like_path(s.text)]
    interesting = strings
    if grep is not None:
        interesting = [s for s in strings if grep.search(s.text)]

    print(f"  strings: {len(strings)} unique ({len(path_strings)} path-like)")
    print(f"  obvious_embedded_blobs: {len(blobs)}")
    for blob in blobs[:40]:
        size = "unknown" if blob.size is None else str(blob.size)
        print(f"    blob 0x{blob.offset:08x} {blob.kind} size={size}")
    if len(blobs) > 40:
        print(f"    ... {len(blobs) - 40} more")

    if grep is None:
        show = path_strings[:max_strings]
        label = "path-like strings"
    else:
        show = interesting[:max_strings]
        label = f"strings matching /{grep.pattern}/"
    print(f"  {label}: {len(show)} shown")
    for item in show:
        print(f"    0x{item.offset:08x} {item.encoding} {item.text}")
    remaining = (len(path_strings) if grep is None else len(interesting)) - len(show)
    if remaining > 0:
        print(f"    ... {remaining} more")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path, help="group .bin files or directories")
    parser.add_argument("--grep", help="case-insensitive regex for strings to print")
    parser.add_argument("--min-string", type=int, default=4)
    parser.add_argument("--max-strings", type=int, default=80)
    parser.add_argument("--carve", type=Path, help="directory for carved obvious embedded blobs")
    args = parser.parse_args()

    grep = re.compile(args.grep, re.IGNORECASE) if args.grep else None
    files = list(iter_files(args.paths))
    if not files:
        print("No input files found.")
        return 1

    for path in files:
        data = path.read_bytes()
        strings = unique_strings(
            extract_ascii_strings(data, args.min_string)
            + extract_utf16le_strings(data, args.min_string)
        )
        blobs = find_blobs(data)
        print_file_report(path, data, strings, blobs, grep, args.max_strings)
        if args.carve:
            safe_stem = re.sub(r"[^A-Za-z0-9_.-]+", "_", path.stem)
            carve_blobs(data, blobs, args.carve / safe_stem, safe_stem)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
