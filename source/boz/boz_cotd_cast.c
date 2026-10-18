#include "boz/boz_cotd_cast.h"

#include "marmalade/s3e_vita.h"

#include <kubridge.h>

#include <stdint.h>
#include <string.h>
#include <strings.h>

#define BOZ_LOCALIZED_STRING_BY_HASH_ADDR 0x4A32B694u
#define BOZ_GAMESWF_LOCALIZE_CALLBACK_RETURN_ADDR 0x4A062FCAu
#define BOZ_FIND_LOCALIZATION_INDEX_ADDR 0x4A32B600u
#define BOZ_LOCALIZATION_STRING_OFFSETS_ADDR 0x4A4A44E8u
#define BOZ_LOCALIZATION_STRING_BLOB_ADDR 0x4A4A44F0u
#define BOZ_CGAME_GLOBAL_ADDR 0x4A460840u
#define BOZ_CGAME_MAP_NAME_OFFSET 0x55u
#define BOZ_CGAME_NETWORK_GLOBAL_ADDR 0x4A460844u
#define BOZ_CGAME_NETWORK_ROOM_OFFSET 0x24u

#define BOZ_CHARACTER_SOUND_LIST_SELECTOR_ADDR 0x4A192784u
#define BOZ_CHARACTER_SOUND_LIST_RESOLVE_ADDR 0x4A192798u

#define BOZ_COTD_DANNY_LABEL_HASH 0xFF9D3C18u
#define BOZ_COTD_MICHAEL_LABEL_HASH 0x22875971u
#define BOZ_COTD_ROBERT_LABEL_HASH 0x14E393ACu
#define BOZ_COTD_SARAH_LABEL_HASH 0x00ACBAEDu
#define BOZ_NIKOLAI_LABEL_HASH 0xA3D0A50Au
#define BOZ_TAKEO_LABEL_HASH 0x50F43ED7u
#define BOZ_EDWARD_LABEL_HASH 0x4CBB861Au
#define BOZ_TANK_LABEL_HASH 0xFAB211D1u

typedef int (*BozFindLocalizationIndexFn)(uint32_t hash);

typedef struct {
  const char *cvar_name;
  const char *fallback;
} BozCharacterSoundListSelection;

static const char boz_unknown_localization_hash[] = ">>Unknown Hash<<";

static const BozCharacterSoundListSelection boz_kino_sound_list = {
    "CharacterSoundListKino",
    "nikolai|takeo|richtofen|tank",
};

static const BozCharacterSoundListSelection boz_ascension_sound_list = {
    "CharacterSoundListAsce",
    "nikolai|takeo|richtofen|tank",
};

static const BozCharacterSoundListSelection boz_cotd_sound_list = {
    "CharacterSoundListCotd",
    "trejo|rooker|englund|smg",
};

static BozFindLocalizationIndexFn boz_find_localization_index;
static uintptr_t boz_localization_string_offsets_slot;
static uintptr_t boz_localization_string_blob_slot;
static uintptr_t boz_cgame_slot;
static uintptr_t boz_cgame_network_slot;
static uintptr_t boz_gameswf_localize_callback_return_addr;
static uintptr_t boz_character_sound_list_resolve_addr __attribute__((used));
static uint8_t boz_cotd_labels_installed;
static uint8_t boz_cotd_voices_installed;
static int cotd_original_cast_enabled;

void boz_cotd_cast_reset_config(void) {
  cotd_original_cast_enabled = 0;
}

int boz_cotd_cast_parse_config_entry(const char *key, const char *value_text) {
  if (!key || strcasecmp(key, "cotd_original_cast_enabled") != 0) {
    return 0;
  }

  cotd_original_cast_enabled = value_text && strcmp(value_text, "1") == 0;
  return 1;
}

int boz_cotd_original_cast_enabled(void) {
  return cotd_original_cast_enabled;
}

