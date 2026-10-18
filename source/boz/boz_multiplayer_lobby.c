#include "boz/boz_multiplayer_lobby.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <stdint.h>
#include <string.h>
#include <strings.h>

#define BOZ_MULTIPLAYER_LOBBY_SOLO_INIT_COMPARE_ADDR 0x4A1860EEu
#define BOZ_MULTIPLAYER_LOBBY_SOLO_CANCEL_COMPARE_ADDR 0x4A1861A2u

static int multiplayer_solo_countdown_enabled;
static int multiplayer_lobby_patch_installed;

static int write_thumb_halfword(uintptr_t target, uint16_t replacement) {
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, &replacement, sizeof(replacement));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(replacement));
  return 0;
}

void boz_multiplayer_lobby_reset_config(void) {
  multiplayer_solo_countdown_enabled = 0;
}

int boz_multiplayer_lobby_parse_config_entry(const char *key, const char *value_text) {
  if (!key || strcasecmp(key, "multiplayer_solo_countdown_enabled") != 0) {
    return 0;
  }

  multiplayer_solo_countdown_enabled = value_text && strcmp(value_text, "1") == 0;
  return 1;
}

void boz_multiplayer_lobby_install_runtime(void) {
  if (!multiplayer_solo_countdown_enabled || multiplayer_lobby_patch_installed) {
    return;
  }

  uintptr_t solo_init_compare = s3e_vita_runtime_addr(BOZ_MULTIPLAYER_LOBBY_SOLO_INIT_COMPARE_ADDR);
  uintptr_t solo_cancel_compare = s3e_vita_runtime_addr(BOZ_MULTIPLAYER_LOBBY_SOLO_CANCEL_COMPARE_ADDR);
  if (!solo_init_compare || !solo_cancel_compare) {
    return;
  }

  static const uint16_t expected_compare = 0x2801u;
  static const uint16_t replacement_compare = 0x2800u;
  if (*(const uint16_t *)solo_init_compare != expected_compare || *(const uint16_t *)solo_cancel_compare != expected_compare) {
    return;
  }

  int result = write_thumb_halfword(solo_init_compare, replacement_compare);
  if (result < 0) {
    return;
  }
  result = write_thumb_halfword(solo_cancel_compare, replacement_compare);
  if (result < 0) {
    (void)write_thumb_halfword(solo_init_compare, expected_compare);
    return;
  }

  multiplayer_lobby_patch_installed = 1;
}
