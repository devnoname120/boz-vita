#include "boz/boz_dead_ops_perf.h"

#include "boz/boz_camera_interpolation.h"
#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

/* Dead Ops AI and lifetime hot paths in BOZ 1.0.11. */
#define BOZ_CDO_AI_SEPARATION_ADDR 0x4A12DDFCu
#define BOZ_CDO_AI_CONTROLLER_TREE_GLOBAL_ADDR 0x4A462084u
#define BOZ_CDO_HORDE_COUNT_ACTIVE_ADDR 0x4A141F42u
#define BOZ_ENTITY_PROCESS_PENDING_ADDR 0x4A0BB5B0u
#define BOZ_CDO_PROJECTILE_IMPACT_EFFECTS_ADDR 0x4A15A2B8u
#define BOZ_CDO_PROJECTILE_QUATERNION_CALL_ADDR 0x4A15C5CCu
#define BOZ_CDO_PROJECTILE_QUATERNION_CONTINUE_ADDR 0x4A15C5D4u
#define BOZ_CDO_GORE_LIFETIME_LOOKUP_ADDR 0x4A13E960u
#define BOZ_CDO_GORE_LIFETIME_CONTINUE_ADDR 0x4A13E96Cu
#define BOZ_CDO_GORE_FADE_VALUE_ADDR 0x4A13EAE8u
#define BOZ_CDO_GORE_FADE_CONTINUE_ADDR 0x4A13EAF0u
#define BOZ_CDO_GORE_MAX_LOOKUP_ADDR 0x4A13F274u
#define BOZ_CDO_GORE_MAX_CONTINUE_ADDR 0x4A13F27Eu
#define BOZ_GFX_MAX_PARTICLES_LOOKUP_ADDR 0x4A1B5658u
#define BOZ_GFX_MAX_PARTICLES_CONTINUE_ADDR 0x4A1B5668u

#define BOZ_TRANSFORM_ENSURE_CURRENT_ADDR 0x4A0C2488u
#define BOZ_RBTREE_NEXT_NODE_ADDR 0x4A32BF98u
#define BOZ_GUEST_ALLOC_OR_THROW_ADDR 0x4A016772u
#define BOZ_RBTREE_CLEAR_KEEP_HEADER_ADDR 0x4A0BAFB4u
#define BOZ_RBTREE_ERASE_EQUAL_RANGE_ADDR 0x4A0BAFEAu
#define BOZ_ENTITY_REMOVE_QUEUED_ADDR 0x4A0BB3B4u
#define BOZ_COMPONENT_TABLE_REGISTRY_ADDR 0x4A0BA940u
#define BOZ_RBTREE_VALUE_MAP_FIND_ADDR 0x4A04EEB0u
#define BOZ_COMPONENT_APPLY_PENDING_STATE_ADDR 0x4A0BAEC4u
#define BOZ_SPAWN_MANAGER_GLOBAL_ADDR 0x4A460830u
#define BOZ_SPAWN_DEFINITION_AT_POSE_ADDR 0x4A1FA81Cu
#define BOZ_SOUND_LIST_PLAY_AT_POSITION_ADDR 0x4A1FA370u
#define BOZ_GFX_MODULE_REGISTER_ADDR 0x4A0C6F3Cu
#define BOZ_QUAT_FROM_MAT3X4_NORMALIZED_ADDR 0x4A248FD8u

#define BOZ_CDO_CONTROLLER_TRANSFORM_OFFSET 104u
#define BOZ_TRANSFORM_WORLD_TRANSLATION_OFFSET 92u
#define BOZ_PROJECTILE_HIERARCHY_OFFSET 44u
#define BOZ_HIERARCHY_WORLD_ORIENTATION_OFFSET 152u

#define BOZ_SEPARATION_MAX_CONTROLLERS 2048u
#define BOZ_SEPARATION_BUCKET_COUNT 4096u
#define BOZ_SEPARATION_CONTROLLER_HASH_COUNT 4096u
#define BOZ_RBTREE_HEADER_FIRST_OFFSET 8u
#define BOZ_RBTREE_HEADER_LAST_OFFSET 12u
#define BOZ_RBTREE_NODE_VALUE_OFFSET 16u
#define BOZ_RBTREE_HEADER_SIZE 20u

#define BOZ_IMPACT_EFFECT_BUDGET 12u
#define BOZ_IMPACT_EFFECT_CELL_SIZE 32.0f

typedef struct BozRbTree {
  void *header;
  uint32_t count;
} BozRbTree;

typedef struct BozSeparationEntry {
  void *controller;
  float x;
  float y;
  float z;
  int32_t cell_x;
  int32_t cell_z;
  int32_t next;
} BozSeparationEntry;

typedef struct BozImpactEffectKey {
  void *entity_definition;
  void *sound_list;
  int32_t cell_x;
  int32_t cell_y;
  int32_t cell_z;
} BozImpactEffectKey;

