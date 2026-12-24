#include "boz/boz_dead_ops_profile.h"

#include "boz/boz_gl.h"
#include "boz/boz_vertex_program_cache.h"
#include "marmalade/s3e_vita.h"

#include <kubridge.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include <ctype.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Records enough of one Dead Ops match to trace a slowdown that builds up over
 * time without needing a second run:
 *  - frame time per engine class, by replacing the director's list walkers;
 *  - live entity counts and ages per entity spec, by hooking entity creation;
 *  - call-stack samples of the game thread, for costs inside one class.
 *
 * The director walks two intrusive lists: component tables (one per class)
 * and systems (managers, physics). Each walker below is a complete C
 * replacement for one BOZ 1.0.11 routine, so no displaced code is needed. */
#define BOZ_PROFILE_LOG_FORMAT DATA_PATH "dead_ops_profile_%02u.csv"
#define BOZ_PROFILE_SAMPLES_FORMAT DATA_PATH "dead_ops_profile_%02u.bin"
#define BOZ_PROFILE_CAMERA_FORMAT DATA_PATH "dead_ops_profile_%02u.cam"
#define BOZ_PROFILE_LOG_LIMIT 100u
#define BOZ_PROFILE_CAMERA_COUNT 4096u
#define BOZ_PROFILE_WINDOW_FRAMES 300u
/* Prime, so sampling cannot lock onto the alternating fixed-tick cadence. */
#define BOZ_PROFILE_SAMPLE_INTERVAL 13u
#define BOZ_PROFILE_ENTRY_COUNT 1024u
#define BOZ_PROFILE_BUFFER_SIZE 131072u
#define BOZ_PROFILE_BIRTH_COUNT 8192u
#define BOZ_PROFILE_SPEC_COUNT 1024u

#define BOZ_ENTITY_CREATE_ADDR 0x4A0BB64Eu
#define BOZ_ENTITY_MANAGER_GLOBAL_ADDR 0x4A457920u
#define BOZ_COMPONENT_REGISTRY_ADDR 0x4A0BA940u
#define BOZ_DIRECTOR_RENDER_ADDR 0x4A0BA9E8u
#define BOZ_SCENE_RENDER_ADDR 0x4A0C0EE8u
#define BOZ_SCENE_MANAGER_GLOBAL_ADDR 0x4A45791Cu
#define BOZ_SYSTEM_MANAGER_GLOBAL_ADDR 0x4A4519A4u
#define BOZ_IMAGE_BASE_ADDR 0x4A000000u
#define BOZ_IMAGE_CODE_SIZE 0x3E0000u
#define BOZ_EBOOT_CODE_BASE 0x81000000u
#define BOZ_EBOOT_CODE_SIZE 0x300000u

#define BOZ_PROFILE_SAMPLER_PRIORITY (0x10000100 - 16)
#define BOZ_PROFILE_SAMPLER_STACK_SIZE 0x4000
#define BOZ_PROFILE_STACK_SAMPLE_COUNT 1024u
#define BOZ_PROFILE_STACK_SAMPLE_CALLERS 30u
#define BOZ_PROFILE_STACK_SCAN_WORDS 1024u

#define BOZ_COMPONENT_LIST_OFFSET 0x0Cu
#define BOZ_SYSTEM_LIST_OFFSET 0x10u
#define BOZ_LIST_NODE_VALUE_OFFSET 0x08u
#define BOZ_TREE_HEADER_OFFSET 0x04u
#define BOZ_COMPONENT_TABLE_COUNT_OFFSET 0x08u
#define BOZ_ENTITY_ID_OFFSET 0x04u
#define BOZ_ENTITY_SPEC_HASH_OFFSET 0x04u
#define BOZ_SYSTEM_PHASE_OFFSET 0x10u
#define BOZ_SYSTEM_ACTIVE_OFFSET 0x18u

typedef enum BozProfileGroup {
  BOZ_PROFILE_FIXED,
  BOZ_PROFILE_UPDATE,
  BOZ_PROFILE_RENDER,
  BOZ_PROFILE_GROUP_COUNT,
} BozProfileGroup;

typedef struct BozProfileEntry {
  void *object;
  void **vtable;
  uint32_t live_count;
  uint32_t time_us[BOZ_PROFILE_GROUP_COUNT];
  uint8_t is_component;
} BozProfileEntry;

typedef struct BozProfileTreeNode {
  uint32_t color;
  struct BozProfileTreeNode *parent;
  struct BozProfileTreeNode *left;
  struct BozProfileTreeNode *right;
  uint32_t key;
  void *value;
} BozProfileTreeNode;

typedef struct BozProfileBirth {
  uint32_t entity_id;
  uint32_t spec_hash;
  uint32_t seconds;
} BozProfileBirth;

typedef struct BozProfileSpec {
  uint32_t hash;
  uint32_t live;
  uint32_t created;
  uint32_t oldest_seconds;
  uint32_t example_id;
  uint8_t used;
  uint8_t described;
} BozProfileSpec;

typedef struct BozProfileStackSample {
  uint32_t frame;
  /* Class being updated, 1 while the scene is drawn, or 0 elsewhere. */
  uint32_t vtable;
  /* Outermost first. */
  uint32_t callers[BOZ_PROFILE_STACK_SAMPLE_CALLERS];
} BozProfileStackSample;

typedef void *(*BozEntityCreateFn)(void *manager, void *spec, uint32_t mode, uint32_t name_hash);
typedef void *(*BozComponentRegistryFn)(void);
typedef void (*BozProfileVoidFn)(void *object);
typedef uint32_t (*BozProfileChannelFn)(void *object);
typedef void (*BozProfileFixedFn)(void *object, uint32_t phase);

