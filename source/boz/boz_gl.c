#include "boz/boz_gl.h"

#include "boz/native_symbols.h"
#include "utils/dialog.h"
#include "utils/utils.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vitaGL.h>

#ifndef GL_CG_VERTEX_SHADER_EXT
#define GL_CG_VERTEX_SHADER_EXT 0x890E
#endif
#ifndef GL_CG_FRAGMENT_SHADER_EXT
#define GL_CG_FRAGMENT_SHADER_EXT 0x890F
#endif
#ifndef GL_GENERATE_MIPMAP
#define GL_GENERATE_MIPMAP 0x8191
#endif
#ifndef GL_RGB_SCALE
#define GL_RGB_SCALE 0x8573
#endif
#ifndef GL_ALPHA_SCALE
#define GL_ALPHA_SCALE 0x0D1C
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_DITHER
#define GL_DITHER 0x0BD0
#endif
#ifndef GL_FIXED
#define GL_FIXED 0x140C
#endif
#ifndef GL_PACK_ALIGNMENT
#define GL_PACK_ALIGNMENT 0x0D05
#endif
#ifndef GL_SAMPLE_ALPHA_TO_COVERAGE
#define GL_SAMPLE_ALPHA_TO_COVERAGE 0x809E
#endif
#ifndef GL_SAMPLE_COVERAGE
#define GL_SAMPLE_COVERAGE 0x80A0
#endif
#ifndef GL_UNSIGNED_BYTE
#define GL_UNSIGNED_BYTE 0x1401
#endif
#ifndef GL_UNSIGNED_SHORT
#define GL_UNSIGNED_SHORT 0x1403
#endif
#ifndef GL_UNSIGNED_INT
#define GL_UNSIGNED_INT 0x1405
#endif
#ifndef GL_UNPACK_ALIGNMENT
#define GL_UNPACK_ALIGNMENT 0x0CF5
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER_BINDING
#define GL_ELEMENT_ARRAY_BUFFER_BINDING 0x8895
#endif
#ifndef GL_GENERATE_MIPMAP_HINT
#define GL_GENERATE_MIPMAP_HINT 0x8192
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#endif
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER 0x8B31
#endif

#define BOZ_MAX_TEXTURE_COORD_UNITS 8
#define BOZ_MAX_VERTEX_ATTRIBS 16
typedef struct BozClientPointerState {
  GLint size;
  GLenum type;
  GLsizei stride;
  const GLvoid *pointer;
  GLuint array_buffer;
  int valid;
  int enabled;
} BozClientPointerState;

typedef struct BozShaderAttribState {
  GLint size;
  GLenum type;
  GLboolean normalized;
  GLsizei stride;
  const GLvoid *pointer;
  GLuint array_buffer;
  int valid;
  int enabled;
  GLfloat *converted;
  size_t converted_capacity;
} BozShaderAttribState;

typedef struct BozBufferShadow {
  GLuint id;
  unsigned char *data;
  size_t size;
} BozBufferShadow;

static GLuint boz_bound_array_buffer = 0;
static GLuint boz_bound_element_array_buffer = 0;
static GLuint boz_physical_element_array_buffer = 0;
static GLenum boz_client_active_texture = GL_TEXTURE0;
static BozClientPointerState boz_vertex_pointer = {0};
static BozClientPointerState boz_color_pointer = {0};
static BozClientPointerState boz_normal_pointer = {0};
static BozClientPointerState boz_texcoord_pointer[BOZ_MAX_TEXTURE_COORD_UNITS] = {{0}};
static BozShaderAttribState boz_shader_attribs[BOZ_MAX_VERTEX_ATTRIBS] = {{0}};
static uint32_t boz_enabled_fixed_attrib_mask = 0;
static BozBufferShadow *boz_buffer_shadows = NULL;
static size_t boz_buffer_shadow_count = 0;
static size_t boz_buffer_shadow_capacity = 0;

#ifdef BOZ_DEAD_OPS_PROFILE
static BozGlProfileCounters boz_gl_profile_counters;

BozGlProfileCounters boz_gl_profile_take_counters(void) {
  BozGlProfileCounters counters = boz_gl_profile_counters;
  counters.buffers = (uint32_t)boz_buffer_shadow_count;
  memset(&boz_gl_profile_counters, 0, sizeof(boz_gl_profile_counters));
  return counters;
}

#define BOZ_GL_PROFILE_ADD(field, amount) (boz_gl_profile_counters.field += (uint32_t)(amount))
#else
#define BOZ_GL_PROFILE_ADD(field, amount) ((void)0)
#endif

static BozBufferShadow *boz_find_buffer_shadow(GLuint id) {
  for (size_t i = 0; i < boz_buffer_shadow_count; i++) {
    if (boz_buffer_shadows[i].id == id) {
      return &boz_buffer_shadows[i];
    }
  }
  return NULL;
}

static BozBufferShadow *boz_get_buffer_shadow(GLuint id) {
  BozBufferShadow *shadow = boz_find_buffer_shadow(id);
  if (shadow || !id) {
    return shadow;
  }
  if (boz_buffer_shadow_count == boz_buffer_shadow_capacity) {
    size_t capacity = boz_buffer_shadow_capacity ? boz_buffer_shadow_capacity * 2 : 32;
    if (capacity < boz_buffer_shadow_capacity || capacity > SIZE_MAX / sizeof(*boz_buffer_shadows)) {
      return NULL;
    }
    BozBufferShadow *shadows = realloc(boz_buffer_shadows, capacity * sizeof(*shadows));
    if (!shadows) {
      return NULL;
    }
    boz_buffer_shadows = shadows;
    boz_buffer_shadow_capacity = capacity;
  }
  shadow = &boz_buffer_shadows[boz_buffer_shadow_count++];
  memset(shadow, 0, sizeof(*shadow));
  shadow->id = id;
  return shadow;
}