static int boz_multiplayer_room_active(void) {
  if (!boz_cgame_network_slot) {
    return 0;
  }

  const uint8_t *network = *(const uint8_t **)boz_cgame_network_slot;
  return network && *(const uint32_t *)(network + BOZ_CGAME_NETWORK_ROOM_OFFSET) != 0;
}

static int boz_cotd_original_cast_runtime_enabled(void) {
  return cotd_original_cast_enabled && !boz_multiplayer_room_active();
}

static const char *boz_get_localized_string_fallback(uint32_t hash) {
  if (!boz_find_localization_index || !boz_localization_string_offsets_slot ||
      !boz_localization_string_blob_slot) {
    return boz_unknown_localization_hash;
  }

  int index = boz_find_localization_index(hash);
  if (index < 0) {
    return boz_unknown_localization_hash;
  }

  int32_t *offsets = *(int32_t **)boz_localization_string_offsets_slot;
  char *strings = *(char **)boz_localization_string_blob_slot;
  if (!offsets || !strings) {
    return boz_unknown_localization_hash;
  }
  return strings + offsets[index];
}

static int boz_is_cotd_map(void) {
  if (!boz_cgame_slot) {
    return 0;
  }
  const uint8_t *game = *(const uint8_t **)boz_cgame_slot;
  return game && strcmp((const char *)game + BOZ_CGAME_MAP_NAME_OFFSET, "callofthedead") == 0;
}

__attribute__((used, noinline)) static const char *boz_cotd_localized_string_hook(uint32_t hash) {
  if (!boz_cotd_original_cast_runtime_enabled()) {
    return boz_get_localized_string_fallback(hash);
  }

  uintptr_t caller = ((uintptr_t)__builtin_return_address(0)) & ~(uintptr_t)1u;
  int gameswf_key_call = boz_gameswf_localize_callback_return_addr &&
                         caller == boz_gameswf_localize_callback_return_addr;

  switch (hash) {
  case BOZ_COTD_DANNY_LABEL_HASH:
    return "DANNY\nTREJO";
  case BOZ_COTD_MICHAEL_LABEL_HASH:
    return "MICHAEL\nROOKER";
  case BOZ_COTD_ROBERT_LABEL_HASH:
    return "ROBERT\nENGLUND";
  case BOZ_COTD_SARAH_LABEL_HASH:
    return "SARAH\nMICHELLE\nGELLAR";
  case BOZ_NIKOLAI_LABEL_HASH:
    if (!gameswf_key_call && boz_is_cotd_map()) {
      return "DANNY TREJO";
    }
    break;
  case BOZ_TAKEO_LABEL_HASH:
    if (!gameswf_key_call && boz_is_cotd_map()) {
      return "MICHAEL ROOKER";
    }
    break;
  case BOZ_EDWARD_LABEL_HASH:
    if (!gameswf_key_call && boz_is_cotd_map()) {
      return "ROBERT ENGLUND";
    }
    break;
  case BOZ_TANK_LABEL_HASH:
    if (!gameswf_key_call && boz_is_cotd_map()) {
      return "SARAH MICHELLE GELLAR";
    }
    break;
  default:
    break;
  }
  return boz_get_localized_string_fallback(hash);
}

__attribute__((used, noinline)) static const BozCharacterSoundListSelection *
boz_select_character_sound_list(const char *map_name) {
  if (map_name && strcmp(map_name, "callofthedead") == 0 &&
      boz_cotd_original_cast_runtime_enabled()) {
    return &boz_cotd_sound_list;
  }
  if (map_name && strcmp(map_name, "ascension") == 0) {
    return &boz_ascension_sound_list;
  }
  return &boz_kino_sound_list;
}

__attribute__((naked, noinline, noclone, no_icf, used, aligned(4))) static void
boz_character_sound_list_selector_hook(void) {
  __asm__ volatile("push {r4, lr}\n"
                   "bl boz_select_character_sound_list\n"
                   "ldr r1, [r0, #4]\n"
                   "ldr r0, [r0]\n"
                   "pop {r4, lr}\n"
                   "movw r12, #:lower16:boz_character_sound_list_resolve_addr\n"
                   "movt r12, #:upper16:boz_character_sound_list_resolve_addr\n"
                   "ldr r12, [r12]\n"
                   "bx r12\n");
}

