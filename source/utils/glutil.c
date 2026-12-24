/*
 * Copyright (C) 2021      Andy Nguyen
 * Copyright (C) 2021      Rinnegatamante
 * Copyright (C) 2022-2023 Volodymyr Atamanenko
 *
 * This software may be modified and distributed under the terms
 * of the MIT license. See THIRD-PARTY-NOTICES.md for details.
 */

#include "utils/glutil.h"

#include "boz/boz_camera_interpolation.h"
#include "boz/boz_dead_ops_profile.h"
#include "boz/boz_msaa_config.h"
#include "boz/boz_paths.h"
#include "utils/dialog.h"
#include "utils/utils.h"

#include <malloc.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/sysmem.h>
#include <stdio.h>
#include <string.h>

// Helpers for our handling of shaders
GLboolean skip_next_compile = GL_FALSE;
char next_shader_fname[256];
void load_shader(GLuint shader, const char *string, size_t length);
static int gl_initialized = 0;
#define MAX_RETAINED_SHADER_SOURCES 4096
static char *retained_shader_sources[MAX_RETAINED_SHADER_SOURCES];

static int remove_directory_tree(const char *path) {
  SceUID directory = sceIoDopen(path);
  if (directory < 0) {
    return !file_exists(path);
  }

  int success = 1;
  for (;;) {
    SceIoDirent entry;
    memset(&entry, 0, sizeof(entry));

    int result = sceIoDread(directory, &entry);
    if (result <= 0) {
      if (result < 0) {
        success = 0;
      }
      break;
    }

    if (strcmp(entry.d_name, ".") == 0 || strcmp(entry.d_name, "..") == 0) {
      continue;
    }

    char child_path[512];
    int length = snprintf(child_path, sizeof(child_path), "%s/%s", path, entry.d_name);
    if (length < 0 || length >= (int)sizeof(child_path)) {
      success = 0;
      continue;
    }

    if (SCE_S_ISDIR(entry.d_stat.st_mode)) {
      if (!remove_directory_tree(child_path)) {
        success = 0;
      }
    } else if (sceIoRemove(child_path) < 0) {
      success = 0;
    }
  }

  if (sceIoDclose(directory) < 0) {
    success = 0;
  }
  if (sceIoRmdir(path) < 0 && file_exists(path)) {
    success = 0;
  }
  return success;
}

static void prepare_shader_cache() {
  (void)remove_directory_tree(BOZ_LEGACY_SHADER_CACHE_PATH);

  file_mkpath(BOZ_SHADER_CACHE_ROOT_PATH "/", 0777);
  vglSetShaderCachePath(BOZ_SHADER_CACHE_ROOT_PATH);
}

static void release_retained_shader_source(GLuint shader) {
  if (shader < MAX_RETAINED_SHADER_SOURCES) {
    free(retained_shader_sources[shader]);
    retained_shader_sources[shader] = NULL;
  }
}

static char *sanitize_shader_source(const char *source, size_t length, size_t *sanitized_length);

static void submit_shader_source(GLuint shader, const char *source, size_t length) {
  if (!source) {
    return;
  }

  size_t submitted_length = length;
  char *sanitized = sanitize_shader_source(source, length, &submitted_length);
  if (sanitized) {
    source = sanitized;
    length = submitted_length;
  }

  const char *submitted = source;
  GLint submitted_len = (GLint)length;

  if (shader < MAX_RETAINED_SHADER_SOURCES) {
    release_retained_shader_source(shader);
    retained_shader_sources[shader] = malloc(length + 1);
    if (retained_shader_sources[shader]) {
      memcpy(retained_shader_sources[shader], source, length);
      retained_shader_sources[shader][length] = '\0';
      submitted = retained_shader_sources[shader];
    }
  }

  glShaderSource(shader, 1, &submitted, &submitted_len);
  free(sanitized);
}

static int append_text(char **buffer, size_t *length, size_t *capacity, const char *text, size_t text_length) {
  if (*length + text_length + 1 > *capacity) {
    size_t new_capacity = *capacity ?: 256;
    while (*length + text_length + 1 > new_capacity) {
      new_capacity *= 2;
    }
    char *new_buffer = realloc(*buffer, new_capacity);
    if (!new_buffer) {
      return 0;
    }
    *buffer = new_buffer;
    *capacity = new_capacity;
  }

  memcpy(*buffer + *length, text, text_length);
  *length += text_length;
  (*buffer)[*length] = '\0';
  return 1;
}

static const char *line_find(const char *line, size_t line_length, const char *needle) {
  size_t needle_length = strlen(needle);
  if (needle_length == 0 || line_length < needle_length) {
    return NULL;
  }

  for (size_t i = 0; i <= line_length - needle_length; i++) {
    if (memcmp(line + i, needle, needle_length) == 0) {
      return line + i;
    }
  }
  return NULL;
}

static int append_line_with_precision(char **buffer, size_t *length, size_t *capacity, const char *line, size_t line_length, const char *from, const char *to) {
  const char *match = line_find(line, line_length, from);
  if (!match) {
    return append_text(buffer, length, capacity, line, line_length);
  }

  if (!append_text(buffer, length, capacity, line, (size_t)(match - line))) {
    return 0;
  }
  if (!append_text(buffer, length, capacity, to, strlen(to))) {
    return 0;
  }
  match += strlen(from);
  return append_text(buffer, length, capacity, match, line_length - (size_t)(match - line));
}

