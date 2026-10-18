#ifndef BOZ_GL_H
#define BOZ_GL_H

#include <stdint.h>
#include <vitaGL.h>

#ifdef __cplusplus
extern "C" {
#endif

uintptr_t boz_gl_resolve(const char *symbol);
void boz_glGenerateMipmap(GLenum target);

#ifdef __cplusplus
}
#endif

#endif