static void boz_replace_buffer_shadow(GLuint id, GLsizeiptr size, const GLvoid *data) {
  BozBufferShadow *shadow = boz_get_buffer_shadow(id);
  if (!shadow) {
    return;
  }
  if (size == 0) {
    free(shadow->data);
    shadow->data = NULL;
    shadow->size = 0;
    return;
  }
  unsigned char *replacement = realloc(shadow->data, (size_t)size);
  if (!replacement) {
    free(shadow->data);
    shadow->data = NULL;
    shadow->size = 0;
    return;
  }
  shadow->data = replacement;
  shadow->size = (size_t)size;
  if (data) {
    memcpy(shadow->data, data, shadow->size);
  } else {
    memset(shadow->data, 0, shadow->size);
  }
}

static void boz_update_buffer_shadow(GLuint id, GLintptr offset, GLsizeiptr size, const GLvoid *data) {
  BozBufferShadow *shadow = boz_find_buffer_shadow(id);
  if (!shadow || !data || offset < 0 || (size_t)offset > shadow->size || (size_t)size > shadow->size - (size_t)offset) {
    return;
  }
  memcpy(shadow->data + (size_t)offset, data, (size_t)size);
}

static void boz_delete_buffer_shadow(GLuint id) {
  for (size_t i = 0; i < boz_buffer_shadow_count; i++) {
    if (boz_buffer_shadows[i].id != id) {
      continue;
    }
    free(boz_buffer_shadows[i].data);
    boz_buffer_shadow_count--;
    boz_buffer_shadows[i] = boz_buffer_shadows[boz_buffer_shadow_count];
    return;
  }
}

static const unsigned char *boz_buffer_shadow_data(GLuint id, size_t *size) {
  BozBufferShadow *shadow = boz_find_buffer_shadow(id);
  if (!shadow) {
    *size = 0;
    return NULL;
  }
  *size = shadow->size;
  return shadow->data;
}

static int boz_client_texture_index(GLenum texture) {
  if (texture < GL_TEXTURE0) {
    return 0;
  }
  unsigned index = (unsigned)(texture - GL_TEXTURE0);
  if (index >= BOZ_MAX_TEXTURE_COORD_UNITS) {
    return BOZ_MAX_TEXTURE_COORD_UNITS - 1;
  }
  return (int)index;
}

static BozClientPointerState *boz_active_texcoord_pointer(void) { return &boz_texcoord_pointer[boz_client_texture_index(boz_client_active_texture)]; }

static void boz_store_client_pointer(BozClientPointerState *state, GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
  state->size = size;
  state->type = type;
  state->stride = stride;
  state->pointer = pointer;
  state->array_buffer = boz_bound_array_buffer;
  state->valid = 1;
}

static void boz_store_shader_attrib_state(BozShaderAttribState *state, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid *pointer) {
  unsigned index = (unsigned)(state - boz_shader_attribs);
  state->size = size;
  state->type = type;
  state->normalized = normalized;
  state->stride = stride;
  state->pointer = pointer;
  state->array_buffer = boz_bound_array_buffer;
  state->valid = 1;
  if (state->enabled && type == GL_FIXED) {
    boz_enabled_fixed_attrib_mask |= 1u << index;
  } else {
    boz_enabled_fixed_attrib_mask &= ~(1u << index);
  }
}

static size_t boz_gl_index_size(GLenum type) {
  switch (type) {
  case GL_UNSIGNED_BYTE:
    return sizeof(GLubyte);
  case GL_UNSIGNED_SHORT:
    return sizeof(GLushort);
  case GL_UNSIGNED_INT:
    return sizeof(GLuint);
  default:
    return 0;
  }
}

static const unsigned char *boz_shader_attrib_source(const BozShaderAttribState *state, size_t required_vertices, size_t src_stride) {
  if (!state->array_buffer) {
    return (const unsigned char *)state->pointer;
  }

  size_t buffer_size = 0;
  const unsigned char *buffer_data = boz_buffer_shadow_data(state->array_buffer, &buffer_size);
  if (!buffer_data || buffer_size == 0) {
    return NULL;
  }

  uintptr_t offset = (uintptr_t)state->pointer;
  if (offset > buffer_size) {
    return NULL;
  }
  if (required_vertices > 0) {
    size_t component_bytes = (size_t)state->size * sizeof(GLfixed);
    size_t last_vertex_offset = (required_vertices - 1) * src_stride;
    size_t bytes_needed = last_vertex_offset + component_bytes;
    if (last_vertex_offset / src_stride != required_vertices - 1 || bytes_needed < last_vertex_offset ||
        bytes_needed > buffer_size - (size_t)offset) {
      return NULL;
    }
  }

  return buffer_data + offset;
}

static int boz_ensure_shader_attrib_capacity(BozShaderAttribState *state, size_t floats_needed) {
  if (floats_needed <= state->converted_capacity) {
    return 1;
  }
  if (floats_needed > SIZE_MAX / sizeof(*state->converted)) {
    return 0;
  }

  GLfloat *new_converted = (GLfloat *)realloc(state->converted, floats_needed * sizeof(*new_converted));
  if (!new_converted) {
    return 0;
  }

  state->converted = new_converted;
  state->converted_capacity = floats_needed;
  return 1;
}

static int boz_convert_shader_fixed_attrib_for_draw(unsigned index, BozShaderAttribState *state, size_t required_vertices) {
  if (!state->enabled || !state->valid || state->type != GL_FIXED || state->size <= 0 || required_vertices == 0) {
    return 0;
  }

  size_t component_count = (size_t)state->size;
  size_t src_stride = state->stride > 0 ? (size_t)state->stride : component_count * sizeof(GLfixed);
  if (component_count > SIZE_MAX / required_vertices) {
    return 0;
  }

  const unsigned char *source = boz_shader_attrib_source(state, required_vertices, src_stride);
  if (!source) {
    return 0;
  }

  size_t floats_needed = required_vertices * component_count;
  if (!boz_ensure_shader_attrib_capacity(state, floats_needed)) {
    return 0;
  }

  for (size_t vertex = 0; vertex < required_vertices; vertex++) {
    const GLfixed *src = (const GLfixed *)(const void *)(source + vertex * src_stride);
    GLfloat *dst = state->converted + vertex * component_count;
    for (size_t component = 0; component < component_count; component++) {
      dst[component] = (GLfloat)src[component] / 65536.0f;
    }
  }

  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glVertexAttribPointer(index, state->size, GL_FLOAT, state->normalized, 0, state->converted);
  return 1;
}

