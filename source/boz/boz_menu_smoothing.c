#include "boz/boz_menu_smoothing.h"
#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <stdint.h>
#include <string.h>

/*
 * GameSWF advances the authored menu timeline at 27 Hz. These hooks interpolate
 * display-object presentation state between authoritative updates, then restore
 * the exact current pose before returning to the game. ActionScript, input,
 * hit testing, frame labels, visibility, object lifetime, and event cadence do
 * not observe interpolated state.
 */

#define BOZ_FLASH_MOVIE_UPDATE_ADDR 0x4A08F508u
#define BOZ_FLASH_MOVIE_UPDATE_CONTINUE_ADDR 0x4A08F510u
#define BOZ_FLASH_MOVIE_RENDER_ADDR 0x4A08F5E4u
#define BOZ_FLASH_MOVIE_RENDER_CONTINUE_ADDR 0x4A08F5ECu
#define BOZ_FLASH_MEMORY_GROUP_ENTER_ADDR 0x4A08E8BCu
#define BOZ_GAMESWF_SPRITE_RENDER_ADDR 0x4A085E90u
#define BOZ_FLASH_MOVIE_PLAYER_OFFSET 0x24u
#define BOZ_FLASH_PLAYER_ROOT_SPRITE_OFFSET 0x14u
#define BOZ_FLASH_PLAYER_TIMELINE_ACCUMULATOR_OFFSET 0x84u
#define BOZ_FLASH_PLAYER_FRAME_PERIOD_OFFSET 0x88u
#define BOZ_GAMESWF_CHARACTER_PARENT_OFFSET 0x3Cu
#define BOZ_GAMESWF_CHARACTER_DEPTH_OFFSET 0x50u
#define BOZ_GAMESWF_CHARACTER_COLOR_TRANSFORM_OFFSET 0x54u
#define BOZ_GAMESWF_CHARACTER_MATRIX_OFFSET 0x74u
#define BOZ_GAMESWF_CHARACTER_RATIO_OFFSET 0x8Cu
#define BOZ_GAMESWF_SPRITE_DEFINITION_OFFSET 0x9Cu
#define BOZ_GAMESWF_DEFINITION_FRAME_COUNT_VTABLE_OFFSET 0x3Cu
#define BOZ_GAMESWF_SPRITE_DISPLAY_LIST_OFFSET 0xD0u
#define BOZ_GAMESWF_SPRITE_CURRENT_FRAME_OFFSET 0xF8u
#define BOZ_GAMESWF_SPRITE_INITIALIZED_OFFSET 0x21Du
#define BOZ_GAMESWF_RENDER_VTABLE_OFFSET 0x104u
#define BOZ_MENU_MAX_TRACKED_CHARACTERS 4096u
#define BOZ_MENU_TRACKING_HASH_CAPACITY 8192u
#define BOZ_MENU_MAX_DISPLAY_TREE_DEPTH 64u

static int boz_menu_smoothing_initialized;
static int boz_menu_presentation_enabled;

typedef struct {
  /* GameSWF affine order: m00, m01, tx, m10, m11, ty. */
  float matrix[6];
  /* GameSWF stores multiplier/add pairs as eight interleaved floats. */
  float color_transform[8];
  uint32_t ratio;
} BozMenuPose;

typedef struct {
  void *character;
  void *parent;
  uintptr_t vtable;
  void *definition;
  int32_t depth;
  int32_t current_frame;
  int32_t frame_count;
  int32_t parent_index;
  uint8_t is_sprite;
  uint8_t initialized;
  BozMenuPose pose;
} BozMenuRawCharacter;

typedef struct {
  void *character;
  void *parent;
  uintptr_t vtable;
  void *definition;
  int32_t depth;
  int32_t current_frame;
  int32_t frame_count;
  uint8_t is_sprite;
  uint8_t initialized;
  uint8_t interpolate;
  uint8_t snap_subtree;
  uint8_t applied;
  BozMenuPose previous_pose;
  BozMenuPose current_pose;
} BozMenuTrackedCharacter;

