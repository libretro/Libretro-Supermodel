/*
 * OpenGL declarations for the core, on every platform.
 * Entry points are loaded with glsym from libretro-common.
 */

#ifndef SUPERMODEL_LIBRETRO_GL_API_H
#define SUPERMODEL_LIBRETRO_GL_API_H

#include <glsym/glsym.h>

/* Fallback for GLAPIENTRY — should be defined by <GL/gl.h> from glsym,
   but some MinGW cross-compile environments may not propagate it */
#ifndef GLAPIENTRY
#  ifdef _WIN32
#    define GLAPIENTRY __stdcall
#  else
#    define GLAPIENTRY
#  endif
#endif

#ifdef _WIN32
/* windows.h (included by the glsym chain above) pollutes the namespace with
   macros that shadow C++ class method names used in Supermodel.  Undef the
   known offenders. */
#undef interface
#undef DeleteFile
#undef GetMessage
#undef LoadImage
#undef MessageBox
#undef PlaySound
#undef SendMessage
#undef PostMessage
#undef LoadLibrary
#undef GetObject
#undef DrawText
#endif

#if defined(CORE_GLES)
/* Desktop GL → GLES3 compatibility shims for RPi/GLES builds */
#ifndef GL_LINES_ADJACENCY
#  ifdef GL_LINES_ADJACENCY_EXT
#    define GL_LINES_ADJACENCY GL_LINES_ADJACENCY_EXT
#  else
#    define GL_LINES_ADJACENCY 0x000A
#  endif
#endif
#ifndef GL_BGRA
#  ifdef GL_BGRA_EXT
#    define GL_BGRA GL_BGRA_EXT
#  else
#    define GL_BGRA GL_RGBA
#  endif
#endif
#define glClearDepth(d)    glClearDepthf((GLfloat)(d))
#define glDrawBuffer(buf)  (void)(buf)   /* GLES: default FBO always draws to back buffer */
#endif

#endif /* SUPERMODEL_LIBRETRO_GL_API_H */
