#!/usr/bin/env python3
"""Statically extract CIwImage texture payloads from Marmalade .group.bin files.

BOZ's game resources are Marmalade CIwResGroup binaries. The group container is
complex, but CIwImage payloads have a compact, recognizable binary header:

    uint8  format
    uint16 flags
    uint16 width
    uint16 height
    uint16 pitch
    uint8  texels[pitch * height]
    uint8  palette[format-dependent size]

This tool scans for validated CIwImage headers, converts supported formats to
RGBA, and writes PNG files. It is intentionally static: it does not launch BOZ
or hook runtime GL calls.
"""

from __future__ import annotations

import argparse
import dataclasses
import enum
import json
import re
import struct
import zlib
from pathlib import Path
from typing import Iterable


class ImageFormat(enum.IntEnum):
    FORMAT_UNDEFINED = 0
    RGB_332 = 1
    BGR_332 = 2
    RGB_565 = 3
    BGR_565 = 4
    RGBA_4444 = 5
    ABGR_4444 = 6
    RGBA_5551 = 7
    ABGR_1555 = 8
    RGB_888 = 9
    BGR_888 = 10
    RGBA_6666 = 11
    ABGR_6666 = 12
    RGBA_8888 = 13
    ABGR_8888 = 14
    RGBA_AAA2 = 15
    ABGR_2AAA = 16
    PALETTE4_RGB_888 = 17
    PALETTE4_RGBA_8888 = 18
    PALETTE4_RGB_565 = 19
    PALETTE4_RGBA_4444 = 20
    PALETTE4_RGBA_5551 = 21
    PALETTE4_ABGR_1555 = 22
    PALETTE8_RGB_888 = 23
    PALETTE8_RGBA_8888 = 24
    PALETTE8_RGB_565 = 25
    PALETTE8_RGBA_4444 = 26
    PALETTE8_RGBA_5551 = 27
    PALETTE8_ABGR_1555 = 28
    PALETTE7_ABGR_1555 = 29
    PALETTE6_ABGR_1555 = 30
    PALETTE5_ABGR_1555 = 31
    PVRTC_2 = 32
    PVRTC_4 = 33
    ATITC = 34
    COMPRESSED = 35
    PALETTE4_ABGR_4444 = 36
    PALETTE8_ABGR_4444 = 37
    A_8 = 38
    ETC = 39
    ARGB_8888 = 40
    PALETTE4_ARGB_8888 = 41
    PALETTE8_ARGB_8888 = 42
    DXT3 = 43
    PALETTE4_BGR555 = 44
    PALETTE8_BGR555 = 45
    A5_PALETTE3_BGR_555 = 46
    A3_PALETTE5_BGR_555 = 47
    PALETTE4_BGR_565 = 48
    PALETTE4_ABGR_8888 = 49
    PALETTE8_BGR_565 = 50
    PALETTE8_ABGR_8888 = 51
    DXT1 = 52
    DXT5 = 53
    ETC2 = 54
    ETC2_A1 = 55
    EAC_R11 = 56
    EAC_RG11 = 57
    ASTC = 58
    DEPTH_16 = 59
    DEPTH_32 = 60

    def make_test_image(self, width: int, height: int, pitch: int, texels: bytes) -> "IwImage":
        return IwImage(
            source_name="<test>",
            header_offset=0,
            data_offset=9,
            format=self,
            flags=0,
            width=width,
            height=height,
            pitch=pitch,
            texels=texels,
            palette=b"",
            total_size=9 + len(texels),
            confidence="test",
            context="test",
        )


@dataclasses.dataclass(frozen=True)
class IwImage:
    source_name: str
    header_offset: int
    data_offset: int
    format: ImageFormat
    flags: int
    width: int
    height: int
    pitch: int
    texels: bytes
    palette: bytes
    total_size: int
    nearby_name: str = ""
    confidence: str = ""
    context: str = ""


@dataclasses.dataclass(frozen=True)
class FormatLayout:
    texel_bits: int
    palette_entries: int = 0
    palette_format: ImageFormat | None = None
    compressed: bool = False