static BozProfileEntry boz_profile_entries[BOZ_PROFILE_ENTRY_COUNT];
static char boz_profile_buffer[BOZ_PROFILE_BUFFER_SIZE];
static size_t boz_profile_buffer_used;
/* Non-zero while the sampler thread owns boz_profile_buffer. */
static uint32_t boz_profile_pending_size;
static char boz_profile_log_path[sizeof(BOZ_PROFILE_LOG_FORMAT) + 8];
static char boz_profile_samples_path[sizeof(BOZ_PROFILE_SAMPLES_FORMAT) + 8];
static char boz_profile_camera_path[sizeof(BOZ_PROFILE_CAMERA_FORMAT) + 8];
/* Single producer (game thread), single consumer (sampler thread). */
static BozProfileCameraSample boz_profile_camera_samples[BOZ_PROFILE_CAMERA_COUNT];
static uint32_t boz_profile_camera_head;
static uint32_t boz_profile_camera_tail;
static BozProfileBirth boz_profile_births[2][BOZ_PROFILE_BIRTH_COUNT];
static uint32_t boz_profile_birth_set;
static uint32_t boz_profile_birth_used;
static BozProfileSpec boz_profile_specs[BOZ_PROFILE_SPEC_COUNT];
static BozProfileStackSample boz_profile_stack_samples[BOZ_PROFILE_STACK_SAMPLE_COUNT];
static SceUID boz_profile_game_thread;
static uint32_t boz_profile_image_base;
static uint32_t boz_profile_total_frames;
/* What the game thread is running, published for the sampler thread. */
static void *volatile boz_profile_current_vtable;
static volatile uint32_t boz_profile_current_sp;
static int boz_profile_sampler_running;
static int boz_profile_sampler_error;
static uint8_t boz_profile_installed;
static uint8_t boz_profile_sampling;
static uint32_t boz_profile_window;
static uint32_t boz_profile_frames;
static uint32_t boz_profile_sampled_frames;
static uint32_t boz_profile_fixed_dispatches;
static uint32_t boz_profile_frame_start_us;
static uint32_t boz_profile_swap_start_us;
static uint32_t boz_profile_frame_max_us;
static uint64_t boz_profile_frame_total_us;
static uint64_t boz_profile_swap_total_us;
static uint64_t boz_profile_scene_total_us;

static uint32_t boz_profile_now(void) { return sceKernelGetProcessTimeLow(); }

static void *boz_profile_virtual(void *object, uint32_t slot_offset) { return *(void **)(*(uint8_t **)object + slot_offset); }

static BozProfileEntry *boz_profile_entry(void *object) {
  uint32_t index = (uint32_t)((uintptr_t)object >> 3u) * 0x9E3779B1u >> 22u;
  for (uint32_t probe = 0u; probe < BOZ_PROFILE_ENTRY_COUNT; ++probe) {
    BozProfileEntry *entry = &boz_profile_entries[(index + probe) & (BOZ_PROFILE_ENTRY_COUNT - 1u)];
    if (!entry->object) {
      entry->object = object;
    }
    if (entry->object == object) {
      return entry;
    }
  }
  return NULL;
}

/* Consecutive objects share a timestamp: one clock read per non-empty object. */
static uint32_t boz_profile_charge(void *object, int is_component, BozProfileGroup group, uint32_t start_us) {
  uint32_t now = boz_profile_now();
  BozProfileEntry *entry = boz_profile_entry(object);
  if (entry) {
    entry->time_us[group] += now - start_us;
    entry->vtable = *(void ***)object;
    entry->is_component = (uint8_t)is_component;
    if (is_component) {
      entry->live_count = *(uint32_t *)((uint8_t *)object + BOZ_COMPONENT_TABLE_COUNT_OFFSET);
    }
  }
  return now;
}

/* Inlined so that sp is the walker's own: callee frames start right below. */
__attribute__((always_inline)) static inline uint32_t boz_profile_stack_pointer(void) {
  uint32_t sp;
  __asm__ volatile("mov %0, sp" : "=r"(sp));
  return sp;
}

static void boz_profile_walk_components(void *registry, uint32_t slot_offset, BozProfileGroup group) {
  void **sentinel = *(void ***)((uint8_t *)registry + BOZ_COMPONENT_LIST_OFFSET);
  int sampling = boz_profile_sampling;
  void *outer_vtable = boz_profile_current_vtable;
  uint32_t outer_sp = boz_profile_current_sp;
  boz_profile_current_sp = boz_profile_stack_pointer();
  uint32_t start_us = sampling ? boz_profile_now() : 0u;
  for (void **node = (void **)*sentinel; node != sentinel; node = (void **)*node) {
    void *table = *(void **)((uint8_t *)node + BOZ_LIST_NODE_VALUE_OFFSET);
    int timed = sampling && *(uint32_t *)((uint8_t *)table + BOZ_COMPONENT_TABLE_COUNT_OFFSET);
    boz_profile_current_vtable = *(void **)table;
    ((BozProfileVoidFn)boz_profile_virtual(table, slot_offset))(table);
    if (timed) {
      start_us = boz_profile_charge(table, 1, group, start_us);
    }
  }
  boz_profile_current_vtable = outer_vtable;
  boz_profile_current_sp = outer_sp;
}

