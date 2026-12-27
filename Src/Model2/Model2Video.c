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
 * Model2Video.c
 *
 * The 3D of the Sega Model 2: see Model2Video.h.
 */

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Model2Quad.h"
#include "Model2Video.h"
#include "OSD/Logger.h"

#define MAX_POLYGONS     32767
#define MAX_WINDOWS      256
#define TEXTURE_WORDS    0x10000
#define LOG_BYTES        0x8000
#define POLYGON_WORDS    0x8000
#define MESH_BASE        0x30100u     /* where the DSP keeps coordinates it makes */
#define MESH_WORDS       0x8000
#define MAX_STEPS        0x40000      /* polygons that the engine gets to in a frame */

/* The attributes of a polygon */
#define ATTR_QUAD(attr)          ((attr) & 1)
#define ATTR_ANY(attr)           ((attr) & 3)       /* 0: there is no polygon any more */
#define ATTR_LINK(attr)          (((attr) >> 8) & 3)
#define ATTR_DEPTH(attr)         (((attr) >> 10) & 3)
#define ATTR_HEADER_STEP(attr)   ((INT32)((attr) << 15) >> 27)
#define ATTR_DOUBLE_SIDED(attr)  (((attr) >> 17) & 1)
#define ATTR_MATERIAL(attr)      (((attr) >> 18) & 31)
#define ATTR_COEFFICIENT(attr)   ((attr) >> 27)
#define ATTR_RASTERIZER          0x3FFFFu           /* those that it gets */

#define BACK_FACE                0x100              /* with the luma */

/* Commands of the rasterizer */
enum
{
   COMMAND_NONE     = 0,
   COMMAND_POLYGONS = 1,
   COMMAND_WINDOW   = 3,
   COMMAND_MEMORY   = 4,
   COMMAND_DEPTH    = 8
};

typedef union single
{
   float f;
   UINT32 bits;
} single_t;

typedef struct point
{
   float x, y, z;
} point_t;

typedef struct corner
{
   float x, y, z;
   float u, v;
} corner_t;

/* The planes at the sides of a viewport. They go through the eye. */
typedef struct planes
{
   float left_x, left_z;
   float right_x, right_z;
   float top_y, top_z;
   float bottom_y, bottom_z;
} planes_t;

typedef struct window
{
   planes_t planes[4];                /* for each of the centres */
   INT16 viewport[4];                 /* left, bottom, right, top */
   INT16 centres[4][2];
} window_t;

typedef struct polygon
{
   corner_t corners[4];
   INT32 lod;
   UINT16 header[4];
   UINT16 depth;                      /* 4 bits of exponent, 12 of mantissa */
   UINT8 window;
   UINT8 centre;
   UINT8 luma;
   UINT8 count;                       /* corners */
} polygon_t;

typedef struct material
{
   float diffuse, ambient, scale;
   UINT32 shininess;
   float coefficient;                 /* of the distance, for the LOD */
} material_t;

/* What the DSP remembers from a frame to the next */
typedef struct engine
{
   float matrix[12];                  /* three columns of three, then the translation */
   float matrix2[12];
   float focus_x, focus_y;
   float light[3];
   float lod;
   material_t materials[32];
   UINT32 mode;                       /* 1: highlights, 2: objects have no normals */
   UINT32 mesh_mode;
   UINT32 mesh_begin;
   UINT32 mesh_current;
   UINT32 mesh_texture_start;
   UINT32 mesh_texture_begin;
   UINT32 mesh_texture_next;
   UINT32 mesh_texture_end;
   UINT32 mesh[MESH_WORDS];
   UINT32 slow_ram[POLYGON_WORDS];
   UINT32 fast_ram[POLYGON_WORDS];
} engine_t;

/* The same for the rasterizer */
typedef struct rasterizer
{
   point_t last[2];                   /* the edge that the next polygon starts from */
   UINT32 points;                     /* address of the texture coordinates */
   UINT32 header;                     /* and of the texture header */
   float depth;                       /* of the last polygon */
   INT32 depth_mode;
   UINT32 centre;
   UINT32 num_windows;
   UINT32 num_polygons;
   UINT32 command;                    /* one that model2_video_push() has not got all of */
   UINT32 num_words;
   UINT32 words[18];
   UINT16 texture_ram[TEXTURE_WORDS];
   UINT8 log_ram[LOG_BYTES];
   INT16 x_offset, y_offset;          /* of the picture */
   INT16 clip_x, clip_y;              /* that of viewports, the same once it has been set */
   UINT8 z_clip;                      /* the nearest that is drawn, FF: all */
} rasterizer_t;

struct model2_video
{
   model2_memory_t memory;
   engine_t engine;
   rasterizer_t rasterizer;
   window_t windows[MAX_WINDOWS];     /* number 0 is what was left from the last frame */
   polygon_t polygons[MAX_POLYGONS];
   UINT16 order[2][MAX_POLYGONS];
   model2_vertex_t vertices[MAX_POLYGONS * 4];
   UINT32 picture[MODEL2_HEIGHT][MODEL2_WIDTH];    /* 0 where there is no polygon */
   unsigned features;
   unsigned num_vertices;
   UINT32 steps;                      /* left of those of the frame */
   unsigned num_written;              /* polygons that are not zeros: at most these */
   int extension;
   bool quads;                        /* that are not flat have four corners weighed */
   bool drawn;                        /* the picture has these polygons */
   bool built;                        /* and the vertices */
};

/******************************************************************************
 Numbers
******************************************************************************/

static INLINE float float_of(UINT32 bits)
{
   single_t value;

   value.bits = bits;
   return value.f;
}

static INLINE UINT32 bits_of(float number)
{
   single_t value;

   value.f = number;
   return value.bits;
}

/* The rasterizer gets the upper 24 bits of numbers */
static INLINE float shortened(float number)
{
   return float_of(bits_of(number) & 0xFFFFFF00);
}

/* What does not fit becomes the smallest number, as x86 has it */
static INLINE INT32 int_of(float number)
{
   return number > -2147483648.0f && number < 2147483648.0f ? (INT32)number : (INT32)0x80000000;
}

/* A depth as they are sorted. The mode has the exponent of the nearest that is told
 * from others, and what is added, for polygons that are partly behind the eye. */
static UINT16 sortable(float depth, INT32 mode)
{
   const UINT32 bits = bits_of(depth);
   INT32 exponent    = (INT32)((bits >> 23) & 0xFF) - ((mode >> 23) & 0xFF);
   UINT32 mantissa   = (bits & 0x7FFFFF) + 0x400;
   INT32 value;

   if (mantissa > 0x7FFFFF)
   {
      exponent++;
      mantissa = (mantissa & 0x7FFFFF) >> 1;
   }
   mantissa >>= 11;

   if (exponent < -12)
      value = 0;
   else if (exponent < 0)
      value = (INT32)((mantissa | 0x1000) >> -exponent);
   else if (exponent < 15)
      value = (INT32)(((UINT32)(exponent + 1) << 12) | mantissa);
   else
      value = 0xFFFF;

   if (bits & 0x80000000)
      value = -value;
   value += (mode >> 8) & 0x7FFF;
   return (UINT16)(value < 0 ? 0 : value > 0xFFFF ? 0xFFFF : value);
}

/******************************************************************************
 Windows
******************************************************************************/

/* A side of a viewport that is one of the screen moves out with it */
static int left_side(const model2_video_t *video, int x)
{
   return video->extension && x + video->rasterizer.clip_x <= 0 ? x - video->extension : x;
}

static int right_side(const model2_video_t *video, int x)
{
   return video->extension && x + video->rasterizer.clip_x >= MODEL2_WIDTH - 1 ? x + video->extension : x;
}

static INLINE float one_over_length(float side)
{
   return (float)sqrt(1.0 + (double)side * side);
}

static void compute_planes(const model2_video_t *video, window_t *window)
{
   int i;

   for (i = 0; i < 4; i++)
   {
      planes_t *planes   = &window->planes[i];
      const float left   = (float)(window->centres[i][0] - left_side(video, window->viewport[0]));
      const float right  = (float)(right_side(video, window->viewport[2]) - window->centres[i][0]);
      const float top    = (float)(window->viewport[3] - window->centres[i][1]);
      const float bottom = (float)(window->centres[i][1] - window->viewport[1]);

      planes->left_x     = 1.0f / one_over_length(left);
      planes->left_z     = left / one_over_length(left);
      planes->right_x    = -1.0f / one_over_length(right);
      planes->right_z    = right / one_over_length(right);
      planes->top_y      = -1.0f / one_over_length(top);
      planes->top_z      = top / one_over_length(top);
      planes->bottom_y   = 1.0f / one_over_length(bottom);
      planes->bottom_z   = bottom / one_over_length(bottom);
   }
}

