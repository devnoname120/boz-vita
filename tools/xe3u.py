from __future__ import annotations

import lzma
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import ClassVar
import argparse


@dataclass(frozen=True)
class Xe3uHeader:
    magic: bytes
    version: int
    flags: int
    arch: int
    fixup_offset: int
    fixup_size: int
    code_offset: int
    code_file_size: int
    code_mem_size: int
    sig_offset: int
    sig_size: int
    entry_offset: int
    config_offset: int
    config_size: int
    base_addr: int
    extra_offset: int


@dataclass(frozen=True)
class Xe3uExternalFixup:
    offset: int
    symbol_index: int
    symbol: str


@dataclass(frozen=True)
class ImportManifestEntry:
    symbol: str
    subsystem: str
    handler_name: str


@dataclass(frozen=True)
class ImportManifest:
    entries: list[ImportManifestEntry]

    @property
    def count_by_subsystem(self) -> dict[str, int]:
        counts: dict[str, int] = {}
        for entry in self.entries:
            counts[entry.subsystem] = counts.get(entry.subsystem, 0) + 1
        return counts

    def to_c_initializer(self) -> str:
        lines = [
            f'    {{"{entry.symbol}", "{entry.subsystem}", {entry.handler_name}}},'
            for entry in self.entries
        ]
        return "\n".join(lines)

    def to_c_records(self) -> str:
        lines = [
            f'    {{"{entry.symbol}", "{entry.subsystem}"}},'
            for entry in self.entries
        ]
        return "\n".join(lines)


@dataclass(frozen=True)
class Xe3uImage:
    header: Xe3uHeader
    config_text: str
    imports: list[str]
    internal_relocations: list[int]
    external_fixups: list[Xe3uExternalFixup]

    _HEADER: ClassVar[struct.Struct] = struct.Struct("<4sIHHIIIIIIIIIIII")

    @classmethod
    def from_file(cls, path: str | Path) -> "Xe3uImage":
        data = Path(path).read_bytes()
        if not data.startswith(b"XE3U"):
            try:
                data = _decompress_lzma_alone_finish_any(data)
            except lzma.LZMAError as exc:
                raise ValueError("file is neither an XE3U image nor an LZMA-alone S3E image") from exc
        return cls.from_bytes(data)

    @classmethod
    def from_bytes(cls, data: bytes) -> "Xe3uImage":
        if len(data) < cls._HEADER.size:
            raise ValueError("file is too small to contain an XE3U header")

        header = Xe3uHeader(*cls._HEADER.unpack_from(data, 0))
        if header.magic != b"XE3U":
            raise ValueError(f"unsupported S3E image magic {header.magic!r}")

        config_end = header.config_offset + header.config_size
        if config_end > len(data):
            raise ValueError("XE3U config block extends past end of file")
        config_text = data[header.config_offset:config_end].decode("utf-8", errors="replace")

        imports: list[str] = []
        internal_relocations: list[int] = []
        external_fixups: list[Xe3uExternalFixup] = []

        fixups_end = header.fixup_offset + header.fixup_size
        if fixups_end > len(data):
            raise ValueError("XE3U fixup block extends past end of file")

        pos = header.fixup_offset
        while pos < fixups_end:
            section_type, section_size = struct.unpack_from("<II", data, pos)
            if section_size < 8:
                raise ValueError(f"invalid fixup section size {section_size} at 0x{pos:x}")

            payload = pos + 8
            section_end = pos + section_size
            if section_end > fixups_end:
                raise ValueError(f"fixup section at 0x{pos:x} extends past fixup block")

            if section_type == 0:
                imports = _parse_import_symbols(data, payload, section_end)
            elif section_type == 1:
                internal_relocations = _parse_internal_relocations(data, payload, section_end)
            elif section_type in (2, 3):
                count = struct.unpack_from("<I", data, payload)[0]
                if count:
                    raise ValueError(f"unsupported non-empty fixup section type {section_type}")
            elif section_type == 4:
                external_fixups = _parse_external_fixups(data, payload, section_end, imports)
            else:
                raise ValueError(f"unknown fixup section type {section_type} at 0x{pos:x}")

            pos = section_end

        return cls(
            header=header,
            config_text=config_text,
            imports=imports,
            internal_relocations=internal_relocations,
            external_fixups=external_fixups,
        )


