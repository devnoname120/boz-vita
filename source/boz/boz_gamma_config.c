#include "boz/boz_gamma_config.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Converts the saved 0.0-1.0 game brightness value into the quantized IwGx
 * display-brightness step consumed by IwGx_SetDisplayBrightnessStep. */
#define BOZ_BRIGHTNESS_TO_STEP_ADDR 0x4A189BECu
#define BOZ_GAMMA_NEUTRAL_PERCENT 50.0f
#define BOZ_GAMMA_NEUTRAL_STEP 10

static float boz_gamma_percentage = BOZ_GAMMA_NEUTRAL_PERCENT;
static int boz_gamma_step __attribute__((used)) = BOZ_GAMMA_NEUTRAL_STEP;
static int boz_gamma_hook_installed;

static int parse_gamma_percentage(const char *text, float *percentage_out) {
  if (!text || !percentage_out) {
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
  while (*end && isspace((unsigned char)*end)) {
    end++;
  }
  if (*end != '%') {
    return 0;
  }
  end++;
  while (*end && isspace((unsigned char)*end)) {
    end++;
  }
  if (*end || parsed.value < 0.0f || parsed.value > 100.0f) {
    return 0;
  }

  *percentage_out = parsed.value;
  return 1;
}

static int gamma_percentage_to_native_step(float percentage) {
  float brightness = percentage / 100.0f;
  float step = brightness <= 0.5f ? 15.0f - brightness * 10.0f : 20.0f - brightness * 20.0f;
  int native_step = (int)step;
  if (native_step < 0) {
    return 0;
  }
  if (native_step > 15) {
    return 15;
  }
  return native_step;
}

__attribute__((naked)) static int boz_gamma_brightness_to_step_hook(void) {
  __asm__ volatile("movw r1, #:lower16:boz_gamma_step\n"
                   "movt r1, #:upper16:boz_gamma_step\n"
                   "ldr r0, [r1]\n"
                   "bx lr\n");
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

void boz_gamma_config_reset_config(void) {
  boz_gamma_percentage = BOZ_GAMMA_NEUTRAL_PERCENT;
  boz_gamma_step = BOZ_GAMMA_NEUTRAL_STEP;
  boz_gamma_hook_installed = 0;
}

int boz_gamma_config_parse_config_entry(const char *key, const char *value_text) {
  if (!key || strcasecmp(key, "display_gamma") != 0) {
    return 0;
  }

  float percentage = 0.0f;
  if (!parse_gamma_percentage(value_text, &percentage)) {
    return 1;
  }

  boz_gamma_percentage = percentage;
  boz_gamma_step = gamma_percentage_to_native_step(percentage);
  return 1;
}

void boz_gamma_config_install_runtime(void) {
  if (boz_gamma_hook_installed) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_BRIGHTNESS_TO_STEP_ADDR);
  if (!target) {
    return;
  }

  static const uint8_t expected[] = {
      0xf6, 0xee, 0x00, 0x7a, /* VMOV.F32 S15, #0.5 */
      0x07, 0xee, 0x10, 0x0a, /* VMOV S14, R0 */
  };
  if (memcmp((const void *)target, expected, sizeof(expected)) != 0) {
    return;
  }

  int result = boz_write_thumb_trampoline(target, (uintptr_t)boz_gamma_brightness_to_step_hook);
  if (result < 0) {
    return;
  }

  boz_gamma_hook_installed = 1;
}
