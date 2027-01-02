/* New3D's walk of a scene and its decoding of models, by what it has a
 * backend draw: vertices, materials, culling, nodes that go round, colours
 * past the end of the polygon RAM and models that are in ROM. Models in RAM
 * that stay the same are decoded once: scenes that change now and then have to
 * be drawn as by a renderer that sees them for the first time. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Graphics/New3D/New3D.h"
#include "Graphics/New3D/New3DGL.h"

/* No OpenGL here */
bool new3d_gl_init(new3d_gl_t *gl, bool *quads, bool edges) { (void)gl; (void)quads; (void)edges; return false; }
void new3d_gl_free(new3d_gl_t *gl) { (void)gl; }
bool new3d_gl_resize(new3d_gl_t *gl, int width, int height) { (void)gl; (void)width; (void)height; return false; }
void new3d_gl_warm_up(new3d_gl_t *gl) { (void)gl; }
void new3d_gl_bank_upload(new3d_gl_t *gl, int bank, int level, const rhi_rect_t *rect, const UINT16 *texels)
{ (void)gl; (void)bank; (void)level; (void)rect; (void)texels; }
rhi_vertex_t *new3d_gl_map_vertices(new3d_gl_t *gl, int first, int count) { (void)gl; (void)first; (void)count; return NULL; }
void new3d_gl_unmap_vertices(new3d_gl_t *gl, int written) { (void)gl; (void)written; }
void new3d_gl_upload_vertices(new3d_gl_t *gl, int first, int count, const rhi_vertex_t *vertices, bool unused)
{ (void)gl; (void)first; (void)count; (void)vertices; (void)unused; }
void new3d_gl_white(GLuint target) { (void)target; }
void new3d_gl_scene_begin(new3d_gl_t *gl) { (void)gl; }
void new3d_gl_fog(new3d_gl_t *gl, const rhi_rect_t *rect, const float *rgba, float alpha, float attenuation,
      float ambient,
      const float *spot_rgb, const float *spot_ellipse)
{ (void)gl; (void)rect; (void)rgba; (void)alpha; (void)attenuation; (void)ambient; (void)spot_rgb; (void)spot_ellipse; }
void new3d_gl_pass(new3d_gl_t *gl, bool line_of_sight) { (void)gl; (void)line_of_sight; }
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
   unsigned pass;
} draws[MAX_DRAWS];
static unsigned num_draws, num_uploaded, num_drawn;
static unsigned num_passes;
static char steps[64];           /* what a frame did, in order */
static unsigned num_steps;
static rhi_vertex_t *rom_vertices, *ram_vertices;

static unsigned capabilities;
static unsigned caps(void) { return capabilities; }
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
static void scene_pass(void)
{
   num_passes++;
   if (num_steps < sizeof(steps) - 1)
   {
      steps[num_steps++] = 'P';
      steps[num_steps]   = '\0';
   }
}
static void scene_view(const rhi_view_t *view, const rhi_rect_t *viewport) { (void)view; (void)viewport; }
static void scene_draw(const rhi_draw_t *draw, unsigned first, unsigned count)
{
   if (num_draws < MAX_DRAWS)
   {
      draws[num_draws].draw  = *draw;
      draws[num_draws].first = first;
      draws[num_draws].count = count;
      draws[num_draws].pass  = num_passes;
      num_draws++;
   }
}
static void los_request(unsigned slot, uint32_t position)
{
   (void)slot;
   (void)position;
   if (num_steps < sizeof(steps) - 1)
   {
      steps[num_steps++] = 'L';
      steps[num_steps]   = '\0';
   }
}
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
   num_draws = num_uploaded = num_steps = num_passes = 0;
   steps[0]  = '\0';
   renderer.real3d.render_frame(renderer.real3d.object);
}

static rhi_backend_t backend;
static UINT16 textures[2048];
static UINT32 random_state;

static UINT32 rnd(void)
{
   random_state ^= random_state << 13;
   random_state ^= random_state >> 17;
   random_state ^= random_state << 5;
   return random_state;
}

