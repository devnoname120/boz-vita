#ifndef BOZ_GAMMA_CONFIG_H
#define BOZ_GAMMA_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

void boz_gamma_config_reset_config(void);
int boz_gamma_config_parse_config_entry(const char *key, const char *value_text);
void boz_gamma_config_install_runtime(void);

#ifdef __cplusplus
}
#endif

#endif