FORMAT_LAYOUTS: dict[ImageFormat, FormatLayout] = {
    ImageFormat.RGB_332: FormatLayout(8),
    ImageFormat.BGR_332: FormatLayout(8),
    ImageFormat.RGB_565: FormatLayout(16),
    ImageFormat.BGR_565: FormatLayout(16),
    ImageFormat.RGBA_4444: FormatLayout(16),
    ImageFormat.ABGR_4444: FormatLayout(16),
    ImageFormat.RGBA_5551: FormatLayout(16),
    ImageFormat.ABGR_1555: FormatLayout(16),
    ImageFormat.RGB_888: FormatLayout(24),
    ImageFormat.BGR_888: FormatLayout(24),
    ImageFormat.RGBA_8888: FormatLayout(32),
    ImageFormat.ABGR_8888: FormatLayout(32),
    ImageFormat.ARGB_8888: FormatLayout(32),
    ImageFormat.A_8: FormatLayout(8),
    ImageFormat.PALETTE4_RGB_888: FormatLayout(4, 16, ImageFormat.RGB_888),
    ImageFormat.PALETTE4_RGBA_8888: FormatLayout(4, 16, ImageFormat.RGBA_8888),
    ImageFormat.PALETTE4_RGB_565: FormatLayout(4, 16, ImageFormat.RGB_565),
    ImageFormat.PALETTE4_RGBA_4444: FormatLayout(4, 16, ImageFormat.RGBA_4444),
    ImageFormat.PALETTE4_RGBA_5551: FormatLayout(4, 16, ImageFormat.RGBA_5551),
    ImageFormat.PALETTE4_ABGR_1555: FormatLayout(4, 16, ImageFormat.ABGR_1555),
    ImageFormat.PALETTE8_RGB_888: FormatLayout(8, 256, ImageFormat.RGB_888),
    ImageFormat.PALETTE8_RGBA_8888: FormatLayout(8, 256, ImageFormat.RGBA_8888),
    ImageFormat.PALETTE8_RGB_565: FormatLayout(8, 256, ImageFormat.RGB_565),
    ImageFormat.PALETTE8_RGBA_4444: FormatLayout(8, 256, ImageFormat.RGBA_4444),
    ImageFormat.PALETTE8_RGBA_5551: FormatLayout(8, 256, ImageFormat.RGBA_5551),
    ImageFormat.PALETTE8_ABGR_1555: FormatLayout(8, 256, ImageFormat.ABGR_1555),
    ImageFormat.PALETTE7_ABGR_1555: FormatLayout(8, 32, ImageFormat.ABGR_1555),
    ImageFormat.PALETTE6_ABGR_1555: FormatLayout(8, 64, ImageFormat.ABGR_1555),
    ImageFormat.PALETTE5_ABGR_1555: FormatLayout(8, 128, ImageFormat.ABGR_1555),
    ImageFormat.PALETTE4_ABGR_4444: FormatLayout(4, 16, ImageFormat.ABGR_4444),
    ImageFormat.PALETTE8_ABGR_4444: FormatLayout(8, 256, ImageFormat.ABGR_4444),
    ImageFormat.PALETTE4_ARGB_8888: FormatLayout(4, 16, ImageFormat.ARGB_8888),
    ImageFormat.PALETTE8_ARGB_8888: FormatLayout(8, 256, ImageFormat.ARGB_8888),
    ImageFormat.PALETTE4_BGR555: FormatLayout(4, 16, ImageFormat.PALETTE4_BGR555),
    ImageFormat.PALETTE8_BGR555: FormatLayout(8, 256, ImageFormat.PALETTE8_BGR555),
    ImageFormat.PALETTE4_BGR_565: FormatLayout(4, 16, ImageFormat.BGR_565),
    ImageFormat.PALETTE4_ABGR_8888: FormatLayout(4, 16, ImageFormat.ABGR_8888),
    ImageFormat.PALETTE8_BGR_565: FormatLayout(8, 256, ImageFormat.BGR_565),
    ImageFormat.PALETTE8_ABGR_8888: FormatLayout(8, 256, ImageFormat.ABGR_8888),
}