typedef void (*BozTransformEnsureCurrentFn)(void *transform);
typedef void *(*BozRbTreeNextNodeFn)(void *node);
typedef void *(*BozGuestAllocOrThrowFn)(uint32_t size);
typedef void *(*BozRbTreeClearKeepHeaderFn)(void *tree);
typedef uint32_t (*BozRbTreeEraseEqualRangeFn)(void *tree, const void *key);
typedef void (*BozEntityRemoveQueuedFn)(void *manager, void *queued_value, void *unused);
typedef void *(*BozComponentTableRegistryFn)(void);
typedef void *(*BozRbTreeValueMapFindFn)(void *map, uint32_t key);
typedef int (*BozComponentApplyPendingStateFn)(void *component);
typedef void *(*BozSpawnDefinitionAtPoseFn)(void *spawn_manager, void *definition, const float *world_position, const void *world_orientation,
                                            const char *entity_name, int add_mode, int apply_name_during_add);
typedef void *(*BozSoundListPlayAtPositionFn)(void *sound_list, const float *world_position);
typedef float *(*BozQuatFromMat3x4NormalizedFn)(float *out, const float *matrix);

static uintptr_t boz_transform_ensure_current_addr;
static uintptr_t boz_rbtree_next_node_addr;
static uintptr_t boz_guest_alloc_or_throw_addr;
static uintptr_t boz_rbtree_clear_keep_header_addr;
static uintptr_t boz_rbtree_erase_equal_range_addr;
static uintptr_t boz_entity_remove_queued_addr;
static uintptr_t boz_component_table_registry_addr;
static uintptr_t boz_rbtree_value_map_find_addr;
static uintptr_t boz_component_apply_pending_state_addr;
static uintptr_t boz_spawn_manager_global_addr;
static uintptr_t boz_spawn_definition_at_pose_addr;
static uintptr_t boz_sound_list_play_at_position_addr;
static uintptr_t boz_gfx_module_register_addr __attribute__((used));
static uintptr_t boz_gfx_max_particles_continue_addr __attribute__((used));
static uintptr_t boz_quat_from_mat3x4_normalized_addr;
static uintptr_t boz_projectile_quaternion_continue_addr __attribute__((used));
static uintptr_t boz_gore_lifetime_continue_addr __attribute__((used));
static uintptr_t boz_gore_fade_continue_addr __attribute__((used));
static uintptr_t boz_gore_max_continue_addr __attribute__((used));
static uint8_t boz_dead_ops_perf_installed;

static BozSeparationEntry boz_separation_entries[BOZ_SEPARATION_MAX_CONTROLLERS];
static int32_t boz_separation_buckets[BOZ_SEPARATION_BUCKET_COUNT];
static uint16_t boz_separation_controller_hash[BOZ_SEPARATION_CONTROLLER_HASH_COUNT];
static uint32_t boz_separation_entry_count;
static uint32_t boz_separation_cache_tick = UINT32_MAX;
static float boz_separation_cache_cell_size;
static uint8_t boz_separation_cache_valid;
static void **boz_cdo_ai_controller_tree_global;

static uint32_t boz_horde_count_cache_tick = UINT32_MAX;
static void *boz_horde_count_cache_manager;
static void *boz_horde_count_cache_unused;
static uint32_t boz_horde_count_cache_registry_offset;
static void *boz_horde_count_cache_global_base;
static uint32_t boz_horde_count_cache_value;

static BozRbTree boz_entity_removal_scratch;
static BozRbTree boz_component_state_scratch;

static BozImpactEffectKey boz_impact_effect_keys[BOZ_IMPACT_EFFECT_BUDGET];
static uint32_t boz_impact_effect_frame = UINT32_MAX;
static uint32_t boz_impact_effect_count;

static float boz_projectile_spawn_quaternion[4];
static uint8_t boz_projectile_spawn_quaternion_valid;

#define BOZ_GATEWAY_BODY                                                                                                                                       \
  __asm__ volatile(".rept 8\n"                                                                                                                                 \
                   ".word 0\n"                                                                                                                                 \
                   ".endr\n")

__attribute__((naked, noinline, noclone, no_icf, used, aligned(4))) static float *boz_separation_original_gateway(float *out, void *controller, float range,
                                                                                                                  float factor) {
  BOZ_GATEWAY_BODY;
}

__attribute__((naked, noinline, noclone, no_icf, used, aligned(4))) static uint32_t
boz_horde_count_original_gateway(void *manager, void *unused, uint32_t registry_offset, void *global_base) {
  BOZ_GATEWAY_BODY;
}

__attribute__((naked, noinline, noclone, no_icf, used, aligned(4))) static void boz_entity_process_original_gateway(void *manager) { BOZ_GATEWAY_BODY; }

static uint32_t boz_pointer_hash(const void *pointer, uint32_t mask) {
  uintptr_t value = (uintptr_t)pointer;
  return (uint32_t)((value >> 4u) ^ (value >> 13u) ^ (value >> 21u)) & mask;
}

static uint32_t boz_cell_hash(int32_t x, int32_t z) {
  uint32_t value = (uint32_t)x * 0x8DA6B343u;
  value ^= (uint32_t)z * 0xD8163841u;
  value ^= value >> 16u;
  return value & (BOZ_SEPARATION_BUCKET_COUNT - 1u);
}

static int boz_position_to_cell(float position, float inverse_cell_size, int32_t *cell_out) {
  float scaled = position * inverse_cell_size;
  if (!isfinite(scaled) || scaled <= (float)INT32_MIN || scaled >= (float)INT32_MAX) {
    return 0;
  }
  *cell_out = (int32_t)floorf(scaled);
  return 1;
}

