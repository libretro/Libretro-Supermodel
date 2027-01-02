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
 * Namco23Picture.c
 *
 * See Namco23Picture.h.
 *
 * The polygons are drawn from the nearest on, so that a pixel gets only one of them. Nothing is seen through any of
 * them but the background, whose colour the mixer adds to those with an alpha. A polygon is drawn a line at a time: what it has at its edges changes
 * evenly along them, and what a pixel has does between those.
 *
 * No line has to do with another, so that several threads can draw bands of them: see draw_band().
 *
 * Where a game doesn't clear the screen it still has what was drawn there two frames ago. That is not kept as pixels,
 * but as the polygons that are still seen: see settle_frame(). So it is the same with a GPU at any resolution, and
 * the mixer's fog and fades are those of now, as on a board, where these come after the pictures.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <compat/intrinsics.h>
#include <features/features_cpu.h>
#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "CPU/VectorTargets.h"
#include "Graphics/ColourRuns.h"
#include "Namco23Picture.h"

/* What a run of pixels has. This is done in steps, most of them loops that can be done for several at a time. */
typedef struct run
{
   INT32 u[NAMCO23_WIDTH], v[NAMCO23_WIDTH];
   INT32 light[NAMCO23_WIDTH];           /* 100 for a colour as it is */
   UINT32 tile[NAMCO23_WIDTH];           /* the number of it, */
   UINT32 inside[NAMCO23_WIDTH];         /* and which of its texels */
   UINT32 rgb[NAMCO23_WIDTH];
   UINT8 texel[NAMCO23_WIDTH];
} run_t;

#define BAND_LINES 32
#define BANDS      (NAMCO23_HEIGHT / BAND_LINES)

/* What the bands of a frame have in common */
typedef struct job
{
   const namco23_geometry_t *geometry;
   const namco23_frame_t *frame;
   UINT32 *pixels;
   size_t pitch;
   UINT32 background;
   bool hides;                           /* there is something over the text */
   UINT32 fog_rgb;
   UINT32 alpha;                         /* of polygons, FF for none, */
   UINT32 behind;                        /* and what is seen through them: the background before the fade */
   UINT32 fade_rgb, fade;
   UINT32 gamma[3][256];
} job_t;

/* A line of a polygon */
typedef struct span
{
   int first, end;
   double values[4], steps[4];           /* at the first pixel, and from one to the next */
} span_t;

struct namco23_picture
{
   namco23_picture_memory_t memory;
   UINT32 *pens;                         /* those of the frame, of these */
   UINT32 slots[NAMCO23_FRAMES][NAMCO23_COLOURS];
   UINT32 kept[NAMCO23_MAX_POLYGONS];    /* polygons of the frame before */
   UINT32 image[NAMCO23_PIXELS];
   UINT16 owners[NAMCO23_PIXELS];        /* the place of the polygon that a pixel has, from 1 on */
   UINT32 open[NAMCO23_HEIGHT][NAMCO23_WIDTH / 32];      /* a bit for each pixel that has none yet, */
   UINT32 sprite_open[NAMCO23_HEIGHT][NAMCO23_WIDTH / 32];               /* or no sprite */
   UINT8 texel[8][256];                  /* where one of a tile is, by how that is turned */
   void (*project_fitting)(const namco23_polygon_t *q, const span_t *span, int first, int count, run_t *run);
   run_t runs[BOARD_BANDS_THREADS];
   INT16 lines[NAMCO23_MAX_POLYGONS][2];         /* of the polygons in their order, the first and that after the last */
   job_t job;

   UINT8 is_over[NAMCO23_MAX_POLYGONS + 1];      /* the text, by the number that a pixel has of its owner */
   UINT8 hides_text[NAMCO23_PIXELS];             /* only made if there is one that is */

   /* For a GPU */
   namco23_layers_t layers;
   UINT16 text_pens[NAMCO23_PIXELS];
   UINT16 sprite_pens[NAMCO23_PIXELS];
   UINT16 sprite_numbers[NAMCO23_PIXELS];
};

/* How a texel gets its colour */
typedef struct look
{
   const UINT32 *pens;
   UINT32 pen_shift, pen_mask;
   UINT32 fog;                           /* 0xFF less the polygon's */
} look_t;

/******************************************************************************
 Colours
******************************************************************************/

/* @factor: how much of @rgb, up to 0x100 */
static INLINE UINT32 blend(UINT32 rgb, UINT32 other, UINT32 factor)
{
   const UINT32 rest = 0x100 - factor;
   return ((((rgb & 0xFF00FF) * factor + (other & 0xFF00FF) * rest) >> 8) & 0xFF00FF)
      | ((((rgb >> 8 & 0xFF) * factor + (other >> 8 & 0xFF) * rest)) & 0xFF00);
}

static INLINE UINT32 mixer_rgb(const UINT16 *mixer, unsigned at)
{
   return ((UINT32)(mixer[at] & 0xFF) << 16) | ((mixer[at + 1] & 0xFF) << 8) | (mixer[at + 2] & 0xFF);
}

static void read_palette(namco23_picture_t *p, const namco23_frame_t *frame)
{
   const UINT32 *red   = p->memory.palette;
   const UINT32 *green = red + 0x10000 / 4;
   const UINT32 *blue  = green + 0x10000 / 4;
   int i;

   p->pens = p->slots[frame->slot];
   for (i = 0; i < NAMCO23_COLOURS / 2; i++)
   {
      p->pens[2 * i]     = (red[i] & 0xFF0000) | (green[i] >> 8 & 0xFF00) | (blue[i] >> 16 & 0xFF);
      p->pens[2 * i + 1] = (red[i] & 0xFF) << 16 | (green[i] & 0xFF) << 8 | (blue[i] & 0xFF);
   }
}