static int boz_replay_shader_fixed_attribs_for_draw(size_t required_vertices) {
  int converted = 0;
  uint32_t pending = boz_enabled_fixed_attrib_mask;
  while (pending) {
    unsigned index = (unsigned)__builtin_ctz(pending);
    pending &= pending - 1;
    converted += boz_convert_shader_fixed_attrib_for_draw(index, &boz_shader_attribs[index], required_vertices);
  }
  return converted;
}

static const unsigned char *boz_element_index_source(GLsizei count, GLenum type, const GLvoid *indices, size_t *index_size) {
  *index_size = boz_gl_index_size(type);
  if (*index_size == 0 || count <= 0) {
    return NULL;
  }

  if (!boz_bound_element_array_buffer) {
    return (const unsigned char *)indices;
  }

  size_t buffer_size = 0;
  const unsigned char *buffer_data = boz_buffer_shadow_data(boz_bound_element_array_buffer, &buffer_size);
  if (!buffer_data || buffer_size == 0) {
    return NULL;
  }

  uintptr_t offset = (uintptr_t)indices;
  size_t bytes_needed = (size_t)count * *index_size;
  if ((size_t)count != bytes_needed / *index_size || offset > buffer_size ||
      bytes_needed > buffer_size - (size_t)offset) {
    return NULL;
  }
  return buffer_data + offset;
}

static size_t boz_required_vertices_for_elements(GLsizei count, GLenum type, const GLvoid *indices) {
  size_t index_size = 0;
  const unsigned char *source = boz_element_index_source(count, type, indices, &index_size);
  if (!source) {
    return count > 0 ? (size_t)count : 0;
  }

  unsigned max_index = 0;
  switch (type) {
  case GL_UNSIGNED_BYTE:
    for (GLsizei i = 0; i < count; i++) {
      unsigned value = ((const GLubyte *)source)[i];
      if (value > max_index) {
        max_index = value;
      }
    }
    break;
  case GL_UNSIGNED_SHORT:
    for (GLsizei i = 0; i < count; i++) {
      unsigned value = ((const GLushort *)(const void *)source)[i];
      if (value > max_index) {
        max_index = value;
      }
    }
    break;
  case GL_UNSIGNED_INT:
    for (GLsizei i = 0; i < count; i++) {
      unsigned value = ((const GLuint *)(const void *)source)[i];
      if (value > max_index) {
        max_index = value;
      }
    }
    break;
  default:
    break;
  }
  return (size_t)max_index + 1;
}

static void boz_glEnableClientState(GLenum array) {
  switch (array) {
  case GL_VERTEX_ARRAY:
    boz_vertex_pointer.enabled = 1;
    break;
  case GL_COLOR_ARRAY:
    boz_color_pointer.enabled = 1;
    break;
  case GL_NORMAL_ARRAY:
    boz_normal_pointer.enabled = 1;
    break;
  case GL_TEXTURE_COORD_ARRAY:
    boz_active_texcoord_pointer()->enabled = 1;
    break;
  default:
    break;
  }
  glEnableClientState(array);
}

static void boz_glDisableClientState(GLenum array) {
  switch (array) {
  case GL_VERTEX_ARRAY:
    boz_vertex_pointer.enabled = 0;
    break;
  case GL_COLOR_ARRAY:
    boz_color_pointer.enabled = 0;
    break;
  case GL_NORMAL_ARRAY:
    boz_normal_pointer.enabled = 0;
    break;
  case GL_TEXTURE_COORD_ARRAY:
    boz_active_texcoord_pointer()->enabled = 0;
    break;
  default:
    break;
  }
  glDisableClientState(array);
}

static const GLubyte *boz_glGetString(GLenum name) {
  typedef const GLubyte *(*GlGetStringFn)(GLenum);
  static const char filtered_extensions[] = "GL_IMG_texture_compression_pvrtc "
                                            "GL_OES_compressed_paletted_texture "
                                            "GL_OES_depth24 "
                                            "GL_OES_framebuffer_object "
                                            "GL_OES_mapbuffer "
                                            "GL_OES_packed_depth_stencil "
                                            "GL_OES_rgb8_rgba8 "
                                            "GL_EXT_texture_env_add "
                                            "GL_EXT_texture_env_combine "
                                            "GL_EXT_texture_format_BGRA8888 "
                                            "GL_EXT_read_format_bgra";

  GlGetStringFn real_glGetString = (GlGetStringFn)boz_native_symbol_lookup("glGetString");
  const GLubyte *real = real_glGetString ? real_glGetString(name) : NULL;

  if (name != GL_EXTENSIONS || !real) {
    return real;
  }

  return (const GLubyte *)filtered_extensions;
}

static void boz_glClear(GLbitfield mask) { glClear(mask); }

static void boz_glViewport(GLint x, GLint y, GLsizei width, GLsizei height) { glViewport(x, y, width, height); }

static int boz_gl_ignored_cap(GLenum cap) {
  switch (cap) {
  case GL_DITHER:
  case GL_SAMPLE_ALPHA_TO_COVERAGE:
  case GL_SAMPLE_COVERAGE:
    return 1;
  default:
    return 0;
  }
}

static void boz_glEnable(GLenum cap) {
  if (boz_gl_ignored_cap(cap)) {
    return;
  }
  glEnable(cap);
}

static void boz_glDisable(GLenum cap) {
  if (boz_gl_ignored_cap(cap)) {
    return;
  }
  glDisable(cap);
}

static void boz_glPixelStorei(GLenum pname, GLint param) {
  if (pname == GL_PACK_ALIGNMENT || pname == GL_UNPACK_ALIGNMENT) {
    return;
  }
  glPixelStorei(pname, param);
}

static void boz_glHint(GLenum target, GLenum mode) {
  if (target == GL_GENERATE_MIPMAP_HINT) {
    return;
  }
  glHint(target, mode);
}

static void boz_sync_element_array_buffer(void) {
  if (boz_physical_element_array_buffer != boz_bound_element_array_buffer) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, boz_bound_element_array_buffer);
    boz_physical_element_array_buffer = boz_bound_element_array_buffer;
  }
}

