import struct
import xml.etree.ElementTree as ET
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
LIVEAREA = ROOT / "extras" / "livearea"
LAST_RUNTIME_GENERATED_REVISION = 13
CONTENTS = {
    "bg0.png": (840, 500),
    "startup.png": (280, 158),
}
IMAGES = {**CONTENTS, "icon0.png": (128, 128), "pic0.png": (960, 544)}


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def test_images_are_8_bit_indexed_with_the_expected_dimensions():
    for name, size in IMAGES.items():
        header = (LIVEAREA / name).read_bytes()[:29]
        assert header[:8] == b"\x89PNG\r\n\x1a\n", name
        width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", header[16:29])
        assert (width, height) == size, name
        assert (depth, color, interlace) == (8, 3, 0), name


def test_template_references_exactly_the_packaged_images():
    root = ET.parse(LIVEAREA / "template.xml").getroot()
    referenced = {node.text.strip() for node in root.iter() if node.tag in ("image", "startup-image")}
    assert referenced == set(CONTENTS)


def test_revision_replaces_assets_generated_by_older_releases():
    root = ET.parse(LIVEAREA / "template.xml").getroot()
    assert int(root.get("content-rev")) > LAST_RUNTIME_GENERATED_REVISION


def test_vpk_and_relink_kit_package_every_asset():
    cmake = read("CMakeLists.txt")
    assemble = read("cmake/AssembleLgplRelinkKit.cmake.in")
    relink = read("cmake/LgplRelink.cmake.in")
    targets = {name: f"sce_sys/livearea/contents/{name}" for name in (*CONTENTS, "template.xml")}
    targets.update({name: f"sce_sys/{name}" for name in ("icon0.png", "pic0.png")})
    for name, target in targets.items():
        assert f"${{CMAKE_SOURCE_DIR}}/extras/livearea/{name}\n  {target}" in cmake
        assert f'extras/livearea/{name}" "${{KIT}}/package/{target}"' in assemble
        assert f'"${{PACKAGE_DIR}}/{target}={target}"' in relink


def test_runtime_does_not_generate_livearea_assets():
    assert not (ROOT / "source/boz/boz_livearea.cpp").exists()
    assert "livearea" not in read("source/boz/boz_runtime.c").lower()
    assert "SceLiveArea" not in read("CMakeLists.txt")
