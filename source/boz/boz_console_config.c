#include "boz/boz_console_config.h"

#include "boz/boz_console_codec.h"
#include "boz/boz_paths.h"
#include "marmalade/s3e_compat.h"
#include "marmalade/s3e_vita.h"
#include "utils/dialog.h"

#include <kubridge.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define BOZ_CCONSOLE_READ_VTABLE_SLOT 0x4A3E94B0u
#define BOZ_CCONSOLE_SERIALISE_DATABASE_ADDR 0x4A0DB264u

typedef int (*BozCConsoleSerialiseDatabaseFn)(void *console, int read_mode);

typedef enum {
  BOZ_CONSOLE_PREPARE_OK,
  BOZ_CONSOLE_PREPARE_NO_OVERRIDE,
  BOZ_CONSOLE_PREPARE_READ_BINARY,
  BOZ_CONSOLE_PREPARE_READ_TEXT,
  BOZ_CONSOLE_PREPARE_CONVERT,
  BOZ_CONSOLE_PREPARE_MALFORMED,
} BozConsolePrepareResult;

typedef enum {
  BOZ_CONSOLE_TEXT_OK,
  BOZ_CONSOLE_TEXT_MISSING,
  BOZ_CONSOLE_TEXT_ERROR,
} BozConsoleTextResult;

static BozCConsoleSerialiseDatabaseFn boz_console_serialise_database;
static int boz_console_hook_installed;

static int boz_read_original_console(uint8_t **data_out, size_t *size_out) {
  *data_out = NULL;
  *size_out = 0;

  s3eFile *file = s3eFileOpen("console.bin", "rb");
  if (!file) {
    return 0;
  }
  int32 size = s3eFileGetSize(file);
  if (size <= 0) {
    s3eFileClose(file);
    return 0;
  }

  uint8_t *data = malloc((size_t)size);
  if (!data) {
    s3eFileClose(file);
    return 0;
  }
  size_t read = s3eFileRead(data, 1, (size_t)size, file);
  s3eFileClose(file);
  if (read != (size_t)size) {
    free(data);
    return 0;
  }

  *data_out = data;
  *size_out = (size_t)size;
  return 1;
}

static BozConsoleTextResult boz_read_console_text(char **text_out, size_t *size_out) {
  *text_out = NULL;
  *size_out = 0;

  FILE *file = fopen(BOZ_CONSOLE_TEXT_PATH, "rb");
  if (!file) {
    return errno == ENOENT ? BOZ_CONSOLE_TEXT_MISSING : BOZ_CONSOLE_TEXT_ERROR;
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return BOZ_CONSOLE_TEXT_ERROR;
  }
  long size = ftell(file);
  if (size < 0 || fseek(file, 0, SEEK_SET) != 0) {
    fclose(file);
    return BOZ_CONSOLE_TEXT_ERROR;
  }

  char *text = malloc((size_t)size + 1);
  if (!text) {
    fclose(file);
    return BOZ_CONSOLE_TEXT_ERROR;
  }
  size_t read = fread(text, 1, (size_t)size, file);
  fclose(file);
  if (read != (size_t)size) {
    free(text);
    return BOZ_CONSOLE_TEXT_ERROR;
  }
  text[size] = '\0';

  *text_out = text;
  *size_out = (size_t)size;
  return BOZ_CONSOLE_TEXT_OK;
}

static BozConsolePrepareResult boz_prepare_console_binary(uint8_t **data_out, size_t *size_out, size_t *error_line_out) {
  *data_out = NULL;
  *size_out = 0;
  *error_line_out = 0;

  char *text = NULL;
  size_t text_size = 0;
  BozConsoleTextResult text_result = boz_read_console_text(&text, &text_size);
  if (text_result == BOZ_CONSOLE_TEXT_ERROR) {
    return BOZ_CONSOLE_PREPARE_READ_TEXT;
  }
  if (text_result == BOZ_CONSOLE_TEXT_MISSING) {
    return BOZ_CONSOLE_PREPARE_NO_OVERRIDE;
  }

  uint8_t *original = NULL;
  size_t original_size = 0;
  if (!boz_read_original_console(&original, &original_size)) {
    free(text);
    return BOZ_CONSOLE_PREPARE_READ_BINARY;
  }

  uint8_t *generated = NULL;
  size_t generated_size = 0;
  int result = boz_console_text_to_binary(original, original_size, text, text_size, &generated, &generated_size, error_line_out);
  free(text);
  free(original);
  if (!result) {
    return *error_line_out ? BOZ_CONSOLE_PREPARE_MALFORMED : BOZ_CONSOLE_PREPARE_CONVERT;
  }

  *data_out = generated;
  *size_out = generated_size;
  return BOZ_CONSOLE_PREPARE_OK;
}

static int boz_console_read_database_hook(void *console) {
  uint8_t *generated = NULL;
  size_t generated_size = 0;
  size_t error_line = 0;
  s3e_vita_clear_file_read_overlay();
  switch (boz_prepare_console_binary(&generated, &generated_size, &error_line)) {
  case BOZ_CONSOLE_PREPARE_NO_OVERRIDE:
    return boz_console_serialise_database(console, 1);
  case BOZ_CONSOLE_PREPARE_READ_BINARY:
    fatal_error("Error: could not read console.bin.");
  case BOZ_CONSOLE_PREPARE_READ_TEXT:
    fatal_error("Error: could not read %s.", BOZ_CONSOLE_TEXT_PATH);
  case BOZ_CONSOLE_PREPARE_MALFORMED:
    fatal_error("Error: %s is malformed at line %u.", BOZ_CONSOLE_TEXT_PATH, (unsigned)error_line);
  case BOZ_CONSOLE_PREPARE_CONVERT:
    fatal_error("Error: could not convert %s.", BOZ_CONSOLE_TEXT_PATH);
  case BOZ_CONSOLE_PREPARE_OK:
    break;
  }

  s3e_vita_set_file_read_overlay("console.bin", generated, generated_size);
  int result = boz_console_serialise_database(console, 1);
  s3e_vita_clear_file_read_overlay();
  free(generated);
  return result;
}

void boz_console_config_install_runtime(void) {
  if (boz_console_hook_installed) {
    return;
  }

  uintptr_t slot = s3e_vita_runtime_addr(BOZ_CCONSOLE_READ_VTABLE_SLOT);
  uintptr_t serialise = s3e_vita_runtime_addr(BOZ_CCONSOLE_SERIALISE_DATABASE_ADDR);
  if (!slot || !serialise) {
    return;
  }

  boz_console_serialise_database = (BozCConsoleSerialiseDatabaseFn)(serialise | 1u);
  uint32_t replacement = ((uint32_t)(uintptr_t)boz_console_read_database_hook) | 1u;
  int result = kuKernelCpuUnrestrictedMemcpy((void *)slot, &replacement, sizeof(replacement));
  if (result < 0) {
    return;
  }
  kuKernelFlushCaches((void *)slot, sizeof(replacement));
  boz_console_hook_installed = 1;
}
