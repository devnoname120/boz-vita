#include "boz/boz_s3e_host.h"

#include "boz/boz_camera_config.h"
#include "boz/boz_cheats.h"
#include "boz/boz_config_patches.h"
#include "boz/boz_cotd_cast.h"
#include "boz/boz_gamma_config.h"
#include "boz/boz_msaa_config.h"
#include "boz/boz_multiplayer_crossplay.h"
#include "boz/boz_multiplayer_lobby.h"
#include "boz/boz_paths.h"
#include "boz/boz_resource_overlay.h"
#include "boz/boz_zombie_limits.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define BOZ_DEFAULT_MULTIPLAYER_SERVER "boz-online.xubi.org"
#define BOZ_MULTIPLAYER_NICKNAME_COMMENT                                                                                                                       \
  "# multiplayer_nickname: min 3 characters, max 31; letters, numbers, dashes, and underscores only\n"

#define BOZ_CONTROL_CONFIG_DEFAULT_TEXT                                                                                                                        \
  "xperia_play_controls=1\n"                                                                                                                                   \
  "hide_onscreen_joysticks=1\n"                                                                                                                               \
  "verify_data_files=1\n"                                                                                                                                      \
  "enable_smooth_fps=1\n"                                                                                                                                      \
  "camera_fov=50.0\n"                                                                                                                                          \
  "camera_nearClip=50.0\n"                                                                                                                                     \
  "camera_farClip=50000.0\n"                                                                                                                                   \
  "display_gamma=50%\n"                                                                                                                                       \
  "# msaa possible values: none, 2x, 4x\n"                                                                                                                    \
  "msaa=4x\n"                                                                                                                                                  \
  "max_active_zombies=default\n"                                                                                                                               \
  "max_active_zombies_dead_ops=default\n"                                                                                                                      \
  "cotd_original_cast_enabled=0\n"                                                                                                                             \
  "multiplayer_solo_countdown_enabled=0\n"                                                                                                                   \
  BOZ_MULTIPLAYER_NICKNAME_COMMENT                                                                                                                             \
  "multiplayer_nickname=\n"                                                                                                                                   \
  "multiplayer_server=boz-online.xubi.org\n"

static int xperia_play_controls = 1;
static int hide_onscreen_joysticks = 1;
static int verify_data_files = 1;
static int enable_smooth_fps = 1;
static int control_config_loaded = 0;
static int config_has_xperia_play_controls = 0;
static int config_has_hide_onscreen_joysticks = 0;
static int config_has_verify_data_files = 0;
static int config_has_enable_smooth_fps = 0;
static int config_has_camera_fov = 0;
static int config_has_camera_near_clip = 0;
static int config_has_camera_far_clip = 0;
static int config_has_display_gamma = 0;
static int config_has_msaa = 0;
static int config_has_max_active_zombies = 0;
static int config_has_max_active_zombies_dead_ops = 0;
static int config_has_cotd_original_cast_enabled = 0;
static int config_has_multiplayer_solo_countdown_enabled = 0;
static int config_has_multiplayer_nickname = 0;
static int config_has_multiplayer_server = 0;
static int config_file_ends_with_newline = 1;
static char multiplayer_server[128];
static char multiplayer_nickname[32];
static int devnoname120_enabled;
static int multiplayer_port_offset;

static const S3eVitaPaths boz_paths = {
    .data_path = DATA_PATH,
    .game_data_path = BOZ_GAME_DATA_PATH,
    .resource_path = BOZ_DATA_GLES1_PATH,
    .apk_assets_path = BOZ_APK_ASSETS_PATH,
    .ram_path = BOZ_RAM_PATH,
    .resource_archive_suffix = BOZ_RESOURCE_ARCHIVE_SUFFIX,
    .resource_archive_tmp_suffix = BOZ_RESOURCE_ARCHIVE_TMP_SUFFIX,
    .loader_archive_suffix = "_loader.dz",
};

