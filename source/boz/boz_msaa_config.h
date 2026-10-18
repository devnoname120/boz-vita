#ifndef BOZ_MSAA_CONFIG_H
#define BOZ_MSAA_CONFIG_H

#include <psp2/gxm.h>

#ifdef __cplusplus
extern "C" {
#endif

void boz_msaa_config_reset_config(void);
int boz_msaa_config_value_is_valid(const char *value_text);
int boz_msaa_config_parse_config_entry(const char *key, const char *value_text);
SceGxmMultisampleMode boz_msaa_config_get_mode(void);

#ifdef __cplusplus
}
#endif

#endif