static int boz_separation_controller_index_insert(void *controller, uint32_t entry_index) {
  uint32_t index = boz_pointer_hash(controller, BOZ_SEPARATION_CONTROLLER_HASH_COUNT - 1u);
  for (uint32_t probe = 0u; probe < BOZ_SEPARATION_CONTROLLER_HASH_COUNT; ++probe) {
    uint16_t *slot = &boz_separation_controller_hash[(index + probe) & (BOZ_SEPARATION_CONTROLLER_HASH_COUNT - 1u)];
    if (*slot == 0u) {
      *slot = (uint16_t)(entry_index + 1u);
      return 1;
    }
  }
  return 0;
}

static int32_t boz_separation_controller_index(void *controller) {
  uint32_t index = boz_pointer_hash(controller, BOZ_SEPARATION_CONTROLLER_HASH_COUNT - 1u);
  for (uint32_t probe = 0u; probe < BOZ_SEPARATION_CONTROLLER_HASH_COUNT; ++probe) {
    uint16_t slot = boz_separation_controller_hash[(index + probe) & (BOZ_SEPARATION_CONTROLLER_HASH_COUNT - 1u)];
    if (slot == 0u) {
      return -1;
    }
    BozSeparationEntry *entry = &boz_separation_entries[slot - 1u];
    if (entry->controller == controller) {
      return (int32_t)(slot - 1u);
    }
  }
  return -1;
}

static int boz_rebuild_separation_cache(float cell_size, uint32_t tick) {
  if (!boz_cdo_ai_controller_tree_global || !*boz_cdo_ai_controller_tree_global || cell_size <= 0.0f || !isfinite(cell_size)) {
    return 0;
  }

  void *header = *boz_cdo_ai_controller_tree_global;
  void *node = *(void **)((uint8_t *)header + BOZ_RBTREE_HEADER_FIRST_OFFSET);
  float inverse_cell_size = 1.0f / cell_size;
  memset(boz_separation_buckets, 0xff, sizeof(boz_separation_buckets));
  memset(boz_separation_controller_hash, 0, sizeof(boz_separation_controller_hash));
  boz_separation_entry_count = 0u;

  BozTransformEnsureCurrentFn ensure_current = (BozTransformEnsureCurrentFn)boz_transform_ensure_current_addr;
  BozRbTreeNextNodeFn next_node = (BozRbTreeNextNodeFn)boz_rbtree_next_node_addr;
  uint32_t visited = 0u;
  while (node && node != header && visited < 8192u) {
    ++visited;
    /* CDO controller trees store their pointer at node + 0x14. */
    void *controller = *(void **)((uint8_t *)node + 20u);
    void *transform = controller ? *(void **)((uint8_t *)controller + BOZ_CDO_CONTROLLER_TRANSFORM_OFFSET) : NULL;
    if (controller && transform) {
      if (boz_separation_entry_count >= BOZ_SEPARATION_MAX_CONTROLLERS) {
        return 0;
      }
      ensure_current(transform);
      const float *translation = (const float *)((const uint8_t *)transform + BOZ_TRANSFORM_WORLD_TRANSLATION_OFFSET);
      BozSeparationEntry *entry = &boz_separation_entries[boz_separation_entry_count];
      entry->controller = controller;
      entry->x = translation[0];
      entry->y = translation[1];
      entry->z = translation[2];
      if (!isfinite(entry->x) || !isfinite(entry->y) || !isfinite(entry->z) || !boz_position_to_cell(entry->x, inverse_cell_size, &entry->cell_x) ||
          !boz_position_to_cell(entry->z, inverse_cell_size, &entry->cell_z) ||
          !boz_separation_controller_index_insert(controller, boz_separation_entry_count)) {
        return 0;
      }
      uint32_t bucket = boz_cell_hash(entry->cell_x, entry->cell_z);
      entry->next = boz_separation_buckets[bucket];
      boz_separation_buckets[bucket] = (int32_t)boz_separation_entry_count;
      ++boz_separation_entry_count;
    }
    node = next_node(node);
  }
  if (node != header) {
    return 0;
  }

  boz_separation_cache_tick = tick;
  boz_separation_cache_cell_size = cell_size;
  boz_separation_cache_valid = 1u;
  return 1;
}

