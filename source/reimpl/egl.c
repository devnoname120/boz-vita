/*
 * Copyright (C) 2022-2024 Volodymyr Atamanenko
 *
 * This software may be modified and distributed under the terms
 * of the MIT license. See THIRD-PARTY-NOTICES.md for details.
 */

#include "reimpl/egl.h"

#include "boz/boz_imports.h"
#include "boz/native_symbols.h"
#include "marmalade/s3e_vita.h"
#include "utils/glutil.h"

#include <stdlib.h>
#include <string.h>

static EGLint egl_last_error = EGL_SUCCESS;
static char egl_display_handle;
static char egl_context_handle;
static char egl_surface_handle;
static char egl_config_handle;
static EGLDisplay egl_current_display = EGL_NO_DISPLAY;
static EGLContext egl_current_context = EGL_NO_CONTEXT;
static EGLSurface egl_current_draw = EGL_NO_SURFACE;
static EGLSurface egl_current_read = EGL_NO_SURFACE;

static EGLBoolean egl_set_error(EGLint error) {
  egl_last_error = error;
  return EGL_FALSE;
}

EGLDisplay eglGetDisplay(void *native_display) {
  (void)native_display;
  egl_last_error = EGL_SUCCESS;
  return (EGLDisplay)&egl_display_handle;
}

