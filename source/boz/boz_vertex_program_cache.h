#ifndef BOZ_VERTEX_PROGRAM_CACHE_H
#define BOZ_VERTEX_PROGRAM_CACHE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BozVertexProgramCacheStats {
  uint32_t lookups;
  uint32_t misses;
  uint32_t resets;
  /* Attributes that vitaGL wrongly placed inside an interleaved array. */
  uint32_t detached;
  /* Layouts whose arrays could not be identified; left untouched. */
  uint32_t unresolved;
} BozVertexProgramCacheStats;

/* Totals since the previous call. */
BozVertexProgramCacheStats boz_vertex_program_cache_take_stats(void);

#ifdef __cplusplus
}
#endif

#endif
