#ifndef BOZ_MULTIPLAYER_TRACE_H
#define BOZ_MULTIPLAYER_TRACE_H

#include <stdint.h>

/* Diagnostic builds only (-DBOZ_MULTIPLAYER_TRACE=ON). Peer datagrams are
 * recorded with their contents, server connections with sizes only. */
#ifdef BOZ_MULTIPLAYER_TRACE
void boz_multiplayer_trace(const char *format, ...) __attribute__((format(printf, 1, 2)));
void boz_multiplayer_trace_bytes(const char *label, const void *data, uint32_t size);
/* Addresses and ports are in network byte order. */
void boz_multiplayer_trace_datagram(const char *label, uint32_t addr, uint16_t port, const void *data, int size, int result);
void boz_multiplayer_trace_flush(void);
#else
#define boz_multiplayer_trace(...) ((void)0)
#define boz_multiplayer_trace_bytes(label, data, size) ((void)0)
#define boz_multiplayer_trace_datagram(label, addr, port, data, size, result) ((void)0)
#define boz_multiplayer_trace_flush() ((void)0)
#endif

#endif
