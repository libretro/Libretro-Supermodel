/*
 * rhitest: an OpenGL frontend, on EGL's surfaceless platform or a hidden
 * window's WGL context.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif
#include <GL/gl.h>
#include <GL/glext.h>

#include "host.h"

#ifndef APIENTRYP
#define APIENTRYP APIENTRY *
#endif

#define FRAMEBUFFERS 2

static struct
{
   PFNGLGENFRAMEBUFFERSPROC GenFramebuffers;
   PFNGLBINDFRAMEBUFFERPROC BindFramebuffer;
   PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D;
   PFNGLGENRENDERBUFFERSPROC GenRenderbuffers;
   PFNGLBINDRENDERBUFFERPROC BindRenderbuffer;
   PFNGLRENDERBUFFERSTORAGEPROC RenderbufferStorage;
   PFNGLFRAMEBUFFERRENDERBUFFERPROC FramebufferRenderbuffer;
   PFNGLDEBUGMESSAGECALLBACKPROC DebugMessageCallback;
   GLuint fbo[FRAMEBUFFERS];
   unsigned current;
   bool depth;
   struct retro_hw_render_callback cb;
} gl;

static retro_proc_address_t RETRO_CALLCONV gl_proc(const char *name)
{
#ifdef _WIN32
   union { PROC f; retro_proc_address_t p; } u;
   u.f = wglGetProcAddress(name);
   if (!u.f)
      u.f = (PROC)GetProcAddress(GetModuleHandleA("opengl32.dll"), name);
   return u.p;
#else
   return (retro_proc_address_t)eglGetProcAddress(name);
#endif
}

static uintptr_t RETRO_CALLCONV gl_framebuffer(void)
{
   return gl.fbo[gl.current];
}

static bool gl_context(bool core, unsigned major, unsigned minor)
{
#ifdef _WIN32
   typedef HGLRC (WINAPI *create_attribs_t)(HDC, HGLRC, const int *);
   PIXELFORMATDESCRIPTOR pfd;
   union { PROC f; create_attribs_t c; } u;
   int attribs[8];
   HWND window = CreateWindowA("STATIC", "rhitest", WS_OVERLAPPED, 0, 0, 16, 16, NULL, NULL, GetModuleHandleA(NULL), NULL);
   HDC dc      = GetDC(window);
   HGLRC rc;
   memset(&pfd, 0, sizeof(pfd));
   pfd.nSize      = sizeof(pfd);
   pfd.nVersion   = 1;
   pfd.dwFlags    = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL;
   pfd.cColorBits = 32;
   if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd))
      return false;
   rc = wglCreateContext(dc);
   if (!rc || !wglMakeCurrent(dc, rc))
      return false;
   if (!core)
      return true;
   u.f = wglGetProcAddress("wglCreateContextAttribsARB");
   if (!u.f)
      return false;
   attribs[0] = 0x2091; /* WGL_CONTEXT_MAJOR_VERSION_ARB */
   attribs[1] = (int)major;
   attribs[2] = 0x2092;
   attribs[3] = (int)minor;
   attribs[4] = 0x9126; /* WGL_CONTEXT_PROFILE_MASK_ARB */
   attribs[5] = 1;
   attribs[6] = 0;
   rc = u.c(dc, NULL, attribs);
   return rc && wglMakeCurrent(dc, rc);
