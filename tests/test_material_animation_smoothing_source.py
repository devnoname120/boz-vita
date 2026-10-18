from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def read_source(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def test_channel_two_phase_one_exposes_exact_material_animation_alpha():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "#define BOZ_MATERIAL_PRESENTATION_PHASE_COUNT 4u" in source
    assert "#define BOZ_MATERIAL_PRESENTATION_ALPHA_PHASE 1u" in source
    assert "else if (channel == 2u)" in source
    assert "boz_clock2_phase_alpha[phase] = alpha;" in source
    assert "boz_clock2_alpha_valid_mask |= phase_mask;" in source
    assert "boz_camera_interpolation_get_material_animation_alpha" in source


def test_kino_cable_smoothing_is_content_exact_and_render_only():
    source = read_source("source/boz/boz_material_animation_smoothing.c")

    assert "#define BOZ_KINO_CABLE_ON_MATERIAL_HASH 0x49D0859Du" in source
    assert "#define BOZ_KINO_CABLE_TEXTURE_HASH 0xCB701B5Bu" in source
    assert "#define BOZ_KINO_CABLE_CEL_COUNT 16u" in source
    assert "#define BOZ_KINO_CABLE_CEL_WIDTH 8u" in source
    assert "#define BOZ_KINO_CABLE_CEL_HEIGHT 32u" in source
    assert "#define BOZ_KINO_CABLE_TEXTURE_WIDTH 128u" in source
    assert "#define BOZ_KINO_CABLE_TEXTURE_HEIGHT 32u" in source
    assert "BOZ_MAT_ANIM_CEL_PERIOD_OFFSET] != 1u" in source
    assert "boz_read_u16(material, BOZ_MATERIAL_U_OFFSET) != authoritative_u" in source
    assert "boz_write_u16(draw_command, BOZ_DRAW_COMMAND_UV_OFFSET" in source
    assert "boz_write_u16(material" not in source
    assert "SetAnimCelID" not in source


def test_kino_cable_wrap_interpolates_cel_fifteen_toward_sixteen():
    source = read_source("source/boz/boz_material_animation_smoothing.c")

    assert "boz_cable_observation_initialized" in source
    assert "current_cel != boz_cable_observed_cel" in source
    assert "boz_cable_transition_valid = current_cel == expected_cel;" in source
    assert "if (!boz_cable_transition_valid)" in source
    assert "previous_cel = current_cel == 0u" in source
    assert "BOZ_KINO_CABLE_CEL_COUNT - 1u" in source
    assert "continuous_cel * (float)cel_step + 0.5f" in source
    assert "presented_u %= BOZ_TEXTURE_COORD_ONE;" in source


def test_arm_gateway_preserves_capture_prologue_before_postprocessing():
    source = read_source("source/boz/boz_material_animation_smoothing.c")

    assert "#define BOZ_GX_CAPTURE_COMMON_STATE_ADDR 0x4A2BC8F4u" in source
    assert "0xe92d40f8u" in source
    assert "0xe1a04000u" in source
    assert "0xe51ff004u" in source
    hook = source.split("boz_gx_capture_common_state_hook", 1)[1].split(
        "void boz_material_animation_smoothing_install_runtime", 1
    )[0]
    assert hook.index("original(draw_command);") < hook.index(
        "boz_smooth_kino_cable_draw_command(draw_command);"
    )


def test_material_smoothing_is_built_and_installed_after_clock_capture():
    cmake = read_source("CMakeLists.txt")
    patches = read_source("source/boz/boz_game_patches.c")

    assert "source/boz/boz_material_animation_smoothing.c" in cmake
    assert patches.index("boz_camera_interpolation_install_runtime();") < patches.index(
        "boz_material_animation_smoothing_install_runtime();"
    )
