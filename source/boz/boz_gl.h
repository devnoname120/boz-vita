#ifndef BOZ_GL_H
#define BOZ_GL_H

#include <stdint.h>
#include <vitaGL.h>

#ifdef __cplusplus
extern "C" {
#endif

uintptr_t boz_gl_resolve(const char *symbol);
void boz_glGenerateMipmap(GLenum target);

/* True while one of the game's draw calls is inside vitaGL. */
int boz_gl_is_drawing(void);

/* Correction for one vertex stream of the current draw. */
typedef struct BozVertexStreamFix {
  /* Replaces the stream's data when set. */
  const void *data;
  /* Otherwise added to it. */
  uintptr_t shift;
} BozVertexStreamFix;

/* Finds attributes that vitaGL addressed relative to the first array although
 * their data is elsewhere or out of a layout offset's reach. Resets their offset
 * and fills in the matching fix. Returns how many, or -1 if the arrays behind
 * the layout could not be identified. */
int boz_gl_separate_detached_attributes(SceGxmVertexAttribute *attributes, const SceGxmVertexStream *streams, uint32_t count,
                                        BozVertexStreamFix *fixes);

#ifdef BOZ_DEAD_OPS_PROFILE
typedef struct BozGlProfileCounters {
  uint32_t buffers;
  uint32_t draws;
  uint32_t vertices;
  uint32_t buffer_uploads;
  uint32_t buffer_bytes;
  uint32_t texture_uploads;
} BozGlProfileCounters;

/* Returns the totals since the previous call. */
BozGlProfileCounters boz_gl_profile_take_counters(void);
#endif

#ifdef __cplusplus
}
#endif

#endif