#else
   PFNEGLGETPLATFORMDISPLAYEXTPROC platform =
      (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
   EGLDisplay display;
   EGLConfig config;
   EGLContext context;
   EGLint count = 0;
   EGLint config_attribs[5];
   EGLint attribs[9];
   if (!platform)
      return false;
   display = platform(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
   if (!eglInitialize(display, NULL, NULL) || !eglBindAPI(EGL_OPENGL_API))
      return false;
   config_attribs[0] = EGL_SURFACE_TYPE;
   config_attribs[1] = EGL_PBUFFER_BIT;
   config_attribs[2] = EGL_RENDERABLE_TYPE;
   config_attribs[3] = EGL_OPENGL_BIT;
   config_attribs[4] = EGL_NONE;
   eglChooseConfig(display, config_attribs, &config, 1, &count);
   attribs[0] = EGL_CONTEXT_MAJOR_VERSION;
   attribs[1] = (EGLint)major;
   attribs[2] = EGL_CONTEXT_MINOR_VERSION;
   attribs[3] = (EGLint)minor;
   attribs[4] = EGL_CONTEXT_OPENGL_PROFILE_MASK;
   attribs[5] = core ? EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT : EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT;
   attribs[6] = EGL_CONTEXT_OPENGL_DEBUG;
   attribs[7] = getenv("RHITEST_GL_DEBUG") ? EGL_TRUE : EGL_FALSE;
   attribs[8] = EGL_NONE;
   context = count ? eglCreateContext(display, config, EGL_NO_CONTEXT, attribs) : EGL_NO_CONTEXT;
   return context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
#endif
}

static void APIENTRY gl_message(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length,
      const GLchar *message, const void *user)
{
   (void)source;
   (void)id;
   (void)severity;
   (void)length;
   (void)user;
   if (type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR)
      host_complain(message);
}

static bool gl_request(struct retro_hw_render_callback *cb)
{
   if (cb->context_type != RETRO_HW_CONTEXT_OPENGL_CORE)
      return false;
   cb->get_current_framebuffer = gl_framebuffer;
   cb->get_proc_address        = gl_proc;
   gl.cb = *cb;
   return true;
}

static bool gl_compat_request(struct retro_hw_render_callback *cb)
{
   if (cb->context_type != RETRO_HW_CONTEXT_OPENGL)
      return false;
   cb->get_current_framebuffer = gl_framebuffer;
   cb->get_proc_address        = gl_proc;
   gl.cb = *cb;
   return true;
}

static bool gl_open(unsigned max_width, unsigned max_height)
{
   unsigned i;
   bool core = gl.cb.context_type == RETRO_HW_CONTEXT_OPENGL_CORE;
   if (!gl_context(core, core ? gl.cb.version_major : 3, core ? gl.cb.version_minor : 0))
      return false;
#define LOAD(type, name) gl.name = (type)gl_proc("gl" #name)
   LOAD(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers);
   LOAD(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer);
   LOAD(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D);
   LOAD(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers);
   LOAD(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer);
   LOAD(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage);
   LOAD(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer);
   LOAD(PFNGLDEBUGMESSAGECALLBACKPROC, DebugMessageCallback);
#undef LOAD
   if (gl.DebugMessageCallback && getenv("RHITEST_GL_DEBUG"))
   {
      gl.DebugMessageCallback(gl_message, NULL);
      glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
   }
   gl.GenFramebuffers(FRAMEBUFFERS, gl.fbo);
   for (i = 0; i < FRAMEBUFFERS; i++)
   {
      GLuint texture, renderbuffer;
      glGenTextures(1, &texture);
      glBindTexture(GL_TEXTURE_2D, texture);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)max_width, (GLsizei)max_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
      glBindTexture(GL_TEXTURE_2D, 0);
      gl.BindFramebuffer(GL_FRAMEBUFFER, gl.fbo[i]);
      gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
      if (gl.cb.depth)
      {
         gl.GenRenderbuffers(1, &renderbuffer);
         gl.BindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
         gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, (GLsizei)max_width, (GLsizei)max_height);
         gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, renderbuffer);
      }
   }
   gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
   return true;
}

static void gl_frame_begin(void)
{
   gl.current = (gl.current + 1) % FRAMEBUFFERS;
}

static void gl_frame_end(unsigned width, unsigned height)
{
   unsigned char *pixels = (unsigned char *)malloc((size_t)width * height * 4);
   GLenum error          = glGetError();
   if (error)
      host_complain("glGetError");
   gl.BindFramebuffer(GL_FRAMEBUFFER, gl.fbo[gl.current]);
   glPixelStorei(GL_PACK_ALIGNMENT, 1);
   glReadPixels(0, 0, (GLsizei)width, (GLsizei)height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
   host_picture(pixels + (size_t)width * (height - 1) * 4, width, height, -(ptrdiff_t)(width * 4), false);
   free(pixels);
}

static void gl_close(void)
{
}

const host_api_t host_gl =
{
   "glcore", RETRO_HW_CONTEXT_OPENGL_CORE, gl_request, NULL, NULL, gl_open, NULL,
   gl_frame_begin, gl_frame_end, gl_close
};

const host_api_t host_gl_compat =
{
   "gl", RETRO_HW_CONTEXT_OPENGL, gl_compat_request, NULL, NULL, gl_open, NULL,
   gl_frame_begin, gl_frame_end, gl_close
};