/******************************************************************************
 Polygons
******************************************************************************/

/* The first run of pixels from @from on that are open. It ends at the one returned, or 0 if there is none. */
static int find_run(const UINT32 *open, int *from, int end)
{
   int x    = *from;
   int word = x >> 5;
   UINT32 bits;

   if (x >= end)
      return 0;
   bits = open[word] & 0xFFFFFFFF << (x & 31);
   while (!bits)
   {
      if (++word * 32 >= end)
         return 0;
      bits = open[word];
   }
   x     = word * 32 + compat_ctz(bits);
   *from = x;
   if (x >= end)
      return 0;
   bits  = ~open[word] & 0xFFFFFFFF << (x & 31);
   while (!bits)
   {
      if (++word * 32 >= end)
         return end;
      bits = ~open[word];
   }
   return MIN(word * 32 + compat_ctz(bits), end);
}

/* To an integer without a sign, with what does not fit as x86 has it */
static INLINE UINT32 to_texel(double value)
{
   const float v = (float)value;
   return v > -2147483648.0f && v < 2147483648.0f ? (UINT32)(INT32)v : 0x80000000;
}

/* Its lines, up to @end. False for one that is empty. */
static bool find_span(const namco23_corner_t *corners, int count, int y, span_t *span)
{
   const double centre = y + 0.5;
   double left         = 1e30;
   double right        = -1e30;
   double a[4] = { 0, 0, 0, 0 };         /* what it has at its left end, and at the right one */
   double b[4] = { 0, 0, 0, 0 };
   int i, k;

   for (i = 0; i < count; i++)
   {
      const namco23_corner_t *c1 = &corners[i];
      const namco23_corner_t *c2 = &corners[i + 1 < count ? i + 1 : 0];
      double t, x;

      if ((c1->y <= centre) == (c2->y <= centre))
         continue;
      t = (centre - c1->y) / ((double)c2->y - c1->y);
      x = c1->x + t * ((double)c2->x - c1->x);
      if (x < left)
      {
         left = x;
         for (k = 0; k < 4; k++)
            a[k] = c1->values[k] + t * ((double)c2->values[k] - c1->values[k]);
      }
      if (x > right)
      {
         right = x;
         for (k = 0; k < 4; k++)
            b[k] = c1->values[k] + t * ((double)c2->values[k] - c1->values[k]);
      }
   }
   if (!(right > left))
      return false;
   span->first = left > 0.5 ? (left < NAMCO23_WIDTH + 1 ? (int)ceil(left - 0.5) : NAMCO23_WIDTH) : 0;
   span->end   = right < NAMCO23_WIDTH + 0.5 ? (right > 0 ? (int)ceil(right - 0.5) : 0) : NAMCO23_WIDTH;
   if (span->first >= span->end)
      return false;
   for (k = 0; k < 4; k++)
   {
      span->steps[k]  = (b[k] - a[k]) / (right - left);
      span->values[k] = a[k] + span->steps[k] * (span->first + 0.5 - left);
   }
   return true;
}

/* That these get one */
static void close_run(UINT32 *open, int from, int end)
{
   const int last      = (end - 1) >> 5;
   const UINT32 bits   = 0xFFFFFFFF << (from & 31);
   const UINT32 others = 0xFFFFFFFF >> (31 - ((end - 1) & 31));
   int word            = from >> 5;

   if (word == last)
   {
      open[word] &= ~(bits & others);
      return;
   }
   open[word++] &= ~bits;
   while (word < last)
      open[word++] = 0;
   open[last] &= ~others;
}

/* Where all of a run fits into integers. 4 doubles at a time make a difference here. */
#define ANY_TARGET
#define PROJECT_FITTING(name, target) \
target static void name(const namco23_polygon_t *q, const span_t *span, int first, int count, run_t *run) \
{ \
   const double u_base = q->base[0], v_base = q->base[1], l_base = q->base[2]; \
   const double inverse = span->values[0], inverse_step = span->steps[0]; \
   const double u = span->values[1], u_step = span->steps[1]; \
   const double v = span->values[2], v_step = span->steps[2]; \
   const double l = span->values[3], l_step = span->steps[3]; \
   int i; \
 \
   for (i = 0; i < count; i++) \
   { \
      const double at = (double)(first + i); \
      const double z  = 1.0 / (inverse + at * inverse_step); \
      run->u[i]       = (INT32)(float)(u_base + (u + at * u_step) * z); \
      run->v[i]       = (INT32)(float)(v_base + (v + at * v_step) * z); \
      run->light[i]   = (INT32)(l_base + (l + at * l_step) * z); \
   } \
   for (i = 0; i < count; i++) \
   { \
      INT32 light   = run->light[i]; \
      light         = light < 0 ? 0 : light; \
      run->light[i] = (light > 0xFF ? 0xFF : light) << 2; \
   } \
}

PROJECT_FITTING(project_fitting, ANY_TARGET)
#if defined(HAVE_KERNELS_AVX2)
PROJECT_FITTING(project_fitting_avx2, FOR_TARGET("avx2"))
#endif

