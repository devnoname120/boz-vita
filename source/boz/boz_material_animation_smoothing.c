#include "boz/boz_material_animation_smoothing.h"

#include "boz/boz_camera_interpolation.h"
#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <stdint.h>
#include <string.h>

/*
 * Kino's CableOn material is authored as one 128x32 texture containing a
 * horizontal strip of sixteen 8x32 cels. BOZ advances GX material animation
 * only from CIsDirector channel 2, phase 0: once every four 16 ms base ticks,
 * or 15.625 Hz. Keep that authoritative animation untouched and adjust only
 * the copied U offset in the deferred draw command so the displayed cable
 * moves continuously between the previous and current authored cels.
 */
#define BOZ_GX_CAPTURE_COMMON_STATE_ADDR 0x4A2BC8F4u
#define BOZ_GX_CAPTURE_COMMON_STATE_CONTINUE_ADDR \
  (BOZ_GX_CAPTURE_COMMON_STATE_ADDR + 8u)

#define BOZ_KINO_CABLE_ON_MATERIAL_HASH 0x49D0859Du
#define BOZ_KINO_CABLE_TEXTURE_HASH 0xCB701B5Bu

#define BOZ_DRAW_COMMAND_MATERIAL_OFFSET 0x0Cu
#define BOZ_DRAW_COMMAND_UV_OFFSET 0xD2u
#define BOZ_MANAGED_NAME_HASH_OFFSET 0x04u
#define BOZ_MATERIAL_TEXTURE0_OFFSET 0x2Cu
#define BOZ_MATERIAL_ANIMATION_OFFSET 0x48u
#define BOZ_MATERIAL_U_OFFSET 0x4Cu
#define BOZ_TEXTURE_WIDTH_OFFSET 0x20u
#define BOZ_TEXTURE_HEIGHT_OFFSET 0x22u

#define BOZ_MAT_ANIM_FLAGS_OFFSET 0x00u
#define BOZ_MAT_ANIM_CEL_COUNT_OFFSET 0x02u
#define BOZ_MAT_ANIM_CEL_COUNT_U_OFFSET 0x03u
#define BOZ_MAT_ANIM_CURRENT_CEL_OFFSET 0x04u
#define BOZ_MAT_ANIM_CEL_WIDTH_OFFSET 0x05u
#define BOZ_MAT_ANIM_CEL_HEIGHT_OFFSET 0x06u
#define BOZ_MAT_ANIM_CEL_PERIOD_OFFSET 0x07u
#define BOZ_MAT_ANIM_PAUSED_FLAG 0x01u

#define BOZ_KINO_CABLE_CEL_COUNT 16u
#define BOZ_KINO_CABLE_CEL_WIDTH 8u
#define BOZ_KINO_CABLE_CEL_HEIGHT 32u
#define BOZ_KINO_CABLE_TEXTURE_WIDTH 128u
#define BOZ_KINO_CABLE_TEXTURE_HEIGHT 32u
#define BOZ_TEXTURE_COORD_ONE 4096u

typedef void (*BozGxCaptureCommonStateFn)(void *draw_command);

/* This function body lives in RX memory. At installation it becomes an ARM
 * gateway containing the displaced guest prologue followed by an absolute ARM
 * jump to the first undisplaced instruction. */
__attribute__((naked, noinline, noclone, no_icf, used, aligned(4))) static void
boz_gx_capture_common_state_gateway(void *draw_command) {
  __asm__ volatile(".rept 8\n"
                   ".word 0\n"
                   ".endr\n");
}

static uint8_t boz_material_animation_smoothing_installed;
static void *boz_cable_tracked_material;
static void *boz_cable_tracked_texture;
static void *boz_cable_tracked_animation;
static uint8_t boz_cable_observed_cel;
static uint8_t boz_cable_observation_initialized;
static uint8_t boz_cable_transition_valid;

static uint32_t boz_read_u32(const void *base, uint32_t offset) {
  uint32_t value = 0u;
  memcpy(&value, (const uint8_t *)base + offset, sizeof(value));
  return value;
}

static uint16_t boz_read_u16(const void *base, uint32_t offset) {
  uint16_t value = 0u;
  memcpy(&value, (const uint8_t *)base + offset, sizeof(value));
  return value;
}

