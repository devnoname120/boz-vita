#include "boz/boz_game_patches.h"

#include "boz/boz_camera_config.h"
#include "boz/boz_camera_interpolation.h"
#include "boz/boz_cheats.h"
#include "boz/boz_console_config.h"
#include "boz/boz_dead_ops_perf.h"
#include "boz/boz_dead_ops_profile.h"
#include "boz/boz_gamma_config.h"
#include "boz/boz_material_animation_smoothing.h"
#include "boz/boz_menu_smoothing.h"
#include "boz/boz_multiplayer_crossplay.h"
#include "boz/boz_multiplayer_lobby.h"
#include "boz/boz_run_animation_fix.h"
#include "boz/boz_s3e_host.h"
#include "boz/boz_zombie_limits.h"
#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <stdint.h>
#include <string.h>

#define BOZ_CINPUT_MANAGER_CTOR_TAIL_ADDR 0x4A1A76A4u
#define BOZ_GAME_NETWORK_NAME_SET_SETUP_ADDR 0x4A18E464u
#define BOZ_GAME_NETWORK_NAME_GET_LOBBY_ADDR 0x4A0CAAC0u
#define BOZ_GAME_NETWORK_NAME_SET_CONTINUE_ADDR 0x4A18E46Cu
#define BOZ_FRONTEND_EVENT_DISPATCH_ADDR 0x4A18179Cu
#define BOZ_FRONTEND_EVENT_DISPATCH_CONTINUE_ADDR 0x4A1817AAu
#define BOZ_FRONTEND_EVENT_DISPATCH_EXIT_ADDR 0x4A181A52u
#define BOZ_GX_BUILD_SHADER_VARIANT_KEY_ADDR 0x4A2B86F4u
#define BOZ_GX_FIND_OR_COMPILE_SHADER_ADDR 0x4A2BA6A0u
#define BOZ_GX_FIND_OR_CREATE_PROGRAM_ADDR 0x4A2BA764u
#define BOZ_GX_LINK_PROGRAM_ADDR 0x4A2B8A08u
#define BOZ_GX_PROGRAM_CACHE_GLOBAL_ADDR 0x4A4A2600u
#define BOZ_RESOURCE_STREAM_RING_WRAP_PRIMARY_ADDR 0x4A0D2922u
#define BOZ_RESOURCE_STREAM_RING_WRAP_COLLISION_ADDR 0x4A0D293Eu
#define BOZ_DEAD_OPS_PICKUP_HOST_CHECK_ADDR 0x4A15113Au
#define BOZ_LOGIN_REPORT_TYPE_ADDR 0x4A1B5CC8u

/* Reported to the server at login. Increase the revision (up to 63) when the
 * online behavior changes. See "Client version" in docs/multiplayer-protocol.md. */
#define BOZ_ONLINE_PLATFORM_VITA 1u
#define BOZ_ONLINE_REVISION 2u

#define BOZ_GX_VERTEX_SHADER 0x8B31u
#define BOZ_GX_FRAGMENT_SHADER 0x8B30u
#define BOZ_GX_PROGRAM_CACHE_CAPACITY 200u
#define BOZ_GX_PROGRAM_CACHE_ENTRY_BASE 8u
#define BOZ_GX_PROGRAM_CACHE_ENTRY_SIZE 12u
#define BOZ_GX_PROGRAM_CACHE_PROGRAM_OFFSET 4u
#define BOZ_GX_PROGRAM_METADATA_BASE 0x968u
#define BOZ_GX_PROGRAM_METADATA_SIZE 0x178u
#define BOZ_CINPUT_MANAGER_GET_AIM_Y_SENSITIVITY_ADDR 0x4A1984DCu
#define BOZ_CINPUT_MANAGER_GET_AIM_Y_SENSITIVITY_CONTINUE_ADDR 0x4A1984E4u
#define BOZ_INPUT_SENSITIVITY_GLOBALS_ADDR 0x4A467880u
#define BOZ_Y_SENSITIVITY_SCALE 3.0f

