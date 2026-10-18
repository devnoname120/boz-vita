#include "boz/boz_imports.h"

#include "boz/boz_gl.h"
#include "boz/native_symbols.h"
#include "marmalade/s3e_vita.h"

#include <string.h>

const BozImportManifestEntry boz_import_manifest[] = {
#include "boz_import_manifest.inc"
};

const size_t boz_import_manifest_count = sizeof(boz_import_manifest) / sizeof(boz_import_manifest[0]);

const char *boz_import_subsystem(const char *symbol) {
  for (size_t i = 0; i < boz_import_manifest_count; i++) {
    if (strcmp(symbol, boz_import_manifest[i].symbol) == 0) {
      return boz_import_manifest[i].subsystem;
    }
  }

  return NULL;
}

uintptr_t boz_resolve_import(const char *symbol) {
  const char *subsystem = boz_import_subsystem(symbol);
  if (!subsystem) {
    return 0;
  }

  if (strcmp(subsystem, "s3e") == 0) {
    return s3e_vita_resolve(symbol);
  }

  if (strcmp(subsystem, "gl") == 0) {
    return boz_gl_resolve(symbol);
  }

  if (strcmp(subsystem, "egl") == 0) {
    uintptr_t direct = boz_native_symbol_lookup(symbol);
    if (direct) {
      return direct;
    }
    return 0;
  }

  return 0;
}

int boz_validate_import_manifest(void) {
  int unresolved = 0;

  for (size_t i = 0; i < boz_import_manifest_count; i++) {
    uintptr_t resolved = boz_resolve_import(boz_import_manifest[i].symbol);
    if (!resolved) {
      unresolved++;
    }
  }

  return unresolved == 0 ? 0 : -1;
}
