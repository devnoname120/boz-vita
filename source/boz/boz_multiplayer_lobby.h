#ifndef BOZ_MULTIPLAYER_LOBBY_H
#define BOZ_MULTIPLAYER_LOBBY_H

#ifdef __cplusplus
extern "C" {
#endif

void boz_multiplayer_lobby_reset_config(void);
int boz_multiplayer_lobby_parse_config_entry(const char *key, const char *value_text);
void boz_multiplayer_lobby_install_runtime(void);

#ifdef __cplusplus
}
#endif

#endif