static void boz_glBindBuffer(GLenum target, GLuint buffer) {
  if (target == GL_ARRAY_BUFFER) {
    boz_bound_array_buffer = buffer;
  } else if (target == GL_ELEMENT_ARRAY_BUFFER) {
    boz_bound_element_array_buffer = buffer;
  }
  if (target == GL_ELEMENT_ARRAY_BUFFER) {
    // BOZ unbinds the resident index buffer after every draw. Keep that
    // unbind logical and apply it only if a later client-index draw or buffer
    // operation actually needs buffer zero.
    if (buffer != 0) {
      boz_sync_element_array_buffer();
    }
  } else {
    glBindBuffer(target, buffer);
  }
}

static void boz_glGenBuffers(GLsizei n, GLuint *buffers) {
  glGenBuffers(n, buffers);
}

static void boz_glDeleteBuffers(GLsizei n, const GLuint *buffers) {
  if (buffers) {
    for (GLsizei i = 0; i < n; i++) {
      boz_delete_buffer_shadow(buffers[i]);
      if (buffers[i] == boz_bound_array_buffer) {
        boz_bound_array_buffer = 0;
      }
      if (buffers[i] == boz_bound_element_array_buffer) {
        boz_bound_element_array_buffer = 0;
      }
      if (buffers[i] == boz_physical_element_array_buffer) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        boz_physical_element_array_buffer = 0;
      }
    }
  }
  glDeleteBuffers(n, buffers);
}

static void boz_glBufferData(GLenum target, GLsizeiptr size, const GLvoid *data, GLenum usage) {
  if (target == GL_ELEMENT_ARRAY_BUFFER) {
    boz_sync_element_array_buffer();
  }
  glBufferData(target, size, data, usage);
  BOZ_GL_PROFILE_ADD(buffer_uploads, 1);
  BOZ_GL_PROFILE_ADD(buffer_bytes, size);
  GLuint buffer = target == GL_ARRAY_BUFFER ? boz_bound_array_buffer : target == GL_ELEMENT_ARRAY_BUFFER ? boz_bound_element_array_buffer : 0;
  boz_replace_buffer_shadow(buffer, size, data);
}

static void boz_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid *data) {
  if (target == GL_ELEMENT_ARRAY_BUFFER) {
    boz_sync_element_array_buffer();
  }
  glBufferSubData(target, offset, size, data);
  BOZ_GL_PROFILE_ADD(buffer_uploads, 1);
  BOZ_GL_PROFILE_ADD(buffer_bytes, size);
  GLuint buffer = target == GL_ARRAY_BUFFER ? boz_bound_array_buffer : target == GL_ELEMENT_ARRAY_BUFFER ? boz_bound_element_array_buffer : 0;
  boz_update_buffer_shadow(buffer, offset, size, data);
}

static void boz_glClientActiveTexture(GLenum texture) {
  boz_client_active_texture = texture;
  glClientActiveTexture(texture);
}

static void boz_glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
  boz_store_client_pointer(&boz_vertex_pointer, size, type, stride, pointer);
  glVertexPointer(size, type, stride, pointer);
}

static void boz_glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
  boz_store_client_pointer(&boz_color_pointer, size, type, stride, pointer);
  glColorPointer(size, type, stride, pointer);
}

static void boz_glNormalPointer(GLenum type, GLsizei stride, const GLvoid *pointer) {
  boz_store_client_pointer(&boz_normal_pointer, 3, type, stride, pointer);
  glNormalPointer(type, stride, pointer);
}

static void boz_glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *pointer) {
  BozClientPointerState *state = boz_active_texcoord_pointer();
  boz_store_client_pointer(state, size, type, stride, pointer);
  glTexCoordPointer(size, type, stride, pointer);
}

static void boz_glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid *pointer) {
  int can_defer = index < BOZ_MAX_VERTEX_ATTRIBS;

  if (can_defer) {
    boz_store_shader_attrib_state(&boz_shader_attribs[index], size, type, normalized, stride, pointer);
  }

  if (type == GL_FIXED && can_defer) {
    return;
  }

  glVertexAttribPointer(index, size, type, normalized, stride, pointer);
}

static void boz_glEnableVertexAttribArray(GLuint index) {
  if (index < BOZ_MAX_VERTEX_ATTRIBS) {
    BozShaderAttribState *state = &boz_shader_attribs[index];
    state->enabled = 1;
    if (state->valid && state->type == GL_FIXED) {
      boz_enabled_fixed_attrib_mask |= 1u << index;
    }
  }
  glEnableVertexAttribArray(index);
}

static void boz_glDisableVertexAttribArray(GLuint index) {
  if (index < BOZ_MAX_VERTEX_ATTRIBS) {
    boz_shader_attribs[index].enabled = 0;
    boz_enabled_fixed_attrib_mask &= ~(1u << index);
  }
  glDisableVertexAttribArray(index);
}

static void boz_glGetIntegerv(GLenum pname, GLint *data) {
  if (pname == GL_ELEMENT_ARRAY_BUFFER_BINDING && data) {
    *data = (GLint)boz_bound_element_array_buffer;
    return;
  }
  glGetIntegerv(pname, data);
}

typedef struct BozDrawCall {
  int active;
  GLint first;
  GLsizei count;
  /* 0 for glDrawArrays. */
  GLenum index_type;
  const GLvoid *indices;
} BozDrawCall;

typedef struct BozVertexArray {
  /* 0 for client memory, where address is a pointer; an offset otherwise. */
  GLuint buffer;
  uintptr_t address;
  uint32_t stride;
  uint32_t components;
  int constant;
} BozVertexArray;

static BozDrawCall boz_current_draw;

/* vitaGL's per-frame GPU pool; it already copies client arrays there. */
extern uint8_t *vgl_reserve_data_pool(uint32_t size);

int boz_gl_is_drawing(void) { return boz_current_draw.active; }

static uint32_t boz_attrib_component_size(GLenum type) {
  switch (type) {
  case GL_BYTE:
  case GL_UNSIGNED_BYTE:
    return 1u;
  case GL_SHORT:
  case GL_UNSIGNED_SHORT:
  case GL_HALF_FLOAT:
  case GL_HALF_FLOAT_OES:
    return 2u;
  default:
    return 4u;
  }
}

