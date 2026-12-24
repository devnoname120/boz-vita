#include "boz/boz_vertex_program_cache.h"

#include "boz/boz_gl.h"

#include <psp2/gxm.h>

#include <string.h>

/* vitaGL asks the GXM shader patcher for the vertex program on every draw, and
 * the patcher searches every layout it has ever patched for that shader. In
 * Dead Ops new layouts keep appearing as models spawn, so each draw became
 * slower the longer a match lasted (0.07 ms to 0.2 ms per draw in 15 minutes).
 *
 * Those layouts came from a second problem. vitaGL decides that vertex arrays
 * are interleaved by looking at the first two only. Models whose colours are in
 * client memory, next to interleaved data in a buffer or in other client memory,
 * then got a colour "offset" made from an unrelated pointer: a new layout per
 * model, and other vertex data drawn as colour. boz_gl.c hands such arrays over
 * separately.
 *
 * These linker wraps answer repeated requests from a hash table instead. vitaGL
 * never releases a vertex program, so results stay valid until their shader is
 * unregistered. */
#define BOZ_VERTEX_CACHE_ENTRY_COUNT 4096u
#define BOZ_VERTEX_CACHE_BUCKET_COUNT 4096u
#define BOZ_VERTEX_CACHE_MAX_ATTRIBUTES 8u

typedef struct BozVertexProgramKey {
  SceGxmShaderPatcherId program_id;
  uint16_t attribute_count;
  uint16_t stream_count;
  SceGxmVertexAttribute attributes[BOZ_VERTEX_CACHE_MAX_ATTRIBUTES];
  SceGxmVertexStream streams[BOZ_VERTEX_CACHE_MAX_ATTRIBUTES];
} BozVertexProgramKey;

typedef struct BozVertexProgramEntry {
  BozVertexProgramKey key;
  SceGxmVertexProgram *program;
  /* Index + 1 of the next entry in the bucket; 0 ends the chain. */
  uint16_t next;
} BozVertexProgramEntry;

int __real_sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *patcher, SceGxmShaderPatcherId program_id, const SceGxmVertexAttribute *attributes,
                                                  unsigned int attribute_count, const SceGxmVertexStream *streams, unsigned int stream_count,
                                                  SceGxmVertexProgram **vertex_program);
int __real_sceGxmSetVertexStream(SceGxmContext *context, unsigned int stream_index, const void *stream_data);
int __real_sceGxmShaderPatcherForceUnregisterProgram(SceGxmShaderPatcher *patcher, SceGxmShaderPatcherId program_id);

static BozVertexProgramEntry vertex_cache_entries[BOZ_VERTEX_CACHE_ENTRY_COUNT];
static uint16_t vertex_cache_buckets[BOZ_VERTEX_CACHE_BUCKET_COUNT];
static uint32_t vertex_cache_entry_count;
static BozVertexProgramCacheStats vertex_cache_stats;
/* Corrected data for the streams of the draw being submitted. */
static BozVertexStreamFix vertex_stream_fixes[BOZ_VERTEX_CACHE_MAX_ATTRIBUTES];

static void vertex_cache_reset(void) {
  memset(vertex_cache_buckets, 0, sizeof(vertex_cache_buckets));
  vertex_cache_entry_count = 0u;
  ++vertex_cache_stats.resets;
}

static uint32_t vertex_cache_hash(const BozVertexProgramKey *key) {
  uint32_t words[sizeof(*key) / sizeof(uint32_t)];
  memcpy(words, key, sizeof(words));
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0u; i < sizeof(words) / sizeof(words[0]); ++i) {
    hash = (hash ^ words[i]) * 16777619u;
    hash ^= hash >> 15u;
  }
  return hash % BOZ_VERTEX_CACHE_BUCKET_COUNT;
}