const char *boz_multiplayer_nickname_hook_value;
uintptr_t boz_multiplayer_nickname_get_lobby_addr;
uintptr_t boz_multiplayer_nickname_set_continue_addr;
uintptr_t boz_frontend_event_dispatch_continue_addr;
uintptr_t boz_frontend_event_dispatch_exit_addr;
uintptr_t boz_y_sensitivity_continue_addr;
uintptr_t boz_input_sensitivity_globals_addr;

typedef uint32_t (*BozGxBuildShaderVariantKeyFn)(void *draw_cmd, uint32_t shader_type);
typedef uint32_t (*BozGxFindOrCompileShaderFn)(void *draw_cmd, uint32_t shader_type);
typedef uint32_t (*BozGxLinkProgramFn)(uint32_t program, uint32_t vertex_shader, uint32_t fragment_shader);
typedef uint32_t (*BozGxProgramCacheInsertFn)(void *cache, uint32_t key, uint32_t program);

static BozGxBuildShaderVariantKeyFn boz_gx_build_shader_variant_key;
static BozGxFindOrCompileShaderFn boz_gx_find_or_compile_shader;
static BozGxLinkProgramFn boz_gx_link_program;
static void **boz_gx_program_cache_global;
static void *boz_gx_last_program_cache;
static uint32_t boz_gx_last_program_key;
static uint32_t boz_gx_last_program;
static uint32_t boz_gx_last_program_index;
static int boz_gx_last_program_valid;

__attribute__((used, noinline)) static float boz_scale_y_sensitivity(float sensitivity) {
  return sensitivity * BOZ_Y_SENSITIVITY_SCALE;
}

__attribute__((naked)) static void boz_y_sensitivity_hook(void) {
  __asm__ volatile("push {r3, lr}\n"
                   "adr.w r3, 1f\n"
                   "adds r3, #1\n"
                   "mov lr, r3\n"
                   "push {r0, r1, r2, r4, r5, r6, r7, lr}\n"
                   "mov r4, r0\n"
                   "movw r5, #:lower16:boz_input_sensitivity_globals_addr\n"
                   "movt r5, #:upper16:boz_input_sensitivity_globals_addr\n"
                   "ldr r5, [r5]\n"
                   "movw r12, #:lower16:boz_y_sensitivity_continue_addr\n"
                   "movt r12, #:upper16:boz_y_sensitivity_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   "1:\n"
                   "bl boz_scale_y_sensitivity\n"
                   "pop {r3, pc}\n");
}

