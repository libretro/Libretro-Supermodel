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
 * Model2RenderGL.c
 *
 * The renderer of the Model 2 for OpenGL: see Model2RenderGL.h.
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <retro_miscellaneous.h>

#include "Graphics/GLSLVersion.h"
#include "Graphics/RHI/shaders/glsl.h"
#include "Model2RenderGL.h"
#include "OSD/Logger.h"

#if defined(ANDROID) || defined(CORE_GLES)
#define SHADER_VERSION "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp usampler2DArray;\n"
#else
#define SHADER_VERSION "#version 410 core\n"
#endif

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
      ErrorLog("Model 2: a shader does not compile: %s", log);
   }
   return shader;
}

bool model2_gl_init(model2_gl_t *gl, unsigned rows)
{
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
   const GLuint vertex   = compile(GL_VERTEX_SHADER, glsl_model2_vert);
   const GLuint fragment = compile(GL_FRAGMENT_SHADER, glsl_model2_frag);
   GLint done            = GL_FALSE;
   unsigned i;

   memset(gl, 0, sizeof(*gl));
   gl->program           = glCreateProgram();
   glAttachShader(gl->program, vertex);
   glAttachShader(gl->program, fragment);
   for (i = 0; i < ARRAY_SIZE(fields); i++)
      glBindAttribLocation(gl->program, i, fields[i].name);
   glLinkProgram(gl->program);
   glDeleteShader(vertex);
   glDeleteShader(fragment);
   glGetProgramiv(gl->program, GL_LINK_STATUS, &done);
   if (!done)
   {
      ErrorLog("Model 2: the shaders cannot be used here.");
      glDeleteProgram(gl->program);
      gl->program = 0;
      return false;
   }
   glUseProgram(gl->program);
   glUniform1i(glGetUniformLocation(gl->program, "textureBank"), 0);
   glUniformBlockBinding(gl->program, glGetUniformBlockIndex(gl->program, "View"), 0);
   glUseProgram(0);

   glGenTextures(1, &gl->bank);
   glBindTexture(GL_TEXTURE_2D_ARRAY, gl->bank);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
   glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_R16UI, RHI_BANK_WIDTH, (GLsizei)rows, 2, 0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, NULL);
   glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

   glGenBuffers(1, &gl->view);
   glGenBuffers(1, &gl->vertices);
   glGenVertexArrays(1, &gl->vao);
   glBindVertexArray(gl->vao);
   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   for (i = 0; i < ARRAY_SIZE(fields); i++)
   {
      glEnableVertexAttribArray(i);
      glVertexAttribPointer(i, fields[i].size, fields[i].type, fields[i].type != GL_FLOAT, sizeof(rhi_vertex_t),
            (const GLvoid*)fields[i].offset);
   }
   glBindVertexArray(0);
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   return true;
}

void model2_gl_free(model2_gl_t *gl)
{
   glDeleteProgram(gl->program);
   glDeleteTextures(1, &gl->bank);
   glDeleteBuffers(1, &gl->vertices);
   glDeleteBuffers(1, &gl->view);
   glDeleteVertexArrays(1, &gl->vao);
   memset(gl, 0, sizeof(*gl));
}

void model2_gl_upload(model2_gl_t *gl, unsigned page, unsigned row, unsigned count, const uint16_t *data)
{
   glBindTexture(GL_TEXTURE_2D_ARRAY, gl->bank);
   glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
   glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, (GLint)row, (GLint)page, RHI_BANK_WIDTH, (GLsizei)count, 1, GL_RED_INTEGER,
         GL_UNSIGNED_SHORT, data);
   glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

rhi_vertex_t *model2_gl_map(model2_gl_t *gl, unsigned count)
{
   const GLsizeiptr size = (GLsizeiptr)(count * sizeof(rhi_vertex_t));

   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   glBufferData(GL_ARRAY_BUFFER, size, NULL, GL_STREAM_DRAW);
   return (rhi_vertex_t*)glMapBufferRange(GL_ARRAY_BUFFER, 0, size, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
}

void model2_gl_draw(model2_gl_t *gl, unsigned count, const rhi_view_t *view, const rhi_rect_t *viewport, GLuint target)
{
   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   if (!glUnmapBuffer(GL_ARRAY_BUFFER) || !count)
   {
      glBindBuffer(GL_ARRAY_BUFFER, 0);
      return;
   }
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   glBindBuffer(GL_UNIFORM_BUFFER, gl->view);
   glBufferData(GL_UNIFORM_BUFFER, sizeof(*view), view, GL_STREAM_DRAW);
   glBindBuffer(GL_UNIFORM_BUFFER, 0);
   glBindBufferBase(GL_UNIFORM_BUFFER, 0, gl->view);

   if (target)
      glBindFramebuffer(GL_FRAMEBUFFER, target);
   glViewport(viewport->x, viewport->y, viewport->width, viewport->height);
   glDisable(GL_DEPTH_TEST);
   glDisable(GL_STENCIL_TEST);
   glDisable(GL_SCISSOR_TEST);
   glDisable(GL_CULL_FACE);
   glDisable(GL_BLEND);
   glActiveTexture(GL_TEXTURE0);
   glBindTexture(GL_TEXTURE_2D_ARRAY, gl->bank);
   glUseProgram(gl->program);
   glBindVertexArray(gl->vao);
   glDrawArrays(GL_TRIANGLES, 0, (GLsizei)count);
   glBindVertexArray(0);
   glUseProgram(0);
   glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
   glEnable(GL_SCISSOR_TEST);
   if (target)
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
