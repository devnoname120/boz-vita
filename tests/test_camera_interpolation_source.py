from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def read_source(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def test_camera_observers_and_gx_share_one_presented_matrix():
    source = read_source("source/boz/boz_camera_interpolation.c")
    helper = source.index("bl boz_prepare_camera_presentation")
    subject = source.index("ldr r12, =boz_camera_subject_processor_addr")
    gx = source.index("ldr r12, =boz_iwgx_set_view_matrix_addr")

    assert helper < subject < gx
    assert '"push {r0-r3}\\n"' in source
    assert '"pop {r0-r3}\\n"' in source
    assert "memcpy(raw, presented, 12u * sizeof(float));" in source


def test_camera_passes_reuse_one_base_pose_and_player_transform_match():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "boz_present_active_player_camera(" in source
    assert "BOZ_PRESENTATION_KIND_CAMERA, 0u," in source
    assert "camera_transform ? camera_transform : camera" in source
    assert "boz_camera_pass_ordinal" not in source
    assert "BOZ_PLAYER_CAMERA_TRANSFORM_OFFSET 0x80u" in source
    assert "camera_transform != boz_active_player_camera_transform" in source


def test_active_camera_uses_exact_last_two_player_root_snapshots_and_clock_phase():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "float previous[12];" in source
    assert "float current[12];" in source
    assert "boz_read_player_motion_sample(" in source
    assert "state->alpha_phase = (uint8_t)((state->update_phase + 1u)" in source
    assert "memcpy(state->previous, state->current, sizeof(state->previous));" in source
    assert "memcpy(state->current, matrix, sizeof(matrix));" in source
    assert "boz_clock1_alpha_valid_mask & alpha_mask" in source
    assert "boz_clock1_phase_alpha[state->alpha_phase]" in source
    assert "const float *from = state->previous;" in source
    assert "const float *to = state->current;" in source
    assert "#define BOZ_PLAYER_SNAPSHOT_QUEUE_COUNT" not in source
    assert "boz_player_snapshot_queue_push" not in source
    assert "boz_player_snapshot_queues_advance" not in source
    assert "presentation_rate" not in source
    assert "arrival_history" not in source
    assert "snapshot_arrivals" not in source
    assert "boz_fixed_transform_snapshot_queues_advance" not in source
    assert "BOZ_FIXED_TRANSFORM_SNAPSHOT_QUEUE_COUNT" not in source
    assert "sceKernelGetProcessTimeWide" not in source
    assert "boz_read_player_motion_sample(" in source
    assert "boz_rigid_inverse(state->pre_finalize_world," in source
    assert "boz_affine_multiply(raw_camera_world, pre_finalize_player_inverse" in source
    assert "boz_affine_multiply(camera_local, presented_player_world" in source


def test_player_camera_preserves_post_anchor_head_bob_and_camera_effects():
    source = read_source("source/boz/boz_camera_interpolation.c")
    finalize = source.split("boz_player_camera_finalize_begin", 1)[1].split(
        "static int boz_interpolate_camera_basis", 1
    )[0]
    present = source.split("static int boz_present_active_player_camera", 1)[1].split(
        "static uint8_t boz_single_phase_from_mask", 1
    )[0]

    assert "state->pre_finalize_world" in finalize
    assert "state->pre_finalize_frame = boz_presentation_frame" in finalize
    assert "state->pre_finalize_valid = 1u" in finalize
    assert "state->pre_finalize_frame != boz_presentation_frame" in present
    assert "boz_rigid_inverse(state->pre_finalize_world" in present
    assert "boz_affine_multiply(raw_camera_world, pre_finalize_player_inverse" in present
    assert "boz_rigid_inverse(authoritative_player_world" not in present


def test_parented_player_interpolates_local_motion_on_current_support_pose():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "BOZ_HIERARCHY_FIND_BY_ENTITY_ADDR 0x4A0BC6ACu" in source
    assert "void *parent_hierarchy;" in source
    assert "void *parent_transform;" in source
    helper = source.split("static int boz_read_player_motion_sample", 1)[1].split(
        "/* Resolve the zombie", 1
    )[0]
    assert "BOZ_HIERARCHY_PARENT_OFFSET" in helper
    assert "BOZ_HIERARCHY_TRANSFORM_OFFSET" in helper
    assert "boz_affine_multiply(player_world, parent_inverse, sample)" in helper
    fixed = source.split("boz_player_fixed_update_finish", 1)[1].split(
        "boz_player_camera_finalize_begin", 1
    )[0]
    assert "state->parent_hierarchy != parent_hierarchy" in fixed
    assert "state->parent_transform != parent_transform" in fixed
    present = source.split("boz_present_active_player_camera", 1)[1].split(
        "static uint8_t boz_single_phase_from_mask", 1
    )[0]
    assert "current_parent_hierarchy != state->parent_hierarchy" in present
    assert "boz_affine_multiply(state->output, current_parent_world" in present
    assert "authoritative_player_world" in present


def test_clock_samples_are_filtered_to_the_active_player_director():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "BOZ_DIRECTOR_FIXED_TICK_VTABLE_SLOT_ADDR" in source
    assert "boz_current_fixed_tick_director" in source
    assert "self != active_player_state->director" in source
    assert "boz_clock1_alpha_valid_mask = 0u;" in source


def test_camera_relative_models_use_the_same_presented_camera_delta():
    source = read_source("source/boz/boz_camera_interpolation.c")
    classifier = source.split("static int boz_camera_relative_model_pose", 1)[1].split(
        "static int boz_basis_changed", 1
    )[0]

    assert "boz_transform_is_camera_descendant(transform)" in classifier
    assert "BOZ_CAMERA_RIG_MAX_POSITION_DELTA" in classifier
    assert "BOZ_CAMERA_RIG_MIN_BASIS_DOT" in classifier
    assert "boz_pose_basis_tracks_camera(matrix, boz_active_camera_raw_world" in classifier
    assert "boz_active_camera_raw_world" in source
    assert "boz_active_camera_presented_world" in source
    assert "boz_affine_multiply(relative_raw, boz_active_camera_presented_world" in source
    assert "phase-inference on the local animation" in source


def test_first_person_rig_supports_multiple_temporally_validated_roots():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "BozCameraRigState" in source
    assert "boz_camera_rig_states[BOZ_CAMERA_RIG_STATE_COUNT]" in source
    assert "boz_confirmed_camera_rig_states[BOZ_CAMERA_RIG_CONFIRMED_CACHE_COUNT]" in source
    assert "BOZ_CAMERA_RIG_EXPECTED_ACTIVE_ROOTS 2u" in source
    assert "BOZ_CAMERA_RIG_CANDIDATE_MAX_POSITION_DELTA 4096.0f" in source
    assert "BOZ_CAMERA_RIG_EVIDENCE_REQUIRED 2u" in source
    cache_helper = source.split("static int boz_camera_relative_model_pose", 1)[1].split(
        "static int boz_basis_changed", 1
    )[0]
    assert "boz_camera_rig_state_for(transform, owner" in cache_helper
    assert "camera_rotated || camera_translated" in cache_helper
    assert "relative_basis_delta <= camera_basis_delta * relative_basis_ratio" in cache_helper
    assert "relative_position_delta <= translation_position_limit" in cache_helper
    assert "state->evidence >= BOZ_CAMERA_RIG_EVIDENCE_REQUIRED" in cache_helper
    assert "boz_camera_rig_confirm(state)" in cache_helper
    confirmed_path = cache_helper.split("if (state) {", 2)[2].split(
        "if (boz_is_explicit_camera_relative_transform(transform))", 1
    )[0]
    assert "state->owner != current_owner" in cache_helper
    assert "BOZ_CAMERA_RIG_CONFIRMED_MAX_POSITION_DELTA" in confirmed_path
    assert "boz_pose_basis_tracks_camera" not in confirmed_path
    discovery_path = cache_helper.split(
        "if (!boz_camera_rig_discovery_is_enabled())", 1
    )[1]
    assert "BOZ_CAMERA_RIG_CANDIDATE_MIN_BASIS_DOT" in discovery_path
    assert "boz_pose_basis_tracks_camera" in discovery_path
    assert cache_helper.index("boz_camera_rig_confirmed_state_for") < cache_helper.index(
        "boz_camera_rig_discovery_is_enabled"
    )
    model_helper = source.split("boz_model_presentation_matrix", 1)[1].split(
        "/* Replays the displaced instructions", 1
    )[0]
    assert "boz_camera_relative_model_pose(transform, raw, relative_raw)" in model_helper
    assert "boz_model_camera_relation(transform, raw" not in model_helper
    assert "boz_active_camera_rig_transform" not in source


def test_camera_descendants_cannot_exhaust_physical_rig_discovery_quota():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "uint8_t discovery_quota_member;" in source
    discovery = source.split(
        "static int boz_camera_rig_discovery_is_enabled", 1
    )[1].split("static void boz_camera_rig_state_commit", 1)[0]
    assert "state->discovery_quota_member" in discovery

    classifier = source.split(
        "static int boz_camera_relative_model_pose", 1
    )[1].split("static int boz_basis_changed", 1)[0]
    immediate = classifier.split("if (hierarchy || near_camera)", 1)[1].split(
        "uint32_t age", 1
    )[0]
    assert "state->discovery_quota_member = near_camera && !hierarchy;" in immediate
    evidence = classifier.split(
        "if (state->evidence >= BOZ_CAMERA_RIG_EVIDENCE_REQUIRED)", 1
    )[1].split("uint8_t result", 1)[0]
    assert "state->discovery_quota_member = 1u;" in evidence

    explicit = classifier.split(
        "if (boz_is_explicit_camera_relative_transform(transform))", 1
    )[1].split("if (!boz_camera_rig_discovery_is_enabled())", 1)[0]
    assert "state->discovery_quota_member = camera_locked && !hierarchy;" in explicit


def test_baddie_roots_are_filtered_only_at_model_submission():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "BOZ_BADDIE_MOTION_UPDATE_VTABLE_SLOT_ADDR 0x4A3EFD7Cu" in source
    assert "BOZ_BADDIE_MOTION_UPDATE_ADDR 0x4A1259BCu" in source
    assert "boz_patch_baddie_motion_update_vtable" in source
    assert "boz_baddie_motion_update_hook" in source
    assert "boz_actor_motion_register(transform)" in source
    actor_helper = source.split("static const float *boz_actor_presentation_matrix", 1)[
        1
    ].split("static const float *boz_presentation_matrix", 1)[0]
    assert "BOZ_ACTOR_PRESENTATION_BLEND" in actor_helper
    assert "state->previous" in actor_helper
    assert "state->current" in actor_helper
    assert "state->output" in actor_helper
    assert "boz_interpolate_camera_basis" in actor_helper
    assert "CIsTransform_MarkDirtyRecursive" not in actor_helper
    model_helper = source.split("boz_model_presentation_matrix", 1)[1].split(
        "/* Replays the displaced instructions", 1
    )[0]
    assert "boz_actor_presentation_matrix(transform, raw)" in model_helper


def test_asm_animator_direct_model_submission_is_hooked():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "BOZ_ASM_ANIMATOR_MODEL_PATCH_ADDR 0x4A225188u" in source
    assert "boz_asm_animator_model_hook" in source
    assert "boz_write_thumb_trampoline(asm_animator_model_target" in source


def test_presentation_frame_advances_once_at_the_real_swap_boundary():
    source = read_source("source/boz/boz_camera_interpolation.c")
    glutil = read_source("source/utils/glutil.c")
    header = read_source("source/boz/boz_camera_interpolation.h")

    callback = source.split("boz_director_fixed_interpolation_hook", 1)[1].split(
        "void boz_camera_interpolation_on_swap", 1
    )[0]
    assert "boz_presentation_frame++" not in callback
    assert "boz_clock1_wrapped_mask = 0u" not in callback
    assert "void boz_camera_interpolation_on_swap(void)" in source
    assert "void boz_camera_interpolation_on_swap(void);" in header
    assert glutil.index("boz_camera_interpolation_on_swap();") < glutil.index(
        "vglSwapBuffers(GL_FALSE);"
    )


def test_crosshair_projection_uses_presented_camera_without_mutating_gameplay_aim():
    source = read_source("source/boz/boz_camera_interpolation.c")
    wrapper = source.split(
        "boz_project_crosshair_with_presented_camera(void *player)", 1
    )[1].split("/* Patch the active-player visitor", 1)[0]

    assert "BOZ_PLAYER_AIM_GEOMETRY_OFFSET 0xCCu" in source
    assert "BOZ_PLAYER_AIM_GEOMETRY_FLOAT_COUNT 9u" in source
    assert "boz_active_player_controller +" in wrapper
    assert "BOZ_PLAYER_CONTROLLER_PLAYER_OFFSET" in wrapper
    assert "player == active_player" in wrapper
    assert "boz_active_camera_pose_frame == boz_presentation_frame" in wrapper
    assert "boz_rigid_inverse(boz_active_camera_raw_world" in wrapper
    assert "boz_affine_multiply(raw_camera_inverse," in wrapper
    assert "boz_active_camera_presented_world" in wrapper
    assert "boz_affine_transform_point(raw_geometry" in wrapper
    assert "boz_affine_transform_vector(raw_geometry + 3u" in wrapper
    assert "boz_affine_transform_vector(raw_geometry + 6u" in wrapper
    assert wrapper.index("project(player);") < wrapper.index(
        "memcpy((uint8_t *)player + BOZ_PLAYER_AIM_GEOMETRY_OFFSET, raw_geometry"
    )

    vector_helper = source.split("static int boz_affine_transform_vector", 1)[1].split(
        "/* CIsCamera submits", 1
    )[0]
    assert "matrix[9u + column]" not in vector_helper

    install = source.split("void boz_camera_interpolation_install_runtime", 1)[1]
    assert """boz_write_thumb_trampoline(
      crosshair_projection_visitor_target,
      (uintptr_t)boz_crosshair_projection_visitor_hook)""" in install
    assert "BOZ_PRESENTATION_TRACE" not in install


def test_rear_enemy_indicator_interpolates_consecutive_authored_angles():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "BOZ_HUD_DIRECTIONAL_INDICATOR_PLACE_PATCH_ADDR 0x4A198A68u" in source
    assert "BOZ_HUD_MANAGER_UPDATE_VTABLE_SLOT_ADDR 0x4A3FB28Cu" in source
    assert "boz_capture_hud_directional_indicator" in source
    assert "memcpy(state->atlas_rect, atlas_rect" in source
    assert "boz_hud_manager_update_hook" in source
    hud_update = source.split("boz_hud_manager_update_hook", 1)[1].split(
        "boz_notable_ent_manager_update_hook", 1
    )[0]
    assert "boz_notable_indicator_sample_generation++" not in hud_update
    assert "boz_notable_indicator_sample_phase + 1u" in source
    assert "state->angle_track.confidence =" in source
    assert "boz_replay_hud_directional_indicators();" in source
    assert "boz_resolve_live_hud_directional_indicator_slot" in source
    assert "BOZ_HUD_MANAGER_INDICATOR_LIST_OFFSET 0x38u" in source
    assert "BOZ_HUD_INDICATOR_NODE_SLOT_OFFSET 0x08u" in source
    assert "boz_hud_directional_indicators[i].entity == entity" in source
    assert "state->indicator_entity_slot" not in source
    resolver = source.split(
        "static void *boz_resolve_live_hud_directional_indicator_slot", 1
    )[1].split("static float boz_present_hud_directional_indicator_angle", 1)[0]
    assert "slot + BOZ_HUD_INDICATOR_ENTITY_OFFSET" in resolver
    assert "slot + BOZ_HUD_INDICATOR_ACTIVE_OFFSET" in resolver
    assert "BOZ_HUD_INDICATOR_LIST_SCAN_LIMIT" in resolver
    replay = source.split("static void boz_replay_hud_directional_indicators", 1)[1].split(
        "static int boz_read_player_transform", 1
    )[0]
    assert "live_indicator_slot" in replay
    assert "state->hud_manager, state->atlas_rect, live_indicator_slot" in replay
    correction = source.split(
        "boz_present_hud_directional_indicator_angle", 1
    )[1].split("static void boz_replay_hud_directional_indicators", 1)[0]
    assert "state->previous_angle" in correction
    assert "state->current_angle" in correction
    assert "boz_hud_directional_indicator_alpha(state, &alpha)" in correction
    assert "boz_normalize_angle(state->current_angle -" in correction
    assert "boz_read_transform_matrix" not in correction
    assert "boz_active_camera_raw_world" not in correction
    assert "boz_active_camera_presented_world" not in correction
    assert "boz_actor_presentation_matrix" not in correction
    assert "state->alpha" not in correction


def test_rear_enemy_indicator_samples_follow_notable_manager_fixed_updates():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "BOZ_NOTABLE_ENT_MANAGER_UPDATE_VTABLE_SLOT_ADDR 0x4A3FEDB0u" in source
    assert "BOZ_NOTABLE_ENT_MANAGER_UPDATE_ADDR 0x4A1BD6B0u" in source
    assert "boz_notable_ent_manager_update_hook" in source
    notable_hook = source.split(
        "boz_notable_ent_manager_update_hook", 1
    )[1].split("static void *boz_resolve_live_hud_directional_indicator_slot", 1)[0]
    assert "boz_notable_indicator_sample_generation++" in notable_hook
    assert "boz_current_fixed_tick_director" in notable_hook
    assert "boz_current_fixed_tick_channel" in notable_hook
    assert "boz_current_fixed_tick_phase" in notable_hook
    assert "boz_current_fixed_tick_serial" in notable_hook

    capture = source.split(
        "static void\nboz_capture_hud_directional_indicator", 1
    )[1].split("boz_notable_ent_manager_update_hook", 1)[0]
    assert "state->sample_generation !=\n          boz_notable_indicator_sample_generation" in capture
    assert "state->captured_frame != boz_presentation_frame" not in capture
    assert "state->sample_generation =\n      boz_notable_indicator_sample_generation" in capture
    assert "boz_notable_indicator_sample_phase + 1u" in capture

    alpha = source.split(
        "static int boz_hud_directional_indicator_alpha", 1
    )[1].split("static float boz_present_hud_directional_indicator_angle", 1)[0]
    assert "state->sample_channel == 2u" in alpha
    assert "boz_clock2_alpha_valid_mask" in alpha
    assert "boz_clock2_phase_alpha[state->angle_track.phase]" in alpha
    assert "state->sample_director != boz_clock2_sample_director" in alpha

    install = source.split("void boz_camera_interpolation_install_runtime", 1)[1]
    assert "boz_patch_notable_ent_manager_update_vtable" in install


def test_projectile_weapon_and_muzzle_roots_are_known_before_first_render():
    source = read_source("source/boz/boz_camera_interpolation.c")

    assert "BOZ_PROJECTILE_WEAPON_MUZZLE_RESOLVE_PATCH_ADDR 0x4A15C998u" in source
    assert "BOZ_PROJECTILE_WEAPON_HANDLER_WEAPON_ENTITY_OFFSET 0x70u" in source
    assert "boz_projectile_weapon_muzzle_resolve_hook" in source
    assert '"str r0, [r4, #100]\\n"' in source
    assert "boz_register_projectile_weapon_presentation" in source
    assert "boz_register_explicit_camera_relative_transform(muzzle_transform)" in source
    assert "boz_register_explicit_camera_relative_transform(weapon_transform)" in source
    assert "BOZ_PROJECTILE_WEAPON_HANDLER_UPDATE_ALL_VTABLE_SLOT_ADDR 0x4A3F56A8u" in source
    assert "boz_projectile_weapon_handler_update_all_hook" in source
    refresh = source.split(
        "boz_projectile_weapon_handler_update_all_hook", 1
    )[1].split("static void boz_camera_rig_states_reset", 1)[0]
    assert "boz_projectile_weapon_handler_update_all_addr" in refresh
    assert "BOZ_PROJECTILE_WEAPON_HANDLER_MUZZLE_TRANSFORM_OFFSET" in refresh
    assert "boz_register_projectile_weapon_presentation(muzzle_transform, handler)" in refresh
    reset = source.split("static void boz_camera_rig_states_reset", 1)[1].split(
        "static void boz_camera_rig_confirm", 1
    )[0]
    assert "entry->last_seen_frame == boz_presentation_frame" in reset
    assert "boz_explicit_camera_relative_transform_count = retained" in reset
    model_classifier = source.split(
        "static int boz_camera_relative_model_pose", 1
    )[1].split("static int boz_basis_changed", 1)[0]
    explicit = model_classifier.split(
        "if (boz_is_explicit_camera_relative_transform(transform))", 1
    )[1].split("if (!boz_camera_rig_discovery_is_enabled())", 1)[0]
    assert "boz_transform_is_camera_descendant(transform)" in explicit
    assert "BOZ_CAMERA_RIG_CANDIDATE_MIN_BASIS_DOT" in explicit
    assert "boz_camera_rig_confirm(state)" in explicit
    assert model_classifier.index(
        "boz_is_explicit_camera_relative_transform(transform)"
    ) < model_classifier.index("boz_camera_rig_discovery_is_enabled()")


def test_fps_muzzle_tracks_the_exact_transient_gfx_emitter():
    source = read_source("source/boz/boz_camera_interpolation.c")
    spawn = source.split(
        "boz_remote_player_weapon_spawn_muzzle_hook", 1
    )[1].split("boz_gfx_emitter_render_hook", 1)[0]

    assert "BOZ_PLAYER_WEAPON_MUZZLE_FLASH_OFFSET 0x220u" in source
    assert "BOZ_REMOTE_PLAYER_WEAPON_SPAWN_MUZZLE_PATCH_ADDR 0x4A1EB280u" in source
    assert "boz_spawn_definition_reference_as_child_addr" in spawn
    assert "boz_gfx_emitter_find_by_entity_addr" in spawn
    assert "boz_gfx_emitter_set_scale_addr" in spawn
    assert "0.015625f" in spawn
    scale_call = spawn.index("boz_gfx_emitter_set_scale_addr)(emitter, scale)")
    registration = spawn.index("boz_register_fps_muzzle_emitter(")
    remote_kind = spawn.index("BOZ_TRACKED_GFX_EMITTER_REMOTE_MUZZLE")
    assert "emitter, entity, 0," in spawn
    assert scale_call < registration < remote_kind


def test_fps_muzzle_render_replaces_only_the_camera_root():
    source = read_source("source/boz/boz_camera_interpolation.c")
    culling = source.split(
        "static int boz_prepare_fps_muzzle_culling_matrix_for_camera", 1
    )[1].split("static int boz_prepare_fps_muzzle_culling_matrix(void *emitter", 1)[0]
    billboard = source.split(
        "static int boz_prepare_fps_muzzle_billboard_matrix", 1
    )[1].split("boz_local_player_weapon_spawn_muzzle_hook", 1)[0]
    render = source.split(
        "boz_gfx_emitter_render_hook", 1
    )[1].split("boz_gfx_emitter_render_irenderable_thunk_hook", 1)[0]

    assert "boz_read_transform_matrix(entry->transform, raw)" in culling
    assert "boz_rigid_inverse(raw_camera_world, camera_inverse)" in culling
    assert "boz_affine_multiply(raw, camera_inverse, camera_relative)" in culling
    assert "boz_affine_multiply(camera_relative, presented_camera_world" in culling
    assert "presented[i], 4096.0f" in culling
    assert "presented[i], 1.0f" in culling
    assert "boz_rigid_inverse(boz_active_camera_raw_world" in billboard
    assert "boz_affine_multiply(raw_output, camera_inverse, camera_relative)" in billboard
    assert "boz_affine_multiply(camera_relative, boz_active_camera_presented_world" in billboard
    assert "boz_fps_muzzle_emitter_entry(renderable)" in render
    assert "BOZ_GFX_EMITTER_WORLD_MATRIX_OFFSET" in render
    assert "boz_prepare_fps_muzzle_culling_matrix(renderable, presented)" in render
    assert "matrix = presented;" in render
    assert "boz_prepare_fps_muzzle_billboard_matrix(" in render
    assert "((BozGfxEmitterRenderFn)render)(emitter, matrix, -1);" in render
    present = render.index("set_model_matrix(presented_billboard);")
    draw = render.index("((BozGfxEmitterRenderFn)render)(emitter, matrix, -1);")
    restore = render.index("set_model_matrix(raw_billboard);")
    assert present < draw < restore


def test_fps_muzzle_render_patches_both_primary_and_irenderable_vtables():
    source = read_source("source/boz/boz_camera_interpolation.c")
    patch = source.split(
        "static int boz_patch_gfx_emitter_render_vtables", 1
    )[1].split("static int boz_patch_wunderwaffe_behaviour_update_vtable", 1)[0]
    install = source.split(
        "void boz_camera_interpolation_install_runtime(void)", 1
    )[1]

    assert "BOZ_GFX_EMITTER_RENDER_PRIMARY_VTABLE_SLOT_ADDR 0x4A4079B0u" in source
    assert "BOZ_GFX_EMITTER_RENDER_IRENDERABLE_VTABLE_SLOT_ADDR 0x4A4079D0u" in source
    assert "boz_gfx_emitter_render_hook" in patch
    assert "boz_gfx_emitter_render_irenderable_thunk_hook" in patch
    assert "boz_patch_gfx_emitter_render_vtables(" in install
    assert "expected_remote_player_weapon_spawn_muzzle" in install
    assert "boz_remote_player_weapon_spawn_muzzle_hook" in install


def test_director_fixed_tick_hook_forwards_the_guest_stack_duration_exactly():
    source = read_source("source/boz/boz_camera_interpolation.c")
    hook = source.split(
        "static void boz_director_fixed_tick_hook(void)", 1
    )[1].split("void boz_camera_interpolation_on_swap", 1)[0]

    # The guest caller places its uint64 step duration at entry SP. The hook's
    # 14-register snapshot is 56 bytes, so copy those exact two words into a
    # temporary outgoing stack argument before entering CIsDirector_OnFixedTick.
    assert '"push.w {r0-r12, lr}\\n"' in hook
    assert '"ldrd r4, r5, [sp, #56]\\n"' in hook
    assert '"push {r4, r5}\\n"' in hook
    assert hook.index('"ldrd r4, r5, [sp, #56]\\n"') < hook.index(
        '"blx r12\\n"'
    )
    assert '"add sp, sp, #8\\n"' in hook
    assert hook.index('"add sp, sp, #8\\n"') < hook.index(
        '"bl boz_fixed_tick_finish\\n"'
    )
