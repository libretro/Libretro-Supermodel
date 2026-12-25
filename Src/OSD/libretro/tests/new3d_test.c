/* New3D's walk of a scene and its decoding of models, by what it has a
 * backend draw: vertices, materials, culling, nodes that go round, colours
 * past the end of the polygon RAM and models that are in ROM. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Graphics/New3D/New3D.h"
#include "Graphics/New3D/New3DGL.h"

/* No OpenGL here */
bool new3d_gl_init(new3d_gl_t *gl, bool quads) { (void)gl; (void)quads; return false; }
void new3d_gl_free(new3d_gl_t *gl) { (void)gl; }
bool new3d_gl_resize(new3d_gl_t *gl, int width, int height) { (void)gl; (void)width; (void)height; return false; }
void new3d_gl_bank_upload(new3d_gl_t *gl, int bank, int level, const rhi_rect_t *rect, const UINT16 *texels)
{ (void)gl; (void)bank; (void)level; (void)rect; (void)texels; }
rhi_vertex_t *new3d_gl_map_vertices(new3d_gl_t *gl, int first, int count) { (void)gl; (void)first; (void)count; return NULL; }
void new3d_gl_unmap_vertices(new3d_gl_t *gl, int written) { (void)gl; (void)written; }
void new3d_gl_upload_vertices(new3d_gl_t *gl, int first, int count, const rhi_vertex_t *vertices, bool unused)
{ (void)gl; (void)first; (void)count; (void)vertices; (void)unused; }
void new3d_gl_white(GLuint target) { (void)target; }
void new3d_gl_scene_begin(new3d_gl_t *gl) { (void)gl; }
void new3d_gl_fog(new3d_gl_t *gl, const rhi_rect_t *rect, const float *rgba, float attenuation, float ambient,
      const float *spot_rgb, const float *spot_ellipse)
{ (void)gl; (void)rect; (void)rgba; (void)attenuation; (void)ambient; (void)spot_rgb; (void)spot_ellipse; }
void new3d_gl_pass(new3d_gl_t *gl, enum new3d_layer layer) { (void)gl; (void)layer; }
void new3d_gl_viewport(new3d_gl_t *gl, const new3d_viewport_t *vp) { (void)gl; (void)vp; }
void new3d_gl_model(new3d_gl_t *gl, const new3d_model_t *model) { (void)gl; (void)model; }
void new3d_gl_draw(new3d_gl_t *gl, const new3d_mesh_t *mesh) { (void)gl; (void)mesh; }
void new3d_gl_scene_end(new3d_gl_t *gl, GLuint target) { (void)gl; (void)target; }
void new3d_gl_los_request(new3d_gl_t *gl, int slot, int x, int y) { (void)gl; (void)slot; (void)x; (void)y; }
bool new3d_gl_los_result(new3d_gl_t *gl, int slot, float *depth, unsigned *stencil)
{ (void)gl; (void)slot; (void)depth; (void)stencil; return false; }

static unsigned failures;
#define CHECK(what) do { if (!(what)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #what); failures++; } } while (0)

/* A backend that keeps what it is told to draw */
#define MAX_DRAWS 4096
static struct
{
   rhi_draw_t draw;
   unsigned first, count;
   enum rhi_pass pass;
} draws[MAX_DRAWS];
static unsigned num_draws, num_uploaded;
static enum rhi_pass current_pass;
static rhi_vertex_t *rom_vertices, *ram_vertices;

static unsigned caps(void) { return 0; }
static void rom_upload(unsigned first, unsigned count, const void *vertices)
{
   memcpy(rom_vertices + first, vertices, count * sizeof(*rom_vertices));
   num_uploaded += count;
}
static void *ram_map(void) { return ram_vertices; }
static void ram_unmap(unsigned count) { (void)count; }
static void nothing(void) { }
static void main_clear(const float *colour) { (void)colour; }
static void scene_fog(const rhi_post_t *fog, const rhi_rect_t *viewport) { (void)fog; (void)viewport; }
static void scene_pass(enum rhi_pass pass) { current_pass = pass; }
static void scene_view(const rhi_view_t *view, const rhi_rect_t *viewport) { (void)view; (void)viewport; }
static void scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   if (num_draws < MAX_DRAWS)
   {
      draws[num_draws].draw  = *draw;
      draws[num_draws].first = first;
      draws[num_draws].count = count;
      draws[num_draws].pass  = current_pass;
      num_draws++;
   }
}
static void los_request(unsigned slot, uint32_t position) { (void)slot; (void)position; }
static bool los_result(unsigned slot, float *depth, unsigned *stencil) { (void)slot; (void)depth; (void)stencil; return false; }

static const rhi_vertex_t *vertices_of(unsigned draw)
{
   const unsigned first = draws[draw].first;

   return first < RHI_ROM_VERTS ? rom_vertices + first : ram_vertices + (first - RHI_ROM_VERTS);
}

static UINT32 *lo, *hi, *poly, *vrom;
static render3d_t renderer;