#define SIGNED12(value) ((INT16)((INT32)((value) << 20) >> 20))

/* Polygons are only sorted within a window, and those of later ones are in front.
 * @words: two corners and four centres, with 12 bits for each coordinate. */
static void set_window(model2_video_t *video, const UINT32 *words)
{
   rasterizer_t *raster = &video->rasterizer;
   window_t *window;
   int i;

   raster->num_windows  = (raster->num_windows + 1) % MAX_WINDOWS;
   window               = &video->windows[raster->num_windows];
   for (i = 0; i < 2; i++)
   {
      window->viewport[i * 2]     = SIGNED12(words[i] >> 12);
      window->viewport[i * 2 + 1] = SIGNED12(words[i]);
   }
   for (i = 0; i < 4; i++)
   {
      window->centres[i][0]       = SIGNED12(words[2 + i] >> 12);
      window->centres[i][1]       = SIGNED12(words[2 + i]);
   }
   compute_planes(video, window);
}

/******************************************************************************
 Clipping
******************************************************************************/

enum { SIDE_LEFT, SIDE_RIGHT, SIDE_TOP, SIDE_BOTTOM, SIDES };

/* How far inside of a side a corner is */
static INLINE float inside(const planes_t *planes, const corner_t *corner, int side)
{
   switch (side)
   {
      case SIDE_LEFT:
         return corner->x * planes->left_x + corner->z * planes->left_z;
      case SIDE_RIGHT:
         return corner->x * planes->right_x + corner->z * planes->right_z;
      case SIDE_TOP:
         return corner->y * planes->top_y + corner->z * planes->top_z;
      default:
         return corner->y * planes->bottom_y + corner->z * planes->bottom_z;
   }
}

static int clip_side(const planes_t *planes, int side, const corner_t *from, int count, corner_t *to)
{
   float here = inside(planes, &from[0], side);
   int num    = 0;
   int i;

   for (i = 0; i < count; i++)
   {
      const corner_t *a = &from[i];
      const corner_t *b = &from[i + 1 < count ? i + 1 : 0];
      const float next  = inside(planes, b, side);

      if (here >= 0.0f && num < 8)
         to[num++] = *a;
      /* An edge that crosses it. If one of the two is not a number neither is their sum. */
      if ((here >= 0.0f) != (next >= 0.0f) && here + next == here + next && num < 8)
      {
         const float part = (0.0f - here) / (next - here);
         corner_t *corner = &to[num++];

         corner->x = a->x + (b->x - a->x) * part;
         corner->y = a->y + (b->y - a->y) * part;
         corner->z = a->z + (b->z - a->z) * part;
         corner->u = a->u + (b->u - a->u) * part;
         corner->v = a->v + (b->v - a->v) * part;
      }
      here = next;
   }
   return num;
}

/* Gives the corners that are left, up to 8. A polygon whose edges cross each other
 * could have more, which are left out. */
static int clip_polygon(const planes_t *planes, const corner_t *corners, int count, corner_t *to)
{
   corner_t other[8];
   int side, i, in, num = count;

   memcpy(to, corners, (size_t)count * sizeof(*to));
   for (side = 0; side < SIDES && num; side++)
   {
      for (i = 0, in = 0; i < num; i++)
         in += inside(planes, &to[i], side) >= 0.0f;
      if (in == num)
         continue;
      if (!in)
         return 0;
      num = clip_side(planes, side, to, num, other);
      memcpy(to, other, (size_t)num * sizeof(*to));
   }
   return num;
}

/******************************************************************************
 The rasterizer's input
******************************************************************************/

/* One that turned out to not be seen has been where the next would be */
#define NUM_TOUCHED(raster) ((raster)->num_polygons < MAX_POLYGONS ? (raster)->num_polygons + 1 : MAX_POLYGONS)

/* A frame begins */
static void begin_frame(model2_video_t *video)
{
   rasterizer_t *raster     = &video->rasterizer;

   if (video->num_written < NUM_TOUCHED(raster))
      video->num_written    = NUM_TOUCHED(raster);
   if (raster->num_windows)
      video->windows[0]     = video->windows[raster->num_windows];
   raster->num_windows      = 0;
   raster->num_polygons     = 0;
   /* Games have backgrounds with the depth "of the last polygon" come first */
   raster->depth            = 1e10f;
   video->drawn             = false;
   video->built             = false;
}

static void begin_polygons(rasterizer_t *raster, UINT32 command, UINT32 points, UINT32 header)
{
   raster->centre = (command >> 6) & 3;
   raster->points = points;
   raster->header = header;
}

/* A word of the coordinates or headers */
static INLINE UINT16 texture_word(const model2_video_t *video, UINT32 address)
{
   if (address & 0x800000)
      return video->rasterizer.texture_ram[address & (TEXTURE_WORDS - 1)];
   return video->memory.texture_rom[address & video->memory.texture_rom_mask];
}

/* Takes a polygon, of the last edge and one or two points more. @luma has the side
 * that is seen as well, and @distance is the upper 24 bits of a float. */
static void add_polygon(model2_video_t *video, UINT32 attr, UINT32 luma, UINT32 distance, const point_t *a, const point_t *b)
{
   rasterizer_t *raster  = &video->rasterizer;
   const int count       = ATTR_QUAD(attr) ? 4 : 3;
   const UINT32 points   = raster->points;
   const UINT32 header   = raster->header;
   const window_t *window = &video->windows[raster->num_windows];
   polygon_t *polygon    = &video->polygons[raster->num_polygons];
   float nearest, farthest;
   bool culled;
   int i;

   if (count == 3)
      b                  = a;
   nearest               = raster->last[1].z;
   farthest              = nearest;
   if (raster->last[0].z < nearest)
      nearest            = raster->last[0].z;
   if (raster->last[0].z > farthest)
      farthest           = raster->last[0].z;
   if (a->z < nearest)
      nearest            = a->z;
   if (a->z > farthest)
      farthest           = a->z;
   if (b->z < nearest)
      nearest            = b->z;
   if (b->z > farthest)
      farthest           = b->z;

   raster->points       += (UINT32)count * 2;
   raster->header       += (UINT32)ATTR_HEADER_STEP(attr) * 4;
   switch (ATTR_DEPTH(attr))
   {
      case 0:
         break;
      case 1:
         raster->depth   = nearest;
         break;
      case 2:
         raster->depth   = farthest;
         break;
      default:
         raster->depth   = 1e10f;
         break;
   }

   culled = (!ATTR_DOUBLE_SIDED(attr) && (luma & BACK_FACE)) || ATTR_LINK(attr) == 0 || farthest < 0.0f;
   if (!culled && raster->z_clip != 0xFF)
   {
      const double inverse = 1.0 / nearest;

      culled = inverse >= raster->z_clip + 1.0 && inverse < 2147483648.0;
   }
   if (!culled && raster->num_polygons < MAX_POLYGONS)
   {
      const point_t *order[4];
      corner_t clipped[8];

      order[0]           = &raster->last[1];
      order[1]           = &raster->last[0];
      order[2]           = a;
      order[3]           = b;
      for (i = 0; i < count; i++)
      {
         corner_t *corner = &polygon->corners[i];

         corner->x       = order[i]->x;
         corner->y       = order[i]->y;
         corner->z       = order[i]->z;
         corner->v       = (float)texture_word(video, points + (UINT32)i * 2);
         corner->u       = (float)texture_word(video, points + (UINT32)i * 2 + 1);
      }
      if (clip_polygon(&window->planes[raster->centre], polygon->corners, count, clipped) > 2)
      {
         for (i = 0; i < 4; i++)
            polygon->header[i] = texture_word(video, header + (UINT32)i);
         polygon->depth  = sortable(raster->depth, raster->depth_mode);
         polygon->window = (UINT8)raster->num_windows;
         polygon->centre = (UINT8)raster->centre;
         polygon->luma   = (UINT8)luma;
         polygon->count  = (UINT8)count;
         polygon->lod    = (INT32)((distance >> 8) & 0x7F80) - 0x3F80 + raster->log_ram[distance & (LOG_BYTES - 1)];
         raster->num_polygons++;
      }
   }

   /* Which edge the next one starts from */
   switch (ATTR_LINK(attr))
   {
      case 1:
         raster->last[1] = *a;
         break;
      case 3:
         raster->last[0] = *b;
         break;
      default:
         raster->last[0] = *a;
         raster->last[1] = *b;
         break;
   }
}