static bool create(render3d_t *render, bool quads)
{
   new3d_config_t config;

   memset(&config, 0, sizeof(config));
   config.rhi   = &backend;
   config.quads = quads;
   if (!new3d_create(render, &config))
      return false;
   render->configure(render->real3d.object, 0, 0, 496, 384, 496, 384, 0);
   render->real3d.attach_memory(render->real3d.object, lo, hi, poly, vrom, textures);
   render->real3d.set_stepping(render->real3d.object, 0x20);
   return true;
}

/* A polygon that may share vertices, and be of another material and seen or not. Returns its size. */
static unsigned put_random_polygon(UINT32 *to, bool first, bool last)
{
   const bool quad       = first || rnd() % 2;
   const UINT32 shared   = first || rnd() % 3 == 0 ? 0 : rnd() & rnd() & (quad ? 0xF : 0x7);
   const UINT32 material = rnd() % 4;
   int count             = quad ? 4 : 3;
   int i;

   to[0] = shared | (quad ? 0x40 : 0) | (rnd() % 10 == 0 ? 0x300 : 0);
   for (i = 1; i < 6; i++)
      to[i] = rnd() & 0xFFFFFF00u;
   to[1] |= (last ? 4 : 0) | (rnd() % 2 ? 2 : 0) | (material & 1 ? 8 : 0) | (rnd() % 8 == 0 ? 0x10 : 0);
   to[5] |= material;
   to[6]  = 0x810400;
   for (i = 0; i < 4; i++)
      count -= (int)((shared >> i) & 1);
   for (i = 0; i < count * 4; i++)
      to[7 + i] = rnd();
   return 7 + (unsigned)count * 4;
}

static unsigned put_random_model(UINT32 *to, unsigned polygons, bool complete)
{
   unsigned size = 0;
   unsigned i;

   for (i = 0; i < polygons; i++)
      size += put_random_polygon(to + size, complete && i == 0, i == polygons - 1);
   if (rnd() % 4 == 0)        /* one that ends with an empty header */
   {
      to[1] &= ~4u;
      memset(to + size, 0, 7 * sizeof(*to));
      if (polygons == 1)
         return size + 7;
   }
   return size;
}

/* Draws the scene with the renderer and with a new one. @sent: vertices that the renderer had to
 * decode, if not NULL */
static bool is_drawn_right(bool quads, unsigned *sent)
{
   static rhi_vertex_t *vertices;
   static rhi_draw_t drawn[MAX_DRAWS];
   static unsigned counts[MAX_DRAWS];
   static unsigned passes[MAX_DRAWS];
   rhi_vertex_t *rom, *new_rom;
   render3d_t other;
   unsigned i, total = 0, count, dynamic = 0;
   bool right = true;

   if (!vertices)
      vertices = (rhi_vertex_t *)malloc(2 * RHI_RAM_VERTS * sizeof(*vertices));
   frame();
   count = num_draws;
   for (i = 0; i < count; i++)
   {
      drawn[i]  = draws[i].draw;
      counts[i] = draws[i].count;
      passes[i] = draws[i].pass;
      if (total + counts[i] > 2 * RHI_RAM_VERTS)
         return false;
      memcpy(vertices + total, vertices_of(i), counts[i] * sizeof(*vertices));
      total += counts[i];
      if (draws[i].first >= RHI_ROM_VERTS && draws[i].first - RHI_ROM_VERTS + counts[i] > dynamic)
         dynamic = draws[i].first - RHI_ROM_VERTS + counts[i];
   }
   num_drawn = total;
   if (sent)
      *sent = dynamic + num_uploaded;

   rom          = rom_vertices;
   new_rom      = (rhi_vertex_t *)malloc(RHI_ROM_VERTS * sizeof(*new_rom));
   rom_vertices = new_rom;
   if (!create(&other, quads))
      return false;
   num_draws = num_passes = 0;
   other.real3d.render_frame(other.real3d.object);
   if (num_draws != count)
      right = false;
   for (i = 0, total = 0; i < count && right; i++)
   {
      if (     counts[i] != draws[i].count || passes[i] != draws[i].pass || memcmp(&drawn[i], &draws[i].draw, sizeof(drawn[i]))
            || memcmp(vertices + total, vertices_of(i), counts[i] * sizeof(*vertices)))
         right = false;
      total += counts[i];
   }
   other.free(other.real3d.object);
   free(new_rom);
   rom_vertices = rom;
   return right;
}