SUPPORTED_FORMAT_IDS = frozenset(int(fmt) for fmt in FORMAT_LAYOUTS)

# CIwImage::ImageFlags values that are serialized in the resource groups.
# The non-persistent ownership bits are still present in old/example groups.
VALID_IMAGE_FLAGS_MASK = (
    0x0001  # OWNS_TEXELS_F
    | 0x0002  # OWNS_PALETTE_F
    | 0x0004  # SERIALISE_NO_TEXELS_F
    | 0x0008  # CUBE_MAP_F
    | 0x0800  # USE_FIXED_BUFFER_F
    | 0x1000  # HAS_ALPHA_FROM_SOURCE_F
    | 0x2000  # NO_CONVERT_MAGENTA_F
    | 0x4000  # PAL_ZERO_IS_ALPHA_ZERO_F
    | 0x8000  # NO_CHROMA_KEY_F
)


def _expand_bits(value: int, bits: int) -> int:
    return (value * 255 + ((1 << bits) - 1) // 2) // ((1 << bits) - 1)


def _read_u16(data: bytes, offset: int) -> int:
    return struct.unpack_from("<H", data, offset)[0]


def _read_u32(data: bytes, offset: int) -> int:
    return struct.unpack_from("<I", data, offset)[0]


def _bytes_per_palette_entry(fmt: ImageFormat) -> int:
    if fmt in (ImageFormat.RGB_332, ImageFormat.BGR_332, ImageFormat.A_8):
        return 1
    if fmt in (
        ImageFormat.RGB_565,
        ImageFormat.BGR_565,
        ImageFormat.RGBA_4444,
        ImageFormat.ABGR_4444,
        ImageFormat.RGBA_5551,
        ImageFormat.ABGR_1555,
        ImageFormat.PALETTE4_BGR555,
        ImageFormat.PALETTE8_BGR555,
    ):
        return 2
    if fmt in (ImageFormat.RGB_888, ImageFormat.BGR_888):
        return 3
    if fmt in (
        ImageFormat.RGBA_8888,
        ImageFormat.ABGR_8888,
        ImageFormat.ARGB_8888,
    ):
        return 4
    raise ValueError(f"Unsupported palette entry format {fmt.name}")


def _row_bytes(fmt: ImageFormat, width: int) -> int:
    layout = FORMAT_LAYOUTS[fmt]
    return (width * layout.texel_bits + 7) // 8


def _palette_size(fmt: ImageFormat) -> int:
    layout = FORMAT_LAYOUTS[fmt]
    if not layout.palette_entries:
        return 0
    if layout.palette_format is None:
        raise ValueError(f"Missing palette format for {fmt.name}")
    return layout.palette_entries * _bytes_per_palette_entry(layout.palette_format)


def _looks_like_iw_image_header(
    data: bytes,
    offset: int,
    max_width: int,
    max_height: int,
    max_payload: int,
) -> tuple[ImageFormat, int, int, int, int, int, int] | None:
    if offset + 9 > len(data):
        return None

    fmt_id = data[offset]
    if fmt_id not in SUPPORTED_FORMAT_IDS:
        return None

    fmt = ImageFormat(fmt_id)
    layout = FORMAT_LAYOUTS.get(fmt)
    if layout is None or layout.compressed:
        return None

    flags = _read_u16(data, offset + 1)
    if flags & ~VALID_IMAGE_FLAGS_MASK:
        return None
    width = _read_u16(data, offset + 3)
    height = _read_u16(data, offset + 5)
    pitch = _read_u16(data, offset + 7)
    if width <= 0 or height <= 0 or width > max_width or height > max_height:
        return None

    expected_pitch = _row_bytes(fmt, width)
    # Marmalade-built groups in these resources use exact row pitch. Keeping this
    # strict is what prevents random binary data from becoming thousands of
    # false-positive images.
    if pitch != expected_pitch:
        return None

    texel_size = pitch * height
    palette_size = _palette_size(fmt)
    payload_size = texel_size + palette_size
    if payload_size <= 0 or payload_size > max_payload:
        return None

    total_size = 9 + payload_size
    if offset + total_size > len(data):
        return None

    return fmt, flags, width, height, pitch, texel_size, total_size


CIW_TEXTURE_CLASS_HASH = 0x3521F539


def _classify_iw_image_context(data: bytes, offset: int) -> tuple[str, str]:
    # Plain CIwTexture records from Marmalade SDK groups store the CIwTexture
    # class hash fourteen bytes before the embedded CIwImage header.
    if offset >= 14 and _read_u32(data, offset - 14) == CIW_TEXTURE_CLASS_HASH:
        return "high", "ciwtexture"

    # BOZ's optimized group records keep a small resource-record prefix before
    # CIwImage payloads. The exact surrounding object graph is larger, but this
    # marker separates the real records from incidental byte patterns that only
    # look like image headers.
    if offset >= 10 and data[offset - 10 : offset - 8] == b"\x0c\x43":
        return "high", "boz_texture_record"

    return "candidate", "header_scan"


def _extract_nearby_name(data: bytes, offset: int) -> str:
    window_start = max(0, offset - 512)
    window = data[window_start:offset]
    strings = re.findall(rb"[A-Za-z0-9_./:-]{4,}", window)
    if not strings:
        return ""
    text = strings[-1].decode("ascii", "replace")
    # Resource tables often have runs of adjacent NUL-terminated names. Use the
    # last one close to the image as a hint, not an identity guarantee.
    return text[-96:]


def find_iw_images(
    data: bytes,
    *,
    source_name: str = "",
    max_width: int = 4096,
    max_height: int = 4096,
    max_payload: int = 64 * 1024 * 1024,
    include_candidates: bool = False,
) -> list[IwImage]:
    candidates: list[IwImage] = []
    offset = 4 if data[:1] == b"\x3d" else 0
    while offset + 9 <= len(data):
        parsed = _looks_like_iw_image_header(data, offset, max_width, max_height, max_payload)
        if parsed is None:
            offset += 1
            continue

        fmt, flags, width, height, pitch, texel_size, total_size = parsed
        confidence, context = _classify_iw_image_context(data, offset)
        if confidence != "high" and not include_candidates:
            offset += 1
            continue

        data_offset = offset + 9
        palette_size = _palette_size(fmt)
        texels = data[data_offset : data_offset + texel_size]
        palette = data[data_offset + texel_size : data_offset + texel_size + palette_size]
        candidates.append(
            IwImage(
                source_name=source_name,
                header_offset=offset,
                data_offset=data_offset,
                format=fmt,
                flags=flags,
                width=width,
                height=height,
                pitch=pitch,
                texels=texels,
                palette=palette,
                total_size=total_size,
                nearby_name=_extract_nearby_name(data, offset),
                confidence=confidence,
                context=context,
            )
        )
        offset += total_size

    return candidates


def _decode_direct_pixel(fmt: ImageFormat, data: bytes, offset: int) -> tuple[int, int, int, int]:
    if fmt is ImageFormat.RGB_332:
        value = data[offset]
        return _expand_bits(value >> 5, 3), _expand_bits((value >> 2) & 7, 3), _expand_bits(value & 3, 2), 255
    if fmt is ImageFormat.BGR_332:
        value = data[offset]
        return _expand_bits(value & 3, 2), _expand_bits((value >> 2) & 7, 3), _expand_bits(value >> 5, 3), 255
    if fmt is ImageFormat.A_8:
        return 255, 255, 255, data[offset]
    if fmt is ImageFormat.RGB_565:
        value = _read_u16(data, offset)
        return _expand_bits((value >> 11) & 31, 5), _expand_bits((value >> 5) & 63, 6), _expand_bits(value & 31, 5), 255
    if fmt is ImageFormat.BGR_565:
        value = _read_u16(data, offset)
        return _expand_bits(value & 31, 5), _expand_bits((value >> 5) & 63, 6), _expand_bits((value >> 11) & 31, 5), 255
    if fmt is ImageFormat.RGBA_4444:
        value = _read_u16(data, offset)
        return _expand_bits((value >> 12) & 15, 4), _expand_bits((value >> 8) & 15, 4), _expand_bits((value >> 4) & 15, 4), _expand_bits(value & 15, 4)
    if fmt is ImageFormat.ABGR_4444:
        value = _read_u16(data, offset)
        return _expand_bits(value & 15, 4), _expand_bits((value >> 4) & 15, 4), _expand_bits((value >> 8) & 15, 4), _expand_bits((value >> 12) & 15, 4)
    if fmt is ImageFormat.RGBA_5551:
        value = _read_u16(data, offset)
        return _expand_bits((value >> 11) & 31, 5), _expand_bits((value >> 6) & 31, 5), _expand_bits((value >> 1) & 31, 5), 255 if value & 1 else 0
    if fmt is ImageFormat.ABGR_1555:
        value = _read_u16(data, offset)
        return _expand_bits(value & 31, 5), _expand_bits((value >> 5) & 31, 5), _expand_bits((value >> 10) & 31, 5), 255 if value & 0x8000 else 0
    if fmt is ImageFormat.PALETTE4_BGR555 or fmt is ImageFormat.PALETTE8_BGR555:
        value = _read_u16(data, offset)
        return _expand_bits(value & 31, 5), _expand_bits((value >> 5) & 31, 5), _expand_bits((value >> 10) & 31, 5), 255
    if fmt is ImageFormat.RGB_888:
        return data[offset], data[offset + 1], data[offset + 2], 255
    if fmt is ImageFormat.BGR_888:
        return data[offset + 2], data[offset + 1], data[offset], 255
    if fmt is ImageFormat.RGBA_8888:
        return data[offset], data[offset + 1], data[offset + 2], data[offset + 3]
    if fmt is ImageFormat.ABGR_8888:
        return data[offset + 3], data[offset + 2], data[offset + 1], data[offset]
    if fmt is ImageFormat.ARGB_8888:
        return data[offset + 1], data[offset + 2], data[offset + 3], data[offset]
    raise ValueError(f"Unsupported direct pixel format {fmt.name}")


def _decode_palette(fmt: ImageFormat, palette: bytes, count: int) -> list[tuple[int, int, int, int]]:
    entry_size = _bytes_per_palette_entry(fmt)
    colors: list[tuple[int, int, int, int]] = []
    for index in range(count):
        offset = index * entry_size
        colors.append(_decode_direct_pixel(fmt, palette, offset))
    return colors


def convert_iw_image_to_rgba(image: IwImage) -> bytes:
    layout = FORMAT_LAYOUTS[image.format]
    if layout.palette_entries:
        if layout.palette_format is None:
            raise ValueError(f"Missing palette format for {image.format.name}")
        palette = _decode_palette(layout.palette_format, image.palette, layout.palette_entries)
        out = bytearray(image.width * image.height * 4)
        dst = 0
        for y in range(image.height):
            row = image.texels[y * image.pitch : (y + 1) * image.pitch]
            if layout.texel_bits == 4:
                for x in range(image.width):
                    value = row[x // 2]
                    index = (value >> 4) if x % 2 == 0 else (value & 0x0F)
                    out[dst : dst + 4] = bytes(palette[index])
                    dst += 4
            else:
                for x in range(image.width):
                    index = row[x]
                    if index >= len(palette):
                        index = 0
                    out[dst : dst + 4] = bytes(palette[index])
                    dst += 4
        return bytes(out)

    bytes_per_pixel = FORMAT_LAYOUTS[image.format].texel_bits // 8
    out = bytearray(image.width * image.height * 4)
    dst = 0
    for y in range(image.height):
        row_base = y * image.pitch
        for x in range(image.width):
            out[dst : dst + 4] = bytes(
                _decode_direct_pixel(image.format, image.texels, row_base + x * bytes_per_pixel)
            )
            dst += 4
    return bytes(out)


def write_png_rgba(path: Path, width: int, height: int, rgba: bytes) -> None:
    def chunk(kind: bytes, payload: bytes) -> bytes:
        return (
            struct.pack(">I", len(payload))
            + kind
            + payload
            + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)
        )

    rows = bytearray()
    stride = width * 4
    for y in range(height):
        rows.append(0)
        rows.extend(rgba[y * stride : (y + 1) * stride])

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes(rows), 9))
        + chunk(b"IEND", b"")
    )