/* @first: of the span. What is at both ends of a run fits into an integer if all between them does. */
static void project_run(const namco23_picture_t *p, const namco23_polygon_t *q, const span_t *span, int first, int count,
      run_t *run)
{
   const double u_base = q->base[0], v_base = q->base[1], l_base = q->base[2];
   const double *start = span->values;
   const double *steps = span->steps;
   const double inverse = start[0], inverse_step = steps[0];
   const double u = start[1], u_step = steps[1];
   const double v = start[2], v_step = steps[2];
   const double l = start[3], l_step = steps[3];
   bool fits = true;
   int i;

   for (i = 0; i < 2; i++)
   {
      const double at = first + (i ? count - 1 : 0);
      const double z  = 1.0 / (inverse + at * inverse_step);
      const double a  = fabs(u_base + (u + at * u_step) * z);
      const double b  = fabs(v_base + (v + at * v_step) * z);
      const double c  = fabs(l_base + (l + at * l_step) * z);
      fits = fits && a < 2147483520.0 && b < 2147483520.0 && c < 2147483520.0;
   }
   if (fits)
   {
      p->project_fitting(q, span, first, count, run);
      return;
   }
   for (i = 0; i < count; i++)
   {
      const double at    = (double)(first + i);
      const double z     = 1.0 / (inverse + at * inverse_step);
      const double light = l_base + (l + at * l_step) * z;
      run->u[i]          = (INT32)to_texel(u_base + (u + at * u_step) * z);
      run->v[i]          = (INT32)to_texel(v_base + (v + at * v_step) * z);
      run->light[i]      = (light > 0 ? (light < 0xFF ? (INT32)light : 0xFF) : 0) << 2;
   }
}

/* The colours of them, and the texels themselves */
static void read_texels(const namco23_picture_t *p, const namco23_polygon_t *q, const look_t *look, int count, run_t *run)
{
   const UINT8 *texels    = p->memory.texels;
   const UINT32 *tiles    = p->memory.tiles;
   const UINT32 *pens     = look->pens;
   const UINT32 pen_shift = look->pen_shift;
   const UINT32 pen_mask  = look->pen_mask;
   const UINT32 tile_mask = p->memory.tile_mask;
   const UINT32 bank      = q->bank;
   int i;

   /* The tile of each, and where it is in that */
   for (i = 0; i < count; i++)
   {
      const UINT32 u = (UINT32)run->u[i];
      const UINT32 v = (UINT32)run->v[i];
      run->tile[i]   = (((v + bank) << 4) & tile_mask) | (u >> 4 & 0xFF);
      run->inside[i] = (v & 15) << 4 | (u & 15);
   }
   for (i = 0; i < count; i++)
   {
      const UINT32 tile = tiles[run->tile[i]];
      const UINT8 texel = texels[(tile & 0x1FFFFFFF) | p->texel[tile >> 29][run->inside[i]]];
      run->texel[i]     = texel;
      run->rgb[i]       = pens[(UINT32)texel >> pen_shift & pen_mask];
   }
}

/* All that is done to them */
static void colour_run(const job_t *job, const namco23_polygon_t *q, const look_t *look, int count, run_t *run)
{
   int i;

   colour_scale_run(run->rgb, run->light, count);
   if (q->polygon_fade != 0xFFFFFF)
      colour_multiply_run(run->rgb, q->polygon_fade, count);
   if (q->fog)
      colour_blend_run(run->rgb, job->fog_rgb, look->fog, count);
   if (job->alpha != 0xFF && q->all_alpha)
      colour_blend_run(run->rgb, job->behind, job->alpha, count);
   else if (job->alpha != 0xFF)
      for (i = 0; i < count; i++)
         if (run->texel[i] == q->alpha_pen)
            run->rgb[i] = blend(run->rgb[i], job->behind, job->alpha);
   if (job->fade != 0xFF)
      colour_blend_run(run->rgb, job->fade_rgb, job->fade, count);
}

/* The pixels from @from to before @end, which are open */
static void draw_run(namco23_picture_t *p, run_t *run, const namco23_polygon_t *q, const look_t *look, const span_t *span,
      int y, int from, int end, unsigned place)
{
   const UINT16 *stencil = p->memory.stencil;
   const int count       = end - from;
   UINT32 *image         = &p->image[y * NAMCO23_WIDTH + from];
   UINT16 *owners        = &p->owners[y * NAMCO23_WIDTH + from];
   UINT32 *open          = p->open[y];
   int i;

   project_run(p, q, span, from - span->first, count, run);
   if (q->clears)
      for (i = 0; i < count; i++)
         run->rgb[i] = p->job.background;
   else
   {
      read_texels(p, q, look, count, run);
      colour_run(&p->job, q, look, count, run);
   }
   if (!q->stencil && !q->half)
   {
      memcpy(image, run->rgb, (size_t)count * sizeof(*image));
      for (i = 0; i < count; i++)
         owners[i] = (UINT16)place;
      close_run(open, from, end);
      return;
   }
   for (i = 0; i < count; i++)
   {
      const UINT32 u = (UINT32)run->u[i];
      const int x    = from + i;

      if (     (q->half && ((x ^ y) & 1))
            || (q->stencil && !(stencil[(((UINT32)run->v[i] << 6) | (u >> 4)) & (NAMCO23_STENCIL - 1)] >> (~u & 15) & 1)))
         continue;
      image[i]      = run->rgb[i];
      open[x >> 5] &= ~((UINT32)1 << (x & 31));
      owners[i]     = (UINT16)place;
   }
}