__attribute__((naked)) static void boz_multiplayer_lobby_nickname_hook(void) {
  __asm__ volatile("ldr r4, =boz_multiplayer_nickname_hook_value\n"
                   "ldr r4, [r4]\n"
                   "mov r5, r0\n"
                   "ldr r12, =boz_multiplayer_nickname_get_lobby_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "mov r1, r4\n"
                   "ldr r12, =boz_multiplayer_nickname_set_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

__attribute__((naked)) static void boz_cinput_manager_ctor_tail_hook(void) {
  __asm__ volatile("mov r0, r4\n"
                   "movs r1, #0\n"
                   "str r1, [r4, #0x50]\n"
                   "strb r1, [r4, #0x58]\n"
                   "add sp, sp, #8\n"
                   "pop {r4, r5, r6, pc}\n");
}

__attribute__((naked)) static void boz_frontend_leave_multi_lobby_clamp_hook(void) {
  // Reproduce the event comparison that was replaced by the trampoline. The
  // original patch started at 0x4A1817A2, which is only halfword-aligned; its
  // PC-relative literal load consequently read across the instruction and hook
  // address, producing the observed bogus 0xE175F000 branch target.
  __asm__ volatile("ldr r3, [r5, #0x14]\n"
                   "cmp r2, r3\n"
                   "bne 3f\n"
  // The original handler unconditionally removes two 0x24-byte records.
  // Duplicate or out-of-order leave events must clamp the end back to begin.
                   "ldr r3, [r5, #4]\n"
                   "ldr r2, [r5]\n"
                   "subs r3, r3, r2\n"
                   "blo 1f\n"
                   "cmp r3, #0x48\n"
                   "blo 1f\n"
                   "ldr r3, [r5, #4]\n"
                   "subs r3, #0x48\n"
                   "b 2f\n"
                   "1:\n"
                   "mov r3, r2\n"
                   "2:\n"
                   "str r3, [r5, #4]\n"
                   "ldr r12, =boz_frontend_event_dispatch_exit_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n"
                   "3:\n"
                   "ldr r12, =boz_frontend_event_dispatch_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

static int boz_write_thumb_trampoline(uintptr_t target, uintptr_t hook) {
  // `LDR.W PC, [PC, #0]` aligns PC down to a word boundary. This 8-byte
  // trampoline is therefore valid only when both the instruction and its
  // immediately following literal are word-aligned.
  if ((target & 3u) != 0) {
    return -1;
  }
  uint32 patch[2] = {
      0xf000f8dfu,
      ((uint32)hook) | 1u,
  };
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(patch));
  return 0;
}

static int boz_write_arm_trampoline(uintptr_t target, uintptr_t hook) {
  uint32 patch[2] = {
      0xe51ff004u, // LDR PC, [PC, #-4]
      ((uint32)hook) | 1u,
  };
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(patch));
  return 0;
}

static void boz_y_sensitivity_install_runtime(void) {
  uintptr_t target = s3e_vita_runtime_addr(BOZ_CINPUT_MANAGER_GET_AIM_Y_SENSITIVITY_ADDR);
  uintptr_t continue_addr = s3e_vita_runtime_addr(BOZ_CINPUT_MANAGER_GET_AIM_Y_SENSITIVITY_CONTINUE_ADDR);
  uintptr_t globals_addr = s3e_vita_runtime_addr(BOZ_INPUT_SENSITIVITY_GLOBALS_ADDR);
  if (!target || !continue_addr || !globals_addr) {
    return;
  }

  static const uint32_t expected[2] = {
      0x4604b5f7u, // PUSH {R0-R2,R4-R7,LR}; MOV R4,R0
      0x447d4d48u, // LDR R5,[PC,#0x120]; ADD R5,PC
  };
  if (memcmp((const void *)target, expected, sizeof(expected)) != 0) {
    return;
  }

  boz_y_sensitivity_continue_addr = continue_addr | 1u;
  boz_input_sensitivity_globals_addr = globals_addr;
  int result = boz_write_thumb_trampoline(target, (uintptr_t)boz_y_sensitivity_hook);
  if (result < 0) {
    return;
  }
}

static void boz_dead_ops_stream_ring_fix_install_runtime(void) {
  uintptr_t primary =
      s3e_vita_runtime_addr(BOZ_RESOURCE_STREAM_RING_WRAP_PRIMARY_ADDR);
  uintptr_t collision =
      s3e_vita_runtime_addr(BOZ_RESOURCE_STREAM_RING_WRAP_COLLISION_ADDR);
  if (!primary || !collision) {
    return;
  }

  /* The allocation is exactly 0x100 bytes: 64 four-byte pointers, indexed
   * 0..63.  Both original CMP R4,#0x40 instructions advance index 63 to 64;
   * the captured Dead Ops dump then read one word beyond the allocation and
   * passed allocator data as a stream-buffer pointer. */
  static const uint16_t expected = 0x2c40u;    /* CMP R4,#0x40 */
  static const uint16_t replacement = 0x2c3fu; /* CMP R4,#0x3F */
  uint16_t primary_instruction = 0u;
  uint16_t collision_instruction = 0u;
  memcpy(&primary_instruction, (const void *)primary,
         sizeof(primary_instruction));
  memcpy(&collision_instruction, (const void *)collision,
         sizeof(collision_instruction));
  if (primary_instruction != expected || collision_instruction != expected) {
    return;
  }

  int result = kuKernelCpuUnrestrictedMemcpy(
      (void *)primary, &replacement, sizeof(replacement));
  if (result < 0) {
    return;
  }
  kuKernelFlushCaches((void *)primary, sizeof(replacement));

  result = kuKernelCpuUnrestrictedMemcpy(
      (void *)collision, &replacement, sizeof(replacement));
  if (result < 0) {
    return;
  }
  kuKernelFlushCaches((void *)collision, sizeof(replacement));
}

/* When a player touches a Dead Ops item, one device has to announce it. In
 * Android 1.0.11 each device announces its own player and the host skips the
 * others. On iOS only the host announces, for every player. An iOS guest could
 * therefore never collect anything from a Vita host. Let the host announce
 * every player here too. The first announcement removes the item, so a second
 * one from an Android or Vita guest has no effect. */
static void boz_dead_ops_host_pickups_install_runtime(void) {
  uintptr_t target = s3e_vita_runtime_addr(BOZ_DEAD_OPS_PICKUP_HOST_CHECK_ADDR);
  if (!target) {
    return;
  }

  static const uint16_t expected = 0xd043u;    /* BEQ past the host check */
  static const uint16_t replacement = 0xbf00u; /* NOP */
  uint16_t instruction = 0u;
  memcpy(&instruction, (const void *)target, sizeof(instruction));
  if (instruction != expected) {
    return;
  }

  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, &replacement, sizeof(replacement));
  if (result >= 0) {
    kuKernelFlushCaches((void *)target, sizeof(replacement));
  }
}

#ifndef BOZ_ANDROID_PEER_TEST
/* The game uploads usage statistics once after login, as event type 2. Nothing
 * else reads the type, so use it to tell the server which game this is. */
static void boz_online_version_install_runtime(void) {
  uintptr_t target = s3e_vita_runtime_addr(BOZ_LOGIN_REPORT_TYPE_ADDR);
  if (!target) {
    return;
  }

  static const uint16_t expected = 0x2302u; /* MOVS R3,#2 */
  static const uint16_t replacement = 0x2300u | BOZ_ONLINE_PLATFORM_VITA << 6 | BOZ_ONLINE_REVISION;
  _Static_assert(BOZ_ONLINE_REVISION >= 1u && BOZ_ONLINE_REVISION <= 63u, "the online revision has six bits");
  uint16_t instruction = 0u;
  memcpy(&instruction, (const void *)target, sizeof(instruction));
  if (instruction != expected) {
    return;
  }

  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, &replacement, sizeof(replacement));
  if (result >= 0) {
    kuKernelFlushCaches((void *)target, sizeof(replacement));
  }
}
#endif