#define MODELS 24

static void put_random_node(int i, const UINT32 *models)
{
   const UINT32 table = rnd() % 4 ? 0x100 : 0x1100;
   UINT32 *node       = lo + 0x1000 + i * 10;

   /* What is drawn first, and is the last one here, shares nothing with the frame before */
   put_node(0x1000 + (UINT32)i * 10, (float)(rnd() % 3), -10.0f,
         0x01000000 | models[i == MODELS - 1 ? 0 : rnd() % MODELS], i == MODELS - 1 ? 0 : 0x1000 + ((UINT32)i + 1) * 10);
   node[0] |= 0x10000004;       /* a colour table, and siblings even so */
   node[3] |= table << 19;
}

/* Small models that change now and then, with colours that do */
static void test_changing_scenes(bool quads)
{
   unsigned long sent_all = 0, drawn_all = 0;
   unsigned program;

   for (program = 0; program < 30; program++)
   {
      UINT32 models[MODELS];
      UINT32 at = 0x3000;
      int i, n;

      random_state = 12345 + program * 7919;
      for (i = 0; i < 0x2100; i++)
         poly[i] = rnd();
      for (i = 0; i < MODELS; i++)
      {
         const bool complete = i == 0 || rnd() % 4;

         if (i % 6 == 5)       /* in ROM, with colours from the table */
         {
            models[i] = 0x400000 + (UINT32)i * 0x1000;
            put_random_polygon(vrom + models[i], true, true);
            vrom[models[i] + 1] &= ~2u;
            continue;
         }
         models[i] = at;
         at       += put_random_model(poly + at, 1 + rnd() % 12, complete);
      }
      start(0x1000);
      for (i = 0; i < MODELS; i++)
         put_random_node(i, models);
      CHECK(create(&renderer, quads));
      for (n = 0; n < 60; n++)
      {
         unsigned sent = 0;

         if (rnd() % 6 == 0)
            put_random_node((int)(rnd() % MODELS), models);
         if (rnd() % 6 == 0)
            poly[0x100 + rnd() % 0x2000] = rnd();
         if (rnd() % 4 == 0)   /* a vertex or a colour, not what the first model shares */
         {
            const UINT32 word = models[1] + rnd() % (at - models[1]);
            poly[word]       ^= rnd() % 2 ? 0x100u << rnd() % 24 : 1u << rnd() % 32;
         }
         if (rnd() % 20 == 0)
         {
            const UINT32 word = models[1] + rnd() % (at - models[1]);
            poly[word]        = 0;
         }
         if (!is_drawn_right(quads, &sent))
         {
            printf("changing scene %u, frame %d differs\n", program, n);
            failures++;
            break;
         }
         sent_all  += sent;
         drawn_all += num_drawn;
      }
      renderer.free(renderer.real3d.object);
   }
   CHECK(sent_all * 2 < drawn_all);
}

/* Models of 1000 quads: nothing is sent after some frames of the same, and all of it fits when
 * others take their place again and again, or models in ROM do */
static void put_big_model(UINT32 *to, UINT32 seed)
{
   int i;

   for (i = 0; i < 1000; i++, to += 23)
   {
      memset(to, 0, 23 * sizeof(*to));
      to[0]  = 0x40;
      to[1]  = i == 999 ? 6 : 2;
      to[4]  = (seed + (UINT32)i) << 8;
      to[6]  = 0x810000;
      to[7]  = (seed ^ (UINT32)i) << 8;
      to[12] = (UINT32)i << 12;
      to[17] = seed << 10;
   }
}