static void find_lines(const namco23_corner_t *corners, int count, INT16 *lines)
{
   float top    = corners[0].y;
   float bottom = corners[0].y;
   int i;

   for (i = 1; i < count; i++)
   {
      top    = MIN(top, corners[i].y);
      bottom = MAX(bottom, corners[i].y);
   }
   lines[0] = 0;
   lines[1] = 0;
   if (!(bottom > 0.5f) || !(top < NAMCO23_HEIGHT))
      return;
   lines[0] = (INT16)(top > 0.5f ? (int)ceil(top - 0.5) : 0);
   lines[1] = (INT16)(bottom < NAMCO23_HEIGHT + 0.5f ? (int)ceil(bottom - 0.5) : NAMCO23_HEIGHT);
}

/* The lines from @y to before @end */
static void draw_polygon(namco23_picture_t *p, run_t *run, const namco23_polygon_t *q, const namco23_corner_t *corners,
      int y, int end, unsigned place)
{
   const int count = q->corners;
   look_t look;

   look.pens      = &p->pens[q->palette];
   look.pen_mask  = 0xFF;
   look.pen_shift = 0;
   if (q->mode & 4)
   {
      look.pens     += 0xEC;
      look.pen_mask  = 3;
      look.pen_shift = 2 * (~q->mode & 3);
   }
   else if (q->mode & 2)
   {
      look.pens     += 0xE0;
      look.pen_mask  = 15;
      look.pen_shift = 4 * (~q->mode & 1);
   }
   look.fog = 0xFFu - q->fog;

   for (; y < end; y++)
   {
      span_t span;
      int x, last;

      if (!find_span(corners, count, y, &span))
         continue;
      for (x = span.first; (last = find_run(p->open[y], &x, span.end)) != 0; x = last)
         draw_run(p, run, q, &look, &span, y, x, last, place);
   }
}

/* What all bands have to know of them */
static void prepare_polygons(namco23_picture_t *p, job_t *job)
{
   const namco23_frame_t *frame = job->frame;
   unsigned i;

   job->hides    = false;
   p->is_over[0] = 0;
   for (i = 0; i < frame->count; i++)
   {
      const namco23_polygon_t *q = &frame->polygons[frame->order[i]];

      find_lines(&frame->corners[q->first], q->corners, p->lines[i]);
      p->is_over[i + 1] = q->over_text;
      job->hides       |= q->over_text != 0;
   }
}

static void draw_polygons(namco23_picture_t *p, run_t *run, const job_t *job, int top, int bottom)
{
   const namco23_frame_t *frame = job->frame;
   unsigned i;

   memset(p->open[top], 0xFF, (size_t)(bottom - top) * sizeof(p->open[0]));
   memset(&p->owners[top * NAMCO23_WIDTH], 0, (size_t)(bottom - top) * NAMCO23_WIDTH * sizeof(p->owners[0]));
   for (i = frame->count; i-- > 0; )
   {
      const int first = MAX(p->lines[i][0], top);
      const int end   = MIN(p->lines[i][1], bottom);

      if (first < end)
      {
         const namco23_polygon_t *q = &frame->polygons[frame->order[i]];
         draw_polygon(p, run, q, &frame->corners[q->first], first, end, i + 1);
      }
   }
}

/******************************************************************************
 What was in the picture before
******************************************************************************/

static bool is_opaque(const namco23_polygon_t *q)
{
   return !q->stencil && !q->half;
}

/* All of the screen */
static bool covers_screen(const namco23_frame_t *frame, const namco23_polygon_t *q)
{
   const namco23_corner_t *corners = &frame->corners[q->first];
   INT16 lines[2];
   int y;

   if (!is_opaque(q))
      return false;
   find_lines(corners, q->corners, lines);
   if (lines[0] || lines[1] != NAMCO23_HEIGHT)
      return false;
   for (y = 0; y < NAMCO23_HEIGHT; y++)
   {
      span_t span;
      if (!find_span(corners, q->corners, y, &span) || span.first || span.end != NAMCO23_WIDTH)
         return false;
   }
   return true;
}

/* Leaves out what is behind a polygon as large as the screen, if one of the farthest is. Returns whether that is so. */
static bool drop_covered(namco23_frame_t *frame)
{
   bool covered   = false;
   unsigned first = 0;
   unsigned i;

   for (i = 0; i < frame->count; i++)
   {
      const namco23_polygon_t *q = &frame->polygons[frame->order[i]];

      if (i && !q->clears)
         break;
      if (covers_screen(frame, q))
      {
         covered = true;
         first   = i + (q->clears ? 1 : 0);      /* there is only the background then */
      }
   }
   frame->order += first;
   frame->count -= first;
   return covered;
}

/* Lines of a picture of which nothing is open any more */
typedef struct closed
{
   UINT8 is_line[NAMCO23_HEIGHT];
   int lines;
} closed_t;

static bool is_closed(const UINT32 *open)
{
   UINT32 bits = 0;
   int i;

   for (i = 0; i < NAMCO23_WIDTH / 32; i++)
      bits |= open[i];
   return !bits;
}

/* Closes the pixels that a polygon has. False if none was open. */
static bool close_polygon(namco23_picture_t *p, closed_t *closed, const namco23_frame_t *frame, const namco23_polygon_t *q)
{
   const namco23_corner_t *corners = &frame->corners[q->first];
   const bool closes               = is_opaque(q);
   bool is_seen                    = false;
   INT16 lines[2];
   int y;

   find_lines(corners, q->corners, lines);
   for (y = lines[0]; y < lines[1]; y++)
   {
      span_t span;
      int x;

      if (closed->is_line[y] || !find_span(corners, q->corners, y, &span))
         continue;
      x = span.first;
      if (!find_run(p->open[y], &x, span.end))
         continue;
      is_seen = true;
      if (!closes)
         return true;
      close_run(p->open[y], span.first, span.end);
      if (is_closed(p->open[y]))
      {
         closed->is_line[y] = 1;
         closed->lines++;
      }
   }
   return is_seen;
}