static INLINE void write_memory(rasterizer_t *raster, UINT32 address, UINT32 data)
{
   if (address & 0x800000)
      raster->texture_ram[address & (TEXTURE_WORDS - 1)] = (UINT16)data;
   else
      raster->log_ram[address & (LOG_BYTES - 1)]         = (UINT8)data;
}

static void read_point(point_t *point, const UINT32 *words)
{
   point->x = float_of(words[0] << 8);
   point->y = float_of(words[1] << 8);
   point->z = float_of(words[2] << 8);
}

void model2_video_begin(model2_video_t *video)
{
   begin_frame(video);
   video->rasterizer.command = COMMAND_NONE;
}

void model2_video_push(model2_video_t *video, UINT32 data)
{
   rasterizer_t *raster = &video->rasterizer;
   UINT32 *words        = raster->words;
   point_t a, b;

   /* Commands of the program have FF in their upper bits, which ends a list of
    * polygons. The last one ends the frame. */
   if (data == 0xFF00000F || (raster->command == COMMAND_POLYGONS && data >> 24 == 0xFF))
      raster->command   = COMMAND_NONE;
   if (data == 0xFF00000F)
      return;

   if (raster->command == COMMAND_NONE)
   {
      raster->command   = data & 15;
      raster->num_words = 0;
      if (raster->command == COMMAND_POLYGONS)
         raster->centre = (data >> 6) & 3;
      return;
   }

   words[raster->num_words++] = data;
   switch (raster->command)
   {
      case COMMAND_POLYGONS:
         /* Two addresses and two points, then attributes, luma, distance and one or two more */
         if (raster->num_words == 8)
         {
            begin_polygons(raster, raster->centre << 6, words[0], words[1]);
            read_point(&raster->last[0], &words[2]);
            read_point(&raster->last[1], &words[5]);
         }
         if (raster->num_words < 9)
            break;
         if (!ATTR_ANY(words[8]))
            raster->command = COMMAND_NONE;
         else if (raster->num_words == (ATTR_QUAD(words[8]) ? 17u : 14u))
         {
            read_point(&a, &words[11]);
            read_point(&b, &words[14]);
            add_polygon(video, words[8], words[9] >> 15, words[10], &a, &b);
            raster->num_words = 8;
         }
         break;
      case COMMAND_WINDOW:
         if (raster->num_words < 6)
            break;
         set_window(video, words);
         raster->command = COMMAND_NONE;
         break;
      case COMMAND_MEMORY:
         if (raster->num_words == 3 && words[1])
         {
            write_memory(raster, words[0]++, data);
            words[1]--;
            raster->num_words--;
         }
         if (raster->num_words == 2 && !words[1])
            raster->command = COMMAND_NONE;
         break;
      case COMMAND_DEPTH:
         raster->depth_mode = (INT32)(data << 8);
         raster->command    = COMMAND_NONE;
         break;
      default:
         DebugLog("Model 2: no rasterizer command %X\n", (unsigned)raster->command);
         raster->command    = COMMAND_NONE;
         break;
   }
}

/******************************************************************************
 The geometry engine: objects
******************************************************************************/

/* Words that are read one after another, from a memory whose size is a power of 2 */
typedef struct reader
{
   const UINT32 *base;
   UINT32 mask;
   UINT32 index;
} reader_t;

#define NEXT(reader)        ((reader)->base[(reader)->index++ & (reader)->mask])
#define NEXT_FLOAT(reader)  float_of(NEXT(reader))

static void open_polygon_memory(const model2_video_t *video, UINT32 address, reader_t *reader)
{
   reader->mask    = POLYGON_WORDS - 1;
   if (address & 0x1000000)
      reader->base = video->engine.fast_ram;
   else if (address & 0x800000)
   {
      reader->base = video->memory.polygon_rom;
      reader->mask = video->memory.polygon_rom_mask;
   }
   else
      reader->base = video->engine.slow_ram;
   reader->index   = address & reader->mask;
}

static INLINE void transform(point_t *point, const float *m, float x, float y, float z)
{
   point->x = x * m[0] + y * m[3] + z * m[6] + m[9];
   point->y = x * m[1] + y * m[4] + z * m[7] + m[10];
   point->z = x * m[2] + y * m[5] + z * m[8] + m[11];
}

/* A point in the space of the eye. Those of objects with two matrices have in the
 * lowest bit of x which it is. */
static INLINE void read_vertex(const engine_t *engine, reader_t *object, bool two_matrices, point_t *point)
{
   const UINT32 x       = NEXT(object);
   const float y        = NEXT_FLOAT(object);
   const float z        = NEXT_FLOAT(object);
   const float *matrix  = two_matrices && (x & 1) ? engine->matrix2 : engine->matrix;

   transform(point, matrix, float_of(x), y, z);
}

/* ...and as the rasterizer gets it */
static INLINE void focus(const engine_t *engine, const point_t *point, point_t *to)
{
   to->x = shortened(point->x * engine->focus_x);
   to->y = shortened(point->y * engine->focus_y);
   to->z = shortened(point->z);
}

#define DOT(a, b) ((a)->x * (b)->x + (a)->y * (b)->y + (a)->z * (b)->z)

static void compute_normal(point_t *normal, const point_t *a, const point_t *b, const point_t *c)
{
   const float x1 = b->x - a->x, y1 = b->y - a->y, z1 = b->z - a->z;
   const float x2 = c->x - a->x, y2 = c->y - a->y, z2 = c->z - a->z;
   float length;

   normal->x = y1 * z2 - z1 * y2;
   normal->y = z1 * x2 - x1 * z2;
   normal->z = x1 * y2 - y1 * x2;
   length    = (float)sqrt(normal->x * normal->x + normal->y * normal->y + normal->z * normal->z);
   if (length != 0.0f)
   {
      const float inverse = 1.0f / length;

      normal->x *= inverse;
      normal->y *= inverse;
      normal->z *= inverse;
   }
}

/* The brightness, 0 to 255, and the side that is seen */
static INLINE UINT32 light(const engine_t *engine, const material_t *material, const point_t *normal, float towards_light,
      float towards_eye, bool highlights)
{
   float luma = towards_light * towards_eye < 0.0f ? 0.0f : towards_light < 0.0f ? -towards_light : towards_light;

   luma       = luma * material->diffuse + material->ambient;
   if (highlights)
   {
      const UINT32 shininess = material->shininess;
      float shine            = 2.0f * towards_light * normal->z - engine->light[2];

      if (shine < 0.0f || !shininess)
         shine  = 0.0f;
      if (shininess >> 1)
         shine *= shine;
      if (shininess >> 2)
         shine *= shine;
      if ((shininess + 1) >> 3)
         shine *= shine;
      luma     += shine * material->scale;
   }
   if (luma > 255.0f)
      luma      = 255.0f;
   return (luma > 0.0f ? (UINT32)luma : 0) | (towards_eye >= 0.0f ? 0 : BACK_FACE);
}

/* A strip of polygons. @normals: they are there, else they are made from the
 * corners. @compact: there is no room for them either, nor for a fourth corner
 * where there is none, and corners have one of two matrices. */
static INLINE void draw_strip(model2_video_t *video, reader_t *object, UINT32 count, bool normals, bool highlights, bool compact)
{
   const engine_t *engine = &video->engine;
   point_t light_vector;
   point_t p0, p1, p2, p3;            /* the last edge and the new points, as the normals need them */
   point_t a, b;

   light_vector.x = engine->light[0];
   light_vector.y = engine->light[1];
   light_vector.z = engine->light[2];
   read_vertex(engine, object, compact, &p0);
   read_vertex(engine, object, compact, &p1);
   focus(engine, &p0, &video->rasterizer.last[0]);
   focus(engine, &p1, &video->rasterizer.last[1]);

   for (; count && video->steps; count--, video->steps--)
   {
      const UINT32 attr          = NEXT(object);
      const material_t *material = &engine->materials[ATTR_MATERIAL(attr)];
      point_t normal;
      float towards_eye, distance;
      UINT32 luma;

      if (!ATTR_ANY(attr))
         break;
      if (normals)
      {
         const float *m = engine->matrix;
         const float x  = NEXT_FLOAT(object);
         const float y  = NEXT_FLOAT(object);
         const float z  = NEXT_FLOAT(object);

         normal.x       = x * m[0] + y * m[3] + z * m[6];
         normal.y       = x * m[1] + y * m[4] + z * m[7];
         normal.z       = x * m[2] + y * m[5] + z * m[8];
      }
      else if (!compact)
         object->index += 3;
      read_vertex(engine, object, compact, &p2);
      if (!normals)
         compute_normal(&normal, &p0, &p1, &p2);

      towards_eye       = DOT(&normal, &p2);
      luma              = light(engine, material, &normal, DOT(&normal, &light_vector), towards_eye, highlights);
      distance          = (float)(engine->materials[ATTR_COEFFICIENT(attr)].coefficient
         * fabs(towards_eye) * engine->lod);

      focus(engine, &p2, &a);
      if (ATTR_QUAD(attr))
      {
         read_vertex(engine, object, compact, &p3);
         focus(engine, &p3, &b);
      }
      else
      {
         p3             = p2;
         if (!compact)
            object->index += 3;
      }
      add_polygon(video, attr & ATTR_RASTERIZER, luma, bits_of(distance) >> 8, &a, &b);

      if (normals)
         continue;
      switch (ATTR_LINK(attr))
      {
         case 1:
            p1 = p2;
            break;
         case 3:
            p0 = p3;
            break;
         default:
            p0 = p2;
            p1 = p3;
            break;
      }
   }
}