int __wrap_sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *patcher, SceGxmShaderPatcherId program_id, const SceGxmVertexAttribute *attributes,
                                                  unsigned int attribute_count, const SceGxmVertexStream *streams, unsigned int stream_count,
                                                  SceGxmVertexProgram **vertex_program) {
  memset(vertex_stream_fixes, 0, sizeof(vertex_stream_fixes));
  if (attribute_count > BOZ_VERTEX_CACHE_MAX_ATTRIBUTES || stream_count > BOZ_VERTEX_CACHE_MAX_ATTRIBUTES) {
    return __real_sceGxmShaderPatcherCreateVertexProgram(patcher, program_id, attributes, attribute_count, streams, stream_count, vertex_program);
  }

  /* Unused slots stay zero, so whole keys can be hashed and compared. */
  BozVertexProgramKey key;
  memset(&key, 0, sizeof(key));
  key.program_id = program_id;
  key.attribute_count = (uint16_t)attribute_count;
  key.stream_count = (uint16_t)stream_count;
  if (attribute_count) {
    memcpy(key.attributes, attributes, attribute_count * sizeof(*attributes));
  }
  if (stream_count) {
    memcpy(key.streams, streams, stream_count * sizeof(*streams));
  }

  ++vertex_cache_stats.lookups;
  if (attribute_count == stream_count) {
    int detached = boz_gl_separate_detached_attributes(key.attributes, key.streams, attribute_count, vertex_stream_fixes);
    if (detached < 0) {
      ++vertex_cache_stats.unresolved;
    } else {
      vertex_cache_stats.detached += (uint32_t)detached;
    }
  }

  uint32_t bucket = vertex_cache_hash(&key);
  for (uint32_t index = vertex_cache_buckets[bucket]; index; index = vertex_cache_entries[index - 1u].next) {
    const BozVertexProgramEntry *entry = &vertex_cache_entries[index - 1u];
    if (memcmp(&entry->key, &key, sizeof(key)) == 0) {
      *vertex_program = entry->program;
      return 0;
    }
  }

  ++vertex_cache_stats.misses;
  int result = __real_sceGxmShaderPatcherCreateVertexProgram(patcher, program_id, key.attributes, attribute_count, key.streams, stream_count, vertex_program);
  if (result < 0) {
    return result;
  }
  if (vertex_cache_entry_count == BOZ_VERTEX_CACHE_ENTRY_COUNT) {
    /* Layouts still in use come back through one slow lookup each. */
    vertex_cache_reset();
  }
  BozVertexProgramEntry *entry = &vertex_cache_entries[vertex_cache_entry_count++];
  entry->key = key;
  entry->program = *vertex_program;
  entry->next = vertex_cache_buckets[bucket];
  vertex_cache_buckets[bucket] = (uint16_t)vertex_cache_entry_count;
  return result;
}

int __wrap_sceGxmSetVertexStream(SceGxmContext *context, unsigned int stream_index, const void *stream_data) {
  if (stream_index < BOZ_VERTEX_CACHE_MAX_ATTRIBUTES && boz_gl_is_drawing()) {
    const BozVertexStreamFix *fix = &vertex_stream_fixes[stream_index];
    stream_data = fix->data ? fix->data : (const uint8_t *)stream_data + fix->shift;
  }
  return __real_sceGxmSetVertexStream(context, stream_index, stream_data);
}

int __wrap_sceGxmShaderPatcherForceUnregisterProgram(SceGxmShaderPatcher *patcher, SceGxmShaderPatcherId program_id) {
  /* Frees the shader's vertex programs, and its ID may be handed out again. */
  vertex_cache_reset();
  return __real_sceGxmShaderPatcherForceUnregisterProgram(patcher, program_id);
}

BozVertexProgramCacheStats boz_vertex_program_cache_take_stats(void) {
  BozVertexProgramCacheStats stats = vertex_cache_stats;
  memset(&vertex_cache_stats, 0, sizeof(vertex_cache_stats));
  return stats;
}