/* Those of a frame, the large ones first. Mostly these are enough. True if nothing is open then. */
static bool close_frame(namco23_picture_t *p, closed_t *closed, const namco23_frame_t *frame)
{
   int pass;
   unsigned i;

   memset(closed, 0, sizeof(*closed));
   memset(p->open, 0xFF, sizeof(p->open));
   for (pass = 0; pass < 2; pass++)
      for (i = 0; i < frame->count && closed->lines < NAMCO23_HEIGHT; i++)
      {
         const namco23_polygon_t *q      = &frame->polygons[frame->order[i]];
         const namco23_corner_t *corners = &frame->corners[q->first];
         float left = corners[0].x, right = corners[0].x, top = corners[0].y, bottom = corners[0].y;
         int k;

         if (!is_opaque(q))
            continue;
         for (k = 1; k < q->corners; k++)
         {
            left   = MIN(left, corners[k].x);
            right  = MAX(right, corners[k].x);
            top    = MIN(top, corners[k].y);
            bottom = MAX(bottom, corners[k].y);
         }
         if (((right - left) * (bottom - top) >= NAMCO23_PIXELS / 64) == !pass)
            close_polygon(p, closed, frame, q);
      }
   return closed->lines == NAMCO23_HEIGHT;
}

/* The pictures of the board have colours, and polygons pens, which may be others now. Such a polygon gets a palette
 * that nothing else has. */
static void keep_palettes(namco23_picture_t *p, namco23_frame_t *frame, const UINT32 *pens, unsigned first)
{
   enum { BANKS = NAMCO23_COLOURS / 0x100, NEW = 0x80 };
   UINT8 is_used[BANKS];
   UINT8 bank_of[BANKS];                 /* with NEW, or 0 if that is not known */
   unsigned next = 0;
   unsigned i;

   memset(is_used, 0, sizeof(is_used));
   memset(bank_of, 0, sizeof(bank_of));
   is_used[p->memory.mixer[NAMCO23_TEXT_PALETTE] & 0x7F] = 1;
   for (i = 0; i < first; i++)
      is_used[frame->polygons[i].palette >> 8 & 0x7F] = 1;
   for (i = first; i < frame->polygon_count; i++)
   {
      const unsigned bank = frame->polygons[i].palette >> 8 & 0x7F;
      if (!bank_of[bank] && !memcmp(&pens[bank * 0x100], &p->pens[bank * 0x100], 0x100 * sizeof(*pens)))
      {
         bank_of[bank] = (UINT8)(bank | NEW);
         is_used[bank] = 1;
      }
   }
   for (i = first; i < frame->polygon_count; i++)
   {
      namco23_polygon_t *q = &frame->polygons[i];
      const unsigned bank  = q->palette >> 8 & 0x7F;

      if (!bank_of[bank])
      {
         while (next < BANKS && is_used[next])
            next++;
         if (next == BANKS)
            bank_of[bank] = (UINT8)(bank | NEW);
         else
         {
            is_used[next] = 1;
            bank_of[bank] = (UINT8)(next | NEW);
            memcpy(&p->pens[next * 0x100], &pens[bank * 0x100], 0x100 * sizeof(*pens));
         }
      }
      q->palette = (UINT16)((bank_of[bank] & 0x7F) << 8);
   }
}

/* Puts what is still seen of the frame before behind the polygons of this one */
static void settle_frame(namco23_picture_t *p, namco23_frame_t *frame)
{
   const namco23_frame_t *before = frame->before;
   const unsigned first          = frame->polygon_count;
   unsigned count                = 0;
   unsigned corners              = frame->corner_count;
   UINT32 *order                 = frame->spare;
   closed_t closed;
   unsigned i;

   frame->before = NULL;
   if (!before || drop_covered(frame) || !before->count || close_frame(p, &closed, frame))
      return;
   for (i = before->count; i-- > 0 && closed.lines < NAMCO23_HEIGHT; )
   {
      const UINT32 number        = before->order[i];
      const namco23_polygon_t *q = &before->polygons[number];

      if (!close_polygon(p, &closed, before, q))
         continue;
      if (first + count >= NAMCO23_MAX_POLYGONS || corners + q->corners > NAMCO23_MAX_CORNERS)
         break;
      p->kept[count++] = number;
      corners         += q->corners;
   }
   while (count && before->polygons[p->kept[count - 1]].clears)
      count--;
   if (!count)
      return;

   for (i = 0; i < count; i++)
   {
      const namco23_polygon_t *from = &before->polygons[p->kept[count - 1 - i]];
      namco23_polygon_t *to         = &frame->polygons[frame->polygon_count];

      *to       = *from;
      to->first = frame->corner_count;
      memcpy(&frame->corners[to->first], &before->corners[from->first], from->corners * sizeof(*frame->corners));
      frame->corner_count += from->corners;
      order[i]             = frame->polygon_count++;
   }
   memcpy(&order[count], frame->order, frame->count * sizeof(*order));
   frame->spare  = frame->order;
   frame->order  = order;
   frame->count += count;
   keep_palettes(p, frame, p->slots[before->slot], first);
}

