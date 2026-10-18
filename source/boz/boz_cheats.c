#include "boz/boz_cheats.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define BOZ_PLAYER_HEALTH_UNLIMITED_READ_ADDR 0x4A1D5C00u
#define BOZ_HEALTH_DECREASE_APPLY_ADDR 0x4A19A564u
#define BOZ_HEALTH_DECREASE_APPLY_CONTINUE_ADDR 0x4A19A56Cu
#define BOZ_PLAYER_CONTROLLER_FIND_FOR_ENTITY_ADDR 0x4A1D38CCu
#define BOZ_PLAYER_STAMINA_UNLIMITED_READ_ADDR 0x4A1DA822u
#define BOZ_WEAPON_UNLIMITED_AMMO_READ_ADDR 0x4A21B640u
#define BOZ_GRENADE_UNLIMITED_AMMO_READ_ADDR 0x4A22170Au
#define BOZ_WATER_MOVE_FIXED_READ_ADDR 0x4A1D943Cu
#define BOZ_WATER_MOVE_SPRINT_READ_ADDR 0x4A1DA838u
#define BOZ_WATER_MOVE_APPLY_READ_ADDR 0x4A1DACC8u
#define BOZ_PLAYER_RUN_SPEED_APPLY_ADDR 0x4A1DACE8u
#define BOZ_PLAYER_RUN_SPEED_APPLY_CONTINUE_ADDR 0x4A1DACF0u
#define BOZ_SCORE_MANAGER_GET_PLAYER_SCORE_ADDR 0x4A1F6104u
#define BOZ_SCORE_MANAGER_ADD_SCORE_WRITE_ADDR 0x4A1F7440u
#define BOZ_SCORE_MANAGER_ADD_SCORE_CONTINUE_ADDR 0x4A1F7448u
#define BOZ_DEAD_OPS_PERSISTENT_STORAGE_CTOR_TAIL_ADDR 0x4A14F898u
#define BOZ_PLAYER_FREE_FLY_INIT_TAIL_ADDR 0x4A1DDCD8u
#define BOZ_PLAYER_FREE_FLY_HANDLE_EVENT_ADDR 0x4A1DDDB8u
#define BOZ_PLAYER_FREE_FLY_TOGGLE_EVENT_SLOT_ADDR 0x4A4116A0u
#define BOZ_PLAYER_FREE_FLY_CONTROLLER_OFFSET 0x2Cu
#define BOZ_PLAYER_FREE_FLY_ENABLED_OFFSET 0x30u
#define BOZ_PLAYER_CONTROLLER_TRANSFORM_OFFSET 0x168u
#define BOZ_PENDING_FREE_FLY_COUNT 4u

static int infinite_health = 0;
static int infinite_damage = 0;
static int infinite_stamina = 0;
static int infinite_points = 0;
static int infinite_ammo = 0;
static int jesus_mode = 0;
static int ops_god_mode = 0;
static int ops_many_lives = 0;
static int ops_infinite_bomb_boost = 0;
static int free_fly = 0;
static float run_speed_factor __attribute__((used)) = 1.0f;
static uintptr_t boz_health_decrease_apply_continue __attribute__((used)) = 0;
static uintptr_t boz_player_controller_find_for_entity_addr __attribute__((used)) = 0;
static uintptr_t boz_player_run_speed_apply_continue __attribute__((used)) = 0;
static uintptr_t boz_score_manager_add_score_continue __attribute__((used)) = 0;
static uintptr_t boz_player_free_fly_handle_event_addr = 0;
static uintptr_t boz_player_free_fly_toggle_event_slot_addr = 0;

typedef struct BozPendingFreeFly {
  void *component;
  void *controller;
} BozPendingFreeFly;

static BozPendingFreeFly boz_pending_free_fly[BOZ_PENDING_FREE_FLY_COUNT];

/* CHealth receives SUBJECT_HEALTH_DECREASE for the live firearm damage path.
 * Only amplify health components whose owning entity has no player controller,
 * so enabling this option does not also make enemy attacks instantly lethal. */
