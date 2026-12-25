/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * libretroUI.c
 *
 * The other renderers have this built in, so all there is here is OpenGL's.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "Graphics/GLSLVersion.h"
#include "Graphics/Render2D.h"
#include "gl_api.h"
#include "libretroUI.h"

static GLuint program;
static GLint  place_location;
static GLuint vao;
static GLuint buffers[2];              /* vertices and indices */
static GLuint textures[RHI_UI_TEXTURES];

void ui_init(void)
{
   static const char *const vertex_shader[] =
   {
      GLSL_VERSION_3D,
      "uniform vec4 place;\n"          /* scale, offset */
      "layout(location = 0) in vec2 position;\n"
      "layout(location = 1) in vec2 uv;\n"
      "layout(location = 2) in vec4 colour;\n"
      "out vec2 fs_uv;\n"
      "out vec4 fs_colour;\n"
      "void main(void)\n"
      "{\n"
      "   gl_Position = vec4(position * place.xy + place.zw, 0.0, 1.0);\n"
      "   fs_uv = uv;\n"
      "   fs_colour = colour;\n"
      "}\n"
   };
   static const char *const fragment_shader[] =
   {
      GLSL_VERSION_3D,
      "uniform sampler2D ui_texture;\n"   /* unit 0, as uniforms start out */
      "in vec2 fs_uv;\n"
      "in vec4 fs_colour;\n"
      "out vec4 fragment;\n"
      "void main(void)\n"
      "{\n"
      "   fragment = fs_colour * texture(ui_texture, fs_uv);\n"
      "}\n"
   };
   static const uint32_t white = 0xFFFFFFFF;

   if (g_rhi || program)
      return;
   program        = gl_program_load(vertex_shader, ARRAY_SIZE(vertex_shader), fragment_shader, ARRAY_SIZE(fragment_shader));
   place_location = glGetUniformLocation(program, "place");

   glGenVertexArrays(1, &vao);
   glGenBuffers(2, buffers);
   glBindVertexArray(vao);
   glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
   glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
   glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(rhi_ui_vertex_t), (const GLvoid *)offsetof(rhi_ui_vertex_t, x));
   glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(rhi_ui_vertex_t), (const GLvoid *)offsetof(rhi_ui_vertex_t, u));
   glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(rhi_ui_vertex_t), (const GLvoid *)offsetof(rhi_ui_vertex_t, colour));
   glEnableVertexAttribArray(0);
   glEnableVertexAttribArray(1);
   glEnableVertexAttribArray(2);
   glBindVertexArray(0);
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   ui_texture(RHI_UI_WHITE, 1, 1, &white);
}

void ui_free(void)
{
   if (!program)
      return;
   glDeleteProgram(program);
   glDeleteVertexArrays(1, &vao);
   glDeleteBuffers(2, buffers);
   glDeleteTextures(RHI_UI_TEXTURES, textures);
   program = 0;
   memset(textures, 0, sizeof(textures));
}

void ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels)
{
   if (g_rhi)
   {
      g_rhi->ui_texture(slot, width, height, texels);
      return;
   }
   if (!textures[slot])
      glGenTextures(1, &textures[slot]);
   glBindTexture(GL_TEXTURE_2D, textures[slot]);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)width, (GLsizei)height, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   glBindTexture(GL_TEXTURE_2D, 0);
}

void ui_draw(const rhi_ui_t *ui, unsigned output_height)
{
   const int height = (int)output_height;

   if (g_rhi)
   {
      g_rhi->ui_draw(ui);
      return;
   }

   glDisable(GL_DEPTH_TEST);
   glDisable(GL_CULL_FACE);
   if (ui->blend)
   {
      glEnable(GL_BLEND);
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
   }
   else
      glDisable(GL_BLEND);
   glEnable(GL_SCISSOR_TEST);
   glViewport(ui->viewport.x, height - ui->viewport.y - ui->viewport.height, ui->viewport.width, ui->viewport.height);
   glScissor(ui->scissor.x, height - ui->scissor.y - ui->scissor.height, ui->scissor.width, ui->scissor.height);

   glActiveTexture(GL_TEXTURE0);
   glBindTexture(GL_TEXTURE_2D, textures[ui->texture]);
   glUseProgram(program);
   glUniform4f(place_location, ui->scale[0] * 2.0f, ui->scale[1] * -2.0f,
         ui->offset[0] * 2.0f - 1.0f, 1.0f - ui->offset[1] * 2.0f);
   glBindVertexArray(vao);
   glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
   glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(ui->vertex_count * sizeof(*ui->vertices)), ui->vertices, GL_STREAM_DRAW);
   if (ui->index_count)
   {
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(ui->index_count * sizeof(*ui->indices)), ui->indices, GL_STREAM_DRAW);
      glDrawElements(GL_TRIANGLES, (GLsizei)ui->index_count, GL_UNSIGNED_SHORT, NULL);
   }
   else
      glDrawArrays(GL_TRIANGLES, 0, (GLsizei)ui->vertex_count);
   glBindVertexArray(0);
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   glUseProgram(0);
   glBindTexture(GL_TEXTURE_2D, 0);
   glDisable(GL_SCISSOR_TEST);
   glDisable(GL_BLEND);
}
