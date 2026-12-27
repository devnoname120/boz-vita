import pathlib


ROOT = pathlib.Path(__file__).resolve().parents[1]


def test_dead_ops_resource_stream_ring_wraps_at_last_valid_index():
    source = (ROOT / "source/boz/boz_game_patches.c").read_text(
        encoding="utf-8"
    )

    assert "#define BOZ_RESOURCE_STREAM_RING_WRAP_PRIMARY_ADDR 0x4A0D2922u" in source
    assert "#define BOZ_RESOURCE_STREAM_RING_WRAP_COLLISION_ADDR 0x4A0D293Eu" in source
    assert "static const uint16_t expected = 0x2c40u" in source
    assert "static const uint16_t replacement = 0x2c3fu" in source
    assert "primary_instruction != expected || collision_instruction != expected" in source
    assert "boz_dead_ops_stream_ring_fix_install_runtime();" in source


def test_stale_fps_controller_is_not_dereferenced_after_entering_dead_ops():
    source = (ROOT / "source/boz/boz_camera_interpolation.c").read_text(
        encoding="utf-8"
    )

    crosshair = source.split(
        "boz_project_crosshair_with_presented_camera", 1
    )[1].split("boz_crosshair_projection_visitor_hook", 1)[0]
    assert "int active_controller_is_current" in crosshair
    stale_check = crosshair.index(
        "boz_presentation_frame - boz_active_player_seen_frame"
    )
    controller_read = crosshair.index(
        "BOZ_PLAYER_CONTROLLER_PLAYER_OFFSET"
    )
    assert stale_check < controller_read
    assert "boz_presentation_trace_player_hierarchy" not in source


def test_inferred_player_transform_is_proven_before_any_matrix_update():
    source = (ROOT / "source/boz/boz_camera_interpolation.c").read_text(
        encoding="utf-8"
    )

    assert "#define BOZ_TRANSFORM_PRIMARY_VTABLE_ADDR 0x4A3E7078u" in source
    assert "static void *boz_validated_player_transform" in source
    validator = source.split(
        "static void *boz_validated_player_transform(void *controller) {", 1
    )[1].split("static int boz_read_player_transform", 1)[0]
    assert "BOZ_PLAYER_CONTROLLED_TRANSFORM_OFFSET" in validator
    assert "BOZ_PLAYER_CONTROLLER_ENTITY_OFFSET" in validator
    assert "boz_transform_primary_vtable_addr" in validator
    assert "*(const uintptr_t *)candidate != boz_transform_primary_vtable_addr" in validator
    assert "boz_transform_find_by_entity_addr" in validator
    assert "registered_transform != candidate" in validator
    registry_check = validator.index("registered_transform != candidate")
    vptr_read = validator.rindex("*(const uintptr_t *)candidate")
    assert registry_check < vptr_read
    assert "boz_read_transform_matrix" not in validator
    assert "boz_transform_ensure_current_addr" not in validator

    player_read = source.split("static int boz_read_player_transform", 1)[
        1
    ].split("static int boz_read_player_motion_sample", 1)[0]
    assert "boz_validated_player_transform(controller)" in player_read
    assert player_read.index("boz_validated_player_transform(controller)") < player_read.index(
        "boz_read_transform_matrix(transform, out)"
    )

    motion_sample = source.split("static int boz_read_player_motion_sample", 1)[
        1
    ].split("/* Resolve the zombie", 1)[0]
    assert "boz_validated_player_transform(controller)" in motion_sample
    assert motion_sample.index(
        "boz_validated_player_transform(controller)"
    ) < motion_sample.index("BOZ_TRANSFORM_OWNER_ENTITY_OFFSET")
    assert "BOZ_PLAYER_CONTROLLED_TRANSFORM_OFFSET" not in motion_sample


def test_dead_ops_host_announces_pickups_for_every_player():
    source = (ROOT / "source/boz/boz_game_patches.c").read_text(
        encoding="utf-8"
    )

    assert "#define BOZ_DEAD_OPS_PICKUP_HOST_CHECK_ADDR 0x4A15113Au" in source
    assert "static const uint16_t expected = 0xd043u" in source
    assert "static const uint16_t replacement = 0xbf00u" in source
    assert "  boz_dead_ops_host_pickups_install_runtime();" in source