static void *boz_read_pointer(const void *base, uint32_t offset) {
  return (void *)(uintptr_t)boz_read_u32(base, offset);
}

static void boz_write_u16(void *base, uint32_t offset, uint16_t value) {
  memcpy((uint8_t *)base + offset, &value, sizeof(value));
}

static void boz_reset_cable_observation(void) {
  boz_cable_tracked_material = NULL;
  boz_cable_tracked_texture = NULL;
  boz_cable_tracked_animation = NULL;
  boz_cable_observed_cel = 0u;
  boz_cable_observation_initialized = 0u;
  boz_cable_transition_valid = 0u;
}

static void boz_smooth_kino_cable_draw_command(void *draw_command) {
  if (!draw_command) {
    return;
  }

  void *material =
      boz_read_pointer(draw_command, BOZ_DRAW_COMMAND_MATERIAL_OFFSET);
  if (!material ||
      boz_read_u32(material, BOZ_MANAGED_NAME_HASH_OFFSET) !=
          BOZ_KINO_CABLE_ON_MATERIAL_HASH) {
    return;
  }

  void *texture = boz_read_pointer(material, BOZ_MATERIAL_TEXTURE0_OFFSET);
  uint8_t *animation =
      (uint8_t *)boz_read_pointer(material, BOZ_MATERIAL_ANIMATION_OFFSET);
  if (!texture || !animation ||
      boz_read_u32(texture, BOZ_MANAGED_NAME_HASH_OFFSET) !=
          BOZ_KINO_CABLE_TEXTURE_HASH ||
      boz_read_u16(texture, BOZ_TEXTURE_WIDTH_OFFSET) !=
          BOZ_KINO_CABLE_TEXTURE_WIDTH ||
      boz_read_u16(texture, BOZ_TEXTURE_HEIGHT_OFFSET) !=
          BOZ_KINO_CABLE_TEXTURE_HEIGHT ||
      (animation[BOZ_MAT_ANIM_FLAGS_OFFSET] & BOZ_MAT_ANIM_PAUSED_FLAG) != 0u ||
      animation[BOZ_MAT_ANIM_CEL_COUNT_OFFSET] !=
          BOZ_KINO_CABLE_CEL_COUNT ||
      animation[BOZ_MAT_ANIM_CEL_COUNT_U_OFFSET] !=
          BOZ_KINO_CABLE_CEL_COUNT ||
      animation[BOZ_MAT_ANIM_CEL_WIDTH_OFFSET] !=
          BOZ_KINO_CABLE_CEL_WIDTH ||
      animation[BOZ_MAT_ANIM_CEL_HEIGHT_OFFSET] !=
          BOZ_KINO_CABLE_CEL_HEIGHT ||
      animation[BOZ_MAT_ANIM_CEL_PERIOD_OFFSET] != 1u) {
    boz_reset_cable_observation();
    return;
  }

  uint32_t current_cel = animation[BOZ_MAT_ANIM_CURRENT_CEL_OFFSET];
  if (current_cel >= BOZ_KINO_CABLE_CEL_COUNT) {
    boz_reset_cable_observation();
    return;
  }

  if (!boz_cable_observation_initialized ||
      boz_cable_tracked_material != material ||
      boz_cable_tracked_texture != texture ||
      boz_cable_tracked_animation != animation) {
    boz_cable_tracked_material = material;
    boz_cable_tracked_texture = texture;
    boz_cable_tracked_animation = animation;
    boz_cable_observed_cel = (uint8_t)current_cel;
    boz_cable_observation_initialized = 1u;
    boz_cable_transition_valid = 0u;
    return;
  }
  if (current_cel != boz_cable_observed_cel) {
    uint32_t expected_cel =
        ((uint32_t)boz_cable_observed_cel + 1u) %
        BOZ_KINO_CABLE_CEL_COUNT;
    boz_cable_transition_valid = current_cel == expected_cel;
    boz_cable_observed_cel = (uint8_t)current_cel;
  }
  if (!boz_cable_transition_valid) {
    /* The material may appear midway through the global clock or skip several
     * cels after a slow frame. Wait until an observed single authored advance
     * proves the exact previous cel before interpolating. */
    return;
  }

  uint32_t cel_step =
      (BOZ_KINO_CABLE_CEL_WIDTH * BOZ_TEXTURE_COORD_ONE) /
      BOZ_KINO_CABLE_TEXTURE_WIDTH;
  uint16_t authoritative_u = (uint16_t)(current_cel * cel_step);
  if (boz_read_u16(material, BOZ_MATERIAL_U_OFFSET) != authoritative_u ||
      boz_read_u16(draw_command, BOZ_DRAW_COMMAND_UV_OFFSET) !=
          authoritative_u) {
    /* Do not override an explicit texture-coordinate state layered on top of
     * the authored material animation. */
    return;
  }

  float alpha = 0.0f;
  if (!boz_camera_interpolation_get_material_animation_alpha(&alpha)) {
    return;
  }
  if (alpha < 0.0f) {
    alpha = 0.0f;
  } else if (alpha > 1.0f) {
    alpha = 1.0f;
  }

  uint32_t previous_cel = current_cel == 0u
                              ? BOZ_KINO_CABLE_CEL_COUNT - 1u
                              : current_cel - 1u;
  float continuous_cel = (float)previous_cel + alpha;
  if (current_cel == 0u) {
    /* Interpolate 15 -> 16, then wrap 16 back to atlas cel 0. */
    continuous_cel =
        (float)(BOZ_KINO_CABLE_CEL_COUNT - 1u) + alpha;
  }

  uint32_t presented_u =
      (uint32_t)(continuous_cel * (float)cel_step + 0.5f);
  presented_u %= BOZ_TEXTURE_COORD_ONE;
  boz_write_u16(draw_command, BOZ_DRAW_COMMAND_UV_OFFSET,
                (uint16_t)presented_u);
}

