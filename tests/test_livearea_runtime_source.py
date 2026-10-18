from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def test_livearea_generation_runs_after_asset_import():
    runtime = read("source/boz/boz_runtime.c")
    prepare = runtime.index("boz_apk_prepare_data_files()")
    generate = runtime.index("boz_livearea_generate_if_needed();")
    load_image = runtime.index("find_boz_image();")
    assert prepare < generate < load_image


def test_livearea_generation_is_dispatched_without_waiting_for_the_worker():
    source = read("source/boz/boz_livearea.cpp")
    public_entry = source.split('extern "C" void boz_livearea_generate_if_needed(void)', 1)[1]
    assert 'sceKernelCreateThread("boz_livearea"' in public_entry
    assert "sceKernelStartThread(thread, 0, nullptr)" in public_entry
    assert "BOZ_LIVEAREA_WORKER_PRIORITY 160" in source
    assert "BOZ_LIVEAREA_WORKER_STACK_SIZE (512 * 1024)" in source
    assert "generate_livearea_if_needed();" in source
    assert "sceKernelExitDeleteThread(0)" in source
    assert "sceKernelWaitThreadEnd" not in public_entry
    assert "pthread_join" not in public_entry


def test_generation_is_deferred_until_downloaded_frontend_assets_exist():
    source = read("source/boz/boz_livearea.cpp")
    generation = source.split("static void generate_livearea_if_needed()", 1)[1].split("static int livearea_worker_entry", 1)[0]
    assert 'BOZ_DATA_GLES1_PATH "frontend/frontend.group.bin"' in source
    assert """if (!file_exists(kTitleGroupPath)) {
    return;
  }""" in generation
    revision_check = source.index("if (installed_livearea_is_current())")
    deferred = source.index("if (!file_exists(kTitleGroupPath))")
    generation = source.index("generate_assets(&assets)")
    assert revision_check < deferred < generation


def test_source_is_read_from_the_downloaded_pvrtc_record():
    source = read("source/boz/boz_livearea.cpp")
    assert "BOZ_TITLE_WIDTH = 2048" in source
    assert "BOZ_TITLE_HEIGHT = 1024" in source
    assert "BOZ_TITLE_STORAGE_HEIGHT = 2048" in source
    assert "BOZ_TITLE_DATA_SIZE = 2097152" in source
    assert "BOZ_IMAGE_METADATA_SIZE = 44" in source
    assert "PVRTDecompressPVRTC(compressed.data(), 0" in source


def test_source_uses_a_validated_known_title_offset_with_full_scan_fallback():
    source = read("source/boz/boz_livearea.cpp")
    load = source.split("static bool load_title_image", 1)[1].split("static RgbImage resize_cover", 1)[0]
    assert "BOZ_TITLE_KNOWN_RECORD_OFFSET = 29798323" in source
    assert "title_record_matches_at(fp, BOZ_TITLE_KNOWN_RECORD_OFFSET)" in load
    assert "record_offset = BOZ_TITLE_KNOWN_RECORD_OFFSET" in load
    assert "fseek(fp, 0, SEEK_SET)" in load
    assert "find_title_record(fp, &record_offset)" in load
    assert load.index("title_record_matches_at") < load.index("find_title_record(fp, &record_offset)")


def test_generated_vita_images_use_verified_dimensions_and_alignment():
    source = read("source/boz/boz_livearea.cpp")
    assert "resize_cover(title, 840, 500)" in source
    assert "crop_indexed(indexed_background, 280, 139, 280, 158)" in source
    assert "8, 3, 0, 0, 0" in source
    assert 'append_png_chunk(png, "PLTE"' in source
    assert 'assets->push_back({"bg0.png"' in source
    assert 'assets->push_back({"startup.png"' in source
    assert 'assets->push_back({"template.xml"' in source
    assert 'assets->push_back({"icon0.png"' not in source
    assert 'assets->push_back({"pic0.png"' not in source


def test_generated_pngs_use_fast_balanced_compression():
    source = read("source/boz/boz_livearea.cpp")
    assert "BOZ_PNG_COMPRESSION_LEVEL = 3" in source
    assert "raw.data(), raw.size(), BOZ_PNG_COMPRESSION_LEVEL)" in source
    assert "Z_BEST_COMPRESSION" not in source


def test_current_or_newer_staged_assets_are_reused_before_regeneration():
    source = read("source/boz/boz_livearea.cpp")
    generation = source.split("static void generate_livearea_if_needed()", 1)[1].split("static int livearea_worker_entry", 1)[0]
    assert "staged_template_is_current()" in source
    assert 'revision_attribute = "content-rev=\\\""' in source
    assert "staged_revision >= BOZ_LIVEAREA_CONTENT_REVISION" in source
    assert 'staged_png_is_valid("bg0.png", 840, 500)' in source
    assert 'staged_png_is_valid("startup.png", 280, 158)' in source
    assert "if (staged_assets_are_current())" in generation
    assert "queue_livearea_replacement()" in generation
    staged_branch = generation.split("if (staged_assets_are_current())", 1)[1].split("if (!file_exists(kTitleGroupPath))", 1)[0]
    assert staged_branch.count("return;") == 2
    assert generation.index("if (installed_livearea_is_current())") < generation.index("if (staged_assets_are_current())")
    assert generation.index("if (staged_assets_are_current())") < generation.index("if (!file_exists(kTitleGroupPath))")
    assert generation.index("if (staged_assets_are_current())") < generation.index("generate_assets(&assets)")