static int boz_gx_program_cache_find(void *cache, uint32_t key, uint32_t *program_out, void **program_meta_out, uint32_t *index_out) {
  if (!cache) {
    return 0;
  }

  uint8_t *bytes = (uint8_t *)cache;
  uint32_t count = *(uint32_t *)(bytes + 4);
  if (count > BOZ_GX_PROGRAM_CACHE_CAPACITY) {
    count = BOZ_GX_PROGRAM_CACHE_CAPACITY;
  }

  for (uint32_t index = 0; index < count; index++) {
    uint8_t *entry = bytes + BOZ_GX_PROGRAM_CACHE_ENTRY_BASE + index * BOZ_GX_PROGRAM_CACHE_ENTRY_SIZE;
    if (*(uint32_t *)entry != key) {
      continue;
    }
    uint32_t program = *(uint32_t *)(entry + BOZ_GX_PROGRAM_CACHE_PROGRAM_OFFSET);
    if (!program) {
      continue;
    }
    *program_out = program;
    *program_meta_out = bytes + BOZ_GX_PROGRAM_METADATA_BASE + index * BOZ_GX_PROGRAM_METADATA_SIZE;
    if (index_out) {
      *index_out = index;
    }
    return 1;
  }
  return 0;
}

static uint32_t boz_gx_find_or_create_program_hook(void *draw_cmd, uint32_t *program_out, void **program_meta_out) {
  uint32_t key = boz_gx_build_shader_variant_key(draw_cmd, BOZ_GX_FRAGMENT_SHADER);
  void *cache = boz_gx_program_cache_global ? *boz_gx_program_cache_global : NULL;
  *program_out = 0;
  *program_meta_out = NULL;

  if (cache && boz_gx_last_program_valid && cache == boz_gx_last_program_cache && key == boz_gx_last_program_key) {
    uint8_t *entry = (uint8_t *)cache + BOZ_GX_PROGRAM_CACHE_ENTRY_BASE +
                     boz_gx_last_program_index * BOZ_GX_PROGRAM_CACHE_ENTRY_SIZE;
    uint32_t count = *(uint32_t *)((uint8_t *)cache + 4);
    if (boz_gx_last_program_index < count && *(uint32_t *)entry == key &&
        *(uint32_t *)(entry + BOZ_GX_PROGRAM_CACHE_PROGRAM_OFFSET) == boz_gx_last_program) {
      *program_out = boz_gx_last_program;
      *program_meta_out = (uint8_t *)cache + BOZ_GX_PROGRAM_METADATA_BASE +
                          boz_gx_last_program_index * BOZ_GX_PROGRAM_METADATA_SIZE;
      return key;
    }
    boz_gx_last_program_valid = 0;
  }

  uint32_t index = 0;
  if (!boz_gx_program_cache_find(cache, key, program_out, program_meta_out, &index)) {
    uint32_t vertex_shader = boz_gx_find_or_compile_shader(draw_cmd, BOZ_GX_VERTEX_SHADER);
    uint32_t fragment_shader = boz_gx_find_or_compile_shader(draw_cmd, BOZ_GX_FRAGMENT_SHADER);
    uint32_t program = boz_gx_link_program(0, vertex_shader, fragment_shader);

    if (cache) {
      void **vtable = *(void ***)cache;
      BozGxProgramCacheInsertFn insert = vtable ? (BozGxProgramCacheInsertFn)vtable[2] : NULL;
      if (insert) {
        insert(cache, key, program);
      }
    }
    cache = boz_gx_program_cache_global ? *boz_gx_program_cache_global : NULL;
    boz_gx_program_cache_find(cache, key, program_out, program_meta_out, &index);
  }

  if (*program_out) {
    boz_gx_last_program_cache = cache;
    boz_gx_last_program_key = key;
    boz_gx_last_program = *program_out;
    boz_gx_last_program_index = index;
    boz_gx_last_program_valid = 1;
  }
  return key;
}