typedef int (*BozGameSwfDefinitionFrameCountFn)(void *definition);

static BozMenuRawCharacter
    boz_menu_raw_characters[BOZ_MENU_MAX_TRACKED_CHARACTERS];
static BozMenuTrackedCharacter
    boz_menu_tracked_characters_a[BOZ_MENU_MAX_TRACKED_CHARACTERS];
static BozMenuTrackedCharacter
    boz_menu_tracked_characters_b[BOZ_MENU_MAX_TRACKED_CHARACTERS];
static BozMenuTrackedCharacter *boz_menu_tracked_characters =
    boz_menu_tracked_characters_a;
static BozMenuTrackedCharacter *boz_menu_next_tracked_characters =
    boz_menu_tracked_characters_b;
static int32_t boz_menu_tracking_hash[BOZ_MENU_TRACKING_HASH_CAPACITY];
static uint32_t boz_menu_tracked_character_count;
static uint32_t boz_menu_render_depth;
static void *boz_menu_active_player;
static float boz_menu_active_frame_period;
static uintptr_t boz_menu_flash_movie_update_continue_addr
    __attribute__((used));
static uintptr_t boz_menu_flash_movie_render_continue_addr
    __attribute__((used));
static uintptr_t boz_menu_flash_memory_group_enter_addr
    __attribute__((used));
static uintptr_t boz_menu_sprite_render_addr;

static uint32_t boz_menu_raw_character_count;
static int boz_menu_capture_overflow;

static void boz_menu_copy_pose_from_character(BozMenuPose *pose,
                                               const void *character) {
  const uint8_t *bytes = (const uint8_t *)character;
  memcpy(pose->matrix, bytes + BOZ_GAMESWF_CHARACTER_MATRIX_OFFSET,
         sizeof(pose->matrix));
  memcpy(pose->color_transform,
         bytes + BOZ_GAMESWF_CHARACTER_COLOR_TRANSFORM_OFFSET,
         sizeof(pose->color_transform));
  pose->ratio =
      *(const uint32_t *)(bytes + BOZ_GAMESWF_CHARACTER_RATIO_OFFSET);
}

static void boz_menu_copy_pose_to_character(void *character,
                                             const BozMenuPose *pose) {
  uint8_t *bytes = (uint8_t *)character;
  memcpy(bytes + BOZ_GAMESWF_CHARACTER_MATRIX_OFFSET, pose->matrix,
         sizeof(pose->matrix));
  memcpy(bytes + BOZ_GAMESWF_CHARACTER_COLOR_TRANSFORM_OFFSET,
         pose->color_transform, sizeof(pose->color_transform));
  *(uint32_t *)(bytes + BOZ_GAMESWF_CHARACTER_RATIO_OFFSET) = pose->ratio;
}

static int boz_menu_pose_equal(const BozMenuPose *left,
                               const BozMenuPose *right) {
  return memcmp(left, right, sizeof(*left)) == 0;
}

static int boz_menu_sprite_frame_count(void *sprite_instance) {
  if (!sprite_instance) {
    return 0;
  }
  void *definition = *(void **)((uint8_t *)sprite_instance +
                                BOZ_GAMESWF_SPRITE_DEFINITION_OFFSET);
  if (!definition) {
    return 0;
  }
  uintptr_t vtable = *(uintptr_t *)definition;
  if (!vtable) {
    return 0;
  }
  BozGameSwfDefinitionFrameCountFn frame_count =
      *(BozGameSwfDefinitionFrameCountFn *)(
          vtable + BOZ_GAMESWF_DEFINITION_FRAME_COUNT_VTABLE_OFFSET);
  return frame_count ? frame_count(definition) : 0;
}

