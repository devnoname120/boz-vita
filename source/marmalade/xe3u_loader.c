#include "marmalade/xe3u_loader.h"

#include "marmalade/lzma/LzmaDec.h"
#include "utils/utils.h"

#include <kubridge.h>

#include <psp2/kernel/clib.h>

#include <stdlib.h>
#include <string.h>

#define XE3U_HEADER_SIZE 0x4c
#define XE3U_MAGIC 0x55334558u
#define MARMALADE_ALIGN_UP(value, alignment) (((value) + ((alignment) - 1u)) & ~((alignment) - 1u))

#ifndef SCE_KERNEL_MEMBLOCK_TYPE_USER_RX
#define SCE_KERNEL_MEMBLOCK_TYPE_USER_RX (0x0C20D050)
#endif

#ifndef SCE_KERNEL_MEMBLOCK_TYPE_USER_RW
#define SCE_KERNEL_MEMBLOCK_TYPE_USER_RW (0x0C20D060)
#endif

static uint16_t read_le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t read_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static void write_le32(uint8_t *p, uint32_t value) {
  p[0] = (uint8_t)(value & 0xff);
  p[1] = (uint8_t)((value >> 8) & 0xff);
  p[2] = (uint8_t)((value >> 16) & 0xff);
  p[3] = (uint8_t)((value >> 24) & 0xff);
}

static int write_mapped_le32(uint8_t *p, uint32_t value) {
  uint8_t encoded[sizeof(uint32_t)];
  write_le32(encoded, value);
  int result = kuKernelCpuUnrestrictedMemcpy(p, encoded, sizeof(encoded));
  if (result < 0) {
    return -1;
  }
  return 0;
}

static int zero_mapped_memory(uint8_t *dst, size_t size) {
  uint8_t zeros[0x4000];
  sceClibMemset(zeros, 0, sizeof(zeros));

  size_t offset = 0;
  while (offset < size) {
    size_t chunk = size - offset;
    if (chunk > sizeof(zeros)) {
      chunk = sizeof(zeros);
    }

    int result = kuKernelCpuUnrestrictedMemcpy(dst + offset, zeros, (SceSize)chunk);
    if (result < 0) {
      return -1;
    }
    offset += chunk;
  }

  return 0;
}

static int copy_mapped_memory(uint8_t *dst, const uint8_t *src, size_t size) {
  int result = kuKernelCpuUnrestrictedMemcpy(dst, src, (SceSize)size);
  if (result < 0) {
    return -1;
  }
  return 0;
}

static int parse_header(MarmaladeXe3uHeader *header, const uint8_t *data, size_t size) {
  if (size < XE3U_HEADER_SIZE || read_le32(data) != XE3U_MAGIC) {
    return -1;
  }

  header->version = read_le32(data + 0x04);
  header->flags = read_le16(data + 0x08);
  header->arch = read_le16(data + 0x0a);
  header->fixup_offset = read_le32(data + 0x0c);
  header->fixup_size = read_le32(data + 0x10);
  header->code_offset = read_le32(data + 0x14);
  header->code_file_size = read_le32(data + 0x18);
  header->code_mem_size = read_le32(data + 0x1c);
  header->sig_offset = read_le32(data + 0x20);
  header->sig_size = read_le32(data + 0x24);
  header->entry_offset = read_le32(data + 0x28);
  header->config_offset = read_le32(data + 0x2c);
  header->config_size = read_le32(data + 0x30);
  header->base_addr = read_le32(data + 0x34);
  header->extra_offset = read_le32(data + 0x38);

  if ((uint64_t)header->fixup_offset + header->fixup_size > size || (uint64_t)header->code_offset + header->code_file_size > size ||
      header->code_file_size > header->code_mem_size || (uint64_t)header->config_offset + header->config_size > size ||
      header->entry_offset >= header->code_mem_size) {
    return -1;
  }

  return 0;
}

static int looks_like_lzma_alone(const uint8_t *data, size_t size) {
  if (size < 13) {
    return 0;
  }

  return data[0] == 0x5d && data[1] == 0x00 && data[2] == 0x00 && data[3] == 0x01 && data[4] == 0x00;
}

static void *lzma_alloc(ISzAllocPtr alloc, size_t size) {
  (void)alloc;
  return malloc(size);
}

static void lzma_free(ISzAllocPtr alloc, void *address) {
  (void)alloc;
  free(address);
}

