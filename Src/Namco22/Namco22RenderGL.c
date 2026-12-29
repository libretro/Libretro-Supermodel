/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free 
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * Namco22RenderGL.c
 *
 * The renderer of the Namco System 22 for OpenGL: see Namco22RenderGL.h.
 */

#include <stddef.h>
#include <string.h>

#include <retro_miscellaneous.h>

#include "Graphics/GLSLVersion.h"
#include "Graphics/RHI/shaders/glsl.h"
#include "Namco22RenderGL.h"
#include "OSD/Logger.h"

#if defined(ANDROID) || defined(CORE_GLES)
#define SHADER_VERSION "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\nprecision highp usampler2DArray;\n"
#else
#define SHADER_VERSION "#version 410 core\n"
#endif

/* All of the picture */
static const char vertex_all[] =
   "out vec2 v_uv;\n"
   "void main()\n"
   "{\n"
   "   v_uv        = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)) * 2.0;\n"
   "   gl_Position = vec4(v_uv * 2.0 - 1.0, 0.0, 1.0);\n"
   "}\n";

static const struct
{
   const char *name;
   GLint size;
   GLenum type;
   size_t offset;
} fields[] =
{
   { "inVertex",      4, GL_FLOAT,         offsetof(rhi_vertex_t, position) },
   { "inNormal",      3, GL_FLOAT,         offsetof(rhi_vertex_t, normal) },
   { "inTexCoord",    2, GL_FLOAT,         offsetof(rhi_vertex_t, tex_coord) },
   { "inFixedShade",  1, GL_FLOAT,         offsetof(rhi_vertex_t, fixed_shade) },
   { "inFaceNormal",  3, GL_FLOAT,         offsetof(rhi_vertex_t, face_normal) },
   { "inColour",      4, GL_UNSIGNED_BYTE, offsetof(rhi_vertex_t, colour) },
   { "inTextureNP",   1, GL_FLOAT,         offsetof(rhi_vertex_t, texture_np) }
};

static GLuint compile(GLenum type, const char *source)
{
   const GLchar *parts[2];
   const GLuint shader = glCreateShader(type);
   GLint done          = GL_FALSE;

   parts[0]            = SHADER_VERSION;
   parts[1]            = source;
   glShaderSource(shader, 2, parts, NULL);
   glCompileShader(shader);
   glGetShaderiv(shader, GL_COMPILE_STATUS, &done);
   if (!done)
   {
      char log[1024];

      log[0] = '\0';
      glGetShaderInfoLog(shader, sizeof(log), NULL, log);
      ErrorLog("Namco System 22: a shader does not compile: %s", log);
   }
   return shader;
}

static GLuint link(const char *vertex_source, const char *fragment_source)
{
   const GLuint vertex   = compile(GL_VERTEX_SHADER, vertex_source);
   const GLuint fragment = compile(GL_FRAGMENT_SHADER, fragment_source);
   const GLuint program  = glCreateProgram();
   GLint done            = GL_FALSE;
   unsigned i;

   glAttachShader(program, vertex);
   glAttachShader(program, fragment);
   if (vertex_source != vertex_all)
      for (i = 0; i < ARRAY_SIZE(fields); i++)
         glBindAttribLocation(program, i, fields[i].name);
   glLinkProgram(program);
   glDeleteShader(vertex);
   glDeleteShader(fragment);
   glGetProgramiv(program, GL_LINK_STATUS, &done);
   if (done)
   {
      glUseProgram(program);
      glUniform1i(glGetUniformLocation(program, "textureBank"), 0);
      if (vertex_source == vertex_all)
         glUniform1i(glGetUniformLocation(program, "tex0"), 1);
      else
         glUniformBlockBinding(program, glGetUniformBlockIndex(program, "View"), 0);
      glUseProgram(0);
      return program;
   }
   ErrorLog("Namco System 22: the shaders cannot be used here.");
   glDeleteProgram(program);
   return 0;
}

bool namco22_gl_init(namco22_gl_t *gl)
{
   unsigned i;

   memset(gl, 0, sizeof(*gl));
   gl->programs[0] = link(glsl_namco22_vert, glsl_namco22_frag);
   gl->programs[1] = link(vertex_all, glsl_namco22_mix_frag);
   if (!gl->programs[0] || !gl->programs[1])
   {
      namco22_gl_free(gl);
      return false;
   }

   glGenTextures(1, &gl->bank);
   glBindTexture(GL_TEXTURE_2D_ARRAY, gl->bank);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
   glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_R16UI, RHI_BANK_WIDTH, RHI_BANK_HEIGHT, RHI_NAMCO22_PAGES, 0, GL_RED_INTEGER,
         GL_UNSIGNED_SHORT, NULL);
   glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

   glGenBuffers(1, &gl->view);
   glGenBuffers(1, &gl->vertices);
   glGenVertexArrays(1, &gl->empty_vao);
   glGenVertexArrays(1, &gl->vao);
   glBindVertexArray(gl->vao);
   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   for (i = 0; i < ARRAY_SIZE(fields); i++)
   {
      glEnableVertexAttribArray(i);
      glVertexAttribPointer(i, fields[i].size, fields[i].type, fields[i].type != GL_FLOAT, sizeof(rhi_vertex_t),
            (const GLvoid *)fields[i].offset);
   }
   glBindVertexArray(0);
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   return true;
}

static void free_scene(namco22_gl_t *gl)
{
   glDeleteFramebuffers(1, &gl->framebuffer);
   glDeleteTextures(1, &gl->colour);
   glDeleteRenderbuffers(1, &gl->depth);
   gl->framebuffer = 0;
   gl->colour      = 0;
   gl->depth       = 0;
}