/* The array vitaGL currently holds for an attribute. */
static int boz_read_vertex_array(const BozShaderAttribState *state, BozVertexArray *out) {
  if (!state->enabled || !state->valid) {
    return 0;
  }
  out->constant = 0;
  out->components = (uint32_t)state->size;
  if (state->type == GL_FIXED) {
    out->buffer = 0u;
    out->address = (uintptr_t)state->converted;
    out->stride = out->components * (uint32_t)sizeof(GLfloat);
  } else {
    out->buffer = state->array_buffer;
    out->address = (uintptr_t)state->pointer;
    out->stride = state->stride > 0 ? (uint32_t)state->stride : out->components * boz_attrib_component_size(state->type);
  }
  return out->buffer || out->address;
}

/* vitaGL lists attributes in location order, so walk the locations upwards and
 * match each layout entry by its truncated offset, stride and size. Offsets
 * count from the start of the buffer, or from the first client array. */
static int boz_match_vertex_arrays(const SceGxmVertexAttribute *attributes, const SceGxmVertexStream *streams, uint32_t count, unsigned base_location,
                                   BozVertexArray *arrays) {
  BozVertexArray base;
  if (streams[0].stride == 0u || !boz_read_vertex_array(&boz_shader_attribs[base_location], &base)) {
    return 0;
  }
  uintptr_t origin = base.buffer ? 0u : base.address;
  unsigned location = base_location;
  for (uint32_t i = 0u; i < count; ++i) {
    if (streams[i].stride == 0u) {
      /* A constant attribute: no array behind it. */
      arrays[i].constant = 1;
      continue;
    }
    int found = 0;
    for (; location < BOZ_MAX_VERTEX_ATTRIBS && !found; ++location) {
      BozVertexArray candidate;
      if (boz_read_vertex_array(&boz_shader_attribs[location], &candidate) && (candidate.buffer == base.buffer || candidate.buffer == 0u) &&
          candidate.stride == streams[i].stride && candidate.components == attributes[i].componentCount &&
          (uint16_t)(candidate.address - origin) == attributes[i].offset) {
        arrays[i] = candidate;
        found = 1;
      }
    }
    if (!found) {
      return 0;
    }
  }
  return arrays[0].buffer == base.buffer && arrays[0].address == base.address;
}

int boz_gl_separate_detached_attributes(SceGxmVertexAttribute *attributes, const SceGxmVertexStream *streams, uint32_t count,
                                        BozVertexStreamFix *fixes) {
  uint32_t offsets = 0u;
  for (uint32_t i = 0u; i < count; ++i) {
    offsets |= attributes[i].offset;
  }
  if (!boz_current_draw.active || offsets == 0u || count > BOZ_MAX_VERTEX_ATTRIBS) {
    return 0;
  }

  BozVertexArray arrays[BOZ_MAX_VERTEX_ATTRIBS];
  unsigned base_location = 0u;
  while (base_location < BOZ_MAX_VERTEX_ATTRIBS && !boz_match_vertex_arrays(attributes, streams, count, base_location, arrays)) {
    ++base_location;
  }
  if (base_location == BOZ_MAX_VERTEX_ATTRIBS) {
    return -1;
  }

  int detached = 0;
  size_t vertices = 0u;
  for (uint32_t i = 0u; i < count; ++i) {
    if (arrays[i].constant) {
      continue;
    }
    if (arrays[i].buffer) {
      /* The layout only keeps 16 bits of a buffer offset. */
      if (arrays[i].address > UINT16_MAX) {
        fixes[i].shift = arrays[i].address;
        attributes[i].offset = 0u;
        ++detached;
      }
      continue;
    }
    /* Client memory is part of the data vitaGL uploads only when it lies inside
     * the first client array's vertex. It never is when the rest is a buffer. */
    if (!arrays[0].buffer && arrays[i].address - arrays[0].address < arrays[0].stride) {
      continue;
    }
    size_t first = 0u;
    if (boz_current_draw.index_type) {
      if (!vertices) {
        vertices = boz_required_vertices_for_elements(boz_current_draw.count, boz_current_draw.index_type, boz_current_draw.indices);
      }
    } else {
      first = boz_current_draw.first > 0 ? (size_t)boz_current_draw.first : 0u;
      vertices = boz_current_draw.count > 0 ? (size_t)boz_current_draw.count : 0u;
    }
    size_t size = vertices * arrays[i].stride;
    void *copy = size ? vgl_reserve_data_pool((uint32_t)size) : NULL;
    if (!copy) {
      continue;
    }
    memcpy(copy, (const unsigned char *)arrays[i].address + first * arrays[i].stride, size);
    fixes[i].data = copy;
    attributes[i].offset = 0u;
    ++detached;
  }
  return detached;
}

static void boz_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
  int shader_fixed = 0;
  GLuint restore_array_buffer = boz_bound_array_buffer;
  size_t required_vertices = 0;
  if (boz_enabled_fixed_attrib_mask && count > 0) {
    required_vertices = (first > 0 ? (size_t)first : 0) + (size_t)count;
    shader_fixed = boz_replay_shader_fixed_attribs_for_draw(required_vertices);
  }
  boz_current_draw = (BozDrawCall){.active = 1, .first = first, .count = count};
  glDrawArrays(mode, first, count);
  boz_current_draw.active = 0;
  BOZ_GL_PROFILE_ADD(draws, 1);
  BOZ_GL_PROFILE_ADD(vertices, count);
  if (shader_fixed) {
    glBindBuffer(GL_ARRAY_BUFFER, restore_array_buffer);
  }
}

static void boz_glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices) {
  int shader_fixed = 0;
  GLuint restore_array_buffer = boz_bound_array_buffer;
  if (boz_enabled_fixed_attrib_mask) {
    size_t required_vertices = boz_required_vertices_for_elements(count, type, indices);
    shader_fixed = boz_replay_shader_fixed_attribs_for_draw(required_vertices);
  }
  boz_sync_element_array_buffer();
  boz_current_draw = (BozDrawCall){.active = 1, .count = count, .index_type = type, .indices = indices};
  glDrawElements(mode, count, type, indices);
  boz_current_draw.active = 0;
  BOZ_GL_PROFILE_ADD(draws, 1);
  BOZ_GL_PROFILE_ADD(vertices, count);
  if (shader_fixed) {
    glBindBuffer(GL_ARRAY_BUFFER, restore_array_buffer);
  }
}