static char *sanitize_shader_source(const char *source, size_t length, size_t *sanitized_length) {
  *sanitized_length = length;

  if (!strstr(source, "// water")) {
    return NULL;
  }

  char *sanitized = NULL;
  size_t out_length = 0;
  size_t capacity = 0;
  const char *cursor = source;
  const char *end = source + length;

  while (cursor < end) {
    const char *line_end = memchr(cursor, '\n', (size_t)(end - cursor));
    if (line_end) {
      line_end++;
    } else {
      line_end = end;
    }

    size_t line_length = (size_t)(line_end - cursor);
    if (line_find(cursor, line_length, "outWorldMat") && line_find(cursor, line_length, "varying")) {
      cursor = line_end;
      continue;
    }
    if (line_find(cursor, line_length, "reflViewDir") && line_find(cursor, line_length, "varying")) {
      cursor = line_end;
      continue;
    }
    if (line_find(cursor, line_length, "varying lowp vec2") && line_find(cursor, line_length, "outUV0")) {
      if (!append_line_with_precision(&sanitized, &out_length, &capacity, cursor, line_length, "varying lowp vec2", "varying mediump vec2")) {
        free(sanitized);
        return NULL;
      }
    } else if (line_find(cursor, line_length, "varying lowp vec3") &&
               (line_find(cursor, line_length, "outNorm") || line_find(cursor, line_length, "outViewPos") || line_find(cursor, line_length, "outWorldPos"))) {
      if (!append_line_with_precision(&sanitized, &out_length, &capacity, cursor, line_length, "varying lowp vec3", "varying mediump vec3")) {
        free(sanitized);
        return NULL;
      }
    } else if (line_find(cursor, line_length, "varying lowp float") && line_find(cursor, line_length, "outZPos")) {
      if (!append_line_with_precision(&sanitized, &out_length, &capacity, cursor, line_length, "varying lowp float", "varying highp float")) {
        free(sanitized);
        return NULL;
      }
    } else {
      if (!append_text(&sanitized, &out_length, &capacity, cursor, line_length)) {
        free(sanitized);
        return NULL;
      }
    }

    cursor = line_end;
  }

  if (!sanitized) {
    return NULL;
  }

  *sanitized_length = out_length;
  return sanitized;
}

void gl_preload() {
  if (!file_exists("ur0:/data/libshacccg.suprx") && !file_exists("ur0:/data/external/libshacccg.suprx")) {
    fatal_error("Error: libshacccg.suprx is not installed. "
                "Google \"ShaRKBR33D\" for quick installation.");
  }

  vglSetSemanticBindingMode(VGL_MODE_POSTPONED);
}

void gl_init() {
  if (gl_initialized) {
    return;
  }
  prepare_shader_cache();
  vglSetupShaderPatcher(2 * 1024 * 1024, // retained patched-program metadata
                        4 * 1024 * 1024, // vertex USSE variants
                        2 * 1024 * 1024); // fragment USSE variants
  vglSetParamBufferSize(10 * 1024 * 1024);
  vglUseCachedMem(GL_FALSE);
  vglSetCircularPoolSize(32 * 1024 * 1024);
  vglUseTripleBuffering(GL_FALSE);
  vglInitWithCustomSizes(0, // legacy_pool_size
                         960, 544,
                         48 * 1024 * 1024, // uncached CPU-written/GPU-read RAM
                         64 * 1024 * 1024, // CDRAM for GPU-dominant allocations
                         0,               // phycont_pool_size
                         8 * 1024 * 1024, // cdlg_pool_size
                         boz_msaa_config_get_mode());
  gl_initialized = 1;
}

void gl_swap() {
  if (!gl_initialized) {
    return;
  }
  boz_camera_interpolation_on_swap();
  boz_dead_ops_profile_swap_begin();
  vglSwapBuffers(GL_FALSE);
  boz_dead_ops_profile_swap_end();
}

int gl_is_initialized() { return gl_initialized; }

void boz_glShaderSource(GLuint shader, GLsizei count, const GLchar **string, const GLint *_length) {
  if (!string) {
    skip_next_compile = GL_TRUE;
    return;
  } else if (!*string) {
    skip_next_compile = GL_TRUE;
    return;
  }

  size_t total_length = 0;

  for (int i = 0; i < count; ++i) {
    if (!_length) {
      total_length += strlen(string[i]);
    } else {
      total_length += _length[i];
    }
  }

  char *str = malloc(total_length + 1);
  size_t l = 0;

  for (int i = 0; i < count; ++i) {
    if (!_length) {
      memcpy(str + l, string[i], strlen(string[i]));
      l += strlen(string[i]);
    } else {
      memcpy(str + l, string[i], _length[i]);
      l += _length[i];
    }
  }
  str[total_length] = '\0';

  load_shader(shader, str, total_length);

  free(str);
}

void boz_glCompileShader(GLuint shader) {

  if (!skip_next_compile) {
    glCompileShader(shader);
  }
  release_retained_shader_source(shader);
  skip_next_compile = GL_FALSE;
}

void load_shader(GLuint shader, const char *string, size_t length) { submit_shader_source(shader, string, length); }
