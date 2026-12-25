/* Legacy3D without a GPU: which textures it decodes when, and what it draws of
 * scenes with models and lists that do not end, nodes and viewports that go
 * round, and more models than its cache has room for. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Graphics/Legacy3D/Legacy3D.h"
#include "Graphics/Render2D.h"
#include "OSD/Logger.h"
#include "OSD/libretro/gl_api.h"
#include <streams/file_stream.h>

static unsigned failures;
#define CHECK(what) do { if (!(what)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #what); failures++; } } while (0)

void InfoLog(const char *fmt, ...) { (void)fmt; }
enum Result ErrorLog(const char *fmt, ...) { (void)fmt; return FAIL; }
void DebugLogMessage(const char *fmt, ...) { (void)fmt; }
int64_t filestream_read_file(const char *path, void **buf, int64_t *len) { (void)path; (void)buf; (void)len; return 0; }

/* What there is of OpenGL */

#define MAX_DRAWS 4096
static struct
{
   int count;
   float matrix[16];
   bool blend;
} draws[MAX_DRAWS];
static unsigned num_draws, num_decoded, last_texture[4];
static float model_matrix[16];
static bool blend;

GLuint gl_program_load(const char *const *vertex, unsigned vertex_count, const char *const *fragment,
      unsigned fragment_count)
{ (void)vertex; (void)vertex_count; (void)fragment; (void)fragment_count; return 1; }

void APIENTRY glBindTexture(GLenum a, GLuint b) { (void)a; (void)b; }
void APIENTRY glBlendFunc(GLenum a, GLenum b) { (void)a; (void)b; }
void APIENTRY glClear(GLbitfield a) { (void)a; }
void APIENTRY glClearColor(GLclampf a, GLclampf b, GLclampf c, GLclampf d) { (void)a; (void)b; (void)c; (void)d; }
void APIENTRY glClearDepth(GLclampd a) { (void)a; }
void APIENTRY glCullFace(GLenum a) { (void)a; }
void APIENTRY glDeleteTextures(GLsizei a, const GLuint *b) { (void)a; (void)b; }
void APIENTRY glDepthFunc(GLenum a) { (void)a; }
void APIENTRY glDepthMask(GLboolean a) { (void)a; }
void APIENTRY glDisable(GLenum a) { if (a == GL_BLEND) blend = false; }
void APIENTRY glEnable(GLenum a) { if (a == GL_BLEND) blend = true; }
void APIENTRY glFrontFace(GLenum a) { (void)a; }
void APIENTRY glGenTextures(GLsizei n, GLuint *names) { while (n-- > 0) names[n] = 1; }
GLenum APIENTRY glGetError(void) { return GL_NO_ERROR; }
void APIENTRY glGetIntegerv(GLenum a, GLint *value) { *value = a == GL_MAX_TEXTURE_SIZE ? 8192 : 16; }
void APIENTRY glPixelStorei(GLenum a, GLint b) { (void)a; (void)b; }
void APIENTRY glStencilFunc(GLenum a, GLint b, GLuint c) { (void)a; (void)b; (void)c; }
void APIENTRY glStencilMask(GLuint a) { (void)a; }
void APIENTRY glStencilOp(GLenum a, GLenum b, GLenum c) { (void)a; (void)b; (void)c; }
void APIENTRY glTexImage2D(GLenum a, GLint b, GLint c, GLsizei d, GLsizei e, GLint f, GLenum g, GLenum h, const GLvoid *i)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; }
void APIENTRY glTexParameteri(GLenum a, GLenum b, GLint c) { (void)a; (void)b; (void)c; }
void APIENTRY glTexSubImage2D(GLenum a, GLint b, GLint x, GLint y, GLsizei width, GLsizei height, GLenum c, GLenum d,
      const GLvoid *texels)
{
   (void)a; (void)b; (void)x; (void)y; (void)c; (void)d;
   num_decoded++;
   last_texture[0] = (unsigned)width;
   last_texture[1] = (unsigned)height;
   last_texture[2] = ((const UINT8 *)texels)[0];
   last_texture[3] = ((const UINT8 *)texels)[3];
}
void APIENTRY glViewport(GLint a, GLint b, GLsizei c, GLsizei d) { (void)a; (void)b; (void)c; (void)d; }
void APIENTRY glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
   (void)mode;
   (void)first;
   if (num_draws < MAX_DRAWS)
   {
      draws[num_draws].count = count;
      draws[num_draws].blend = blend;
      memcpy(draws[num_draws].matrix, model_matrix, sizeof(model_matrix));
      num_draws++;
   }
}