static int boz_menu_character_is_sprite(void *character,
                                         uintptr_t vtable) {
  if (!character || !vtable || !boz_menu_sprite_render_addr) {
    return 0;
  }
  uintptr_t render = *(const uintptr_t *)(
      vtable + BOZ_GAMESWF_RENDER_VTABLE_OFFSET);
  return render == (boz_menu_sprite_render_addr | 1u);
}

static void boz_menu_capture_character_recursive(void *character,
                                                  void *parent,
                                                  int32_t parent_index,
                                                  uint32_t tree_depth) {
  if (!character || boz_menu_capture_overflow) {
    return;
  }
  if (tree_depth >= BOZ_MENU_MAX_DISPLAY_TREE_DEPTH ||
      boz_menu_raw_character_count >= BOZ_MENU_MAX_TRACKED_CHARACTERS) {
    boz_menu_capture_overflow = 1;
    return;
  }

  uint32_t index = boz_menu_raw_character_count++;
  BozMenuRawCharacter *raw = &boz_menu_raw_characters[index];
  memset(raw, 0, sizeof(*raw));
  raw->character = character;
  raw->parent = parent;
  raw->parent_index = parent_index;
  raw->vtable = *(const uintptr_t *)character;
  raw->depth = *(const int32_t *)((const uint8_t *)character +
                                  BOZ_GAMESWF_CHARACTER_DEPTH_OFFSET);
  raw->is_sprite =
      (uint8_t)boz_menu_character_is_sprite(character, raw->vtable);
  raw->initialized =
      raw->is_sprite
          ? *(const uint8_t *)((const uint8_t *)character +
                              BOZ_GAMESWF_SPRITE_INITIALIZED_OFFSET)
          : 1u;
  raw->current_frame = -1;
  boz_menu_copy_pose_from_character(&raw->pose, character);

  if (!raw->is_sprite) {
    return;
  }

  raw->definition = *(void **)((uint8_t *)character +
                               BOZ_GAMESWF_SPRITE_DEFINITION_OFFSET);
  raw->current_frame = *(const int32_t *)((const uint8_t *)character +
                                         BOZ_GAMESWF_SPRITE_CURRENT_FRAME_OFFSET);
  raw->frame_count = boz_menu_sprite_frame_count(character);

  uint8_t *display_list =
      (uint8_t *)character + BOZ_GAMESWF_SPRITE_DISPLAY_LIST_OFFSET;
  void **items = *(void ***)display_list;
  int32_t count = *(const int32_t *)(display_list + sizeof(void *));
  if (count < 0 || (uint32_t)count > BOZ_MENU_MAX_TRACKED_CHARACTERS ||
      (count != 0 && !items)) {
    boz_menu_capture_overflow = 1;
    return;
  }
  for (int32_t child_index = 0; child_index < count; child_index++) {
    boz_menu_capture_character_recursive(items[child_index], character,
                                         (int32_t)index, tree_depth + 1u);
    if (boz_menu_capture_overflow) {
      return;
    }
  }
}

static int boz_menu_capture_raw_tree(void *player) {
  boz_menu_raw_character_count = 0u;
  boz_menu_capture_overflow = 0;
  if (!player) {
    return 0;
  }
  void *root = *(void **)((uint8_t *)player +
                          BOZ_FLASH_PLAYER_ROOT_SPRITE_OFFSET);
  if (!root) {
    return 0;
  }
  boz_menu_capture_character_recursive(root, NULL, -1, 0u);
  if (boz_menu_capture_overflow) {
    boz_menu_raw_character_count = 0u;
    return 0;
  }
  return boz_menu_raw_character_count != 0u;
}

static uint32_t boz_menu_pointer_hash(const void *pointer) {
  uintptr_t value = (uintptr_t)pointer;
  value ^= value >> 16;
  value *= (uintptr_t)0x7FEB352Du;
  value ^= value >> 15;
  return (uint32_t)value & (BOZ_MENU_TRACKING_HASH_CAPACITY - 1u);
}