static void boz_gx_program_lookup_install_runtime(void) {
  uintptr_t target = s3e_vita_runtime_addr(BOZ_GX_FIND_OR_CREATE_PROGRAM_ADDR);
  uintptr_t build_key = s3e_vita_runtime_addr(BOZ_GX_BUILD_SHADER_VARIANT_KEY_ADDR);
  uintptr_t find_shader = s3e_vita_runtime_addr(BOZ_GX_FIND_OR_COMPILE_SHADER_ADDR);
  uintptr_t link_program = s3e_vita_runtime_addr(BOZ_GX_LINK_PROGRAM_ADDR);
  uintptr_t cache_global = s3e_vita_runtime_addr(BOZ_GX_PROGRAM_CACHE_GLOBAL_ADDR);
  if (!target || !build_key || !find_shader || !link_program || !cache_global) {
    return;
  }

  static const uint32_t expected[2] = {
      0xe92d43f8u, // PUSH {R3-R9,LR}
      0xe1a04001u, // MOV R4,R1
  };
  if (memcmp((const void *)target, expected, sizeof(expected)) != 0) {
    return;
  }

  boz_gx_build_shader_variant_key = (BozGxBuildShaderVariantKeyFn)build_key;
  boz_gx_find_or_compile_shader = (BozGxFindOrCompileShaderFn)find_shader;
  boz_gx_link_program = (BozGxLinkProgramFn)link_program;
  boz_gx_program_cache_global = (void **)cache_global;
  boz_gx_last_program_valid = 0;

  (void)boz_write_arm_trampoline(target, (uintptr_t)boz_gx_find_or_create_program_hook);
}