/* @command: that of the rasterizer */
static void draw_object(model2_video_t *video, UINT32 command, UINT32 points, UINT32 header, UINT32 address, UINT32 count,
      bool compact)
{
   reader_t object;

   begin_polygons(&video->rasterizer, command, points, header);
   open_polygon_memory(video, address, &object);
   if (!count)                        /* until there is one without polygons */
      count = 0xFFFFF;
   switch (video->engine.mode & 3)
   {
      case 0:
         draw_strip(video, &object, count, true, false, false);
         break;
      case 1:
         draw_strip(video, &object, count, true, true, false);
         break;
      case 2:
         if (compact)
            draw_strip(video, &object, count, false, false, true);
         else
            draw_strip(video, &object, count, false, false, false);
         break;
      default:
         if (compact)
            draw_strip(video, &object, count, false, true, true);
         else
            draw_strip(video, &object, count, false, true, false);
         break;
   }
}

/* Polygons as the rasterizer has them, in the display list itself */
static void draw_direct(model2_video_t *video, UINT32 command, reader_t *list)
{
   UINT32 words[6];
   point_t a, b;
   int i;

   words[0] = NEXT(list);
   words[1] = NEXT(list);
   begin_polygons(&video->rasterizer, command, words[0], words[1]);
   for (i = 0; i < 6; i++)
      words[i] = NEXT(list) >> 8;
   read_point(&video->rasterizer.last[0], &words[0]);
   read_point(&video->rasterizer.last[1], &words[3]);
   for (; video->steps; video->steps--)
   {
      const UINT32 attr = NEXT(list);
      UINT32 luma, distance;

      if (!ATTR_ANY(attr))
         break;
      luma     = NEXT(list) >> 8;
      distance = NEXT(list) >> 8;
      for (i = 0; i < (ATTR_QUAD(attr) ? 6 : 3); i++)
         words[i] = NEXT(list) >> 8;
      read_point(&a, &words[0]);
      if (ATTR_QUAD(attr))
         read_point(&b, &words[3]);
      add_polygon(video, attr & 0xFFFFFF, luma >> 15, distance, &a, &b);
   }
}

/******************************************************************************
 The geometry engine: environment maps

 Objects are drawn twice for those: once for the engine to make texture
 coordinates of their corners, as the matrix turns them, and then with these.
******************************************************************************/

static UINT32 environment_coordinates(const engine_t *engine, reader_t *object)
{
   const float *m = engine->matrix;
   const float x  = NEXT_FLOAT(object);
   const float y  = NEXT_FLOAT(object);
   const float z  = NEXT_FLOAT(object);
   float u        = 1.0f - x * m[0];
   float v        = 1.0f + x * m[1];

   u             -= y * m[3];
   v             += y * m[4];
   u             -= z * m[6];
   v             += z * m[7];
   return ((UINT32)int_of(u * 512.0f) << 16) | ((UINT32)int_of(v * 512.0f) & 0xFFFF);
}

static void store_coordinates(engine_t *engine, UINT32 coordinates)
{
   engine->mesh[engine->mesh_current++ & (MESH_WORDS - 1)] = coordinates;
}

static void draw_mesh(model2_video_t *video, reader_t *list)
{
   engine_t *engine     = &video->engine;
   const UINT32 address = NEXT(list);
   const UINT32 header  = NEXT(list);
   const UINT32 what    = NEXT(list);
   const UINT32 count   = NEXT(list);
   UINT32 left          = count ? count : 0xFFFFF;
   UINT32 points;
   reader_t object;

   open_polygon_memory(video, address, &object);
   if (engine->mesh_mode)             /* there already are some, only how many? */
   {
      for (object.index += 6; left && video->steps; left--, video->steps--, object.index += 9)
      {
         const UINT32 attr = NEXT(&object);

         if (!ATTR_ANY(attr))
            break;
         engine->mesh_current += ATTR_QUAD(attr) ? 4 : 3;
      }
   }
   else
   {
      UINT32 first  = environment_coordinates(engine, &object);
      UINT32 second = environment_coordinates(engine, &object);

      for (; left && video->steps; left--, video->steps--)
      {
         const UINT32 attr = NEXT(&object);
         UINT32 third, fourth;

         if (!ATTR_ANY(attr))
            break;
         object.index += 3;
         third         = environment_coordinates(engine, &object);
         store_coordinates(engine, second);
         store_coordinates(engine, first);
         store_coordinates(engine, third);
         if (ATTR_QUAD(attr))
         {
            fourth     = environment_coordinates(engine, &object);
            store_coordinates(engine, fourth);
            if (!(attr & 0x100))
            {
               first   = third;
               second  = fourth;
            }
            else if (!(attr & 0x200))
               second  = third;
            else
               first   = fourth;
         }
         else
         {
            object.index += 3;
            if (ATTR_LINK(attr) == 3)
               first   = third;
            else
               second  = third;
         }
      }
   }

   points                    = engine->mesh_texture_next;
   engine->mesh_texture_next = engine->mesh_texture_start + 2 * (engine->mesh_current - MESH_BASE);
   draw_object(video, COMMAND_POLYGONS, points, header, what, count, false);
}

static void set_mesh_mode(engine_t *engine, UINT32 mode)
{
   if (!mode)
   {
      engine->mesh_begin         = MESH_BASE;
      engine->mesh_texture_begin = engine->mesh_texture_start;
   }
   else if (!engine->mesh_mode)
      engine->mesh_texture_end   = engine->mesh_texture_next;
   engine->mesh_mode             = mode;
}

/* Hands the coordinates to the rasterizer */
static void flush_mesh(model2_video_t *video, UINT32 start)
{
   engine_t *engine   = &video->engine;
   UINT32 count       = (engine->mesh_texture_end - engine->mesh_texture_begin) & ~1u;
   UINT32 i;

   if (count > TEXTURE_WORDS)
      count           = TEXTURE_WORDS;
   for (i = 0; i < count; i++)
   {
      const UINT32 word = engine->mesh[(engine->mesh_begin + i / 2) & (MESH_WORDS - 1)];

      write_memory(&video->rasterizer, engine->mesh_texture_begin + i, word >> (16 * (i & 1)));
   }
   engine->mesh_begin         = MESH_BASE;
   engine->mesh_current       = MESH_BASE;
   engine->mesh_texture_start = start;
   engine->mesh_texture_begin = start;
   engine->mesh_texture_next  = start;
   engine->mesh_texture_end   = start;
   engine->mesh_mode          = 0;
}

/******************************************************************************
 The geometry engine: the display list
******************************************************************************/

/* A count from the list. None needs more than there is of it. */
#define NEXT_COUNT(list) limit_count(NEXT(list))

static UINT32 limit_count(UINT32 count)
{
   return count < MODEL2_BUFFER_WORDS ? count : MODEL2_BUFFER_WORDS;
}

static void read_floats(reader_t *list, float *to, int count)
{
   while (count--)
      *to++ = NEXT_FLOAT(list);
}

static void load_memory(model2_video_t *video, reader_t *list, bool bytes)
{
   UINT32 address = NEXT(list);
   UINT32 count   = NEXT_COUNT(list);
   int i;

   for (; count; count--)
   {
      const UINT32 data = NEXT(list);

      if (!bytes)
         write_memory(&video->rasterizer, address++, data);
      for (i = 0; bytes && i < 32; i += 8)
         write_memory(&video->rasterizer, address++, (data >> i) & 0xFF);
   }
}