void namco22_gl_free(namco22_gl_t *gl)
{
   free_scene(gl);
   glDeleteProgram(gl->programs[0]);
   glDeleteProgram(gl->programs[1]);
   glDeleteTextures(1, &gl->bank);
   glDeleteBuffers(1, &gl->vertices);
   glDeleteBuffers(1, &gl->view);
   glDeleteVertexArrays(1, &gl->vao);
   glDeleteVertexArrays(1, &gl->empty_vao);
   memset(gl, 0, sizeof(*gl));
}

bool namco22_gl_resize(namco22_gl_t *gl, unsigned width, unsigned height)
{
   bool complete;

   free_scene(gl);
   gl->width  = width;
   gl->height = height;
   glGenTextures(1, &gl->colour);
   glBindTexture(GL_TEXTURE_2D, gl->colour);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)width, (GLsizei)height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   glBindTexture(GL_TEXTURE_2D, 0);
   glGenRenderbuffers(1, &gl->depth);
   glBindRenderbuffer(GL_RENDERBUFFER, gl->depth);
   glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, (GLsizei)width, (GLsizei)height);
   glBindRenderbuffer(GL_RENDERBUFFER, 0);
   glGenFramebuffers(1, &gl->framebuffer);
   glBindFramebuffer(GL_FRAMEBUFFER, gl->framebuffer);
   glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl->colour, 0);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gl->depth);
   complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
   glBindFramebuffer(GL_FRAMEBUFFER, 0);
   if (!complete)
      ErrorLog("Namco System 22: no framebuffer of %ux%u.", width, height);
   return complete;
}

void namco22_gl_upload(namco22_gl_t *gl, unsigned page, unsigned row, unsigned count, const uint16_t *data)
{
   glBindTexture(GL_TEXTURE_2D_ARRAY, gl->bank);
   glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
   glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, (GLint)row, (GLint)page, RHI_BANK_WIDTH, (GLsizei)count, 1, GL_RED_INTEGER,
         GL_UNSIGNED_SHORT, data);
   glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
   glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

rhi_vertex_t *namco22_gl_map(namco22_gl_t *gl, unsigned count)
{
   const GLsizeiptr size = (GLsizeiptr)(count * sizeof(rhi_vertex_t));
   rhi_vertex_t *vertices;

   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   glBufferData(GL_ARRAY_BUFFER, size, NULL, GL_STREAM_DRAW);
   vertices = (rhi_vertex_t *)glMapBufferRange(GL_ARRAY_BUFFER, 0, size, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   return vertices;
}

bool namco22_gl_unmap(namco22_gl_t *gl)
{
   bool there;

   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   there = glUnmapBuffer(GL_ARRAY_BUFFER) != GL_FALSE;
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   return there;
}

void namco22_gl_begin(namco22_gl_t *gl)
{
   glBindFramebuffer(GL_FRAMEBUFFER, gl->framebuffer);
   glDisable(GL_STENCIL_TEST);
   glDisable(GL_SCISSOR_TEST);
   glDisable(GL_CULL_FACE);
   glDisable(GL_BLEND);
   glDepthMask(GL_TRUE);
   glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
   glEnable(GL_DEPTH_TEST);
   glDepthFunc(GL_GEQUAL);
   glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
   glClear(GL_COLOR_BUFFER_BIT);
   glActiveTexture(GL_TEXTURE0);
   glBindTexture(GL_TEXTURE_2D_ARRAY, gl->bank);
   glUseProgram(gl->programs[0]);
   glBindVertexArray(gl->vao);
}

void namco22_gl_pass(void)
{
   glClearDepth(0.0);
   glClear(GL_DEPTH_BUFFER_BIT);
}

void namco22_gl_view(namco22_gl_t *gl, const rhi_view_t *view, const rhi_rect_t *viewport)
{
   glBindBuffer(GL_UNIFORM_BUFFER, gl->view);
   glBufferData(GL_UNIFORM_BUFFER, sizeof(*view), view, GL_STREAM_DRAW);
   glBindBuffer(GL_UNIFORM_BUFFER, 0);
   glBindBufferBase(GL_UNIFORM_BUFFER, 0, gl->view);
   glViewport(viewport->x, viewport->y, viewport->width, viewport->height);
}

void namco22_gl_draw(uint32_t bits, unsigned first, unsigned count)
{
   if (bits & RHI_BIT_BLENDED)
   {
      glEnable(GL_BLEND);
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
   }
   else if (bits & RHI_BIT_ONLY_ALPHA)
      glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
   glDrawArrays(GL_TRIANGLES, (GLint)first, (GLsizei)count);
   glDisable(GL_BLEND);
   glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

void namco22_gl_end(namco22_gl_t *gl, GLuint target)
{
   glDisable(GL_DEPTH_TEST);
   glBindFramebuffer(GL_FRAMEBUFFER, target);
   glViewport(0, 0, (GLsizei)gl->width, (GLsizei)gl->height);
   glUseProgram(gl->programs[1]);
   glActiveTexture(GL_TEXTURE1);
   glBindTexture(GL_TEXTURE_2D, gl->colour);
   glBindVertexArray(gl->empty_vao);
   glDrawArrays(GL_TRIANGLES, 0, 3);
   glBindVertexArray(0);
   glUseProgram(0);
   glBindTexture(GL_TEXTURE_2D, 0);
   glActiveTexture(GL_TEXTURE0);
   glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   glDepthFunc(GL_LESS);
   glEnable(GL_SCISSOR_TEST);
}