static void boz_glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize,
                                       const GLvoid *data) {
  if (level != 0) {
    return;
  }
  glCompressedTexImage2D(target, level, internalformat, width, height, border, imageSize, data);
}

static void boz_glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type,
                             const GLvoid *pixels) {
  if (level != 0) {
    return;
  }
  glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels);
  BOZ_GL_PROFILE_ADD(texture_uploads, 1);
}

void boz_glGenerateMipmap(GLenum target) {
  (void)target;
}

static GLuint boz_glCreateShader(GLenum type) {
  return glCreateShader(type);
}

static GLfloat fixed_to_float(GLfixed value) { return (GLfloat)value / 65536.0f; }

static void boz_glLightf(GLenum light, GLenum pname, GLfloat param) { glLightfv(light, pname, &param); }

static void boz_glLightx(GLenum light, GLenum pname, GLfixed param) {
  GLfloat value = fixed_to_float(param);
  glLightfv(light, pname, &value);
}

static void boz_glLightModelf(GLenum pname, GLfloat param) { glLightModelfv(pname, &param); }

static void boz_glLightModelx(GLenum pname, GLfixed param) {
  GLfloat value = fixed_to_float(param);
  glLightModelfv(pname, &value);
}

static void boz_glMultiTexCoord4f(GLenum target, GLfloat s, GLfloat t, GLfloat r, GLfloat q) {
  (void)r;
  (void)q;
  glMultiTexCoord2f(target, s, t);
}

static void boz_glMultiTexCoord4x(GLenum target, GLfixed s, GLfixed t, GLfixed r, GLfixed q) {
  boz_glMultiTexCoord4f(target, fixed_to_float(s), fixed_to_float(t), fixed_to_float(r), fixed_to_float(q));
}

static int tex_parameter_uses_enum(GLenum pname) {
  switch (pname) {
  case GL_TEXTURE_MIN_FILTER:
  case GL_TEXTURE_MAG_FILTER:
  case GL_TEXTURE_WRAP_S:
  case GL_TEXTURE_WRAP_T:
#ifdef GL_TEXTURE_WRAP_R
  case GL_TEXTURE_WRAP_R:
#endif
    return 1;
  default:
    return 0;
  }
}

static void boz_glTexParameterfv(GLenum target, GLenum pname, const GLfloat *params) {
  if (!params) {
    return;
  }
  if (pname == GL_GENERATE_MIPMAP) {
    return;
  }
  if (tex_parameter_uses_enum(pname)) {
    glTexParameteri(target, pname, (GLint)params[0]);
  } else {
    glTexParameterf(target, pname, params[0]);
  }
}

static void boz_glTexParameterxv(GLenum target, GLenum pname, const GLfixed *params) {
  if (!params) {
    return;
  }
  if (pname == GL_GENERATE_MIPMAP) {
    return;
  }
  if (tex_parameter_uses_enum(pname)) {
    glTexParameteri(target, pname, (GLint)params[0]);
  } else {
    glTexParameterf(target, pname, fixed_to_float(params[0]));
  }
}

static int tex_env_uses_enum(GLenum pname) {
  switch (pname) {
  case GL_TEXTURE_ENV_MODE:
#ifdef GL_COMBINE_RGB
  case GL_COMBINE_RGB:
#endif
#ifdef GL_COMBINE_ALPHA
  case GL_COMBINE_ALPHA:
#endif
#ifdef GL_SOURCE0_RGB
  case GL_SOURCE0_RGB:
  case GL_SOURCE1_RGB:
  case GL_SOURCE2_RGB:
  case GL_SOURCE0_ALPHA:
  case GL_SOURCE1_ALPHA:
  case GL_SOURCE2_ALPHA:
#endif
#ifdef GL_OPERAND0_RGB
  case GL_OPERAND0_RGB:
  case GL_OPERAND1_RGB:
  case GL_OPERAND2_RGB:
  case GL_OPERAND0_ALPHA:
  case GL_OPERAND1_ALPHA:
  case GL_OPERAND2_ALPHA:
#endif
    return 1;
  default:
    return 0;
  }
}

static int tex_env_uses_fixed(GLenum pname) {
  switch (pname) {
  case GL_TEXTURE_ENV_COLOR:
  case GL_RGB_SCALE:
  case GL_ALPHA_SCALE:
    return 1;
  default:
    return 0;
  }
}

static void boz_glTexEnvi(GLenum target, GLenum pname, GLint param) { glTexEnvi(target, pname, param); }

static void boz_glTexEnvf(GLenum target, GLenum pname, GLfloat param) {
  if (tex_env_uses_enum(pname)) {
    glTexEnvi(target, pname, (GLint)param);
  } else {
    glTexEnvf(target, pname, param);
  }
}

static void boz_glTexEnvx(GLenum target, GLenum pname, GLfixed param) {
  if (tex_env_uses_fixed(pname)) {
    GLfloat value = fixed_to_float(param);
    glTexEnvf(target, pname, value);
  } else {
    glTexEnvi(target, pname, param);
  }
}

static void boz_glTexEnvfv(GLenum target, GLenum pname, const GLfloat *params) {
  if (!params) {
    return;
  }
  if (tex_env_uses_enum(pname)) {
    glTexEnvi(target, pname, (GLint)params[0]);
  } else {
    glTexEnvfv(target, pname, (GLfloat *)params);
  }
}

static void boz_glTexEnviv(GLenum target, GLenum pname, const GLint *params) {
  if (!params) {
    return;
  }
  if (tex_env_uses_enum(pname)) {
    glTexEnvi(target, pname, params[0]);
  } else if (tex_env_uses_fixed(pname)) {
    GLfloat values[4] = {
        (GLfloat)params[0],
        (GLfloat)params[1],
        (GLfloat)params[2],
        (GLfloat)params[3],
    };
    glTexEnvfv(target, pname, values);
  } else {
    glTexEnvf(target, pname, (GLfloat)params[0]);
  }
}

