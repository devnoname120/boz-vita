#ifndef BOZ_IMPORTS_H
#define BOZ_IMPORTS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  const char *symbol;
  const char *subsystem;
} BozImportManifestEntry;

extern const BozImportManifestEntry boz_import_manifest[];
extern const size_t boz_import_manifest_count;

uintptr_t boz_resolve_import(const char *symbol);
int boz_validate_import_manifest(void);
const char *boz_import_subsystem(const char *symbol);

#ifdef __cplusplus
}
#endif

#endif