static void load_polygons(engine_t *engine, reader_t *list)
{
   UINT32 address = NEXT(list);
   UINT32 *to     = (address & 0x1000000) ? engine->fast_ram : engine->slow_ram;
   UINT32 count   = NEXT_COUNT(list);

   for (; count; count--)
      to[address++ & (POLYGON_WORDS - 1)] = NEXT(list);
}

static void load_materials(model2_video_t *video, reader_t *list)
{
   UINT32 index = NEXT(list);
   UINT32 count = NEXT_COUNT(list);

   if (!(video->features & MODEL2_INDEXED_LIGHTS))
      index   >>= 2;                  /* the address of the first of four values */
   for (; count; count--, index++)
   {
      material_t *material  = &video->engine.materials[index & 31];
      const UINT32 word     = NEXT(list);

      material->diffuse     = (float)(word & 0xFF);
      material->ambient     = (float)((word >> 8) & 0xFF);
      material->scale       = (float)((word >> 16) & 0xFF);
      material->shininess   = word >> 24;
      material->coefficient = NEXT_FLOAT(list);
   }
}

/* The engine tests itself as the board starts. There are only LEDs to tell. */
static void skip_test(reader_t *list)
{
   UINT32 blocks;

   list->index += 32;
   blocks       = NEXT(list);
   list->index += blocks * 3;
}

/* False for the last one */
static bool run_command(model2_video_t *video, UINT32 op, reader_t *list)
{
   engine_t *engine     = &video->engine;
   const UINT32 command = op >> 23;
   const bool meshes    = (video->features & MODEL2_MESHES) != 0;
   const bool matrices  = (video->features & MODEL2_TWO_MATRICES) != 0;
   UINT32 words[6];
   int i;

   /* The upper half are the same, but for some games */
   switch (command & 31)
   {
      case 0x00:
         break;
      case 0x01:
      case 0x11:
      {
         const bool compact = matrices && (command & 31) == 0x11;

         for (i = 0; i < 4; i++)
            words[i] = NEXT(list);
         /* These have the centre along with what they repeat of the command */
         draw_object(video, compact ? op & 0xC0 : command, words[0], words[1], words[2], words[3], compact);
         break;
      }
      case 0x02:
      case 0x12:
         draw_direct(video, command - 1, list);
         break;
      case 0x03:
      case 0x13:
         for (i = 0; i < 6; i++)
         {
            const UINT32 word = NEXT(list);

            words[i] = ((word >> 4) & 0xFFF000) | (word & 0xFFF);
         }
         set_window(video, words);
         break;
      case 0x04:
         load_memory(video, list, false);
         break;
      case 0x14:
         load_memory(video, list, true);
         break;
      case 0x05:
      case 0x15:
         load_polygons(engine, list);
         break;
      case 0x06:
         load_materials(video, list);
         break;
      case 0x07:
      case 0x17:
         engine->mode = NEXT(list);
         break;
      case 0x08:
      case 0x18:
         video->rasterizer.depth_mode = (INT32)(NEXT(list) & 0xFFFFFF00);
         break;
      case 0x09:
      case 0x19:
         engine->focus_x = NEXT_FLOAT(list);
         engine->focus_y = NEXT_FLOAT(list);
         break;
      case 0x0A:
         read_floats(list, engine->light, 3);
         break;
      case 0x0B:
         read_floats(list, engine->matrix, 12);
         break;
      case 0x0C:
         read_floats(list, &engine->matrix[9], 3);
         break;
      case 0x0D:
         DebugLog("Model 2: the display list wants memory of the engine\n");
         list->index += 2;
         break;
      case 0x0E:
         skip_test(list);
         break;
      case 0x0F:
      case 0x1F:
         return false;
      case 0x10:
         list->index++;
         break;
      case 0x16:
         engine->lod = NEXT_FLOAT(list);
         break;
      case 0x1A:
         if (meshes)
            set_mesh_mode(engine, NEXT(list));
         else
            read_floats(list, engine->light, 3);
         break;
      case 0x1B:
         if (meshes)
            draw_mesh(video, list);
         else
            read_floats(list, matrices ? engine->matrix2 : engine->matrix, 12);
         break;
      case 0x1C:
         if (meshes)
            flush_mesh(video, NEXT(list));
         else if (matrices)
            memcpy(engine->matrix2, engine->matrix, sizeof(engine->matrix2));
         else
            read_floats(list, &engine->matrix[9], 3);
         break;
      case 0x1D:                      /* a program for the engine, for debugging */
         list->index++;
         words[0]     = NEXT_COUNT(list);
         list->index += words[0] * 3;
         break;
      case 0x1E:
         list->index++;
         break;
      default:
         break;
   }
   return true;
}

void model2_video_parse(model2_video_t *video, UINT32 address)
{
   reader_t list;
   unsigned steps;

   begin_frame(video);
   video->steps = MAX_STEPS;
   list.base  = video->memory.buffer_ram;
   list.mask  = MODEL2_BUFFER_WORDS - 1;
   list.index = (address & 0x1FFFF) / 4;
   for (steps = 0; steps < 0x8000 && list.index < MODEL2_BUFFER_WORDS; steps++)
   {
      const UINT32 op = NEXT(&list);

      if (op & 0x80000000)
         list.index = (op & 0x1FFFF) / 4;
      else if (!run_command(video, op, &list))
         break;
   }
}

/******************************************************************************
 Sorting
******************************************************************************/

/* The polygons from front to back: later windows first, then what is nearer, and of
 * two that are as near the later one */
static const UINT16 *sort_polygons(model2_video_t *video)
{
   const polygon_t *polygons = video->polygons;
   const unsigned count      = video->rasterizer.num_polygons;
   UINT16 *from              = video->order[0];
   UINT16 *to                = video->order[1];
   unsigned i, digit;

   for (i = 0; i < count; i++)
      from[i] = (UINT16)(count - 1 - i);
   for (digit = 0; digit < 3; digit++)
   {
      unsigned starts[256];
      unsigned sum = 0;
      UINT16 *swap;

      /* Depths are as good as 16 bits, windows are the last 8 */
#define DIGIT(polygon) (digit == 2 ? 255u - (polygon)->window : digit ? (polygon)->depth >> 8 : (polygon)->depth & 255u)
      memset(starts, 0, sizeof(starts));
      for (i = 0; i < count; i++)
         starts[DIGIT(&polygons[i])]++;
      if (count && starts[DIGIT(&polygons[0])] == count)
         continue;
      for (i = 0; i < 256; i++)
      {
         const unsigned here = starts[i];

         starts[i] = sum;
         sum      += here;
      }
      for (i = 0; i < count; i++)
         to[starts[DIGIT(&polygons[from[i]])]++] = from[i];
#undef DIGIT
      swap = from;
      from = to;
      to   = swap;
   }
   return from;
}

/* The part of the screen that a window is, all inside. False if there is none. */
static bool get_viewport(const model2_video_t *video, const window_t *window, int extension, int *rect)
{
   const rasterizer_t *raster = &video->rasterizer;

   rect[0] = (extension ? left_side(video, window->viewport[0]) : window->viewport[0]) + raster->clip_x;
   rect[1] = MODEL2_HEIGHT - window->viewport[3] + raster->clip_y;
   rect[2] = (extension ? right_side(video, window->viewport[2]) : window->viewport[2]) + raster->clip_x;
   rect[3] = MODEL2_HEIGHT - window->viewport[1] + raster->clip_y;
   if (rect[0] < -extension)
      rect[0] = -extension;
   if (rect[1] < 0)
      rect[1] = 0;
   if (rect[2] > MODEL2_WIDTH - 1 + extension)
      rect[2] = MODEL2_WIDTH - 1 + extension;
   if (rect[3] > MODEL2_HEIGHT - 1)
      rect[3] = MODEL2_HEIGHT - 1;
   return rect[0] <= rect[2] && rect[1] <= rect[3];
}

#define IS_TEXTURED(polygon) ((polygon)->header[0] & 0x4000)