static void boz_multiplayer_nickname_install_runtime(void) {
  const char *nickname = boz_s3e_multiplayer_nickname();
  if (!nickname || !nickname[0]) {
    return;
  }

  uintptr_t lobby_target = s3e_vita_runtime_addr(BOZ_GAME_NETWORK_NAME_SET_SETUP_ADDR);
  uintptr_t get_lobby_addr = s3e_vita_runtime_addr(BOZ_GAME_NETWORK_NAME_GET_LOBBY_ADDR);
  uintptr_t lobby_continue_addr = s3e_vita_runtime_addr(BOZ_GAME_NETWORK_NAME_SET_CONTINUE_ADDR);
  if (!lobby_target || !get_lobby_addr || !lobby_continue_addr) {
    return;
  }

  static const uint32_t expected_lobby[2] = {
      0xf73c4605u, // MOV R5, R0; first half of BL sub_4A0CAAC0
      0x4621fb2bu, // second half of BL sub_4A0CAAC0; MOV R1, R4
  };
  if (memcmp((const void *)lobby_target, expected_lobby, sizeof(expected_lobby)) != 0) {
    return;
  }

  boz_multiplayer_nickname_hook_value = nickname;
  boz_multiplayer_nickname_get_lobby_addr = get_lobby_addr | 1u;
  boz_multiplayer_nickname_set_continue_addr = lobby_continue_addr | 1u;

  int result = boz_write_thumb_trampoline(lobby_target, (uintptr_t)boz_multiplayer_lobby_nickname_hook);
  if (result < 0) {
    return;
  }
}

static void boz_frontend_leave_multi_lobby_clamp_install_runtime(void) {
  uintptr_t target = s3e_vita_runtime_addr(BOZ_FRONTEND_EVENT_DISPATCH_ADDR);
  uintptr_t continue_addr = s3e_vita_runtime_addr(BOZ_FRONTEND_EVENT_DISPATCH_CONTINUE_ADDR);
  uintptr_t exit_addr = s3e_vita_runtime_addr(BOZ_FRONTEND_EVENT_DISPATCH_EXIT_ADDR);
  if (!target || !continue_addr || !exit_addr) {
    return;
  }

  static const uint32_t expected[2] = {
      0x429a696bu, // LDR R3, [R5,#0x14]; CMP R2,R3
      0x686bd103u, // BNE next event; LDR R3,[R5,#4]
  };
  if (memcmp((const void *)target, expected, sizeof(expected)) != 0) {
    return;
  }

  boz_frontend_event_dispatch_continue_addr = continue_addr | 1u;
  boz_frontend_event_dispatch_exit_addr = exit_addr | 1u;
  (void)boz_write_thumb_trampoline(target, (uintptr_t)boz_frontend_leave_multi_lobby_clamp_hook);
}

void boz_game_patches_install_runtime(void) {
  uintptr_t target = s3e_vita_runtime_addr(BOZ_CINPUT_MANAGER_CTOR_TAIL_ADDR);
  if (!target) {
    return;
  }

  int result = boz_write_thumb_trampoline(target, (uintptr_t)boz_cinput_manager_ctor_tail_hook);
  if (result < 0) {
    return;
  }

  boz_frontend_leave_multi_lobby_clamp_install_runtime();
  boz_y_sensitivity_install_runtime();
  boz_multiplayer_nickname_install_runtime();
  boz_multiplayer_lobby_install_runtime();
#ifndef BOZ_ANDROID_PEER_TEST
  boz_multiplayer_crossplay_install_runtime();
  boz_online_version_install_runtime();
#endif
  boz_gx_program_lookup_install_runtime();
  boz_dead_ops_stream_ring_fix_install_runtime();
  boz_dead_ops_host_pickups_install_runtime();
  boz_camera_config_install_runtime();
  boz_gamma_config_install_runtime();
  if (boz_s3e_smooth_fps_enabled()) {
    boz_menu_smoothing_install_runtime();
    boz_camera_interpolation_install_runtime();
    boz_run_animation_fix_install_runtime();
  }
  /* Dead Ops CPU/draw optimization is independent of presentation smoothing. */
  boz_dead_ops_perf_install_runtime();
  if (boz_s3e_smooth_fps_enabled()) {
    boz_material_animation_smoothing_install_runtime();
  }
  boz_zombie_limits_install_runtime();
  boz_cheats_install_runtime();
  boz_console_config_install_runtime();
  boz_dead_ops_profile_install_runtime();
}