static const S3eVitaConfigEntry boz_config_entries[] = {
    {"S3E", "SysAppVersion", "1.0.11"},
    {"S3E", "SysAppCaption", "BOZ"},
    {"S3E", "SysGlesVersion", "2"},
    {"S3E", "SysGlesDirectory", "pvr"},
    {"S3E", "ResourcePath", BOZ_RESOURCE_RUNTIME_PATH},
    {"S3E", "UseLocalResource", "1"},
    {"S3E", "ResBuild", "0"},
    {"S3E", "ResBuildStyle", BOZ_RESOURCE_BUILD_STYLE},
    {"S3E", "WinWidth", "960"},
    {"S3E", "WinHeight", "544"},
    {"S3E", "DispAreaQ", "522240"},
    {"S3E", "MemSize", "160000000"},
    {"S3E", "DisableSound", "0"},
    {"S3E", "auEnabled", "0"},
    {"S3E", "LowEndDevice", "0"},
    {"S3E", "LowMemoryDevice", "0"},
    {"S3E", "FrontendMemoryWarningLevel", "0"},
    {"", "SysAppVersion", "1.0.11"},
    {"", "SysAppCaption", "BOZ"},
    {"", "SysGlesVersion", "2"},
    {"", "SysGlesDirectory", "pvr"},
    {"", "ResourcePath", BOZ_RESOURCE_RUNTIME_PATH},
    {"", "UseLocalResource", "1"},
    {"", "ResBuild", "0"},
    {"", "ResBuildStyle", BOZ_RESOURCE_BUILD_STYLE},
    {"", "WinWidth", "960"},
    {"", "WinHeight", "544"},
    {"", "DispAreaQ", "522240"},
    {"", "MemSize", "160000000"},
    {"", "DisableSound", "0"},
    {"", "auEnabled", "0"},
    {"", "LowEndDevice", "0"},
    {"", "LowMemoryDevice", "0"},
    {"", "FrontendMemoryWarningLevel", "0"},
    {"SYSTEM", "SysAppVersion", "1.0.11"},
    {"SYSTEM", "SysAppCaption", "BOZ"},
    {"SYSTEM", "SysGlesVersion", "2"},
    {"SYSTEM", "SysGlesDirectory", "pvr"},
    {"SYSTEM", "ResourcePath", BOZ_RESOURCE_RUNTIME_PATH},
    {"SYSTEM", "UseLocalResource", "1"},
    {"SYSTEM", "ResBuild", "0"},
    {"SYSTEM", "ResBuildStyle", BOZ_RESOURCE_BUILD_STYLE},
    {"SYSTEM", "WinWidth", "960"},
    {"SYSTEM", "WinHeight", "544"},
    {"SYSTEM", "MemSize", "160000000"},
    {"SYSTEM", "DisableSound", "0"},
    {"SYSTEM", "auEnabled", "0"},
    {"SYSTEM", "LowEndDevice", "0"},
    {"SYSTEM", "LowMemoryDevice", "0"},
    {"SYSTEM", "FrontendMemoryWarningLevel", "0"},
    {"GAME", "ResourcePath", BOZ_RESOURCE_RUNTIME_PATH},
    {"GAME", "ResCachingEnabled", "0"},
    {"GAME", "UseAnyAssetType", "1"},
    {"GAME", "GameVersion", "1.0.11"},
    {"GAME", "OnlineAccount", "GENERIC"},
    {"GAME", "ExtraMemorySize", "96000000"},
    {"GAME", "MemSize", "160000000"},
    {"GAME", "auEnabled", "0"},
    {"GAME", "LowEndDevice", "0"},
    {"GAME", "LowMemoryDevice", "0"},
    {"GAME", "FrontendMemoryWarningLevel", "0"},
    {"RESMANAGER", "ResBuild", "0"},
    {"RESMANAGER", "ResBuildStyle", BOZ_RESOURCE_BUILD_STYLE},
    {"connection", "httpproxiestoignore", ""},
    {"connection", "usehttpproxy", "0"},
    {"connection", "httpproxy", ""},
    {"connection", "httpproxyport", "80"},
    {"GX", "NumTPages", "512"},
    {"GX", "NumTPagesNoMipMap", "512"},
    {"GX", "NumTPageFreeRects", "128"},
    {"GX", "MaxTexturesPerTPage", "1024"},
    {"GX", "DataCacheSizeHW", "5000000"},
    {"GX", "VertCacheSizeHW", "240000"},
    {"GX", "ForceFloatTransform", "1"},
};