unsigned model2_video_build(model2_video_t *video, const model2_vertex_t **vertices, bool *changed)
{
   const rasterizer_t *raster = &video->rasterizer;
   const UINT16 *order;
   model2_vertex_t *out;
   unsigned i;
   int j;

   *vertices = video->vertices;
   *changed  = !video->built;
   if (video->built)
      return video->num_vertices;

   order     = sort_polygons(video);
   out       = video->vertices;
   for (i = raster->num_polygons; i--; )
   {
      const polygon_t *polygon = &video->polygons[order[i]];
      const window_t *window   = &video->windows[polygon->window];
      const float scale        = IS_TEXTURED(polygon) ? 1.0f / 8.0f : 0.0f;
      const float centre_x     = (float)(raster->x_offset + window->centres[polygon->centre][0]);
      const float centre_y     = (float)(MODEL2_HEIGHT - window->centres[polygon->centre][1] + raster->y_offset);
      const INT32 lod          = polygon->lod < -32768 ? -32768 : polygon->lod > 32767 ? 32767 : polygon->lod;
      int rect[4];

      if (polygon->window > raster->num_windows || !get_viewport(video, window, video->extension, rect))
         continue;
      for (j = 0; j < 4; j++, out++)
      {
         const corner_t *corner = &polygon->corners[j < polygon->count ? j : 2];

         out->x        = centre_x * corner->z + corner->x;
         out->y        = centre_y * corner->z - corner->y;
         out->w        = corner->z;
         out->u        = corner->u * scale;
         out->v        = corner->v * scale;
         out->clip[0]  = (float)rect[0];
         out->clip[1]  = (float)rect[1];
         out->clip[2]  = (float)rect[2];
         out->clip[3]  = (float)rect[3];
         out->header01 = polygon->header[0] | ((UINT32)polygon->header[1] << 16);
         out->header23 = polygon->header[2] | ((UINT32)polygon->header[3] << 16);
         out->luma_lod = polygon->luma | ((UINT32)lod << 16);
      }
   }
   video->num_vertices = (unsigned)(out - video->vertices);
   video->built        = true;
   return video->num_vertices;
}

/******************************************************************************
 Drawing without a GPU
******************************************************************************/

/* What the pixels of a polygon have in common */
typedef struct surface
{
   const UINT32 *sheets[2];           /* that of the texture, and the other */
   const UINT8 *lumas;                /* 128 of them, by the texel */
   UINT32 colours[64];                /* by the luma */
   UINT32 luma;
   INT32 lod;
   INT32 max_level;
   UINT32 width, height;
   UINT32 x, y;                       /* where the texture is in the sheet */
   UINT32 micro_x, micro_y;
   int micro_lod;                     /* the microtexture is 2, 4, 16 or 256 times as fine */
   bool wrap_x, wrap_y;               /* smoothly */
   bool mirror_x, mirror_y;
   bool translucent;                  /* white texels are not there */
   bool textured;
   bool microtextured;
   bool checkered;                    /* only every other pixel */
   bool have_colours;
} surface_t;

/* Texels are 4 bits. The right half of a sheet lies below the left in memory, but
 * with its upper and lower half swapped. */
static INLINE UINT32 texel(const UINT32 *sheet, UINT32 x, UINT32 y)
{
   if (x >= 1024)
   {
      x -= 1024;
      y ^= 1024;
   }
   /* A texture can be larger than what there is after its place */
   return (sheet[(((y >> 1) << 8) + (x >> 2)) & (MODEL2_SHEET_WORDS - 1)] >> (((x & 2) << 3) + (~y & 1) * 8 + (~x & 1) * 4)) & 15;
}

#define LERP(a, b, part) (((a) + ((((b) - (a)) * (part)) >> 8)) & 0x00FF00FF)

/* A filtered texel, 0 to 255, with another such number above that tells how much of
 * it is there. @level: -1 is the microtexture. */
static INLINE UINT32 sample(const surface_t *surface, INT32 level, INT32 u, INT32 v, bool translucent)
{
   const UINT32 *sheet;
   UINT32 width, height, x, y;
   UINT32 u0, u1, v0, v1, part_u, part_v;
   UINT32 t00, t01, t10, t11;

   if (level < 0)
   {
      width  = 128;
      height = 128;
      x      = surface->micro_x;
      y      = surface->micro_y;
      sheet  = surface->sheets[1];
      u      = (INT32)((UINT32)u << (1 << surface->micro_lod));
      v      = (INT32)((UINT32)v << (1 << surface->micro_lod));
   }
   else
   {
      width  = surface->width >> level;
      height = surface->height >> level;
      x      = ((surface->x - 2048) >> level) & 2047;
      y      = ((surface->y - 1024) >> level) & 1023;
      sheet  = surface->sheets[level & 1];
      u    >>= level;
      v    >>= level;
   }
   if (surface->mirror_x && ((UINT32)u & (width << 8)))
      u      = ~u;
   if (surface->mirror_y && ((UINT32)v & (height << 8)))
      v      = ~v;

   u         = (INT32)((UINT32)u - 0x80);
   v         = (INT32)((UINT32)v - 0x80);
   part_u    = (UINT32)u & 0xFF;
   part_v    = (UINT32)v & 0xFF;
   u0        = ((UINT32)u >> 8) & (width - 1);
   u1        = (u0 + 1) & (width - 1);
   v0        = ((UINT32)v >> 8) & (height - 1);
   v1        = (v0 + 1) & (height - 1);

   /* The texels at its sides are not mixed with those of the opposite */
   if (!u1 && !surface->wrap_x)
   {
      if (part_u >= 0x80)
      {
         u0     = 0;
         u1     = 1;
         part_u = 0;
      }
      else
      {
         u1     = u0;
         u0--;
         part_u = 0x100;
      }
   }
   if (!v1 && !surface->wrap_y)
   {
      if (part_v >= 0x80)
      {
         v0     = 0;
         v1     = 1;
         part_v = 0;
      }
      else
      {
         v1     = v0;
         v0--;
         part_v = 0x100;
      }
   }

   t00 = texel(sheet, x + u0, y + v0) << 4;
   t01 = texel(sheet, x + u1, y + v0) << 4;
   t10 = texel(sheet, x + u0, y + v1) << 4;
   t11 = texel(sheet, x + u1, y + v1) << 4;
   if (translucent)
   {
      if (t00 != 0xF0)
         t00 |= 0x800000;
      if (t01 != 0xF0)
         t01 |= 0x800000;
      if (t10 != 0xF0)
         t10 |= 0x800000;
      if (t11 != 0xF0)
         t11 |= 0x800000;
      /* One that is not there takes the brightness of its neighbour */
      if (t00 == 0xF0)
         t00  = t01 & 0xFF;
      if (t01 == 0xF0)
         t01  = t00 & 0xFF;
      if (t10 == 0xF0)
         t10  = t11 & 0xFF;
      if (t11 == 0xF0)
         t11  = t10 & 0xFF;
   }
   t00 = LERP(t00, t01, part_u);
   t10 = LERP(t10, t11, part_u);
   if (translucent)
   {
      if (t00 == 0xF0)
         t00  = t10 & 0xFF;
      if (t10 == 0xF0)
         t10  = t00 & 0xFF;
   }
   return LERP(t00, t10, part_v);
}

/* The logarithms of 1 to 2, times 256 */
static const UINT8 logs[MODEL2_LOGS] =
{
     0,   2,   5,   8,  11,  14,  16,  19,  22,  25,  27,  30,  33,  35,  38,  40,
    43,  46,  48,  51,  53,  56,  58,  61,  63,  65,  68,  70,  73,  75,  77,  80,
    82,  84,  87,  89,  91,  93,  96,  98, 100, 102, 104, 106, 109, 111, 113, 115,
   117, 119, 121, 123, 125, 127, 129, 132, 134, 136, 138, 140, 141, 143, 145, 147,
   149, 151, 153, 155, 157, 159, 161, 162, 164, 166, 168, 170, 172, 173, 175, 177,
   179, 181, 182, 184, 186, 188, 189, 191, 193, 194, 196, 198, 200, 201, 203, 205,
   206, 208, 209, 211, 213, 214, 216, 218, 219, 221, 222, 224, 225, 227, 229, 230,
   232, 233, 235, 236, 238, 239, 241, 242, 244, 245, 247, 248, 250, 251, 253, 254
};
UINT8 model2_video_log(unsigned number)
{
   return logs[number & (MODEL2_LOGS - 1)];
}

/* The logarithm of a number, with 8 bits after the point */
static INLINE INT32 log2_of(float number)
{
   const UINT32 bits = bits_of(number) >> 16;

   if (number < 0.0f)
      return 0;
   return (((INT32)(bits >> 7) - 127) * 256) | logs[bits & 127];
}

