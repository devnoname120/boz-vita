#include "boz/boz_camera_config.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#define BOZ_CISCAMERA_CTOR_TAIL_ADDR 0x4A0B96C4u

#define BOZ_CAMERA_DEFAULT_FOV_BITS 0x42480000u
#define BOZ_CAMERA_DEFAULT_NEAR_CLIP_BITS 0x42480000u
#define BOZ_CAMERA_DEFAULT_FAR_CLIP_BITS 0x47435000u

static uint32_t boz_camera_config_fov_bits __attribute__((used)) = BOZ_CAMERA_DEFAULT_FOV_BITS;
static uint32_t boz_camera_config_near_clip_bits __attribute__((used)) = BOZ_CAMERA_DEFAULT_NEAR_CLIP_BITS;
static uint32_t boz_camera_config_far_clip_bits __attribute__((used)) = BOZ_CAMERA_DEFAULT_FAR_CLIP_BITS;
static int boz_camera_config_hook_installed = 0;

static int parse_float_bits_literal(const char *text, uint32_t *bits_out) {
  if (!text || !bits_out) {
    return 0;
  }

  char *end = NULL;
  float value = strtof(text, &end);
  if (end == text) {
    return 0;
  }
  while (end && *end && isspace((unsigned char)*end)) {
    end++;
  }
  if (end && *end) {
    return 0;
  }

  union {
    float f;
    uint32_t u;
  } converted = {.f = value};
  *bits_out = converted.u;
  return 1;
}

static int boz_camera_config_needs_hook(void) {
  return boz_camera_config_fov_bits != BOZ_CAMERA_DEFAULT_FOV_BITS || boz_camera_config_near_clip_bits != BOZ_CAMERA_DEFAULT_NEAR_CLIP_BITS ||
         boz_camera_config_far_clip_bits != BOZ_CAMERA_DEFAULT_FAR_CLIP_BITS;
}

__attribute__((naked)) static void boz_camera_config_ctor_tail_hook(void) {
  __asm__ volatile("movw r1, #:lower16:boz_camera_config_near_clip_bits\n"
                   "movt r1, #:upper16:boz_camera_config_near_clip_bits\n"
                   "ldr r1, [r1]\n"
                   "movw r2, #:lower16:boz_camera_config_far_clip_bits\n"
                   "movt r2, #:upper16:boz_camera_config_far_clip_bits\n"
                   "ldr r2, [r2]\n"
                   "movw r3, #:lower16:boz_camera_config_fov_bits\n"
                   "movt r3, #:upper16:boz_camera_config_fov_bits\n"
                   "ldr r3, [r3]\n"
                   "str r1, [r4, #0x38]\n"
                   "str r2, [r4, #0x3C]\n"
                   "str r3, [r4, #0x40]\n"
                   "str r6, [r4, #0x48]\n"
                   "str r5, [r4, #0x4C]\n"
                   "pop {r4, r5, r6, pc}\n");
}

static int boz_write_thumb_trampoline(uintptr_t target, uintptr_t hook) {
  uint32_t patch[2] = {
      0xf000f8dfu,
      ((uint32_t)hook) | 1u,
  };
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(patch));
  return 0;
}

void boz_camera_config_reset_config(void) {
  boz_camera_config_fov_bits = BOZ_CAMERA_DEFAULT_FOV_BITS;
  boz_camera_config_near_clip_bits = BOZ_CAMERA_DEFAULT_NEAR_CLIP_BITS;
  boz_camera_config_far_clip_bits = BOZ_CAMERA_DEFAULT_FAR_CLIP_BITS;
  boz_camera_config_hook_installed = 0;
}

int boz_camera_config_parse_config_entry(const char *key, const char *value_text) {
  if (!key) {
    return 0;
  }

  uint32_t bits = 0;
  if (strcasecmp(key, "camera_fov") == 0 && parse_float_bits_literal(value_text, &bits)) {
    boz_camera_config_fov_bits = bits;
    return 1;
  }
  if (strcasecmp(key, "camera_nearClip") == 0 && parse_float_bits_literal(value_text, &bits)) {
    boz_camera_config_near_clip_bits = bits;
    return 1;
  }
  if (strcasecmp(key, "camera_farClip") == 0 && parse_float_bits_literal(value_text, &bits)) {
    boz_camera_config_far_clip_bits = bits;
    return 1;
  }
  return 0;
}

void boz_camera_config_install_runtime(void) {
  if (boz_camera_config_hook_installed || !boz_camera_config_needs_hook()) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_CISCAMERA_CTOR_TAIL_ADDR);
  if (!target) {
    return;
  }

  int result = boz_write_thumb_trampoline(target, (uintptr_t)boz_camera_config_ctor_tail_hook);
  if (result < 0) {
    return;
  }

  boz_camera_config_hook_installed = 1;
}
