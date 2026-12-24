#include "boz/boz_camera_interpolation.h"

#include "boz/boz_cheats.h"
#include "boz/boz_dead_ops_profile.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <math.h>
#include <stdint.h>
#include <string.h>

/*
 * BOZ advances clock channel 1 in two alternating 16 ms phases, so a
 * component assigned to one phase is normally updated every 32 ms.  The game
 * clock already computes an interpolation fraction for every phase on every
 * outer frame, but CIsDirector's interpolation callback is a no-op.
 *
 * Capture those exact fractions and apply them only while submitting camera
 * and model matrices for rendering.  Authoritative transforms remain
 * untouched, so gameplay, aiming, collision, AI, networking, and save state
 * continue to see the original fixed-step values.
 */
#define BOZ_DIRECTOR_INTERPOLATION_VTABLE_SLOT_ADDR 0x4A3E6494u
#define BOZ_DIRECTOR_INTERPOLATION_NOOP_ADDR 0x4A0BA7DAu
#define BOZ_DIRECTOR_FIXED_TICK_VTABLE_SLOT_ADDR 0x4A3E6490u
#define BOZ_DIRECTOR_FIXED_TICK_ADDR 0x4A0BA98Cu
#define BOZ_BADDIE_MOTION_UPDATE_VTABLE_SLOT_ADDR 0x4A3EFD7Cu
#define BOZ_BADDIE_MOTION_UPDATE_ADDR 0x4A1259BCu

#define BOZ_CAMERA_SUBMIT_PATCH_ADDR 0x4A0B94E8u
#define BOZ_CAMERA_SUBMIT_CONTINUE_ADDR 0x4A0B9502u
#define BOZ_RENDERABLE_MODEL_PATCH_ADDR 0x4A0BF5D4u
#define BOZ_RENDERABLE_MODEL_CONTINUE_ADDR 0x4A0BF5E2u
#define BOZ_ASM_ANIMATOR_MODEL_PATCH_ADDR 0x4A225188u
#define BOZ_ASM_ANIMATOR_MODEL_CONTINUE_ADDR 0x4A225190u
#define BOZ_PLAYER_FIXED_UPDATE_ENTRY_PATCH_ADDR 0x4A1D8E3Cu
#define BOZ_PLAYER_FIXED_UPDATE_ENTRY_CONTINUE_ADDR 0x4A1D8E44u
#define BOZ_PLAYER_FIXED_UPDATE_RETURN_PATCH_ADDR 0x4A1DA10Cu
#define BOZ_PLAYER_CAMERA_FINALIZE_PATCH_ADDR 0x4A1D3B38u
#define BOZ_PLAYER_CAMERA_FINALIZE_CONTINUE_ADDR 0x4A1D3B40u
#define BOZ_CROSSHAIR_PROJECTION_VISITOR_PATCH_ADDR 0x4A21F8CCu
#define BOZ_CROSSHAIR_PROJECTION_VISITOR_LOOP_ADDR 0x4A21F8B8u
#define BOZ_PLAYER_PROJECT_CROSSHAIR_ADDR 0x4A21E900u
#define BOZ_HUD_DIRECTIONAL_INDICATOR_PLACE_PATCH_ADDR 0x4A198A68u
#define BOZ_HUD_DIRECTIONAL_INDICATOR_PLACE_CONTINUE_ADDR 0x4A198A70u
#define BOZ_HUD_MANAGER_UPDATE_VTABLE_SLOT_ADDR 0x4A3FB28Cu
#define BOZ_HUD_MANAGER_UPDATE_ADDR 0x4A198F90u
#define BOZ_NOTABLE_ENT_MANAGER_UPDATE_VTABLE_SLOT_ADDR 0x4A3FEDB0u
#define BOZ_NOTABLE_ENT_MANAGER_UPDATE_ADDR 0x4A1BD6B0u
#define BOZ_PROJECTILE_WEAPON_MUZZLE_RESOLVE_PATCH_ADDR 0x4A15C998u
#define BOZ_PROJECTILE_WEAPON_MUZZLE_RESOLVE_CONTINUE_ADDR 0x4A15C9A2u
#define BOZ_PROJECTILE_WEAPON_HANDLER_UPDATE_ALL_VTABLE_SLOT_ADDR 0x4A3F56A8u
#define BOZ_PROJECTILE_WEAPON_HANDLER_UPDATE_ALL_ADDR 0x4A15CA4Cu
#define BOZ_REMOTE_PLAYER_WEAPON_SPAWN_MUZZLE_PATCH_ADDR 0x4A1EB280u
#define BOZ_LOCAL_PLAYER_WEAPON_SPAWN_MUZZLE_PATCH_ADDR 0x4A21B550u
#define BOZ_WEAPON_BEHAVIOUR_CURRENT_WEAPON_ADDR 0x4A21B08Cu
#define BOZ_PLAYER_WEAPON_MUZZLE_WORLD_POSITION_ADDR 0x4A1DF868u
#define BOZ_AMBIENT_RECEIVER_WEAPON_DISCHARGE_PULSE_ADDR 0x4A22EE34u
#define BOZ_SPAWN_MANAGER_GLOBAL_ADDR 0x4A460830u
#define BOZ_SPAWN_DEFINITION_REFERENCE_AS_CHILD_ADDR 0x4A1FAA5Eu
#define BOZ_GFX_EMITTER_FIND_BY_ENTITY_ADDR 0x4A22A7B4u
#define BOZ_GFX_EMITTER_SET_SCALE_ADDR 0x4A22ABDCu
#define BOZ_GFX_EMITTER_RENDER_ADDR 0x4A22A5EAu
#define BOZ_GFX_EMITTER_RENDER_PRIMARY_VTABLE_SLOT_ADDR 0x4A4079B0u
#define BOZ_GFX_EMITTER_RENDER_IRENDERABLE_VTABLE_SLOT_ADDR 0x4A4079D0u
#define BOZ_GFX_EMITTER_RENDER_IRENDERABLE_THUNK_ADDR 0x4A22A608u
#define BOZ_HIERARCHY_FIND_BY_ENTITY_ADDR 0x4A0BC6ACu
#define BOZ_RBTREE_NEXT_NODE_ADDR 0x4A32BF98u
#define BOZ_WUNDERWAFFE_BEHAVIOUR_UPDATE_VTABLE_SLOT_ADDR 0x4A4064E8u
#define BOZ_WUNDERWAFFE_BEHAVIOUR_UPDATE_ADDR 0x4A21B4A0u

#define BOZ_CAMERA_SUBJECT_PROCESSOR_ADDR 0x4A0C12F8u
#define BOZ_TRANSFORM_FIND_BY_ENTITY_ADDR 0x4A0C23E4u
#define BOZ_TRANSFORM_ENSURE_CURRENT_ADDR 0x4A0C2488u
#define BOZ_TRANSFORM_PRIMARY_VTABLE_ADDR 0x4A3E7078u
#define BOZ_GX_SET_MODEL_MATRIX_ADDR 0x4A27DE3Cu
#define BOZ_IWGX_SET_VIEW_MATRIX_ADDR 0x4A27DE70u
#define BOZ_IWGX_STATE_RELOCATION_SLOT_ADDR 0x4A4124ECu

#define BOZ_CAMERA_TRANSFORM_OFFSET 0x34u
#define BOZ_TRANSFORM_WORLD_MATRIX_OFFSET 0x38u
#define BOZ_TRANSFORM_OWNER_ENTITY_OFFSET 0x34u
#define BOZ_ENTITY_ID_OFFSET 0x04u
#define BOZ_ENTITY_PARENT_OFFSET 0x20u
#define BOZ_ENTITY_TRANSFORM_OFFSET 0x2Cu
#define BOZ_HIERARCHY_PARENT_OFFSET 0x20u
#define BOZ_HIERARCHY_TRANSFORM_OFFSET 0x2Cu
#define BOZ_TRANSFORM_PARENT_DEPTH_MAX 32u
#define BOZ_PLAYER_CONTROLLER_ENTITY_OFFSET 0x0Cu
#define BOZ_PLAYER_CONTROLLED_TRANSFORM_OFFSET 0x168u
#define BOZ_PLAYER_CONTROLLER_PLAYER_OFFSET 0x88u
#define BOZ_PLAYER_CAMERA_OFFSET 0x78u
#define BOZ_PLAYER_CAMERA_TRANSFORM_OFFSET 0x80u
#define BOZ_PLAYER_AIM_GEOMETRY_OFFSET 0xCCu
#define BOZ_PLAYER_AIM_GEOMETRY_FLOAT_COUNT 9u
#define BOZ_BADDIE_MOTION_TRANSFORM_OFFSET 0x74u
#define BOZ_HUD_MANAGER_INDICATOR_LIST_OFFSET 0x38u
#define BOZ_HUD_INDICATOR_NODE_SLOT_OFFSET 0x08u
#define BOZ_HUD_INDICATOR_ENTITY_OFFSET 0x00u
#define BOZ_HUD_INDICATOR_ACTIVE_OFFSET 0x0Cu
#define BOZ_HUD_INDICATOR_LIST_SCAN_LIMIT 256u
#define BOZ_HUD_DIRECTIONAL_INDICATOR_COUNT 32u
#define BOZ_HUD_DIRECTIONAL_INDICATOR_STALE_FRAMES 3u
#define BOZ_PROJECTILE_WEAPON_HANDLER_WEAPON_ENTITY_OFFSET 0x70u
#define BOZ_PROJECTILE_WEAPON_HANDLER_MUZZLE_TRANSFORM_OFFSET 0x64u
#define BOZ_WEAPON_OWNER_ENTITY_OFFSET 0x0Cu
#define BOZ_PLAYER_WEAPON_MUZZLE_FLASH_OFFSET 0x220u
#define BOZ_GFX_EMITTER_OWNER_ENTITY_OFFSET 0x0Cu
#define BOZ_GFX_EMITTER_FLAGS_OFFSET 0x10u
#define BOZ_GFX_EMITTER_TRANSFORM_OFFSET 0x34u
#define BOZ_GFX_EMITTER_WORLD_MATRIX_OFFSET 0x48u
#define BOZ_GFX_EMITTER_OBJECT_OFFSET 0x8Cu
#define BOZ_GFX_EMITTER_SCALE_OFFSET 0x94u
#define BOZ_GFX_EMITTER_RENDER_VTABLE_OFFSET 0x48u
#define BOZ_GFX_EMITTER_RENDER_ENABLED 0x01u
#define BOZ_GFX_PARTICLE_DEFINITION_OFFSET 0x18u
#define BOZ_GFX_DEFINITION_COORDINATE_MODE_OFFSET 0x14u
#define BOZ_GFX_DEFINITION_COORDINATE_MODE_MODEL 1u
#define BOZ_RENDERABLE_BILLBOARD_OFFSET 0x2Cu
#define BOZ_RENDERABLE_BILLBOARD_Y_OFFSET 0x2Du
#define BOZ_RENDERABLE_BILLBOARD_XZ_OFFSET 0x2Eu
#define BOZ_IWGX_FLOAT_MODEL_MATRIX_OFFSET 0x130u
#define BOZ_COMPONENT_STATUS_OFFSET 0x10u
#define BOZ_COMPONENT_STATUS_ACTIVE 0x01u
#define BOZ_COMPONENT_STATUS_DISABLED 0x02u
#define BOZ_COMPONENT_TABLE_SENTINEL_OFFSET 0x04u
#define BOZ_RBTREE_SENTINEL_FIRST_OFFSET 0x08u
#define BOZ_RBTREE_NODE_VALUE_OFFSET 0x14u
#define BOZ_PROJECTILE_WEAPON_HANDLER_SCAN_LIMIT 256u
#define BOZ_EXPLICIT_CAMERA_RELATIVE_TRANSFORM_COUNT 32u
#define BOZ_FPS_MUZZLE_EMITTER_COUNT 64u
#define BOZ_FPS_MUZZLE_EMITTER_PROBES 8u
#define BOZ_FPS_MUZZLE_EMITTER_STALE_FRAMES 180u
#define BOZ_WUNDERWAFFE_BULB_GLOW_ENTITY_OFFSET 0x48u
#define BOZ_WUNDERWAFFE_BULB_GLOW_ENTITY_COUNT 3u

#define BOZ_PRESENTATION_STATE_COUNT 4096u
#define BOZ_PRESENTATION_STATE_PROBES 12u
#define BOZ_PRESENTATION_PHASE_COUNT 2u
#define BOZ_MATERIAL_PRESENTATION_PHASE_COUNT 4u
#define BOZ_MATERIAL_PRESENTATION_ALPHA_PHASE 1u
#define BOZ_PRESENTATION_CONFIDENCE_REQUIRED 3u
#define BOZ_PRESENTATION_CONFIDENCE_MAX 4u
#define BOZ_PRESENTATION_STALE_FRAMES 180u
#define BOZ_PLAYER_MOTION_STATE_COUNT 16u
#define BOZ_ACTOR_MOTION_STATE_COUNT 256u
#define BOZ_ACTOR_MOTION_STATE_PROBES 12u
#define BOZ_ACTOR_MOTION_UPDATE_STALE_FRAMES 2u
#define BOZ_ACTOR_MOTION_RENDER_STALE_FRAMES 1u
#define BOZ_ACTOR_PRESENTATION_BLEND 0.5f
#define BOZ_PLAYER_ACTIVE_STALE_FRAMES 1u

#define BOZ_PRESENTATION_BASIS_EPSILON 0.00001f
#define BOZ_PRESENTATION_POSITION_EPSILON 0.0001f
#define BOZ_PRESENTATION_MAX_POSITION_STEP 2000.0f
#define BOZ_PRESENTATION_MAX_BASIS_STEP 1.5f
#define BOZ_CAMERA_RIG_MAX_POSITION_DELTA 64.0f
#define BOZ_CAMERA_RIG_MIN_BASIS_DOT 0.98f
#define BOZ_CAMERA_RIG_STATE_COUNT 16u
#define BOZ_CAMERA_RIG_CONFIRMED_CACHE_COUNT 8u
#define BOZ_CAMERA_RIG_EXPECTED_ACTIVE_ROOTS 2u
#define BOZ_CAMERA_RIG_CANDIDATE_MAX_POSITION_DELTA 4096.0f
#define BOZ_CAMERA_RIG_CONFIRMED_MAX_POSITION_DELTA 8192.0f
#define BOZ_CAMERA_RIG_CANDIDATE_MIN_BASIS_DOT 0.9993f
#define BOZ_CAMERA_RIG_EVIDENCE_REQUIRED 2u
#define BOZ_CAMERA_RIG_CONFIRMED_STALE_FRAMES 180u
#define BOZ_CAMERA_RIG_ROTATION_EVIDENCE_RMS 0.002f
#define BOZ_CAMERA_RIG_TRANSLATION_EVIDENCE 0.5f
#define BOZ_CAMERA_RIG_RELATIVE_BASIS_FLOOR_RMS 0.0025f
#define BOZ_CAMERA_RIG_RELATIVE_BASIS_RATIO 0.25f
#define BOZ_CAMERA_RIG_RELATIVE_POSITION_ROTATION_FLOOR 16.0f
#define BOZ_CAMERA_RIG_RELATIVE_POSITION_ROTATION_RATIO 0.25f
#define BOZ_CAMERA_RIG_RELATIVE_POSITION_TRANSLATION_FLOOR 3.0f
#define BOZ_CAMERA_RIG_RELATIVE_POSITION_TRANSLATION_RATIO 0.35f

typedef struct BozQuaternion {
  float w;
  float x;
  float y;
  float z;
} BozQuaternion;

typedef struct BozPresentationTrack {
  uint8_t phase;
  uint8_t phase_valid;
  uint8_t confidence;
  uint8_t active;
} BozPresentationTrack;

typedef struct BozPresentationState {
  void *identity;
  uint32_t kind;
  uint32_t variant;
  uint32_t last_seen_frame;
  uint32_t last_processed_frame;
  float previous[12];
  float current[12];
  float output[12];
  BozPresentationTrack basis;
  BozPresentationTrack position;
  uint8_t initialized;
  uint8_t reserved[3];
} BozPresentationState;

typedef struct BozPlayerMotionState {
  void *controller;
  void *director;
  void *parent_hierarchy;
  void *parent_transform;
  uint32_t last_seen_frame;
  uint32_t pre_finalize_frame;
  float previous[12];
  float current[12];
  float output[12];
  float pre_finalize_world[12];
  uint8_t update_phase;
  uint8_t alpha_phase;
  uint8_t initialized;
  uint8_t active;
  uint8_t pre_finalize_valid;
  uint8_t reserved[3];
} BozPlayerMotionState;

typedef struct BozActorMotionState {
  void *transform;
  uint32_t last_update_frame;
  uint32_t last_render_frame;
  float previous[12];
  float current[12];
  float output[12];
  uint8_t initialized;
} BozActorMotionState;

typedef struct BozHudDirectionalIndicatorState {
  void *hud_manager;
  void *entity;
  void *sample_director;
  uint32_t captured_frame;
  uint32_t sample_generation;
  uint32_t sample_tick_serial;
  int16_t atlas_rect[4];
  float previous_angle;
  float current_angle;
  float alpha;
  BozPresentationTrack angle_track;
  uint8_t angle_initialized;
  uint8_t use_hud_icons;
  uint8_t sample_channel;
  uint8_t reserved;
} BozHudDirectionalIndicatorState;

typedef struct BozExplicitCameraRelativeTransform {
  void *transform;
  uint32_t last_seen_frame;
} BozExplicitCameraRelativeTransform;

typedef struct BozFpsMuzzleEmitter {
  void *emitter;
  void *entity;
  void *transform;
  uint32_t entity_id;
  uint32_t last_seen_frame;
  uint8_t camera_relative;
  uint8_t kind;
} BozFpsMuzzleEmitter;

enum {
  BOZ_TRACKED_GFX_EMITTER_LOCAL_MUZZLE = 1,
  BOZ_TRACKED_GFX_EMITTER_REMOTE_MUZZLE = 2,
  BOZ_TRACKED_GFX_EMITTER_WUNDERWAFFE_BULB = 3,
};

/* BOZ submits the first-person view as more than one independently-owned
 * render root.  The hand root is located at MainCamera, while the aiming /
 * weapon root is roughly 2.3 world units in front of it.  A single cached
 * transform therefore cannot keep the whole view model in one presentation
 * time domain.  Candidates are confirmed only after their camera-local pose
 * remains stable across real camera/player motion; this rejects world models
 * that merely happen to share the camera orientation while it is stationary. */
typedef struct BozCameraRigState {
  void *transform;
  void *owner;
  uint32_t last_seen_frame;
  uint32_t last_processed_frame;
  float relative[12];
  float camera_world[12];
  uint8_t evidence;
  uint8_t initialized;
  uint8_t confirmed;
  uint8_t result_for_frame;
  uint8_t discovery_quota_member;
} BozCameraRigState;

enum {
  BOZ_PRESENTATION_KIND_CAMERA = 1,
  BOZ_PRESENTATION_KIND_MODEL = 2,
};

static BozPresentationState boz_presentation_states[BOZ_PRESENTATION_STATE_COUNT];
static BozPlayerMotionState boz_player_motion_states[BOZ_PLAYER_MOTION_STATE_COUNT];
static BozActorMotionState
    boz_actor_motion_states[BOZ_ACTOR_MOTION_STATE_COUNT];
static BozHudDirectionalIndicatorState
    boz_hud_directional_indicators[BOZ_HUD_DIRECTIONAL_INDICATOR_COUNT];
static uint32_t boz_hud_directional_indicator_count;
static uint32_t boz_hud_directional_indicator_last_replay_frame = UINT32_MAX;
static uint32_t boz_notable_indicator_sample_generation;
static void *boz_notable_indicator_sample_director;
static uint32_t boz_notable_indicator_sample_channel = UINT32_MAX;
static uint32_t boz_notable_indicator_sample_phase = UINT32_MAX;
static uint32_t boz_notable_indicator_sample_tick_serial;
static BozExplicitCameraRelativeTransform boz_explicit_camera_relative_transforms
    [BOZ_EXPLICIT_CAMERA_RELATIVE_TRANSFORM_COUNT];
static uint32_t boz_explicit_camera_relative_transform_count;
static uint32_t boz_explicit_camera_relative_transform_replacement;
static BozFpsMuzzleEmitter
    boz_fps_muzzle_emitters[BOZ_FPS_MUZZLE_EMITTER_COUNT];
static BozCameraRigState boz_camera_rig_states[BOZ_CAMERA_RIG_STATE_COUNT];
static BozCameraRigState *
    boz_confirmed_camera_rig_states[BOZ_CAMERA_RIG_CONFIRMED_CACHE_COUNT];
static uint32_t boz_camera_rig_activity_frame = UINT32_MAX;
static uint8_t boz_confirmed_camera_rig_state_count;
static uint8_t boz_camera_rig_discovery_enabled = 1u;
static float boz_clock1_phase_alpha[BOZ_PRESENTATION_PHASE_COUNT];
static float boz_clock1_previous_phase_alpha[BOZ_PRESENTATION_PHASE_COUNT];
static float
    boz_clock2_phase_alpha[BOZ_MATERIAL_PRESENTATION_PHASE_COUNT];
static uint32_t boz_presentation_frame;
static uint8_t boz_clock1_alpha_valid_mask;
static uint8_t boz_clock1_wrapped_mask;
static uint8_t boz_clock2_alpha_valid_mask;
static void *boz_clock2_sample_director;
static void *boz_active_player_controller;
static void *boz_active_player_camera;
static void *boz_active_player_camera_transform;
static uint32_t boz_active_player_seen_frame;
static float boz_active_camera_raw_world[12];
static float boz_active_camera_presented_world[12];
static float boz_active_camera_presented_view[12];
static float boz_camera_relative_model_output[12];
static uint32_t boz_active_camera_pose_frame;
static uint8_t boz_active_camera_pose_valid;
static float boz_pending_local_weapon_discharge_position[3];
static uint32_t boz_pending_local_weapon_discharge_frame;
static uint8_t boz_pending_local_weapon_discharge_valid;