def _parse_import_symbols(data: bytes, start: int, end: int) -> list[str]:
    count = struct.unpack_from("<H", data, start)[0]
    pos = start + 2
    symbols: list[str] = []

    for _ in range(count):
        zero = data.find(b"\0", pos, end)
        if zero < 0:
            raise ValueError("unterminated symbol in XE3U import table")
        symbols.append(data[pos:zero].decode("ascii"))
        pos = zero + 1

    return symbols


def _decompress_lzma_alone_finish_any(data: bytes) -> bytes:
    if len(data) < 13:
        raise lzma.LZMAError("LZMA-alone header is truncated")

    prop = data[0]
    lc = prop % 9
    remainder = prop // 9
    lp = remainder % 5
    pb = remainder // 5
    if lc > 8 or lp > 4 or pb > 4:
        raise lzma.LZMAError("invalid LZMA properties")

    dictionary_size = struct.unpack_from("<I", data, 1)[0]
    unpacked_size = struct.unpack_from("<Q", data, 5)[0]
    filters = [{
        "id": lzma.FILTER_LZMA1,
        "dict_size": dictionary_size,
        "lc": lc,
        "lp": lp,
        "pb": pb,
    }]

    if unpacked_size == 0xFFFFFFFFFFFFFFFF:
        return lzma.decompress(data, format=lzma.FORMAT_ALONE)

    decompressor = lzma.LZMADecompressor(format=lzma.FORMAT_RAW, filters=filters)
    output = decompressor.decompress(data[13:], max_length=unpacked_size)
    if len(output) != unpacked_size:
        raise lzma.LZMAError("LZMA stream ended before declared unpacked size")
    return output


def _parse_internal_relocations(data: bytes, start: int, end: int) -> list[int]:
    count = struct.unpack_from("<I", data, start)[0]
    expected_end = start + 4 + count * 4
    if expected_end > end:
        raise ValueError("internal relocation section is truncated")

    return [
        struct.unpack_from("<I", data, start + 4 + index * 4)[0]
        for index in range(count)
    ]


def _parse_external_fixups(
    data: bytes,
    start: int,
    end: int,
    imports: list[str],
) -> list[Xe3uExternalFixup]:
    count = struct.unpack_from("<I", data, start)[0]
    pos = start + 4
    fixups: list[Xe3uExternalFixup] = []

    for _ in range(count):
        if pos + 6 > end:
            raise ValueError("external fixup section is truncated")

        high, low, symbol_index = struct.unpack_from("<HHH", data, pos)
        pos += 6
        if symbol_index >= len(imports):
            raise ValueError(f"external fixup references invalid import index {symbol_index}")

        fixups.append(
            Xe3uExternalFixup(
                offset=(high << 16) | low,
                symbol_index=symbol_index,
                symbol=imports[symbol_index],
            )
        )

    return fixups


def build_import_manifest(symbols: list[str]) -> ImportManifest:
    return ImportManifest([
        ImportManifestEntry(
            symbol=symbol,
            subsystem=_subsystem_for_symbol(symbol),
            handler_name=f"boz_{symbol}",
        )
        for symbol in symbols
    ])


def _subsystem_for_symbol(symbol: str) -> str:
    if symbol.startswith("egl"):
        return "egl"
    if symbol.startswith("gl"):
        return "gl"
    if symbol.startswith("s3e"):
        return "s3e"
    return "other"


def _main() -> int:
    parser = argparse.ArgumentParser(description="Inspect Marmalade XE3U images.")
    parser.add_argument("image", type=Path)
    parser.add_argument(
        "--emit-c-manifest",
        action="store_true",
        help="emit C import manifest records for source/boz/boz_imports.c",
    )
    args = parser.parse_args()

    image = Xe3uImage.from_file(args.image)
    if args.emit_c_manifest:
        manifest = build_import_manifest(image.imports)
        print("/* Generated by tools/xe3u.py from the BOZ XE3U import table. */")
        print(manifest.to_c_records())
        return 0

    print(f"magic={image.header.magic.decode('ascii')}")
    print(f"entry_offset=0x{image.header.entry_offset:x}")
    print(f"code_mem_size=0x{image.header.code_mem_size:x}")
    print(f"imports={len(image.imports)}")
    print(f"internal_relocations={len(image.internal_relocations)}")
    print(f"external_fixups={len(image.external_fixups)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(_main())