static void test_big_scenes(void)
{
   unsigned i, n, sent = 0, missing = 0;

   CHECK(create(&renderer, false));
   start(0x1000);
   for (i = 0; i < 40; i++)
      put_node(0x1000 + i * 10, 0.0f, -10.0f, 0x01000000 | (0x3000 + i * 23000), i == 39 ? 0 : 0x1000 + (i + 1) * 10);
   for (n = 0; n < 6; n++)
   {
      unsigned k;

      for (i = 0; i < 40; i++)
         if (n % 2 == 0 || i < 30)
            put_big_model(poly + 0x3000 + i * 23000, n * 100 + i);
      for (k = 0; k < 24; k++)
         CHECK(is_drawn_right(false, &sent));
      if (n == 0)
         CHECK(sent == 0);
   }
   /* Those in ROM, two more of them in each frame, up to nearly all there is room for */
   for (n = 0; n < 120; n++)
   {
      for (i = 0; i < 2; i++)
      {
         put_big_model(vrom + 0x400000 + (n * 2 + i) * 23000, n * 2 + i);
         lo[0x1007 + i * 10] = 0x01000000 | (0x400000 + (n * 2 + i) * 23000);
      }
      CHECK(is_drawn_right(false, &sent));
   }
   /* And more than that: where there is no more room models are missing in a frame, but not in the next one of the same scene */
   for (n = 120; n < 260; n++)
   {
      for (i = 0; i < 2; i++)
      {
         put_big_model(vrom + 0x400000 + (n * 2 + i) * 23000, n * 2 + i);
         lo[0x1007 + i * 10] = 0x01000000 | (0x400000 + (n * 2 + i) * 23000);
      }
      if (is_drawn_right(false, &sent))
         continue;
      missing++;
      CHECK(is_drawn_right(false, &sent));
   }
   CHECK(missing > 0 && missing < 10);
   renderer.free(renderer.real3d.object);
}

/* One pass has all polygons in the game's order, whatever is translucent of them. The line of sight
 * is read after it, and what is of a high priority comes in a second one over that. */
static void test_passes(void)
{
   const uint32_t kinds = RHI_BIT_SECOND_LAYER | RHI_BIT_TRANS_EDGE;
   unsigned i;

   CHECK(create(&renderer, false));
   start(0x1000);
   hi[0x1C] = 100 * 16 << 16 | 100 * 16;        /* the line of sight */
   put_triangle(poly + 0x3000, 0.0f, 0, true);
   put_triangle(poly + 0x3100, 0.0f, 0, true);
   put_triangle(poly + 0x3200, 0.0f, 0, true);
   poly[0x3106]  = 0x410000;                    /* half, the first pattern */
   poly[0x3206]  = 0x430000;                    /* the second one */
   poly[0x3201] |= 0x80;
   put_node(0x1000, 0.0f, -10.0f, 0x01003000, 0x100A);
   put_node(0x100A, 0.0f, -10.0f, 0x01003100, 0x1014);
   put_node(0x1014, 0.0f, -10.0f, 0x01003200, 0);
   frame();
   CHECK(num_draws == 3 && !strcmp(steps, "PL"));
   CHECK((draws[0].draw.bits[0] & kinds) == kinds);
   CHECK(!(draws[1].draw.bits[0] & kinds) && !(draws[2].draw.bits[0] & kinds));
   CHECK(vertices_of(1)[0].colour[3] < 255 && vertices_of(2)[0].colour[3] == 255);

   poly[0x3206] |= 0x10;                        /* of a high priority */
   frame();
   CHECK(num_draws == 3 && !strcmp(steps, "PLP"));
   for (i = 0; i < 3; i++)
      CHECK(draws[i].pass == (i == 2 ? 2u : 1u) && ((draws[i].draw.bits[0] & kinds) != 0) == (i == 2));
   renderer.free(renderer.real3d.object);
}

/* The side that the triangles of a quad share is none of its edges, but for a quad with two corners
 * in one place there is only one triangle. */
