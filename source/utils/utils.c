/*
 * Copyright (C) 2021      Rinnegatamante
 * Copyright (C) 2022-2024 Volodymyr Atamanenko
 *
 * This software may be modified and distributed under the terms
 * of the MIT license. See THIRD-PARTY-NOTICES.md for details.
 */

#include "utils/utils.h"

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <malloc.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <sha1/sha1.h>


bool file_exists(const char *path) {
  SceIoStat stat;
  return sceIoGetstat(path, &stat) >= 0;
}

bool file_load(const char *path, uint8_t **buffer, size_t *size) {
  if (!buffer || !size) {
    return false;
  }

  SceIoStat stat;
  memset(&stat, 0, sizeof(stat));
  if (sceIoGetstat(path, &stat) < 0) {
    return false;
  }

  if (stat.st_size <= 0 || (uint64_t)stat.st_size > SIZE_MAX) {
    return false;
  }
  *size = (size_t)stat.st_size;

  SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
  if (fd < 0) {
    return false;
  }

  *buffer = malloc(*size);

  if (!*buffer) {
    sceIoClose(fd);
    return false;
  }

  size_t total = 0;
  while (total < *size) {
    size_t remaining = *size - total;
    unsigned int chunk = remaining > INT_MAX ? INT_MAX : (unsigned int)remaining;
    int got = sceIoRead(fd, *buffer + total, chunk);
    if (got <= 0) {
      free(*buffer);
      *buffer = NULL;
      *size = 0;
      sceIoClose(fd);
      return false;
    }
    total += (size_t)got;
  }

  sceIoClose(fd);

  return true;
}

bool file_mkpath(const char *path, mode_t mode) {
  if (!path || !*path) {
    return false;
  }

  char *file_path = strdup(path);
  for (char *p = strchr(file_path + 1, '/'); p; p = strchr(p + 1, '/')) {
    *p = '\0';
    if (mkdir(file_path, mode) == -1) {
      if (errno != EEXIST) {
        free(file_path);
        return false;
      }
    }
    *p = '/';
  }

  free(file_path);
  return true;
}

bool file_save(const char *path, const uint8_t *buffer, size_t size) {
  FILE *f = fopen(path, "wb");

  if (!f) {
    return false;
  }

  fwrite(buffer, size, 1, f);
  fclose(f);

  return true;
}

size_t file_size(const char *path) {
  SceIoStat stat;
  memset(&stat, 0, sizeof(stat));
  if (sceIoGetstat(path, &stat) < 0) {
    return (size_t)-1;
  }

  return stat.st_size >= 0 ? (size_t)stat.st_size : (size_t)-1;
}

bool is_dir(const char *path) {
  DIR *d = opendir(path);

  if (d != NULL) {
    closedir(d);
    return true;
  }

  return false;
}

SceUID _vshKernelSearchModuleByName(const char *, int *);

bool module_loaded(const char *name) {
  int search_unk[2];
  return _vshKernelSearchModuleByName(name, search_unk) >= 0;
}

int ret0(void) { return 0; }

char *str_sha1sum(const char *str, size_t size) {
  if (size == 0) {
    size = strlen(str);
  }

  uint8_t sha1[20];
  SHA1_CTX ctx;
  sha1_init(&ctx);
  sha1_update(&ctx, (uint8_t *)str, size);
  sha1_final(&ctx, (uint8_t *)sha1);

  char hash[42];
  memset(hash, 0, sizeof(hash));

  for (int i = 0; i < 20; i++) {
    char string[4];
    sprintf(string, "%02X", sha1[i]);
    strcat(hash, string);
  }

  hash[41] = '\0';
  return strdup(hash);
}