static void APIENTRY enum_stub(GLenum a) { (void)a; }
static void APIENTRY bind_stub(GLenum a, GLuint b) { (void)a; (void)b; }
static void APIENTRY data_stub(GLenum a, GLsizeiptr b, const GLvoid *c, GLenum d) { (void)a; (void)b; (void)c; (void)d; }
static void APIENTRY sub_data_stub(GLenum a, GLintptr offset, GLsizeiptr size, const GLvoid *b)
{
   (void)a; (void)b;
   CHECK((size_t)(offset + size) <= 700000 * 26 * sizeof(float));     /* the larger of the two buffers */
}
static void APIENTRY delete_stub(GLsizei a, const GLuint *b) { (void)a; (void)b; }
static void APIENTRY uint_stub(GLuint a) { (void)a; }
static void APIENTRY gen_stub(GLsizei n, GLuint *names) { while (n-- > 0) names[n] = 1; }
static GLint APIENTRY attrib_stub(GLuint a, const GLchar *name) { (void)a; (void)name; return 1; }
static GLint APIENTRY uniform_stub(GLuint a, const GLchar *name)
{
   (void)a;
   if (!strncmp(name, "textureMap", 10))
      return name[10] ? -1 : 3;
   return !strcmp(name, "modelViewMatrix") ? 2 : 1;
}
static void APIENTRY program_stub(GLuint a, GLenum b, GLint *value) { (void)a; (void)b; *value = GL_TRUE; }
static void APIENTRY uniform1f_stub(GLint a, GLfloat b) { (void)a; (void)b; }
static void APIENTRY uniform1i_stub(GLint a, GLint b) { (void)a; (void)b; }
static void APIENTRY uniformfv_stub(GLint a, GLsizei b, const GLfloat *c) { (void)a; (void)b; (void)c; }
static void APIENTRY matrix_stub(GLint loc, GLsizei b, GLboolean c, const GLfloat *matrix)
{
   (void)b; (void)c;
   if (loc == 2)
      memcpy(model_matrix, matrix, sizeof(model_matrix));
}
static void APIENTRY pointer_stub(GLuint a, GLint b, GLenum c, GLboolean d, GLsizei e, const GLvoid *f)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; }

RGLSYMGLACTIVETEXTUREPROC __rglgen_glActiveTexture                       = enum_stub;
RGLSYMGLBINDBUFFERPROC __rglgen_glBindBuffer                             = bind_stub;
RGLSYMGLBINDFRAMEBUFFERPROC __rglgen_glBindFramebuffer                   = bind_stub;
RGLSYMGLBUFFERDATAPROC __rglgen_glBufferData                             = data_stub;
RGLSYMGLBUFFERSUBDATAPROC __rglgen_glBufferSubData                       = sub_data_stub;
RGLSYMGLDELETEBUFFERSPROC __rglgen_glDeleteBuffers                       = delete_stub;
RGLSYMGLDELETEPROGRAMPROC __rglgen_glDeleteProgram                       = uint_stub;
RGLSYMGLDISABLEVERTEXATTRIBARRAYPROC __rglgen_glDisableVertexAttribArray = uint_stub;
RGLSYMGLENABLEVERTEXATTRIBARRAYPROC __rglgen_glEnableVertexAttribArray   = uint_stub;
RGLSYMGLGENBUFFERSPROC __rglgen_glGenBuffers                             = gen_stub;
RGLSYMGLGETATTRIBLOCATIONPROC __rglgen_glGetAttribLocation               = attrib_stub;
RGLSYMGLGETPROGRAMIVPROC __rglgen_glGetProgramiv                         = program_stub;
RGLSYMGLGETUNIFORMLOCATIONPROC __rglgen_glGetUniformLocation             = uniform_stub;
RGLSYMGLUNIFORM1FPROC __rglgen_glUniform1f                               = uniform1f_stub;
RGLSYMGLUNIFORM1IPROC __rglgen_glUniform1i                               = uniform1i_stub;
RGLSYMGLUNIFORM2FVPROC __rglgen_glUniform2fv                             = uniformfv_stub;
RGLSYMGLUNIFORM3FVPROC __rglgen_glUniform3fv                             = uniformfv_stub;
RGLSYMGLUNIFORM4FVPROC __rglgen_glUniform4fv                             = uniformfv_stub;
RGLSYMGLUNIFORMMATRIX4FVPROC __rglgen_glUniformMatrix4fv                 = matrix_stub;
RGLSYMGLUSEPROGRAMPROC __rglgen_glUseProgram                             = uint_stub;
RGLSYMGLVERTEXATTRIBPOINTERPROC __rglgen_glVertexAttribPointer           = pointer_stub;