static void boz_profile_walk_systems(void *registry, uint32_t slot_offset, BozProfileGroup group) {
  void **sentinel = *(void ***)((uint8_t *)registry + BOZ_SYSTEM_LIST_OFFSET);
  int sampling = boz_profile_sampling;
  void *outer_vtable = boz_profile_current_vtable;
  uint32_t outer_sp = boz_profile_current_sp;
  boz_profile_current_sp = boz_profile_stack_pointer();
  uint32_t start_us = sampling ? boz_profile_now() : 0u;
  for (void **node = (void **)*sentinel; node != sentinel; node = (void **)*node) {
    void *system = *(void **)((uint8_t *)node + BOZ_LIST_NODE_VALUE_OFFSET);
    if (!*((uint8_t *)system + BOZ_SYSTEM_ACTIVE_OFFSET)) {
      continue;
    }
    boz_profile_current_vtable = *(void **)system;
    ((BozProfileVoidFn)boz_profile_virtual(system, slot_offset))(system);
    if (sampling) {
      start_us = boz_profile_charge(system, 0, group, start_us);
    }
  }
  boz_profile_current_vtable = outer_vtable;
  boz_profile_current_sp = outer_sp;
}

__attribute__((used, noinline)) static void boz_profile_components_begin(void *registry) {
  boz_profile_walk_components(registry, 0x20u, BOZ_PROFILE_UPDATE);
}
__attribute__((used, noinline)) static void boz_profile_components_update(void *registry) {
  boz_profile_walk_components(registry, 0x28u, BOZ_PROFILE_UPDATE);
}
__attribute__((used, noinline)) static void boz_profile_components_late(void *registry) {
  boz_profile_walk_components(registry, 0x34u, BOZ_PROFILE_UPDATE);
}
__attribute__((used, noinline)) static void boz_profile_components_always(void *registry) {
  boz_profile_walk_components(registry, 0x2Cu, BOZ_PROFILE_UPDATE);
}
__attribute__((used, noinline)) static void boz_profile_components_render(void *registry) {
  boz_profile_walk_components(registry, 0x30u, BOZ_PROFILE_RENDER);
}
__attribute__((used, noinline)) static void boz_profile_systems_begin(void *registry) {
  boz_profile_walk_systems(registry, 0x08u, BOZ_PROFILE_UPDATE);
}
__attribute__((used, noinline)) static void boz_profile_systems_update(void *registry) {
  boz_profile_walk_systems(registry, 0x10u, BOZ_PROFILE_UPDATE);
}
__attribute__((used, noinline)) static void boz_profile_systems_always(void *registry) {
  boz_profile_walk_systems(registry, 0x14u, BOZ_PROFILE_UPDATE);
}
__attribute__((used, noinline)) static void boz_profile_systems_render(void *registry) {
  boz_profile_walk_systems(registry, 0x18u, BOZ_PROFILE_RENDER);
}

__attribute__((used, noinline)) static void boz_profile_components_fixed(void *registry, uint32_t channel, uint32_t phase) {
  ++boz_profile_fixed_dispatches;
  void **sentinel = *(void ***)((uint8_t *)registry + BOZ_COMPONENT_LIST_OFFSET);
  int sampling = boz_profile_sampling;
  void *outer_vtable = boz_profile_current_vtable;
  uint32_t outer_sp = boz_profile_current_sp;
  boz_profile_current_sp = boz_profile_stack_pointer();
  uint32_t start_us = sampling ? boz_profile_now() : 0u;
  for (void **node = (void **)*sentinel; node != sentinel; node = (void **)*node) {
    void *table = *(void **)((uint8_t *)node + BOZ_LIST_NODE_VALUE_OFFSET);
    if (((BozProfileChannelFn)boz_profile_virtual(table, 0x18u))(table) != channel) {
      continue;
    }
    int timed = sampling && *(uint32_t *)((uint8_t *)table + BOZ_COMPONENT_TABLE_COUNT_OFFSET);
    boz_profile_current_vtable = *(void **)table;
    ((BozProfileFixedFn)boz_profile_virtual(table, 0x24u))(table, phase);
    if (timed) {
      start_us = boz_profile_charge(table, 1, BOZ_PROFILE_FIXED, start_us);
    }
  }
  boz_profile_current_vtable = outer_vtable;
  boz_profile_current_sp = outer_sp;
}

__attribute__((used, noinline)) static void boz_profile_systems_fixed(void *registry, uint32_t channel, uint32_t phase) {
  void **sentinel = *(void ***)((uint8_t *)registry + BOZ_SYSTEM_LIST_OFFSET);
  int sampling = boz_profile_sampling;
  void *outer_vtable = boz_profile_current_vtable;
  uint32_t outer_sp = boz_profile_current_sp;
  boz_profile_current_sp = boz_profile_stack_pointer();
  uint32_t start_us = sampling ? boz_profile_now() : 0u;
  for (void **node = (void **)*sentinel; node != sentinel; node = (void **)*node) {
    void *system = *(void **)((uint8_t *)node + BOZ_LIST_NODE_VALUE_OFFSET);
    if (!*((uint8_t *)system + BOZ_SYSTEM_ACTIVE_OFFSET) || ((BozProfileChannelFn)boz_profile_virtual(system, 0x00u))(system) != channel ||
        *(uint32_t *)((uint8_t *)system + BOZ_SYSTEM_PHASE_OFFSET) != phase) {
      continue;
    }
    boz_profile_current_vtable = *(void **)system;
    ((BozProfileFixedFn)boz_profile_virtual(system, 0x0Cu))(system, phase);
    if (sampling) {
      start_us = boz_profile_charge(system, 0, BOZ_PROFILE_FIXED, start_us);
    }
  }
  boz_profile_current_vtable = outer_vtable;
  boz_profile_current_sp = outer_sp;
}

/* CIsDirector's render step. Drawing the scene is one call that holds most of
 * the late-match slowdown, so give its stack samples their own base frame. */
