from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def read_source(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def test_menu_smoothing_is_built_and_installed() -> None:
    cmake = read_source("CMakeLists.txt")
    patches = read_source("source/boz/boz_game_patches.c")
    assert "source/boz/boz_menu_smoothing.c" in cmake
    assert '#include "boz/boz_menu_smoothing.h"' in patches
    assert "boz_menu_smoothing_install_runtime();" in patches


def test_rejected_swf_resampler_and_file_interception_are_removed() -> None:
    menu = read_source("source/boz/boz_menu_smoothing.c")
    runtime = read_source("source/marmalade/s3e_compat.c")
    combined = menu + runtime
    for token in (
        "BOZ_MENU_SMOOTHING_HOST_TEST",
        "boz_menu_smoothing_transform_swf",
        "boz_transform_timeline",
        "boz_write_interpolated_frame",
        "open_owned_resampled_memory_file",
        "try_open_resampled_menu_swf",
        "try_open_resampled_menu_stdio",
    ):
        assert token not in combined


def test_runtime_hooks_only_frontend_update_and_render_entry_points() -> None:
    source = read_source("source/boz/boz_menu_smoothing.c")
    assert "BOZ_FLASH_MOVIE_UPDATE_ADDR 0x4A08F508u" in source
    assert "BOZ_FLASH_MOVIE_RENDER_ADDR 0x4A08F5E4u" in source
    assert "boz_menu_flash_movie_update_hook" in source
    assert "boz_menu_flash_movie_render_hook" in source
    assert "boz_menu_flash_movie_update_gateway" in source
    assert "boz_menu_flash_movie_render_gateway" in source
    assert "expected_update" in source
    assert "expected_render" in source
    assert "boz_menu_write_thumb_trampoline" in source
    assert "boz_menu_presentation_enabled = 1;" in source


def test_runtime_interpolates_presentation_and_restores_authoritative_pose() -> None:
    source = read_source("source/boz/boz_menu_smoothing.c")
    assert "BOZ_FLASH_PLAYER_TIMELINE_ACCUMULATOR_OFFSET 0x84u" in source
    assert "BOZ_FLASH_PLAYER_FRAME_PERIOD_OFFSET 0x88u" in source
    assert "BOZ_GAMESWF_CHARACTER_COLOR_TRANSFORM_OFFSET 0x54u" in source
    assert "BOZ_GAMESWF_CHARACTER_MATRIX_OFFSET 0x74u" in source
    assert "boz_menu_count_authored_ticks" in source
    assert "boz_menu_apply_interpolated_poses(alpha);" in source
    assert "boz_menu_flash_movie_render_gateway(flash_movie);" in source
    assert "boz_menu_restore_authoritative_poses();" in source
    assert "boz_menu_copy_pose_to_character(tracked->character," in source
    assert "&tracked->current_pose" in source


def test_runtime_uses_authoritative_tick_result_and_skips_lazy_sprite_init() -> None:
    source = read_source("source/boz/boz_menu_smoothing.c")
    tick_counter = source.split(
        "static uint32_t boz_menu_count_authored_ticks", 1
    )[1].split("static float boz_menu_lerp_float", 1)[0]
    assert "accumulator_after" in tick_counter
    assert "float removed = accumulator_before" in tick_counter
    assert "removed / frame_period" in tick_counter
    assert "residual <= tolerance" in tick_counter
    update_hook = source.split("boz_menu_flash_movie_update_hook", 1)[1].split(
        "boz_menu_flash_movie_render_hook", 1
    )[0]
    assert "float accumulator_after" in update_hook
    assert "accumulator_before, accumulator_after" in update_hook

    assert "uint8_t initialized;" in source
    assert "old->initialized == raw->initialized" in source
    assert "tracked->is_sprite && !tracked->initialized" in source
    assert "boz_menu_tracked_character_identity_is_live" in source
    restore = source.split("static void boz_menu_restore_authoritative_poses", 1)[
        1
    ].split("boz_menu_flash_movie_update_gateway", 1)[0]
    assert "boz_menu_tracked_character_identity_is_live(tracked)" in restore


def test_runtime_snaps_semantic_discontinuities_instead_of_smearing_them() -> None:
    source = read_source("source/boz/boz_menu_smoothing.c")
    assert "boz_menu_frame_progress_is_continuous" in source
    assert "old->definition != current->definition" in source
    assert "current->current_frame == old->current_frame + 1" in source
    assert "current->current_frame == old->current_frame - 1" in source
    assert "there is deliberately no reverse wrap" in source
    assert "old->depth == raw->depth" in source
    assert "authored_ticks > 1u" in source
    assert "inherited_snap" in source
    assert "old->current_frame != raw->current_frame" in source
    assert "boz_menu_snap_tracked_character" in source


def test_runtime_never_changes_actionscript_or_timeline_cadence() -> None:
    source = read_source("source/boz/boz_menu_smoothing.c")
    normalized = " ".join(source.split())
    assert "boz_menu_sprite_advance_hook" not in source
    assert "boz_menu_sprite_event_hook" not in source
    assert "BOZ_GAMESWF_EVENT_ENTER_FRAME" not in source
    assert "boz_menu_original_sprite_advance" not in source
    assert "boz_menu_original_sprite_event" not in source
    assert "ActionScript, input, * hit testing" in normalized
    install = source[source.index("void boz_menu_smoothing_install_runtime(void)") :]
    assert "boz_menu_smoothing_enabled = 1;" not in install


def test_runtime_tracking_is_bounded_and_allocation_free_per_frame() -> None:
    source = read_source("source/boz/boz_menu_smoothing.c")
    assert "BOZ_MENU_MAX_TRACKED_CHARACTERS 4096u" in source
    assert "BOZ_MENU_TRACKING_HASH_CAPACITY 8192u" in source
    assert "BOZ_MENU_MAX_DISPLAY_TREE_DEPTH 64u" in source
    assert "boz_menu_raw_characters[BOZ_MENU_MAX_TRACKED_CHARACTERS]" in source
    assert "boz_menu_tracking_hash[BOZ_MENU_TRACKING_HASH_CAPACITY]" in source
    runtime = source[source.index("static uint32_t boz_menu_raw_character_count;") :]
    assert "malloc(" not in runtime
    assert "realloc(" not in runtime
    assert "free(" not in runtime