__attribute__((used, noinline)) static float *boz_separation_hook(float *out, void *controller, float range, float factor) {
  if (!out) {
    return out;
  }
  out[0] = 0.0f;
  out[1] = 0.0f;
  out[2] = 0.0f;

  float cell_size = fabsf(range);
  float range_squared = range * range;
  if (!controller || !isfinite(cell_size) || cell_size <= 0.0f || !isfinite(range_squared) || range_squared <= 0.1f || factor == 0.0f) {
    return out;
  }

  uint32_t tick = boz_camera_interpolation_get_fixed_tick_serial();
  if (tick == 0u) {
    return boz_separation_original_gateway(out, controller, range, factor);
  }
  if (!boz_separation_cache_valid || boz_separation_cache_tick != tick || boz_separation_cache_cell_size != cell_size) {
    boz_separation_cache_valid = 0u;
    if (!boz_rebuild_separation_cache(cell_size, tick)) {
      return boz_separation_original_gateway(out, controller, range, factor);
    }
  }

  int32_t self_index = boz_separation_controller_index(controller);
  if (self_index < 0) {
    return boz_separation_original_gateway(out, controller, range, factor);
  }

  const BozSeparationEntry *self = &boz_separation_entries[(uint32_t)self_index];
  float sum_x = 0.0f;
  float sum_y = 0.0f;
  float sum_z = 0.0f;
  uint32_t count = 0u;
  for (int32_t cell_z = self->cell_z - 1; cell_z <= self->cell_z + 1; ++cell_z) {
    for (int32_t cell_x = self->cell_x - 1; cell_x <= self->cell_x + 1; ++cell_x) {
      int32_t entry_index = boz_separation_buckets[boz_cell_hash(cell_x, cell_z)];
      while (entry_index >= 0) {
        const BozSeparationEntry *entry = &boz_separation_entries[(uint32_t)entry_index];
        entry_index = entry->next;
        if (entry->controller == controller || entry->cell_x != cell_x || entry->cell_z != cell_z) {
          continue;
        }
        float delta_x = self->x - entry->x;
        float delta_y = self->y - entry->y;
        float delta_z = self->z - entry->z;
        float distance_squared = delta_x * delta_x + delta_y * delta_y + delta_z * delta_z;
        if (distance_squared <= 0.1f) {
          distance_squared = 0.1f;
        }
        if (distance_squared < range_squared) {
          ++count;
          sum_x += delta_x / distance_squared;
          sum_y += delta_y / distance_squared;
          sum_z += delta_z / distance_squared;
        }
      }
    }
  }
  if (count) {
    float scale = factor / (float)count;
    out[0] = sum_x * scale;
    out[1] = sum_y * scale;
    out[2] = sum_z * scale;
  }
  return out;
}

__attribute__((used, noinline)) static uint32_t boz_horde_count_hook(void *manager, void *unused, uint32_t registry_offset, void *global_base) {
  uint32_t tick = boz_camera_interpolation_get_fixed_tick_serial();
  if (tick != 0u && tick == boz_horde_count_cache_tick && manager == boz_horde_count_cache_manager && unused == boz_horde_count_cache_unused &&
      registry_offset == boz_horde_count_cache_registry_offset && global_base == boz_horde_count_cache_global_base) {
    return boz_horde_count_cache_value;
  }

  uint32_t value = boz_horde_count_original_gateway(manager, unused, registry_offset, global_base);
  if (tick != 0u) {
    boz_horde_count_cache_tick = tick;
    boz_horde_count_cache_manager = manager;
    boz_horde_count_cache_unused = unused;
    boz_horde_count_cache_registry_offset = registry_offset;
    boz_horde_count_cache_global_base = global_base;
    boz_horde_count_cache_value = value;
  }
  return value;
}

static int boz_rb_tree_initialize(BozRbTree *tree) {
  if (tree->header) {
    return 1;
  }
  BozGuestAllocOrThrowFn allocate = (BozGuestAllocOrThrowFn)boz_guest_alloc_or_throw_addr;
  void *header = allocate(BOZ_RBTREE_HEADER_SIZE);
  if (!header) {
    return 0;
  }
  memset(header, 0, BOZ_RBTREE_HEADER_SIZE);
  *(void **)((uint8_t *)header + BOZ_RBTREE_HEADER_FIRST_OFFSET) = header;
  *(void **)((uint8_t *)header + BOZ_RBTREE_HEADER_LAST_OFFSET) = header;
  tree->header = header;
  tree->count = 0u;
  return 1;
}

static void boz_rb_tree_swap(BozRbTree *left, BozRbTree *right) {
  BozRbTree temporary = *left;
  *left = *right;
  *right = temporary;
}

__attribute__((used, noinline)) static void boz_entity_process_pending_hook(void *manager) {
  if (!manager || !boz_rb_tree_initialize(&boz_entity_removal_scratch) || !boz_rb_tree_initialize(&boz_component_state_scratch)) {
    boz_entity_process_original_gateway(manager);
    return;
  }

  BozRbTree *removals = (BozRbTree *)((uint8_t *)manager + 16u);
  if (removals->count) {
    boz_rb_tree_swap(removals, &boz_entity_removal_scratch);
    BozEntityRemoveQueuedFn remove_queued = (BozEntityRemoveQueuedFn)boz_entity_remove_queued_addr;
    BozRbTreeEraseEqualRangeFn erase_equal_range = (BozRbTreeEraseEqualRangeFn)boz_rbtree_erase_equal_range_addr;
    while (boz_entity_removal_scratch.count) {
      void *node = *(void **)((uint8_t *)boz_entity_removal_scratch.header + BOZ_RBTREE_HEADER_FIRST_OFFSET);
      if (!node || node == boz_entity_removal_scratch.header) {
        ((BozRbTreeClearKeepHeaderFn)boz_rbtree_clear_keep_header_addr)(&boz_entity_removal_scratch);
        break;
      }
      void *key = (uint8_t *)node + BOZ_RBTREE_NODE_VALUE_OFFSET;
      void *queued_value = *(void **)key;
      remove_queued(manager, queued_value, NULL);
      erase_equal_range(&boz_entity_removal_scratch, key);
    }
  }

  BozRbTree *component_states = (BozRbTree *)((uint8_t *)manager + 28u);
  if (!component_states->count) {
    return;
  }
  boz_rb_tree_swap(component_states, &boz_component_state_scratch);

  BozComponentTableRegistryFn get_registry = (BozComponentTableRegistryFn)boz_component_table_registry_addr;
  BozRbTreeValueMapFindFn find_component = (BozRbTreeValueMapFindFn)boz_rbtree_value_map_find_addr;
  BozComponentApplyPendingStateFn apply_pending = (BozComponentApplyPendingStateFn)boz_component_apply_pending_state_addr;
  BozRbTreeNextNodeFn next_node = (BozRbTreeNextNodeFn)boz_rbtree_next_node_addr;
  void *registry = get_registry();
  void *table_sentinel = registry ? *(void **)((uint8_t *)registry + 12u) : NULL;
  void *table_node = table_sentinel ? *(void **)table_sentinel : NULL;
  while (table_node && table_node != table_sentinel) {
    void *next_table_node = *(void **)table_node;
    void *component_map = *(void **)((uint8_t *)table_node + 8u);
    void *pending_node = *(void **)((uint8_t *)boz_component_state_scratch.header + BOZ_RBTREE_HEADER_FIRST_OFFSET);
    while (pending_node && pending_node != boz_component_state_scratch.header) {
      void *queued_value = *(void **)((uint8_t *)pending_node + BOZ_RBTREE_NODE_VALUE_OFFSET);
      if (component_map && queued_value) {
        uint32_t entity_id = *(const uint32_t *)((const uint8_t *)queued_value + 4u);
        void *component = find_component(component_map, entity_id);
        if (component) {
          apply_pending(component);
        }
      }
      pending_node = next_node(pending_node);
    }
    table_node = next_table_node;
  }

  ((BozRbTreeClearKeepHeaderFn)boz_rbtree_clear_keep_header_addr)(&boz_component_state_scratch);
}