__attribute__((used, noinline)) static void boz_profile_director_render(void) {
  uint32_t outer_sp = boz_profile_current_sp;
  void *scene_manager = *(void **)s3e_vita_runtime_addr(BOZ_SCENE_MANAGER_GLOBAL_ADDR);
  uintptr_t scene_render = s3e_vita_runtime_addr(BOZ_SCENE_RENDER_ADDR) | 1u;
  uint32_t start_us = boz_profile_now();
  boz_profile_current_sp = boz_profile_stack_pointer();
  boz_profile_current_vtable = (void *)1;
  ((BozProfileVoidFn)scene_render)(scene_manager);
  boz_profile_current_vtable = NULL;
  boz_profile_current_sp = outer_sp;
  boz_profile_scene_total_us += boz_profile_now() - start_us;

  boz_profile_components_render(((BozComponentRegistryFn)(s3e_vita_runtime_addr(BOZ_COMPONENT_REGISTRY_ADDR) | 1u))());
  boz_profile_systems_render(*(void **)s3e_vita_runtime_addr(BOZ_SYSTEM_MANAGER_GLOBAL_ADDR));
}

__attribute__((naked, noinline, noclone, no_icf, used, aligned(4))) static void *boz_profile_entity_create_gateway(void *manager, void *spec, uint32_t mode,
                                                                                                                 uint32_t name_hash) {
  __asm__ volatile(".rept 8\n"
                   ".word 0\n"
                   ".endr\n");
}

static uint32_t boz_profile_seconds(void) { return (uint32_t)(sceKernelGetProcessTimeWide() / 1000000u); }

static BozProfileBirth *boz_profile_birth_slot(BozProfileBirth *births, uint32_t entity_id) {
  uint32_t index = entity_id * 0x9E3779B1u >> 19u;
  while (births[index].entity_id && births[index].entity_id != entity_id) {
    index = (index + 1u) & (BOZ_PROFILE_BIRTH_COUNT - 1u);
  }
  return &births[index];
}

static BozProfileSpec *boz_profile_spec(uint32_t hash) {
  uint32_t index = hash * 0x9E3779B1u >> 22u;
  for (uint32_t probe = 0u; probe < BOZ_PROFILE_SPEC_COUNT; ++probe) {
    BozProfileSpec *spec = &boz_profile_specs[(index + probe) & (BOZ_PROFILE_SPEC_COUNT - 1u)];
    if (!spec->used) {
      spec->used = 1u;
      spec->hash = hash;
    }
    if (spec->hash == hash) {
      return spec;
    }
  }
  return NULL;
}

/* Every spawn, including each child of a spec, goes through this routine. */
__attribute__((used, noinline)) static void *boz_profile_entity_create(void *manager, void *spec, uint32_t mode, uint32_t name_hash) {
  void *entity = ((BozEntityCreateFn)((uintptr_t)boz_profile_entity_create_gateway | 1u))(manager, spec, mode, name_hash);
  if (!entity) {
    return NULL;
  }
  uint32_t entity_id = *(uint32_t *)((uint8_t *)entity + BOZ_ENTITY_ID_OFFSET);
  uint32_t spec_hash = *(uint32_t *)((uint8_t *)spec + BOZ_ENTITY_SPEC_HASH_OFFSET);
  /* Keep free slots so probing always terminates. */
  if (entity_id && boz_profile_birth_used < BOZ_PROFILE_BIRTH_COUNT * 3u / 4u) {
    BozProfileBirth *birth = boz_profile_birth_slot(boz_profile_births[boz_profile_birth_set], entity_id);
    boz_profile_birth_used += birth->entity_id == 0u;
    birth->entity_id = entity_id;
    birth->spec_hash = spec_hash;
    birth->seconds = boz_profile_seconds();
  }
  BozProfileSpec *stats = boz_profile_spec(spec_hash);
  if (stats) {
    ++stats->created;
  }
  return entity;
}

static BozProfileTreeNode *boz_profile_tree_next(BozProfileTreeNode *node) {
  if (node->right) {
    node = node->right;
    while (node->left) {
      node = node->left;
    }
    return node;
  }
  BozProfileTreeNode *parent = node->parent;
  while (node == parent->right) {
    node = parent;
    parent = parent->parent;
  }
  /* A lone root's successor is the header itself. */
  return node->right != parent ? parent : node;
}

static int boz_profile_tree_contains(const BozProfileTreeNode *header, uint32_t key) {
  const BozProfileTreeNode *node = header->parent;
  while (node && node->key != key) {
    node = key < node->key ? node->left : node->right;
  }
  return node != NULL;
}

static int boz_profile_printf(const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  size_t available = sizeof(boz_profile_buffer) - boz_profile_buffer_used;
  int length = vsnprintf(boz_profile_buffer + boz_profile_buffer_used, available, format, arguments);
  va_end(arguments);
  if (length < 0 || (size_t)length >= available) {
    return 0;
  }
  boz_profile_buffer_used += (size_t)length;
  return 1;
}

/* Itanium RTTI: vtable[-1] is the type_info, whose second word is the name.
 * The object may be gone by now, but its vtable is part of the game image. */
static void boz_profile_class_name(void **vtable, char *out, size_t out_size) {
  static const char table_prefix[] = "17CIsComponentTableI";
  const char *name = ((const char **)vtable[-1])[1];
  size_t trim = 0u;
  if (strncmp(name, table_prefix, sizeof(table_prefix) - 1u) == 0) {
    name += sizeof(table_prefix) - 1u;
    trim = 1u;
  }
  while (isdigit((unsigned char)*name)) {
    ++name;
  }
  size_t length = strlen(name);
  length = length > trim ? length - trim : 0u;
  snprintf(out, out_size, "%.*s", (int)length, name);
}