static void test_corners(void)
{
   static const float square[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
   static const float whole[6]     = { 4, 5, 6, 8, 9, 10 };
   static const float folded[6]    = { 0, 1, 2, 0, 1, 2 };
   unsigned same, i;

   CHECK(create(&renderer, false));
   start(0x1000);
   for (same = 0; same < 5; same++)
   {
      UINT32 *model = poly + 0x3000 + same * 0x100;

      put_triangle(model, 0.0f, 0, true);
      model[0] |= 0x40;
      for (i = 0; i < 4; i++)
      {
         const float *at = square[same < 4 && i == ((same + 1) & 3) ? same : i];

         model[7 + i * 4] = (UINT32)(INT32)(at[0] * 2048.0f) << 8;
         model[8 + i * 4] = (UINT32)(INT32)(at[1] * 2048.0f) << 8;
         model[9 + i * 4] = model[10 + i * 4] = 0;
      }
      put_node(0x1000, 0.0f, -10.0f, 0x01003000 + same * 0x100, 0);
      frame();
      CHECK(num_draws == 1 && draws[0].count == 6);
      for (i = 0; i < 6 && num_draws == 1; i++)
         CHECK(vertices_of(0)[i].position[3] == (same < 4 ? folded : whole)[i]);
   }
   renderer.free(renderer.real3d.object);
}

int main(void)
{
   unsigned vertices, size;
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

   CHECK(create(&renderer, false));

   /* A triangle in polygon RAM */
   put_triangle(poly + 0x2000, 0.0f, 0x102030, true);
   start(0x1000);
   put_node(0x1000, 0.0f, -10.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 1 && draws[0].count == 3 && draws[0].first == RHI_ROM_VERTS);
   CHECK(draws[0].pass == 1);
   CHECK(draws[0].draw.model[11] == -10.0f);
   if (num_draws)
   {
      const rhi_vertex_t *v = vertices_of(0);

      CHECK(v[1].position[0] == 1.0f && v[2].position[1] == 1.0f);
      CHECK(v[0].position[3] == 0.0f && v[1].position[3] == 1.0f && v[2].position[3] == 2.0f);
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

   /* Translucent polygons say which pattern they have, and what has no alpha at
    * all is not drawn */
   put_triangle(poly + 0x2000, 0.0f, 0, true);
   poly[0x2006] = 0x410000;                  /* half */
   put_node(0x1000, 0.0f, -10.0f, 0x01002000, 0);
   frame();
   CHECK(num_draws == 1 && !(draws[0].draw.bits[0] & RHI_BIT_SECOND_LAYER));
   poly[0x2006] |= 0x20000;
   frame();
   CHECK(num_draws == 1 && (draws[0].draw.bits[0] & RHI_BIT_SECOND_LAYER));
   poly[0x2006]  = 0x010000;
   frame();
   CHECK(num_draws == 0);

   /* An inverted texture is not drawn along with one that is not (Ski Champ's helicopter) */
   put_triangle(poly + 0x2000, 0.0f, 0, true);
   put_triangle(poly + 0x2000 + 19, 0.0f, 0, true);
   poly[0x2001]     &= ~4u;
   poly[0x2006]     |= 0x400;                /* textured */
   poly[0x2006 + 19] = poly[0x2006] | 0x02000000;
   frame();
   CHECK(num_draws == 2 && ((draws[0].draw.bits[0] ^ draws[1].draw.bits[0]) & RHI_BIT_INVERTED));

   /* More models than there is room for. Each is one polygon shorter than the one before. */
   for (i = 0; i < 3200; i++)
   {
      put_triangle(poly + 0x3000 + i * 19, 0.0f, i, true);
      if (i != 3199)
         poly[0x3000 + i * 19 + 1] &= ~4u;
   }
   for (i = 0; i < 200; i++)
      put_node(0x1000 + i * 10, 0.0f, -10.0f, 0x01003000 + (199 - i) * 19, i == 199 ? 0 : 0x1000 + (i + 1) * 10);
   frame();
   for (i = 0, vertices = 0, size = 9600; vertices + size <= RHI_RAM_VERTS; i++, size -= 3)
      vertices += size;
   CHECK(num_draws == i);

   renderer.free(renderer.real3d.object);

   test_passes();
   test_corners();
   test_changing_scenes(false);
   capabilities = RHI_CAP_QUADS;
   test_changing_scenes(true);
   capabilities = 0;
   test_big_scenes();

   free(lo);
   free(hi);
   free(poly);
   free(vrom);
   free(rom_vertices);
   free(ram_vertices);
   printf("new3d_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