/* Scenes */

static UINT32 *lo, *hi, *poly, *vrom;
static UINT16 *textures;
static render3d_t renderer;

static UINT32 bits_of(float value)
{
   UINT32 bits;

   memcpy(&bits, &value, sizeof(bits));
   return bits;
}

/* A triangle, the last of its model. @texture: -1 for none, or the tile in the
 * first row of the sheet a 64x64 T1RGB5 texture is at. */
static void put_triangle(UINT32 *model, int texture)
{
   static const int corners[3][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 } };
   int i;

   memset(model, 0, 7 * sizeof(*model));
   model[1] = 4 | 2;                    /* the last one, RGB colour */
   model[3] = 0x40000000 | (1 << 3) | 1;
   model[4] = 0x80808000;
   model[6] = 0x810000;                 /* opaque, no lighting */
   if (texture >= 0)
   {
      model[4] |= (UINT32)texture >> 1;
      model[5] |= ((UINT32)texture & 1) << 7;
      model[6] |= 0x400;
   }
   for (i = 0; i < 3; i++)
   {
      model[7 + i * 4]     = (UINT32)(corners[i][0] * 2048) << 8;
      model[7 + i * 4 + 1] = (UINT32)(corners[i][1] * 2048) << 8;
      model[7 + i * 4 + 2] = 0;
      model[7 + i * 4 + 3] = 0;
   }
}

/* A culling node at a place, with a child and a sibling */
static void put_node(UINT32 address, float x, UINT32 child, UINT32 sibling)
{
   UINT32 *node = lo + address;

   memset(node, 0, 10 * sizeof(*node));
   node[0] = 0x12;
   node[4] = bits_of(x);
   node[6] = bits_of(-10.0f);
   node[7] = child;
   node[8] = sibling;
}

static void frame(void)
{
   num_draws = num_decoded = 0;
   renderer.real3d.render_frame(renderer.real3d.object);
}

static void upload(unsigned x, unsigned y, unsigned width, unsigned height)
{
   renderer.real3d.upload_textures(renderer.real3d.object, 0, x, y, width, height);
}

