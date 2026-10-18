#ifndef BOZ_CAMERA_CONFIG_H
#define BOZ_CAMERA_CONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

void boz_camera_config_reset_config(void);
int boz_camera_config_parse_config_entry(const char *key, const char *value_text);
void boz_camera_config_install_runtime(void);

#ifdef __cplusplus
}
#endif

#endif