static void boz_menu_build_tracking_hash(void) {
  memset(boz_menu_tracking_hash, 0xFF, sizeof(boz_menu_tracking_hash));
  for (uint32_t index = 0; index < boz_menu_tracked_character_count; index++) {
    uint32_t slot = boz_menu_pointer_hash(
        boz_menu_tracked_characters[index].character);
    for (uint32_t probe = 0; probe < BOZ_MENU_TRACKING_HASH_CAPACITY;
         probe++) {
      if (boz_menu_tracking_hash[slot] < 0) {
        boz_menu_tracking_hash[slot] = (int32_t)index;
        break;
      }
      slot = (slot + 1u) & (BOZ_MENU_TRACKING_HASH_CAPACITY - 1u);
    }
  }
}

static int32_t boz_menu_find_tracked_character(const void *character) {
  if (!character || !boz_menu_tracked_character_count) {
    return -1;
  }
  uint32_t slot = boz_menu_pointer_hash(character);
  for (uint32_t probe = 0; probe < BOZ_MENU_TRACKING_HASH_CAPACITY;
       probe++) {
    int32_t index = boz_menu_tracking_hash[slot];
    if (index < 0) {
      return -1;
    }
    if ((uint32_t)index < boz_menu_tracked_character_count &&
        boz_menu_tracked_characters[index].character == character) {
      return index;
    }
    slot = (slot + 1u) & (BOZ_MENU_TRACKING_HASH_CAPACITY - 1u);
  }
  return -1;
}

static int boz_menu_frame_progress_is_continuous(
    const BozMenuTrackedCharacter *old,
    const BozMenuRawCharacter *current) {
  if (!current->is_sprite) {
    return 1;
  }
  if (!old->is_sprite || old->definition != current->definition ||
      old->current_frame < 0 || current->current_frame < 0) {
    return 0;
  }
  /* MainPage's Back path sets m_reverse and advances the active screen with
   * prevFrame(), so its authored transition is the exact mirror of the
   * forward +1 path.  Accept one frame in either direction; larger jumps still
   * snap, and there is deliberately no reverse wrap because the SWF stops at
   * frame zero. */
  if (old->current_frame == current->current_frame ||
      current->current_frame == old->current_frame + 1 ||
      current->current_frame == old->current_frame - 1) {
    return 1;
  }
  return old->frame_count > 0 &&
         old->current_frame == old->frame_count - 1 &&
         current->current_frame == 0;
}

static void boz_menu_snap_tracked_character(
    BozMenuTrackedCharacter *tracked,
    const BozMenuRawCharacter *raw,
    int snap_subtree) {
  tracked->previous_pose = raw->pose;
  tracked->current_pose = raw->pose;
  tracked->interpolate = 0u;
  tracked->snap_subtree = (uint8_t)(snap_subtree != 0);
}