int main(void)
{
   static const float base[12] = { 0, 0, 0, 0, 0, -1, 1, 0, 0, 0, -1, 0 };
   legacy3d_config_t config;
   unsigned i, j;

   lo       = (UINT32 *)calloc(0x100000, sizeof(*lo));
   hi       = (UINT32 *)calloc(0x40000, sizeof(*hi));
   poly     = (UINT32 *)calloc(0x100000, sizeof(*poly));
   vrom     = (UINT32 *)calloc(0x1000000, sizeof(*vrom));
   textures = (UINT16 *)calloc(2048 * 2048, sizeof(*textures));

   memset(&config, 0, sizeof(config));
   config.max_texture_maps       = LEGACY3D_MAX_TEXTURE_MAPS;
   config.max_texture_map_extent = 4;
#ifdef DEBUG
   config.highlight_poly_word    = -1;
   config.highlight_node_word    = -1;
#endif
   CHECK(legacy3d_create(&renderer, &config));
   CHECK(renderer.configure(renderer.real3d.object, 0, 0, 496, 384, 496, 384, 0));
   renderer.real3d.attach_memory(renderer.real3d.object, lo, hi, poly, vrom, textures);
   renderer.real3d.set_stepping(renderer.real3d.object, 0x20);
   upload(0, 0, 2048, 2048);

   hi[0x01] = 0x01000000;
   hi[0x02] = 0x1000;
   hi[0x0E] = hi[0x12] = bits_of(0.5f);
   hi[0x14] = (384u * 4) << 16 | (496 * 4);
   hi[0x16] = 0x8000;
   memcpy(lo + 0x8000, base, sizeof(base));

   /* A triangle, and siblings in their order */
   put_triangle(poly + 0x2000, -1);
   put_node(0x1000, 1.0f, 0x01002000, 0x1010);
   put_node(0x1010, 2.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 2 && draws[0].count == 3 && !draws[0].blend);
   CHECK(draws[0].matrix[12] == 1.0f && draws[1].matrix[12] == 2.0f && draws[1].matrix[14] == -10.0f);

   /* ...which may go round, as may children and viewports */
   put_node(0x1010, 2.0f, 0x01002000, 0x1000);
   frame();
   CHECK(num_draws > 1 && num_draws < 1000);
   put_node(0x1000, 1.0f, 0x1000, 0);
   frame();
   CHECK(num_draws == 0);
   put_node(0x1000, 1.0f, 0x01002000, 0);
   hi[0x01] = 0x800000;
   frame();
   CHECK(num_draws >= 1);
   hi[0x01] = 0x01000000;

   /* A list without an end stops with the memory */
   for (i = 0xFFF00; i < 0x100000; i++)
      lo[i] = 0x1000;
   hi[0x02] = 0x040FFF00;
   frame();
   CHECK(num_draws == 0x100);
   hi[0x02] = 0x1000;

   /* As does a model */
   put_triangle(poly + 0x100000 - 2 * 19, -1);
   put_triangle(poly + 0x100000 - 19, -1);
   poly[0x100000 - 2 * 19 + 1] &= ~4u;
   poly[0x100000 - 19 + 1]     &= ~4u;
   put_node(0x1000, 1.0f, 0x01000000 | (0x100000 - 2 * 19), 0);
   frame();
   CHECK(num_draws == 1 && draws[0].count == 6);

   /* A texture is decoded once, and again when any part of it changes */
   put_triangle(vrom + 0x300000, 3);
   put_node(0x1000, 1.0f, 0x01300000, 0);
   textures[96] = 0x7C00;
   frame();
   CHECK(num_draws == 1 && num_decoded == 1);
   CHECK(last_texture[0] == 64 && last_texture[1] == 64 && last_texture[2] == 255 && last_texture[3] == 255);
   frame();
   CHECK(num_draws == 1 && num_decoded == 0);
   upload(256, 0, 32, 32);
   frame();
   CHECK(num_decoded == 0);
   upload(128, 32, 32, 32);
   frame();
   CHECK(num_decoded == 1);
   upload(96, 0, 8, 8);
   frame();
   CHECK(num_decoded == 1);
   upload(2040, 2040, 1024, 1024);      /* sticks out of the sheet */
   frame();
   CHECK(num_decoded == 0);

   /* Translucent polygons are drawn after the others */
   put_triangle(poly + 0x2100, -1);
   poly[0x2106] = 0x410000;
   put_node(0x1000, 1.0f, 0x01002100, 0x1010);
   put_node(0x1010, 2.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 2 && !draws[0].blend && draws[1].blend && draws[1].matrix[12] == 1.0f);

   /* More than the static cache has room for: 80 models of 3000 polygons with
    * 3 vertices each */
   for (i = 0; i < 80; i++)
   {
      for (j = 0; j < 3000; j++)
      {
         put_triangle(vrom + 0x400000 + (i * 3000 + j) * 19, -1);
         if (j != 2999)
            vrom[0x400000 + (i * 3000 + j) * 19 + 1] &= ~4u;
      }
      put_node(0x1000 + i * 10, (float)i, 0x01400000 + i * 3000 * 19, i == 79 ? 0 : 0x1000 + (i + 1) * 10);
   }
   frame();
   CHECK(num_draws == 80 && draws[0].matrix[12] == 0.0f && draws[79].matrix[12] == 79.0f);

   renderer.free(renderer.real3d.object);
   free(lo);
   free(hi);
   free(poly);
   free(vrom);
   free(textures);
   printf("legacy3d_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