__attribute__((naked)) static void boz_health_decrease_apply_hook(void) {
  __asm__ volatile("push {r0-r3, lr}\n"
                   "sub sp, sp, #4\n"
                   "ldr r0, [r4, #0xc]\n"
                   "movw r12, #:lower16:boz_player_controller_find_for_entity_addr\n"
                   "movt r12, #:upper16:boz_player_controller_find_for_entity_addr\n"
                   "ldr r12, [r12]\n"
                   "blx r12\n"
                   "cmp r0, #0\n"
                   "add sp, sp, #4\n"
                   "pop {r0-r3, lr}\n"
                   "bne 1f\n"
                   "movw r6, #0xfffe\n"
                   "movt r6, #0x7fff\n"
                   "1:\n"
                   "vmov s14, r6\n"
                   "str.w r8, [r0, #0x84]\n"
                   "movw r12, #:lower16:boz_health_decrease_apply_continue\n"
                   "movt r12, #:upper16:boz_health_decrease_apply_continue\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

typedef void (*BozPlayerFreeFlyHandleEventFn)(void *component, void *event_subject, uint32_t event_id, const void *payload,
                                               uint32_t event_aux);

__attribute__((used, noinline)) static int boz_player_free_fly_try_activate(void *component, void *expected_controller) {
  if (!component || !boz_player_free_fly_handle_event_addr || !boz_player_free_fly_toggle_event_slot_addr) {
    return 0;
  }
  if (*(const uint8_t *)((const uint8_t *)component + BOZ_PLAYER_FREE_FLY_ENABLED_OFFSET)) {
    return 1;
  }

  void *controller = *(void **)((uint8_t *)component + BOZ_PLAYER_FREE_FLY_CONTROLLER_OFFSET);
  if (!controller || (expected_controller && controller != expected_controller) ||
      !*(void **)((uint8_t *)controller + BOZ_PLAYER_CONTROLLER_TRANSFORM_OFFSET)) {
    /* CPlayerFreeFly's native toggle immediately calls the controller movement
     * mode transition at 0x4A1D5688.  That routine unconditionally dereferences
     * controller+0x168, which is still null on some map-loading constructor
     * orders.  Defer the toggle until the controller finalizes MainCamera. */
    return 0;
  }

  uintptr_t event_id_addr = *(const uintptr_t *)boz_player_free_fly_toggle_event_slot_addr;
  if (!event_id_addr) {
    return 0;
  }

  uint32_t event_id = *(const uint32_t *)event_id_addr;
  BozPlayerFreeFlyHandleEventFn handle_event =
      (BozPlayerFreeFlyHandleEventFn)(boz_player_free_fly_handle_event_addr | 1u);
  handle_event(component, NULL, event_id, NULL, 0);
  return 1;
}

__attribute__((used, noinline)) static void boz_player_free_fly_queue_or_activate(void *component) {
  if (!component || boz_player_free_fly_try_activate(component, NULL)) {
    return;
  }

  void *controller = *(void **)((uint8_t *)component + BOZ_PLAYER_FREE_FLY_CONTROLLER_OFFSET);
  if (!controller) {
    return;
  }
  for (uint32_t i = 0; i < BOZ_PENDING_FREE_FLY_COUNT; ++i) {
    if (!boz_pending_free_fly[i].component || boz_pending_free_fly[i].component == component) {
      boz_pending_free_fly[i].component = component;
      boz_pending_free_fly[i].controller = controller;
      return;
    }
  }
}

void boz_cheats_on_player_controller_ready(void *controller) {
  if (!free_fly || !controller ||
      !*(void **)((uint8_t *)controller + BOZ_PLAYER_CONTROLLER_TRANSFORM_OFFSET)) {
    return;
  }
  for (uint32_t i = 0; i < BOZ_PENDING_FREE_FLY_COUNT; ++i) {
    BozPendingFreeFly *pending = &boz_pending_free_fly[i];
    if (pending->controller == controller && pending->component &&
        boz_player_free_fly_try_activate(pending->component, controller)) {
      pending->component = NULL;
      pending->controller = NULL;
    }
  }
}

__attribute__((naked)) static void boz_player_free_fly_init_tail_hook(void) {
  __asm__ volatile("push {r0, r1}\n"
                   "mov r0, r4\n"
                   "bl boz_player_free_fly_queue_or_activate\n"
                   "pop {r0, r1}\n"
                   "add sp, sp, #0x10\n"
                   "pop.w {r4, r5, r6, r7, r8, pc}\n");
}

__attribute__((used, noinline)) static void boz_dead_ops_apply_config(void *storage) {
  if (!storage) {
    return;
  }

  uint8_t *bytes = (uint8_t *)storage;
  if (ops_infinite_bomb_boost) {
    bytes[0x64] = 1;
  }
  if (ops_god_mode) {
    bytes[0x88] = 1;
  }
  if (ops_many_lives) {
    uint8_t *persistent_values = *(uint8_t **)(bytes + 0x2c);
    if (persistent_values) {
      *(uint32_t *)(persistent_values + 4) = 9999u;
    }
  }
}

__attribute__((naked)) static void boz_dead_ops_persistent_storage_ctor_tail_hook(void) {
  __asm__ volatile("mov r0, r4\n"
                   "bl boz_dead_ops_apply_config\n"
                   "mov r0, r4\n"
                   "add sp, sp, #0x38\n"
                   "pop.w {r4, r5, r6, r7, r8, r9, r10, pc}\n");
}

__attribute__((naked)) static void boz_player_run_speed_apply_hook(void) {
  __asm__ volatile("vldr s15, [r4, #0x150]\n"
                   "vmul.f32 s16, s16, s15\n"
                   "movw r12, #:lower16:run_speed_factor\n"
                   "movt r12, #:upper16:run_speed_factor\n"
                   "vldr s15, [r12]\n"
                   "vmul.f32 s16, s16, s15\n"
                   "movw r12, #:lower16:boz_player_run_speed_apply_continue\n"
                   "movt r12, #:upper16:boz_player_run_speed_apply_continue\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

__attribute__((naked)) static void boz_score_manager_get_player_score_hook(void) {
  __asm__ volatile("movw r0, #0x423f\n"
                   "movt r0, #0xf\n"
                   "bx lr\n");
}

__attribute__((naked)) static void boz_score_manager_add_score_write_hook(void) {
  __asm__ volatile("ldr r2, [sp, #4]\n"
                   "movw r1, #0x423f\n"
                   "movt r1, #0xf\n"
                   "movw r12, #:lower16:boz_score_manager_add_score_continue\n"
                   "movt r12, #:upper16:boz_score_manager_add_score_continue\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

static int boz_write_thumb_trampoline(uintptr_t target, uintptr_t hook) {
  /* LDR.W PC, [PC,#0] uses Align(PC,4) for its literal base.  Installing this
   * eight-byte form at a merely halfword-aligned address makes it read two
   * instruction bytes as part of the hook pointer. */
  if ((target & 3u) != 0u) {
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

static int boz_write_thumb16(uintptr_t target, uint16_t instruction) {
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, &instruction, sizeof(instruction));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(instruction));
  return 0;
}

static int parse_int_literal(const char *text, int *value_out) {
  if (!text || !value_out) {
    return 0;
  }
  char *end = NULL;
  long value = strtol(text, &end, 0);
  if (end == text) {
    return 0;
  }
  while (end && *end && isspace((unsigned char)*end)) {
    end++;
  }
  if (end && *end) {
    return 0;
  }
  *value_out = value != 0 ? 1 : 0;
  return 1;
}

static int parse_float_literal(const char *text, float *value_out) {
  if (!text || !value_out) {
    return 0;
  }
  char *end = NULL;
  union {
    float value;
    uint32_t bits;
  } parsed = {.value = strtof(text, &end)};
  if (end == text || (parsed.bits & 0x7f800000u) == 0x7f800000u) {
    return 0;
  }
  while (end && *end && isspace((unsigned char)*end)) {
    end++;
  }
  if (end && *end) {
    return 0;
  }
  *value_out = parsed.value;
  return 1;
}

void boz_cheats_reset_config(void) {
  infinite_health = 0;
  infinite_damage = 0;
  infinite_stamina = 0;
  infinite_points = 0;
  infinite_ammo = 0;
  jesus_mode = 0;
  ops_god_mode = 0;
  ops_many_lives = 0;
  ops_infinite_bomb_boost = 0;
  free_fly = 0;
  run_speed_factor = 1.0f;
  memset(boz_pending_free_fly, 0, sizeof(boz_pending_free_fly));
}

int boz_cheats_parse_config_entry(const char *key, const char *value_text) {
  if (!key) {
    return 0;
  }

  if (strcasecmp(key, "run_speed_factor") == 0) {
    float value = 1.0f;
    if (!parse_float_literal(value_text, &value)) {
      return 0;
    }
    run_speed_factor = value;
    return 1;
  }

  int value = 0;
  if (!parse_int_literal(value_text, &value)) {
    return 0;
  }

  if (strcasecmp(key, "infinite_health") == 0) {
    infinite_health = value;
  } else if (strcasecmp(key, "infinite_damage") == 0) {
    infinite_damage = value;
  } else if (strcasecmp(key, "infinite_stamina") == 0) {
    infinite_stamina = value;
  } else if (strcasecmp(key, "infinite_points") == 0) {
    infinite_points = value;
  } else if (strcasecmp(key, "infinite_ammo") == 0) {
    infinite_ammo = value;
  } else if (strcasecmp(key, "jesus_mode") == 0) {
    jesus_mode = value;
  } else if (strcasecmp(key, "ops_god_mode") == 0) {
    ops_god_mode = value;
  } else if (strcasecmp(key, "ops_many_lives") == 0) {
    ops_many_lives = value;
  } else if (strcasecmp(key, "ops_infinite_bomb_boost") == 0) {
    ops_infinite_bomb_boost = value;
  } else if (strcasecmp(key, "free_fly") == 0) {
    free_fly = value;
  } else {
    return 0;
  }

  return 1;
}

static void boz_cheats_install_infinite_health(void) {
  if (!infinite_health) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_PLAYER_HEALTH_UNLIMITED_READ_ADDR);
  if (!target) {
    return;
  }

  (void)boz_write_thumb16(target, 0x2201u); /* movs r2, #1 */
}

static void boz_cheats_install_infinite_damage(void) {
  if (!infinite_damage) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_HEALTH_DECREASE_APPLY_ADDR);
  uintptr_t continuation = s3e_vita_runtime_addr(BOZ_HEALTH_DECREASE_APPLY_CONTINUE_ADDR);
  uintptr_t player_find = s3e_vita_runtime_addr(BOZ_PLAYER_CONTROLLER_FIND_FOR_ENTITY_ADDR);
  if (!target || !continuation || !player_find) {
    return;
  }
  boz_health_decrease_apply_continue = continuation | 1u;
  boz_player_controller_find_for_entity_addr = player_find | 1u;

  (void)boz_write_thumb_trampoline(target, (uintptr_t)boz_health_decrease_apply_hook);
}

static int boz_cheats_write_thumb16_option(uint32_t original_addr, uint16_t instruction) {
  uintptr_t target = s3e_vita_runtime_addr(original_addr);
  if (!target) {
    return -1;
  }
  return boz_write_thumb16(target, instruction);
}

static void boz_cheats_install_infinite_ammo(void) {
  if (!infinite_ammo) {
    return;
  }

  boz_cheats_write_thumb16_option(BOZ_WEAPON_UNLIMITED_AMMO_READ_ADDR, 0x2301u);
  boz_cheats_write_thumb16_option(BOZ_GRENADE_UNLIMITED_AMMO_READ_ADDR, 0x2301u);
}

static void boz_cheats_install_jesus_mode(void) {
  if (!jesus_mode) {
    return;
  }

  boz_cheats_write_thumb16_option(BOZ_WATER_MOVE_FIXED_READ_ADDR, 0x2501u);
  boz_cheats_write_thumb16_option(BOZ_WATER_MOVE_SPRINT_READ_ADDR, 0x2301u);
  boz_cheats_write_thumb16_option(BOZ_WATER_MOVE_APPLY_READ_ADDR, 0x2301u);
}

static void boz_cheats_install_dead_ops_options(void) {
  if (!ops_god_mode && !ops_many_lives && !ops_infinite_bomb_boost) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_DEAD_OPS_PERSISTENT_STORAGE_CTOR_TAIL_ADDR);
  if (!target) {
    return;
  }

  /* Leave the preceding MOV R0,R4 at 0x4A14F896 intact and replace the
   * aligned ADD/POP/NOP tail.  The old halfword-aligned trampoline decoded its
   * literal as 0x0009F000 and caused the captured Dead Ops prefetch abort. */
  static const uint32_t expected_tail[2] = {
      0xe8bdb00eu, /* ADD SP,#0x38; first half of POP.W {R4-R10,PC} */
      0xbf0087f0u, /* second half of POP.W {R4-R10,PC}; NOP */
  };
  if (memcmp((const void *)target, expected_tail, sizeof(expected_tail)) != 0) {
    return;
  }

  (void)boz_write_thumb_trampoline(target, (uintptr_t)boz_dead_ops_persistent_storage_ctor_tail_hook);
}

static void boz_cheats_install_free_fly(void) {
  if (!free_fly) {
    return;
  }

  memset(boz_pending_free_fly, 0, sizeof(boz_pending_free_fly));

  uintptr_t target = s3e_vita_runtime_addr(BOZ_PLAYER_FREE_FLY_INIT_TAIL_ADDR);
  boz_player_free_fly_handle_event_addr = s3e_vita_runtime_addr(BOZ_PLAYER_FREE_FLY_HANDLE_EVENT_ADDR);
  boz_player_free_fly_toggle_event_slot_addr = s3e_vita_runtime_addr(BOZ_PLAYER_FREE_FLY_TOGGLE_EVENT_SLOT_ADDR);
  if (!target || !boz_player_free_fly_handle_event_addr || !boz_player_free_fly_toggle_event_slot_addr) {
    return;
  }

  (void)boz_write_thumb_trampoline(target, (uintptr_t)boz_player_free_fly_init_tail_hook);
}

static void boz_cheats_install_infinite_stamina(void) {
  if (!infinite_stamina) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_PLAYER_STAMINA_UNLIMITED_READ_ADDR);
  if (!target) {
    return;
  }

  (void)boz_write_thumb16(target, 0x2301u); /* movs r3, #1 */
}

static void boz_cheats_install_run_speed_factor(void) {
  if (run_speed_factor == 1.0f) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_PLAYER_RUN_SPEED_APPLY_ADDR);
  uintptr_t continuation = s3e_vita_runtime_addr(BOZ_PLAYER_RUN_SPEED_APPLY_CONTINUE_ADDR);
  if (!target || !continuation) {
    return;
  }
  boz_player_run_speed_apply_continue = continuation | 1u;

  (void)boz_write_thumb_trampoline(target, (uintptr_t)boz_player_run_speed_apply_hook);
}

static void boz_cheats_install_infinite_points(void) {
  if (!infinite_points) {
    return;
  }

  uintptr_t score_get_target = s3e_vita_runtime_addr(BOZ_SCORE_MANAGER_GET_PLAYER_SCORE_ADDR);
  if (!score_get_target) {
    return;
  }

  int result = boz_write_thumb_trampoline(score_get_target, (uintptr_t)boz_score_manager_get_player_score_hook);
  if (result < 0) {
    return;
  }

  uintptr_t score_add_target = s3e_vita_runtime_addr(BOZ_SCORE_MANAGER_ADD_SCORE_WRITE_ADDR);
  uintptr_t score_add_continue = s3e_vita_runtime_addr(BOZ_SCORE_MANAGER_ADD_SCORE_CONTINUE_ADDR);
  if (!score_add_target || !score_add_continue) {
    return;
  }
  boz_score_manager_add_score_continue = score_add_continue | 1u;

  (void)boz_write_thumb_trampoline(score_add_target, (uintptr_t)boz_score_manager_add_score_write_hook);
}

void boz_cheats_install_runtime(void) {
  boz_cheats_install_infinite_health();
  boz_cheats_install_infinite_damage();
  boz_cheats_install_infinite_stamina();
  boz_cheats_install_infinite_ammo();
  boz_cheats_install_jesus_mode();
  boz_cheats_install_run_speed_factor();
  boz_cheats_install_infinite_points();
  boz_cheats_install_dead_ops_options();
  boz_cheats_install_free_fly();
}