/******************************************************************************
 Sprites

 They make a layer of their own, in which the first is on top and what is under it isn't seen
 through it. The mixer takes the nearer one of the layer and the polygons.
******************************************************************************/

/* @number: only which pixels it has is asked for, which get this. Else 0. */
static void draw_sprite(namco23_picture_t *p, const namco23_geometry_t *g, const namco23_sprite_t *s, bool drawn, unsigned for_number,
      int first_line, int last_line)
{
   const UINT16 *mixer    = p->memory.mixer;
   const UINT32 fog_rgb   = mixer_rgb(mixer, NAMCO23_FOG_COLOUR);
   const UINT32 fade_rgb  = mixer_rgb(mixer, NAMCO23_FADE_COLOUR);
   const UINT32 fade      = 0xFFu - (mixer[NAMCO23_FADE_FACTOR] & 0xFF);
   const unsigned first   = mixer[NAMCO23_ALPHA_PEN] & 0xFF;             /* of the pens that have the alpha */
   const UINT32 *pens     = &p->pens[s->palette];
   int number, x, y;

   for (number = 0; number < s->rows * s->columns; number++)
   {
      const int left      = s->x + number % s->columns * s->width;
      const int top       = s->y + number / s->columns * s->height;
      const int x_end     = MIN(MAX(left, left + s->width), s->right);
      const int y_end     = MIN(MIN(MAX(top, top + s->height), s->bottom), last_line);
      const UINT8 *texels;

      y = MAX(MAX(MIN(top, top + s->height), s->top), first_line);
      if (y >= y_end)
         continue;
      texels = &p->memory.sprite_texels[namco23_geometry_sprite_tile(g, s, (unsigned)number) * 32 * 32];
      for (; y < y_end; y++)
      {
         const int v          = (y - top + (y < top)) * 32 / s->height;
         const UINT8 *row     = &texels[MIN(v, 31) * 32];
         UINT32 *open         = p->sprite_open[y];
         UINT32 *image        = &p->image[y * NAMCO23_WIDTH];
         const UINT16 *owners = &p->owners[y * NAMCO23_WIDTH];

         for (x = MAX(MIN(left, left + s->width), s->left); x < x_end; x++)
         {
            const int u           = (x - left + (x < left)) * 32 / s->width;
            const unsigned pen    = row[MIN(u, 31)];
            const UINT32 bit      = (UINT32)1 << (x & 31);
            UINT32 rgb;

            if (pen == 0xFF || !(open[x >> 5] & bit))
               continue;
            open[x >> 5] &= ~bit;
            if (for_number)
            {
               p->sprite_pens[y * NAMCO23_WIDTH + x]    = (UINT16)(s->palette + pen);
               p->sprite_numbers[y * NAMCO23_WIDTH + x] = (UINT16)for_number;
               continue;
            }
            if (!drawn || owners[x] > s->behind)
               continue;
            rgb = pens[pen];
            if (s->fog)
               rgb = blend(rgb, fog_rgb, 0xFFu - s->fog);
            if (s->fades)
               rgb = blend(rgb, fade_rgb, fade);
            image[x] = s->alpha != 0xFF && (s->all_alpha || pen >= first) ? blend(rgb, image[x], s->alpha) : rgb;
            p->hides_text[y * NAMCO23_WIDTH + x] = 0;
         }
      }
   }
}

/* Those over the text, or the others */
static void draw_sprites(namco23_picture_t *p, const job_t *job, bool over_text, int top, int bottom)
{
   const namco23_frame_t *frame = job->frame;
   unsigned i;

   for (i = 0; i < frame->sprite_count && frame->sprites[i].over_text != over_text; i++)
      ;
   if (i == frame->sprite_count)
      return;
   memset(p->sprite_open[top], 0xFF, (size_t)(bottom - top) * sizeof(p->sprite_open[0]));
   for (i = 0; i < frame->sprite_count; i++)
      draw_sprite(p, job->geometry, &frame->sprites[i], frame->sprites[i].over_text == over_text, 0, top, bottom);
}

/******************************************************************************
 The Text

 A tile has 10 bits of its number, 400 turns it left to right, 800 upside down, and above are 16
 colours of 16 pens. The last pen is none.
******************************************************************************/

/* What its 256 pens have. Returns how much there is of the translucent ones, up to 0x100. */
static UINT32 text_colours(const namco23_picture_t *p, UINT32 *colours, UINT8 *translucent)
{
   const UINT16 *mixer   = p->memory.mixer;
   const UINT32 fade_rgb = mixer_rgb(mixer, NAMCO23_FADE_COLOUR);
   const UINT32 fade     = mixer[NAMCO23_FADE_FLAGS] & 2 ? 0xFFu - (mixer[NAMCO23_FADE_FACTOR] & 0xFF) : 0xFF;
   const UINT32 alpha    = 0xFFu - (mixer[NAMCO23_TEXT_ALPHA] & 0xFF);
   const unsigned pens   = (unsigned)(mixer[NAMCO23_TEXT_PALETTE] << 8) & 0x7F00;
   int i;

   for (i = 0; i < 256; i++)
   {
      colours[i]     = p->pens[pens + (unsigned)i];
      if (fade != 0xFF)
         colours[i]  = blend(colours[i], fade_rgb, fade);
      translucent[i] = alpha != 0xFF && ((i & 0xF) == (mixer[NAMCO23_TEXT_PEN] & 0xFF)
         || (i >= (mixer[NAMCO23_TEXT_FIRST] & 0xFF) && i <= (mixer[NAMCO23_TEXT_LAST] & 0xFF)));
   }
   return alpha;
}

