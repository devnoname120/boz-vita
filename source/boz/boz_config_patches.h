#ifndef BOZ_CONFIG_PATCHES_H
#define BOZ_CONFIG_PATCHES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void boz_config_patches_apply_embedded(char *config_text, void *user);
int boz_config_patches_is_disabled_hash(uint32_t hash);

#ifdef __cplusplus
}
#endif

#endif