def iter_group_files(paths: Iterable[Path]) -> Iterable[Path]:
    for path in paths:
        if path.is_dir():
            yield from sorted(path.rglob("*.group.bin"))
        elif path.is_file():
            yield path


def safe_name(text: str) -> str:
    if not text:
        return ""
    text = text.replace("\\", "/").split("/")[-1]
    text = re.sub(r"[^A-Za-z0-9_.-]+", "_", text).strip("_")
    return text[:64]


def extract_textures(
    paths: Iterable[Path],
    out_dir: Path,
    *,
    include_candidates: bool = False,
) -> list[dict[str, object]]:
    manifest: list[dict[str, object]] = []
    for group_path in iter_group_files(paths):
        data = group_path.read_bytes()
        images = find_iw_images(
            data,
            source_name=str(group_path),
            include_candidates=include_candidates,
        )
        rel_stem = safe_name(group_path.stem) or "group"
        group_out = out_dir / rel_stem
        for index, image in enumerate(images):
            hint = safe_name(image.nearby_name)
            suffix = f"_{hint}" if hint else ""
            file_name = (
                f"{index:04d}_off_{image.header_offset:08x}_"
                f"{image.width}x{image.height}_{image.format.name}{suffix}.png"
            )
            png_path = group_out / file_name
            rgba = convert_iw_image_to_rgba(image)
            write_png_rgba(png_path, image.width, image.height, rgba)
            manifest.append(
                {
                    "source": str(group_path),
                    "png": str(png_path),
                    "index": index,
                    "header_offset": image.header_offset,
                    "data_offset": image.data_offset,
                    "format": image.format.name,
                    "flags": image.flags,
                    "width": image.width,
                    "height": image.height,
                    "pitch": image.pitch,
                    "texel_size": len(image.texels),
                    "palette_size": len(image.palette),
                    "nearby_name": image.nearby_name,
                    "confidence": image.confidence,
                    "context": image.context,
                }
            )
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", type=Path, help=".group.bin files or directories")
    parser.add_argument("-o", "--out", type=Path, default=Path("extracted-group-textures"))
    parser.add_argument("--list-only", action="store_true")
    parser.add_argument(
        "--include-candidates",
        action="store_true",
        help="also export raw header-scan candidates that lack a texture-record context",
    )
    args = parser.parse_args()

    if args.list_only:
        for group_path in iter_group_files(args.paths):
            images = find_iw_images(
                group_path.read_bytes(),
                source_name=str(group_path),
                include_candidates=args.include_candidates,
            )
            print(f"{group_path}: {len(images)} image(s)")
            for index, image in enumerate(images):
                hint = f" hint={image.nearby_name!r}" if image.nearby_name else ""
                print(
                    f"  {index:04d} off=0x{image.header_offset:08x} "
                    f"{image.width}x{image.height} pitch={image.pitch} "
                    f"fmt={image.format.name} flags=0x{image.flags:04x} "
                    f"context={image.context}{hint}"
                )
        return 0

    manifest = extract_textures(
        args.paths,
        args.out,
        include_candidates=args.include_candidates,
    )
    print(f"Extracted {len(manifest)} texture image(s) to {args.out}")
    print(f"Manifest: {args.out / 'manifest.json'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
