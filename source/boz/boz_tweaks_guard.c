#include "boz/boz_tweaks_guard.h"

#include "utils/dialog.h"

#include <psp2/apputil.h>
#include <psp2/kernel/modulemgr.h>

#include <taihen.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define BOZ_TWEAKS_MODULE_NAME "boz_tweaks"
#define BOZ_TWEAKS_PLUGIN_NAME "boz_tweaks.suprx"
#define BOZ_TWEAKS_MODULE_NID 0x11c8fbcfu
#define BOZ_TAI_CONFIG_MAX_SIZE (1024u * 1024u)

/*
 * taiReloadConfig is exported by taihenUnsafe but is missing from some
 * VitaSDK taihen.h revisions. It normally rejects non-shell callers; trying it
 * is still useful on environments which grant the application permission.
 */
int taiReloadConfig(void);

typedef struct {
  int found;
  int modified;
  int failed;
} BozTaiConfigResult;

static int boz_ascii_equal_case(const char *left, size_t left_size, const char *right) {
  size_t right_size = strlen(right);
  if (left_size != right_size) {
    return 0;
  }
  for (size_t i = 0; i < left_size; i++) {
    unsigned char a = (unsigned char)left[i];
    unsigned char b = (unsigned char)right[i];
    if (a >= 'A' && a <= 'Z') {
      a = (unsigned char)(a - 'A' + 'a');
    }
    if (b >= 'A' && b <= 'Z') {
      b = (unsigned char)(b - 'A' + 'a');
    }
    if (a != b) {
      return 0;
    }
  }
  return 1;
}

static const char *boz_path_basename(const char *path) {
  const char *base = path ?: "";
  for (const char *cursor = base; *cursor; cursor++) {
    if (*cursor == '/' || *cursor == '\\') {
      base = cursor + 1;
    }
  }
  return base;
}

static int boz_path_is_tweaks_plugin(const char *path) { return path && strcasecmp(boz_path_basename(path), BOZ_TWEAKS_PLUGIN_NAME) == 0; }

static int boz_line_is_active_tweaks_plugin(const char *line, size_t line_size) {
  size_t begin = 0;
  while (begin < line_size && (line[begin] == ' ' || line[begin] == '\t')) {
    begin++;
  }
  if (begin == line_size || line[begin] == '#' || line[begin] == '*' || line[begin] == '\r' || line[begin] == '\n') {
    return 0;
  }

  size_t end = line_size;
  while (end > begin && (line[end - 1] == ' ' || line[end - 1] == '\t' || line[end - 1] == '\r' || line[end - 1] == '\n')) {
    end--;
  }

  size_t basename = begin;
  for (size_t i = begin; i < end; i++) {
    if (line[i] == '/' || line[i] == '\\') {
      basename = i + 1;
    }
  }
  return boz_ascii_equal_case(line + basename, end - basename, BOZ_TWEAKS_PLUGIN_NAME);
}

static int boz_read_small_file(const char *path, char **data_out, size_t *size_out) {
  struct stat st;
  if (stat(path, &st) != 0) {
    return errno == ENOENT ? 0 : -1;
  }
  if (!S_ISREG(st.st_mode) || st.st_size < 0 || (unsigned long long)st.st_size > BOZ_TAI_CONFIG_MAX_SIZE) {
    return -1;
  }

  FILE *fp = fopen(path, "rb");
  if (!fp) {
    return -1;
  }

  size_t size = (size_t)st.st_size;
  char *data = malloc(size + 1u);
  if (!data) {
    fclose(fp);
    return -1;
  }

  size_t read_size = size ? fread(data, 1, size, fp) : 0;
  int close_result = fclose(fp);
  if (read_size != size || close_result != 0) {
    free(data);
    return -1;
  }

  data[size] = '\0';
  *data_out = data;
  *size_out = size;
  return 1;
}

static int boz_write_file_exact(const char *path, const void *data, size_t size) {
  FILE *fp = fopen(path, "wb");
  if (!fp) {
    return -1;
  }
  int ok = !size || fwrite(data, 1, size, fp) == size;
  if (ok && fflush(fp) != 0) {
    ok = 0;
  }
  if (fclose(fp) != 0) {
    ok = 0;
  }
  if (!ok) {
    remove(path);
    return -1;
  }
  return 0;
}

static int boz_make_config_backup(const char *path, const char *data, size_t size) {
  char backup_path[320];
  if (snprintf(backup_path, sizeof(backup_path), "%s.boz-tweaks.bak", path) >= (int)sizeof(backup_path)) {
    return -1;
  }

  struct stat st;
  if (stat(backup_path, &st) == 0) {
    return 0;
  }
  return boz_write_file_exact(backup_path, data, size);
}