static uintptr_t boz_camera_subject_processor_addr __attribute__((used));
static uintptr_t boz_transform_find_by_entity_addr;
static uintptr_t boz_transform_ensure_current_addr __attribute__((used));
static uintptr_t boz_transform_primary_vtable_addr;
static uintptr_t boz_gx_set_model_matrix_addr __attribute__((used));
static uintptr_t boz_iwgx_set_view_matrix_addr __attribute__((used));
static uintptr_t boz_camera_submit_continue_addr __attribute__((used));
static uintptr_t boz_renderable_model_continue_addr __attribute__((used));
static uintptr_t boz_asm_animator_model_continue_addr __attribute__((used));
static uintptr_t boz_player_fixed_update_entry_continue_addr __attribute__((used));
static uintptr_t boz_player_camera_finalize_continue_addr __attribute__((used));
static uintptr_t boz_director_fixed_tick_addr __attribute__((used));
static uintptr_t boz_baddie_motion_update_addr;
static uintptr_t boz_crosshair_projection_visitor_loop_addr
    __attribute__((used));
static uintptr_t boz_player_project_crosshair_addr __attribute__((used));
static uintptr_t boz_hud_directional_indicator_place_continue_addr
    __attribute__((used));
static uintptr_t boz_hud_manager_update_addr;
static uintptr_t boz_notable_ent_manager_update_addr;
static uintptr_t boz_projectile_weapon_muzzle_resolve_continue_addr
    __attribute__((used));
static uintptr_t boz_projectile_weapon_handler_update_all_addr;
static uintptr_t boz_spawn_manager_global_addr;
static uintptr_t boz_spawn_definition_reference_as_child_addr;
static uintptr_t boz_gfx_emitter_find_by_entity_addr;
static uintptr_t boz_gfx_emitter_set_scale_addr;
static uintptr_t boz_iwgx_state_global_addr;
static uintptr_t boz_weapon_behaviour_current_weapon_addr;
static uintptr_t boz_player_weapon_muzzle_world_position_addr;
static uintptr_t boz_ambient_receiver_weapon_discharge_pulse_addr;
static uintptr_t boz_rbtree_next_node_addr;
static uintptr_t boz_hierarchy_find_by_entity_addr;
static uintptr_t boz_wunderwaffe_behaviour_update_addr;
static void *boz_current_fixed_tick_director __attribute__((used));
static uint32_t boz_current_fixed_tick_channel __attribute__((used));
static uint32_t boz_current_fixed_tick_phase __attribute__((used));
static uint32_t boz_current_fixed_tick_serial __attribute__((used));
static int boz_camera_interpolation_hook_installed;

static const float *
boz_actor_presentation_matrix(void *transform, const float *raw);
static int boz_read_transform_matrix(void *transform, float out[12]);
static void *boz_validated_player_transform(void *controller);
static void boz_track_changed(BozPresentationTrack *track);
static int boz_track_can_interpolate(const BozPresentationTrack *track);
static float boz_track_alpha(const BozPresentationTrack *track);

static float boz_absf(float value) { return value < 0.0f ? -value : value; }

static int boz_float_is_finite(float value) {
  union {
    float f;
    uint32_t u;
  } bits = {.f = value};
  return (bits.u & 0x7f800000u) != 0x7f800000u;
}

static float boz_clampf(float value, float minimum, float maximum) {
  if (value < minimum) {
    return minimum;
  }
  if (value > maximum) {
    return maximum;
  }
  return value;
}

static float boz_normalize_angle(float angle) {
  const float two_pi = 6.28318530717958647692f;
  while (angle > 3.14159265358979323846f) {
    angle -= two_pi;
  }
  while (angle < -3.14159265358979323846f) {
    angle += two_pi;
  }
  return angle;
}

/* BOZ/CIwFMat stores a row-vector affine transform as a row-major 3x3
 * rotation followed by translation.  Composition is out = a * b and
 * therefore out.t = a.t * b.R + b.t. */
static void boz_affine_multiply(const float *a, const float *b, float *out) {
  float result[12];
  for (uint32_t row = 0u; row < 3u; ++row) {
    for (uint32_t column = 0u; column < 3u; ++column) {
      result[row * 3u + column] = a[row * 3u] * b[column] +
                                  a[row * 3u + 1u] * b[3u + column] +
                                  a[row * 3u + 2u] * b[6u + column];
    }
  }
  for (uint32_t column = 0u; column < 3u; ++column) {
    result[9u + column] = a[9] * b[column] + a[10] * b[3u + column] +
                          a[11] * b[6u + column] + b[9u + column];
  }
  memcpy(out, result, sizeof(result));
}

static int boz_rigid_inverse(const float *matrix, float *out) {
  for (uint32_t row = 0u; row < 3u; ++row) {
    for (uint32_t column = 0u; column < 3u; ++column) {
      out[row * 3u + column] = matrix[column * 3u + row];
    }
  }
  for (uint32_t column = 0u; column < 3u; ++column) {
    out[9u + column] = -(matrix[9] * out[column] + matrix[10] * out[3u + column] +
                         matrix[11] * out[6u + column]);
    if (!boz_float_is_finite(out[9u + column])) {
      return 0;
    }
  }
  return 1;
}

static int boz_affine_transform_point(const float point[3],
                                      const float matrix[12], float out[3]) {
  for (uint32_t column = 0u; column < 3u; ++column) {
    out[column] = point[0] * matrix[column] +
                  point[1] * matrix[3u + column] +
                  point[2] * matrix[6u + column] + matrix[9u + column];
    if (!boz_float_is_finite(out[column])) {
      return 0;
    }
  }
  return 1;
}

static int boz_affine_transform_vector(const float vector[3],
                                       const float matrix[12], float out[3]) {
  for (uint32_t column = 0u; column < 3u; ++column) {
    out[column] = vector[0] * matrix[column] +
                  vector[1] * matrix[3u + column] +
                  vector[2] * matrix[6u + column];
    if (!boz_float_is_finite(out[column])) {
      return 0;
    }
  }
  return 1;
}

/* CIsCamera submits A * camera_world where A is the fixed 180-degree Z-axis
 * conversion diag(-1,-1,1), while preserving camera_world.t verbatim.  A is
 * its own inverse, so applying the same row signs recovers camera_world. */
static void boz_camera_view_to_world(const float *view, float *world) {
  for (uint32_t i = 0u; i < 3u; ++i) {
    world[i] = -view[i];
    world[3u + i] = -view[3u + i];
    world[6u + i] = view[6u + i];
    world[9u + i] = view[9u + i];
  }
}

/* CWeaponBehaviour resolves TAG_FLASH before the active camera is submitted,
 * while CIsAmbientReceiver immediately turns that raw world position into a
 * short renderable-light pulse.  Keep the shot's final position (multiple
 * catch-up shots in one outer frame overwrite the same receiver state anyway)
 * and dispatch it once the exact raw and presented camera poses for that frame
 * are both available. */
static void boz_dispatch_pending_local_weapon_discharge(
    const float raw_camera_world[12],
    const float presented_camera_world[12]) {
  if (!boz_pending_local_weapon_discharge_valid ||
      boz_pending_local_weapon_discharge_frame != boz_presentation_frame ||
      !boz_ambient_receiver_weapon_discharge_pulse_addr) {
    return;
  }

  const float *pulse_position =
      boz_pending_local_weapon_discharge_position;
  float raw_camera_inverse[12];
  float camera_local_position[3];
  float presented_position[3];
  int corrected =
      boz_rigid_inverse(raw_camera_world, raw_camera_inverse) &&
      boz_affine_transform_point(boz_pending_local_weapon_discharge_position,
                                 raw_camera_inverse,
                                 camera_local_position) &&
      boz_affine_transform_point(camera_local_position,
                                 presented_camera_world,
                                 presented_position);
  if (corrected) {
    pulse_position = presented_position;
  }

  typedef void (*BozAmbientReceiverWeaponDischargePulseFn)(
      const float position[3]);
  ((BozAmbientReceiverWeaponDischargePulseFn)
       boz_ambient_receiver_weapon_discharge_pulse_addr)(pulse_position);
  boz_pending_local_weapon_discharge_valid = 0u;
}

static void boz_queue_local_weapon_discharge(const float position[3]) {
  memcpy(boz_pending_local_weapon_discharge_position, position,
         sizeof(boz_pending_local_weapon_discharge_position));
  boz_pending_local_weapon_discharge_frame = boz_presentation_frame;
  boz_pending_local_weapon_discharge_valid = 1u;

  /* Normally the shot precedes camera submission.  This preserves the same
   * behavior if a late update fires after the active camera was already
   * prepared in this outer frame. */
  if (boz_active_camera_pose_valid &&
      boz_active_camera_pose_frame == boz_presentation_frame) {
    boz_dispatch_pending_local_weapon_discharge(
        boz_active_camera_raw_world, boz_active_camera_presented_world);
  }
}

static void *boz_transform_parent(void *transform) {
  if (!transform) {
    return NULL;
  }
  void *owner = *(void **)((uint8_t *)transform + BOZ_TRANSFORM_OWNER_ENTITY_OFFSET);
  void *parent_entity = owner ? *(void **)((uint8_t *)owner + BOZ_ENTITY_PARENT_OFFSET) : NULL;
  return parent_entity ? *(void **)((uint8_t *)parent_entity + BOZ_ENTITY_TRANSFORM_OFFSET) : NULL;
}

static int boz_transform_is_camera_descendant(void *transform) {
  void *ancestor = boz_active_player_camera_transform;
  for (uint32_t depth = 0u; transform && ancestor && depth < BOZ_TRANSFORM_PARENT_DEPTH_MAX; ++depth) {
    if (transform == ancestor) {
      return 1;
    }
    void *parent = boz_transform_parent(transform);
    if (parent == transform) {
      break;
    }
    transform = parent;
  }
  return 0;
}

static float boz_pose_distance_squared(const float *model,
                                       const float *camera_world) {
  float dx = model[9] - camera_world[9];
  float dy = model[10] - camera_world[10];
  float dz = model[11] - camera_world[11];
  return dx * dx + dy * dy + dz * dz;
}

static float boz_basis_delta_squared(const float *a, const float *b) {
  float delta = 0.0f;
  for (uint32_t i = 0u; i < 9u; ++i) {
    float component = a[i] - b[i];
    delta += component * component;
  }
  return delta;
}

static float boz_position_delta_squared(const float *a, const float *b) {
  float delta = 0.0f;
  for (uint32_t i = 9u; i < 12u; ++i) {
    float component = a[i] - b[i];
    delta += component * component;
  }
  return delta;
}

static int boz_pose_basis_tracks_camera(const float *model,
                                        const float *camera_world,
                                        float minimum_dot) {
  if (!model || !camera_world) {
    return 0;
  }

  for (uint32_t row = 0u; row < 3u; ++row) {
    const float *model_row = model + row * 3u;
    const float *camera_row = camera_world + row * 3u;
    float model_length_squared = model_row[0] * model_row[0] +
                                 model_row[1] * model_row[1] +
                                 model_row[2] * model_row[2];
    float camera_length_squared = camera_row[0] * camera_row[0] +
                                  camera_row[1] * camera_row[1] +
                                  camera_row[2] * camera_row[2];
    float dot = model_row[0] * camera_row[0] +
                model_row[1] * camera_row[1] +
                model_row[2] * camera_row[2];
    float lengths = model_length_squared * camera_length_squared;
    if (!boz_float_is_finite(lengths) || !boz_float_is_finite(dot) ||
        lengths <= 0.000001f || dot <= 0.0f ||
        dot * dot < minimum_dot * minimum_dot * lengths) {
      return 0;
    }
  }
  return 1;
}

static BozCameraRigState *
boz_camera_rig_state_for(void *transform, void *owner, int create) {
  BozCameraRigState *oldest = NULL;
  BozCameraRigState *oldest_unconfirmed = NULL;
  uint32_t oldest_age = 0u;
  uint32_t oldest_unconfirmed_age = 0u;
  for (uint32_t i = 0u; i < BOZ_CAMERA_RIG_STATE_COUNT; ++i) {
    BozCameraRigState *state = &boz_camera_rig_states[i];
    if (state->transform == transform) {
      if (state->owner == owner) {
        return state;
      }
      if (!create) {
        return NULL;
      }

      memset(state, 0, sizeof(*state));
      state->transform = transform;
      state->owner = owner;
      return state;
    }
    if (!state->transform) {
      if (!create) {
        continue;
      }
      memset(state, 0, sizeof(*state));
      state->transform = transform;
      state->owner = owner;
      return state;
    }
    uint32_t age = boz_presentation_frame - state->last_seen_frame;
    if (!oldest || age > oldest_age) {
      oldest = state;
      oldest_age = age;
    }
    if (!state->confirmed &&
        (!oldest_unconfirmed || age > oldest_unconfirmed_age)) {
      oldest_unconfirmed = state;
      oldest_unconfirmed_age = age;
    }
  }
  if (!create) {
    return NULL;
  }
  BozCameraRigState *replacement =
      oldest_unconfirmed ? oldest_unconfirmed : oldest;
  if (!replacement) {
    return NULL;
  }

  memset(replacement, 0, sizeof(*replacement));
  replacement->transform = transform;
  replacement->owner = owner;
  return replacement;
}

static int boz_register_explicit_camera_relative_transform(void *transform) {
  if (!transform) {
    return 0;
  }
  for (uint32_t i = 0u;
       i < boz_explicit_camera_relative_transform_count; ++i) {
    BozExplicitCameraRelativeTransform *entry =
        &boz_explicit_camera_relative_transforms[i];
    if (entry->transform == transform) {
      entry->last_seen_frame = boz_presentation_frame;
      return 0;
    }
  }
  if (boz_explicit_camera_relative_transform_count <
      BOZ_EXPLICIT_CAMERA_RELATIVE_TRANSFORM_COUNT) {
    BozExplicitCameraRelativeTransform *entry =
        &boz_explicit_camera_relative_transforms
             [boz_explicit_camera_relative_transform_count++];
    entry->transform = transform;
    entry->last_seen_frame = boz_presentation_frame;
    return 1;
  }

  /* The table is normally tiny, but when an asset churns identities prefer
   * the entry least recently observed by a live handler.  This keeps the
   * current weapon and its persistent muzzle child even if old map objects
   * have not yet been reclaimed by the game. */
  uint32_t oldest = 0u;
  uint32_t oldest_age = 0u;
  for (uint32_t i = 0u;
       i < BOZ_EXPLICIT_CAMERA_RELATIVE_TRANSFORM_COUNT; ++i) {
    uint32_t age = boz_presentation_frame -
                   boz_explicit_camera_relative_transforms[i].last_seen_frame;
    if (i == 0u || age > oldest_age) {
      oldest = i;
      oldest_age = age;
    }
  }
  boz_explicit_camera_relative_transform_replacement = oldest;
  boz_explicit_camera_relative_transforms[oldest].transform = transform;
  boz_explicit_camera_relative_transforms[oldest].last_seen_frame =
      boz_presentation_frame;
  boz_explicit_camera_relative_transform_replacement =
      (boz_explicit_camera_relative_transform_replacement + 1u) %
      BOZ_EXPLICIT_CAMERA_RELATIVE_TRANSFORM_COUNT;
  return 1;
}

static int boz_is_explicit_camera_relative_transform(void *transform) {
  for (uint32_t i = 0u;
       i < boz_explicit_camera_relative_transform_count; ++i) {
    if (boz_explicit_camera_relative_transforms[i].transform == transform) {
      return 1;
    }
  }
  return 0;
}

/* Keep exact GFX-emitter identities obtained from semantic weapon paths so a
 * camera-relative particle correction cannot leak to smoke, fire, weather,
 * or any other world-space emitter.  The registry contains local/remote
 * muzzle flashes and the three CWunderWaffeBehaviour bulb_glow children. */
static void boz_register_fps_muzzle_emitter(void *emitter, void *entity,
                                            int camera_relative,
                                            uint8_t kind) {
  if (!emitter || !entity) {
    return;
  }

  void *transform =
      *(void **)((uint8_t *)emitter + BOZ_GFX_EMITTER_TRANSFORM_OFFSET);
  uint32_t entity_id =
      *(const uint32_t *)((const uint8_t *)entity + BOZ_ENTITY_ID_OFFSET);
  uintptr_t emitter_value = (uintptr_t)emitter;
  uint32_t index =
      (uint32_t)((emitter_value >> 4u) ^ (emitter_value >> 13u) ^
                 (emitter_value >> 21u)) &
      (BOZ_FPS_MUZZLE_EMITTER_COUNT - 1u);
  BozFpsMuzzleEmitter *entry = NULL;
  BozFpsMuzzleEmitter *oldest = NULL;
  for (uint32_t probe = 0u; probe < BOZ_FPS_MUZZLE_EMITTER_PROBES;
       ++probe) {
    BozFpsMuzzleEmitter *candidate =
        &boz_fps_muzzle_emitters[(index + probe) &
                                 (BOZ_FPS_MUZZLE_EMITTER_COUNT - 1u)];
    if (candidate->emitter == emitter) {
      entry = candidate;
      break;
    }
    if (!entry &&
        (!candidate->emitter ||
         boz_presentation_frame - candidate->last_seen_frame >
             BOZ_FPS_MUZZLE_EMITTER_STALE_FRAMES)) {
      entry = candidate;
    }
    if (!oldest ||
        candidate->last_seen_frame < oldest->last_seen_frame) {
      oldest = candidate;
    }
  }
  if (!entry) {
    entry = oldest;
  }
  if (!entry) {
    return;
  }

  /* Registration happens before this emitter's first update.  Clear the whole
   * recycled entry so no identity or presentation classification can survive
   * the previous short-lived particle entity. */
  memset(entry, 0, sizeof(*entry));
  entry->emitter = emitter;
  entry->entity = entity;
  entry->transform = transform;
  entry->entity_id = entity_id;
  entry->last_seen_frame = boz_presentation_frame;
  entry->camera_relative = camera_relative ? 1u : 0u;
  entry->kind = kind;
}

static BozFpsMuzzleEmitter *
boz_fps_muzzle_emitter_entry(void *emitter) {
  if (!emitter) {
    return NULL;
  }
  uintptr_t emitter_value = (uintptr_t)emitter;
  uint32_t index =
      (uint32_t)((emitter_value >> 4u) ^ (emitter_value >> 13u) ^
                 (emitter_value >> 21u)) &
      (BOZ_FPS_MUZZLE_EMITTER_COUNT - 1u);
  for (uint32_t probe = 0u; probe < BOZ_FPS_MUZZLE_EMITTER_PROBES;
       ++probe) {
    BozFpsMuzzleEmitter *entry =
        &boz_fps_muzzle_emitters[(index + probe) &
                                 (BOZ_FPS_MUZZLE_EMITTER_COUNT - 1u)];
    if (entry->emitter != emitter) {
      continue;
    }
    if (boz_presentation_frame - entry->last_seen_frame >
        BOZ_FPS_MUZZLE_EMITTER_STALE_FRAMES) {
      memset(entry, 0, sizeof(*entry));
      return NULL;
    }

    void *entity = *(void **)((uint8_t *)emitter +
                              BOZ_GFX_EMITTER_OWNER_ENTITY_OFFSET);
    void *transform = *(void **)((uint8_t *)emitter +
                                 BOZ_GFX_EMITTER_TRANSFORM_OFFSET);
    uint32_t entity_id =
        entity ? *(const uint32_t *)((const uint8_t *)entity +
                                     BOZ_ENTITY_ID_OFFSET)
               : 0u;
    uint32_t reject_flags = (!entity ? 2u : 0u) |
                            (entity != entry->entity ? 4u : 0u) |
                            (!transform ? 8u : 0u) |
                            (entry->transform && transform != entry->transform
                                 ? 16u
                                 : 0u) |
                            (entity_id != entry->entity_id ? 32u : 0u);
    if (reject_flags) {
      /* A live component no longer matching all captured ownership fields is
       * pointer reuse or relinking, not the exact entity we registered. */
      memset(entry, 0, sizeof(*entry));
      return NULL;
    }
    entry->transform = transform;
    entry->last_seen_frame = boz_presentation_frame;
    return entry;
  }
  return NULL;
}

/* The three bulb_glow entities are created only by CWunderWaffeBehaviour and
 * remain children of the first-person weapon.  Record just those exact GFX
 * emitter components as camera-relative so the existing mode-1 billboard
 * correction cannot affect world particles or another weapon effect. */
static int boz_register_wunderwaffe_bulb_entity(void *entity) {
  if (!entity || !boz_gfx_emitter_find_by_entity_addr) {
    return 0;
  }
  typedef void *(*BozGfxEmitterFindByEntityFn)(void *entity);
  void *emitter = ((BozGfxEmitterFindByEntityFn)
                       boz_gfx_emitter_find_by_entity_addr)(entity);
  if (!emitter) {
    return 0;
  }

  BozFpsMuzzleEmitter *entry = boz_fps_muzzle_emitter_entry(emitter);
  if (entry &&
      entry->kind == BOZ_TRACKED_GFX_EMITTER_WUNDERWAFFE_BULB &&
      entry->camera_relative) {
    return 0;
  }
  boz_register_fps_muzzle_emitter(
      emitter, entity, 1, BOZ_TRACKED_GFX_EMITTER_WUNDERWAFFE_BULB);
  return 1;
}

__attribute__((used, noinline)) static void
boz_wunderwaffe_behaviour_update_hook(void *behaviour, int update_arg1,
                                      int update_arg2) {
  typedef void (*BozWunderWaffeBehaviourUpdateFn)(void *behaviour,
                                                   int update_arg1,
                                                   int update_arg2);
  ((BozWunderWaffeBehaviourUpdateFn)
       boz_wunderwaffe_behaviour_update_addr)(behaviour, update_arg1,
                                               update_arg2);
  if (!behaviour) {
    return;
  }
  for (uint32_t i = 0u; i < BOZ_WUNDERWAFFE_BULB_GLOW_ENTITY_COUNT; ++i) {
    void *entity = *(void **)((uint8_t *)behaviour +
                              BOZ_WUNDERWAFFE_BULB_GLOW_ENTITY_OFFSET +
                              i * sizeof(void *));
    (void)boz_register_wunderwaffe_bulb_entity(entity);
  }
}