static void setup_surface(const model2_video_t *video, const polygon_t *polygon, surface_t *surface)
{
   const UINT32 h0       = polygon->header[0];
   const UINT32 h2       = polygon->header[2];
   const int sheet       = (h2 >> 12) & 1;
   UINT32 smaller;

   surface->luma         = polygon->luma;
   surface->lod          = polygon->lod;
   surface->checkered    = (h0 & 0x8000) != 0;
   surface->textured     = IS_TEXTURED(polygon) != 0;
   surface->translucent  = (h0 & 0x2000) != 0;
   surface->have_colours = false;
   if (!surface->textured)
      return;
   surface->lumas        = &video->memory.luma_ram[(polygon->header[1] & 0xFF) << 7];
   surface->sheets[0]    = video->memory.sheets[sheet];
   surface->sheets[1]    = video->memory.sheets[sheet ^ 1];
   surface->width        = 32u << (h0 & 7);
   surface->height       = 32u << ((h0 >> 3) & 7);
   surface->mirror_x     = (h0 & 0x100) != 0;
   surface->mirror_y     = (h0 & 0x200) != 0;
   surface->wrap_x       = (h0 & 0x40) && !surface->mirror_x;
   surface->wrap_y       = (h0 & 0x80) && !surface->mirror_y;
   surface->x            = 32 * (h2 & 63);
   surface->y            = 32 * ((h2 >> 6) & 31);
   surface->microtextured = (h0 & 0x1000) != 0;
   surface->micro_lod    = (int)((h0 >> 10) & 3);
   surface->micro_x      = 128 * ((h2 >> 13) & 1);
   surface->micro_y      = 128 * ((h2 >> 14) & 3);
   /* The smallest level has two texels at its shorter side */
   smaller               = surface->width < surface->height ? surface->width : surface->height;
   for (surface->max_level = -1; smaller > 1; smaller >>= 1)
      surface->max_level++;
}

void model2_video_colours(const model2_video_t *video, unsigned number, UINT32 *colours)
{
   const model2_memory_t *memory = &video->memory;
   const UINT32 colour           = memory->palette_ram[0x1000 + number];
   const UINT16 *red             = &memory->colour_tables[(colour & 31) << 8];
   const UINT16 *green           = &memory->colour_tables[0x2000 + (((colour >> 5) & 31) << 8)];
   const UINT16 *blue            = &memory->colour_tables[0x4000 + (((colour >> 10) & 31) << 8)];
   int i;

   for (i = 0; i < 64; i++)
      colours[i]                 = 0xFF000000 | ((UINT32)memory->gamma[blue[i] & 0xFF] << 16)
         | ((UINT32)memory->gamma[green[i] & 0xFF] << 8) | memory->gamma[red[i] & 0xFF];
}

/* The pixels @x to @end of a row where there is nothing in front. @over_z, @over_u
 * and @over_v are 1 / z, u / z and v / z at the first, with what a pixel adds. */
static INLINE void draw_textured(const surface_t *surface, UINT32 *row, int x, int end, int step, float over_z, float over_u,
      float over_v, float add_z, float add_u, float add_v, bool translucent)
{
   for (; x < end; x += step, over_z += add_z, over_u += add_u, over_v += add_v)
   {
      float z;
      INT32 lod, level, u, v;
      UINT32 value, luma;

      if (row[x])
         continue;
      z         = 1.0f / over_z;
      u         = int_of(over_u * z * 256.0f);
      v         = int_of(over_v * z * 256.0f);
      lod       = log2_of(z) - surface->lod;
      level     = lod >> 7;
      if (level > surface->max_level)
         level  = surface->max_level;
      if (level < 0)
         level  = 0;

      value     = sample(surface, level, u, v, translucent);
      if (lod > 0 && level < surface->max_level)
      {
         const UINT32 next = sample(surface, level + 1, u, v, translucent);

         value  = LERP(value, next, (UINT32)(lod & 127) << 1);
      }
      else if (lod < 0 && surface->microtextured)
      {
         const UINT32 micro = sample(surface, -1, u, v, translucent);
         INT32 part         = -lod >> surface->micro_lod;

         if (part > 127)
            part = 127;
         value  = LERP(value, micro, (UINT32)part);
      }
      if (translucent)
      {
         if (value < 0x400000)
            continue;
         value &= 0xFF;
      }
      luma      = surface->lumas[value >> 1] * surface->luma / 256;
      row[x]    = surface->colours[luma < 63 ? luma : 63];
   }
}

#define PIECE 8                       /* pixels of a quad that is not flat, between which it is taken to be */

/* A row of a quad: see Model2Quad.h */
static void draw_bent(const model2_quad_t *quad, const surface_t *surface, UINT32 *row, int x, int end, int y)
{
   double from[3], to[3];
   double from_x, to_x;
   const int step = surface->checkered ? 2 : 1;

   if (surface->checkered && !((x ^ y) & 1))
      x++;
   from_x         = x + 0.5;
   if (x < end)
      model2_quad_at(quad, from_x, y + 0.5, from);
   while (x < end)
   {
      const int next = MIN(x + PIECE, end);
      float add[3];
      int k;

      /* Not beyond the last pixel, where the quad may be over */
      to_x           = next < end ? next + 0.5 : end - 0.5;
      add[0]         = add[1] = add[2] = 0.0f;
      if (to_x > from_x)
      {
         model2_quad_at(quad, to_x, y + 0.5, to);
         for (k = 0; k < 3; k++)
            add[k]   = (float)((to[k] - from[k]) * step / (to_x - from_x));
      }
      if (surface->translucent)
         draw_textured(surface, row, x, next, step, (float)from[0], (float)from[1], (float)from[2], add[0], add[1], add[2], true);
      else
         draw_textured(surface, row, x, next, step, (float)from[0], (float)from[1], (float)from[2], add[0], add[1], add[2], false);
      for (k = 0; k < 3 && next < end; k++)
         from[k]     = to[k];
      from_x         = to_x;
      x              = next;
   }
}

typedef struct screen_point
{
   float x, y;
   float p[3];
} screen_point_t;