static BozTaiConfigResult boz_disable_tweaks_in_config(const char *path) {
  BozTaiConfigResult result = {0};
  char *original = NULL;
  size_t original_size = 0;
  int read_result = boz_read_small_file(path, &original, &original_size);
  if (read_result == 0) {
    return result;
  }
  if (read_result < 0) {
    result.failed = 1;
    return result;
  }

  size_t match_count = 0;
  size_t line_start = 0;
  while (line_start < original_size) {
    size_t line_end = line_start;
    while (line_end < original_size && original[line_end] != '\n') {
      line_end++;
    }
    size_t physical_end = line_end < original_size ? line_end + 1u : line_end;
    if (boz_line_is_active_tweaks_plugin(original + line_start, physical_end - line_start)) {
      match_count++;
    }
    line_start = physical_end;
  }

  if (!match_count) {
    free(original);
    return result;
  }
  result.found = 1;

  char *updated = malloc(original_size + match_count);
  if (!updated) {
    result.failed = 1;
    free(original);
    return result;
  }

  size_t output_size = 0;
  line_start = 0;
  while (line_start < original_size) {
    size_t line_end = line_start;
    while (line_end < original_size && original[line_end] != '\n') {
      line_end++;
    }
    size_t physical_end = line_end < original_size ? line_end + 1u : line_end;
    if (boz_line_is_active_tweaks_plugin(original + line_start, physical_end - line_start)) {
      updated[output_size++] = '#';
    }
    size_t line_size = physical_end - line_start;
    memcpy(updated + output_size, original + line_start, line_size);
    output_size += line_size;
    line_start = physical_end;
  }

  char temporary_path[320];
  if (snprintf(temporary_path, sizeof(temporary_path), "%s.boz-tweaks.tmp", path) >= (int)sizeof(temporary_path) ||
      boz_make_config_backup(path, original, original_size) < 0 || boz_write_file_exact(temporary_path, updated, output_size) < 0) {
    result.failed = 1;
  } else {
    /*
     * rename() atomically replaces the old configuration on Vita's normal
     * filesystems. Keep the original and the persistent backup if it fails.
     */
    if (rename(temporary_path, path) == 0) {
      result.modified = 1;
    } else {
      result.failed = 1;
      remove(temporary_path);
    }
  }

  free(updated);
  free(original);
  return result;
}

static void boz_stop_tweaks_module(const tai_module_info_t *tai_info, const SceKernelModuleInfo *kernel_info) {
  int stop_status = 0;
  int result = sceKernelStopUnloadModule(tai_info->modid, 0, NULL, 0, NULL, &stop_status);
  if (result >= 0) {
    return;
  }

  /*
   * The known plugin's module_stop only clears its run flags and joins
   * boz_postload/boz_audrip. Use it as a narrow fallback when module manager
   * unloading is rejected, then try unloading the now-quiescent module.
   */
  if (tai_info->module_nid == BOZ_TWEAKS_MODULE_NID && kernel_info->stop_entry) {
    int (*module_stop)(SceSize, const void *) = (int (*)(SceSize, const void *))kernel_info->stop_entry;
    module_stop(0, NULL);
    sceKernelUnloadModule(tai_info->modid, 0, NULL);
  }
}

void boz_tweaks_guard_block_if_loaded(void) {
  tai_module_info_t tai_info;
  memset(&tai_info, 0, sizeof(tai_info));
  tai_info.size = sizeof(tai_info);
  if (taiGetModuleInfo(BOZ_TWEAKS_MODULE_NAME, &tai_info) < 0) {
    return;
  }

  SceKernelModuleInfo kernel_info;
  memset(&kernel_info, 0, sizeof(kernel_info));
  kernel_info.size = sizeof(kernel_info);
  int module_info_result = sceKernelGetModuleInfo(tai_info.modid, &kernel_info);
  int identity_matches = tai_info.module_nid == BOZ_TWEAKS_MODULE_NID ||
                         (module_info_result >= 0 && boz_path_is_tweaks_plugin(kernel_info.path));
  if (!identity_matches) {
    return;
  }

  BozTaiConfigResult ux0_config = boz_disable_tweaks_in_config("ux0:tai/config.txt");
  BozTaiConfigResult ur0_config = boz_disable_tweaks_in_config("ur0:tai/config.txt");
  int config_modified = ux0_config.modified || ur0_config.modified;
  int config_failed = ux0_config.failed || ur0_config.failed;

  if (config_modified) {
    taiReloadConfig();
  }
  boz_stop_tweaks_module(&tai_info, &kernel_info);

  /*
   * This guard runs before the normal BOZ service initialization. Initialize
   * AppUtil here so fatal_error can reliably present its system dialog.
   */
  sceAppUtilInit(&(SceAppUtilInitParam){}, &(SceAppUtilBootParam){});

  if (!config_failed) {
    fatal_error("Obsolete boz_tweaks.suprx detected.\n\n"
                "This plugin is no longer useful: all of its active features "
                "are built into the BOZ port, and loading it causes crashes "
                "and other problems.\n\n"
                "Please remove boz_tweaks.suprx from your Vita. BOZ will now "
                "close to stop its threads and clear its patches.\n\n"
                "Reboot the Vita, then launch BOZ again.");
  }

  fatal_error("Obsolete boz_tweaks.suprx detected.\n\n"
              "This plugin is no longer useful: all of its active features "
              "are built into the BOZ port, and loading it causes crashes "
              "and other problems.\n\n"
              "Please remove boz_tweaks.suprx from your Vita and reboot before "
              "launching BOZ again.");
}
