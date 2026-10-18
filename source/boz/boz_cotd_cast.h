#ifndef BOZ_COTD_CAST_H
#define BOZ_COTD_CAST_H

#ifdef __cplusplus
extern "C" {
#endif

void boz_cotd_cast_reset_config(void);
int boz_cotd_cast_parse_config_entry(const char *key, const char *value_text);
int boz_cotd_original_cast_enabled(void);
void boz_cotd_cast_install_runtime(void);

#ifdef __cplusplus
}
#endif

#endif