static const S3eVitaDeviceProfile boz_xperia_profile = {
    .os = "Android",
    .device_class = "ANDROID",
    .arch = "ARM",
    .runtime = "DALVIK",
    .device_id = "R800i",
    .device_name = "Sony Ericsson Xperia Play",
    .screen_width = 960,
    .screen_height = 544,
    .isdevice_screen_bucket = 2,
    .enable_touchpad_extension = 1,
};

static const S3eVitaDeviceProfile boz_android_phone_profile = {
    .os = "Android",
    .device_class = "ANDROID",
    .arch = "ARM",
    .runtime = "DALVIK",
    .device_id = "GT-I9300",
    .device_name = "Samsung Galaxy S III",
    .screen_width = 960,
    .screen_height = 544,
    .isdevice_screen_bucket = 2,
    .enable_touchpad_extension = 0,
};

static void strip(char *text) {
  if (!text) {
    return;
  }
  char *start = text;
  while (*start && isspace((unsigned char)*start)) {
    start++;
  }
  if (start != text) {
    memmove(text, start, strlen(start) + 1);
  }
  size_t len = strlen(text);
  while (len && isspace((unsigned char)text[len - 1])) {
    text[--len] = '\0';
  }
}

static void strip_inline_config_comment(char *line) {
  int in_quote = 0;
  for (char *p = line; p && *p; p++) {
    if (*p == '"') {
      in_quote = !in_quote;
      continue;
    }
    if (!in_quote && p[0] == '/' && p[1] == '/') {
      *p = '\0';
      return;
    }
    if (!in_quote && (*p == '#' || *p == ';')) {
      *p = '\0';
      return;
    }
  }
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

static int multiplayer_nickname_character_is_allowed(char character) {
  return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
         (character >= '0' && character <= '9') || character == '-' || character == '_';
}

static int string_contains_case(const char *text, const char *needle) {
  size_t needle_length = strlen(needle);
  for (const char *cursor = text; *cursor; cursor++) {
    if (strncasecmp(cursor, needle, needle_length) == 0) {
      return 1;
    }
  }
  return 0;
}

static int multiplayer_nickname_is_valid(const char *nickname) {
  size_t length = strlen(nickname);
  if (length < 3 || length > 31) {
    return 0;
  }
  for (size_t i = 0; i < length; i++) {
    if (!multiplayer_nickname_character_is_allowed(nickname[i])) {
      return 0;
    }
  }
  if (!devnoname120_enabled &&
      (string_contains_case(nickname, "noname") || string_contains_case(nickname, "n0name"))) {
    return 0;
  }
  return 1;
}

static void write_default_control_config(void) {
  FILE *fp = fopen(BOZ_CONFIG_PATH, "wb");
  if (!fp) {
    return;
  }

  fputs(BOZ_CONTROL_CONFIG_DEFAULT_TEXT, fp);
  fclose(fp);
}

static int control_config_line_has_key(const char *line, size_t line_size, const char *key) {
  size_t key_start = 0;
  while (key_start < line_size && isspace((unsigned char)line[key_start])) {
    key_start++;
  }
  if (key_start == line_size || line[key_start] == '#' || line[key_start] == ';' ||
      (line[key_start] == '/' && key_start + 1 < line_size && line[key_start + 1] == '/')) {
    return 0;
  }

  size_t equals = key_start;
  while (equals < line_size && line[equals] != '=' && line[equals] != '\r' && line[equals] != '\n') {
    equals++;
  }
  if (equals == line_size || line[equals] != '=') {
    return 0;
  }

  size_t key_end = equals;
  while (key_end > key_start && isspace((unsigned char)line[key_end - 1])) {
    key_end--;
  }
  size_t expected_size = strlen(key);
  return key_end - key_start == expected_size && strncasecmp(line + key_start, key, expected_size) == 0;
}

static int control_config_line_has_blank_value(const char *line, size_t line_size, const char *key) {
  if (!control_config_line_has_key(line, line_size, key)) {
    return 0;
  }

  const char *equals = memchr(line, '=', line_size);
  if (!equals) {
    return 0;
  }
  const char *line_end = line + line_size;
  for (const char *value = equals + 1; value < line_end; value++) {
    if (!isspace((unsigned char)*value)) {
      return 0;
    }
  }
  return 1;
}

static int control_config_msaa_value_is_valid(const char *line, size_t line_size) {
  static const char msaa_key[] = "msaa";
  if (!control_config_line_has_key(line, line_size, msaa_key)) {
    return 0;
  }

  const char *equals = memchr(line, '=', line_size);
  if (!equals) {
    return 0;
  }

  const char *value_start = equals + 1;
  const char *value_end = line + line_size;
  for (const char *p = value_start; p < value_end; p++) {
    if (*p == '\r' || *p == '\n' || *p == '#' || *p == ';' || (*p == '/' && p + 1 < value_end && p[1] == '/')) {
      value_end = p;
      break;
    }
  }
  while (value_start < value_end && isspace((unsigned char)*value_start)) {
    value_start++;
  }
  while (value_end > value_start && isspace((unsigned char)value_end[-1])) {
    value_end--;
  }

  size_t value_size = (size_t)(value_end - value_start);
  if (value_size > 4u) {
    return 0;
  }
  char value_text[5];
  memcpy(value_text, value_start, value_size);
  value_text[value_size] = '\0';
  return boz_msaa_config_value_is_valid(value_text);
}

static int write_original_config_line_ending(FILE *output, const char *original_line, size_t line_size) {

  size_t line_ending_start = line_size;
  if (line_ending_start && original_line[line_ending_start - 1] == '\n') {
    line_ending_start--;
    if (line_ending_start && original_line[line_ending_start - 1] == '\r') {
      line_ending_start--;
    }
  } else if (line_ending_start && original_line[line_ending_start - 1] == '\r') {
    line_ending_start--;
  }

  size_t line_ending_size = line_size - line_ending_start;
  return !line_ending_size || fwrite(original_line + line_ending_start, 1, line_ending_size, output) == line_ending_size;
}

static int write_default_multiplayer_server_line(FILE *output, const char *original_line, size_t line_size) {
  if (fprintf(output, "multiplayer_server=%s", BOZ_DEFAULT_MULTIPLAYER_SERVER) < 0) {
    return 0;
  }
  return write_original_config_line_ending(output, original_line, line_size);
}

static int write_default_msaa_line(FILE *output, const char *original_line, size_t line_size) {
  if (fputs("msaa=4x", output) == EOF) {
    return 0;
  }
  return write_original_config_line_ending(output, original_line, line_size);
}

static void normalize_control_config_entries(void) {
  FILE *input = fopen(BOZ_CONFIG_PATH, "rb");
  if (!input) {
    return;
  }
  if (fseek(input, 0, SEEK_END) != 0) {
    fclose(input);
    return;
  }
  long file_size_value = ftell(input);
  if (file_size_value < 0 || fseek(input, 0, SEEK_SET) != 0) {
    fclose(input);
    return;
  }

  size_t file_size = (size_t)file_size_value;
  char *contents = malloc(file_size ? file_size : 1u);
  if (!contents || (file_size && fread(contents, 1, file_size, input) != file_size)) {
    free(contents);
    fclose(input);
    return;
  }
  fclose(input);

  static const char obsolete_key[] = "multiplayer_proxy";
  static const char multiplayer_server_key[] = "multiplayer_server";
  static const char msaa_key[] = "msaa";
  int found_obsolete = 0;
  int found_blank_server = 0;
  int found_nonblank_server = 0;
  int found_invalid_msaa = 0;
  for (size_t line_start = 0; line_start < file_size;) {
    size_t line_end = line_start;
    while (line_end < file_size && contents[line_end] != '\n') {
      line_end++;
    }
    size_t physical_end = line_end < file_size ? line_end + 1u : line_end;
    size_t line_size = physical_end - line_start;
    if (control_config_line_has_key(contents + line_start, line_size, obsolete_key)) {
      found_obsolete = 1;
    } else if (control_config_line_has_key(contents + line_start, line_size, multiplayer_server_key)) {
      if (control_config_line_has_blank_value(contents + line_start, line_size, multiplayer_server_key)) {
        found_blank_server = 1;
      } else {
        found_nonblank_server = 1;
      }
    } else if (control_config_line_has_key(contents + line_start, line_size, msaa_key) &&
               !control_config_msaa_value_is_valid(contents + line_start, line_size)) {
      found_invalid_msaa = 1;
    }
    line_start = physical_end;
  }
  int replace_blank_server = found_blank_server && !found_nonblank_server;
  if (!found_obsolete && !replace_blank_server && !found_invalid_msaa) {
    free(contents);
    return;
  }

  const char temporary_path[] = BOZ_CONFIG_PATH ".tmp";
  FILE *output = fopen(temporary_path, "wb");
  if (!output) {
    free(contents);
    return;
  }

  int write_failed = 0;
  for (size_t line_start = 0; line_start < file_size;) {
    size_t line_end = line_start;
    while (line_end < file_size && contents[line_end] != '\n') {
      line_end++;
    }
    size_t physical_end = line_end < file_size ? line_end + 1u : line_end;
    size_t line_size = physical_end - line_start;
    if (control_config_line_has_key(contents + line_start, line_size, obsolete_key)) {
      line_start = physical_end;
      continue;
    }
    if (replace_blank_server && control_config_line_has_blank_value(contents + line_start, line_size, multiplayer_server_key)) {
      if (!write_default_multiplayer_server_line(output, contents + line_start, line_size)) {
        write_failed = 1;
        break;
      }
    } else if (control_config_line_has_key(contents + line_start, line_size, msaa_key) &&
               !control_config_msaa_value_is_valid(contents + line_start, line_size)) {
      if (!write_default_msaa_line(output, contents + line_start, line_size)) {
        write_failed = 1;
        break;
      }
    } else if (fwrite(contents + line_start, 1, line_size, output) != line_size) {
      write_failed = 1;
      break;
    }
    line_start = physical_end;
  }
  if (fclose(output) != 0) {
    write_failed = 1;
  }
  free(contents);

  if (write_failed || rename(temporary_path, BOZ_CONFIG_PATH) != 0) {
    remove(temporary_path);
  }
}

static void note_control_config_key(const char *key) {
  if (strcasecmp(key, "xperia_play_controls") == 0) {
    config_has_xperia_play_controls = 1;
  } else if (strcasecmp(key, "hide_onscreen_joysticks") == 0) {
    config_has_hide_onscreen_joysticks = 1;
  } else if (strcasecmp(key, "verify_data_files") == 0) {
    config_has_verify_data_files = 1;
  } else if (strcasecmp(key, "enable_smooth_fps") == 0) {
    config_has_enable_smooth_fps = 1;
  } else if (strcasecmp(key, "camera_fov") == 0) {
    config_has_camera_fov = 1;
  } else if (strcasecmp(key, "camera_nearClip") == 0) {
    config_has_camera_near_clip = 1;
  } else if (strcasecmp(key, "camera_farClip") == 0) {
    config_has_camera_far_clip = 1;
  } else if (strcasecmp(key, "display_gamma") == 0) {
    config_has_display_gamma = 1;
  } else if (strcasecmp(key, "msaa") == 0) {
    config_has_msaa = 1;
  } else if (strcasecmp(key, "max_active_zombies") == 0) {
    config_has_max_active_zombies = 1;
  } else if (strcasecmp(key, "max_active_zombies_dead_ops") == 0) {
    config_has_max_active_zombies_dead_ops = 1;
  } else if (strcasecmp(key, "cotd_original_cast_enabled") == 0) {
    config_has_cotd_original_cast_enabled = 1;
  } else if (strcasecmp(key, "multiplayer_solo_countdown_enabled") == 0) {
    config_has_multiplayer_solo_countdown_enabled = 1;
  } else if (strcasecmp(key, "multiplayer_nickname") == 0) {
    config_has_multiplayer_nickname = 1;
  } else if (strcasecmp(key, "multiplayer_server") == 0) {
    config_has_multiplayer_server = 1;
  }
}

static void append_missing_config_defaults(void) {
  if (config_has_xperia_play_controls && config_has_hide_onscreen_joysticks && config_has_verify_data_files && config_has_enable_smooth_fps &&
      config_has_camera_fov && config_has_camera_near_clip && config_has_camera_far_clip &&
      config_has_display_gamma && config_has_msaa && config_has_max_active_zombies && config_has_max_active_zombies_dead_ops &&
      config_has_cotd_original_cast_enabled && config_has_multiplayer_solo_countdown_enabled && config_has_multiplayer_nickname && config_has_multiplayer_server) {
    return;
  }

  FILE *fp = fopen(BOZ_CONFIG_PATH, "ab");
  if (!fp) {
    return;
  }

  if (!config_file_ends_with_newline) {
    fputs("\n", fp);
  }
  if (!config_has_xperia_play_controls) {
    fputs("xperia_play_controls=1\n", fp);
  }
  if (!config_has_hide_onscreen_joysticks) {
    fputs("hide_onscreen_joysticks=1\n", fp);
  }
  if (!config_has_verify_data_files) {
    fputs("verify_data_files=1\n", fp);
  }
  if (!config_has_enable_smooth_fps) {
    fputs("enable_smooth_fps=1\n", fp);
  }
  if (!config_has_camera_fov) {
    fputs("camera_fov=50.0\n", fp);
  }
  if (!config_has_camera_near_clip) {
    fputs("camera_nearClip=50.0\n", fp);
  }
  if (!config_has_camera_far_clip) {
    fputs("camera_farClip=50000.0\n", fp);
  }
  if (!config_has_display_gamma) {
    fputs("display_gamma=50%\n", fp);
  }
  if (!config_has_msaa) {
    fputs("# msaa possible values: none, 2x, 4x\n"
          "msaa=4x\n",
          fp);
  }
  if (!config_has_max_active_zombies) {
    fputs("max_active_zombies=default\n", fp);
  }
  if (!config_has_max_active_zombies_dead_ops) {
    fputs("max_active_zombies_dead_ops=default\n", fp);
  }
  if (!config_has_cotd_original_cast_enabled) {
    fputs("cotd_original_cast_enabled=0\n", fp);
  }
  if (!config_has_multiplayer_solo_countdown_enabled) {
    fputs("multiplayer_solo_countdown_enabled=0\n", fp);
  }
  if (!config_has_multiplayer_nickname) {
    fputs(BOZ_MULTIPLAYER_NICKNAME_COMMENT
          "multiplayer_nickname=\n",
          fp);
  }
  if (!config_has_multiplayer_server) {
    fprintf(fp, "multiplayer_server=%s\n", BOZ_DEFAULT_MULTIPLAYER_SERVER);
  }
  fclose(fp);
}

static void parse_control_config_line(char *line) {
  if (!line) {
    return;
  }

  strip_inline_config_comment(line);
  strip(line);
  if (!line[0]) {
    return;
  }

  char *equals = strchr(line, '=');
  if (!equals) {
    return;
  }
  *equals = '\0';
  char *key = line;
  char *value_text = equals + 1;
  strip(key);
  strip(value_text);
  note_control_config_key(key);

  int value = 0;
  if (strcasecmp(key, "xperia_play_controls") == 0 && parse_int_literal(value_text, &value)) {
    xperia_play_controls = value;
  } else if (strcasecmp(key, "hide_onscreen_joysticks") == 0 && parse_int_literal(value_text, &value)) {
    hide_onscreen_joysticks = value;
  } else if (strcasecmp(key, "verify_data_files") == 0 && parse_int_literal(value_text, &value)) {
    verify_data_files = value;
  } else if (strcasecmp(key, "enable_smooth_fps") == 0 && parse_int_literal(value_text, &value)) {
    enable_smooth_fps = value;
  } else if (strcasecmp(key, "multiplayer_server") == 0) {
    if (value_text[0]) {
      snprintf(multiplayer_server, sizeof(multiplayer_server), "%s", value_text);
    }
  } else if (strcasecmp(key, "multiplayer_nickname") == 0) {
    if (strlen(value_text) < sizeof(multiplayer_nickname)) {
      snprintf(multiplayer_nickname, sizeof(multiplayer_nickname), "%s", value_text);
    } else {
      multiplayer_nickname[0] = '\0';
    }
  } else if (strcasecmp(key, "devnoname120") == 0) {
    devnoname120_enabled = strcmp(value_text, "1") == 0;
  } else if (strcasecmp(key, "multiplayer_port_offset") == 0) {
    char *end = NULL;
    long offset = strtol(value_text, &end, 10);
    if (end != value_text && *end == '\0' && offset >= 0 && offset <= 10000) {
      multiplayer_port_offset = (int)offset;
    }
  } else if (boz_cotd_cast_parse_config_entry(key, value_text)) {
    return;
  } else if (boz_multiplayer_lobby_parse_config_entry(key, value_text)) {
    return;
  } else if (boz_multiplayer_crossplay_parse_config_entry(key, value_text)) {
    return;
  } else if (boz_camera_config_parse_config_entry(key, value_text)) {
    return;
  } else if (boz_gamma_config_parse_config_entry(key, value_text)) {
    return;
  } else if (boz_msaa_config_parse_config_entry(key, value_text)) {
    return;
  } else if (boz_zombie_limits_parse_config_entry(key, value_text)) {
    return;
  } else {
    boz_cheats_parse_config_entry(key, value_text);
  }
}

void boz_s3e_load_control_config(void) {
  if (control_config_loaded) {
    return;
  }
  control_config_loaded = 1;
  xperia_play_controls = 1;
  hide_onscreen_joysticks = 1;
  verify_data_files = 1;
  enable_smooth_fps = 1;
  config_has_xperia_play_controls = 0;
  config_has_hide_onscreen_joysticks = 0;
  config_has_verify_data_files = 0;
  config_has_enable_smooth_fps = 0;
  config_has_camera_fov = 0;
  config_has_camera_near_clip = 0;
  config_has_camera_far_clip = 0;
  config_has_display_gamma = 0;
  config_has_msaa = 0;
  config_has_max_active_zombies = 0;
  config_has_max_active_zombies_dead_ops = 0;
  config_has_cotd_original_cast_enabled = 0;
  config_has_multiplayer_solo_countdown_enabled = 0;
  config_has_multiplayer_nickname = 0;
  config_has_multiplayer_server = 0;
  config_file_ends_with_newline = 1;
  snprintf(multiplayer_server, sizeof(multiplayer_server), "%s", BOZ_DEFAULT_MULTIPLAYER_SERVER);
  multiplayer_nickname[0] = '\0';
  devnoname120_enabled = 0;
  multiplayer_port_offset = 0;
  boz_cotd_cast_reset_config();
  boz_multiplayer_lobby_reset_config();
  boz_multiplayer_crossplay_reset_config();
  boz_camera_config_reset_config();
  boz_gamma_config_reset_config();
  boz_msaa_config_reset_config();
  boz_zombie_limits_reset_config();
  boz_cheats_reset_config();

  normalize_control_config_entries();
  FILE *fp = fopen(BOZ_CONFIG_PATH, "rb");
  if (!fp) {
    write_default_control_config();
    return;
  }

  char line[256];
  while (fgets(line, sizeof(line), fp)) {
    size_t line_len = strlen(line);
    if (line_len > 0) {
      config_file_ends_with_newline = line[line_len - 1] == '\n';
    }
    parse_control_config_line(line);
  }
  fclose(fp);
  if (!devnoname120_enabled) {
    boz_cheats_reset_config();
  }
  append_missing_config_defaults();
}

static const S3eVitaDeviceProfile *active_device_profile(void) { return xperia_play_controls ? &boz_xperia_profile : &boz_android_phone_profile; }

static int string_ends_with_case(const char *text, const char *suffix) {
  if (!text || !suffix) {
    return 0;
  }
  size_t text_len = strlen(text);
  size_t suffix_len = strlen(suffix);
  return text_len >= suffix_len && strcasecmp(text + text_len - suffix_len, suffix) == 0;
}

static const char *hostname_override(const char *hostname) {
  if (!multiplayer_server[0] || !string_ends_with_case(hostname, ".demonware.net")) {
    return NULL;
  }
  return multiplayer_server;
}

static uint16 socket_bind_port(uint16 port) {
  unsigned shifted = (unsigned)port + (unsigned)multiplayer_port_offset;
  return multiplayer_port_offset && port && shifted <= UINT16_MAX ? (uint16)shifted : port;
}

static const char *raw_path_payload(const char *filename) {
  if (!filename) {
    return NULL;
  }
  if (strncmp(filename, "raw://", 6) == 0) {
    return filename + 6;
  }
  if (strncmp(filename, "raw:/", 5) == 0) {
    return filename + 5;
  }
  if (strncmp(filename, "data-gles1/raw://", 17) == 0) {
    return filename + 17;
  }
  if (strncmp(filename, "data-gles1/raw:/", 16) == 0) {
    return filename + 16;
  }
  return NULL;
}

static void normalize_archive_path(char *path) {
  if (!path) {
    return;
  }
  for (char *p = path; *p; p++) {
    if (*p == '\\') {
      *p = '/';
    }
  }
}

static int is_persistent_file_path(const char *filename) {
  if (!filename || !filename[0]) {
    return 0;
  }

  const char *payload = raw_path_payload(filename);
  if (!payload) {
    payload = filename;
  }
  if (strncmp(payload, "rom://", 6) == 0) {
    payload += 6;
  }
  while (*payload == '/') {
    payload++;
  }

  char logical[512];
  snprintf(logical, sizeof(logical), "%s", payload);
  normalize_archive_path(logical);

  const char *base = strrchr(logical, '/');
  base = base ? base + 1 : logical;

  return string_ends_with_case(logical, ".i3d") || strcasecmp(base, "__ng__.dat") == 0;
}

static int should_try_user_file_system(const char *filename) {
  if (!filename || !filename[0]) {
    return 0;
  }

  if (strstr(filename, "music/") || strstr(filename, "save_") || strstr(filename, "profile_") || strstr(filename, "rcpt.i3d") ||
      strstr(filename, "bostik.i3d") || strstr(filename, "mm.i3d")) {
    return 0;
  }

  return 1;
}

static S3eVitaHost boz_host = {
    .paths = &boz_paths,
    .config_entries = boz_config_entries,
    .config_entry_count = sizeof(boz_config_entries) / sizeof(boz_config_entries[0]),
    .device_profile = active_device_profile,
    .load_control_config = boz_s3e_load_control_config,
    .should_try_user_file_system = should_try_user_file_system,
    .is_persistent_file_path = is_persistent_file_path,
    .is_disabled_config_hash = boz_config_patches_is_disabled_hash,
    .hostname_override = hostname_override,
    .socket_bind_port = socket_bind_port,
    .after_file_read = boz_resource_overlay_after_file_read,
};

const S3eVitaHost *boz_s3e_host(void) {
  return &boz_host;
}

int boz_s3e_xperia_play_controls_enabled(void) { return xperia_play_controls != 0; }

int boz_s3e_hide_onscreen_joysticks_enabled(void) { return hide_onscreen_joysticks != 0; }

int boz_s3e_smooth_fps_enabled(void) { return enable_smooth_fps != 0; }

int boz_s3e_data_file_verification_enabled(void) { return verify_data_files != 0; }

const char *boz_s3e_multiplayer_nickname(void) {
  return multiplayer_nickname_is_valid(multiplayer_nickname) ? multiplayer_nickname : "";
}