EGLBoolean eglInitialize(EGLDisplay dpy, EGLint *major, EGLint *minor) {

  if (!dpy) {
    return egl_set_error(EGL_BAD_DISPLAY);
  }

  gl_init();

  if (major)
    *major = 2;
  if (minor)
    *minor = 2;

  egl_current_display = dpy;
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLBoolean eglQueryContext(EGLDisplay dpy, EGLContext ctx, EGLint attribute, EGLint *value) {
  EGLBoolean ret = EGL_TRUE;
  switch (attribute) {
  case EGL_CONFIG_ID:
    *value = 0;
    break;
  case EGL_CONTEXT_CLIENT_TYPE:
    *value = EGL_OPENGL_ES_API;
    break;
  case EGL_CONTEXT_CLIENT_VERSION:
    *value = 2;
    break;
  case EGL_RENDER_BUFFER:
    *value = EGL_BACK_BUFFER;
    break;
  default:
    egl_last_error = EGL_BAD_ATTRIBUTE;
    ret = EGL_FALSE;
    break;
  }

  return ret;
}

EGLBoolean eglQuerySurface(EGLDisplay dpy, EGLSurface eglSurface, EGLint attribute, EGLint *value) {
  EGLBoolean ret = EGL_TRUE;
  switch (attribute) {
  case EGL_CONFIG_ID:
    *value = 0;
    break;
  case EGL_WIDTH:
    *value = 960;
    break;
  case EGL_HEIGHT:
    *value = 544;
    break;
  case EGL_TEXTURE_FORMAT:
    *value = EGL_TEXTURE_RGBA;
    break;
  case EGL_TEXTURE_TARGET:
    *value = EGL_TEXTURE_2D;
    break;
  case EGL_SWAP_BEHAVIOR:
    *value = EGL_BUFFER_PRESERVED;
    break;
  case EGL_LARGEST_PBUFFER:
  case EGL_MIPMAP_TEXTURE:
    *value = EGL_FALSE;
    break;
  case EGL_MIPMAP_LEVEL:
    *value = 0;
    break;
  case EGL_MULTISAMPLE_RESOLVE:
    // ignored when creating the surface, return default
    *value = EGL_MULTISAMPLE_RESOLVE_DEFAULT;
    break;
  case EGL_HORIZONTAL_RESOLUTION:
  case EGL_VERTICAL_RESOLUTION:
    *value = 220 * EGL_DISPLAY_SCALING; // VITA DPI is 220
    break;
  case EGL_PIXEL_ASPECT_RATIO:
    // Please don't ask why * EGL_DISPLAY_SCALING, the document says it
    *value = 960 / 544 * EGL_DISPLAY_SCALING;
    break;
  case EGL_RENDER_BUFFER:
    *value = EGL_BACK_BUFFER;
    break;
  case EGL_VG_COLORSPACE:
    // ignored when creating the surface, return default
    *value = EGL_VG_COLORSPACE_sRGB;
    break;
  case EGL_VG_ALPHA_FORMAT:
    // ignored when creating the surface, return default
    *value = EGL_VG_ALPHA_FORMAT_NONPRE;
    break;
  case EGL_TIMESTAMPS_ANDROID:
    *value = EGL_FALSE;
    break;
  default:
    egl_last_error = EGL_BAD_ATTRIBUTE;
    ret = EGL_FALSE;
    break;
  }

  return ret;
}

EGLBoolean eglGetConfigAttrib(EGLDisplay display, EGLConfig config, EGLint attribute, EGLint *value) {
  switch (attribute) {
  case EGL_ALPHA_SIZE: {
    *value = 8;
    break;
  }
  case EGL_ALPHA_MASK_SIZE: {
    *value = 8;
    break;
  }
  case EGL_BIND_TO_TEXTURE_RGB: {
    *value = EGL_TRUE;
    break;
  }
  case EGL_BIND_TO_TEXTURE_RGBA: {
    *value = EGL_TRUE;
    break;
  }
  case EGL_BLUE_SIZE: {
    *value = 8;
    break;
  }
  case EGL_BUFFER_SIZE: {
    *value = 32;
    break;
  }
  case EGL_COLOR_BUFFER_TYPE: {
    *value = EGL_RGB_BUFFER;
    break;
  }
  case EGL_CONFIG_CAVEAT: {
    *value = EGL_NONE;
    break;
  }
  case EGL_CONFIG_ID: {
    *value = 0;
    break;
  }
  case EGL_CONFORMANT: {
    *value = 0;
    break;
  }
  case EGL_DEPTH_SIZE: {
    *value = 24;
    break;
  }
  case EGL_GREEN_SIZE: {
    *value = 8;
    break;
  }
  case EGL_LEVEL: {
    *value = 0;
    break;
  }
  case EGL_LUMINANCE_SIZE: {
    *value = 0;
    break;
  }
  case EGL_MAX_PBUFFER_WIDTH: {
    *value = 0;
    break;
  }
  case EGL_MAX_PBUFFER_HEIGHT: {
    *value = 0;
    break;
  }
  case EGL_MAX_PBUFFER_PIXELS: {
    *value = 0;
    break;
  }
  case EGL_MAX_SWAP_INTERVAL: {
    *value = 0;
    break;
  }
  case EGL_MIN_SWAP_INTERVAL: {
    *value = 0;
    break;
  }
  case EGL_NATIVE_RENDERABLE: {
    *value = 0;
    break;
  }
  case EGL_NATIVE_VISUAL_ID: {
    *value = 0;
    break;
  }
  case EGL_NATIVE_VISUAL_TYPE: {
    *value = 0;
    break;
  }
  case EGL_RED_SIZE: {
    *value = 8;
    break;
  }
  case EGL_RENDERABLE_TYPE: {
    *value = EGL_OPENGL_ES_BIT | EGL_OPENGL_ES2_BIT | EGL_OPENGL_BIT;
    break;
  }
  case EGL_SAMPLE_BUFFERS: {
    *value = 0;
    break;
  }
  case EGL_SAMPLES: {
    *value = 0;
    break;
  }
  case EGL_STENCIL_SIZE: {
    *value = 8;
    break;
  }
  case EGL_SURFACE_TYPE: {
    *value = 0 | EGL_WINDOW_BIT;
    break;
  }
  case EGL_TRANSPARENT_TYPE: {
    *value = 0;
    break;
  }
  case EGL_TRANSPARENT_RED_VALUE: {
    *value = 0;
    break;
  }
  case EGL_TRANSPARENT_GREEN_VALUE: {
    *value = 0;
    break;
  }
  case EGL_TRANSPARENT_BLUE_VALUE: {
    *value = 0;
    break;
  }
  default:
    egl_last_error = EGL_BAD_ATTRIBUTE;
    return EGL_FALSE;
  }
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLBoolean eglChooseConfig(EGLDisplay dpy, const EGLint *attrib_list, EGLConfig *configs, EGLint config_size, EGLint *num_config) {
  if (!num_config) {
    return egl_set_error(EGL_BAD_PARAMETER);
  }

  if (!configs) {
    *num_config = 1;
    egl_last_error = EGL_SUCCESS;
    return EGL_TRUE;
  }

  *configs = (EGLConfig)&egl_config_handle;
  *num_config = 1;

  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLContext eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint *attrib_list) {
  (void)dpy;
  (void)config;
  (void)share_context;
  (void)attrib_list;
  egl_last_error = EGL_SUCCESS;
  return (EGLContext)&egl_context_handle;
}

EGLSurface eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config, void *win, const EGLint *attrib_list) {
  (void)dpy;
  (void)config;
  (void)win;
  (void)attrib_list;
  egl_last_error = EGL_SUCCESS;
  return (EGLSurface)&egl_surface_handle;
}

EGLBoolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
  if (!dpy) {
    return egl_set_error(EGL_BAD_DISPLAY);
  }

  egl_current_display = dpy;
  egl_current_draw = draw;
  egl_current_read = read;
  egl_current_context = ctx;
  s3e_vita_set_gl_mode(ctx != EGL_NO_CONTEXT && draw != EGL_NO_SURFACE);
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLBoolean eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
  (void)dpy;
  if (egl_current_context == ctx) {
    egl_current_context = EGL_NO_CONTEXT;
    s3e_vita_set_gl_mode(0);
  }
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLBoolean eglDestroySurface(EGLDisplay dpy, EGLSurface surface) {
  (void)dpy;
  if (egl_current_draw == surface) {
    egl_current_draw = EGL_NO_SURFACE;
  }
  if (egl_current_read == surface) {
    egl_current_read = EGL_NO_SURFACE;
  }
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLBoolean eglTerminate(EGLDisplay dpy) {
  (void)dpy;
  egl_current_display = EGL_NO_DISPLAY;
  egl_current_context = EGL_NO_CONTEXT;
  egl_current_draw = EGL_NO_SURFACE;
  egl_current_read = EGL_NO_SURFACE;
  s3e_vita_set_gl_mode(0);
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLContext eglGetCurrentContext(void) { return egl_current_context ?: (EGLContext)&egl_context_handle; }

EGLDisplay eglGetCurrentDisplay(void) { return egl_current_display ?: (EGLDisplay)&egl_display_handle; }

EGLSurface eglGetCurrentSurface(EGLint readdraw) {
  if (readdraw == EGL_READ) {
    return egl_current_read ?: (EGLSurface)&egl_surface_handle;
  }
  return egl_current_draw ?: (EGLSurface)&egl_surface_handle;
}

EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
  (void)dpy;
  (void)surface;
  s3e_vita_pump(0);
  gl_swap();
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

void (*eglGetProcAddress(char const *procname))(void) {
  uintptr_t resolved = 0;
  if (!procname) {
    egl_last_error = EGL_BAD_PARAMETER;
    return NULL;
  }

  if (strncmp(procname, "gl", 2) == 0) {
    if (boz_import_subsystem(procname)) {
      resolved = boz_resolve_import(procname);
    } else {
      resolved = boz_native_symbol_lookup(procname);
    }
    if (!resolved && strcmp(procname, "glClipPlanefIMG") == 0) {
      resolved = boz_native_symbol_lookup("glClipPlanef");
    }
  } else {
    resolved = boz_resolve_import(procname);
  }

  return resolved ? (void (*)(void))resolved : NULL;
}

EGLint eglGetError(void) {
  EGLint error = egl_last_error;
  egl_last_error = EGL_SUCCESS;
  return error;
}

EGLBoolean eglBindAPI(EGLenum api) {
  if (api != EGL_OPENGL_ES_API && api != EGL_OPENGL_API) {
    return egl_set_error(EGL_BAD_PARAMETER);
  }
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLSurface eglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint *attrib_list) {
  (void)dpy;
  (void)config;
  (void)attrib_list;
  egl_last_error = EGL_SUCCESS;
  return (EGLSurface)&egl_surface_handle;
}

EGLBoolean eglBindTexImage(EGLDisplay dpy, EGLSurface surface, EGLint buffer) {
  (void)dpy;
  (void)surface;
  (void)buffer;
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

EGLBoolean eglReleaseTexImage(EGLDisplay dpy, EGLSurface surface, EGLint buffer) {
  (void)dpy;
  (void)surface;
  (void)buffer;
  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}

char const *eglQueryString(EGLDisplay display, EGLint name) {
  switch (name) {
  case EGL_CLIENT_APIS:
    return "OpenGL OpenGL_ES";
  case EGL_VENDOR:
    return "Rinnegatamante";
  case EGL_VERSION:
    return "2.2 VitaGL";
  case EGL_EXTENSIONS:
    return "EGL_KHR_image "
           "EGL_KHR_image_base "
           "EGL_KHR_image_pixmap "
           "EGL_KHR_gl_texture_2D_image "
           "EGL_KHR_gl_texture_cubemap_image "
           "EGL_KHR_gl_renderbuffer_image "
           "EGL_KHR_fence_sync "
           "EGL_NV_system_time "
           "EGL_ANDROID_image_native_buffer ";
  default:
    return NULL;
  }
}

EGLBoolean eglGetConfigs(EGLDisplay display, EGLConfig *configs, EGLint config_size, EGLint *num_config) {
  if (!num_config) {
    return egl_set_error(EGL_BAD_PARAMETER);
  }

  if (configs && config_size > 0) {
    *configs = (EGLConfig)&egl_config_handle;
  }

  *num_config = 1;

  egl_last_error = EGL_SUCCESS;
  return EGL_TRUE;
}
