/*
 * rhitest: an OpenGL frontend, on EGL's surfaceless platform or a hidden
 * window's WGL context.
 *
 * With the compatibility profile, RHITEST_GL_HIDE names extensions that are kept
 * from the core, and RHITEST_GL_NV=4 or 5 poses as a driver with NVIDIA's
 * assembly programs: they are rewritten as ARB ones, a parameter buffer becomes
 * environment parameters, and the draws of an indirect batch are made one by
 * one. That checks everything but whether NVIDIA's own assembler agrees.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License, version 3 or later.
 */
#include <stdio.h>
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

#ifndef GL_FRAGMENT_PROGRAM_PARAMETER_BUFFER_NV
#define GL_FRAGMENT_PROGRAM_PARAMETER_BUFFER_NV 0x8DA4
#endif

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

static retro_proc_address_t gl_real(const char *name)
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

/* --- posing as another driver --- */

#define FAKE_ADDRESS 0x700000000ull

static struct
{
   PFNGLPROGRAMSTRINGARBPROC ProgramString;
   PFNGLPROGRAMENVPARAMETER4FVARBPROC EnvParameter;
   PFNGLGETBUFFERSUBDATAPROC GetBufferSubData;
   PFNGLGETVERTEXATTRIBIVPROC GetVertexAttribiv;
   PFNGLBINDBUFFERPROC BindBuffer;
   char *extensions;
   uint64_t address[2];                         /* vertex, fragment */
   int nv;
   unsigned draws, batches;
} fake;

static const GLubyte *APIENTRY fake_get_string(GLenum name)
{
   const char *hide = getenv("RHITEST_GL_HIDE");
   const char *real = (const char *)glGetString(name);
   char *word;
   size_t length;
   if (name != GL_EXTENSIONS || !real)
      return (const GLubyte *)real;
   if (fake.extensions)
      return (const GLubyte *)fake.extensions;
   length          = strlen(real);
   fake.extensions = (char *)malloc(length + 256);
   fake.extensions[0] = ' ';
   strcpy(fake.extensions + 1, real);
   if (fake.nv >= 4)
      strcat(fake.extensions, " GL_NV_gpu_program4 GL_NV_parameter_buffer_object");
   if (fake.nv >= 5)
      strcat(fake.extensions, " GL_NV_gpu_program5 GL_NV_shader_buffer_load");
   while (hide && *hide)
   {
      char needle[128];
      size_t n = strcspn(hide, ",");
      if (n > sizeof(needle) - 2)
         break;
      needle[0] = ' ';
      memcpy(needle + 1, hide, n);
      needle[n + 1] = '\0';
      for (word = fake.extensions; (word = strstr(word, needle)) != NULL; word++)
      {
         if (word[n + 1] == ' ' || !word[n + 1])
            word[1] = '#';
      }
      hide += n;
      hide += *hide == ',';
   }
   return (const GLubyte *)fake.extensions;
}