/* @hides: there are polygons over it */
static void draw_text(namco23_picture_t *p, bool hides, int top, int bottom)
{
   const UINT32 *text = p->memory.text;
   UINT32 colours[256];
   UINT8 translucent[256];
   const UINT32 alpha = text_colours(p, colours, translucent);
   int i, y;

   for (y = top; y < bottom; y++)
   {
      const unsigned row  = ((unsigned)y + *p->memory.scroll_y) & 0x3FF;
      const UINT32 *tiles = &text[(0x1E000 + (row >> 4) * 128) / 4];
      unsigned from       = (unsigned)p->memory.scroll_x[y] - 0x35C;
      UINT32 *image       = &p->image[y * NAMCO23_WIDTH];
      const UINT8 *hidden = &p->hides_text[y * NAMCO23_WIDTH];
      int left            = NAMCO23_WIDTH;

      while (left > 0)
      {
         const unsigned column = from >> 4 & 0x3F;
         const unsigned tile   = tiles[column >> 1] >> (column & 1 ? 0 : 16) & 0xFFFF;
         const unsigned line   = tile & 0x800 ? 15 - (row & 15) : row & 15;
         const UINT32 *pixels  = &text[(tile & 0x3FF) * 32 + line * 2];
         const unsigned flip   = tile & 0x400 ? 15 : 0;
         const int count       = MIN(16 - (int)(from & 15), left);

         if ((pixels[0] & pixels[1]) != 0xFFFFFFFF)
            for (i = 0; i < count; i++)
            {
               const unsigned at  = ((from & 15) + (unsigned)i) ^ flip;
               const unsigned pen = pixels[at >> 3] >> (28 - 4 * (at & 7)) & 15;
               const unsigned c   = (tile >> 8 & 0xF0) | pen;
               if (pen != 15 && !(hides && hidden[i]))
                  image[i] = translucent[c] ? blend(colours[c], image[i], alpha) : colours[c];
            }
         image  += count;
         hidden += count;
         from   += (unsigned)count;
         left   -= count;
      }
   }
}

/* The pen of each pixel */
static void read_text(namco23_picture_t *p)
{
   const UINT32 *text = p->memory.text;
   int i, y;

   for (y = 0; y < NAMCO23_HEIGHT; y++)
   {
      const unsigned row  = ((unsigned)y + *p->memory.scroll_y) & 0x3FF;
      const UINT32 *tiles = &text[(0x1E000 + (row >> 4) * 128) / 4];
      unsigned from       = (unsigned)p->memory.scroll_x[y] - 0x35C;
      UINT16 *pens        = &p->text_pens[y * NAMCO23_WIDTH];
      int left            = NAMCO23_WIDTH;

      while (left > 0)
      {
         const unsigned column = from >> 4 & 0x3F;
         const unsigned tile   = tiles[column >> 1] >> (column & 1 ? 0 : 16) & 0xFFFF;
         const unsigned line   = tile & 0x800 ? 15 - (row & 15) : row & 15;
         const UINT32 *pixels  = &text[(tile & 0x3FF) * 32 + line * 2];
         const unsigned flip   = tile & 0x400 ? 15 : 0;
         const int count       = MIN(16 - (int)(from & 15), left);

         for (i = 0; i < count; i++)
         {
            const unsigned at  = ((from & 15) + (unsigned)i) ^ flip;
            const unsigned pen = pixels[at >> 3] >> (28 - 4 * (at & 7)) & 15;
            pens[i]            = (UINT16)(pen == 15 ? NAMCO23_NO_TEXT : (tile >> 8 & 0xF0) | pen);
         }
         pens += count;
         from += (unsigned)count;
         left -= count;
      }
   }
}

/******************************************************************************
 Interface
******************************************************************************/

/* What is left of the polygons and the background, FF for all */
static UINT32 polygon_fade(const UINT16 *mixer)
{
   return mixer[NAMCO23_FADE_FLAGS] & 1 ? 0xFFu - (mixer[NAMCO23_FADE_FACTOR] & 0xFF) : 0xFF;
}

static UINT32 background_rgb(const UINT16 *mixer)
{
   const UINT32 rgb  = mixer_rgb(mixer, NAMCO23_BACKGROUND);
   const UINT32 fade = polygon_fade(mixer);

   return fade == 0xFF ? rgb : blend(rgb, mixer_rgb(mixer, NAMCO23_FADE_COLOUR), fade);
}

static void draw_band(void *data, int band, int thread)
{
   namco23_picture_t *p = (namco23_picture_t *)data;
   const job_t *job     = &p->job;
   const int top        = band * BAND_LINES;
   const int bottom     = top + BAND_LINES;
   const int end        = bottom * NAMCO23_WIDTH;
   int i, x, y;

   draw_polygons(p, &p->runs[thread], job, top, bottom);
   /* What no polygon has */
   for (y = top; y < bottom; y++)
      for (x = 0; (i = find_run(p->open[y], &x, NAMCO23_WIDTH)) != 0; )
         while (x < i)
            p->image[y * NAMCO23_WIDTH + x++] = job->background;
   if (job->hides)
      for (i = top * NAMCO23_WIDTH; i < end; i++)
         p->hides_text[i] = p->is_over[p->owners[i]];
   draw_sprites(p, job, false, top, bottom);
   if (p->memory.mixer[NAMCO23_LAYERS] & 4)
      draw_text(p, job->hides, top, bottom);
   draw_sprites(p, job, true, top, bottom);
   for (y = top; y < bottom; y++)
   {
      const UINT32 *from = &p->image[y * NAMCO23_WIDTH];
      UINT32 *to         = (UINT32 *)((UINT8 *)job->pixels + (size_t)y * job->pitch);

      for (x = 0; x < NAMCO23_WIDTH; x++)
         to[x] = job->gamma[0][from[x] >> 16] | job->gamma[1][from[x] >> 8 & 0xFF] | job->gamma[2][from[x] & 0xFF];
   }
}

