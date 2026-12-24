#include "boz/boz_run_animation_fix.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <stdint.h>
#include <string.h>

/* Dead Ops moves characters by the offset track of their animation. The run
 * loop's track has three keys: 0, 1/30 s and 19/30 s. The first two hold the
 * same position, so the character and the camera stop for two 60 Hz frames in
 * every 38. Moving the middle key onto the line between the other two spreads
 * the same distance evenly over the same time. */
#define BOZ_ANIM_PLAY_OFFSET_TRACK_ADDR 0x4A004834u
#define BOZ_ANIM_PLAY_OFFSET_TRACK_CONTINUE_ADDR 0x4A00483Eu

#define BOZ_ANIM_KEYS_OFFSET 0x28u
#define BOZ_ANIM_KEY_COUNT_OFFSET 0x2Cu
#define BOZ_ANIM_KEY_ROOT_POSITION_ONLY 1u

typedef struct BozAnimKey {
  int32_t time;
  uint16_t bone_count;
  uint8_t flags;
  uint8_t reserved;
  /* Valid when flags has BOZ_ANIM_KEY_ROOT_POSITION_ONLY. */
  int16_t position[3];
} BozAnimKey;

static uintptr_t boz_anim_play_offset_track_continue_addr __attribute__((used));

__attribute__((used, noinline)) static void boz_even_out_run_loop(const uint8_t *track) {
  if (!track || *(const uint32_t *)(track + BOZ_ANIM_KEY_COUNT_OFFSET) != 3u) {
    return;
  }
  BozAnimKey *const *keys = *(BozAnimKey *const *const *)(track + BOZ_ANIM_KEYS_OFFSET);
  for (uint32_t i = 0u; i < 3u; ++i) {
    if (keys[i]->bone_count != 1u || !(keys[i]->flags & BOZ_ANIM_KEY_ROOT_POSITION_ONLY)) {
      return;
    }
  }
  int32_t start = keys[0]->time;
  int32_t length = keys[2]->time - start;
  int32_t held = keys[1]->time - start;
  /* A hold this short is an export artifact; a longer one may be intended. */
  if (held <= 0 || held > length / 8 || memcmp(keys[0]->position, keys[1]->position, sizeof(keys[0]->position)) != 0) {
    return;
  }
  for (uint32_t axis = 0u; axis < 3u; ++axis) {
    int32_t distance = keys[2]->position[axis] - keys[0]->position[axis];
    keys[1]->position[axis] = (int16_t)(keys[0]->position[axis] + (int32_t)((int64_t)distance * held / length));
  }
}

/* r0 = player, r1 = offset track or NULL. */
__attribute__((naked)) static void boz_anim_play_offset_track_hook(void) {
  __asm__ volatile("push {r0, r1, r2, r3, r4, lr}\n"
                   "mov r0, r1\n"
                   "bl boz_even_out_run_loop\n"
                   "pop {r0, r1, r2, r3, r4, lr}\n"
                   "push {r4, lr}\n"
                   "mov r4, r0\n"
                   "movs r0, #0\n"
                   "str.w r0, [r4, #0x110]\n"
                   "ldr r12, =boz_anim_play_offset_track_continue_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

void boz_run_animation_fix_install_runtime(void) {
  uintptr_t target = s3e_vita_runtime_addr(BOZ_ANIM_PLAY_OFFSET_TRACK_ADDR);
  uintptr_t continue_addr = s3e_vita_runtime_addr(BOZ_ANIM_PLAY_OFFSET_TRACK_CONTINUE_ADDR);
  if (!target || !continue_addr) {
    return;
  }
  static const uint16_t expected[5] = {
      0xb510u,          /* PUSH {R4,LR} */
      0x4604u,          /* MOV R4,R0 */
      0x2000u,          /* MOVS R0,#0 */
      0xf8c4u, 0x0110u, /* STR.W R0,[R4,#0x110] */
  };
  if (memcmp((const void *)target, expected, sizeof(expected)) != 0) {
    return;
  }

  boz_anim_play_offset_track_continue_addr = continue_addr | 1u;
  const uint32_t patch[2] = {
      0xf000f8dfu, /* LDR.W PC,[PC] */
      (uint32_t)(uintptr_t)boz_anim_play_offset_track_hook | 1u,
  };
  if (kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch)) < 0) {
    return;
  }
  kuKernelFlushCaches((void *)target, sizeof(patch));
}
