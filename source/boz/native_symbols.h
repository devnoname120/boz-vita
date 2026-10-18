#ifndef BOZ_NATIVE_SYMBOLS_H
#define BOZ_NATIVE_SYMBOLS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uintptr_t boz_native_symbol_lookup(const char *symbol);

#ifdef __cplusplus
}
#endif

#endif