static UINT32 bits_of(float value)
{
   UINT32 bits;

   memcpy(&bits, &value, sizeof(bits));
   return bits;
}

/* A triangle of one colour at a distance, the last of its model */
static void put_triangle(UINT32 *model, float x, UINT32 colour, bool rgb)
{
   static const float corners[3][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 } };
   int i;

   memset(model, 0, 7 * sizeof(*model));
   model[1] = 4 | (rgb ? 2 : 0);
   model[3] = 0x40000000;              /* the normal: 0, 0, 1 */
   model[4] = colour << 8;
   model[6] = 0x810000;                /* opaque, no lighting */
   for (i = 0; i < 3; i++)
   {
      model[7 + i * 4]     = (UINT32)((INT32)((x + corners[i][0]) * 2048.0f)) << 8;
      model[7 + i * 4 + 1] = (UINT32)((INT32)(corners[i][1] * 2048.0f)) << 8;
      model[7 + i * 4 + 2] = 0;
      model[7 + i * 4 + 3] = 0;
   }
}

/* A culling node at a place, with a child and a sibling. It has no LOD table. */
static void put_node(UINT32 address, float x, float z, UINT32 child, UINT32 sibling)
{
   UINT32 *node = lo + address;

   memset(node, 0, 10 * sizeof(*node));
   node[0] = 0x12;
   node[3] = 0x7F000;
   node[4] = bits_of(x);
   node[6] = bits_of(z);
   node[7] = child;
   node[8] = sibling ? sibling : 0x01000000;
   node[9] = 1u << 10;     /* a radius of 2 */
}

static void start(UINT32 child)
{
   static const float base[12] = { 0, 0, 0, 0, 0, -1, 1, 0, 0, 0, -1, 0 };

   memset(lo, 0, 0x100000 * sizeof(*lo));
   memset(hi, 0, 0x40000 * sizeof(*hi));
   hi[0x01] = 0x01000000;
   hi[0x02] = child;
   hi[0x08] = hi[0x09] = bits_of(1.0f);
   hi[0x0A] = hi[0x0B] = bits_of(0.5f);
   hi[0x0C] = hi[0x0E] = hi[0x10] = hi[0x12] = bits_of(0.7f);
   hi[0x0D] = hi[0x0F] = bits_of(0.7f);
   hi[0x11] = hi[0x13] = bits_of(-0.7f);
   hi[0x14] = (384u * 4) << 16 | (496 * 4);
   hi[0x16] = 0x8000;
   hi[0x17] = 0x9000;
   memcpy(lo + 0x8000, base, sizeof(base));
}

static void frame(void)
{
   num_draws = num_uploaded = 0;
   renderer.real3d.render_frame(renderer.real3d.object);
}