static int boz_fps_muzzle_fixed_component(float value, float scale,
                                           int32_t *output) {
  float converted = value * scale;
  if (!boz_float_is_finite(converted) ||
      (double)converted > 2147483647.0 ||
      (double)converted < -2147483648.0) {
    return 0;
  }
  *output = (int32_t)converted;
  return 1;
}

/* CIsRenderableGFXEmitter passes a cached CIwMat to CIwGFXEmitter for its
 * early culling calculation: nine basis values are 12-bit fixed point and the
 * three translations are integer world units.  This argument does not
 * transform mode-1 particle vertices.  Rebuild its presented equivalent from
 * raw_emitter * inverse(raw_camera) * presented_camera, preserving the
 * authoritative emitter and transform state. */
static int boz_prepare_fps_muzzle_culling_matrix_for_camera(
    BozFpsMuzzleEmitter *entry, const float raw_camera_world[12],
    const float presented_camera_world[12], int32_t output[12]) {
  if (!entry || !raw_camera_world || !presented_camera_world) {
    return 0;
  }

  float raw[12];
  if (!boz_read_transform_matrix(entry->transform, raw)) {
    return 0;
  }
  float camera_inverse[12];
  if (!boz_rigid_inverse(raw_camera_world, camera_inverse)) {
    return 0;
  }
  float camera_relative[12];
  float presented[12];
  boz_affine_multiply(raw, camera_inverse, camera_relative);
  boz_affine_multiply(camera_relative, presented_camera_world, presented);

  for (uint32_t i = 0u; i < 9u; ++i) {
    if (!boz_fps_muzzle_fixed_component(presented[i], 4096.0f,
                                        &output[i])) {
      return 0;
    }
  }
  for (uint32_t i = 9u; i < 12u; ++i) {
    if (!boz_fps_muzzle_fixed_component(presented[i], 1.0f, &output[i])) {
      return 0;
    }
  }
  return 1;
}

static int boz_prepare_fps_muzzle_culling_matrix(void *emitter,
                                                 int32_t output[12]) {
  BozFpsMuzzleEmitter *entry = boz_fps_muzzle_emitter_entry(emitter);
  if (!entry || !entry->camera_relative || !boz_active_camera_pose_valid ||
      boz_active_camera_pose_frame != boz_presentation_frame) {
    return 0;
  }
  return boz_prepare_fps_muzzle_culling_matrix_for_camera(
      entry, boz_active_camera_raw_world,
      boz_active_camera_presented_world, output);
}

/* The local muzzle and all three registered Wunderwaffe bulb definitions
 * are mode-1 GFX particles: each stored center is local to the current GX
 * model/view transform.  CIsRenderable's billboard branch
 * runs immediately before Render and constructs that GX model from BOZ's raw
 * camera, bypassing the ordinary model-presentation hook.  Preserve the exact
 * engine-authored billboard and replace only its camera root:
 *
 *   billboard_presented =
 *       billboard_raw * inverse(camera_raw) * camera_presented
 *
 * Moving the camera and its billboard by the same rigid transform preserves
 * every authored billboard mode, scale, local particle offset, and weapon
 * animation while bringing the flash into the presented camera time domain. */
static int boz_prepare_fps_muzzle_billboard_matrix(
    void *renderable, BozFpsMuzzleEmitter *entry, float raw_output[12],
    float presented_output[12]) {
  if (!renderable || !entry || !entry->camera_relative ||
      !raw_output || !presented_output ||
      !boz_active_camera_pose_valid ||
      boz_active_camera_pose_frame != boz_presentation_frame ||
      !boz_iwgx_state_global_addr) {
    return 0;
  }

  const uint8_t *renderable_bytes = (const uint8_t *)renderable;
  uint32_t billboard_flags =
      (uint32_t)renderable_bytes[BOZ_RENDERABLE_BILLBOARD_OFFSET] |
      ((uint32_t)renderable_bytes[BOZ_RENDERABLE_BILLBOARD_Y_OFFSET] << 8u) |
      ((uint32_t)renderable_bytes[BOZ_RENDERABLE_BILLBOARD_XZ_OFFSET] << 16u);
  if (!billboard_flags) {
    return 0;
  }

  void *particle_system = *(void *const *)(
      renderable_bytes + BOZ_GFX_EMITTER_OBJECT_OFFSET);
  void *definition = particle_system
                         ? *(void *const *)((const uint8_t *)particle_system +
                                           BOZ_GFX_PARTICLE_DEFINITION_OFFSET)
                         : NULL;
  uint32_t coordinate_mode =
      definition
          ? *(const uint32_t *)((const uint8_t *)definition +
                               BOZ_GFX_DEFINITION_COORDINATE_MODE_OFFSET)
          : UINT32_MAX;
  if (coordinate_mode != BOZ_GFX_DEFINITION_COORDINATE_MODE_MODEL) {
    return 0;
  }

  void *gx_state = *(void **)boz_iwgx_state_global_addr;
  if (!gx_state) {
    return 0;
  }
  const float *current_model =
      (const float *)((const uint8_t *)gx_state +
                      BOZ_IWGX_FLOAT_MODEL_MATRIX_OFFSET);
  for (uint32_t i = 0u; i < 12u; ++i) {
    if (!boz_float_is_finite(current_model[i])) {
      return 0;
    }
    raw_output[i] = current_model[i];
  }

  float camera_inverse[12];
  float camera_relative[12];
  if (!boz_rigid_inverse(boz_active_camera_raw_world, camera_inverse)) {
    return 0;
  }
  boz_affine_multiply(raw_output, camera_inverse, camera_relative);
  boz_affine_multiply(camera_relative, boz_active_camera_presented_world,
                      presented_output);
  for (uint32_t i = 0u; i < 12u; ++i) {
    if (!boz_float_is_finite(presented_output[i])) {
      return 0;
    }
  }

  return 1;
}

/* Exact semantic replacement for the local CWeaponBehaviour helper shared by
 * CSingleShotBehaviour and CAutomaticBehaviour.  BOZ discards the entity
 * returned by the muzzle-flash spawn.  Retain only the exact spawned entity's
 * GFX-emitter identity so its raw fixed-tick particle matrix can follow the
 * already-presented first-person weapon without affecting any world emitter. */
__attribute__((used, noinline)) static uintptr_t
boz_local_player_weapon_spawn_muzzle_hook(void *weapon_behaviour) {
  typedef void *(*BozWeaponBehaviourCurrentWeaponFn)(void *behaviour);
  void *player_weapon =
      ((BozWeaponBehaviourCurrentWeaponFn)
           boz_weapon_behaviour_current_weapon_addr)(weapon_behaviour);
  void *owner =
      *(void **)((uint8_t *)weapon_behaviour + sizeof(uint32_t));
  uintptr_t result = (uintptr_t)player_weapon;
  if (!owner || !player_weapon) {
    return result;
  }

  uint32_t muzzle_definition = *(const uint32_t *)(
      (const uint8_t *)player_weapon + BOZ_PLAYER_WEAPON_MUZZLE_FLASH_OFFSET);
  if (!muzzle_definition) {
    return result;
  }

  typedef void *(*BozSpawnDefinitionReferenceAsChildFn)(
      void *manager, void *parent_entity, uint32_t definition_reference,
      void *spawn_arg3, void *spawn_arg4, uint8_t spawn_arg5);
  void *spawn_manager = *(void **)boz_spawn_manager_global_addr;
  void *parent_entity = *(void **)((uint8_t *)owner +
                                   BOZ_WEAPON_OWNER_ENTITY_OFFSET);
  void *entity = ((BozSpawnDefinitionReferenceAsChildFn)
                      boz_spawn_definition_reference_as_child_addr)(
      spawn_manager, parent_entity, muzzle_definition, NULL, NULL, 0u);
  void *emitter = entity && boz_gfx_emitter_find_by_entity_addr
                      ? ((void *(*)(void *))
                             boz_gfx_emitter_find_by_entity_addr)(entity)
                      : NULL;
  boz_register_fps_muzzle_emitter(
      emitter, entity, 1, BOZ_TRACKED_GFX_EMITTER_LOCAL_MUZZLE);

  float muzzle_world_position[4] = {0.0f};
  typedef int (*BozPlayerWeaponMuzzleWorldPositionFn)(
      void *player_weapon, float output[4]);
  result = (uintptr_t)((BozPlayerWeaponMuzzleWorldPositionFn)
                           boz_player_weapon_muzzle_world_position_addr)(
      player_weapon, muzzle_world_position);
  if (result) {
    boz_queue_local_weapon_discharge(muzzle_world_position);
  }
  return result;
}

/* Exact semantic replacement for CRemotePlayerWeapon::SpawnMuzzleFlash.
 * This is the remote-player path; the local first-person weapon behaviours
 * use the separate helper above.  The first three calls and the scale
 * calculation match the guest function; registration is the only added
 * operation. */
__attribute__((used, noinline)) static void
boz_remote_player_weapon_spawn_muzzle_hook(void *remote_weapon,
                                           const void *player_weapon) {
  if (!remote_weapon || !player_weapon || !boz_spawn_manager_global_addr ||
      !boz_spawn_definition_reference_as_child_addr ||
      !boz_gfx_emitter_find_by_entity_addr ||
      !boz_gfx_emitter_set_scale_addr) {
    return;
  }
  uint32_t muzzle_definition = *(const uint32_t *)(
      (const uint8_t *)player_weapon + BOZ_PLAYER_WEAPON_MUZZLE_FLASH_OFFSET);
  if (!muzzle_definition) {
    return;
  }

  typedef void *(*BozSpawnDefinitionReferenceAsChildFn)(
      void *manager, void *parent_entity, uint32_t definition_reference,
      void *spawn_arg3, void *spawn_arg4, uint8_t spawn_arg5);
  void *spawn_manager = *(void **)boz_spawn_manager_global_addr;
  void *parent_entity = *(void **)((uint8_t *)remote_weapon +
                                   BOZ_WEAPON_OWNER_ENTITY_OFFSET);
  void *entity = ((BozSpawnDefinitionReferenceAsChildFn)
                      boz_spawn_definition_reference_as_child_addr)(
      spawn_manager, parent_entity, muzzle_definition, NULL, NULL, 0u);
  if (!entity) {
    return;
  }

  typedef void *(*BozGfxEmitterFindByEntityFn)(void *entity);
  void *emitter = ((BozGfxEmitterFindByEntityFn)
                       boz_gfx_emitter_find_by_entity_addr)(entity);
  if (!emitter) {
    return;
  }
  float scale = *(const float *)((const uint8_t *)emitter +
                                 BOZ_GFX_EMITTER_SCALE_OFFSET) *
                0.015625f;
  typedef void (*BozGfxEmitterSetScaleFn)(void *emitter, float scale);
  ((BozGfxEmitterSetScaleFn)boz_gfx_emitter_set_scale_addr)(emitter, scale);
  /* Remote-player emitters are world objects.  Retain their identity for the
   * existing lifecycle bookkeeping, but never apply the local camera-root
   * substitution used by the first-person muzzle flash. */
  boz_register_fps_muzzle_emitter(
      emitter, entity, 0, BOZ_TRACKED_GFX_EMITTER_REMOTE_MUZZLE);
}

/* Semantic replacement for CIsRenderableGFXEmitter::Render.  Unregistered and
 * world-space emitters receive the original cached matrix and GX state
 * byte-for-byte.  For exact camera-relative weapon emitters, the fixed matrix
 * corrects culling while the scoped GX substitution corrects the visible
 * mode-1 particle vertices. */
__attribute__((used, noinline)) static void
boz_gfx_emitter_render_hook(void *renderable) {
  if (!renderable) {
    return;
  }
  void *emitter = *(void **)((uint8_t *)renderable +
                             BOZ_GFX_EMITTER_OBJECT_OFFSET);
  if (!emitter ||
      (*(const uint8_t *)((const uint8_t *)renderable +
                          BOZ_GFX_EMITTER_FLAGS_OFFSET) &
      BOZ_GFX_EMITTER_RENDER_ENABLED) == 0u) {
    return;
  }

  BozFpsMuzzleEmitter *entry = boz_fps_muzzle_emitter_entry(renderable);
  const int32_t *matrix =
      (const int32_t *)((const uint8_t *)renderable +
                        BOZ_GFX_EMITTER_WORLD_MATRIX_OFFSET);
  int32_t presented[12];
  if (entry && entry->camera_relative &&
      boz_prepare_fps_muzzle_culling_matrix(renderable, presented)) {
    matrix = presented;
  }

  float raw_billboard[12];
  float presented_billboard[12];
  int billboard_corrected =
      boz_prepare_fps_muzzle_billboard_matrix(
          renderable, entry, raw_billboard, presented_billboard);
  typedef void (*BozGxSetModelMatrixFn)(const float matrix[12]);
  BozGxSetModelMatrixFn set_model_matrix =
      (BozGxSetModelMatrixFn)boz_gx_set_model_matrix_addr;
  if (billboard_corrected) {
    set_model_matrix(presented_billboard);
  }

  uintptr_t emitter_vtable = *(const uintptr_t *)emitter;
  uintptr_t render = *(const uintptr_t *)(
      emitter_vtable + BOZ_GFX_EMITTER_RENDER_VTABLE_OFFSET);
  typedef void (*BozGfxEmitterRenderFn)(void *emitter,
                                         const int32_t *world_matrix,
                                         int interpolation);
  ((BozGfxEmitterRenderFn)render)(emitter, matrix, -1);
  if (billboard_corrected) {
    set_model_matrix(raw_billboard);
  }
}

/* The scene manager owns CIsRenderable's secondary IRenderable subobject at
 * +0x20.  Its vtable needs the same adjustment performed by the guest thunk. */
__attribute__((used, naked)) static void
boz_gfx_emitter_render_irenderable_thunk_hook(void) {
  __asm__ volatile("sub.w r0, r0, #32\n"
                   "b.w boz_gfx_emitter_render_hook\n");
}

/* Dead Ops' CDOProjectileWeaponHandler owns a persistent muzzle-flash
 * transform and the weapon entity containing it.  Register both exact
 * transform identities at asset resolution, before their first rendered
 * frame.  This top-down path is separate from the transient local
 * CWeaponBehaviour GFX emitter used by first-person maps, and from the
 * CRemotePlayerWeapon path used for remote/third-person weapons. */
__attribute__((used, noinline)) static void
boz_register_projectile_weapon_presentation(void *muzzle_transform,
                                            void *handler) {
  (void)boz_register_explicit_camera_relative_transform(muzzle_transform);
  if (!handler || !boz_transform_find_by_entity_addr) {
    return;
  }
  void *weapon_entity =
      *(void **)((uint8_t *)handler +
                 BOZ_PROJECTILE_WEAPON_HANDLER_WEAPON_ENTITY_OFFSET);
  if (!weapon_entity) {
    return;
  }
  typedef void *(*BozTransformFindByEntityFn)(void *entity);
  void *weapon_transform = ((BozTransformFindByEntityFn)
                                boz_transform_find_by_entity_addr)(
      weapon_entity);
  (void)boz_register_explicit_camera_relative_transform(weapon_transform);
}

/* The asset resolver above is intentionally dirty-bit driven: after a weapon
 * has loaded it normally never runs again.  Refresh the two already-resolved
 * transform identities from the handler table's real outer-frame vslot.  The
 * original UpdateAll executes first, so any weapon switch completed during
 * this frame is observed.  No weapon state, visibility timer, asset, or
 * transform is changed here; this only records presentation ownership. */
__attribute__((used, noinline)) static int
boz_projectile_weapon_handler_update_all_hook(void *handler_table) {
  typedef int (*BozProjectileWeaponHandlerUpdateAllFn)(void *handler_table);
  int result =
      ((BozProjectileWeaponHandlerUpdateAllFn)
           boz_projectile_weapon_handler_update_all_addr)(handler_table);

  if (!handler_table || !boz_rbtree_next_node_addr) {
    return result;
  }
  uint8_t *sentinel =
      *(uint8_t **)((uint8_t *)handler_table +
                    BOZ_COMPONENT_TABLE_SENTINEL_OFFSET);
  if (!sentinel || ((uintptr_t)sentinel & 3u) != 0u) {
    return result;
  }
  uint8_t *node =
      *(uint8_t **)(sentinel + BOZ_RBTREE_SENTINEL_FIRST_OFFSET);
  typedef void *(*BozRbTreeNextNodeFn)(void *node);
  for (uint32_t visited = 0u;
       node && node != sentinel &&
       visited < BOZ_PROJECTILE_WEAPON_HANDLER_SCAN_LIMIT;
       ++visited) {
    void *handler =
        *(void **)(node + BOZ_RBTREE_NODE_VALUE_OFFSET);
    node = (uint8_t *)((BozRbTreeNextNodeFn)boz_rbtree_next_node_addr)(node);
    if (!handler) {
      continue;
    }
    uint8_t component_status =
        *(const uint8_t *)((const uint8_t *)handler +
                           BOZ_COMPONENT_STATUS_OFFSET);
    if ((component_status & BOZ_COMPONENT_STATUS_ACTIVE) == 0u ||
        (component_status & BOZ_COMPONENT_STATUS_DISABLED) != 0u) {
      continue;
    }
    void *muzzle_transform =
        *(void **)((uint8_t *)handler +
                   BOZ_PROJECTILE_WEAPON_HANDLER_MUZZLE_TRANSFORM_OFFSET);
    boz_register_projectile_weapon_presentation(muzzle_transform, handler);
  }
  return result;
}

static void boz_camera_rig_states_reset(void) {
  memset(boz_camera_rig_states, 0, sizeof(boz_camera_rig_states));
  memset(boz_confirmed_camera_rig_states, 0,
         sizeof(boz_confirmed_camera_rig_states));
  memset(boz_fps_muzzle_emitters, 0, sizeof(boz_fps_muzzle_emitters));
  boz_camera_rig_activity_frame = UINT32_MAX;
  boz_confirmed_camera_rig_state_count = 0u;
  boz_camera_rig_discovery_enabled = 1u;
  /* CDOProjectileWeaponHandler UpdateAll runs in component phase +0x20;
   * CPlayerController identifies a new camera in phase +0x28.  Therefore a
   * weapon/muzzle registration made earlier in this exact frame belongs to
   * the new camera and must survive the identity reset.  Older entries belong
   * to the previous map/player and are discarded. */
  uint32_t retained = 0u;
  for (uint32_t i = 0u;
       i < boz_explicit_camera_relative_transform_count; ++i) {
    BozExplicitCameraRelativeTransform *entry =
        &boz_explicit_camera_relative_transforms[i];
    if (entry->transform && entry->last_seen_frame == boz_presentation_frame) {
      if (retained != i) {
        boz_explicit_camera_relative_transforms[retained] = *entry;
      }
      retained++;
    }
  }
  if (retained < BOZ_EXPLICIT_CAMERA_RELATIVE_TRANSFORM_COUNT) {
    memset(&boz_explicit_camera_relative_transforms[retained], 0,
           (BOZ_EXPLICIT_CAMERA_RELATIVE_TRANSFORM_COUNT - retained) *
               sizeof(boz_explicit_camera_relative_transforms[0]));
  }
  boz_explicit_camera_relative_transform_count = retained;
  boz_explicit_camera_relative_transform_replacement = 0u;
}

static void boz_camera_rig_confirm(BozCameraRigState *state) {
  if (!state) {
    return;
  }
  state->confirmed = 1u;
  for (uint32_t i = 0u; i < boz_confirmed_camera_rig_state_count; ++i) {
    if (boz_confirmed_camera_rig_states[i] == state) {
      return;
    }
  }
  if (boz_confirmed_camera_rig_state_count <
      BOZ_CAMERA_RIG_CONFIRMED_CACHE_COUNT) {
    boz_confirmed_camera_rig_states[boz_confirmed_camera_rig_state_count++] =
        state;
  }
}

static BozCameraRigState *
boz_camera_rig_confirmed_state_for(void *transform) {
  for (uint32_t i = 0u; i < boz_confirmed_camera_rig_state_count; ++i) {
    BozCameraRigState *state = boz_confirmed_camera_rig_states[i];
    if (state && state->confirmed && state->transform == transform) {
      return state;
    }
  }
  return NULL;
}

/* Once both independently-owned physical first-person roots are live, every
 * crowd/world model takes only the confirmed-cache fast path.  Camera-child
 * renderables are still presented with the camera, but they do not consume
 * this quota: CotD creates four such near-camera transforms before submitting
 * its separately-owned right-hand/weapon root.  Counting those descendants
 * used to disable discovery before that root's first evidence sample. */
static int boz_camera_rig_discovery_is_enabled(void) {
  if (boz_camera_rig_activity_frame != boz_presentation_frame) {
    uint32_t active = 0u;
    uint32_t retained = 0u;
    for (uint32_t i = 0u; i < boz_confirmed_camera_rig_state_count; ++i) {
      BozCameraRigState *state = boz_confirmed_camera_rig_states[i];
      if (state && state->confirmed && state->transform) {
        boz_confirmed_camera_rig_states[retained++] = state;
        if (state->discovery_quota_member &&
            boz_presentation_frame - state->last_seen_frame <= 1u) {
          active++;
        }
      }
    }
    for (uint32_t i = retained;
         i < BOZ_CAMERA_RIG_CONFIRMED_CACHE_COUNT; ++i) {
      boz_confirmed_camera_rig_states[i] = NULL;
    }
    boz_confirmed_camera_rig_state_count = (uint8_t)retained;
    boz_camera_rig_discovery_enabled =
        active < BOZ_CAMERA_RIG_EXPECTED_ACTIVE_ROOTS;
    boz_camera_rig_activity_frame = boz_presentation_frame;
  }
  return boz_camera_rig_discovery_enabled != 0u;
}

