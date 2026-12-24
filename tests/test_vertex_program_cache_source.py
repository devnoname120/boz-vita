import pathlib


ROOT = pathlib.Path(__file__).resolve().parents[1]


def test_vertex_program_cache_is_always_linked_in_front_of_vitagl():
    cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")

    assert cmake.count("source/boz/boz_vertex_program_cache.c") == 1
    # CMAKE_EXE_LINKER_FLAGS also reaches the LGPL relink kit.
    flags = cmake.split("set(CMAKE_EXE_LINKER_FLAGS", 1)[1].split(")", 1)[0]
    assert "-Wl,--wrap=sceGxmShaderPatcherCreateVertexProgram" in flags
    assert "-Wl,--wrap=sceGxmShaderPatcherForceUnregisterProgram" in flags
    assert "-Wl,--wrap=sceGxmSetVertexStream" in flags


def test_vertex_program_cache_forgets_programs_before_their_shader_is_freed():
    source = (ROOT / "source/boz/boz_vertex_program_cache.c").read_text(
        encoding="utf-8"
    )

    unregister = source.split(
        "int __wrap_sceGxmShaderPatcherForceUnregisterProgram", 1
    )[1]
    assert unregister.index("vertex_cache_reset();") < unregister.index(
        "return __real_sceGxmShaderPatcherForceUnregisterProgram"
    )


def test_vitagl_only_frees_vertex_programs_through_the_wrapped_call():
    for name in ("custom_shaders.c", "ffp.c", "gxm.c", "vgl.c"):
        path = ROOT / "vitagl/source" / name
        if path.exists():
            text = path.read_text(encoding="utf-8", errors="replace")
            assert "sceGxmShaderPatcherReleaseVertexProgram(" not in text
            assert "sceGxmShaderPatcherUnregisterProgram(" not in text


def test_double_tick_frame_cannot_start_camera_interpolation():
    source = (ROOT / "source/boz/boz_camera_interpolation.c").read_text(
        encoding="utf-8"
    )

    changed = source.split(
        "static void boz_track_changed(BozPresentationTrack *track) {", 1
    )[1].split("static int boz_track_can_interpolate", 1)[0]
    assert "int ambiguous = (wrapped & (uint8_t)~phase_mask) != 0u;" in changed
    assert "!ambiguous || track->confidence >= BOZ_PRESENTATION_CONFIDENCE_REQUIRED" in changed


def test_run_animation_fix_is_installed_with_smooth_presentation():
    cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    patches = (ROOT / "source/boz/boz_game_patches.c").read_text(encoding="utf-8")

    assert cmake.count("source/boz/boz_run_animation_fix.c") == 1
    smooth = patches.split("if (boz_s3e_smooth_fps_enabled()) {", 1)[1].split("}", 1)[0]
    assert "boz_run_animation_fix_install_runtime();" in smooth


def test_every_draw_exposes_its_vertex_range_to_the_array_fix():
    source = (ROOT / "source/boz/boz_gl.c").read_text(encoding="utf-8")

    for name, call in (
        ("boz_glDrawArrays", "  glDrawArrays(mode, first, count);"),
        ("boz_glDrawElements", "  glDrawElements(mode, count, type, indices);"),
    ):
        body = source.split(f"static void {name}(", 1)[1].split("\n}\n", 1)[0]
        assert body.index("boz_current_draw = (BozDrawCall)") < body.index(call)
        assert body.index(call) < body.index("boz_current_draw.active = 0;")