int main(void)
{
   static UINT16 textures[2048];
   rhi_backend_t backend;
   new3d_config_t config;
   unsigned i;

   lo           = (UINT32 *)calloc(0x100000, sizeof(*lo));
   hi           = (UINT32 *)calloc(0x40000, sizeof(*hi));
   poly         = (UINT32 *)calloc(0x100000, sizeof(*poly));
   vrom         = (UINT32 *)calloc(0x1000000, sizeof(*vrom));
   rom_vertices = (rhi_vertex_t *)malloc(RHI_ROM_VERTS * sizeof(*rom_vertices));
   ram_vertices = (rhi_vertex_t *)malloc(RHI_RAM_VERTS * sizeof(*ram_vertices));

   memset(&backend, 0, sizeof(backend));
   backend.caps        = caps;
   backend.rom_upload  = rom_upload;
   backend.ram_map     = ram_map;
   backend.ram_unmap   = ram_unmap;
   backend.main_clear  = main_clear;
   backend.scene_begin = nothing;
   backend.scene_fog   = scene_fog;
   backend.scene_pass  = scene_pass;
   backend.scene_view  = scene_view;
   backend.scene_draw  = scene_draw;
   backend.scene_end   = nothing;
   backend.los_request = los_request;
   backend.los_result  = los_result;

   memset(&config, 0, sizeof(config));
   config.rhi = &backend;
   CHECK(new3d_create(&renderer, &config));
   renderer.configure(renderer.real3d.object, 0, 0, 496, 384, 496, 384, 0);
   renderer.real3d.attach_memory(renderer.real3d.object, lo, hi, poly, vrom, textures);
   renderer.real3d.set_stepping(renderer.real3d.object, 0x20);

   /* A triangle in polygon RAM */
   put_triangle(poly + 0x2000, 0.0f, 0x102030, true);
   start(0x1000);
   put_node(0x1000, 0.0f, -10.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 1 && draws[0].count == 3 && draws[0].first == RHI_ROM_VERTS);
   CHECK(draws[0].pass == RHI_PASS_COLOUR);
   CHECK(draws[0].draw.model[11] == -10.0f);
   if (num_draws)
   {
      const rhi_vertex_t *v = vertices_of(0);

      CHECK(v[1].position[0] == 1.0f && v[2].position[1] == 1.0f && v[2].position[3] == 1.0f);
      CHECK(v[0].colour[0] == 0x10 && v[0].colour[1] == 0x20 && v[0].colour[2] == 0x30 && v[0].colour[3] == 255);
      CHECK(fabs(v[0].normal[2]) == 1.0 && v[0].normal[2] == v[0].face_normal[2]);
   }

   /* Behind the camera and to the side of the view there is nothing to draw */
   put_node(0x1000, 0.0f, 10.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 0);
   put_node(0x1000, 50.0f, -10.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 0);

   /* Siblings are drawn last to first */
   put_node(0x1000, 1.0f, -10.0f, 0x01002000, 0x1010);
   put_node(0x1010, 2.0f, -10.0f, 0x01002000, 0x1020);
   put_node(0x1020, 3.0f, -10.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 3 && draws[0].draw.model[3] == 3.0f && draws[2].draw.model[3] == 1.0f);

   /* ...and may go round, as children may */
   put_node(0x1020, 3.0f, -10.0f, 0x01002000, 0x1010);
   frame();
   CHECK(num_draws >= 3 && num_draws < 32);
   put_node(0x1020, 3.0f, -10.0f, 0x01002000, 0x1020);
   frame();
   CHECK(num_draws >= 3 && num_draws < 32);
   put_node(0x1000, 0.0f, -10.0f, 0x1000, 0);
   lo[0x1000] = 2;         /* no translation */
   frame();
   CHECK(num_draws == 0);

   /* A viewport that is its own next one */
   put_node(0x1000, 0.0f, -10.0f, 0x01002000, 0);
   hi[0x01] = 0x800000;
   frame();
   CHECK(num_draws >= 1);
   hi[0x01] = 0x01000000;

   /* A colour from the table wraps at the end of the polygon RAM */
   put_triangle(poly + 0x2000, 0.0f, 0x000010, false);
   put_node(0x1000, 0.0f, -10.0f, 0x01002000, 0);
   lo[0x1000] |= 4;
   lo[0x1003] |= (0xFFFFFu & 0x1FFF) << 19;
   lo[0x1007] |= 0xFu << 28;
   lo[0x1008] |= 0x7u << 25;
   poly[0xF]   = 0x405060;
   frame();
   CHECK(num_draws == 1 && vertices_of(0)[0].colour[0] == 0x40 && vertices_of(0)[0].colour[2] == 0x60);

   /* A model that does not end stops with the memory */
   put_triangle(poly + 0x100000 - 2 * 19, 0.0f, 1, true);
   put_triangle(poly + 0x100000 - 19, 0.0f, 1, true);
   poly[0x100000 - 2 * 19 + 1] &= ~4u;
   poly[0x100000 - 19 + 1]     &= ~4u;
   put_node(0x1000, 0.0f, -10.0f, 0x01000000 | (0x100000 - 2 * 19), 0);
   frame();
   CHECK(num_draws == 1 && draws[0].count == 6);

   /* One in ROM is decoded once, unless it takes colours from the table */
   put_triangle(vrom + 0x200000, 0.0f, 0x112233, true);
   put_node(0x1000, 0.0f, -10.0f, 0x01200000, 0);
   frame();
   CHECK(num_draws == 1 && num_uploaded == 3 && draws[0].first == 0);
   frame();
   CHECK(num_draws == 1 && num_uploaded == 0 && draws[0].first == 0);
   put_triangle(vrom + 0x300000, 0.0f, 0, false);
   put_node(0x1000, 0.0f, -10.0f, 0x01300000, 0);
   frame();
   CHECK(num_draws == 1 && num_uploaded == 0 && draws[0].first == RHI_ROM_VERTS);

   /* Translucent polygons are in the pass of their layer, and what has no
    * alpha at all in none */
   put_triangle(poly + 0x2000, 0.0f, 0, true);
   poly[0x2006] = 0x410000;                  /* half */
   put_node(0x1000, 0.0f, -10.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 1 && draws[0].pass == RHI_PASS_TRANS1);
   poly[0x2006] |= 0x20000;
   frame();
   CHECK(num_draws == 1 && draws[0].pass == RHI_PASS_TRANS2);
   poly[0x2006]  = 0x010000;
   frame();
   CHECK(num_draws == 0);

   /* More models than there is room for */
   for (i = 0; i < 1000; i++)
   {
      put_triangle(poly + 0x3000 + i * 19, 0.0f, i, true);
      if (i != 999)
         poly[0x3000 + i * 19 + 1] &= ~4u;
   }
   for (i = 0; i < 200; i++)
      put_node(0x1000 + i * 10, 0.0f, -10.0f, 0x01003000, i == 199 ? 0 : 0x1000 + (i + 1) * 10);
   frame();
   CHECK(num_draws == RHI_RAM_VERTS / 3000);

   renderer.free(renderer.real3d.object);
   free(lo);
   free(hi);
   free(poly);
   free(vrom);
   free(rom_vertices);
   free(ram_vertices);
   printf("new3d_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
