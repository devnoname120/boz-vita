#include "boz/boz_config_patches.h"

#include <string.h>

#define BOZ_CONFIG_DISABLE_STORE_POINTS_HASH 0x7139f200u
#define BOZ_CONFIG_DISABLE_FRONTEND_STORE_HASH 0xd1c36492u
#define BOZ_CONFIG_VOICE_CHAT_ENABLED_HASH 0x47e453a6u

static int is_config_space(char c) { return c == ' ' || c == '\t'; }

static uint32_t config_key_hash_range(const char *begin, const char *end) {
  uint32_t hash = 5381u;
  while (begin && begin < end) {
    int c = (unsigned char)*begin++;
    if (c >= 'A' && c <= 'Z') {
      c = c - 'A' + 'a';
    }
    hash = ((hash << 5) + hash) + (uint32_t)c;
  }
  return hash;
}

static int patch_embedded_config_key_hash_to_digit(char *config_text, uint32_t key_hash, char digit) {
  char *line = config_text;
  int patch_count = 0;

  while (line && *line) {
    char *cursor = line;
    while (is_config_space(*cursor)) {
      cursor++;
    }

    char *equals = cursor;
    while (*equals && *equals != '=' && *equals != '\r' && *equals != '\n') {
      equals++;
    }
    if (*equals == '=') {
      char *key_end = equals;
      while (key_end > cursor && is_config_space(key_end[-1])) {
        key_end--;
      }
      if (key_end > cursor && config_key_hash_range(cursor, key_end) == key_hash) {
        char *value = equals + 1;
        while (is_config_space(*value)) {
          value++;
        }
        if (*value && *value != '\r' && *value != '\n') {
          if (*value != digit) {
            *value = digit;
            patch_count++;
          }
        }
      }
    }

    line = strchr(line, '\n');
    if (line) {
      line++;
    }
  }

  return patch_count;
}

void boz_config_patches_apply_embedded(char *config_text, void *user) {
  (void)user;
  patch_embedded_config_key_hash_to_digit(config_text, BOZ_CONFIG_DISABLE_STORE_POINTS_HASH, '0');
  patch_embedded_config_key_hash_to_digit(config_text, BOZ_CONFIG_DISABLE_FRONTEND_STORE_HASH, '0');
#ifndef BOZ_ANDROID_PEER_TEST
  patch_embedded_config_key_hash_to_digit(config_text, BOZ_CONFIG_VOICE_CHAT_ENABLED_HASH, '1');
#endif
}

int boz_config_patches_is_disabled_hash(uint32_t hash) {
  return hash == BOZ_CONFIG_DISABLE_STORE_POINTS_HASH || hash == BOZ_CONFIG_DISABLE_FRONTEND_STORE_HASH;
}