static void boz_profile_append_file(const char *file_path, const void *data, size_t size) {
  SceUID file = sceIoOpen(file_path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
  if (file >= 0) {
    sceIoWrite(file, data, size);
    sceIoClose(file);
  }
}

/* Counts live entities per spec and drops the births of removed ones. */
static void boz_profile_count_entities(void) {
  void *manager = *(void **)s3e_vita_runtime_addr(BOZ_ENTITY_MANAGER_GLOBAL_ADDR);
  if (!manager) {
    return;
  }
  BozProfileBirth *births = boz_profile_births[boz_profile_birth_set];
  BozProfileBirth *kept = boz_profile_births[boz_profile_birth_set ^ 1u];
  memset(kept, 0, sizeof(boz_profile_births[0]));
  boz_profile_birth_used = 0u;
  BozProfileTreeNode *header = *(BozProfileTreeNode **)((uint8_t *)manager + BOZ_TREE_HEADER_OFFSET);
  for (BozProfileTreeNode *node = header->left; node != header; node = boz_profile_tree_next(node)) {
    BozProfileBirth *birth = boz_profile_birth_slot(births, node->key);
    BozProfileSpec *spec = birth->entity_id ? boz_profile_spec(birth->spec_hash) : NULL;
    if (!spec) {
      continue;
    }
    if (!spec->live || birth->seconds < spec->oldest_seconds) {
      spec->oldest_seconds = birth->seconds;
    }
    ++spec->live;
    spec->example_id = birth->entity_id;
    *boz_profile_birth_slot(kept, birth->entity_id) = *birth;
    ++boz_profile_birth_used;
  }
  boz_profile_birth_set ^= 1u;
}

/* Spec names exist only as hashes, so list the components each one carries. */
static int boz_profile_describe_spec(const BozProfileSpec *spec) {
  void *registry = ((BozComponentRegistryFn)(s3e_vita_runtime_addr(BOZ_COMPONENT_REGISTRY_ADDR) | 1u))();
  void **sentinel = *(void ***)((uint8_t *)registry + BOZ_COMPONENT_LIST_OFFSET);
  size_t start = boz_profile_buffer_used;
  int complete = boz_profile_printf("spec,%08x", (unsigned)spec->hash);
  for (void **node = (void **)*sentinel; complete && node != sentinel; node = (void **)*node) {
    void *table = *(void **)((uint8_t *)node + BOZ_LIST_NODE_VALUE_OFFSET);
    if (boz_profile_tree_contains(*(BozProfileTreeNode **)((uint8_t *)table + BOZ_TREE_HEADER_OFFSET), spec->example_id)) {
      char name[96];
      boz_profile_class_name(*(void ***)table, name, sizeof(name));
      complete = boz_profile_printf(",%s", name);
    }
  }
  if (!complete || !boz_profile_printf("\n")) {
    boz_profile_buffer_used = start;
    return 0;
  }
  return 1;
}

static void boz_profile_flush_window(void) {
  if (__atomic_load_n(&boz_profile_pending_size, __ATOMIC_ACQUIRE)) {
    /* The previous window is still being written: extend this one instead. */
    return;
  }
  struct mallinfo heap = mallinfo();
  uint32_t frames = boz_profile_frames;
  uint32_t samples = boz_profile_sampled_frames ? boz_profile_sampled_frames : 1u;
  uint32_t seconds = boz_profile_seconds();
  BozGlProfileCounters gl = boz_gl_profile_take_counters();
  BozVertexProgramCacheStats vertex = boz_vertex_program_cache_take_stats();
  boz_profile_buffer_used = 0u;
  boz_profile_count_entities();
  boz_profile_printf("frame,%u,%u,last_frame=%u,frames=%u,avg_us=%u,max_us=%u,swap_us=%u,scene_us=%u,fixed_dispatches_x100=%u,heap_used=%u,heap_free=%u,"
                     "heap_free_chunks=%u,gl_buffers=%u,draws=%u,draw_vertices=%u,buffer_uploads=%u,buffer_bytes=%u,texture_uploads=%u,entities=%u,"
                     "vertex_lookups=%u,vertex_misses=%u,vertex_resets=%u,vertex_detached=%u,vertex_unresolved=%u,sampler=%08x\n",
                     (unsigned)boz_profile_window, (unsigned)seconds, (unsigned)boz_profile_total_frames, (unsigned)frames,
                     (unsigned)(boz_profile_frame_total_us / frames), (unsigned)boz_profile_frame_max_us, (unsigned)(boz_profile_swap_total_us / frames),
                     (unsigned)(boz_profile_scene_total_us / frames),
                     (unsigned)(boz_profile_fixed_dispatches * 100u / frames), (unsigned)heap.uordblks, (unsigned)heap.fordblks, (unsigned)heap.ordblks,
                     (unsigned)gl.buffers, (unsigned)(gl.draws / frames), (unsigned)(gl.vertices / frames), (unsigned)(gl.buffer_uploads / frames),
                     (unsigned)(gl.buffer_bytes / frames), (unsigned)gl.texture_uploads, (unsigned)boz_profile_birth_used,
                     (unsigned)vertex.lookups, (unsigned)vertex.misses, (unsigned)vertex.resets, (unsigned)vertex.detached, (unsigned)vertex.unresolved,
                     (unsigned)boz_profile_sampler_error);
  for (uint32_t i = 0u; i < BOZ_PROFILE_ENTRY_COUNT; ++i) {
    BozProfileEntry *entry = &boz_profile_entries[i];
    uint32_t total = entry->time_us[BOZ_PROFILE_FIXED] + entry->time_us[BOZ_PROFILE_UPDATE] + entry->time_us[BOZ_PROFILE_RENDER];
    if (!entry->object || (total / samples == 0u && entry->live_count == 0u)) {
      continue;
    }
    char name[96];
    boz_profile_class_name(entry->vtable, name, sizeof(name));
    boz_profile_printf("%s,%u,%u,%s,%u,%u,%u,%u\n", entry->is_component ? "component" : "system", (unsigned)boz_profile_window, (unsigned)seconds, name,
                       (unsigned)entry->live_count, (unsigned)(entry->time_us[BOZ_PROFILE_FIXED] / samples),
                       (unsigned)(entry->time_us[BOZ_PROFILE_UPDATE] / samples), (unsigned)(entry->time_us[BOZ_PROFILE_RENDER] / samples));
  }
  for (uint32_t i = 0u; i < BOZ_PROFILE_SPEC_COUNT; ++i) {
    BozProfileSpec *spec = &boz_profile_specs[i];
    if (spec->live || spec->created) {
      boz_profile_printf("entity,%u,%u,%08x,%u,%u,%u\n", (unsigned)boz_profile_window, (unsigned)seconds, (unsigned)spec->hash, (unsigned)spec->live,
                         (unsigned)spec->created, (unsigned)(spec->live ? seconds - spec->oldest_seconds : 0u));
    }
    if (spec->live && !spec->described) {
      spec->described = (uint8_t)boz_profile_describe_spec(spec);
    }
    spec->live = 0u;
    spec->created = 0u;
  }

  if (__atomic_load_n(&boz_profile_sampler_running, __ATOMIC_ACQUIRE)) {
    __atomic_store_n(&boz_profile_pending_size, (uint32_t)boz_profile_buffer_used, __ATOMIC_RELEASE);
  } else {
    boz_profile_append_file(boz_profile_log_path, boz_profile_buffer, boz_profile_buffer_used);
  }

  memset(boz_profile_entries, 0, sizeof(boz_profile_entries));
  boz_profile_frames = 0u;
  boz_profile_sampled_frames = 0u;
  boz_profile_fixed_dispatches = 0u;
  boz_profile_frame_max_us = 0u;
  boz_profile_frame_total_us = 0u;
  boz_profile_swap_total_us = 0u;
  boz_profile_scene_total_us = 0u;
  ++boz_profile_window;
}

static int boz_profile_is_code(uint32_t address) {
  return address - boz_profile_image_base < BOZ_IMAGE_CODE_SIZE || address - BOZ_EBOOT_CODE_BASE < BOZ_EBOOT_CODE_SIZE;
}

/* A return address always follows a call, which rejects most stray words. */
static int boz_profile_is_return_address(uint32_t address) {
  if (!boz_profile_is_code(address - 5u)) {
    return 0;
  }
  if (address & 1u) {
    const uint16_t *code = (const uint16_t *)(address - 5u);
    return ((code[0] & 0xf800u) == 0xf000u && (code[1] & 0xc000u) == 0xc000u) || (code[1] & 0xff87u) == 0x4780u;
  }
  if (address & 2u) {
    return 0;
  }
  uint32_t code = *(const uint32_t *)(address - 4u);
  return (code & 0x0f000000u) == 0x0b000000u || (code & 0xfe000000u) == 0xfa000000u || (code & 0x0ffffff0u) == 0x012fff30u;
}

/* Reads the running game thread's stack from its known outer frame inwards, as
 * reading its registers needs a thread attribute that retail units refuse.
 * Words past the live frames are left over from recent calls; the call chain is
 * checked against the game code offline. */
static void boz_profile_take_stack_sample(BozProfileStackSample *sample, uint32_t stack_base, uint32_t stack_end) {
  memset(sample, 0, sizeof(*sample));
  sample->frame = boz_profile_total_frames;
  sample->vtable = (uint32_t)boz_profile_current_vtable;
  uint32_t sp = boz_profile_current_sp;
  if (sp <= stack_base || sp > stack_end) {
    return;
  }
  uint32_t words = (sp - stack_base) / sizeof(uint32_t);
  if (words > BOZ_PROFILE_STACK_SCAN_WORDS) {
    words = BOZ_PROFILE_STACK_SCAN_WORDS;
  }
  uint32_t callers = 0u;
  for (uint32_t i = 1u; i <= words && callers < BOZ_PROFILE_STACK_SAMPLE_CALLERS; ++i) {
    uint32_t word = *((const volatile uint32_t *)sp - i);
    if (boz_profile_is_return_address(word)) {
      sample->callers[callers++] = word;
    }
  }
}

void boz_dead_ops_profile_camera(const BozProfileCameraSample *sample) {
  uint32_t head = boz_profile_camera_head;
  if (!boz_profile_installed || !boz_profile_sampler_running ||
      head - __atomic_load_n(&boz_profile_camera_tail, __ATOMIC_ACQUIRE) >= BOZ_PROFILE_CAMERA_COUNT) {
    return;
  }
  BozProfileCameraSample *slot = &boz_profile_camera_samples[head % BOZ_PROFILE_CAMERA_COUNT];
  *slot = *sample;
  slot->time_us = boz_profile_now();
  __atomic_store_n(&boz_profile_camera_head, head + 1u, __ATOMIC_RELEASE);
}

static void boz_profile_write_camera_samples(void) {
  uint32_t tail = boz_profile_camera_tail;
  uint32_t head = __atomic_load_n(&boz_profile_camera_head, __ATOMIC_ACQUIRE);
  while (tail != head) {
    uint32_t start = tail % BOZ_PROFILE_CAMERA_COUNT;
    uint32_t count = head - tail;
    if (count > BOZ_PROFILE_CAMERA_COUNT - start) {
      count = BOZ_PROFILE_CAMERA_COUNT - start;
    }
    boz_profile_append_file(boz_profile_camera_path, &boz_profile_camera_samples[start], count * sizeof(boz_profile_camera_samples[0]));
    tail += count;
  }
  __atomic_store_n(&boz_profile_camera_tail, tail, __ATOMIC_RELEASE);
}

static int boz_profile_sampler_entry(SceSize args, void *argp) {
  (void)args;
  (void)argp;
  SceKernelThreadInfo info;
  memset(&info, 0, sizeof(info));
  info.size = sizeof(info);
  boz_profile_sampler_error = sceKernelGetThreadInfo(boz_profile_game_thread, &info);
  uint32_t stack_base = (uint32_t)info.stack;
  uint32_t stack_end = stack_base + (uint32_t)info.stackSize;
  uint32_t random = 0x2545F491u;
  uint32_t count = 0u;
  for (;;) {
    /* Jittered 7-13 ms, so samples cannot lock onto the frame cadence. */
    random ^= random << 13u;
    random ^= random >> 17u;
    random ^= random << 5u;
    sceKernelDelayThread(7000u + random % 6000u);
    if (boz_profile_sampler_error >= 0) {
      boz_profile_take_stack_sample(&boz_profile_stack_samples[count++], stack_base, stack_end);
    }
    uint32_t pending = __atomic_load_n(&boz_profile_pending_size, __ATOMIC_ACQUIRE);
    if (pending) {
      boz_profile_append_file(boz_profile_log_path, boz_profile_buffer, pending);
      __atomic_store_n(&boz_profile_pending_size, 0u, __ATOMIC_RELEASE);
      boz_profile_write_camera_samples();
    }
    if (count == BOZ_PROFILE_STACK_SAMPLE_COUNT || (pending && count)) {
      boz_profile_append_file(boz_profile_samples_path, boz_profile_stack_samples, count * sizeof(boz_profile_stack_samples[0]));
      count = 0u;
    }
  }
  return 0;
}

static void boz_profile_start_sampler(void) {
  boz_profile_game_thread = sceKernelGetThreadId();
  boz_profile_current_sp = boz_profile_stack_pointer();
  SceUID thread = sceKernelCreateThread("boz_profile", boz_profile_sampler_entry, BOZ_PROFILE_SAMPLER_PRIORITY, BOZ_PROFILE_SAMPLER_STACK_SIZE,
                                        0, 0, NULL);
  int result = thread < 0 ? thread : sceKernelStartThread(thread, 0, NULL);
  if (result < 0) {
    boz_profile_sampler_error = result;
    return;
  }
  __atomic_store_n(&boz_profile_sampler_running, 1, __ATOMIC_RELEASE);
}

/* Never reuses a name, so relaunching the game cannot erase a recorded match. */
static int boz_profile_choose_log(void) {
  for (uint32_t i = 0u; i < BOZ_PROFILE_LOG_LIMIT; ++i) {
    snprintf(boz_profile_log_path, sizeof(boz_profile_log_path), BOZ_PROFILE_LOG_FORMAT, (unsigned)i);
    snprintf(boz_profile_samples_path, sizeof(boz_profile_samples_path), BOZ_PROFILE_SAMPLES_FORMAT, (unsigned)i);
    snprintf(boz_profile_camera_path, sizeof(boz_profile_camera_path), BOZ_PROFILE_CAMERA_FORMAT, (unsigned)i);
    SceUID file = sceIoOpen(boz_profile_log_path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_EXCL, 0666);
    if (file >= 0) {
      sceIoClose(file);
      return 0;
    }
  }
  return -1;
}

void boz_dead_ops_profile_swap_begin(void) {
  if (boz_profile_installed) {
    boz_profile_swap_start_us = boz_profile_now();
  }
}

void boz_dead_ops_profile_swap_end(void) {
  if (!boz_profile_installed) {
    return;
  }
  uint32_t now = boz_profile_now();
  if (boz_profile_frame_start_us) {
    uint32_t frame_us = now - boz_profile_frame_start_us;
    boz_profile_frame_total_us += frame_us;
    boz_profile_swap_total_us += now - boz_profile_swap_start_us;
    if (frame_us > boz_profile_frame_max_us) {
      boz_profile_frame_max_us = frame_us;
    }
    ++boz_profile_total_frames;
    boz_profile_sampled_frames += boz_profile_sampling;
    if (++boz_profile_frames >= BOZ_PROFILE_WINDOW_FRAMES) {
      boz_profile_flush_window();
      /* Do not charge the log write to the next frame. */
      now = boz_profile_now();
    }
  }
  boz_profile_sampling = boz_profile_frames % BOZ_PROFILE_SAMPLE_INTERVAL == 0u;
  boz_profile_frame_start_us = now;
}

static int boz_profile_write_code(uintptr_t target, const void *code, size_t size) {
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, code, size);
  if (result >= 0) {
    kuKernelFlushCaches((void *)target, size);
  }
  return result;
}