static void boz_menu_capture_tracking_state(void *player,
                                            uint32_t authored_ticks,
                                            int force_snap) {
  if (!boz_menu_capture_raw_tree(player)) {
    boz_menu_tracked_character_count = 0u;
    boz_menu_active_player = player;
    return;
  }

  boz_menu_build_tracking_hash();
  for (uint32_t index = 0; index < boz_menu_raw_character_count; index++) {
    const BozMenuRawCharacter *raw = &boz_menu_raw_characters[index];
    BozMenuTrackedCharacter *next = &boz_menu_next_tracked_characters[index];
    memset(next, 0, sizeof(*next));
    next->character = raw->character;
    next->parent = raw->parent;
    next->vtable = raw->vtable;
    next->definition = raw->definition;
    next->depth = raw->depth;
    next->current_frame = raw->current_frame;
    next->frame_count = raw->frame_count;
    next->is_sprite = raw->is_sprite;
    next->initialized = raw->initialized;

    int inherited_snap =
        raw->parent_index >= 0 &&
        (uint32_t)raw->parent_index < index &&
        boz_menu_next_tracked_characters[raw->parent_index].snap_subtree;
    int32_t old_index = boz_menu_find_tracked_character(raw->character);
    const BozMenuTrackedCharacter *old =
        old_index >= 0 ? &boz_menu_tracked_characters[old_index] : NULL;
    int identity_matches =
        old && old->parent == raw->parent && old->vtable == raw->vtable &&
        old->depth == raw->depth && old->is_sprite == raw->is_sprite &&
        old->initialized == raw->initialized &&
        (!raw->is_sprite || old->definition == raw->definition);
    int frame_continuous =
        identity_matches && boz_menu_frame_progress_is_continuous(old, raw);
    int discontinuity = force_snap || inherited_snap || !identity_matches ||
                        !frame_continuous || authored_ticks > 1u;

    if (discontinuity) {
      boz_menu_snap_tracked_character(next, raw, 1);
      continue;
    }

    if (authored_ticks == 1u) {
      next->previous_pose = old->current_pose;
      next->current_pose = raw->pose;
      next->interpolate =
          (uint8_t)!boz_menu_pose_equal(&next->previous_pose,
                                        &next->current_pose);
      next->snap_subtree = 0u;
      continue;
    }

    /* Native GameSWF animators run on every outer update.  If one changed an
     * object without an authored timeline step, keep that already-60-Hz value
     * exact while preserving any in-flight timeline interpolation elsewhere. */
    if (old->current_frame != raw->current_frame ||
        !boz_menu_pose_equal(&old->current_pose, &raw->pose)) {
      boz_menu_snap_tracked_character(next, raw,
                                      old->current_frame != raw->current_frame);
    } else {
      next->previous_pose = old->previous_pose;
      next->current_pose = old->current_pose;
      next->interpolate = old->interpolate;
      next->snap_subtree = 0u;
    }
  }

  BozMenuTrackedCharacter *old_buffer = boz_menu_tracked_characters;
  boz_menu_tracked_characters = boz_menu_next_tracked_characters;
  boz_menu_next_tracked_characters = old_buffer;
  boz_menu_tracked_character_count = boz_menu_raw_character_count;
  boz_menu_active_player = player;
}

static uint32_t boz_menu_count_authored_ticks(float accumulator_before,
                                               float accumulator_after,
                                               float frame_period,
                                               uint32_t delta_ms) {
  if (!(frame_period > 0.0001f) || frame_period > 1.0f ||
      accumulator_before < 0.0f || accumulator_after < 0.0f ||
      accumulator_before > frame_period * 2.0f ||
      accumulator_after > frame_period * 2.0f) {
    return UINT32_MAX;
  }

  /* Infer what the authoritative GameSWF update actually removed from its
   * accumulator.  Reading the post-update value avoids independently
   * reproducing a boundary comparison with slightly different float
   * rounding. */
  float removed = accumulator_before + (float)delta_ms * 0.001f -
                  accumulator_after;
  float tolerance = frame_period * 0.02f + 0.00001f;
  if (removed < -tolerance) {
    return UINT32_MAX;
  }
  if (removed < 0.0f) {
    removed = 0.0f;
  }
  float tick_value = removed / frame_period;
  if (tick_value > 8.5f) {
    return UINT32_MAX;
  }
  uint32_t ticks = (uint32_t)(tick_value + 0.5f);
  float residual = removed - (float)ticks * frame_period;
  if (residual < 0.0f) {
    residual = -residual;
  }
  return residual <= tolerance ? ticks : UINT32_MAX;
}

static float boz_menu_lerp_float(float previous, float current, float alpha) {
  return previous + (current - previous) * alpha;
}

static uint32_t boz_menu_lerp_ratio(uint32_t previous,
                                    uint32_t current,
                                    float alpha) {
  float value = (float)previous +
                ((float)current - (float)previous) * alpha;
  if (value <= 0.0f) {
    return 0u;
  }
  if (value >= 4294967040.0f) {
    return UINT32_MAX;
  }
  return (uint32_t)(value + 0.5f);
}