static int boz_impact_position_cell(float value, int32_t *cell_out) { return boz_position_to_cell(value, 1.0f / BOZ_IMPACT_EFFECT_CELL_SIZE, cell_out); }

static void boz_spawn_projectile_impact_effects(void *projectile, const float *position, void *entity_definition, void *sound_list) {
  if (entity_definition && projectile) {
    void *hierarchy = *(void **)((uint8_t *)projectile + BOZ_PROJECTILE_HIERARCHY_OFFSET);
    void *spawn_manager = boz_spawn_manager_global_addr ? *(void **)boz_spawn_manager_global_addr : NULL;
    if (hierarchy && spawn_manager) {
      const void *orientation = (const uint8_t *)hierarchy + BOZ_HIERARCHY_WORLD_ORIENTATION_OFFSET;
      ((BozSpawnDefinitionAtPoseFn)boz_spawn_definition_at_pose_addr)(spawn_manager, entity_definition, position, orientation, NULL, 0, 0);
    }
  }
  if (sound_list) {
    ((BozSoundListPlayAtPositionFn)boz_sound_list_play_at_position_addr)(sound_list, position);
  }
}

__attribute__((used, noinline)) static void boz_projectile_impact_effects_hook(void *projectile, const float *position, void *entity_definition,
                                                                               void *sound_list) {
  if (!position || (!entity_definition && !sound_list)) {
    return;
  }

  uint32_t frame = boz_camera_interpolation_get_presentation_frame();
  if (frame == 0u) {
    boz_spawn_projectile_impact_effects(projectile, position, entity_definition, sound_list);
    return;
  }
  if (frame != boz_impact_effect_frame) {
    boz_impact_effect_frame = frame;
    boz_impact_effect_count = 0u;
  }

  BozImpactEffectKey key = {
      .entity_definition = entity_definition,
      .sound_list = sound_list,
  };
  if (!boz_impact_position_cell(position[0], &key.cell_x) || !boz_impact_position_cell(position[1], &key.cell_y) ||
      !boz_impact_position_cell(position[2], &key.cell_z)) {
    return;
  }
  for (uint32_t i = 0u; i < boz_impact_effect_count; ++i) {
    const BozImpactEffectKey *existing = &boz_impact_effect_keys[i];
    if (existing->entity_definition == key.entity_definition && existing->sound_list == key.sound_list && existing->cell_x == key.cell_x &&
        existing->cell_y == key.cell_y && existing->cell_z == key.cell_z) {
      return;
    }
  }
  if (boz_impact_effect_count >= BOZ_IMPACT_EFFECT_BUDGET) {
    return;
  }
  boz_impact_effect_keys[boz_impact_effect_count++] = key;
  boz_spawn_projectile_impact_effects(projectile, position, entity_definition, sound_list);
}

__attribute__((used, noinline)) static float *boz_projectile_quaternion_cached(float *out, const float *matrix, uint32_t projectile_index) {
  if (projectile_index == 0u || !boz_projectile_spawn_quaternion_valid) {
    ((BozQuatFromMat3x4NormalizedFn)boz_quat_from_mat3x4_normalized_addr)(out, matrix);
    memcpy(boz_projectile_spawn_quaternion, out, sizeof(boz_projectile_spawn_quaternion));
    boz_projectile_spawn_quaternion_valid = 1u;
  } else {
    memcpy(out, boz_projectile_spawn_quaternion, sizeof(boz_projectile_spawn_quaternion));
  }
  return out;
}