static int boz_profile_replace(uintptr_t target, uintptr_t hook) {
  uint8_t patch[10] = {0x00u, 0xbfu};
  size_t offset = (target & 2u) ? 2u : 0u;
  uint32_t jump = 0xf000f8dfu;
  uint32_t hook_address = (uint32_t)hook | 1u;
  memcpy(patch + offset, &jump, sizeof(jump));
  memcpy(patch + offset + 4u, &hook_address, sizeof(hook_address));
  return boz_profile_write_code(target, patch, offset + 8u);
}

/* Displaced prologue (10 bytes, no PC-relative code), then a jump back. */
static int boz_profile_write_entity_create_gateway(uintptr_t target) {
  uint8_t code[20];
  uint16_t nop = 0xbf00u;
  uint32_t jump = 0xf000f8dfu;
  uint32_t continuation = (uint32_t)(target + 10u) | 1u;
  memcpy(code, (const void *)target, 10u);
  memcpy(code + 10u, &nop, sizeof(nop));
  memcpy(code + 12u, &jump, sizeof(jump));
  memcpy(code + 16u, &continuation, sizeof(continuation));
  return boz_profile_write_code((uintptr_t)boz_profile_entity_create_gateway & ~(uintptr_t)1u, code, sizeof(code));
}

void boz_dead_ops_profile_install_runtime(void) {
  static const struct {
    uint32_t address;
    void *hook;
    uint8_t expected[10];
  } hooks[] = {
      {0x4A0BA13Cu, boz_profile_components_begin, {0x38, 0xb5, 0xc5, 0x68, 0x2c, 0x68, 0xac, 0x42, 0x05, 0xd0}},
      {0x4A0BA154u, boz_profile_components_fixed, {0xf8, 0xb5, 0x0e, 0x46, 0xc5, 0x68, 0x17, 0x46, 0x2c, 0x68}},
      {0x4A0BA17Eu, boz_profile_components_update, {0x38, 0xb5, 0xc5, 0x68, 0x2c, 0x68, 0xac, 0x42, 0x05, 0xd0}},
      {0x4A0BA196u, boz_profile_components_late, {0x38, 0xb5, 0xc5, 0x68, 0x2c, 0x68, 0xac, 0x42, 0x05, 0xd0}},
      {0x4A0BA1AEu, boz_profile_components_always, {0x38, 0xb5, 0xc5, 0x68, 0x2c, 0x68, 0xac, 0x42, 0x05, 0xd0}},
      {0x4A0BA1C6u, boz_profile_components_render, {0x38, 0xb5, 0xc5, 0x68, 0x2c, 0x68, 0xac, 0x42, 0x05, 0xd0}},
      {0x4A0C1C64u, boz_profile_systems_begin, {0x38, 0xb5, 0x05, 0x69, 0x2c, 0x68, 0xac, 0x42, 0x07, 0xd0}},
      {0x4A0C1C80u, boz_profile_systems_fixed, {0xf8, 0xb5, 0x0f, 0x46, 0x06, 0x69, 0x15, 0x46, 0x34, 0x68}},
      {0x4A0C1CB6u, boz_profile_systems_update, {0x38, 0xb5, 0x05, 0x69, 0x2c, 0x68, 0xac, 0x42, 0x07, 0xd0}},
      {0x4A0C1CD2u, boz_profile_systems_always, {0x38, 0xb5, 0x05, 0x69, 0x2c, 0x68, 0xac, 0x42, 0x07, 0xd0}},
      {0x4A0C1CEEu, boz_profile_systems_render, {0x38, 0xb5, 0x05, 0x69, 0x2c, 0x68, 0xac, 0x42, 0x07, 0xd0}},
      {BOZ_DIRECTOR_RENDER_ADDR, boz_profile_director_render, {0x08, 0xb5, 0x08, 0x4b, 0x7b, 0x44, 0x18, 0x68, 0x06, 0xf0}},
      {BOZ_ENTITY_CREATE_ADDR, boz_profile_entity_create, {0x2d, 0xe9, 0xf0, 0x47, 0x98, 0x46, 0x90, 0xf8, 0x28, 0x30}},
  };
  const uint32_t hook_count = sizeof(hooks) / sizeof(hooks[0]);
  if (boz_profile_installed || boz_profile_choose_log() < 0) {
    return;
  }
  boz_profile_buffer_used = 0u;
  for (uint32_t i = 0u; i < hook_count; ++i) {
    uintptr_t target = s3e_vita_runtime_addr(hooks[i].address);
    if (!target || memcmp((const void *)target, hooks[i].expected, sizeof(hooks[i].expected)) != 0) {
      boz_profile_printf("error,unexpected game code at %08x; profiler disabled\n", (unsigned)hooks[i].address);
      boz_profile_append_file(boz_profile_log_path, boz_profile_buffer, boz_profile_buffer_used);
      return;
    }
  }
  int result = boz_profile_write_entity_create_gateway(s3e_vita_runtime_addr(BOZ_ENTITY_CREATE_ADDR));
  for (uint32_t i = 0u; result >= 0 && i < hook_count; ++i) {
    result = boz_profile_replace(s3e_vita_runtime_addr(hooks[i].address), (uintptr_t)hooks[i].hook);
  }
  boz_profile_image_base = (uint32_t)s3e_vita_runtime_addr(BOZ_IMAGE_BASE_ADDR);
  boz_profile_start_sampler();
  boz_profile_printf("map,image=%08x,profiler=%08x,hooks=%08x,sampler=%08x\n"
                     "columns,component|system,window,seconds,class,live,fixed_us_per_frame,update_us_per_frame,render_us_per_frame\n"
                     "columns,entity,window,seconds,spec_hash,live,created,oldest_age_seconds\n",
                     (unsigned)boz_profile_image_base, (unsigned)(uintptr_t)boz_dead_ops_profile_install_runtime, (unsigned)result,
                     (unsigned)boz_profile_sampler_error);
  boz_profile_append_file(boz_profile_log_path, boz_profile_buffer, boz_profile_buffer_used);
  boz_profile_installed = 1u;
}