static int decompress_lzma_alone(uint8_t *compressed, size_t compressed_size, uint8_t **out, size_t *out_size) {
  if (!looks_like_lzma_alone(compressed, compressed_size)) {
    return -1;
  }

  uint64_t unpacked_size = 0;
  for (unsigned i = 0; i < 8; i++) {
    unpacked_size |= (uint64_t)compressed[5 + i] << (i * 8);
  }
  if (unpacked_size == UINT64_MAX || unpacked_size == 0 || unpacked_size > SIZE_MAX) {
    return -1;
  }

  uint8_t *decompressed = malloc((size_t)unpacked_size);
  if (!decompressed) {
    return -1;
  }

  SizeT dest_len = (SizeT)unpacked_size;
  SizeT src_len = (SizeT)(compressed_size - 13);
  ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
  ISzAlloc alloc = {lzma_alloc, lzma_free};
  SRes result = LzmaDecode(decompressed, &dest_len, compressed + 13, &src_len, compressed, LZMA_PROPS_SIZE, LZMA_FINISH_ANY, &status, &alloc);
  if (result != SZ_OK || dest_len != (SizeT)unpacked_size || read_le32(decompressed) != XE3U_MAGIC) {
    free(decompressed);
    return -1;
  }

  *out = decompressed;
  *out_size = (size_t)dest_len;
  return 0;
}

static SceUID alloc_fixed_memblock(const char *name, SceKernelMemBlockType type, size_t size, SceUInt32 address) {
  SceKernelAllocMemBlockKernelOpt opt;
  sceClibMemset(&opt, 0, sizeof(opt));
  opt.size = sizeof(SceKernelAllocMemBlockKernelOpt);
  opt.attr = 0x1;
  opt.field_C = address;

  SceUID memblock = kuKernelAllocMemBlock(name, type, size, &opt);
  if (memblock >= 0) {
    return memblock;
  }

  return memblock;
}

static uint8_t *module_pointer_for_offset(MarmaladeXe3uModule *module, uint32_t offset, size_t width) {
  if ((uint64_t)offset + width > module->header.code_mem_size) {
    return NULL;
  }

  if (offset < module->data_offset) {
    if ((uint64_t)offset + width > module->data_offset) {
      return NULL;
    }
    return module->load_base + offset;
  }

  return module->data_base + (offset - module->data_offset);
}

static int load_or_decompress(const char *path, uint8_t **out, size_t *out_size) {
  uint8_t *data = NULL;
  size_t size = 0;

  if (!file_load(path, &data, &size)) {
    return -1;
  }

  if (size >= 4 && read_le32(data) == XE3U_MAGIC) {
    *out = data;
    *out_size = size;
    return 0;
  }

  if (looks_like_lzma_alone(data, size)) {
    if (decompress_lzma_alone(data, size, out, out_size) == 0) {
      free(data);
      return 0;
    }
    free(data);
    return -1;
  }

  free(data);
  return -1;
}

static const char *symbol_at(const uint8_t *symbols, uint32_t count, uint32_t index) {
  const char *cursor = (const char *)symbols;

  for (uint32_t i = 0; i < count; i++) {
    if (i == index) {
      return cursor;
    }
    cursor += strlen(cursor) + 1;
  }

  return NULL;
}

static int apply_fixups(MarmaladeXe3uModule *module, const uint8_t *data, const MarmaladeXe3uLoadOptions *options) {
  const uint8_t *fixups = data + module->header.fixup_offset;
  const uint8_t *fixups_end = fixups + module->header.fixup_size;
  const uint8_t *symbols = NULL;
  uint32_t symbol_count = 0;
  intptr_t delta = (intptr_t)module->load_base - (intptr_t)module->header.base_addr;

  while (fixups < fixups_end) {
    if (fixups_end - fixups < 8) {
      return -1;
    }

    uint32_t section_type = read_le32(fixups);
    uint32_t section_size = read_le32(fixups + 4);
    if (section_size < 8 || fixups + section_size > fixups_end) {
      return -1;
    }

    const uint8_t *payload = fixups + 8;
    const uint8_t *payload_end = fixups + section_size;

    switch (section_type) {
    case 0: {
      if (payload_end - payload < 2) {
        return -1;
      }
      symbol_count = read_le16(payload);
      symbols = payload + 2;
      module->import_count = symbol_count;
      break;
    }
    case 1: {
      if (payload_end - payload < 4) {
        return -1;
      }
      uint32_t count = read_le32(payload);
      const uint8_t *relocs = payload + 4;
      if ((size_t)(payload_end - relocs) < count * sizeof(uint32_t)) {
        return -1;
      }

      for (uint32_t i = 0; i < count; i++) {
        uint32_t offset = read_le32(relocs + i * 4);
        uint8_t *slot = module_pointer_for_offset(module, offset, sizeof(uint32_t));
        if (!slot) {
          return -1;
        }
        if (write_mapped_le32(slot, (uint32_t)(read_le32(slot) + delta)) < 0) {
          return -1;
        }
      }
      module->internal_relocation_count = count;
      break;
    }
    case 2:
    case 3:
      break;
    case 4: {
      if (!symbols || payload_end - payload < 4) {
        return -1;
      }
      uint32_t count = read_le32(payload);
      const uint8_t *records = payload + 4;
      if ((size_t)(payload_end - records) < count * 6) {
        return -1;
      }

      for (uint32_t i = 0; i < count; i++) {
        uint32_t offset = ((uint32_t)read_le16(records + i * 6) << 16) | read_le16(records + i * 6 + 2);
        uint32_t symbol_index = read_le16(records + i * 6 + 4);
        const char *symbol = symbol_at(symbols, symbol_count, symbol_index);
        uint8_t *slot = module_pointer_for_offset(module, offset, sizeof(uint32_t));
        if (!symbol || !slot) {
          return -1;
        }

        uintptr_t resolved = options->resolve_import(symbol, options->user);
        if (!resolved) {
          return -1;
        }
        if (write_mapped_le32(slot, (uint32_t)resolved) < 0) {
          return -1;
        }
      }
      module->external_fixup_count = count;
      break;
    }
    default:
      return -1;
    }

    fixups += section_size;
  }

  if (options->expected_import_count && module->import_count != options->expected_import_count) {
    return -1;
  }

  return 0;
}