static void APIENTRY fake_program_string(GLenum target, GLenum format, GLsizei length, const void *text)
{
   bool vertex      = target == GL_VERTEX_PROGRAM_ARB;
   const char *from = (const char *)text;
   const char *end  = from + length;
   size_t size      = (size_t)length + 4096;
   unsigned n = 0, step = 0, at = 0;            /* what the program's own registers hold */
   char *out, *to;
   if (length < 4 || memcmp(from, "!!NV", 4))
   {
      fake.ProgramString(target, format, length, text);
      return;
   }
   to = out = (char *)malloc(size);
   while (from < end)
   {
      const char *newline = (const char *)memchr(from, '\n', (size_t)(end - from));
      size_t count        = newline ? (size_t)(newline - from) + 1 : (size_t)(end - from);
      char line[256];
      char name;
      unsigned row, index;
      if (count >= sizeof(line))
         host_complain("a program's line is too long");
      count = count < sizeof(line) ? count : sizeof(line) - 1;
      memcpy(line, from, count);
      line[count] = '\0';
      from += count;
      if (!strncmp(line, "!!NV", 4))
         to += sprintf(to, "!!ARB%s1.0\n", vertex ? "vp" : "fp");
      else if (sscanf(line, "MOV.U n.x, %u;", &index) == 1)
         n = index;
      else if (!strncmp(line, "PK64.U step.x, n;", 17))
         step = n;
      else if (!strncmp(line, "ROUND.U n.x, offset.x;", 22))
         n = 0;                                 /* the draw's own, added when it is made */
      else if (!strncmp(line, "ADD.U64 addr.x, addr.x, step.x;", 31))
         at += step;
      else if (sscanf(line, "LOAD.F32X4 %c%u, addr.x;", &name, &row) == 2)
      {
         if (at % 16)
            host_complain("a record's row is not aligned");
         index = at / 16;
         to   += sprintf(to, "PARAM %c%u = program.env[%u];\n", name, row, vertex ? 4 + index : 8 + index - 4);
      }
      else if (sscanf(line, "MOV %c%u, parm[%u];", &name, &row, &index) == 3)
         to += sprintf(to, "PARAM %c%u = program.env[%u];\n", name, row, 8 + index);
      else if (!strncmp(line, "BUFFER4 ", 8) || !strncmp(line, "LONG ", 5) || !strncmp(line, "UINT ", 5)
            || !strncmp(line, "PK64.U addr.x, program.env[30];", 31) || !strncmp(line, "MOV.U n, ", 9)
            || !strncmp(line, "FLAT ATTRIB offset", 18) || !strncmp(line, "ATTRIB offset", 13)
            || !strncmp(line, "MOV result.attrib[0], offset.x;", 31)
            || (sscanf(line, "TEMP %c%u", &name, &row) == 2 && strlen(line) < 12 && (name == 'd' || name == 'm')))
         continue;
      else
         to += sprintf(to, "%s", line);
      if ((size_t)(to - out) + 256 > size)
      {
         host_complain("a program does not fit");
         break;
      }
   }
   fake.ProgramString(target, format, (GLsizei)(to - out), out);
   free(out);
}

static void APIENTRY fake_bind_base(GLenum target, GLuint index, GLuint buffer)
{
   (void)target;
   (void)index;
   (void)buffer;
}

static void APIENTRY fake_buffer_parameters(GLenum target, GLuint buffer, GLuint index, GLsizei count, const GLfloat *params)
{
   GLsizei i;
   if (target != GL_FRAGMENT_PROGRAM_PARAMETER_BUFFER_NV || buffer || index % 4 || count % 4)
      host_complain("glProgramBufferParametersfvNV");
   for (i = 0; i < count / 4; i++)
      fake.EnvParameter(GL_FRAGMENT_PROGRAM_ARB, 8 + index / 4 + (GLuint)i, params + i * 4);
}

static void APIENTRY fake_env_ui(GLenum target, GLuint index, GLuint x, GLuint y, GLuint z, GLuint w)
{
   (void)z;
   (void)w;
   if (index != 30)
      host_complain("glProgramEnvParameterI4uiNV");
   fake.address[target == GL_FRAGMENT_PROGRAM_ARB] = (uint64_t)y << 32 | x;
}

static void APIENTRY fake_resident(GLenum target, GLenum access)
{
   (void)target;
   (void)access;
}

static void APIENTRY fake_buffer_address(GLenum target, GLenum name, uint64_t *params)
{
   (void)target;
   (void)name;
   *params = FAKE_ADDRESS;
}