__attribute__((used, noinline)) static void
boz_gx_capture_common_state_hook(void *draw_command) {
  BozGxCaptureCommonStateFn original =
      (BozGxCaptureCommonStateFn)((uintptr_t)
                                      boz_gx_capture_common_state_gateway &
                                  ~(uintptr_t)1u);
  original(draw_command);
  boz_smooth_kino_cable_draw_command(draw_command);
}

void boz_material_animation_smoothing_install_runtime(void) {
  if (boz_material_animation_smoothing_installed) {
    return;
  }

  boz_reset_cable_observation();

  uintptr_t target =
      s3e_vita_runtime_addr(BOZ_GX_CAPTURE_COMMON_STATE_ADDR);
  uintptr_t continuation =
      s3e_vita_runtime_addr(BOZ_GX_CAPTURE_COMMON_STATE_CONTINUE_ADDR);
  uintptr_t gateway =
      (uintptr_t)boz_gx_capture_common_state_gateway & ~(uintptr_t)1u;
  if (!target || !continuation || !gateway || (target & 3u) != 0u ||
      (continuation & 3u) != 0u || (gateway & 3u) != 0u) {
    return;
  }

  static const uint32_t expected[2] = {
      0xe92d40f8u, /* PUSH {R3-R7,LR} */
      0xe1a04000u, /* MOV R4,R0 */
  };
  if (memcmp((const void *)target, expected, sizeof(expected)) != 0) {
    return;
  }

  uint32_t gateway_code[4] = {
      expected[0],
      expected[1],
      0xe51ff004u, /* LDR PC,[PC,#-4] */
      (uint32_t)continuation,
  };
  int result = kuKernelCpuUnrestrictedMemcpy((void *)gateway, gateway_code,
                                              sizeof(gateway_code));
  if (result < 0) {
    return;
  }
  kuKernelFlushCaches((void *)gateway, sizeof(gateway_code));

  uint32_t target_patch[2] = {
      0xe51ff004u, /* LDR PC,[PC,#-4] */
      ((uint32_t)(uintptr_t)boz_gx_capture_common_state_hook) | 1u,
  };
  result = kuKernelCpuUnrestrictedMemcpy((void *)target, target_patch,
                                          sizeof(target_patch));
  if (result < 0) {
    return;
  }
  kuKernelFlushCaches((void *)target, sizeof(target_patch));
  boz_material_animation_smoothing_installed = 1u;
}
