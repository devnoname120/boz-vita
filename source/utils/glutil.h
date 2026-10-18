/*
 * Copyright (C) 2021      Andy Nguyen
 * Copyright (C) 2021      Rinnegatamante
 * Copyright (C) 2022-2023 Volodymyr Atamanenko
 *
 * This software may be modified and distributed under the terms
 * of the MIT license. See THIRD-PARTY-NOTICES.md for details.
 */

/**
 * @file  glutil.h
 * @brief OpenGL API initializer, related functions.
 */

#ifndef BOZ_GLUTIL_H
#define BOZ_GLUTIL_H

#include <vitaGL.h>

#ifdef __cplusplus
extern "C" {
#endif

void gl_init();

void gl_preload();

void gl_swap();

int gl_is_initialized();

void boz_glCompileShader(GLuint shader);

void boz_glShaderSource(GLuint shader, GLsizei count, const GLchar **string, const GLint *_length);

#ifdef __cplusplus
};
#endif

#endif // BOZ_GLUTIL_H
