#ifndef BOZ_CHEATS_H
#define BOZ_CHEATS_H

#ifdef __cplusplus
extern "C" {
#endif

void boz_cheats_install_runtime(void);
void boz_cheats_reset_config(void);
int boz_cheats_parse_config_entry(const char *key, const char *value_text);
void boz_cheats_on_player_controller_ready(void *controller);

#ifdef __cplusplus
}
#endif

#endif