__attribute__((naked, used)) static void boz_projectile_quaternion_hook(void) {
  __asm__ volatile("mov r2, r9\n"
                   "bl boz_projectile_quaternion_cached\n"
                   "movs r3, #0\n"
                   "mov r0, r7\n"
                   "ldr r12, =boz_projectile_quaternion_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

__attribute__((naked, used)) static void boz_gore_lifetime_lookup_hook(void) {
  __asm__ volatile("blx r3\n"
                   "cbnz r0, 1f\n"
                   "movw r3, #10000\n"
                   "b 2f\n"
                   "1:\n"
                   "ldr r3, [r0, #16]\n"
                   "2:\n"
                   "movw r12, #5000\n"
                   "cmp r3, r12\n"
                   "it hi\n"
                   "movhi r3, r12\n"
                   "ldr r12, =boz_gore_lifetime_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

__attribute__((naked, used)) static void boz_gore_fade_value_hook(void) {
  __asm__ volatile("ldr r2, [r2, #16]\n"
                   "movw r12, #2000\n"
                   "cmp r2, r12\n"
                   "it hi\n"
                   "movhi r2, r12\n"
                   "add sp, sp, #16\n"
                   "pop.w {r4-r10, lr}\n"
                   "ldr r12, =boz_gore_fade_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

__attribute__((naked, used)) static void boz_gore_max_lookup_hook(void) {
  __asm__ volatile("blx r3\n"
                   "cbnz r0, 1f\n"
                   "movs r3, #100\n"
                   "b 2f\n"
                   "1:\n"
                   "ldr r3, [r0, #16]\n"
                   "2:\n"
                   "cmp r3, #40\n"
                   "it hi\n"
                   "movhi r3, #40\n"
                   "ldr r12, =boz_gore_max_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

__attribute__((naked, used)) static void boz_gfx_max_particles_lookup_hook(void) {
  __asm__ volatile("blx r3\n"
                   "cbnz r0, 1f\n"
                   "movw r0, #500\n"
                   "b 2f\n"
                   "1:\n"
                   "ldr r0, [r0, #16]\n"
                   "2:\n"
                   "movw r1, #1024\n"
                   "cmp r0, r1\n"
                   "bls 3f\n"
                   "mov r0, r1\n"
                   "3:\n"
                   "ldr r12, =boz_gfx_module_register_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "ldr r12, =boz_gfx_max_particles_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   ".ltorg\n");
}

static int boz_validate_code(uintptr_t target, const uint8_t *expected, size_t size) {
  if (!target || memcmp((const void *)target, expected, size) != 0) {
    return 0;
  }
  return 1;
}

static int boz_write_thumb_gateway(uintptr_t target, uintptr_t gateway, const uint8_t *displaced, size_t displaced_size) {
  uintptr_t gateway_code = gateway & ~(uintptr_t)1u;
  if (!target || !gateway_code || (gateway_code & 3u) != 0u || displaced_size > 20u) {
    return -1;
  }
  uint8_t code[32];
  memset(code, 0, sizeof(code));
  memcpy(code, displaced, displaced_size);
  size_t jump_offset = (displaced_size + 3u) & ~(size_t)3u;
  for (size_t offset = displaced_size; offset < jump_offset; offset += 2u) {
    code[offset] = 0x00u;
    code[offset + 1u] = 0xbfu;
  }
  uint32_t jump = 0xf000f8dfu;
  uint32_t continuation = ((uint32_t)target + (uint32_t)displaced_size) | 1u;
  memcpy(code + jump_offset, &jump, sizeof(jump));
  memcpy(code + jump_offset + sizeof(jump), &continuation, sizeof(continuation));
  size_t code_size = jump_offset + 8u;
  int result = kuKernelCpuUnrestrictedMemcpy((void *)gateway_code, code, code_size);
  if (result >= 0) {
    kuKernelFlushCaches((void *)gateway_code, code_size);
  }
  return result;
}

static int boz_write_aligned_thumb_replacement(uintptr_t target, uintptr_t hook) {
  if (!target || (target & 3u) != 0u) {
    return -1;
  }
  uint32_t patch[2] = {
      0xf000f8dfu,
      ((uint32_t)hook) | 1u,
  };
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result >= 0) {
    kuKernelFlushCaches((void *)target, sizeof(patch));
  }
  return result;
}

static int boz_write_unaligned_thumb_replacement(uintptr_t target, uintptr_t hook) {
  if (!target || (target & 3u) != 2u) {
    return -1;
  }
  uint8_t patch[10];
  uint16_t nop = 0xbf00u;
  uint32_t jump = 0xf000f8dfu;
  uint32_t hook_address = ((uint32_t)hook) | 1u;
  memcpy(patch, &nop, sizeof(nop));
  memcpy(patch + 2u, &jump, sizeof(jump));
  memcpy(patch + 6u, &hook_address, sizeof(hook_address));
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result >= 0) {
    kuKernelFlushCaches((void *)target, sizeof(patch));
  }
  return result;
}

void boz_dead_ops_perf_install_runtime(void) {
  if (boz_dead_ops_perf_installed) {
    return;
  }

  uintptr_t separation = s3e_vita_runtime_addr(BOZ_CDO_AI_SEPARATION_ADDR);
  uintptr_t horde_count = s3e_vita_runtime_addr(BOZ_CDO_HORDE_COUNT_ACTIVE_ADDR);
  uintptr_t entity_pending = s3e_vita_runtime_addr(BOZ_ENTITY_PROCESS_PENDING_ADDR);
  uintptr_t impact_effects = s3e_vita_runtime_addr(BOZ_CDO_PROJECTILE_IMPACT_EFFECTS_ADDR);
  uintptr_t projectile_quaternion = s3e_vita_runtime_addr(BOZ_CDO_PROJECTILE_QUATERNION_CALL_ADDR);
  uintptr_t gore_lifetime = s3e_vita_runtime_addr(BOZ_CDO_GORE_LIFETIME_LOOKUP_ADDR);
  uintptr_t gore_fade = s3e_vita_runtime_addr(BOZ_CDO_GORE_FADE_VALUE_ADDR);
  uintptr_t gore_max = s3e_vita_runtime_addr(BOZ_CDO_GORE_MAX_LOOKUP_ADDR);
  uintptr_t particle_lookup = s3e_vita_runtime_addr(BOZ_GFX_MAX_PARTICLES_LOOKUP_ADDR);

  static const uint8_t separation_expected[8] = {
      0x2d, 0xe9, 0xf0, 0x47, 0x2d, 0xed, 0x08, 0x8b,
  };
  static const uint8_t horde_count_expected[10] = {
      0x70, 0xb5, 0x00, 0x25, 0x9b, 0x58, 0x5e, 0x68, 0xb4, 0x68,
  };
  static const uint8_t entity_pending_expected[8] = {
      0xf0, 0xb5, 0x04, 0x46, 0x43, 0x69, 0x85, 0xb0,
  };
  static const uint8_t impact_effects_expected[8] = {
      0x7f, 0xb5, 0x0d, 0x46, 0x1e, 0x46, 0x62, 0xb1,
  };
  static const uint8_t projectile_quaternion_expected[8] = {
      0xec, 0xf0, 0x04, 0xed, 0x00, 0x23, 0x38, 0x46,
  };
  static const uint8_t gore_lifetime_expected[8] = {
      0x98, 0x47, 0x08, 0xb1, 0x03, 0x69, 0x01, 0xe0,
  };
  static const uint8_t gore_fade_expected[8] = {
      0x12, 0x69, 0x04, 0xb0, 0xbd, 0xe8, 0xf0, 0x47,
  };
  static const uint8_t gore_max_expected[8] = {
      0x98, 0x47, 0x08, 0xb1, 0x03, 0x69, 0x00, 0xe0,
  };
  static const uint8_t particle_lookup_expected[8] = {
      0x98, 0x47, 0x08, 0xb1, 0x00, 0x69, 0x01, 0xe0,
  };
  if (!boz_validate_code(separation, separation_expected, sizeof(separation_expected)) ||
      !boz_validate_code(horde_count, horde_count_expected, sizeof(horde_count_expected)) ||
      !boz_validate_code(entity_pending, entity_pending_expected, sizeof(entity_pending_expected)) ||
      !boz_validate_code(impact_effects, impact_effects_expected, sizeof(impact_effects_expected)) ||
      !boz_validate_code(projectile_quaternion, projectile_quaternion_expected, sizeof(projectile_quaternion_expected)) ||
      !boz_validate_code(gore_lifetime, gore_lifetime_expected, sizeof(gore_lifetime_expected)) ||
      !boz_validate_code(gore_fade, gore_fade_expected, sizeof(gore_fade_expected)) ||
      !boz_validate_code(gore_max, gore_max_expected, sizeof(gore_max_expected)) ||
      !boz_validate_code(particle_lookup, particle_lookup_expected, sizeof(particle_lookup_expected))) {
    return;
  }

  uintptr_t controller_tree_global = s3e_vita_runtime_addr(BOZ_CDO_AI_CONTROLLER_TREE_GLOBAL_ADDR);
  uintptr_t transform_ensure = s3e_vita_runtime_addr(BOZ_TRANSFORM_ENSURE_CURRENT_ADDR);
  uintptr_t next_node = s3e_vita_runtime_addr(BOZ_RBTREE_NEXT_NODE_ADDR);
  uintptr_t guest_alloc = s3e_vita_runtime_addr(BOZ_GUEST_ALLOC_OR_THROW_ADDR);
  uintptr_t clear_tree = s3e_vita_runtime_addr(BOZ_RBTREE_CLEAR_KEEP_HEADER_ADDR);
  uintptr_t erase_equal = s3e_vita_runtime_addr(BOZ_RBTREE_ERASE_EQUAL_RANGE_ADDR);
  uintptr_t remove_queued = s3e_vita_runtime_addr(BOZ_ENTITY_REMOVE_QUEUED_ADDR);
  uintptr_t component_registry = s3e_vita_runtime_addr(BOZ_COMPONENT_TABLE_REGISTRY_ADDR);
  uintptr_t map_find = s3e_vita_runtime_addr(BOZ_RBTREE_VALUE_MAP_FIND_ADDR);
  uintptr_t apply_pending = s3e_vita_runtime_addr(BOZ_COMPONENT_APPLY_PENDING_STATE_ADDR);
  uintptr_t spawn_manager_global = s3e_vita_runtime_addr(BOZ_SPAWN_MANAGER_GLOBAL_ADDR);
  uintptr_t spawn_definition = s3e_vita_runtime_addr(BOZ_SPAWN_DEFINITION_AT_POSE_ADDR);
  uintptr_t sound_list_play = s3e_vita_runtime_addr(BOZ_SOUND_LIST_PLAY_AT_POSITION_ADDR);
  uintptr_t gfx_register = s3e_vita_runtime_addr(BOZ_GFX_MODULE_REGISTER_ADDR);
  uintptr_t quat_from_matrix = s3e_vita_runtime_addr(BOZ_QUAT_FROM_MAT3X4_NORMALIZED_ADDR);
  uintptr_t projectile_quaternion_continue = s3e_vita_runtime_addr(BOZ_CDO_PROJECTILE_QUATERNION_CONTINUE_ADDR);
  uintptr_t gore_lifetime_continue = s3e_vita_runtime_addr(BOZ_CDO_GORE_LIFETIME_CONTINUE_ADDR);
  uintptr_t gore_fade_continue = s3e_vita_runtime_addr(BOZ_CDO_GORE_FADE_CONTINUE_ADDR);
  uintptr_t gore_max_continue = s3e_vita_runtime_addr(BOZ_CDO_GORE_MAX_CONTINUE_ADDR);
  uintptr_t particle_continue = s3e_vita_runtime_addr(BOZ_GFX_MAX_PARTICLES_CONTINUE_ADDR);
  if (!controller_tree_global || !transform_ensure || !next_node || !guest_alloc || !clear_tree || !erase_equal || !remove_queued || !component_registry ||
      !map_find || !apply_pending || !spawn_manager_global || !spawn_definition || !sound_list_play || !gfx_register || !quat_from_matrix ||
      !projectile_quaternion_continue || !gore_lifetime_continue || !gore_fade_continue || !gore_max_continue || !particle_continue) {
    return;
  }

  boz_cdo_ai_controller_tree_global = (void **)controller_tree_global;
  boz_transform_ensure_current_addr = transform_ensure | 1u;
  /* Sony's shared RB-tree successor routine is ARM code. */
  boz_rbtree_next_node_addr = next_node;
  boz_guest_alloc_or_throw_addr = guest_alloc | 1u;
  boz_rbtree_clear_keep_header_addr = clear_tree | 1u;
  boz_rbtree_erase_equal_range_addr = erase_equal | 1u;
  boz_entity_remove_queued_addr = remove_queued | 1u;
  boz_component_table_registry_addr = component_registry | 1u;
  boz_rbtree_value_map_find_addr = map_find | 1u;
  boz_component_apply_pending_state_addr = apply_pending | 1u;
  boz_spawn_manager_global_addr = spawn_manager_global;
  boz_spawn_definition_at_pose_addr = spawn_definition | 1u;
  boz_sound_list_play_at_position_addr = sound_list_play | 1u;
  boz_gfx_module_register_addr = gfx_register | 1u;
  boz_quat_from_mat3x4_normalized_addr = quat_from_matrix;
  boz_projectile_quaternion_continue_addr = projectile_quaternion_continue | 1u;
  boz_gore_lifetime_continue_addr = gore_lifetime_continue | 1u;
  boz_gore_fade_continue_addr = gore_fade_continue | 1u;
  boz_gore_max_continue_addr = gore_max_continue | 1u;
  boz_gfx_max_particles_continue_addr = particle_continue | 1u;

  int result = boz_write_thumb_gateway(separation, (uintptr_t)boz_separation_original_gateway, separation_expected, sizeof(separation_expected));
  if (result >= 0) {
    result = boz_write_thumb_gateway(horde_count, (uintptr_t)boz_horde_count_original_gateway, horde_count_expected, sizeof(horde_count_expected));
  }
  if (result >= 0) {
    result = boz_write_thumb_gateway(entity_pending, (uintptr_t)boz_entity_process_original_gateway, entity_pending_expected, sizeof(entity_pending_expected));
  }
  if (result < 0) {
    return;
  }

  result = boz_write_aligned_thumb_replacement(separation, (uintptr_t)boz_separation_hook);
  if (result >= 0) {
    result = boz_write_unaligned_thumb_replacement(horde_count, (uintptr_t)boz_horde_count_hook);
  }
  if (result >= 0) {
    result = boz_write_aligned_thumb_replacement(entity_pending, (uintptr_t)boz_entity_process_pending_hook);
  }
  if (result >= 0) {
    result = boz_write_aligned_thumb_replacement(impact_effects, (uintptr_t)boz_projectile_impact_effects_hook);
  }
  if (result >= 0) {
    result = boz_write_aligned_thumb_replacement(projectile_quaternion, (uintptr_t)boz_projectile_quaternion_hook);
  }
  if (result >= 0) {
    result = boz_write_aligned_thumb_replacement(gore_lifetime, (uintptr_t)boz_gore_lifetime_lookup_hook);
  }
  if (result >= 0) {
    result = boz_write_aligned_thumb_replacement(gore_fade, (uintptr_t)boz_gore_fade_value_hook);
  }
  if (result >= 0) {
    result = boz_write_aligned_thumb_replacement(gore_max, (uintptr_t)boz_gore_max_lookup_hook);
  }
  if (result >= 0) {
    result = boz_write_aligned_thumb_replacement(particle_lookup, (uintptr_t)boz_gfx_max_particles_lookup_hook);
  }
  if (result < 0) {
    return;
  }

  boz_separation_cache_valid = 0u;
  boz_horde_count_cache_tick = UINT32_MAX;
  boz_impact_effect_frame = UINT32_MAX;
  boz_projectile_spawn_quaternion_valid = 0u;
  boz_dead_ops_perf_installed = 1u;
}