int marmalade_xe3u_load(MarmaladeXe3uModule *module, const char *path, const MarmaladeXe3uLoadOptions *options) {
  uint8_t *file_data = NULL;
  size_t file_size = 0;

  if (!module || !path || !options || !options->resolve_import || !options->load_address || !options->data_offset) {
    return -1;
  }

  const char *rx_memblock_name = options->rx_memblock_name ?: "marmalade_xe3u_rx";
  const char *rw_memblock_name = options->rw_memblock_name ?: "marmalade_xe3u_rw";

  sceClibMemset(module, 0, sizeof(*module));
  module->memblock = -1;
  module->data_memblock = -1;
  module->data_offset = options->data_offset;

  if (load_or_decompress(path, &file_data, &file_size) < 0) {
    return -1;
  }

  if (parse_header(&module->header, file_data, file_size) < 0) {
    free(file_data);
    return -1;
  }

  if (module->header.code_file_size < module->data_offset || module->header.code_mem_size <= module->data_offset) {
    free(file_data);
    return -1;
  }

  module->load_size = MARMALADE_ALIGN_UP(module->data_offset, 0x1000);
  module->data_size = MARMALADE_ALIGN_UP(module->header.code_mem_size - module->data_offset, 0x1000);
  module->memblock = alloc_fixed_memblock(rx_memblock_name, SCE_KERNEL_MEMBLOCK_TYPE_USER_RX, module->load_size, options->load_address);
  if (module->memblock < 0 || sceKernelGetMemBlockBase(module->memblock, (void **)&module->load_base) < 0 || !module->load_base) {
    free(file_data);
    return -1;
  }

  module->data_memblock =
      alloc_fixed_memblock(rw_memblock_name, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, module->data_size, options->load_address + module->data_offset);
  int data_base_result = module->data_memblock >= 0 ? sceKernelGetMemBlockBase(module->data_memblock, (void **)&module->data_base) : module->data_memblock;
  if (module->data_memblock < 0 || data_base_result < 0 || !module->data_base) {
    marmalade_xe3u_unload(module);
    free(file_data);
    return -1;
  }
  if (module->data_base != module->load_base + module->data_offset) {
    marmalade_xe3u_unload(module);
    free(file_data);
    return -1;
  }

  if (zero_mapped_memory(module->load_base, module->load_size) < 0 ||
      copy_mapped_memory(module->load_base, file_data + module->header.code_offset, module->data_offset) < 0) {
    marmalade_xe3u_unload(module);
    free(file_data);
    return -1;
  }
  sceClibMemset(module->data_base, 0, module->data_size);
  sceClibMemcpy(module->data_base, file_data + module->header.code_offset + module->data_offset, module->header.code_file_size - module->data_offset);

  module->config_text = malloc(module->header.config_size + 1);
  if (!module->config_text) {
    marmalade_xe3u_unload(module);
    free(file_data);
    return -1;
  }
  sceClibMemcpy(module->config_text, file_data + module->header.config_offset, module->header.config_size);
  module->config_text[module->header.config_size] = '\0';
  if (options->patch_config) {
    options->patch_config(module->config_text, options->user);
  }

  if (apply_fixups(module, file_data, options) < 0) {
    marmalade_xe3u_unload(module);
    free(file_data);
    return -1;
  }

  kuKernelFlushCaches(module->load_base, module->load_size);
  module->entry = (MarmaladeXe3uEntry)(module->load_base + module->header.entry_offset);

  free(file_data);
  return 0;
}

void marmalade_xe3u_unload(MarmaladeXe3uModule *module) {
  if (!module) {
    return;
  }

  if (module->config_text) {
    free(module->config_text);
  }

  if (module->memblock >= 0) {
    sceKernelFreeMemBlock(module->memblock);
  }

  if (module->data_memblock >= 0) {
    sceKernelFreeMemBlock(module->data_memblock);
  }

  sceClibMemset(module, 0, sizeof(*module));
  module->memblock = -1;
  module->data_memblock = -1;
}