static void boz_glTexEnvxv(GLenum target, GLenum pname, const GLfixed *params) {
  if (!params) {
    return;
  }
  if (tex_env_uses_enum(pname)) {
    glTexEnvi(target, pname, params[0]);
  } else {
    glTexEnvxv(target, pname, (GLfixed *)params);
  }
}

static void boz_glTexParameteri(GLenum target, GLenum pname, GLint param) {
  if (pname == GL_GENERATE_MIPMAP) {
    return;
  }
  glTexParameteri(target, pname, param);
}

static void boz_glTexParameterf(GLenum target, GLenum pname, GLfloat param) {
  if (pname == GL_GENERATE_MIPMAP) {
    return;
  }
  glTexParameterf(target, pname, param);
}

static void boz_glTexParameterx(GLenum target, GLenum pname, GLfixed param) {
  if (pname == GL_GENERATE_MIPMAP) {
    return;
  }
  glTexParameterx(target, pname, param);
}

static void boz_glGetTexEnvfv(GLenum target, GLenum pname, GLfloat *params) {
  if (!params) {
    return;
  }
  GLint values[4] = {0, 0, 0, 0};
  glGetTexEnviv(target, pname, values);
  int count = pname == GL_TEXTURE_ENV_COLOR ? 4 : 1;
  for (int i = 0; i < count; i++) {
    params[i] = (GLfloat)values[i];
  }
}

static void boz_glGetTexEnvxv(GLenum target, GLenum pname, GLfixed *params) {
  if (!params) {
    return;
  }
  GLint values[4] = {0, 0, 0, 0};
  glGetTexEnviv(target, pname, values);
  int count = pname == GL_TEXTURE_ENV_COLOR ? 4 : 1;
  for (int i = 0; i < count; i++) {
    params[i] = values[i] << 16;
  }
}

static int boz_glUnsupportedTrap(void) {
  void *caller = __builtin_return_address(0);
  fatal_error("BOZ reached an unsupported GLES3/extension import at %p.", caller);
  return 0;
}

static void boz_glStencilMaskSeparate(GLenum face, GLuint mask) {
  (void)face;
  glStencilMask(mask);
}

static void boz_glLogicOp(GLenum opcode) { (void)opcode; }

static uintptr_t unsupported_gl_import(const char *symbol) {
  (void)symbol;
  return (uintptr_t)&boz_glUnsupportedTrap;
}

static int boz_native_symbol_is_silent_stub(const char *symbol) {
  static const char *stubbed[] = {
      "glBlendColor",
      "glCompressedTexSubImage2D",
      "glCurrentPaletteMatrixOES",
      "glDetachShader",
      "glDrawTexfOES",
      "glDrawTexfvOES",
      "glDrawTexiOES",
      "glDrawTexivOES",
      "glDrawTexsOES",
      "glDrawTexsvOES",
      "glDrawTexxOES",
      "glDrawTexxvOES",
      "glEGLImageTargetRenderbufferStorageOES",
      "glEGLImageTargetTexture2DOES",
      "glGetBufferPointervOES",
      "glGetClipPlanef",
      "glGetClipPlanex",
      "glGetFixedv",
      "glGetLightfv",
      "glGetLightxv",
      "glGetMaterialfv",
      "glGetMaterialxv",
      "glGetRenderbufferParameteriv",
      "glGetRenderbufferParameterivOES",
      "glGetTexGenfvOES",
      "glGetTexGenivOES",
      "glGetTexGenxvOES",
      "glGetTexParameterfv",
      "glGetTexParameteriv",
      "glGetTexParameterxv",
      "glIsBuffer",
      "glLoadPaletteFromModelViewMatrixOES",
      "glMatrixIndexPointerOES",
      "glPointParameterf",
      "glPointParameterfv",
      "glPointParameterx",
      "glPointParameterxv",
      "glPointSizePointerOES",
      "glQueryMatrixxOES",
      "glSampleCoverage",
      "glSampleCoveragex",
      "glTexGenfOES",
      "glTexGenfvOES",
      "glTexGeniOES",
      "glTexGenivOES",
      "glTexGenxOES",
      "glTexGenxvOES",
      "glValidateProgram",
      "glWeightPointerOES",
  };

  for (unsigned i = 0; i < sizeof(stubbed) / sizeof(stubbed[0]); i++) {
    if (strcmp(symbol, stubbed[i]) == 0) {
      return 1;
    }
  }
  return 0;
}

