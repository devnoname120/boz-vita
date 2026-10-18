#ifndef S3E_VITA_H
#define S3E_VITA_H

#include "marmalade/s3e_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct S3eVitaPaths {
  const char *data_path;
  const char *game_data_path;
  const char *resource_path;
  const char *apk_assets_path;
  const char *ram_path;
  const char *resource_archive_suffix;
  const char *resource_archive_tmp_suffix;
  const char *loader_archive_suffix;
} S3eVitaPaths;

typedef struct S3eVitaDeviceProfile {
  const char *os;
  const char *device_class;
  const char *arch;
  const char *runtime;
  const char *device_id;
  const char *device_name;
  int screen_width;
  int screen_height;
  int isdevice_screen_bucket;
  int enable_touchpad_extension;
} S3eVitaDeviceProfile;

typedef struct S3eVitaConfigEntry {
  const char *group;
  const char *key;
  const char *value;
} S3eVitaConfigEntry;

typedef struct S3eVitaFileReadEvent {
  const char *source_name;
  void *buffer;
  size_t bytes_read;
  long start_pos;
  int64 file_size;
  uint32 file_id;
} S3eVitaFileReadEvent;

typedef struct S3eVitaHost {
  const S3eVitaPaths *paths;
  const S3eVitaConfigEntry *config_entries;
  size_t config_entry_count;
  const S3eVitaDeviceProfile *(*device_profile)(void);
  void (*load_control_config)(void);
  int (*should_try_user_file_system)(const char *filename);
  int (*is_persistent_file_path)(const char *filename);
  int (*is_disabled_config_hash)(uint32 hash);
  const char *(*hostname_override)(const char *hostname);
  uint16 (*socket_bind_port)(uint16 port);
  void (*after_file_read)(const S3eVitaFileReadEvent *event);
} S3eVitaHost;

void s3e_vita_set_image(void *load_base, uint32 base_addr, uint32 image_size);
uintptr_t s3e_vita_runtime_addr(uint32 original_addr);
uint32 s3e_vita_original_addr_from_runtime(uint32 runtime_addr);
int s3e_vita_read_guest_u32(uintptr_t ptr, uint32 *out);
int s3e_vita_read_guest_i32(uintptr_t ptr, int32 *out);
void s3e_vita_set_file_read_overlay(const char *basename, const void *data, size_t size);
void s3e_vita_clear_file_read_overlay(void);

void s3e_vita_init(const S3eVitaHost *host, const char *embedded_config);
void s3e_vita_shutdown(void);
int s3e_vita_pump(int32 wait_ms);
void s3e_vita_set_gl_mode(int active);
uintptr_t s3e_vita_resolve(const char *symbol);


#ifdef __cplusplus
}
#endif

#endif