def test_generation_compares_the_installed_content_revision_then_replaces_contents():
    source = read("source/boz/boz_livearea.cpp")
    cmake = read("CMakeLists.txt")
    relink = read("cmake/LgplRelink.cmake.in")
    assemble = read("cmake/AssembleLgplRelinkKit.cmake.in")
    readme = read("README.md")
    normalized_readme = " ".join(readme.split())
    packaged_template = read("extras/livearea/template.xml")
    assert 'kContentsPath = BOZ_CACHE_PATH "livearea-generated-assets/sce_sys/livearea/contents"' in source
    assert 'kContentsRoot = BOZ_CACHE_PATH "livearea-generated-assets/sce_sys/livearea/contents/"' in source
    assert "#define BOZ_LIVEAREA_CONTENT_REVISION 13" in source
    assert "Bump this whenever the generated LiveArea template, images, or installation behavior changes" in source
    assert "sceLiveAreaGetRevision(&current_revision)" in source
    assert "get_installed_content_revision" in source
    assert "installed_revision >= BOZ_LIVEAREA_CONTENT_REVISION" in source
    assert "if (installed_livearea_is_current())" in source
    assert 'content-rev="1"' in packaged_template
    assert "livearea.version" not in source
    assert "kVersionPath" not in source
    assert "kVersionTag" not in source
    assert "marker_is_current" not in source
    assert "BOZ_APP_VERSION" not in source
    assert "ur0:appmeta" not in source
    assert "parse_content_revision" not in source
    assert "kInstalledTemplatePath" not in source
    assert "sceSysmoduleLoadModule(SCE_SYSMODULE_LIVEAREA)" in source
    assert "sceLiveAreaEnableBgAppMode()" in source
    assert "sceLiveAreaReplaceAllForTitleAsync(kContentsPath, BOZ_TITLE_ID, nullptr)" in source
    assert "sceLiveAreaReplaceAllForTitleSync" not in source
    assert "sceLiveAreaGetStatus" not in source
    assert source.index("sceLiveAreaEnableBgAppMode()") < source.index("sceLiveAreaReplaceAllForTitleAsync(kContentsPath, BOZ_TITLE_ID, nullptr)")
    assert "sceSysmoduleUnloadModule(SCE_SYSMODULE_LIVEAREA)" in source
    assert "if (!queue_livearea_replacement())" in source
    queue = source.split("static bool queue_livearea_replacement()", 1)[1].split("static bool generate_assets", 1)[0]
    assert queue.index("sceLiveAreaReplaceAllForTitleAsync") < queue.rindex("return true;")
    assert "scePromoterUtility" not in source
    assert 'BOZ_APP_VERSION="${VITA_VERSION}"' not in cmake
    assert 'BOZ_TITLE_ID="${VITA_TITLEID}"' in cmake
    assert "SAVEDATA_MAX_SIZE" not in cmake
    assert "SceLiveArea_stub" in cmake
    assert "SceLiveAreaUtilBgApp.yml" in cmake
    assert "BOZ_LIVEAREA_BGAPP_STUB" in cmake
    livearea_stub = read("cmake/SceLiveAreaUtilBgApp.yml")
    assert "sceLiveAreaReplaceAllForTitleAsync: 0xEF2A3C3D" in livearea_stub
    assert "sceLiveAreaReplaceAllForTitleSync" not in livearea_stub
    assert "-lSceLiveArea_stub" in relink
    assert '"${LIVEAREA_BGAPP_STUB}"' in relink
    assert "system-stubs/libSceLiveAreaUtil_stub.a" in assemble
    assert "ScePromoterUtil_stub" not in cmake
    assert "`ux0:data/boz/cache/livearea-generated-assets/sce_sys/livearea/contents/`" in readme
    assert "`sceLiveAreaGetRevision()`" in readme
    assert "equal to or newer than the generated revision is left untouched" in normalized_readme
    assert "complete staged cache whose template declares the current revision or a newer one" in normalized_readme
    assert "complete staged assets are resubmitted on the next launch without regenerating them" in normalized_readme
    assert "current runtime generator uses revision `13`" in normalized_readme
    assert "continues without waiting or polling for completion" in normalized_readme
    assert "No separate LiveArea version-marker file is used" in normalized_readme
    assert "livearea.version" not in readme


def test_vpk_still_packages_only_repository_placeholders():
    cmake = read("CMakeLists.txt")
    assert "${CMAKE_SOURCE_DIR}/extras/livearea/icon0.png" in cmake
    assert "${CMAKE_SOURCE_DIR}/extras/livearea/pic0.png" in cmake
    assert "${CMAKE_SOURCE_DIR}/extras/livearea/startup.png" in cmake
    assert "${CMAKE_SOURCE_DIR}/extras/livearea/bg0.png" in cmake
    assert "blackopstitle" not in cmake