static void APIENTRY fake_multi_draw(GLenum mode, const void *indirect, GLsizei count, GLsizei stride)
{
   GLint buffer = 0;
   GLsizei i;
   unsigned row;
   fake.GetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
   if (stride || fake.address[0] != fake.address[1])
      host_complain("glMultiDrawArraysIndirect");
   fake.batches++;
   for (i = 0; i < count; i++)
   {
      GLuint command[4];
      GLfloat offset, record[17][4];
      fake.GetBufferSubData(GL_DRAW_INDIRECT_BUFFER, (GLintptr)indirect + i * 16, 16, command);
      fake.BindBuffer(GL_ARRAY_BUFFER, (GLuint)buffer);
      fake.GetBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(command[3] * 4), 4, &offset);
      fake.GetBufferSubData(GL_DRAW_INDIRECT_BUFFER, (GLintptr)(fake.address[0] - FAKE_ADDRESS) + (GLintptr)offset,
            sizeof(record), record);
      if (command[1] != 1)
         host_complain("a draw with other than one instance");
      for (row = 0; row < 17; row++)
         fake.EnvParameter(row < 4 ? GL_VERTEX_PROGRAM_ARB : GL_FRAGMENT_PROGRAM_ARB, row < 4 ? 4 + row : 8 + row - 4,
               record[row]);
      glDrawArrays(mode, (GLint)command[2], (GLsizei)command[0]);
      fake.draws++;
   }
}

static retro_proc_address_t RETRO_CALLCONV gl_proc(const char *name)
{
   static const struct
   {
      const char *name;
      int nv;                                   /* from which program version on */
      union { void (APIENTRY *any)(void); retro_proc_address_t f; } u;
   } functions[] =
   {
#define FAKE(name, nv, function) { name, nv, { (void (APIENTRY *)(void))function } }
      FAKE("glGetString", 0, fake_get_string),
      FAKE("glProgramStringARB", 4, fake_program_string),
      FAKE("glBindBufferBaseNV", 4, fake_bind_base),
      FAKE("glProgramBufferParametersfvNV", 4, fake_buffer_parameters),
      FAKE("glProgramEnvParameterI4uiNV", 5, fake_env_ui),
      FAKE("glMakeBufferResidentNV", 5, fake_resident),
      FAKE("glGetBufferParameterui64vNV", 5, fake_buffer_address),
      FAKE("glMultiDrawArraysIndirect", 5, fake_multi_draw)
#undef FAKE
   };
   unsigned i;
   if (gl.cb.context_type != RETRO_HW_CONTEXT_OPENGL)
      return gl_real(name);
   for (i = 0; i < sizeof(functions) / sizeof(functions[0]); i++)
   {
      if (!strcmp(name, functions[i].name) && fake.nv >= functions[i].nv)
         return functions[i].u.f;
   }
   return gl_real(name);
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
#define LOAD(type, name) gl.name = (type)gl_real("gl" #name)
   LOAD(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers);
   LOAD(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer);
   LOAD(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D);
   LOAD(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers);
   LOAD(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer);
   LOAD(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage);
   LOAD(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer);
   LOAD(PFNGLDEBUGMESSAGECALLBACKPROC, DebugMessageCallback);
#undef LOAD
   fake.nv                = getenv("RHITEST_GL_NV") ? atoi(getenv("RHITEST_GL_NV")) : 0;
   fake.ProgramString     = (PFNGLPROGRAMSTRINGARBPROC)gl_real("glProgramStringARB");
   fake.EnvParameter      = (PFNGLPROGRAMENVPARAMETER4FVARBPROC)gl_real("glProgramEnvParameter4fvARB");
   fake.GetBufferSubData  = (PFNGLGETBUFFERSUBDATAPROC)gl_real("glGetBufferSubData");
   fake.GetVertexAttribiv = (PFNGLGETVERTEXATTRIBIVPROC)gl_real("glGetVertexAttribiv");
   fake.BindBuffer        = (PFNGLBINDBUFFERPROC)gl_real("glBindBuffer");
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
   if (fake.nv >= 5)
      printf("%u draws in %u batches\n", fake.draws, fake.batches);
   free(fake.extensions);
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
