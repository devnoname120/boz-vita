#ifndef BOZ_APK_ASSETS_H
#define BOZ_APK_ASSETS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int boz_apk_prepare_data_files(void);
int boz_apk_read_entry(const char *entry_name, uint8_t **data, size_t *size);

#ifdef __cplusplus
}
#endif

#endif
