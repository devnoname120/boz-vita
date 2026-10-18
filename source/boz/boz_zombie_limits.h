#ifndef BOZ_ZOMBIE_LIMITS_H
#define BOZ_ZOMBIE_LIMITS_H

#ifdef __cplusplus
extern "C" {
#endif

void boz_zombie_limits_reset_config(void);
int boz_zombie_limits_parse_config_entry(const char *key, const char *value_text);
void boz_zombie_limits_install_runtime(void);

#ifdef __cplusplus
}
#endif

#endif