static void draw_polygon(model2_video_t *video, const polygon_t *polygon)
{
   const rasterizer_t *raster = &video->rasterizer;
   const window_t *window     = &video->windows[polygon->window];
   const INT16 *centre        = window->centres[polygon->centre];
   screen_point_t points[8];
   corner_t corners[8];
   surface_t surface;
   float slope_x[3], slope_y[3];
   float best = 0.0f, top, bottom;
   model2_quad_t quad;
   float places[4][5], view[4];
   bool is_bent = false;
   int rect[4];
   int count, first, last, i, k, y;

   setup_surface(video, polygon, &surface);
   if (!get_viewport(video, window, 0, rect) || (surface.translucent && !surface.textured))
      return;
   count = clip_polygon(&window->planes[polygon->centre], polygon->corners, polygon->count, corners);
   if (count < 3)
      return;

   for (i = 0; i < count; i++)
   {
      const corner_t *corner = &corners[i];
      const float z          = corner->z + FLT_MIN;

      points[i].x            = (float)(raster->x_offset + centre[0]) + corner->x / z;
      points[i].y            = (float)(MODEL2_HEIGHT - centre[1] + raster->y_offset) - corner->y / z;
      points[i].p[0]         = 1.0f / z;
      points[i].p[1]         = corner->u * points[i].p[0] * (1.0f / 8.0f);
      points[i].p[2]         = corner->v * points[i].p[0] * (1.0f / 8.0f);
   }

   /* How the three change over the screen, from the largest triangle at the first corner */
   for (k = 0; k < 3; k++)
      slope_x[k] = slope_y[k] = 0.0f;
   for (i = 1; i + 1 < count; i++)
   {
      const float x1   = points[i].x - points[0].x;
      const float y1   = points[i].y - points[0].y;
      const float x2   = points[i + 1].x - points[0].x;
      const float y2   = points[i + 1].y - points[0].y;
      const float area = x1 * y2 - x2 * y1;

      if (!(fabs(area) > fabs(best)))
         continue;
      best = area;
      for (k = 0; k < 3; k++)
      {
         const float p1 = points[i].p[k] - points[0].p[k];
         const float p2 = points[i + 1].p[k] - points[0].p[k];

         slope_x[k]     = (p1 * y2 - p2 * y1) / area;
         slope_y[k]     = (p2 * x1 - p1 * x2) / area;
      }
   }
   if (best == 0.0f || best != best)
      return;
   if (video->quads && surface.textured && polygon->count == 4)
   {
      const float *all[4];

      for (i = 0; i < 4; i++)
      {
         const corner_t *corner = &polygon->corners[i];

         places[i][0] = (float)(raster->x_offset + centre[0]) * corner->z + corner->x;
         places[i][1] = (float)(MODEL2_HEIGHT - centre[1] + raster->y_offset) * corner->z - corner->y;
         places[i][2] = corner->z;
         places[i][3] = corner->u * (1.0f / 8.0f);
         places[i][4] = corner->v * (1.0f / 8.0f);
         view[i]      = (float)rect[i];
         all[i]       = places[i];
      }
      is_bent = model2_quad_init(&quad, all, view);
   }

   top    = points[0].y;
   bottom = points[0].y;
   for (i = 1; i < count; i++)
   {
      if (points[i].y < top)
         top    = points[i].y;
      if (points[i].y > bottom)
         bottom = points[i].y;
   }
   first = int_of((float)floor(top + 0.5f));
   last  = int_of((float)floor(bottom + 0.5f));
   if (first < rect[1])
      first = rect[1];
   if (last > rect[3] + 1)
      last  = rect[3] + 1;

   for (y = first; y < last; y++)
   {
      UINT32 *row        = video->picture[y];
      const float middle = (float)y + 0.5f;
      float left         = FLT_MAX;
      float right        = -FLT_MAX;
      int x, end;

      for (i = 0; i < count; i++)
      {
         const screen_point_t *a = &points[i];
         const screen_point_t *b = &points[i + 1 < count ? i + 1 : 0];

         if ((a->y <= middle && b->y > middle) || (b->y <= middle && a->y > middle))
         {
            const float at = a->x + (middle - a->y) * (b->x - a->x) / (b->y - a->y);

            if (at < left)
               left  = at;
            if (at > right)
               right = at;
         }
      }
      if (left > right)
         continue;
      x   = int_of((float)floor(left + 0.5f));
      end = int_of((float)floor(right + 0.5f));
      if (x < rect[0])
         x   = rect[0];
      if (end > rect[2] + 1)
         end = rect[2] + 1;
      if (x >= end)
         continue;
      if (!surface.have_colours)
      {
         model2_video_colours(video, (polygon->header[3] >> 6) & 0x3FF, surface.colours);
         surface.have_colours = true;
      }

      if (!surface.textured)
      {
         const UINT32 colour = surface.colours[surface.luma >> 2];

         if (surface.checkered)
         {
            for (x += !((x ^ y) & 1); x < end; x += 2)
               if (!row[x])
                  row[x] = colour;
         }
         else
         {
            for (; x < end; x++)
               if (!row[x])
                  row[x] = colour;
         }
      }
      else if (is_bent)
         draw_bent(&quad, &surface, row, x, end, y);
      else
      {
         const float across = (float)x + 0.5f - points[0].x;
         const float down   = middle - points[0].y;
         float start[3], add[3];
         int step           = 1;

         for (k = 0; k < 3; k++)
         {
            start[k] = points[0].p[k] + slope_x[k] * across + slope_y[k] * down;
            add[k]   = slope_x[k];
         }
         if (surface.checkered)
         {
            step = 2;
            if (!((x ^ y) & 1))
            {
               x++;
               for (k = 0; k < 3; k++)
                  start[k] += add[k];
            }
            for (k = 0; k < 3; k++)
               add[k] *= 2.0f;
         }
         if (surface.translucent)
            draw_textured(&surface, row, x, end, step, start[0], start[1], start[2], add[0], add[1], add[2], true);
         else
            draw_textured(&surface, row, x, end, step, start[0], start[1], start[2], add[0], add[1], add[2], false);
      }
   }
}

void model2_video_draw(model2_video_t *video, UINT32 *picture, unsigned pitch)
{
   int x, y;

   if (!video->drawn && video->rasterizer.num_polygons)
   {
      const UINT16 *order = sort_polygons(video);
      unsigned i;

      memset(video->picture, 0, sizeof(video->picture));
      for (i = 0; i < video->rasterizer.num_polygons; i++)
      {
         const polygon_t *polygon = &video->polygons[order[i]];

         if (polygon->window <= video->rasterizer.num_windows)
            draw_polygon(video, polygon);
      }
      video->drawn = true;
   }
   if (!video->drawn)
      return;
   for (y = 0; y < MODEL2_HEIGHT; y++, picture += pitch)
   {
      const UINT32 *row = video->picture[y];

      for (x = 0; x < MODEL2_WIDTH; x++)
         picture[x] = row[x] ? row[x] : picture[x];
   }
}

/******************************************************************************
 Interface
******************************************************************************/

void model2_video_set_hsync(model2_video_t *video, UINT16 data)
{
   video->rasterizer.x_offset = (INT16)(84 + (INT16)data);
   video->rasterizer.clip_x   = video->rasterizer.x_offset;
}

void model2_video_set_vsync(model2_video_t *video, UINT16 data)
{
   video->rasterizer.y_offset = (INT16)(130 + (INT16)data);
   video->rasterizer.clip_y   = video->rasterizer.y_offset;
}

void model2_video_set_z_clip(model2_video_t *video, UINT8 data)
{
   video->rasterizer.z_clip = data;
}

unsigned model2_video_num_polygons(const model2_video_t *video)
{
   return video->rasterizer.num_polygons;
}

void model2_video_get_offset(const model2_video_t *video, int *x, int *y)
{
   *x = video->rasterizer.x_offset;
   *y = video->rasterizer.y_offset;
}

void model2_video_set_quads(model2_video_t *video, bool on)
{
   video->quads = on;
   video->drawn = false;
}

void model2_video_set_extension(model2_video_t *video, int pixels)
{
   if (pixels < 0)
      pixels = 0;
   if (pixels == video->extension)
      return;
   video->extension = pixels;
   compute_planes(video, &video->windows[video->rasterizer.num_windows]);
   video->built     = false;
}

void model2_video_reset(model2_video_t *video)
{
   rasterizer_t *raster = &video->rasterizer;

   begin_frame(video);
   raster->command  = COMMAND_NONE;
   raster->x_offset = 0;
   raster->y_offset = 0;
   raster->clip_x   = 90;
   raster->clip_y   = -8;
}

model2_video_t *model2_video_new(const model2_memory_t *memory, unsigned features)
{
   model2_video_t *video = (model2_video_t *)calloc(1, sizeof(*video));

   if (!video)
      return NULL;
   video->memory   = *memory;
   video->features = features;
   video->engine.mesh_begin         = MESH_BASE;
   video->engine.mesh_current       = MESH_BASE;
   video->engine.mesh_texture_start = 0x80C000;
   video->engine.mesh_texture_begin = 0x80C000;
   video->engine.mesh_texture_next  = 0x80C000;
   video->engine.mesh_texture_end   = 0x80C000;
   model2_video_reset(video);
   compute_planes(video, &video->windows[0]);
   return video;
}

void model2_video_free(model2_video_t *video)
{
   free(video);
}

/* The polygons are in it, as games do not make new ones for every frame. What is left
 * from others is cleared, for the same moment to always give the same state. */
void model2_video_save_state(model2_video_t *video, blockfile_t *file)
{
   const unsigned count   = video->rasterizer.num_polygons;
   const unsigned touched = NUM_TOUCHED(&video->rasterizer);

   if (video->num_written < touched)
      video->num_written  = touched;
   if (video->num_written > count)
      memset(&video->polygons[count], 0, (video->num_written - count) * sizeof(video->polygons[0]));
   video->num_written     = count;
   blockfile_new_block(file, "Model 2 Video", "");
   blockfile_write(file, &video->engine, sizeof(video->engine));
   blockfile_write(file, &video->rasterizer, sizeof(video->rasterizer));
   blockfile_write(file, video->windows, sizeof(video->windows));
   blockfile_write(file, video->polygons, sizeof(video->polygons));
}

void model2_video_load_state(model2_video_t *video, blockfile_t *file)
{
   rasterizer_t *raster = &video->rasterizer;
   UINT32 i;

   if (!blockfile_find_block(file, "Model 2 Video"))
   {
      ErrorLog("Unable to load Model 2 video state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, &video->engine, sizeof(video->engine));
   blockfile_read(file, raster, sizeof(*raster));
   blockfile_read(file, video->windows, sizeof(video->windows));
   if (raster->num_polygons > MAX_POLYGONS)
      raster->num_polygons = 0;
   blockfile_read(file, video->polygons, sizeof(video->polygons));
   video->num_written = MAX_POLYGONS;

   /* These are indices, or tell how much of an array there is */
   raster->num_windows %= MAX_WINDOWS;
   raster->centre      &= 3;
   if (raster->num_words > 16)
      raster->command   = COMMAND_NONE;
   for (i = 0; i < raster->num_polygons; i++)
   {
      video->polygons[i].centre  &= 3;
      video->polygons[i].count    = video->polygons[i].count == 3 ? 3 : 4;
   }
   for (i = 0; i <= raster->num_windows; i++)
      compute_planes(video, &video->windows[i]);
   video->drawn = false;
   video->built = false;
}