static void boz_camera_rig_state_commit(BozCameraRigState *state,
                                        const float *relative,
                                        uint8_t result) {
  memcpy(state->relative, relative, sizeof(state->relative));
  memcpy(state->camera_world, boz_active_camera_raw_world,
         sizeof(state->camera_world));
  state->last_seen_frame = boz_presentation_frame;
  state->last_processed_frame = boz_presentation_frame;
  state->initialized = 1u;
  state->result_for_frame = result;
}

/* Return a model's raw-camera-local matrix only after proving that it belongs
 * to the coherent first-person presentation subtree.
 *
 * The near hand root is accepted immediately. Farther roots (the first-person
 * hierarchy places the right-hand/weapon/aim root about 2.3k units in
 * front of MainCamera) need two motion-bearing observations whose local pose
 * remains stable.  A world model can share the camera orientation while the
 * camera is idle, but when the player turns or walks its camera-local basis or
 * position moves with the camera delta and fails these ratio tests.  Once a
 * root has been proven, keep it by transform/owner identity: sprint lowering,
 * recoil, reloads and melee are legitimate large local-basis animations and
 * must not make an already-known view-model root fall back into discovery. */
static int boz_camera_relative_model_pose(void *transform, const float *matrix,
                                          float relative_out[12]) {
  if (!transform || !matrix || !relative_out) {
    return 0;
  }

  BozCameraRigState *state =
      boz_camera_rig_confirmed_state_for(transform);
  if (state) {
    void *current_owner =
        *(void **)((uint8_t *)transform + BOZ_TRANSFORM_OWNER_ENTITY_OFFSET);
    if (state->owner != current_owner) {
      state->confirmed = 0u;
      state->evidence = 0u;
      state->discovery_quota_member = 0u;
      state = NULL;
      boz_camera_rig_activity_frame = UINT32_MAX;
    }
  }
  if (state && state->initialized &&
      state->last_processed_frame == boz_presentation_frame) {
    if (state->result_for_frame) {
      memcpy(relative_out, state->relative, sizeof(state->relative));
    }
    return state->result_for_frame != 0u;
  }

  if (state) {
    float distance_squared =
        boz_pose_distance_squared(matrix, boz_active_camera_raw_world);
    if (!boz_float_is_finite(distance_squared)) {
      return 0;
    }
    int confirmed_valid =
      boz_presentation_frame - state->last_seen_frame <=
          BOZ_CAMERA_RIG_CONFIRMED_STALE_FRAMES &&
      distance_squared <=
          BOZ_CAMERA_RIG_CONFIRMED_MAX_POSITION_DELTA *
              BOZ_CAMERA_RIG_CONFIRMED_MAX_POSITION_DELTA;
    if (!confirmed_valid) {
      state->confirmed = 0u;
      state->evidence = 0u;
      state->discovery_quota_member = 0u;
      state->last_processed_frame = boz_presentation_frame;
      state->result_for_frame = 0u;
      boz_camera_rig_activity_frame = UINT32_MAX;
      return 0;
    }

    float camera_inverse[12];
    float relative[12];
    if (!boz_rigid_inverse(boz_active_camera_raw_world, camera_inverse)) {
      return 0;
    }
    boz_affine_multiply(matrix, camera_inverse, relative);
    boz_camera_rig_state_commit(state, relative, 1u);
    memcpy(relative_out, relative, sizeof(relative));
    return 1;
  }

  if (boz_is_explicit_camera_relative_transform(transform)) {
    void *owner =
        *(void **)((uint8_t *)transform + BOZ_TRANSFORM_OWNER_ENTITY_OFFSET);
    float distance_squared =
        boz_pose_distance_squared(matrix, boz_active_camera_raw_world);
    float candidate_maximum = BOZ_CAMERA_RIG_CANDIDATE_MAX_POSITION_DELTA;
    int hierarchy = owner && boz_transform_is_camera_descendant(transform);
    int camera_locked =
        owner && boz_float_is_finite(distance_squared) &&
        distance_squared <= candidate_maximum * candidate_maximum &&
        boz_pose_basis_tracks_camera(
            matrix, boz_active_camera_raw_world,
            BOZ_CAMERA_RIG_CANDIDATE_MIN_BASIS_DOT);
    if (hierarchy || camera_locked) {

      float camera_inverse[12];
      float relative[12];
      if (!boz_rigid_inverse(boz_active_camera_raw_world, camera_inverse)) {
        return 0;
      }
      boz_affine_multiply(matrix, camera_inverse, relative);
      state = boz_camera_rig_state_for(transform, owner, 1);
      if (state) {
        boz_camera_rig_confirm(state);
        state->evidence = BOZ_CAMERA_RIG_EVIDENCE_REQUIRED;
        state->discovery_quota_member = camera_locked && !hierarchy;
        boz_camera_rig_state_commit(state, relative, 1u);
      }
      memcpy(relative_out, relative, sizeof(relative));
      return 1;
    }

  }

  if (!boz_camera_rig_discovery_is_enabled()) {
    return 0;
  }

  void *owner =
      *(void **)((uint8_t *)transform + BOZ_TRANSFORM_OWNER_ENTITY_OFFSET);
  float distance_squared =
      boz_pose_distance_squared(matrix, boz_active_camera_raw_world);
  if (!boz_float_is_finite(distance_squared)) {
    return 0;
  }
  float candidate_maximum = BOZ_CAMERA_RIG_CANDIDATE_MAX_POSITION_DELTA;
  int candidate =
      owner && distance_squared <= candidate_maximum * candidate_maximum &&
      boz_pose_basis_tracks_camera(
          matrix, boz_active_camera_raw_world,
          BOZ_CAMERA_RIG_CANDIDATE_MIN_BASIS_DOT);
  int near_camera =
      distance_squared <=
          BOZ_CAMERA_RIG_MAX_POSITION_DELTA *
              BOZ_CAMERA_RIG_MAX_POSITION_DELTA &&
      boz_pose_basis_tracks_camera(matrix, boz_active_camera_raw_world,
                                   BOZ_CAMERA_RIG_MIN_BASIS_DOT);
  int hierarchy =
      owner &&
      distance_squared <=
          BOZ_CAMERA_RIG_CONFIRMED_MAX_POSITION_DELTA *
              BOZ_CAMERA_RIG_CONFIRMED_MAX_POSITION_DELTA &&
      boz_transform_is_camera_descendant(transform);
  if (!hierarchy && !near_camera && !candidate) {
    return 0;
  }

  state = boz_camera_rig_state_for(transform, owner, 1);
  if (state && state->initialized &&
      state->last_processed_frame == boz_presentation_frame) {
    if (state->result_for_frame) {
      memcpy(relative_out, state->relative, sizeof(state->relative));
    }
    return state->result_for_frame != 0u;
  }

  float camera_inverse[12];
  float relative[12];
  if (!boz_rigid_inverse(boz_active_camera_raw_world, camera_inverse)) {
    return 0;
  }
  boz_affine_multiply(matrix, camera_inverse, relative);

  if (!state) {
    if (hierarchy || near_camera) {
      memcpy(relative_out, relative, sizeof(relative));
      return 1;
    }
    return 0;
  }

  if (hierarchy || near_camera) {
    boz_camera_rig_confirm(state);
    state->evidence = BOZ_CAMERA_RIG_EVIDENCE_REQUIRED;
    state->discovery_quota_member = near_camera && !hierarchy;
    boz_camera_rig_state_commit(state, relative, 1u);
    memcpy(relative_out, relative, sizeof(relative));
    return 1;
  }

  uint32_t age = boz_presentation_frame - state->last_seen_frame;
  if (!state->initialized || age != 1u) {
    state->evidence = 0u;
    state->confirmed = 0u;
    state->discovery_quota_member = 0u;
    boz_camera_rig_state_commit(state, relative, 0u);
    return 0;
  }

  float camera_basis_delta = boz_basis_delta_squared(
      boz_active_camera_raw_world, state->camera_world);
  float camera_position_delta = boz_position_delta_squared(
      boz_active_camera_raw_world, state->camera_world);
  float relative_basis_delta =
      boz_basis_delta_squared(relative, state->relative);
  float relative_position_delta =
      boz_position_delta_squared(relative, state->relative);

  const float rotation_evidence =
      9.0f * BOZ_CAMERA_RIG_ROTATION_EVIDENCE_RMS *
      BOZ_CAMERA_RIG_ROTATION_EVIDENCE_RMS;
  const float translation_evidence =
      BOZ_CAMERA_RIG_TRANSLATION_EVIDENCE *
      BOZ_CAMERA_RIG_TRANSLATION_EVIDENCE;
  int camera_rotated = camera_basis_delta >= rotation_evidence;
  int camera_translated = camera_position_delta >= translation_evidence;

  const float relative_basis_floor =
      9.0f * BOZ_CAMERA_RIG_RELATIVE_BASIS_FLOOR_RMS *
      BOZ_CAMERA_RIG_RELATIVE_BASIS_FLOOR_RMS;
  const float relative_basis_ratio =
      BOZ_CAMERA_RIG_RELATIVE_BASIS_RATIO *
      BOZ_CAMERA_RIG_RELATIVE_BASIS_RATIO;
  int stable_basis =
      relative_basis_delta <= relative_basis_floor ||
      relative_basis_delta <= camera_basis_delta * relative_basis_ratio;

  float rotation_position_limit =
      BOZ_CAMERA_RIG_RELATIVE_POSITION_ROTATION_FLOOR *
      BOZ_CAMERA_RIG_RELATIVE_POSITION_ROTATION_FLOOR;
  float rotation_scaled_limit =
      distance_squared * (camera_basis_delta / 9.0f) *
      BOZ_CAMERA_RIG_RELATIVE_POSITION_ROTATION_RATIO *
      BOZ_CAMERA_RIG_RELATIVE_POSITION_ROTATION_RATIO;
  if (rotation_scaled_limit > rotation_position_limit) {
    rotation_position_limit = rotation_scaled_limit;
  }

  float translation_position_limit =
      BOZ_CAMERA_RIG_RELATIVE_POSITION_TRANSLATION_FLOOR *
      BOZ_CAMERA_RIG_RELATIVE_POSITION_TRANSLATION_FLOOR;
  float translation_scaled_limit =
      camera_position_delta *
      BOZ_CAMERA_RIG_RELATIVE_POSITION_TRANSLATION_RATIO *
      BOZ_CAMERA_RIG_RELATIVE_POSITION_TRANSLATION_RATIO;
  if (translation_scaled_limit > translation_position_limit) {
    translation_position_limit = translation_scaled_limit;
  }

  int stable =
      stable_basis &&
      (!camera_rotated ||
       relative_position_delta <= rotation_position_limit) &&
      (!camera_translated ||
       relative_position_delta <= translation_position_limit);
  if (camera_rotated || camera_translated) {
    if (stable) {
      if (state->evidence < BOZ_CAMERA_RIG_EVIDENCE_REQUIRED) {
        state->evidence++;
      }
    } else {
      state->evidence = 0u;
    }
  }
  if (state->evidence >= BOZ_CAMERA_RIG_EVIDENCE_REQUIRED) {
    state->discovery_quota_member = 1u;
    boz_camera_rig_confirm(state);
    boz_camera_rig_activity_frame = UINT32_MAX;
  }

  uint8_t result = state->confirmed != 0u;
  boz_camera_rig_state_commit(state, relative, result);
  if (result) {
    memcpy(relative_out, relative, sizeof(relative));
  }
  return result;
}

static int boz_basis_changed(const float *a, const float *b) {
  for (uint32_t i = 0; i < 9u; ++i) {
    if (boz_absf(a[i] - b[i]) > BOZ_PRESENTATION_BASIS_EPSILON) {
      return 1;
    }
  }
  return 0;
}

static int boz_position_changed(const float *a, const float *b) {
  for (uint32_t i = 9u; i < 12u; ++i) {
    if (boz_absf(a[i] - b[i]) > BOZ_PRESENTATION_POSITION_EPSILON) {
      return 1;
    }
  }
  return 0;
}

static int boz_basis_step_is_hard_snap(const float *a, const float *b) {
  for (uint32_t i = 0; i < 9u; ++i) {
    if (boz_absf(a[i] - b[i]) > BOZ_PRESENTATION_MAX_BASIS_STEP) {
      return 1;
    }
  }
  return 0;
}

static int boz_position_step_is_hard_snap(const float *a, const float *b) {
  float dx = a[9] - b[9];
  float dy = a[10] - b[10];
  float dz = a[11] - b[11];
  float maximum_squared = BOZ_PRESENTATION_MAX_POSITION_STEP * BOZ_PRESENTATION_MAX_POSITION_STEP;
  return dx * dx + dy * dy + dz * dz > maximum_squared;
}

static uint32_t boz_hash_identity(void *identity, uint32_t kind, uint32_t variant) {
  uint32_t value = (uint32_t)(uintptr_t)identity;
  value = (value >> 4) ^ (value >> 17) ^ (kind * 0x9e3779b9u) ^ (variant * 0x7f4a7c15u);
  value *= 0x85ebca6bu;
  value ^= value >> 13;
  return value;
}

static BozPresentationState *boz_presentation_state_for(void *identity, uint32_t kind, uint32_t variant) {
  uint32_t start = boz_hash_identity(identity, kind, variant) & (BOZ_PRESENTATION_STATE_COUNT - 1u);
  BozPresentationState *oldest = NULL;
  uint32_t oldest_age = 0;

  for (uint32_t probe = 0; probe < BOZ_PRESENTATION_STATE_PROBES; ++probe) {
    BozPresentationState *state = &boz_presentation_states[(start + probe) & (BOZ_PRESENTATION_STATE_COUNT - 1u)];
    if (state->identity == identity && state->kind == kind && state->variant == variant) {
      return state;
    }
    if (!state->identity) {
      memset(state, 0, sizeof(*state));
      state->identity = identity;
      state->kind = kind;
      state->variant = variant;
      return state;
    }

    uint32_t age = boz_presentation_frame - state->last_seen_frame;
    if (!oldest || age > oldest_age) {
      oldest = state;
      oldest_age = age;
    }
  }

  if (!oldest) {
    return NULL;
  }
  memset(oldest, 0, sizeof(*oldest));
  oldest->identity = identity;
  oldest->kind = kind;
  oldest->variant = variant;
  return oldest;
}

static BozPlayerMotionState *boz_player_motion_state_for(void *controller, int create) {
  BozPlayerMotionState *oldest = NULL;
  uint32_t oldest_age = 0u;

  for (uint32_t i = 0; i < BOZ_PLAYER_MOTION_STATE_COUNT; ++i) {
    BozPlayerMotionState *state = &boz_player_motion_states[i];
    if (state->controller == controller) {
      return state;
    }
    if (!state->controller) {
      if (!create) {
        continue;
      }
      memset(state, 0, sizeof(*state));
      state->controller = controller;
      return state;
    }

    uint32_t age = boz_presentation_frame - state->last_seen_frame;
    if (!oldest || age > oldest_age) {
      oldest = state;
      oldest_age = age;
    }
  }

  if (!create || !oldest) {
    return NULL;
  }
  memset(oldest, 0, sizeof(*oldest));
  oldest->controller = controller;
  return oldest;
}

static BozActorMotionState *boz_actor_motion_state_for(void *transform,
                                                        int create) {
  if (!transform) {
    return NULL;
  }
  uint32_t value = (uint32_t)(uintptr_t)transform;
  uint32_t start =
      ((value >> 4u) ^ (value >> 13u) ^ (value >> 21u)) &
      (BOZ_ACTOR_MOTION_STATE_COUNT - 1u);
  BozActorMotionState *oldest = NULL;
  uint32_t oldest_age = 0u;

  for (uint32_t probe = 0u; probe < BOZ_ACTOR_MOTION_STATE_PROBES; ++probe) {
    BozActorMotionState *state =
        &boz_actor_motion_states[(start + probe) &
                                 (BOZ_ACTOR_MOTION_STATE_COUNT - 1u)];
    if (state->transform == transform) {
      return state;
    }
    if (!state->transform) {
      if (!create) {
        continue;
      }
      memset(state, 0, sizeof(*state));
      state->transform = transform;
      return state;
    }
    uint32_t age = boz_presentation_frame - state->last_update_frame;
    if (!oldest || age > oldest_age) {
      oldest = state;
      oldest_age = age;
    }
  }

  if (!create || !oldest) {
    return NULL;
  }
  memset(oldest, 0, sizeof(*oldest));
  oldest->transform = transform;
  return oldest;
}

static void boz_actor_motion_register(void *transform) {
  BozActorMotionState *state = boz_actor_motion_state_for(transform, 1);
  if (state) {
    state->last_update_frame = boz_presentation_frame;
  }
}

/* This vtable hook leaves baddie AI, animation, collision, networking, and the
 * authoritative CIsTransform untouched.  It merely records which transform is
 * owned by a live baddie motion controller so the render hook can smooth only
 * those roots rather than testing every world renderable. */
__attribute__((used, noinline)) static void
boz_baddie_motion_update_hook(void *self) {
  typedef void (*BozBaddieMotionUpdateFn)(void *self);
  ((BozBaddieMotionUpdateFn)boz_baddie_motion_update_addr)(self);
  void *transform = self ? *(void **)((uint8_t *)self +
                                      BOZ_BADDIE_MOTION_TRANSFORM_OFFSET)
                         : NULL;
  boz_actor_motion_register(transform);
}

static int boz_read_transform_matrix(void *transform, float out[12]) {
  if (!transform) {
    return 0;
  }
  if (!boz_transform_ensure_current_addr) {
    return 0;
  }
  typedef void (*BozTransformEnsureCurrentFn)(void *transform);
  ((BozTransformEnsureCurrentFn)boz_transform_ensure_current_addr)(transform);
  const float *matrix =
      (const float *)((const uint8_t *)transform + BOZ_TRANSFORM_WORLD_MATRIX_OFFSET);
  for (uint32_t i = 0; i < 12u; ++i) {
    if (!boz_float_is_finite(matrix[i])) {
      return 0;
    }
    out[i] = matrix[i];
  }
  return 1;
}

/* Execute fun_CHUDManager_PlaceEntityDirectionalIndicator without re-entering
 * the capture hook.  Its original first eight bytes are a core-register push
 * followed by VPUSH D8-D14; after replaying them, the unmodified function body
 * sees the exact original register and stack-argument layout. */
