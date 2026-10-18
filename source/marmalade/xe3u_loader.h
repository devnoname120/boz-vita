#ifndef MARMALADE_XE3U_LOADER_H
#define MARMALADE_XE3U_LOADER_H

#include <stddef.h>
#include <stdint.h>

#include <psp2/kernel/sysmem.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*MarmaladeXe3uEntry)(void);
typedef uintptr_t (*MarmaladeXe3uResolveImportFn)(const char *symbol, void *user);
typedef void (*MarmaladeXe3uPatchConfigFn)(char *config_text, void *user);

typedef struct {
  const char *rx_memblock_name;
  const char *rw_memblock_name;
  uint32_t load_address;
  uint32_t data_offset;
  uint32_t expected_import_count;
  MarmaladeXe3uResolveImportFn resolve_import;
  MarmaladeXe3uPatchConfigFn patch_config;
  void *user;
} MarmaladeXe3uLoadOptions;

typedef struct {
  uint32_t version;
  uint16_t flags;
  uint16_t arch;
  uint32_t fixup_offset;
  uint32_t fixup_size;
  uint32_t code_offset;
  uint32_t code_file_size;
  uint32_t code_mem_size;
  uint32_t sig_offset;
  uint32_t sig_size;
  uint32_t entry_offset;
  uint32_t config_offset;
  uint32_t config_size;
  uint32_t base_addr;
  uint32_t extra_offset;
} MarmaladeXe3uHeader;

typedef struct {
  MarmaladeXe3uHeader header;
  SceUID memblock;
  SceUID data_memblock;
  uint8_t *load_base;
  uint8_t *data_base;
  size_t load_size;
  size_t data_size;
  uint32_t data_offset;
  char *config_text;
  uint32_t import_count;
  uint32_t internal_relocation_count;
  uint32_t external_fixup_count;
  MarmaladeXe3uEntry entry;
} MarmaladeXe3uModule;

int marmalade_xe3u_load(MarmaladeXe3uModule *module, const char *path, const MarmaladeXe3uLoadOptions *options);
void marmalade_xe3u_unload(MarmaladeXe3uModule *module);

#ifdef __cplusplus
}
#endif

#endif