static int boz_menu_tracked_character_identity_is_live(
    const BozMenuTrackedCharacter *tracked) {
  if (!tracked || !tracked->character ||
      *(const uintptr_t *)tracked->character != tracked->vtable ||
      *(void **)((uint8_t *)tracked->character +
                 BOZ_GAMESWF_CHARACTER_PARENT_OFFSET) != tracked->parent ||
      *(const int32_t *)((const uint8_t *)tracked->character +
                        BOZ_GAMESWF_CHARACTER_DEPTH_OFFSET) != tracked->depth) {
    return 0;
  }
  if (!tracked->is_sprite) {
    return 1;
  }
  return *(void **)((uint8_t *)tracked->character +
                    BOZ_GAMESWF_SPRITE_DEFINITION_OFFSET) ==
             tracked->definition &&
         *(const uint8_t *)((const uint8_t *)tracked->character +
                            BOZ_GAMESWF_SPRITE_INITIALIZED_OFFSET) ==
             tracked->initialized;
}

static void boz_menu_apply_interpolated_poses(float alpha) {
  if (alpha < 0.0f) {
    alpha = 0.0f;
  } else if (alpha > 1.0f) {
    alpha = 1.0f;
  }
  for (uint32_t index = 0; index < boz_menu_tracked_character_count; index++) {
    BozMenuTrackedCharacter *tracked = &boz_menu_tracked_characters[index];
    tracked->applied = 0u;
    if (!tracked->interpolate || alpha >= 0.99999f ||
        (tracked->is_sprite && !tracked->initialized) ||
        !boz_menu_tracked_character_identity_is_live(tracked)) {
      continue;
    }

    BozMenuPose authoritative;
    boz_menu_copy_pose_from_character(&authoritative, tracked->character);
    if (!boz_menu_pose_equal(&authoritative, &tracked->current_pose)) {
      continue;
    }

    BozMenuPose presentation;
    for (uint32_t component = 0; component < 6u; component++) {
      presentation.matrix[component] = boz_menu_lerp_float(
          tracked->previous_pose.matrix[component],
          tracked->current_pose.matrix[component], alpha);
    }
    for (uint32_t component = 0; component < 8u; component++) {
      presentation.color_transform[component] = boz_menu_lerp_float(
          tracked->previous_pose.color_transform[component],
          tracked->current_pose.color_transform[component], alpha);
    }
    presentation.ratio = boz_menu_lerp_ratio(
        tracked->previous_pose.ratio, tracked->current_pose.ratio, alpha);
    boz_menu_copy_pose_to_character(tracked->character, &presentation);
    tracked->applied = 1u;
  }
}

static void boz_menu_restore_authoritative_poses(void) {
  for (uint32_t index = boz_menu_tracked_character_count; index > 0u;
       index--) {
    BozMenuTrackedCharacter *tracked =
        &boz_menu_tracked_characters[index - 1u];
    if (tracked->applied &&
        boz_menu_tracked_character_identity_is_live(tracked)) {
      boz_menu_copy_pose_to_character(tracked->character,
                                      &tracked->current_pose);
    }
    tracked->applied = 0u;
  }
}

__attribute__((naked)) static void
boz_menu_flash_movie_update_gateway(void *flash_movie, uint32_t delta_ms) {
  __asm__ volatile(
      "push {r4, r5, lr}\n"
      "vpush {d8}\n"
      "mov r4, r0\n"
      "movw r12, #:lower16:boz_menu_flash_movie_update_continue_addr\n"
      "movt r12, #:upper16:boz_menu_flash_movie_update_continue_addr\n"
      "ldr r12, [r12]\n"
      "bx r12\n");
}