uintptr_t boz_gl_resolve(const char *symbol) {
  if (strcmp(symbol, "glGetString") == 0) {
    return (uintptr_t)&boz_glGetString;
  }
  if (strcmp(symbol, "glClear") == 0) {
    return (uintptr_t)&boz_glClear;
  }
  if (strcmp(symbol, "glViewport") == 0) {
    return (uintptr_t)&boz_glViewport;
  }
  if (strcmp(symbol, "glEnable") == 0) {
    return (uintptr_t)&boz_glEnable;
  }
  if (strcmp(symbol, "glDisable") == 0) {
    return (uintptr_t)&boz_glDisable;
  }
  if (strcmp(symbol, "glPixelStorei") == 0) {
    return (uintptr_t)&boz_glPixelStorei;
  }
  if (strcmp(symbol, "glHint") == 0) {
    return (uintptr_t)&boz_glHint;
  }
  if (strcmp(symbol, "glBindBuffer") == 0) {
    return (uintptr_t)&boz_glBindBuffer;
  }
  if (strcmp(symbol, "glGenBuffers") == 0) {
    return (uintptr_t)&boz_glGenBuffers;
  }
  if (strcmp(symbol, "glDeleteBuffers") == 0) {
    return (uintptr_t)&boz_glDeleteBuffers;
  }
  if (strcmp(symbol, "glBufferData") == 0) {
    return (uintptr_t)&boz_glBufferData;
  }
  if (strcmp(symbol, "glBufferSubData") == 0) {
    return (uintptr_t)&boz_glBufferSubData;
  }
  if (strcmp(symbol, "glClientActiveTexture") == 0) {
    return (uintptr_t)&boz_glClientActiveTexture;
  }
  if (strcmp(symbol, "glEnableClientState") == 0) {
    return (uintptr_t)&boz_glEnableClientState;
  }
  if (strcmp(symbol, "glDisableClientState") == 0) {
    return (uintptr_t)&boz_glDisableClientState;
  }
  if (strcmp(symbol, "glVertexPointer") == 0) {
    return (uintptr_t)&boz_glVertexPointer;
  }
  if (strcmp(symbol, "glColorPointer") == 0) {
    return (uintptr_t)&boz_glColorPointer;
  }
  if (strcmp(symbol, "glNormalPointer") == 0) {
    return (uintptr_t)&boz_glNormalPointer;
  }
  if (strcmp(symbol, "glTexCoordPointer") == 0) {
    return (uintptr_t)&boz_glTexCoordPointer;
  }
  if (strcmp(symbol, "glVertexAttribPointer") == 0) {
    return (uintptr_t)&boz_glVertexAttribPointer;
  }
  if (strcmp(symbol, "glEnableVertexAttribArray") == 0) {
    return (uintptr_t)&boz_glEnableVertexAttribArray;
  }
  if (strcmp(symbol, "glDisableVertexAttribArray") == 0) {
    return (uintptr_t)&boz_glDisableVertexAttribArray;
  }
  if (strcmp(symbol, "glGetIntegerv") == 0) {
    return (uintptr_t)&boz_glGetIntegerv;
  }
  if (strcmp(symbol, "glDrawArrays") == 0) {
    return (uintptr_t)&boz_glDrawArrays;
  }
  if (strcmp(symbol, "glDrawElements") == 0) {
    return (uintptr_t)&boz_glDrawElements;
  }
  if (strcmp(symbol, "glCompressedTexImage2D") == 0) {
    return (uintptr_t)&boz_glCompressedTexImage2D;
  }
  if (strcmp(symbol, "glTexImage2D") == 0) {
    return (uintptr_t)&boz_glTexImage2D;
  }
  if (strcmp(symbol, "glGenerateMipmap") == 0) {
    return (uintptr_t)&boz_glGenerateMipmap;
  }
  if (strcmp(symbol, "glGenerateMipmapOES") == 0) {
    return (uintptr_t)&boz_glGenerateMipmap;
  }
  if (strcmp(symbol, "glCreateShader") == 0) {
    return (uintptr_t)&boz_glCreateShader;
  }
  if (strcmp(symbol, "glGetPointerv") == 0) {
    return (uintptr_t)&glGetPointerv;
  }
  if (strcmp(symbol, "glLightf") == 0) {
    return (uintptr_t)&boz_glLightf;
  }
  if (strcmp(symbol, "glLightx") == 0) {
    return (uintptr_t)&boz_glLightx;
  }
  if (strcmp(symbol, "glLightModelf") == 0) {
    return (uintptr_t)&boz_glLightModelf;
  }
  if (strcmp(symbol, "glLightModelx") == 0) {
    return (uintptr_t)&boz_glLightModelx;
  }
  if (strcmp(symbol, "glMultiTexCoord4f") == 0) {
    return (uintptr_t)&boz_glMultiTexCoord4f;
  }
  if (strcmp(symbol, "glMultiTexCoord4x") == 0) {
    return (uintptr_t)&boz_glMultiTexCoord4x;
  }
  if (strcmp(symbol, "glTexEnviv") == 0) {
    return (uintptr_t)&boz_glTexEnviv;
  }
  if (strcmp(symbol, "glTexEnvi") == 0) {
    return (uintptr_t)&boz_glTexEnvi;
  }
  if (strcmp(symbol, "glTexEnvf") == 0) {
    return (uintptr_t)&boz_glTexEnvf;
  }
  if (strcmp(symbol, "glTexEnvx") == 0) {
    return (uintptr_t)&boz_glTexEnvx;
  }
  if (strcmp(symbol, "glTexEnvfv") == 0) {
    return (uintptr_t)&boz_glTexEnvfv;
  }
  if (strcmp(symbol, "glTexEnvxv") == 0) {
    return (uintptr_t)&boz_glTexEnvxv;
  }
  if (strcmp(symbol, "glGetTexEnvfv") == 0) {
    return (uintptr_t)&boz_glGetTexEnvfv;
  }
  if (strcmp(symbol, "glGetTexEnvxv") == 0) {
    return (uintptr_t)&boz_glGetTexEnvxv;
  }
  if (strcmp(symbol, "glTexParameterfv") == 0) {
    return (uintptr_t)&boz_glTexParameterfv;
  }
  if (strcmp(symbol, "glTexParameterxv") == 0) {
    return (uintptr_t)&boz_glTexParameterxv;
  }
  if (strcmp(symbol, "glTexParameteri") == 0) {
    return (uintptr_t)&boz_glTexParameteri;
  }
  if (strcmp(symbol, "glTexParameterf") == 0) {
    return (uintptr_t)&boz_glTexParameterf;
  }
  if (strcmp(symbol, "glTexParameterx") == 0) {
    return (uintptr_t)&boz_glTexParameterx;
  }
  if (boz_native_symbol_is_silent_stub(symbol)) {
    return (uintptr_t)&ret0;
  }

  uintptr_t direct = boz_native_symbol_lookup(symbol);
  if (direct) {
    return direct;
  }

  if (strcmp(symbol, "glGetRenderbufferParameteriv") == 0) {
    return unsupported_gl_import(symbol);
  }
  if (strcmp(symbol, "glGetFramebufferAttachmentParameteriv") == 0) {
    return boz_native_symbol_lookup("glGetFramebufferAttachmentParameterivOES");
  }
  if (strcmp(symbol, "glIsFramebuffer") == 0) {
    return boz_native_symbol_lookup("glIsFramebufferOES");
  }
  if (strcmp(symbol, "glStencilMaskSeparate") == 0) {
    return (uintptr_t)&boz_glStencilMaskSeparate;
  }
  if (strcmp(symbol, "glLogicOp") == 0) {
    return (uintptr_t)&boz_glLogicOp;
  }

  return unsupported_gl_import(symbol);
}