void namco23_picture_draw(namco23_picture_t *p, board_bands_t *bands, const namco23_geometry_t *g,
      namco23_frame_t *frame, UINT32 *pixels, size_t pitch)
{
   const UINT16 *mixer = p->memory.mixer;
   const UINT16 *gamma = &mixer[NAMCO23_GAMMA];
   job_t *job          = &p->job;
   int i, k;

   job->geometry   = g;
   job->frame      = frame;
   job->pixels     = pixels;
   job->pitch      = pitch;
   job->background = background_rgb(mixer);
   job->behind     = mixer_rgb(mixer, NAMCO23_BACKGROUND);
   job->fog_rgb    = mixer_rgb(mixer, NAMCO23_FOG_COLOUR);
   job->fade_rgb   = mixer_rgb(mixer, NAMCO23_FADE_COLOUR);
   job->fade       = polygon_fade(mixer);
   job->alpha      = 0xFFu - (mixer[NAMCO23_ALPHA] & 0xFF);
   for (k = 0; k < 3; k++)
      for (i = 0; i < 0x100; i++)
         job->gamma[k][i] = (UINT32)(gamma[k * 0x100 + i] & 0xFF) << (16 - 8 * k);
   read_palette(p, frame);
   settle_frame(p, frame);
   prepare_polygons(p, job);
   board_bands_run(bands, draw_band, p, BANDS);
}

void namco23_picture_prepare(namco23_picture_t *p, const namco23_geometry_t *g, namco23_frame_t *frame)
{
   const UINT16 *mixer = p->memory.mixer;
   namco23_layers_t *l = &p->layers;
   UINT32 colours[256];
   UINT8 translucent[256];
   UINT32 alpha;
   unsigned i, k;

   read_palette(p, frame);
   settle_frame(p, frame);
   alpha = text_colours(p, colours, translucent);
   for (i = 0; i < 256; i++)
   {
      const UINT32 factor = translucent[i] ? alpha : 0x100;
      for (k = 0; k < 3; k++)
      {
         l->text_mix[i][k]     = (UINT16)((colours[i] >> (16 - 8 * k) & 0xFF) * factor);
         l->text_mix[i][k + 3] = (UINT16)(0x100 - factor);
      }
   }
   if (mixer[NAMCO23_LAYERS] & 4)
      read_text(p);
   else
      memset(p->text_pens, 0xFF, sizeof(p->text_pens));
   if (frame->sprite_count)
   {
      memset(p->sprite_open, 0xFF, sizeof(p->sprite_open));
      memset(p->sprite_numbers, 0, sizeof(p->sprite_numbers));
      for (i = 0; i < frame->sprite_count; i++)
         draw_sprite(p, g, &frame->sprites[i], true, i + 1, 0, NAMCO23_HEIGHT);
   }
   l->pens           = p->pens;
   l->text           = p->text_pens;
   l->sprites        = p->sprite_pens;
   l->sprite_numbers = p->sprite_numbers;
   l->background     = background_rgb(mixer);
   l->fog_rgb        = mixer_rgb(mixer, NAMCO23_FOG_COLOUR);
   l->fade_rgb       = mixer_rgb(mixer, NAMCO23_FADE_COLOUR);
   l->fade           = 0xFFu - (mixer[NAMCO23_FADE_FACTOR] & 0xFF);
   l->polygon_fade   = polygon_fade(mixer);
   l->behind         = mixer_rgb(mixer, NAMCO23_BACKGROUND);
   l->polygon_alpha  = 0xFFu - (mixer[NAMCO23_ALPHA] & 0xFF);
   l->alpha_pen      = mixer[NAMCO23_ALPHA_PEN] & 0xFF;
}

const namco23_layers_t *namco23_picture_layers(const namco23_picture_t *p)
{
   return &p->layers;
}

const namco23_picture_memory_t *namco23_picture_memory(const namco23_picture_t *p)
{
   return &p->memory;
}

void namco23_picture_free(namco23_picture_t *p)
{
   free(p);
}

namco23_picture_t *namco23_picture_create(const namco23_picture_memory_t *memory)
{
   namco23_picture_t *p = (namco23_picture_t *)calloc(1, sizeof(*p));
   int turned, i;

   if (!p)
      return NULL;
   p->memory          = *memory;
   p->pens            = p->slots[0];
   p->project_fitting = project_fitting;
#if defined(HAVE_KERNELS_AVX2)
   if (cpu_features_get() & RETRO_SIMD_AVX2)
      p->project_fitting = project_fitting_avx2;
#endif
   for (turned = 0; turned < 8; turned++)
      for (i = 0; i < 256; i++)
      {
         const int x = (i & 15) ^ (turned & 2 ? 15 : 0);
         const int y = (i >> 4) ^ (turned & 1 ? 15 : 0);
         p->texel[turned][i] = (UINT8)(turned & 4 ? x << 4 | y : y << 4 | x);
      }
   return p;
}