__attribute__((used, naked)) static int
boz_hud_directional_indicator_place_original(
    void *hud_manager, const int16_t *atlas_rect, void *indicator_entity_slot,
    float angle, float alpha, int use_hud_icons) {
  __asm__ volatile("push.w {r4-r11, lr}\n"
                   "vpush {d8-d14}\n"
                   "ldr r12, =boz_hud_directional_indicator_place_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

/* The atlas rectangle belongs to the caller's stack frame, so copy it while
 * the CHUD placement call is live.  The four-word entity slot is
 * also borrowed: existing indicators pass stable list-node+8, but BOZ passes
 * SP+8 while staging a new indicator and copies it into the list only after
 * this call returns.  Copy the entity identity and never retain the slot. */
__attribute__((used, noinline)) static void
boz_capture_hud_directional_indicator(
    void *hud_manager, const int16_t *atlas_rect, void *indicator_entity_slot,
    float angle, float alpha, int use_hud_icons) {
  if (!hud_manager || !atlas_rect || !indicator_entity_slot) {
    return;
  }
  void *entity = *(void **)((uint8_t *)indicator_entity_slot +
                            BOZ_HUD_INDICATOR_ENTITY_OFFSET);
  if (!entity) {
    return;
  }

  BozHudDirectionalIndicatorState *state = NULL;
  for (uint32_t i = 0u; i < boz_hud_directional_indicator_count; ++i) {
    if (boz_hud_directional_indicators[i].entity == entity &&
        boz_hud_directional_indicators[i].hud_manager == hud_manager) {
      state = &boz_hud_directional_indicators[i];
      break;
    }
  }
  if (!state) {
    if (boz_hud_directional_indicator_count <
        BOZ_HUD_DIRECTIONAL_INDICATOR_COUNT) {
      state = &boz_hud_directional_indicators
                   [boz_hud_directional_indicator_count++];
    } else {
      /* Retain angle history by identity across CHUD rebuilds, but reclaim
       * the oldest identity if the fixed-size table is full. */
      uint32_t oldest = 0u;
      uint32_t oldest_age = 0u;
      for (uint32_t i = 0u;
           i < BOZ_HUD_DIRECTIONAL_INDICATOR_COUNT; ++i) {
        uint32_t age = boz_presentation_frame -
                       boz_hud_directional_indicators[i].captured_frame;
        if (i == 0u || age > oldest_age) {
          oldest = i;
          oldest_age = age;
        }
      }
      state = &boz_hud_directional_indicators[oldest];
    }
    memset(state, 0, sizeof(*state));
  }

  uint32_t captured_age = boz_presentation_frame - state->captured_frame;
  /* CHUD places every live arrow every outer frame, but it consumes a sample
   * list rebuilt by CNotableEntManager only on that system's fixed update.
   * Repeated placement calls must leave the previous/current pair intact;
   * treating each duplicate as a new sample collapses the pair on the very
   * next frame and makes the arrow appear frozen between 15.625 Hz updates. */
  int new_sample =
      state->sample_generation !=
          boz_notable_indicator_sample_generation;
  if (!state->angle_initialized ||
      captured_age > BOZ_HUD_DIRECTIONAL_INDICATOR_STALE_FRAMES) {
    state->previous_angle = angle;
    state->current_angle = angle;
    memset(&state->angle_track, 0, sizeof(state->angle_track));
    state->angle_initialized = 1u;
  } else if (new_sample) {
    state->previous_angle = state->current_angle;
    state->current_angle =
        state->previous_angle +
        boz_normalize_angle(angle - state->previous_angle);
    state->angle_track.active =
        boz_absf(state->current_angle - state->previous_angle) > 0.000001f;
    if (state->angle_track.active) {
      BozPlayerMotionState *player_state =
          boz_player_motion_state_for(boz_active_player_controller, 0);
      uint32_t phase_count =
          boz_notable_indicator_sample_channel == 1u
              ? BOZ_PRESENTATION_PHASE_COUNT
              : (boz_notable_indicator_sample_channel == 2u
                     ? BOZ_MATERIAL_PRESENTATION_PHASE_COUNT
                     : 0u);
      if (phase_count != 0u &&
          boz_notable_indicator_sample_phase < phase_count &&
          boz_notable_indicator_sample_director && player_state &&
          player_state->director ==
              boz_notable_indicator_sample_director) {
        /* Director interpolation phase is the slot following the component's
         * update phase, exactly as for the player-root snapshot pair.  The
         * hook records the actual enclosing clock channel, so this selects
         * the matching phase count instead of inferring it from CHUD timing. */
        state->angle_track.phase =
            (uint8_t)((boz_notable_indicator_sample_phase + 1u) %
                      phase_count);
        state->angle_track.phase_valid = 1u;
        state->angle_track.confidence =
            BOZ_PRESENTATION_CONFIDENCE_REQUIRED;
        state->sample_channel =
            (uint8_t)boz_notable_indicator_sample_channel;
      } else {
        state->angle_track.phase_valid = 0u;
        state->angle_track.confidence = 0u;
        state->sample_channel = UINT8_MAX;
      }
    }
  }

  state->hud_manager = hud_manager;
  state->entity = entity;
  state->captured_frame = boz_presentation_frame;
  state->sample_generation =
      boz_notable_indicator_sample_generation;
  state->sample_director = boz_notable_indicator_sample_director;
  state->sample_tick_serial =
      boz_notable_indicator_sample_tick_serial;
  memcpy(state->atlas_rect, atlas_rect, sizeof(state->atlas_rect));
  state->alpha = alpha;
  state->use_hud_icons = use_hud_icons != 0;
}

/* CHUD consumes and places the current CNotableEntManager sample list.  It does
 * not author a new angle generation: repeated outer-frame calls must preserve
 * the pair published by boz_notable_ent_manager_update_hook.  Replay resolves
 * a live active node every frame, so retired indicators are never resurrected. */
__attribute__((used, noinline)) static int
boz_hud_manager_update_hook(void *hud_manager) {
  boz_hud_directional_indicator_last_replay_frame = UINT32_MAX;
  typedef int (*BozHudManagerUpdateFn)(void *hud_manager);
  int result =
      ((BozHudManagerUpdateFn)boz_hud_manager_update_addr)(hud_manager);
  return result;
}

/* Publish one generation only after CNotableEntManager has finished rebuilding
 * its {entity, alpha, relative-angle} sample list.  The surrounding director
 * hook supplies the authoritative fixed-clock identity even though CHUD
 * consumes the list later, outside that fixed-tick call stack. */
__attribute__((used, noinline)) static void
boz_notable_ent_manager_update_hook(void *system_static_subobject) {
  void *sample_director = boz_current_fixed_tick_director;
  uint32_t sample_channel = boz_current_fixed_tick_channel;
  uint32_t sample_phase = boz_current_fixed_tick_phase;
  uint32_t sample_tick_serial = boz_current_fixed_tick_serial;

  typedef void (*BozNotableEntManagerUpdateFn)(
      void *system_static_subobject);
  ((BozNotableEntManagerUpdateFn)boz_notable_ent_manager_update_addr)(
      system_static_subobject);

  boz_notable_indicator_sample_director = sample_director;
  boz_notable_indicator_sample_channel = sample_channel;
  boz_notable_indicator_sample_phase = sample_phase;
  boz_notable_indicator_sample_tick_serial = sample_tick_serial;
  boz_notable_indicator_sample_generation++;
  if (boz_notable_indicator_sample_generation == 0u) {
    boz_notable_indicator_sample_generation = 1u;
    for (uint32_t i = 0u; i < boz_hud_directional_indicator_count; ++i) {
      boz_hud_directional_indicators[i].sample_generation = 0u;
    }
  }

}

/* Resolve the live heap record at replay time.  CHUD's list node is
 * {next, prev, entity, creature_icon, arrow, active}; the placement helper
 * receives node+8.  This deliberately scans by entity instead of retaining
 * the borrowed helper argument: every newly created indicator uses the same
 * stack staging address before BOZ copies it into its permanent list node. */
static void *boz_resolve_live_hud_directional_indicator_slot(
    const BozHudDirectionalIndicatorState *state) {
  if (!state || !state->hud_manager || !state->entity) {
    return NULL;
  }

  uint8_t *sentinel = *(uint8_t **)((uint8_t *)state->hud_manager +
                                    BOZ_HUD_MANAGER_INDICATOR_LIST_OFFSET);
  if (!sentinel || (((uintptr_t)sentinel & 3u) != 0u)) {
    return NULL;
  }

  uint8_t *node = *(uint8_t **)sentinel;
  for (uint32_t visited = 0u;
       visited < BOZ_HUD_INDICATOR_LIST_SCAN_LIMIT; ++visited) {
    if (node == sentinel) {
      return NULL;
    }
    if (!node || (((uintptr_t)node & 3u) != 0u)) {
      return NULL;
    }

    uint8_t *slot = node + BOZ_HUD_INDICATOR_NODE_SLOT_OFFSET;
    if (*(void **)(slot + BOZ_HUD_INDICATOR_ENTITY_OFFSET) == state->entity &&
        *(const uint8_t *)(slot + BOZ_HUD_INDICATOR_ACTIVE_OFFSET)) {
      return slot;
    }

    uint8_t *next = *(uint8_t **)node;
    if (next == node) {
      return NULL;
    }
    node = next;
  }
  return NULL;
}

static int boz_hud_directional_indicator_alpha(
    const BozHudDirectionalIndicatorState *state, float *alpha_out) {
  if (!state || !alpha_out || !state->angle_track.active ||
      !state->angle_track.phase_valid ||
      state->angle_track.confidence <
          BOZ_PRESENTATION_CONFIDENCE_REQUIRED) {
    return 0;
  }

  uint8_t phase_mask = (uint8_t)(1u << state->angle_track.phase);
  if (state->sample_channel == 2u) {
    if (state->angle_track.phase >=
            BOZ_MATERIAL_PRESENTATION_PHASE_COUNT ||
        state->sample_director != boz_clock2_sample_director ||
        (boz_clock2_alpha_valid_mask & phase_mask) == 0u) {
      return 0;
    }
    *alpha_out = boz_clampf(
        boz_clock2_phase_alpha[state->angle_track.phase], 0.0f, 1.0f);
    return 1;
  }

  if (state->sample_channel == 1u) {
    BozPlayerMotionState *player_state =
        boz_player_motion_state_for(boz_active_player_controller, 0);
    if (state->angle_track.phase >= BOZ_PRESENTATION_PHASE_COUNT ||
        !player_state ||
        state->sample_director != player_state->director ||
        (boz_clock1_alpha_valid_mask & phase_mask) == 0u) {
      return 0;
    }
    *alpha_out = boz_clampf(
        boz_clock1_phase_alpha[state->angle_track.phase], 0.0f, 1.0f);
    return 1;
  }
  return 0;
}

static float boz_present_hud_directional_indicator_angle(
    const BozHudDirectionalIndicatorState *state) {
  if (!state || !state->angle_initialized) {
    return 0.0f;
  }

  /* CNotableEntManager has already reduced the authoritative player/entity
   * transforms to this signed camera-relative scalar.  Re-reading newer live
   * transforms here mixes time domains and was the source of the A/B arrow
   * positions.  Interpolate only the two consecutive authored scalars, along
   * the shortest angular arc, using the fixed-clock phase learned from their
   * actual change cadence. */
  float angle = state->current_angle;
  float alpha = 1.0f;
  if (boz_hud_directional_indicator_alpha(state, &alpha)) {
    angle = state->previous_angle +
            boz_normalize_angle(state->current_angle -
                                state->previous_angle) *
                alpha;
  }
  return boz_normalize_angle(angle);
}

static void boz_replay_hud_directional_indicators(void) {
  if (!boz_active_camera_pose_valid ||
      boz_active_camera_pose_frame != boz_presentation_frame ||
      boz_hud_directional_indicator_last_replay_frame ==
          boz_presentation_frame) {
    return;
  }
  boz_hud_directional_indicator_last_replay_frame = boz_presentation_frame;

  for (uint32_t i = 0u; i < boz_hud_directional_indicator_count; ++i) {
    BozHudDirectionalIndicatorState *state =
        &boz_hud_directional_indicators[i];
    if (!state->hud_manager || !state->entity ||
        boz_presentation_frame - state->captured_frame >
            BOZ_HUD_DIRECTIONAL_INDICATOR_STALE_FRAMES) {
      continue;
    }
    /* Resolve before transform lookup as well as before placement.  If CHUD
     * has retired the entity or either UI element, no live active node will
     * exist and the entire presentation replay is skipped. */
    void *live_indicator_slot =
        boz_resolve_live_hud_directional_indicator_slot(state);
    if (!live_indicator_slot) {
      continue;
    }
    float angle = boz_present_hud_directional_indicator_angle(state);
    boz_hud_directional_indicator_place_original(
        state->hud_manager, state->atlas_rect, live_indicator_slot, angle,
        state->alpha,
        state->use_hud_icons);
  }
}

/* Controller+0x168 is an inferred FPS layout field, not a type-safe component
 * handle.  Dead Ops places an embedded CIsCollisionSphere at that same offset;
 * calling CIsTransform::EnsureMatrixCurrent on it overwrote the Bullet shape
 * vtable with two affine matrices.  CPlayerController's component-binding
 * routine obtains this field with CIsTransform_FindByEntity(controller+0x0C).
 * Repeat that exact registry relationship before dereferencing the inferred
 * candidate, then verify the concrete primary CIsTransform vptr before any
 * mutating transform method is allowed to see it. */
static void *boz_validated_player_transform(void *controller) {
  if (!controller || !boz_transform_primary_vtable_addr ||
      !boz_transform_find_by_entity_addr) {
    return NULL;
  }
  void *controller_entity = *(void **)((uint8_t *)controller +
                                       BOZ_PLAYER_CONTROLLER_ENTITY_OFFSET);
  void *candidate = *(void **)((uint8_t *)controller +
                               BOZ_PLAYER_CONTROLLED_TRANSFORM_OFFSET);
  typedef void *(*BozTransformFindByEntityFn)(void *entity);
  void *registered_transform =
      controller_entity
          ? ((BozTransformFindByEntityFn)boz_transform_find_by_entity_addr)(
                controller_entity)
          : NULL;
  if (!controller_entity || !candidate ||
      ((uintptr_t)candidate & (sizeof(void *) - 1u)) != 0u ||
      registered_transform != candidate) {
    return NULL;
  }
  if (*(const uintptr_t *)candidate != boz_transform_primary_vtable_addr) {
    return NULL;
  }
  return candidate;
}

static int boz_read_player_transform(void *controller, float out[12]) {
  if (!controller) {
    return 0;
  }
  void *transform = boz_validated_player_transform(controller);
  /* Capture the actual world-space snapshots used to build MainCamera.  The
   * controlled transform is normally unparented, but using its current world
   * matrix also keeps the presentation delta correct during scripted parent
   * changes and moving-platform attachment. */
  return boz_read_transform_matrix(transform, out);
}

/* Resolve the player's exact CIsHierarchy parent and express its world pose in
 * that parent's local space.  BOZ attaches riders by hierarchy (for example,
 * CLunarLander converts the rider world transform to local before linking it),
 * so world snapshots include both child simulation and a later outer-frame
 * support motion.  Keeping the fixed snapshots local lets presentation smooth
 * only the child while the current support pose remains immediate. */
static int boz_read_player_motion_sample(
    void *controller, float player_world[12], float sample[12],
    void **parent_hierarchy_out, void **parent_transform_out,
    float parent_world[12]) {
  if (!controller || !player_world || !sample || !parent_hierarchy_out ||
      !parent_transform_out || !parent_world ||
      !boz_read_player_transform(controller, player_world)) {
    return 0;
  }

  *parent_hierarchy_out = NULL;
  *parent_transform_out = NULL;
  memcpy(sample, player_world, 12u * sizeof(float));
  memset(parent_world, 0, 12u * sizeof(float));
  if (!boz_hierarchy_find_by_entity_addr) {
    return 1;
  }

  void *player_transform = boz_validated_player_transform(controller);
  void *player_entity =
      player_transform
          ? *(void **)((uint8_t *)player_transform +
                       BOZ_TRANSFORM_OWNER_ENTITY_OFFSET)
          : NULL;
  if (!player_entity) {
    return 1;
  }
  typedef void *(*BozHierarchyFindByEntityFn)(void *entity);
  void *player_hierarchy =
      ((BozHierarchyFindByEntityFn)boz_hierarchy_find_by_entity_addr)(
          player_entity);
  void *parent_hierarchy =
      player_hierarchy
          ? *(void **)((uint8_t *)player_hierarchy +
                       BOZ_HIERARCHY_PARENT_OFFSET)
          : NULL;
  if (!parent_hierarchy) {
    return 1;
  }
  void *parent_transform =
      *(void **)((uint8_t *)parent_hierarchy +
                 BOZ_HIERARCHY_TRANSFORM_OFFSET);
  float parent_inverse[12];
  if (!parent_transform ||
      !boz_read_transform_matrix(parent_transform, parent_world) ||
      !boz_rigid_inverse(parent_world, parent_inverse)) {
    return 0;
  }

  /* CIw row-vector convention: local = world * inverse(parent). */
  boz_affine_multiply(player_world, parent_inverse, sample);
  *parent_hierarchy_out = parent_hierarchy;
  *parent_transform_out = parent_transform;
  return 1;
}

/* Resolve the zombie's render transform from its owner entity through BOZ's
 * actual CIsTransform registry.  Controller +0xF0 is populated through a
 * different component registry and is not a CIsTransform, despite being a
 * valid object pointer.  Reading its +0x38 bytes as a world matrix therefore
 * can otherwise produce finite-looking matrices from stale ownership. */

__attribute__((used, noinline)) static void boz_fixed_tick_finish(void) {
  boz_current_fixed_tick_director = NULL;
  boz_current_fixed_tick_channel = UINT32_MAX;
  boz_current_fixed_tick_phase = UINT32_MAX;
}

/* R5 at CPlayerController_FixedPhaseUpdate's sole call site is the exact
 * two-phase clock slot.  Capturing the complete pre- and post-tick player-root
 * transforms here keeps the last two real simulation snapshots even when BOZ
 * performs multiple catch-up ticks during one outer frame. */
__attribute__((used, noinline)) static void boz_player_fixed_update_begin(void *controller, uint32_t update_phase) {
  if (!controller) {
    return;
  }
  BozPlayerMotionState *state = boz_player_motion_state_for(controller, 1);
  if (!state) {
    return;
  }

  if (state->director != boz_current_fixed_tick_director) {
    /* Do not blend a newly selected player/director against fractions left by
     * a menu, frontend, or prior gameplay director. */
    if (!boz_active_player_controller ||
        controller == boz_active_player_controller) {
      memset(boz_clock1_phase_alpha, 0, sizeof(boz_clock1_phase_alpha));
      memset(boz_clock1_previous_phase_alpha, 0,
             sizeof(boz_clock1_previous_phase_alpha));
      boz_clock1_alpha_valid_mask = 0u;
      boz_clock1_wrapped_mask = 0u;
    }
    state->director = boz_current_fixed_tick_director;
  }
  state->update_phase = (uint8_t)(update_phase & (BOZ_PRESENTATION_PHASE_COUNT - 1u));
  state->last_seen_frame = boz_presentation_frame;
  if (!state->initialized) {
    float player_world[12];
    float matrix[12];
    float parent_world[12];
    void *parent_hierarchy = NULL;
    void *parent_transform = NULL;
    if (boz_read_player_motion_sample(
            controller, player_world, matrix, &parent_hierarchy,
            &parent_transform, parent_world)) {
      memcpy(state->previous, matrix, sizeof(matrix));
      memcpy(state->current, matrix, sizeof(matrix));
      memcpy(state->output, matrix, sizeof(matrix));
      state->parent_hierarchy = parent_hierarchy;
      state->parent_transform = parent_transform;
      state->initialized = 1u;
    }
  }
}

__attribute__((used, noinline)) static void boz_player_fixed_update_finish(void *controller) {
  BozPlayerMotionState *state = boz_player_motion_state_for(controller, 0);
  float player_world[12];
  float matrix[12];
  float parent_world[12];
  void *parent_hierarchy = NULL;
  void *parent_transform = NULL;
  if (!state ||
      !boz_read_player_motion_sample(
          controller, player_world, matrix, &parent_hierarchy,
          &parent_transform, parent_world)) {
    return;
  }

  state->last_seen_frame = boz_presentation_frame;
  state->alpha_phase = (uint8_t)((state->update_phase + 1u) & (BOZ_PRESENTATION_PHASE_COUNT - 1u));
  int parent_changed =
      state->parent_hierarchy != parent_hierarchy ||
      state->parent_transform != parent_transform;
  if (!state->initialized || parent_changed) {
    memcpy(state->previous, matrix, sizeof(matrix));
    memcpy(state->current, matrix, sizeof(matrix));
    memcpy(state->output, matrix, sizeof(matrix));
    state->parent_hierarchy = parent_hierarchy;
    state->parent_transform = parent_transform;
    state->initialized = 1u;
    state->active = 0u;
    return;
  }

  state->parent_hierarchy = parent_hierarchy;
  state->parent_transform = parent_transform;

  int basis_changed = boz_basis_changed(state->current, matrix);
  int position_changed = boz_position_changed(state->current, matrix);
  if (boz_basis_step_is_hard_snap(state->current, matrix) ||
      boz_position_step_is_hard_snap(state->current, matrix)) {
    memcpy(state->previous, matrix, sizeof(matrix));
    memcpy(state->current, matrix, sizeof(matrix));
    memcpy(state->output, matrix, sizeof(matrix));
    state->active = 0u;
  } else if (basis_changed || position_changed) {
    memcpy(state->previous, state->current, sizeof(state->previous));
    memcpy(state->current, matrix, sizeof(matrix));
    state->active = 1u;
  } else {
    memcpy(state->previous, state->current, sizeof(state->previous));
    memcpy(state->current, matrix, sizeof(matrix));
    state->active = 0u;
  }
}

__attribute__((used, noinline)) static void boz_player_camera_finalize_begin(void *controller) {
  boz_cheats_on_player_controller_ready(controller);
  void *player = controller ? *(void **)((uint8_t *)controller + BOZ_PLAYER_CONTROLLER_PLAYER_OFFSET) : NULL;
  void *camera = player ? *(void **)((uint8_t *)player + BOZ_PLAYER_CAMERA_OFFSET) : NULL;
  void *camera_transform =
      player ? *(void **)((uint8_t *)player + BOZ_PLAYER_CAMERA_TRANSFORM_OFFSET) : NULL;
  if (controller != boz_active_player_controller ||
      camera != boz_active_player_camera ||
      camera_transform != boz_active_player_camera_transform) {
    boz_camera_rig_states_reset();
  }
  boz_active_player_controller = controller;
  boz_active_player_camera = camera;
  boz_active_player_camera_transform = camera_transform;
  boz_active_player_seen_frame = boz_presentation_frame;

  /* This hook runs after the player's fixed and outer-frame movement passes,
   * but before CPlayerController adds the current head-bob offset and composes
   * MainCamera.  Keep that exact bob-free world pose as the presentation
   * anchor.  Expressing the rendered camera relative to the later, bobbed
   * player root cancels the authored bob entirely; expressing it relative to
   * this pose preserves bob, recoil, scripted camera offsets, and every other
   * transform applied by the finalizer while replacing only the fixed-rate
   * player motion beneath them. */
  BozPlayerMotionState *state = boz_player_motion_state_for(controller, 1);
  if (state) {
    float player_world[12];
    float local[12];
    float parent_world[12];
    void *parent_hierarchy = NULL;
    void *parent_transform = NULL;
    state->pre_finalize_valid = 0u;
    if (boz_read_player_motion_sample(
            controller, player_world, local, &parent_hierarchy,
            &parent_transform, parent_world)) {
      memcpy(state->pre_finalize_world, player_world,
             sizeof(state->pre_finalize_world));
      state->pre_finalize_frame = boz_presentation_frame;
      state->pre_finalize_valid = 1u;
    }
  }
}

static int boz_interpolate_camera_basis(const float *from, const float *to,
                                        float alpha, float *output);

/* Replace only the fixed-rate player root beneath MainCamera.  The raw camera
 * is first expressed relative to the bob-free pose captured immediately
 * before camera finalization, then recomposed on the exact previous/current
 * fixed snapshots using the game clock's matching phase fraction.  If the
 * player is attached to a moving hierarchy, those snapshots are parent-local
 * and the interpolated local pose is composed with the parent's current
 * outer-frame world pose.  Anchoring before finalization is essential: the
 * authoritative root sampled afterward already contains head bob, so using
 * it as the inverse anchor subtracts the very outer-frame motion that must be
 * preserved. */
static int boz_present_active_player_camera(void *camera, const float *raw,
                                            float *presented) {
  void *camera_transform = camera ? *(void **)((uint8_t *)camera + BOZ_CAMERA_TRANSFORM_OFFSET) : NULL;
  if (!camera || (camera != boz_active_player_camera && camera_transform != boz_active_player_camera_transform) ||
      !raw || !presented || !boz_active_player_controller ||
      boz_presentation_frame - boz_active_player_seen_frame > BOZ_PLAYER_ACTIVE_STALE_FRAMES) {
    return 0;
  }

  memcpy(presented, raw, 12u * sizeof(float));

  BozPlayerMotionState *state = boz_player_motion_state_for(boz_active_player_controller, 0);
  if (!state || !state->initialized || !state->pre_finalize_valid ||
      state->pre_finalize_frame != boz_presentation_frame) {
    return 1;
  }

  uint8_t alpha_mask = (uint8_t)(1u << state->alpha_phase);
  float alpha = 1.0f;
  if (boz_clock1_alpha_valid_mask & alpha_mask) {
    alpha = boz_clampf(boz_clock1_phase_alpha[state->alpha_phase], 0.0f, 1.0f);
  }

  const float *from = state->previous;
  const float *to = state->current;
  memcpy(state->output, to, sizeof(state->output));
  if (!boz_interpolate_camera_basis(from, to, alpha,
                                    state->output)) {
    for (uint32_t i = 0u; i < 9u; ++i) {
      state->output[i] = from[i] + (to[i] - from[i]) * alpha;
    }
  }
  for (uint32_t i = 0; i < 3u; ++i) {
    state->output[9u + i] =
        from[9u + i] + (to[9u + i] - from[9u + i]) * alpha;
  }

  float authoritative_player_world[12];
  float current_sample[12];
  float current_parent_world[12];
  void *current_parent_hierarchy = NULL;
  void *current_parent_transform = NULL;
  if (!boz_read_player_motion_sample(
          boz_active_player_controller, authoritative_player_world,
          current_sample, &current_parent_hierarchy,
          &current_parent_transform, current_parent_world) ||
      current_parent_hierarchy != state->parent_hierarchy ||
      current_parent_transform != state->parent_transform) {
    /* Attachment/detachment is an authoritative discontinuity.  Present the
     * raw frame until the next fixed snapshot establishes the new local
     * relationship instead of blending across two different parents. */
    return 1;
  }

  float presented_player_world[12];
  if (current_parent_hierarchy) {
    /* CIw row-vector convention: world = local * parent. */
    boz_affine_multiply(state->output, current_parent_world,
                        presented_player_world);
  } else {
    memcpy(presented_player_world, state->output,
           sizeof(presented_player_world));
  }

  float raw_camera_world[12];
  float pre_finalize_player_inverse[12];
  float camera_local[12];
  float presented_camera_world[12];
  boz_camera_view_to_world(raw, raw_camera_world);
  if (!boz_rigid_inverse(state->pre_finalize_world,
                         pre_finalize_player_inverse)) {
    return 1;
  }
  boz_affine_multiply(raw_camera_world, pre_finalize_player_inverse,
                      camera_local);
  boz_affine_multiply(camera_local, presented_player_world,
                      presented_camera_world);
  /* The camera view/world basis conversion is an involution. */
  boz_camera_view_to_world(presented_camera_world, presented);
  return 1;
}

static uint8_t boz_single_phase_from_mask(uint8_t mask) {
  if (mask == 1u) {
    return 0u;
  }
  if (mask == 2u) {
    return 1u;
  }
  return 0xffu;
}

static uint8_t boz_phase_with_smallest_alpha(void) {
  return boz_clock1_phase_alpha[1] < boz_clock1_phase_alpha[0] ? 1u : 0u;
}

static void boz_track_changed(BozPresentationTrack *track) {
  uint8_t wrapped = boz_clock1_wrapped_mask & 3u;
  if (!track->phase_valid) {
    uint8_t single = boz_single_phase_from_mask(wrapped);
    track->phase = single < BOZ_PRESENTATION_PHASE_COUNT ? single : boz_phase_with_smallest_alpha();
    track->phase_valid = 1;
    track->confidence = single < BOZ_PRESENTATION_PHASE_COUNT ? 1u : 0u;
    return;
  }

  uint8_t phase_mask = (uint8_t)(1u << track->phase);
  if (wrapped & phase_mask) {
    /* At 60 Hz both phases share a frame about every 0.4 s. That frame matches
     * any phase, so it proves nothing about a value that is still unconfirmed:
     * counting it made the Dead Ops camera, which moves on every outer frame,
     * interpolate for that single frame, freezing and then jumping. */
    int ambiguous = (wrapped & (uint8_t)~phase_mask) != 0u;
    if (track->confidence < BOZ_PRESENTATION_CONFIDENCE_MAX && (!ambiguous || track->confidence >= BOZ_PRESENTATION_CONFIDENCE_REQUIRED)) {
      track->confidence++;
    }
    return;
  }

  /* A value that changes on outer frames rather than on its assigned fixed
   * phase must not be delayed.  If another phase alone wrapped, treat it as a
   * possible first-sample misclassification and learn the new phase. */
  uint8_t single = boz_single_phase_from_mask(wrapped);
  if (single < BOZ_PRESENTATION_PHASE_COUNT) {
    track->phase = single;
    track->confidence = 1u;
  } else {
    track->phase_valid = 0;
    track->confidence = 0;
  }
}

static int boz_track_can_interpolate(const BozPresentationTrack *track) {
  if (!track->active || !track->phase_valid || track->confidence < BOZ_PRESENTATION_CONFIDENCE_REQUIRED) {
    return 0;
  }
  return (boz_clock1_alpha_valid_mask & (uint8_t)(1u << track->phase)) != 0;
}

static float boz_track_alpha(const BozPresentationTrack *track) {
  return boz_clampf(boz_clock1_phase_alpha[track->phase], 0.0f, 1.0f);
}

static float boz_quaternion_dot(const BozQuaternion *a, const BozQuaternion *b) {
  return a->w * b->w + a->x * b->x + a->y * b->y + a->z * b->z;
}

static int boz_quaternion_normalize(BozQuaternion *q) {
  float length_squared = boz_quaternion_dot(q, q);
  if (!boz_float_is_finite(length_squared) || length_squared <= 0.000001f) {
    return 0;
  }
  float inverse_length = 1.0f / sqrtf(length_squared);
  q->w *= inverse_length;
  q->x *= inverse_length;
  q->y *= inverse_length;
  q->z *= inverse_length;
  return boz_float_is_finite(q->w) && boz_float_is_finite(q->x) && boz_float_is_finite(q->y) && boz_float_is_finite(q->z);
}

static int boz_quaternion_from_matrix(const float *matrix, BozQuaternion *out) {
  float m00 = matrix[0];
  float m01 = matrix[1];
  float m02 = matrix[2];
  float m10 = matrix[3];
  float m11 = matrix[4];
  float m12 = matrix[5];
  float m20 = matrix[6];
  float m21 = matrix[7];
  float m22 = matrix[8];
  float trace = m00 + m11 + m22;

  if (!boz_float_is_finite(trace)) {
    return 0;
  }
  if (trace > 0.0f) {
    float s = sqrtf(trace + 1.0f) * 2.0f;
    if (s <= 0.000001f) {
      return 0;
    }
    out->w = 0.25f * s;
    out->x = -(m21 - m12) / s;
    out->y = -(m02 - m20) / s;
    out->z = -(m10 - m01) / s;
  } else if (m00 > m11 && m00 > m22) {
    float s = sqrtf(1.0f + m00 - m11 - m22) * 2.0f;
    if (s <= 0.000001f) {
      return 0;
    }
    out->w = (m21 - m12) / s;
    out->x = -0.25f * s;
    out->y = -(m01 + m10) / s;
    out->z = -(m02 + m20) / s;
  } else if (m11 > m22) {
    float s = sqrtf(1.0f + m11 - m00 - m22) * 2.0f;
    if (s <= 0.000001f) {
      return 0;
    }
    out->w = (m02 - m20) / s;
    out->x = -(m01 + m10) / s;
    out->y = -0.25f * s;
    out->z = -(m12 + m21) / s;
  } else {
    float s = sqrtf(1.0f + m22 - m00 - m11) * 2.0f;
    if (s <= 0.000001f) {
      return 0;
    }
    out->w = (m10 - m01) / s;
    out->x = -(m02 + m20) / s;
    out->y = -(m12 + m21) / s;
    out->z = -0.25f * s;
  }
  return boz_quaternion_normalize(out);
}

static void boz_quaternion_to_matrix(const BozQuaternion *q, float *matrix) {
  float xx = q->x * q->x;
  float yy = q->y * q->y;
  float zz = q->z * q->z;
  float xy = q->x * q->y;
  float xz = q->x * q->z;
  float yz = q->y * q->z;
  float wx = q->w * q->x;
  float wy = q->w * q->y;
  float wz = q->w * q->z;

  matrix[0] = 1.0f - 2.0f * (yy + zz);
  matrix[1] = 2.0f * (xy + wz);
  matrix[2] = 2.0f * (xz - wy);
  matrix[3] = 2.0f * (xy - wz);
  matrix[4] = 1.0f - 2.0f * (xx + zz);
  matrix[5] = 2.0f * (yz + wx);
  matrix[6] = 2.0f * (xz + wy);
  matrix[7] = 2.0f * (yz - wx);
  matrix[8] = 1.0f - 2.0f * (xx + yy);
}

static int boz_interpolate_camera_basis(const float *from, const float *to, float alpha, float *output) {
  BozQuaternion previous;
  BozQuaternion current;
  if (!boz_quaternion_from_matrix(from, &previous) || !boz_quaternion_from_matrix(to, &current)) {
    return 0;
  }
  if (boz_quaternion_dot(&previous, &current) < 0.0f) {
    current.w = -current.w;
    current.x = -current.x;
    current.y = -current.y;
    current.z = -current.z;
  }
  BozQuaternion interpolated = {
      .w = previous.w + (current.w - previous.w) * alpha,
      .x = previous.x + (current.x - previous.x) * alpha,
      .y = previous.y + (current.y - previous.y) * alpha,
      .z = previous.z + (current.z - previous.z) * alpha,
  };
  if (!boz_quaternion_normalize(&interpolated)) {
    return 0;
  }
  boz_quaternion_to_matrix(&interpolated, output);
  return 1;
}

/* Baddie roots are evaluated on outer frames but their sampled translation is
 * visibly quantized because repeated poses are followed by
 * one-to-four-unit steps.  A causal two-sample presentation filter turns a
 * 0,2,0,2 step pattern into one-unit display motion while adding only half a
 * rendered frame of visual latency.  The transform itself is never modified,
 * so collision, attacks, navigation, networking, and save state remain exact.
 */
static const float *boz_actor_presentation_matrix(void *transform,
                                                   const float *raw) {
  BozActorMotionState *state = boz_actor_motion_state_for(transform, 0);
  if (!state || !raw ||
      boz_presentation_frame - state->last_update_frame >
          BOZ_ACTOR_MOTION_UPDATE_STALE_FRAMES) {
    return NULL;
  }

  if (state->last_render_frame != boz_presentation_frame) {
    uint32_t render_age =
        boz_presentation_frame - state->last_render_frame;
    if (!state->initialized ||
        render_age > BOZ_ACTOR_MOTION_RENDER_STALE_FRAMES ||
        boz_basis_step_is_hard_snap(state->current, raw) ||
        boz_position_step_is_hard_snap(state->current, raw)) {
      memcpy(state->previous, raw, sizeof(state->previous));
      memcpy(state->current, raw, sizeof(state->current));
      memcpy(state->output, raw, sizeof(state->output));
      state->initialized = 1u;
    } else {
      memcpy(state->previous, state->current, sizeof(state->previous));
      memcpy(state->current, raw, sizeof(state->current));
      memcpy(state->output, raw, sizeof(state->output));
      if (boz_basis_changed(state->previous, state->current)) {
        if (!boz_interpolate_camera_basis(
                state->previous, state->current,
                BOZ_ACTOR_PRESENTATION_BLEND, state->output)) {
          for (uint32_t i = 0u; i < 9u; ++i) {
            state->output[i] =
                state->previous[i] +
                (state->current[i] - state->previous[i]) *
                    BOZ_ACTOR_PRESENTATION_BLEND;
          }
        }
      }
      for (uint32_t i = 9u; i < 12u; ++i) {
        state->output[i] =
            state->previous[i] +
            (state->current[i] - state->previous[i]) *
                BOZ_ACTOR_PRESENTATION_BLEND;
      }
    }
    state->last_render_frame = boz_presentation_frame;
  }

  return state->output;
}

static const float *boz_presentation_matrix(void *identity, uint32_t kind, uint32_t variant, const float *raw) {
  if (!identity || !raw || boz_presentation_frame == 0u) {
    return raw;
  }

  BozPresentationState *state = boz_presentation_state_for(identity, kind, variant);
  if (!state) {
    return raw;
  }
  uint32_t frames_since_seen = boz_presentation_frame - state->last_seen_frame;
  state->last_seen_frame = boz_presentation_frame;

  /* A single pass may submit a camera or renderable more than once in one
   * outer frame.  Advance each base transform only once: every scene pass must
   * begin from the same presented camera pose, after which BOZ's original
   * camera observers remain free to apply their own pass-specific offsets. */
  if (state->initialized && state->last_processed_frame == boz_presentation_frame) {
    return state->output;
  }

  if (!state->initialized || frames_since_seen > BOZ_PRESENTATION_STALE_FRAMES) {
    memcpy(state->previous, raw, sizeof(state->previous));
    memcpy(state->current, raw, sizeof(state->current));
    memcpy(state->output, raw, sizeof(state->output));
    state->initialized = 1;
    state->last_processed_frame = boz_presentation_frame;
    return state->output;
  }

  int basis_changed = boz_basis_changed(state->current, raw);
  int position_changed = boz_position_changed(state->current, raw);

  if (basis_changed) {
    if (boz_basis_step_is_hard_snap(state->current, raw)) {
      memcpy(state->previous, raw, 9u * sizeof(float));
      memcpy(state->current, raw, 9u * sizeof(float));
      state->basis.confidence = 0;
      state->basis.phase_valid = 0;
      state->basis.active = 0;
    } else {
      memcpy(state->previous, state->current, 9u * sizeof(float));
      memcpy(state->current, raw, 9u * sizeof(float));
      boz_track_changed(&state->basis);
      state->basis.active = 1;
    }
  } else if (state->basis.phase_valid && (boz_clock1_wrapped_mask & (uint8_t)(1u << state->basis.phase))) {
    /* The component's fixed phase ran without changing its rotation.  Settle
     * the interpolation pair so an idle object cannot rewind on phase wrap. */
    memcpy(state->previous, state->current, 9u * sizeof(float));
    state->basis.active = 0;
  }

  if (position_changed) {
    if (boz_position_step_is_hard_snap(state->current, raw)) {
      memcpy(state->previous + 9, raw + 9, 3u * sizeof(float));
      memcpy(state->current + 9, raw + 9, 3u * sizeof(float));
      state->position.confidence = 0;
      state->position.phase_valid = 0;
      state->position.active = 0;
    } else {
      memcpy(state->previous + 9, state->current + 9, 3u * sizeof(float));
      memcpy(state->current + 9, raw + 9, 3u * sizeof(float));
      boz_track_changed(&state->position);
      state->position.active = 1;
    }
  } else if (state->position.phase_valid && (boz_clock1_wrapped_mask & (uint8_t)(1u << state->position.phase))) {
    memcpy(state->previous + 9, state->current + 9, 3u * sizeof(float));
    state->position.active = 0;
  }

  memcpy(state->output, raw, sizeof(state->output));
  if (boz_track_can_interpolate(&state->basis)) {
    float alpha = boz_track_alpha(&state->basis);
    if (kind != BOZ_PRESENTATION_KIND_CAMERA || !boz_interpolate_camera_basis(state->previous, state->current, alpha, state->output)) {
      for (uint32_t i = 0; i < 9u; ++i) {
        state->output[i] = state->previous[i] + (state->current[i] - state->previous[i]) * alpha;
      }
    }
  }
  if (boz_track_can_interpolate(&state->position)) {
    float alpha = boz_track_alpha(&state->position);
    for (uint32_t i = 9u; i < 12u; ++i) {
      state->output[i] = state->previous[i] + (state->current[i] - state->previous[i]) * alpha;
    }
  }
  state->last_processed_frame = boz_presentation_frame;
  return state->output;
}

/* Game-clock floats use the guest soft-float ABI and arrive as raw bits in
 * R3. This callback runs once per director/component, not once per displayed
 * frame. It may update the shared clock samples hundreds of times per second;
 * the real presentation boundary is therefore advanced only by gl_swap(). */
__attribute__((used, noinline)) static void boz_director_fixed_interpolation_hook(void *self, uint32_t channel, uint32_t phase,
                                                                                  uint32_t alpha_bits) {
  float alpha;
  memcpy(&alpha, &alpha_bits, sizeof(alpha));

  uint32_t phase_count = 0u;
  if (channel == 1u) {
    phase_count = BOZ_PRESENTATION_PHASE_COUNT;
  } else if (channel == 2u) {
    phase_count = BOZ_MATERIAL_PRESENTATION_PHASE_COUNT;
  }
  if (phase >= phase_count || !boz_float_is_finite(alpha)) {
    return;
  }

  /* Every CIsDirector owns a separate fixed clock and invokes this callback.
   * The previous implementation retained whichever director happened to run
   * last, so the camera frequently interpolated with an unrelated clock's
   * fraction.  Once the player fixed-tick hook has identified its owning
   * director, accept samples only from that exact instance. */
  BozPlayerMotionState *active_player_state =
      boz_player_motion_state_for(boz_active_player_controller, 0);
  if (active_player_state && active_player_state->director &&
      self != active_player_state->director) {
    return;
  }

  uint8_t phase_mask = (uint8_t)(1u << phase);
  alpha = boz_clampf(alpha, 0.0f, 1.0f);
  if (channel == 2u) {
    /* CIsDirector advances material animations at channel 2, phase 0.  After
     * that fixed tick the clock's current phase is 1, making interpolation
     * callback phase 1 the exact previous/current presentation fraction for
     * the newly selected material-animation cel. */
    if (boz_clock2_sample_director != self) {
      memset(boz_clock2_phase_alpha, 0,
             sizeof(boz_clock2_phase_alpha));
      boz_clock2_alpha_valid_mask = 0u;
      boz_clock2_sample_director = self;
    }
    boz_clock2_phase_alpha[phase] = alpha;
    boz_clock2_alpha_valid_mask |= phase_mask;
    return;
  }

  if ((boz_clock1_alpha_valid_mask & phase_mask) && alpha + 0.25f < boz_clock1_previous_phase_alpha[phase]) {
    boz_clock1_wrapped_mask |= phase_mask;
  }
  boz_clock1_previous_phase_alpha[phase] = alpha;
  boz_clock1_phase_alpha[phase] = alpha;
  boz_clock1_alpha_valid_mask |= phase_mask;
}

int boz_camera_interpolation_get_material_animation_alpha(float *alpha_out) {
  const uint8_t required_mask =
      (uint8_t)(1u << BOZ_MATERIAL_PRESENTATION_ALPHA_PHASE);
  BozPlayerMotionState *active_player_state =
      boz_player_motion_state_for(boz_active_player_controller, 0);
  if (!alpha_out ||
      (boz_clock2_alpha_valid_mask & required_mask) == 0u ||
      !active_player_state || !active_player_state->director ||
      boz_clock2_sample_director != active_player_state->director) {
    return 0;
  }

  *alpha_out =
      boz_clock2_phase_alpha[BOZ_MATERIAL_PRESENTATION_ALPHA_PHASE];
  return 1;
}

uint32_t boz_camera_interpolation_get_fixed_tick_serial(void) {
  return boz_current_fixed_tick_serial;
}

uint32_t boz_camera_interpolation_get_presentation_frame(void) {
  return boz_presentation_frame;
}

/* CIsGameClock_AdvanceFixedTicks passes the 64-bit step duration in the first
 * two words of the caller's stack. CIsDirector_OnFixedTick pushes 24 bytes,
 * reloads those words from [sp,#0x18] into R4/R5, and publishes them as the
 * director's current frame delta before dispatching component tables.
 *
 * Our complete 56-byte register snapshot therefore cannot remain at the top
 * of the stack while calling the original: doing so makes it reload saved R0
 * (the director pointer) and R1 (the clock channel) as the duration. Besides
 * poisoning every fixed-tick delta consumer, that exact ABI bug made
 * Pack-a-Punch's 4000/8000 ms countdowns wrap and expire on their second call.
 * Copy the guest's original two stack words into a temporary outgoing-argument
 * area, call the original with the exact ABI layout it expects, then finalize
 * transforms and restore the caller's complete register set. */
__attribute__((naked)) static void boz_director_fixed_tick_hook(void) {
  __asm__ volatile("push {r3, r12}\n"
                   "ldr r3, =boz_current_fixed_tick_director\n"
                   "str r0, [r3]\n"
                   "ldr r3, =boz_current_fixed_tick_channel\n"
                   "str r1, [r3]\n"
                   "ldr r3, =boz_current_fixed_tick_phase\n"
                   "str r2, [r3]\n"
                   "ldr r3, =boz_current_fixed_tick_serial\n"
                   "ldr r12, [r3]\n"
                   "adds r12, r12, #1\n"
                   "str r12, [r3]\n"
                   "pop {r3, r12}\n"
                   "push.w {r0-r12, lr}\n"
                   "ldrd r4, r5, [sp, #56]\n"
                   "push {r4, r5}\n"
                   "ldr r12, =boz_director_fixed_tick_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "add sp, sp, #8\n"
                   "bl boz_fixed_tick_finish\n"
                   "pop.w {r0-r12, pc}\n"
                   ".ltorg\n");
}

void boz_camera_interpolation_on_swap(void) {
  if (!boz_camera_interpolation_hook_installed) {
    return;
  }

  /* A local shot with no active-camera submission has no rendered first-
   * person frame to illuminate.  Never carry its raw point into a later
   * frame, where it would become a delayed pulse at the wrong pose. */
  boz_pending_local_weapon_discharge_valid = 0u;
  boz_presentation_frame++;
  boz_clock1_wrapped_mask = 0u;
}

#ifdef BOZ_DEAD_OPS_PROFILE
static void boz_trace_camera_presentation(void *identity, const float *raw, const float *presented) {
  BozProfileCameraSample sample = {
      .frame = boz_presentation_frame,
      .transform = (uint32_t)(uintptr_t)identity,
      .tick_serial = boz_current_fixed_tick_serial,
      .phase_alpha = {boz_clock1_phase_alpha[0], boz_clock1_phase_alpha[1]},
      .raw_position = {raw[9], raw[10], raw[11]},
      .presented_position = {presented[9], presented[10], presented[11]},
      .wrapped_mask = boz_clock1_wrapped_mask,
      .alpha_valid_mask = boz_clock1_alpha_valid_mask,
      .raw_basis = raw[0],
      .presented_basis = presented[0],
  };
  const BozPresentationState *state =
      presented != boz_active_camera_presented_view ? boz_presentation_state_for(identity, BOZ_PRESENTATION_KIND_CAMERA, 0u) : NULL;
  if (state) {
    sample.position_phase = state->position.phase;
    sample.position_confidence = state->position.confidence;
    sample.position_active = state->position.active;
    sample.basis_phase = state->basis.phase;
    sample.basis_confidence = state->basis.confidence;
    sample.basis_active = state->basis.active;
  }
  boz_dead_ops_profile_camera(&sample);
}
#endif

__attribute__((used, noinline)) static void boz_prepare_camera_presentation(void *camera, float *raw) {
  /* CIsCamera builds this pre-observer matrix entirely from its transform at
   * +0x34.  BOZ may use distinct CIsCamera components for world, first-person,
   * and UI passes while those components all reference MainCamera's transform.
   * Giving each component its own interpolation history lets the histories
   * learn opposite fixed-clock phases and produces an A/B/A/B first-person
   * pose whose separation grows with turn speed.  Key the shared base pose by
   * the transform instead.  BOZ's pass-specific observers still receive and
   * modify independent stack-local copies after this helper returns. */
  void *camera_transform = camera ? *(void **)((uint8_t *)camera + BOZ_CAMERA_TRANSFORM_OFFSET) : NULL;
  void *presentation_identity = camera_transform ? camera_transform : camera;
  int active_camera_submission =
      camera_transform &&
      (camera == boz_active_player_camera ||
       camera_transform == boz_active_player_camera_transform);
  const float *presented;
  if (boz_present_active_player_camera(
          camera, raw, boz_active_camera_presented_view)) {
    presented = boz_active_camera_presented_view;
  } else {
    presented = boz_presentation_matrix(presentation_identity,
                                        BOZ_PRESENTATION_KIND_CAMERA, 0u,
                                        raw);
  }
#ifdef BOZ_DEAD_OPS_PROFILE
  boz_trace_camera_presentation(presentation_identity, raw, presented);
#endif
  if (active_camera_submission) {
    float raw_camera_world[12];
    float presented_camera_world[12];
    boz_camera_view_to_world(raw, raw_camera_world);
    boz_camera_view_to_world(presented, presented_camera_world);
    boz_dispatch_pending_local_weapon_discharge(raw_camera_world,
                                                presented_camera_world);
  }
  if (presented != raw) {
    if (active_camera_submission) {
      boz_camera_view_to_world(raw, boz_active_camera_raw_world);
      boz_camera_view_to_world(presented, boz_active_camera_presented_world);
      boz_active_camera_pose_frame = boz_presentation_frame;
      boz_active_camera_pose_valid = 1u;
      /* CHUD authored the rear-enemy indicator against the raw fixed-tick
       * camera.  Re-place it now, before UI rendering, against this frame's
       * presented camera without changing its trigger/type/alpha state. */
      boz_replay_hud_directional_indicators();
    }
    /* BOZ's subject observers consume and may adjust this stack-local matrix.
     * Copying into the game's local keeps the cache immutable while ensuring
     * the observers and the later GX submission see the identical pose. */
    memcpy(raw, presented, 12u * sizeof(float));
  }
}

__attribute__((used, noinline)) static const float *
boz_model_presentation_matrix(void *transform, const float *raw,
                              uint32_t source) {
  const float *actor_presented =
      boz_actor_presentation_matrix(transform, raw);
  if (actor_presented) {
    (void)source;
    return actor_presented;
  }

  /* A camera-relative model must not infer the camera phase independently.
   * BOZ uses separate roots for the near hand and the farther aim/weapon
   * assembly, neither of which is reliably parented to MainCamera.  Preserve
   * each root's already-evaluated local animation and replace only its raw
   * camera basis.  Every confirmed first-person root then has exactly the same
   * M_presented * inverse(C_presented) relationship that it had against the
   * authoritative raw camera. */
  if (transform && raw && boz_active_camera_pose_valid &&
      boz_active_camera_pose_frame == boz_presentation_frame) {
    float relative_raw[12];
    if (boz_camera_relative_model_pose(transform, raw, relative_raw)) {
      /* Weapon-local animation is already evaluated for this outer frame.
       * Only replace its camera root; phase-inference on the local animation
       * can rewind the weapon and later snap it forward. */
      boz_affine_multiply(relative_raw, boz_active_camera_presented_world,
                          boz_camera_relative_model_output);
      (void)source;
      return boz_camera_relative_model_output;
    }
  }

  const float *presented = raw;
  (void)source;
  return presented;
}

/* Replays the displaced instructions, prepares BOZ's own stack-local camera
 * matrix, and then dispatches the original subject with byte-for-byte original
 * R0-R3 and fifth stack argument. A C helper would otherwise clobber the
 * event key in R1 and the zero payload in R3.
 * Saving all four argument registers while SP still points at the original
 * fifth argument makes pre-subject substitution ABI-safe. */
__attribute__((naked)) static void boz_camera_submit_hook(void) {
  __asm__ volatile("mov r2, r7\n"
                   "str.w r9, [r7, #36]\n"
                   "str.w r8, [r7, #40]\n"
                   "str.w r10, [r7, #44]\n"
                   "push {r0-r3}\n"
                   "mov r0, r6\n"
                   "mov r1, r7\n"
                   "bl boz_prepare_camera_presentation\n"
                   "pop {r0-r3}\n"
                   "ldr r12, =boz_camera_subject_processor_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "mov r0, r7\n"
                   "ldr r12, =boz_iwgx_set_view_matrix_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "ldr r0, [r6, #68]\n"
                   "ldr r12, =boz_camera_submit_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

/* Capture the six soft-float arguments after replaying the displaced prologue.
 * The original public-entry SP is 92 bytes above the PUSH.W/VPUSH frame, so
 * alpha and use_hud_icons can be copied into a correctly aligned helper-call
 * stack without disturbing the original function's own arguments. */
__attribute__((naked)) static void
boz_hud_directional_indicator_place_hook(void) {
  __asm__ volatile("push.w {r4-r11, lr}\n"
                   "vpush {d8-d14}\n"
                   "ldr r4, [sp, #92]\n"
                   "ldr r5, [sp, #96]\n"
                   "push {r0-r3}\n"
                   "sub sp, sp, #4\n"
                   "push {r4, r5}\n"
                   "bl boz_capture_hud_directional_indicator\n"
                   "add sp, sp, #8\n"
                   "add sp, sp, #4\n"
                   "pop {r0-r3}\n"
                   "ldr r12, =boz_hud_directional_indicator_place_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

/* Replace CDOProjectileWeaponHandler's aligned LDR/BL/STR sequence that
 * resolves the child named "muzzle-flash".  Starting at the preceding LDR is
 * required because the generic absolute Thumb trampoline is word-aligned.
 * Replay all three displaced operations exactly; the helper merely remembers
 * presentation identities, then R0 is restored to the weapon-child entity
 * expected by the instruction at the original continuation. */
__attribute__((naked)) static void
boz_projectile_weapon_muzzle_resolve_hook(void) {
  __asm__ volatile("ldr r0, [r0, #12]\n"
                   "ldr r12, =boz_transform_find_by_entity_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "str r0, [r4, #100]\n"
                   "mov r1, r4\n"
                   "bl boz_register_projectile_weapon_presentation\n"
                   "ldr r0, [r5, #12]\n"
                   "ldr r12, =boz_projectile_weapon_muzzle_resolve_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

/* Ordinary renderables reach this site with R4=CIsTransform* and R5 still
 * holding CIsRenderable*.  Billboard paths bypass it and retain BOZ's own
 * camera-facing temporary matrix construction. */
__attribute__((naked)) static void boz_renderable_model_hook(void) {
  __asm__ volatile("mov r0, r4\n"
                   "ldr r12, =boz_transform_ensure_current_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "mov r0, r4\n"
                   "add.w r1, r4, #56\n"
                   "movs r2, #1\n"
                   "bl boz_model_presentation_matrix\n"
                   "ldr r12, =boz_gx_set_model_matrix_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "ldr r12, =boz_renderable_model_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

/* CIsASMAnimator is the first-person weapon animation/render path.  Unlike an
 * ordinary CIsRenderable it submits its entity transform directly to GX, so
 * the generic model hook above never sees it.  Replace that direct submission
 * with the same camera-aware presentation helper and resume at the original
 * virtual render call. */
__attribute__((naked)) static void boz_asm_animator_model_hook(void) {
  __asm__ volatile("mov r0, r5\n"
                   "add.w r1, r5, #56\n"
                   "movs r2, #2\n"
                   "bl boz_model_presentation_matrix\n"
                   "ldr r12, =boz_gx_set_model_matrix_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "ldr r12, =boz_asm_animator_model_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

typedef void (*BozPlayerProjectCrosshairFn)(void *player);

/* CPlayer's aim center and spread axes are authoritative world-space values
 * produced from the raw fixed-step camera.  The HUD projector, however, runs
 * after the loader has submitted the interpolated camera to IwGx.  Projecting
 * raw-camera geometry through that presented view makes the crosshair race,
 * alternate across the screen, and cross the projection plane during a turn.
 *
 * Preserve the aim geometry's camera-local relationship for this one visual
 * call: map a temporary copy from raw-camera world space into presented-camera
 * world space, let BOZ project it, then immediately restore all authoritative
 * fields.  Gameplay aiming, raycasts, spread, networking, and simulation never
 * observe the presentation-only values. */
__attribute__((used, noinline)) static void
boz_project_crosshair_with_presented_camera(void *player) {
  BozPlayerProjectCrosshairFn project =
      (BozPlayerProjectCrosshairFn)boz_player_project_crosshair_addr;
  if (!project || !player) {
    return;
  }

  float raw_geometry[BOZ_PLAYER_AIM_GEOMETRY_FLOAT_COUNT];
  int substituted = 0;
  int active_controller_is_current =
      boz_active_player_controller &&
      boz_presentation_frame - boz_active_player_seen_frame <=
          BOZ_PLAYER_ACTIVE_STALE_FRAMES;
  void *active_player = active_controller_is_current
                            ? *(void **)((uint8_t *)boz_active_player_controller +
                                        BOZ_PLAYER_CONTROLLER_PLAYER_OFFSET)
                            : NULL;
  if (player == active_player && boz_active_camera_pose_valid &&
      boz_active_camera_pose_frame == boz_presentation_frame &&
      active_controller_is_current) {
    float raw_camera_inverse[12];
    float raw_to_presented[12];
    float presented_geometry[BOZ_PLAYER_AIM_GEOMETRY_FLOAT_COUNT];
    float *aim_geometry =
        (float *)((uint8_t *)player + BOZ_PLAYER_AIM_GEOMETRY_OFFSET);
    memcpy(raw_geometry, aim_geometry, sizeof(raw_geometry));

    if (boz_rigid_inverse(boz_active_camera_raw_world,
                          raw_camera_inverse)) {
      boz_affine_multiply(raw_camera_inverse,
                          boz_active_camera_presented_world,
                          raw_to_presented);
      /* +0xCC is a point, so it receives rotation and translation.  +0xD8 and
       * +0xE4 are spread half-axis vectors and must receive rotation only. */
      if (boz_affine_transform_point(raw_geometry, raw_to_presented,
                                     presented_geometry) &&
          boz_affine_transform_vector(raw_geometry + 3u, raw_to_presented,
                                      presented_geometry + 3u) &&
          boz_affine_transform_vector(raw_geometry + 6u, raw_to_presented,
                                      presented_geometry + 6u)) {
        memcpy(aim_geometry, presented_geometry, sizeof(presented_geometry));
        substituted = 1;
      }
    }
  }

  project(player);
  if (substituted) {
    memcpy((uint8_t *)player + BOZ_PLAYER_AIM_GEOMETRY_OFFSET, raw_geometry,
           sizeof(raw_geometry));
  }
}

/* Patch the active-player visitor before its conditional call.  The first BPL
 * must consume the N flag left by the displaced LSLS exactly as the original
 * did.  Eligible players use the presentation-only wrapper above, then resume
 * the original visitor loop. */
__attribute__((naked)) static void
boz_crosshair_projection_visitor_hook(void) {
  __asm__ volatile("bpl 1f\n"
                   "lsls r3, r3, #30\n"
                   "bmi 1f\n"
                   "mov r0, r4\n"
                   "bl boz_project_crosshair_with_presented_camera\n"
                   "1:\n"
                   "ldr r12, =boz_crosshair_projection_visitor_loop_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

/* Replays the fixed-update prologue around a C helper with an 8-byte-aligned
 * stack, then resumes after the displaced PUSH/VPUSH pair.  R5 is preserved by
 * AAPCS and still contains the component table's exact update phase. */
__attribute__((naked)) static void boz_player_fixed_update_entry_hook(void) {
  __asm__ volatile("push.w {r4-r11, lr}\n"
                   "sub sp, sp, #4\n"
                   "mov r4, r0\n"
                   "mov r1, r5\n"
                   "bl boz_player_fixed_update_begin\n"
                   "mov r0, r4\n"
                   "add sp, sp, #4\n"
                   "vpush {d8-d10}\n"
                   "ldr r12, =boz_player_fixed_update_entry_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

/* The original function has already released its 0xCC-byte local frame and
 * popped D8-D10 when it reaches the patched POP.W.  Temporarily realign SP for
 * the helper, then perform the original callee-saved-register return. */
__attribute__((naked)) static void boz_player_fixed_update_return_hook(void) {
  __asm__ volatile("sub sp, sp, #4\n"
                   "mov r0, r4\n"
                   "bl boz_player_fixed_update_finish\n"
                   "add sp, sp, #4\n"
                   "pop.w {r4-r11, pc}\n");
}

/* This outer-frame routine is the point at which a player controller composes
 * its state into MainCamera.  Record only the controller identity; all motion
 * samples themselves come from the fixed-update hooks above. */
__attribute__((naked)) static void boz_player_camera_finalize_hook(void) {
  __asm__ volatile("push.w {r4-r8, lr}\n"
                   "push {r0, r1}\n"
                   "bl boz_player_camera_finalize_begin\n"
                   "pop {r0, r1}\n"
                   "vldr s15, [r0, #320]\n"
                   "ldr r12, =boz_player_camera_finalize_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

static int boz_write_thumb_trampoline(uintptr_t target, uintptr_t hook) {
  if ((target & 3u) != 0u) {
    return -1;
  }
  uint32_t patch[2] = {
      0xf000f8dfu, /* LDR.W PC, [PC, #0] */
      ((uint32_t)hook) | 1u,
  };
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(patch));
  return 0;
}

static int boz_patch_director_interpolation_vtable(uintptr_t slot) {
  uint32_t expected_runtime = (uint32_t)(s3e_vita_runtime_addr(BOZ_DIRECTOR_INTERPOLATION_NOOP_ADDR) | 1u);
  uint32_t current = *(const uint32_t *)slot;
  if (current != expected_runtime && current != (BOZ_DIRECTOR_INTERPOLATION_NOOP_ADDR | 1u)) {
    return -1;
  }

  uint32_t replacement = ((uint32_t)(uintptr_t)boz_director_fixed_interpolation_hook) | 1u;
  int result = kuKernelCpuUnrestrictedMemcpy((void *)slot, &replacement, sizeof(replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)slot, sizeof(replacement));
  return 0;
}

static int boz_patch_gfx_emitter_render_vtables(uintptr_t primary_slot,
                                                 uintptr_t irenderable_slot) {
  uint32_t expected_primary_runtime =
      (uint32_t)(s3e_vita_runtime_addr(BOZ_GFX_EMITTER_RENDER_ADDR) | 1u);
  uint32_t expected_irenderable_runtime =
      (uint32_t)(s3e_vita_runtime_addr(
                     BOZ_GFX_EMITTER_RENDER_IRENDERABLE_THUNK_ADDR) |
                 1u);
  uint32_t primary_current = *(const uint32_t *)primary_slot;
  uint32_t irenderable_current = *(const uint32_t *)irenderable_slot;
  if ((primary_current != expected_primary_runtime &&
       primary_current != (BOZ_GFX_EMITTER_RENDER_ADDR | 1u)) ||
      (irenderable_current != expected_irenderable_runtime &&
       irenderable_current !=
           (BOZ_GFX_EMITTER_RENDER_IRENDERABLE_THUNK_ADDR | 1u))) {
    return -1;
  }

  uint32_t primary_replacement =
      ((uint32_t)(uintptr_t)boz_gfx_emitter_render_hook) | 1u;
  uint32_t irenderable_replacement =
      ((uint32_t)(uintptr_t)
           boz_gfx_emitter_render_irenderable_thunk_hook) |
      1u;
  int result = kuKernelCpuUnrestrictedMemcpy(
      (void *)primary_slot, &primary_replacement,
      sizeof(primary_replacement));
  if (result < 0) {
    return result;
  }
  result = kuKernelCpuUnrestrictedMemcpy(
      (void *)irenderable_slot, &irenderable_replacement,
      sizeof(irenderable_replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)primary_slot, sizeof(primary_replacement));
  kuKernelFlushCaches((void *)irenderable_slot,
                      sizeof(irenderable_replacement));
  return 0;
}

static int boz_patch_wunderwaffe_behaviour_update_vtable(
    uintptr_t slot, uintptr_t original) {
  uint32_t current = *(const uint32_t *)slot;
  if (current != (uint32_t)original &&
      current != (BOZ_WUNDERWAFFE_BEHAVIOUR_UPDATE_ADDR | 1u)) {
    return -1;
  }

  boz_wunderwaffe_behaviour_update_addr = original;
  uint32_t replacement =
      ((uint32_t)(uintptr_t)boz_wunderwaffe_behaviour_update_hook) |
      1u;
  int result = kuKernelCpuUnrestrictedMemcpy((void *)slot, &replacement,
                                              sizeof(replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)slot, sizeof(replacement));
  return 0;
}

static int boz_patch_director_fixed_tick_vtable(uintptr_t slot) {
  uint32_t expected_runtime =
      (uint32_t)(s3e_vita_runtime_addr(BOZ_DIRECTOR_FIXED_TICK_ADDR) | 1u);
  uint32_t current = *(const uint32_t *)slot;
  if (current != expected_runtime &&
      current != (BOZ_DIRECTOR_FIXED_TICK_ADDR | 1u)) {
    return -1;
  }

  uint32_t replacement =
      ((uint32_t)(uintptr_t)boz_director_fixed_tick_hook) | 1u;
  int result =
      kuKernelCpuUnrestrictedMemcpy((void *)slot, &replacement,
                                    sizeof(replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)slot, sizeof(replacement));
  return 0;
}

static int boz_patch_baddie_motion_update_vtable(uintptr_t slot) {
  uint32_t expected_runtime =
      (uint32_t)(s3e_vita_runtime_addr(BOZ_BADDIE_MOTION_UPDATE_ADDR) | 1u);
  uint32_t current = *(const uint32_t *)slot;
  if (current != expected_runtime &&
      current != (BOZ_BADDIE_MOTION_UPDATE_ADDR | 1u)) {
    return -1;
  }

  uint32_t replacement =
      ((uint32_t)(uintptr_t)boz_baddie_motion_update_hook) | 1u;
  int result = kuKernelCpuUnrestrictedMemcpy((void *)slot, &replacement,
                                              sizeof(replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)slot, sizeof(replacement));
  return 0;
}

static int
boz_patch_projectile_weapon_handler_update_all_vtable(uintptr_t slot,
                                                       uintptr_t original) {
  uint32_t current = *(const uint32_t *)slot;
  if (current != (uint32_t)original &&
      current != (BOZ_PROJECTILE_WEAPON_HANDLER_UPDATE_ALL_ADDR | 1u)) {
    return -1;
  }

  boz_projectile_weapon_handler_update_all_addr = original;
  uint32_t replacement =
      ((uint32_t)(uintptr_t)
           boz_projectile_weapon_handler_update_all_hook) |
      1u;
  int result = kuKernelCpuUnrestrictedMemcpy((void *)slot, &replacement,
                                              sizeof(replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)slot, sizeof(replacement));
  return 0;
}

static int boz_patch_hud_manager_update_vtable(uintptr_t slot) {
  uint32_t expected_runtime =
      (uint32_t)(s3e_vita_runtime_addr(BOZ_HUD_MANAGER_UPDATE_ADDR) | 1u);
  uint32_t current = *(const uint32_t *)slot;
  if (current != expected_runtime &&
      current != (BOZ_HUD_MANAGER_UPDATE_ADDR | 1u)) {
    return -1;
  }

  uint32_t replacement =
      ((uint32_t)(uintptr_t)boz_hud_manager_update_hook) | 1u;
  int result = kuKernelCpuUnrestrictedMemcpy((void *)slot, &replacement,
                                              sizeof(replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)slot, sizeof(replacement));
  return 0;
}

static int boz_patch_notable_ent_manager_update_vtable(uintptr_t slot) {
  uint32_t expected_runtime =
      (uint32_t)(s3e_vita_runtime_addr(
                     BOZ_NOTABLE_ENT_MANAGER_UPDATE_ADDR) |
                 1u);
  uint32_t current = *(const uint32_t *)slot;
  if (current != expected_runtime &&
      current != (BOZ_NOTABLE_ENT_MANAGER_UPDATE_ADDR | 1u)) {
    return -1;
  }

  boz_notable_ent_manager_update_addr = expected_runtime;
  uint32_t replacement =
      ((uint32_t)(uintptr_t)boz_notable_ent_manager_update_hook) | 1u;
  int result = kuKernelCpuUnrestrictedMemcpy((void *)slot, &replacement,
                                              sizeof(replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)slot, sizeof(replacement));
  return 0;
}

void boz_camera_interpolation_install_runtime(void) {
  if (boz_camera_interpolation_hook_installed) {
    return;
  }

  uintptr_t interpolation_slot = s3e_vita_runtime_addr(BOZ_DIRECTOR_INTERPOLATION_VTABLE_SLOT_ADDR);
  uintptr_t fixed_tick_slot =
      s3e_vita_runtime_addr(BOZ_DIRECTOR_FIXED_TICK_VTABLE_SLOT_ADDR);
  uintptr_t baddie_motion_update_slot =
      s3e_vita_runtime_addr(BOZ_BADDIE_MOTION_UPDATE_VTABLE_SLOT_ADDR);
  uintptr_t projectile_weapon_handler_update_all_slot =
      s3e_vita_runtime_addr(
          BOZ_PROJECTILE_WEAPON_HANDLER_UPDATE_ALL_VTABLE_SLOT_ADDR);
  uintptr_t projectile_weapon_handler_update_all_original =
      s3e_vita_runtime_addr(BOZ_PROJECTILE_WEAPON_HANDLER_UPDATE_ALL_ADDR) |
      1u;
  uintptr_t remote_player_weapon_spawn_muzzle_target =
      s3e_vita_runtime_addr(
          BOZ_REMOTE_PLAYER_WEAPON_SPAWN_MUZZLE_PATCH_ADDR);
  uintptr_t local_player_weapon_spawn_muzzle_target =
      s3e_vita_runtime_addr(
          BOZ_LOCAL_PLAYER_WEAPON_SPAWN_MUZZLE_PATCH_ADDR);
  uintptr_t weapon_behaviour_current_weapon =
      s3e_vita_runtime_addr(BOZ_WEAPON_BEHAVIOUR_CURRENT_WEAPON_ADDR);
  uintptr_t player_weapon_muzzle_world_position =
      s3e_vita_runtime_addr(
          BOZ_PLAYER_WEAPON_MUZZLE_WORLD_POSITION_ADDR);
  uintptr_t ambient_receiver_weapon_discharge_pulse =
      s3e_vita_runtime_addr(
          BOZ_AMBIENT_RECEIVER_WEAPON_DISCHARGE_PULSE_ADDR);
  uintptr_t spawn_manager_global =
      s3e_vita_runtime_addr(BOZ_SPAWN_MANAGER_GLOBAL_ADDR);
  uintptr_t spawn_definition_reference_as_child =
      s3e_vita_runtime_addr(
          BOZ_SPAWN_DEFINITION_REFERENCE_AS_CHILD_ADDR);
  uintptr_t gfx_emitter_find_by_entity =
      s3e_vita_runtime_addr(BOZ_GFX_EMITTER_FIND_BY_ENTITY_ADDR);
  uintptr_t gfx_emitter_set_scale =
      s3e_vita_runtime_addr(BOZ_GFX_EMITTER_SET_SCALE_ADDR);
  uintptr_t gfx_emitter_render_primary_slot = s3e_vita_runtime_addr(
      BOZ_GFX_EMITTER_RENDER_PRIMARY_VTABLE_SLOT_ADDR);
  uintptr_t gfx_emitter_render_irenderable_slot = s3e_vita_runtime_addr(
      BOZ_GFX_EMITTER_RENDER_IRENDERABLE_VTABLE_SLOT_ADDR);
  uintptr_t iwgx_state_relocation_slot =
      s3e_vita_runtime_addr(BOZ_IWGX_STATE_RELOCATION_SLOT_ADDR);
  uintptr_t iwgx_state_global =
      iwgx_state_relocation_slot
          ? (uintptr_t)*(const uint32_t *)iwgx_state_relocation_slot
          : 0u;
  uintptr_t hud_manager_update_slot =
      s3e_vita_runtime_addr(BOZ_HUD_MANAGER_UPDATE_VTABLE_SLOT_ADDR);
  uintptr_t notable_ent_manager_update_slot =
      s3e_vita_runtime_addr(
          BOZ_NOTABLE_ENT_MANAGER_UPDATE_VTABLE_SLOT_ADDR);
  uintptr_t hud_directional_indicator_place_target = s3e_vita_runtime_addr(
      BOZ_HUD_DIRECTIONAL_INDICATOR_PLACE_PATCH_ADDR);
  uintptr_t projectile_weapon_muzzle_resolve_target = s3e_vita_runtime_addr(
      BOZ_PROJECTILE_WEAPON_MUZZLE_RESOLVE_PATCH_ADDR);
  uintptr_t camera_target = s3e_vita_runtime_addr(BOZ_CAMERA_SUBMIT_PATCH_ADDR);
  uintptr_t model_target = s3e_vita_runtime_addr(BOZ_RENDERABLE_MODEL_PATCH_ADDR);
  uintptr_t asm_animator_model_target = s3e_vita_runtime_addr(BOZ_ASM_ANIMATOR_MODEL_PATCH_ADDR);
  uintptr_t player_fixed_entry_target = s3e_vita_runtime_addr(BOZ_PLAYER_FIXED_UPDATE_ENTRY_PATCH_ADDR);
  uintptr_t player_fixed_return_target = s3e_vita_runtime_addr(BOZ_PLAYER_FIXED_UPDATE_RETURN_PATCH_ADDR);
  uintptr_t player_camera_finalize_target = s3e_vita_runtime_addr(BOZ_PLAYER_CAMERA_FINALIZE_PATCH_ADDR);
  uintptr_t crosshair_projection_visitor_target = s3e_vita_runtime_addr(
      BOZ_CROSSHAIR_PROJECTION_VISITOR_PATCH_ADDR);
  uintptr_t crosshair_projection_visitor_loop = s3e_vita_runtime_addr(
      BOZ_CROSSHAIR_PROJECTION_VISITOR_LOOP_ADDR);
  uintptr_t player_project_crosshair =
      s3e_vita_runtime_addr(BOZ_PLAYER_PROJECT_CROSSHAIR_ADDR);
  uintptr_t hierarchy_find_by_entity =
      s3e_vita_runtime_addr(BOZ_HIERARCHY_FIND_BY_ENTITY_ADDR);
  uintptr_t rbtree_next_node =
      s3e_vita_runtime_addr(BOZ_RBTREE_NEXT_NODE_ADDR);
  uintptr_t wunderwaffe_behaviour_update_slot = s3e_vita_runtime_addr(
      BOZ_WUNDERWAFFE_BEHAVIOUR_UPDATE_VTABLE_SLOT_ADDR);
  uintptr_t wunderwaffe_behaviour_update_original =
      s3e_vita_runtime_addr(BOZ_WUNDERWAFFE_BEHAVIOUR_UPDATE_ADDR) | 1u;
  if (!interpolation_slot || !fixed_tick_slot || !baddie_motion_update_slot ||
      !projectile_weapon_handler_update_all_slot ||
      !projectile_weapon_handler_update_all_original ||
      !remote_player_weapon_spawn_muzzle_target ||
      !local_player_weapon_spawn_muzzle_target ||
      !weapon_behaviour_current_weapon ||
      !player_weapon_muzzle_world_position ||
       !ambient_receiver_weapon_discharge_pulse || !spawn_manager_global ||
       !spawn_definition_reference_as_child ||
       !gfx_emitter_find_by_entity || !gfx_emitter_set_scale ||
       !gfx_emitter_render_primary_slot ||
       !gfx_emitter_render_irenderable_slot ||
       !iwgx_state_relocation_slot || !iwgx_state_global ||
      !hud_manager_update_slot || !hud_directional_indicator_place_target ||
      !projectile_weapon_muzzle_resolve_target ||
      !camera_target || !model_target || !asm_animator_model_target || !player_fixed_entry_target ||
      !player_fixed_return_target || !player_camera_finalize_target ||
      !crosshair_projection_visitor_target ||
      !crosshair_projection_visitor_loop || !player_project_crosshair ||
      !hierarchy_find_by_entity || !rbtree_next_node ||
      !wunderwaffe_behaviour_update_slot ||
      !wunderwaffe_behaviour_update_original ||
      !notable_ent_manager_update_slot) {
    return;
  }

  static const uint32_t expected_camera[2] = {
      0xf8cd463au, /* MOV R2,R7; first translation store */
      0xf8cd905cu, /* remainder of R9 store; start of R8 store */
  };
  static const uint32_t expected_model[2] = {
      0xf0024620u, /* MOV R0,R4; first half of EnsureMatrixCurrent BL */
      0xf104ff57u, /* second half of BL; first half of ADD.W R0,R4,#0x38 */
  };
  static const uint32_t expected_asm_animator_model[2] = {
      0x0038f105u, /* ADD.W R0,R5,#0x38 */
      0xee56f058u, /* BLX GxTransform_SetFloatMatrixAndRecompute */
  };
  static const uint32_t expected_player_fixed_entry[2] = {
      0x4ff0e92du, /* PUSH.W {R4-R11,LR} */
      0x8b06ed2du, /* VPUSH {D8-D10} */
  };
  static const uint32_t expected_player_fixed_return[2] = {
      0x8ff0e8bdu, /* POP.W {R4-R11,PC} */
      0x00000000u, /* alignment padding before the following literal pool */
  };
  static const uint32_t expected_player_camera_finalize[2] = {
      0x41f0e92du, /* PUSH.W {R4-R8,LR} */
      0x7a50edd0u, /* VLDR S15,[R0,#0x140] */
  };
  static const uint32_t expected_crosshair_projection_visitor[2] = {
      0x079bd5f4u, /* BPL loop; LSLS R3,R3,#30 */
      0x4620d4f2u, /* BMI loop; MOV R0,R4 */
  };
  static const uint32_t expected_hud_directional_indicator_place[2] = {
      0x4ff0e92du, /* PUSH.W {R4-R11,LR} */
      0x8b0eed2du, /* VPUSH {D8-D14} */
  };
  static const uint32_t expected_projectile_weapon_muzzle_resolve[2] = {
      0xf76568c0u, /* LDR R0,[R0,#0x0C]; first half of BL */
      0x6660fd23u, /* second half of BL; STR R0,[R4,#0x64] */
  };
  static const uint32_t expected_remote_player_weapon_spawn_muzzle[2] = {
      0x4604b513u, /* PUSH {R0,R1,R4,LR}; MOV R4,R0 */
      0x2220f8d1u, /* LDR.W R2,[R1,#0x220] */
  };
  static const uint32_t expected_local_player_weapon_spawn_muzzle[2] = {
      0xb087b530u, /* PUSH {R4,R5,LR}; SUB SP,SP,#0x1C */
      0xf7ff4605u, /* MOV R5,R0; first half of current-weapon BL */
  };
  if (memcmp((const void *)camera_target, expected_camera, sizeof(expected_camera)) != 0 ||
      memcmp((const void *)model_target, expected_model, sizeof(expected_model)) != 0 ||
      memcmp((const void *)asm_animator_model_target, expected_asm_animator_model,
             sizeof(expected_asm_animator_model)) != 0 ||
      memcmp((const void *)player_fixed_entry_target, expected_player_fixed_entry, sizeof(expected_player_fixed_entry)) != 0 ||
      memcmp((const void *)player_fixed_return_target, expected_player_fixed_return, sizeof(expected_player_fixed_return)) != 0 ||
      memcmp((const void *)player_camera_finalize_target, expected_player_camera_finalize,
             sizeof(expected_player_camera_finalize)) != 0) {
    return;
  }
  if (memcmp((const void *)crosshair_projection_visitor_target,
             expected_crosshair_projection_visitor,
             sizeof(expected_crosshair_projection_visitor)) != 0) {
    return;
  }
  if (memcmp((const void *)hud_directional_indicator_place_target,
             expected_hud_directional_indicator_place,
             sizeof(expected_hud_directional_indicator_place)) != 0) {
    return;
  }
  if (memcmp((const void *)projectile_weapon_muzzle_resolve_target,
             expected_projectile_weapon_muzzle_resolve,
             sizeof(expected_projectile_weapon_muzzle_resolve)) != 0) {
    return;
  }
  if (memcmp((const void *)remote_player_weapon_spawn_muzzle_target,
             expected_remote_player_weapon_spawn_muzzle,
             sizeof(expected_remote_player_weapon_spawn_muzzle)) != 0) {
    return;
  }
  if (memcmp((const void *)local_player_weapon_spawn_muzzle_target,
             expected_local_player_weapon_spawn_muzzle,
             sizeof(expected_local_player_weapon_spawn_muzzle)) != 0) {
    return;
  }

  uintptr_t camera_subject_processor = s3e_vita_runtime_addr(BOZ_CAMERA_SUBJECT_PROCESSOR_ADDR);
  uintptr_t transform_find_by_entity =
      s3e_vita_runtime_addr(BOZ_TRANSFORM_FIND_BY_ENTITY_ADDR);
  uintptr_t transform_ensure_current = s3e_vita_runtime_addr(BOZ_TRANSFORM_ENSURE_CURRENT_ADDR);
  uintptr_t transform_primary_vtable =
      s3e_vita_runtime_addr(BOZ_TRANSFORM_PRIMARY_VTABLE_ADDR);
  uintptr_t gx_set_model_matrix = s3e_vita_runtime_addr(BOZ_GX_SET_MODEL_MATRIX_ADDR);
  uintptr_t iwgx_set_view_matrix = s3e_vita_runtime_addr(BOZ_IWGX_SET_VIEW_MATRIX_ADDR);
  uintptr_t camera_submit_continue = s3e_vita_runtime_addr(BOZ_CAMERA_SUBMIT_CONTINUE_ADDR);
  uintptr_t renderable_model_continue = s3e_vita_runtime_addr(BOZ_RENDERABLE_MODEL_CONTINUE_ADDR);
  uintptr_t asm_animator_model_continue = s3e_vita_runtime_addr(BOZ_ASM_ANIMATOR_MODEL_CONTINUE_ADDR);
  uintptr_t player_fixed_entry_continue = s3e_vita_runtime_addr(BOZ_PLAYER_FIXED_UPDATE_ENTRY_CONTINUE_ADDR);
  uintptr_t player_camera_finalize_continue = s3e_vita_runtime_addr(BOZ_PLAYER_CAMERA_FINALIZE_CONTINUE_ADDR);
  uintptr_t hud_directional_indicator_place_continue = s3e_vita_runtime_addr(
      BOZ_HUD_DIRECTIONAL_INDICATOR_PLACE_CONTINUE_ADDR);
  uintptr_t projectile_weapon_muzzle_resolve_continue = s3e_vita_runtime_addr(
      BOZ_PROJECTILE_WEAPON_MUZZLE_RESOLVE_CONTINUE_ADDR);
  uintptr_t director_fixed_tick =
      s3e_vita_runtime_addr(BOZ_DIRECTOR_FIXED_TICK_ADDR);
  uintptr_t baddie_motion_update =
      s3e_vita_runtime_addr(BOZ_BADDIE_MOTION_UPDATE_ADDR);
  if (!camera_subject_processor || !transform_find_by_entity ||
      !transform_ensure_current || !transform_primary_vtable ||
      !gx_set_model_matrix || !iwgx_set_view_matrix ||
      !camera_submit_continue || !renderable_model_continue || !asm_animator_model_continue || !player_fixed_entry_continue ||
      !player_camera_finalize_continue || !director_fixed_tick ||
      !baddie_motion_update || !hud_directional_indicator_place_continue) {
    return;
  }
  if (!projectile_weapon_muzzle_resolve_continue) {
    return;
  }
  boz_camera_subject_processor_addr = camera_subject_processor | 1u;
  boz_transform_find_by_entity_addr = transform_find_by_entity | 1u;
  boz_transform_primary_vtable_addr = transform_primary_vtable;
  boz_hierarchy_find_by_entity_addr = hierarchy_find_by_entity | 1u;
  /* RbTree_NextNode is ARM code; keep bit zero clear so the compiler's BLX
   * enters the correct instruction set. */
  boz_rbtree_next_node_addr = rbtree_next_node;
  boz_transform_ensure_current_addr = transform_ensure_current | 1u;
  /* These two GX entry points are ARM code.  Keep bit 0 clear so BLX changes
   * from the loader's Thumb hook into ARM state.  The surrounding BOZ camera,
   * transform, and continuation targets are Thumb and retain bit 0. */
  boz_gx_set_model_matrix_addr = gx_set_model_matrix;
  boz_iwgx_set_view_matrix_addr = iwgx_set_view_matrix;
  boz_camera_submit_continue_addr = camera_submit_continue | 1u;
  boz_renderable_model_continue_addr = renderable_model_continue | 1u;
  boz_asm_animator_model_continue_addr = asm_animator_model_continue | 1u;
  boz_player_fixed_update_entry_continue_addr = player_fixed_entry_continue | 1u;
  boz_player_camera_finalize_continue_addr = player_camera_finalize_continue | 1u;
  boz_director_fixed_tick_addr = director_fixed_tick | 1u;
  boz_baddie_motion_update_addr = baddie_motion_update | 1u;
  boz_crosshair_projection_visitor_loop_addr =
      crosshair_projection_visitor_loop | 1u;
  boz_player_project_crosshair_addr = player_project_crosshair | 1u;
  boz_hud_directional_indicator_place_continue_addr =
      hud_directional_indicator_place_continue | 1u;
  boz_hud_manager_update_addr =
      s3e_vita_runtime_addr(BOZ_HUD_MANAGER_UPDATE_ADDR) | 1u;
  boz_projectile_weapon_muzzle_resolve_continue_addr =
      projectile_weapon_muzzle_resolve_continue | 1u;
  boz_spawn_manager_global_addr = spawn_manager_global;
  boz_spawn_definition_reference_as_child_addr =
      spawn_definition_reference_as_child | 1u;
  boz_gfx_emitter_find_by_entity_addr = gfx_emitter_find_by_entity | 1u;
  boz_gfx_emitter_set_scale_addr = gfx_emitter_set_scale | 1u;
  boz_iwgx_state_global_addr = iwgx_state_global;
  boz_weapon_behaviour_current_weapon_addr =
      weapon_behaviour_current_weapon | 1u;
  boz_player_weapon_muzzle_world_position_addr =
      player_weapon_muzzle_world_position | 1u;
  boz_ambient_receiver_weapon_discharge_pulse_addr =
      ambient_receiver_weapon_discharge_pulse | 1u;

  memset(boz_presentation_states, 0, sizeof(boz_presentation_states));
  memset(boz_player_motion_states, 0, sizeof(boz_player_motion_states));
  memset(boz_actor_motion_states, 0, sizeof(boz_actor_motion_states));
  memset(boz_hud_directional_indicators, 0,
         sizeof(boz_hud_directional_indicators));
  boz_hud_directional_indicator_count = 0u;
  boz_hud_directional_indicator_last_replay_frame = UINT32_MAX;
  boz_notable_indicator_sample_generation = 0u;
  boz_notable_indicator_sample_director = NULL;
  boz_notable_indicator_sample_channel = UINT32_MAX;
  boz_notable_indicator_sample_phase = UINT32_MAX;
  boz_notable_indicator_sample_tick_serial = 0u;
  boz_camera_rig_states_reset();
  memset(boz_clock1_phase_alpha, 0, sizeof(boz_clock1_phase_alpha));
  memset(boz_clock1_previous_phase_alpha, 0, sizeof(boz_clock1_previous_phase_alpha));
  memset(boz_clock2_phase_alpha, 0, sizeof(boz_clock2_phase_alpha));
  boz_presentation_frame = 0u;
  boz_clock1_alpha_valid_mask = 0u;
  boz_clock1_wrapped_mask = 0u;
  boz_clock2_alpha_valid_mask = 0u;
  boz_clock2_sample_director = NULL;
  boz_active_player_controller = NULL;
  boz_active_player_camera = NULL;
  boz_active_player_camera_transform = NULL;
  boz_active_player_seen_frame = 0u;
  boz_current_fixed_tick_director = NULL;
  boz_current_fixed_tick_channel = UINT32_MAX;
  boz_current_fixed_tick_phase = UINT32_MAX;
  boz_current_fixed_tick_serial = 0u;
  boz_active_camera_pose_frame = 0u;
  boz_active_camera_pose_valid = 0u;
  memset(boz_pending_local_weapon_discharge_position, 0,
         sizeof(boz_pending_local_weapon_discharge_position));
  boz_pending_local_weapon_discharge_frame = 0u;
  boz_pending_local_weapon_discharge_valid = 0u;

  int result = boz_patch_director_interpolation_vtable(interpolation_slot);
  if (result < 0) {

    return;
  }

  result = boz_patch_director_fixed_tick_vtable(fixed_tick_slot);
  if (result < 0) {

    return;
  }

  result = boz_patch_baddie_motion_update_vtable(baddie_motion_update_slot);
  if (result < 0) {

    return;
  }

  result = boz_patch_projectile_weapon_handler_update_all_vtable(
      projectile_weapon_handler_update_all_slot,
      projectile_weapon_handler_update_all_original);
  if (result < 0) {

    return;
  }

  result = boz_patch_gfx_emitter_render_vtables(
      gfx_emitter_render_primary_slot,
      gfx_emitter_render_irenderable_slot);
  if (result < 0) {

    return;
  }

  result = boz_patch_wunderwaffe_behaviour_update_vtable(
      wunderwaffe_behaviour_update_slot,
      wunderwaffe_behaviour_update_original);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(
      remote_player_weapon_spawn_muzzle_target,
      (uintptr_t)boz_remote_player_weapon_spawn_muzzle_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(
      local_player_weapon_spawn_muzzle_target,
      (uintptr_t)boz_local_player_weapon_spawn_muzzle_hook);
  if (result < 0) {

    return;
  }

  result = boz_patch_hud_manager_update_vtable(hud_manager_update_slot);
  if (result < 0) {

    return;
  }

  result = boz_patch_notable_ent_manager_update_vtable(
      notable_ent_manager_update_slot);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(
      crosshair_projection_visitor_target,
      (uintptr_t)boz_crosshair_projection_visitor_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(
      hud_directional_indicator_place_target,
      (uintptr_t)boz_hud_directional_indicator_place_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(
      projectile_weapon_muzzle_resolve_target,
      (uintptr_t)boz_projectile_weapon_muzzle_resolve_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(camera_target, (uintptr_t)boz_camera_submit_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(model_target, (uintptr_t)boz_renderable_model_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(asm_animator_model_target, (uintptr_t)boz_asm_animator_model_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(player_fixed_entry_target, (uintptr_t)boz_player_fixed_update_entry_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(player_fixed_return_target, (uintptr_t)boz_player_fixed_update_return_hook);
  if (result < 0) {

    return;
  }

  result = boz_write_thumb_trampoline(player_camera_finalize_target, (uintptr_t)boz_player_camera_finalize_hook);
  if (result < 0) {

    return;
  }

  boz_camera_interpolation_hook_installed = 1;

}