__attribute__((naked)) static void
boz_menu_flash_movie_render_gateway(void *flash_movie) {
  __asm__ volatile(
      "push {r0, r1, r4, lr}\n"
      "mov r4, r0\n"
      "movw r12, #:lower16:boz_menu_flash_memory_group_enter_addr\n"
      "movt r12, #:upper16:boz_menu_flash_memory_group_enter_addr\n"
      "ldr r12, [r12]\n"
      "blx r12\n"
      "movw r12, #:lower16:boz_menu_flash_movie_render_continue_addr\n"
      "movt r12, #:upper16:boz_menu_flash_movie_render_continue_addr\n"
      "ldr r12, [r12]\n"
      "bx r12\n");
}

__attribute__((noinline)) static void
boz_menu_flash_movie_update_hook(void *flash_movie, uint32_t delta_ms) {
  void *player_before =
      flash_movie ? *(void **)((uint8_t *)flash_movie +
                               BOZ_FLASH_MOVIE_PLAYER_OFFSET)
                  : NULL;
  float accumulator_before =
      player_before
          ? *(const float *)((const uint8_t *)player_before +
                             BOZ_FLASH_PLAYER_TIMELINE_ACCUMULATOR_OFFSET)
          : 0.0f;
  float frame_period_before =
      player_before
          ? *(const float *)((const uint8_t *)player_before +
                             BOZ_FLASH_PLAYER_FRAME_PERIOD_OFFSET)
          : 0.0f;

  boz_menu_flash_movie_update_gateway(flash_movie, delta_ms);
  if (!boz_menu_presentation_enabled || !flash_movie) {
    return;
  }

  void *player = *(void **)((uint8_t *)flash_movie +
                            BOZ_FLASH_MOVIE_PLAYER_OFFSET);
  if (!player) {
    boz_menu_tracked_character_count = 0u;
    boz_menu_active_player = NULL;
    return;
  }
  float frame_period =
      *(const float *)((const uint8_t *)player +
                       BOZ_FLASH_PLAYER_FRAME_PERIOD_OFFSET);
  float accumulator_after =
      *(const float *)((const uint8_t *)player +
                       BOZ_FLASH_PLAYER_TIMELINE_ACCUMULATOR_OFFSET);
  int reset = player != player_before || player != boz_menu_active_player ||
              !(frame_period > 0.0001f) || frame_period > 1.0f ||
              !(boz_menu_active_frame_period > 0.0001f) ||
              frame_period != frame_period_before ||
              frame_period != boz_menu_active_frame_period;
  uint32_t ticks = reset
                        ? UINT32_MAX
                        : boz_menu_count_authored_ticks(
                              accumulator_before, accumulator_after,
                              frame_period, delta_ms);
  boz_menu_capture_tracking_state(player, ticks, reset || ticks == UINT32_MAX);
  boz_menu_active_frame_period = frame_period;
}

__attribute__((noinline)) static void
boz_menu_flash_movie_render_hook(void *flash_movie) {
  if (!boz_menu_presentation_enabled || !flash_movie ||
      boz_menu_render_depth != 0u) {
    boz_menu_flash_movie_render_gateway(flash_movie);
    return;
  }

  void *player = *(void **)((uint8_t *)flash_movie +
                            BOZ_FLASH_MOVIE_PLAYER_OFFSET);
  void *root = player ? *(void **)((uint8_t *)player +
                                   BOZ_FLASH_PLAYER_ROOT_SPRITE_OFFSET)
                      : NULL;
  if (!player || !root || player != boz_menu_active_player ||
      !*(const uint8_t *)((const uint8_t *)root +
                          BOZ_GAMESWF_SPRITE_INITIALIZED_OFFSET) ||
      !boz_menu_tracked_character_count) {
    boz_menu_flash_movie_render_gateway(flash_movie);
    if (player && root) {
      float period = *(const float *)((const uint8_t *)player +
                                     BOZ_FLASH_PLAYER_FRAME_PERIOD_OFFSET);
      boz_menu_capture_tracking_state(player, UINT32_MAX, 1);
      boz_menu_active_frame_period = period;
    }
    return;
  }

  float frame_period =
      *(const float *)((const uint8_t *)player +
                       BOZ_FLASH_PLAYER_FRAME_PERIOD_OFFSET);
  float accumulator =
      *(const float *)((const uint8_t *)player +
                       BOZ_FLASH_PLAYER_TIMELINE_ACCUMULATOR_OFFSET);
  float alpha = frame_period > 0.0001f ? accumulator / frame_period : 1.0f;
  boz_menu_render_depth++;
  boz_menu_apply_interpolated_poses(alpha);
  boz_menu_flash_movie_render_gateway(flash_movie);
  boz_menu_restore_authoritative_poses();
  boz_menu_render_depth--;
}