static int boz_write_checked_jump(uintptr_t target, uintptr_t hook, const void *expected,
                                  uint32_t jump_instruction) {
  if (!target || !hook || (target & 3u) != 0u || memcmp((const void *)target, expected, 8u) != 0) {
    return -1;
  }

  uint32_t patch[2] = {
      jump_instruction,
      ((uint32_t)hook) | 1u,
  };
  int result = kuKernelCpuUnrestrictedMemcpy((void *)target, patch, sizeof(patch));
  if (result < 0) {
    return result;
  }
  kuKernelFlushCaches((void *)target, sizeof(patch));
  return memcmp((const void *)target, patch, sizeof(patch)) == 0 ? 0 : -1;
}

static void boz_install_cotd_labels(void) {
  if (boz_cotd_labels_installed) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_LOCALIZED_STRING_BY_HASH_ADDR);
  uintptr_t gameswf_return = s3e_vita_runtime_addr(BOZ_GAMESWF_LOCALIZE_CALLBACK_RETURN_ADDR);
  uintptr_t find_index = s3e_vita_runtime_addr(BOZ_FIND_LOCALIZATION_INDEX_ADDR);
  uintptr_t offsets_slot = s3e_vita_runtime_addr(BOZ_LOCALIZATION_STRING_OFFSETS_ADDR);
  uintptr_t strings_slot = s3e_vita_runtime_addr(BOZ_LOCALIZATION_STRING_BLOB_ADDR);
  uintptr_t cgame_slot = s3e_vita_runtime_addr(BOZ_CGAME_GLOBAL_ADDR);
  static const uint8_t expected[8] = {
      0x08, 0x40, 0x2d, 0xe9, 0xd8, 0xff, 0xff, 0xeb,
  };
  if (!gameswf_return || !find_index || !offsets_slot || !strings_slot || !cgame_slot) {
    return;
  }

  boz_find_localization_index = (BozFindLocalizationIndexFn)find_index;
  boz_localization_string_offsets_slot = offsets_slot;
  boz_localization_string_blob_slot = strings_slot;
  boz_cgame_slot = cgame_slot;
  boz_gameswf_localize_callback_return_addr = gameswf_return;

  int result = boz_write_checked_jump(target, (uintptr_t)boz_cotd_localized_string_hook,
                                      expected, 0xe51ff004u);
  if (result < 0) {
    return;
  }

  boz_cotd_labels_installed = 1u;
}

static void boz_install_cotd_voices(void) {
  if (boz_cotd_voices_installed) {
    return;
  }

  uintptr_t target = s3e_vita_runtime_addr(BOZ_CHARACTER_SOUND_LIST_SELECTOR_ADDR);
  uintptr_t continuation = s3e_vita_runtime_addr(BOZ_CHARACTER_SOUND_LIST_RESOLVE_ADDR);
  static const uint8_t expected[8] = {
      0xd6, 0xf1, 0x78, 0xe9, 0x10, 0xb1, 0x97, 0x48,
  };

  if (!continuation) {
    return;
  }

  boz_character_sound_list_resolve_addr = continuation | 1u;
  int result = boz_write_checked_jump(target, (uintptr_t)boz_character_sound_list_selector_hook,
                                      expected, 0xf000f8dfu);
  if (result < 0) {
    return;
  }

  boz_cotd_voices_installed = 1u;
}

void boz_cotd_cast_install_runtime(void) {
  if (!cotd_original_cast_enabled) {
    return;
  }

  boz_cgame_network_slot = s3e_vita_runtime_addr(BOZ_CGAME_NETWORK_GLOBAL_ADDR);
  if (!boz_cgame_network_slot) {
    return;
  }

  boz_install_cotd_labels();
  boz_install_cotd_voices();
  /* Keep the stock remote-player model selector.  COTD's celebrity remote
   * prefabs reference unavailable full-body models; stock uses the normal cast. */
}
