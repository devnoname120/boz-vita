#ifndef BOZ_MULTIPLAYER_CROSSPLAY_H
#define BOZ_MULTIPLAYER_CROSSPLAY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void boz_multiplayer_crossplay_reset_config(void);
int boz_multiplayer_crossplay_parse_config_entry(const char *key, const char *value_text);
void boz_multiplayer_crossplay_install_runtime(void);

/* Returns 1 when the datagram was taken over by the search for an iOS host. */
int boz_multiplayer_crossplay_redirect_probe(int fd, const void *data, uint32_t size, uint32_t addr_be, uint16_t port_be);
void boz_multiplayer_crossplay_poll_host_search(int fd);

#ifdef __cplusplus
}
#endif

#endif