static int boz_menu_write_thumb_trampoline(uintptr_t target,
                                            uintptr_t hook) {
  if (!target || (target & 3u) != 0u || !hook) {
    return -1;
  }
  const uint32_t patch[2] = {
      0xf000f8dfu, /* LDR.W PC, [PC, #0] */
      ((uint32_t)hook) | 1u,
  };
  int result =
      kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(patch));
  return 0;
}

void boz_menu_smoothing_install_runtime(void) {
  if (boz_menu_smoothing_initialized) {
    return;
  }
  boz_menu_smoothing_initialized = 1;

  boz_menu_presentation_enabled = 0;
  boz_menu_tracked_character_count = 0u;
  boz_menu_active_player = NULL;
  boz_menu_active_frame_period = 0.0f;

  uintptr_t update = s3e_vita_runtime_addr(BOZ_FLASH_MOVIE_UPDATE_ADDR);
  uintptr_t update_continue =
      s3e_vita_runtime_addr(BOZ_FLASH_MOVIE_UPDATE_CONTINUE_ADDR);
  uintptr_t render = s3e_vita_runtime_addr(BOZ_FLASH_MOVIE_RENDER_ADDR);
  uintptr_t render_continue =
      s3e_vita_runtime_addr(BOZ_FLASH_MOVIE_RENDER_CONTINUE_ADDR);
  uintptr_t memory_enter =
      s3e_vita_runtime_addr(BOZ_FLASH_MEMORY_GROUP_ENTER_ADDR);
  uintptr_t sprite_render =
      s3e_vita_runtime_addr(BOZ_GAMESWF_SPRITE_RENDER_ADDR);
  if (!update || !update_continue || !render || !render_continue ||
      !memory_enter || !sprite_render) {
    return;
  }

  static const uint32_t expected_update[2] = {
      0xed2db530u, /* PUSH {R4,R5,LR}; first half of VPUSH {D8} */
      0x46048b02u, /* second half of VPUSH {D8}; MOV R4,R0 */
  };
  static const uint32_t expected_render[2] = {
      0x4604b513u, /* PUSH {R0,R1,R4,LR}; MOV R4,R0 */
      0xf968f7ffu, /* BL fun_FlashMemoryGroup_Enter */
  };
  if (memcmp((const void *)update, expected_update,
             sizeof(expected_update)) != 0 ||
      memcmp((const void *)render, expected_render,
             sizeof(expected_render)) != 0) {
    return;
  }

  boz_menu_flash_movie_update_continue_addr = update_continue | 1u;
  boz_menu_flash_movie_render_continue_addr = render_continue | 1u;
  boz_menu_flash_memory_group_enter_addr = memory_enter | 1u;
  boz_menu_sprite_render_addr = sprite_render;

  /* Patch render first.  If the update patch were ever to fail, the render
   * hook remains a behaviorally inert pass-through because enable stays zero. */
  int result = boz_menu_write_thumb_trampoline(
      render, (uintptr_t)boz_menu_flash_movie_render_hook);
  if (result < 0) {
    return;
  }
  result = boz_menu_write_thumb_trampoline(
      update, (uintptr_t)boz_menu_flash_movie_update_hook);
  if (result < 0) {
    return;
  }

  boz_menu_presentation_enabled = 1;
}
