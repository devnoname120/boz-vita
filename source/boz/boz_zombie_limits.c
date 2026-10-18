#include "boz/boz_zombie_limits.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#define BOZ_CDO_HORDE_MANAGER_GET_MAX_SPAWNED_ZOMBIES_ADDR 0x4A1423D4u
#define BOZ_MAX_VTABLE_PATCHES 4u
#define BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT (-1)

/* CWave, CWaveRepeatable, CWaveSpeciality, and CWaveMonkey, in that order. */
static const uint32_t boz_wave_max_active_slots[] = {
    0x4A405B5Cu,
    0x4A405C24u,
    0x4A405CECu,
    0x4A405DBCu,
};

typedef struct BozVtablePatch {
  uint32_t original_addr;
  uintptr_t runtime_addr;
  uint32_t replacement;
} BozVtablePatch;

static int max_active_zombies = BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT;
static int max_active_zombies_dead_ops = BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT;
static int zombie_limit_hooks_installed;

static int parse_zombie_limit(const char *text, int *value_out) {
  if (!text || !value_out) {
    return 0;
  }

  while (*text && isspace((unsigned char)*text)) {
    text++;
  }
  if (strncasecmp(text, "default", 7) == 0) {
    const char *end = text + 7;
    while (*end && isspace((unsigned char)*end)) {
      end++;
    }
    if (!*end) {
      *value_out = BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT;
      return 1;
    }
  }

  errno = 0;
  char *end = NULL;
  long value = strtol(text, &end, 0);
  if (end == text || errno == ERANGE) {
    return 0;
  }
  while (*end && isspace((unsigned char)*end)) {
    end++;
  }
  if (*end || value < BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT || value > INT_MAX) {
    return 0;
  }

  *value_out = (int)value;
  return 1;
}

static uint32_t boz_wave_get_max_active_hook(void *wave, uint32_t wave_number) {
  (void)wave;
  (void)wave_number;
  return (uint32_t)max_active_zombies;
}

static int boz_dead_ops_get_max_spawned_zombies_hook(void) { return max_active_zombies_dead_ops; }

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

static void queue_vtable_patches(BozVtablePatch *patches, size_t *count, const uint32_t *slots, size_t slot_count, uintptr_t hook) {
  uint32_t replacement = ((uint32_t)hook) | 1u;
  for (size_t i = 0; i < slot_count; i++) {
    patches[*count].original_addr = slots[i];
    patches[*count].runtime_addr = 0;
    patches[*count].replacement = replacement;
    (*count)++;
  }
}

void boz_zombie_limits_reset_config(void) {
  max_active_zombies = BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT;
  max_active_zombies_dead_ops = BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT;
  zombie_limit_hooks_installed = 0;
}

int boz_zombie_limits_parse_config_entry(const char *key, const char *value_text) {
  if (!key) {
    return 0;
  }

  int *setting = NULL;
  if (strcasecmp(key, "max_active_zombies") == 0) {
    setting = &max_active_zombies;
  } else if (strcasecmp(key, "max_active_zombies_dead_ops") == 0) {
    setting = &max_active_zombies_dead_ops;
  } else {
    return 0;
  }

  int value = BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT;
  if (parse_zombie_limit(value_text, &value)) {
    *setting = value;
  }
  return 1;
}

void boz_zombie_limits_install_runtime(void) {
  if (zombie_limit_hooks_installed ||
      (max_active_zombies == BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT && max_active_zombies_dead_ops == BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT)) {
    return;
  }

  BozVtablePatch patches[BOZ_MAX_VTABLE_PATCHES];
  size_t patch_count = 0;
  if (max_active_zombies != BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT) {
    queue_vtable_patches(patches, &patch_count, boz_wave_max_active_slots, sizeof(boz_wave_max_active_slots) / sizeof(boz_wave_max_active_slots[0]),
                         (uintptr_t)boz_wave_get_max_active_hook);
  }

  for (size_t i = 0; i < patch_count; i++) {
    patches[i].runtime_addr = s3e_vita_runtime_addr(patches[i].original_addr);
    if (!patches[i].runtime_addr) {
      return;
    }
  }

  uintptr_t dead_ops_target = 0;
  if (max_active_zombies_dead_ops != BOZ_ZOMBIE_LIMIT_USE_GAME_DEFAULT) {
    dead_ops_target = s3e_vita_runtime_addr(BOZ_CDO_HORDE_MANAGER_GET_MAX_SPAWNED_ZOMBIES_ADDR);
    if (!dead_ops_target) {
      return;
    }
  }

  for (size_t i = 0; i < patch_count; i++) {
    int result = kuKernelCpuUnrestrictedMemcpy((void *)patches[i].runtime_addr, &patches[i].replacement, sizeof(patches[i].replacement));
    if (result < 0) {
      return;
    }
    kuKernelFlushCaches((void *)patches[i].runtime_addr, sizeof(patches[i].replacement));
  }

  if (dead_ops_target) {
    int result = boz_write_thumb_trampoline(dead_ops_target, (uintptr_t)boz_dead_ops_get_max_spawned_zombies_hook);
    if (result < 0) {
      return;
    }
  }

  zombie_limit_hooks_installed = 1;
}
