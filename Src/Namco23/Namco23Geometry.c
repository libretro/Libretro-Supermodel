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
 * Namco23Geometry.c
 *
 * See Namco23Geometry.h.
 *
 * A command has its kind and length in its first word: 0 calculates with matrices and vectors, 4 sets things and
 * sends polygons, 8 draws a model, C ends a list. There is no depth buffer: a polygon has a key of 24 bits, and
 * they are drawn from the largest down.
 */

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Namco23Geometry.h"

#define DEPTH_BITS  21
#define DEPTH_MASK  0x1FFFFF
#define DEPTH_SCALE 16384.0f
#define NEAR_Z      0.0001f

#define MATRICES    0x100
#define ONE         0x4000               /* of a matrix */

#define SIGNED10(v) ((INT32)((UINT32)(v) << 22) >> 22)
#define SIGNED12(v) ((INT32)((UINT32)(v) << 20) >> 20)
#define SIGNED18(v) ((INT32)((UINT32)(v) << 14) >> 14)
#define SIGNED24(v) ((INT32)((UINT32)(v) << 8) >> 8)

enum { ENTRY_MODEL = 0, ENTRY_POLYGON, ENTRY_DIRECT };

/* A corner in the space of the camera */
typedef struct vertex
{
   float x, y, z;
   float values[3];                      /* u, v and brightness */
} vertex_t;

/* The sides of the window as lines on the screen, from the centre of the projection, with y up: inside is where
 * a x + b y + c is not above 0 */
typedef float window_t[4][3];

/* What holds for a model or polygon when it is sent */
typedef struct settings
{
   window_t window;
   float focus;                          /* of the projection */
   INT32 depth_offset;
   INT32 centre_x, centre_y;             /* from that of the screen, y down */
   UINT32 polygon_fade, unused;
   UINT8 unused2;
   UINT8 alpha_colour, alpha_pen;
   UINT8 unused3;
   UINT8 layer;                          /* 0 is in front, 7 at the back */
   UINT8 flip_x, flip_y;
   UINT8 depth_shift;                    /* to the right */
} settings_t;

typedef struct model
{
   INT32 vector[3];
   INT32 light_vector[3];
   INT16 scale[3];                       /* along its own axes, ONE for none */
   INT16 matrix[9];
   UINT16 number, other;                 /* it is between both, */
   UINT16 blend;                         /* and how far */
   UINT16 light_power, light_ambient;
   INT16 u, v;                           /* added to all of its corners */
   UINT8 transposed;
   UINT8 one_texel;                      /* all of it has the one at u and v */
   UINT8 own_palette;
   UINT8 palette;                        /* or this one */
   UINT8 unused[2];
} model_t;

typedef struct sent_polygon
{
   UINT32 type, format, palette, depth;
   INT32 light[4];
   INT32 u[4], v[4];
   INT32 x[4], y[4], z[4];
} sent_polygon_t;

typedef struct entry
{
   settings_t settings;
   UINT32 kind;                          /* ENTRY_* */
   union
   {
      model_t model;
      sent_polygon_t polygon;
      UINT16 direct[NAMCO23_DIRECT_WORDS];
   } u;
} entry_t;

/* What a state has, but for the sprites and the entries */
typedef struct registers
{
   INT32 vectors[MATRICES][3];
   INT32 light_vector[3];
   INT16 matrices[MATRICES][9];
   window_t window;
   float clip[24];                       /* four planes and a fifth, and the focus */
   INT32 depth_offset;
   INT32 centre_x, centre_y;
   UINT32 position;                      /* in the command */
   UINT32 clip_line;                     /* that comes next */
   UINT32 direct_position;
   UINT32 entries, shown;                /* how many there are */
   UINT16 command[0x100];
   UINT16 direct[NAMCO23_DIRECT_WORDS];
   INT16 scale[3];                       /* the first one is for all axes, but with */
   UINT16 scale_mode;                    /* bit 15 */
   UINT16 u, v, blend, palette, light_power, light_ambient;
   UINT16 sprite_target;                 /* where the next word goes */
   UINT8 layer;
   UINT8 flip_x, flip_y, depth_shift;
   UINT8 direct_open, direct_used;
   UINT8 sprite_mode;
   UINT8 unused;
} registers_t;

/* The memory of a frame, */
typedef struct slot
{
   namco23_frame_t frame;
   UINT32 *orders;                       /* two of them */
   UINT32 number;                        /* and which one it is, 0 for none */
} slot_t;

struct namco23_geometry
{
   namco23_geometry_memory_t memory;
   registers_t r;
   entry_t *entries;                     /* of the frame that is being sent, */
   entry_t *shown;                       /* and those of the one before, which is to be drawn */
   UINT16 *sprite_list;                  /* 0x10000 words, only with sprites */

   UINT8 fog[NAMCO23_FOG_TYPES][NAMCO23_FOG_DISTANCES];
   bool fog_on[NAMCO23_FOG_TYPES];
   int extension;

   slot_t slots[NAMCO23_FRAMES];         /* a System 22.5 has only one */
   namco23_frame_t nothing;              /* for one that is not drawn */
   UINT32 number;                        /* of the last frame, drawn or not */

   /* What is made now */
   unsigned count, corner_count, sprite_count;
   namco23_polygon_t *polygons;
   namco23_corner_t *corners;
   UINT32 *order, *spare;
   namco23_sprite_t sprites[NAMCO23_MAX_SPRITES];
};

/******************************************************************************
 Matrices and Vectors
******************************************************************************/

/* 8 bits of exponent and 16 of a mantissa with its sign: m * 2^(e - 46) */
static float floating(UINT32 value)
{
   const INT32 mantissa = (INT16)value;
   const int exponent   = (int)(((value >> 16) + 0x60) & 0xFF) - 0x60;     /* those of A0 up are negative */
   return mantissa ? (float)ldexp(mantissa, exponent - 46) : 0.0f;
}

static void transpose(INT16 *m)
{
   static const UINT8 pairs[3][2] = { { 1, 3 }, { 2, 6 }, { 5, 7 } };
   int i;

   for (i = 0; i < 3; i++)
   {
      const INT16 other = m[pairs[i][0]];
      m[pairs[i][0]]    = m[pairs[i][1]];
      m[pairs[i][1]]    = other;
   }
}

/* One that there isn't reads as 0 */
static void read_matrix(const namco23_geometry_t *g, unsigned number, bool transposed, INT16 *m)
{
   if (number < MATRICES)
      memcpy(m, g->r.matrices[number], sizeof(g->r.matrices[0]));
   else
      memset(m, 0, sizeof(g->r.matrices[0]));
   if (transposed)
      transpose(m);
}

static void set_identity(INT16 *m)
{
   memset(m, 0, 9 * sizeof(*m));
   m[0] = ONE;
   m[4] = ONE;
   m[8] = ONE;
}

static const INT32 *read_vector(const namco23_geometry_t *g, unsigned number)
{
   static const INT32 none[3] = { 0, 0, 0 };

   if (number == 0x8000)
      return g->r.light_vector;
   return number < MATRICES ? g->r.vectors[number] : none;
}

static void write_vector(namco23_geometry_t *g, unsigned number, const INT32 *v)
{
   if (number == 0x8000)
      memcpy(g->r.light_vector, v, sizeof(g->r.light_vector));
   else if (number < MATRICES)
      memcpy(g->r.vectors[number], v, sizeof(g->r.vectors[0]));
}

/* The rows of @a with those of @b */
static void multiply(namco23_geometry_t *g, unsigned target, const INT16 *a, const INT16 *b)
{
   INT16 *to = g->r.matrices[target & 0xFF];
   int row, column;

   if (target >= MATRICES)
      return;
   for (row = 0; row < 3; row++)
      for (column = 0; column < 3; column++)
      {
         const INT16 *x         = &a[3 * row];
         const INT16 *y         = &b[3 * column];
         to[3 * row + column]   = (INT16)((INT32)((UINT32)(x[0] * y[0]) + (UINT32)(x[1] * y[1]) + (UINT32)(x[2] * y[2])) >> 14);
      }
}

/* Matrix @command[2] with @v, and @command[3] added to or taken from it, to @command[1] */
static void turn_vector(namco23_geometry_t *g, const INT32 *v)
{
   const UINT16 *command = g->r.command;
   const INT32 *added    = read_vector(g, command[3]);
   INT16 m[9];
   INT32 to[3];
   int i;

   read_matrix(g, command[2], (command[0] >> 10 & 1) != 0, m);
   for (i = 0; i < 3; i++)
   {
      to[i] = (INT32)((m[3 * i] * (INT64)v[0] + m[3 * i + 1] * (INT64)v[1] + m[3 * i + 2] * (INT64)v[2]) >> 14);
      if (command[3] != 0xFFFF)
         to[i] = (INT32)(command[0] >> 12 & 1 ? (UINT32)to[i] - (UINT32)added[i] : (UINT32)to[i] + (UINT32)added[i]);
   }
   write_vector(g, command[1], to);
}

static UINT32 word32(const UINT16 *words)
{
   return ((UINT32)words[0] << 16) | words[1];
}

static void calculate(namco23_geometry_t *g)
{
   const UINT16 *command = g->r.command;
   const unsigned length = command[0] & 0xF;
   const bool transposed = (command[0] >> 10 & 1) != 0;
   const bool identity   = (command[0] >> 8 & 1) != 0;
   INT16 a[9], b[9];
   INT32 v[3];
   int i;

   switch (command[0] >> 4 & 0xF)
   {
      case 0:                            /* matrices */
         if (length != 4)
            break;
         read_matrix(g, command[2], transposed, b);
         if (identity)
            set_identity(a);
         else
            read_matrix(g, command[4], false, a);
         multiply(g, command[1], a, b);
         break;
      case 1:                            /* a matrix and a vector */
         if (length != 4)
            break;
         memcpy(v, read_vector(g, command[4]), sizeof(v));
         turn_vector(g, v);
         break;
      case 2:                            /* a matrix that is sent: a model is turned by it first */
         if (length != 12)
            break;
         if (identity)
            set_identity(a);
         else
            read_matrix(g, command[2], false, a);
         if (transposed)
            transpose(a);
         for (i = 0; i < 9; i++)
            b[i] = (INT16)command[4 + i];
         multiply(g, command[1], a, b);
         break;
      case 3:                            /* a vector that is sent */
         if (length != 9)
            break;
         for (i = 0; i < 3; i++)
            v[i] = (INT32)word32(&command[4 + 2 * i]);
         turn_vector(g, v);
         break;
      case 4:                            /* a matrix is set, */
         if (length != 10 || command[1] >= MATRICES)
            break;
         for (i = 0; i < 9; i++)
            g->r.matrices[command[1]][i] = (INT16)command[2 + i];
         break;
      case 5:                            /* or a vector */
         if (length != 7)
            break;
         for (i = 0; i < 3; i++)
            v[i] = SIGNED24(word32(&command[2 + 2 * i]));
         write_vector(g, command[1], v);
         break;
   }
}

/******************************************************************************
 Commands
******************************************************************************/

static void reset_window(window_t window)
{
   static const window_t screen = { { 1, 0, -320 }, { -1, 0, -320 }, { 0, 1, -240 }, { 0, -1, -240 } };
   memcpy(window, screen, sizeof(screen));
}

/* The next one of the frame, with what holds now, or NULL */
static entry_t *new_entry(namco23_geometry_t *g, UINT32 kind)
{
   const UINT16 *mixer = g->memory.mixer;
   entry_t *entry;
   settings_t *s;

   if (g->r.entries >= NAMCO23_MAX_ENTRIES)
      return NULL;
   entry = &g->entries[g->r.entries++];
   s     = &entry->settings;
   memset(entry, 0, sizeof(*entry));
   entry->kind     = kind;
   memcpy(s->window, g->r.window, sizeof(s->window));
   s->focus        = g->r.clip[23];
   s->depth_offset = g->r.depth_offset;
   s->centre_x     = g->r.centre_x;
   s->centre_y     = g->r.centre_y;
   s->layer        = g->r.layer;
   s->flip_x       = g->r.flip_x;
   s->flip_y       = g->r.flip_y;
   s->depth_shift  = g->r.depth_shift;
#define RGB(at) (((UINT32)(mixer[at] & 0xFF) << 16) | ((mixer[(at) + 1] & 0xFF) << 8) | (mixer[(at) + 2] & 0xFF))
   s->polygon_fade = RGB(NAMCO23_POLYGON_FADE);
#undef RGB
   s->alpha_colour = (UINT8)mixer[NAMCO23_ALPHA_COLOUR];
   s->alpha_pen    = (UINT8)mixer[NAMCO23_ALPHA_PEN];
   return entry;
}

/* With its first word, how many there are in a setting, or 0 if it is none */
static unsigned setting_length(unsigned type)
{
   switch (type & 0xFF)
   {
      case 0x00: return 44;
      case 0x01: return 2;
      case 0x02: return 54;
      case 0x09: return 20;
      case 0x0A: return 48;
      case 0x42: return 42;
      case 0x46: return 14;
      case 0xC0: return 34;
      case 0xC2: return 2;
      case 0xC6: return 14;
      case 0xC8: return 18;
   }
   return 0;
}

static void send_polygon(namco23_geometry_t *g, unsigned type, const UINT16 *words)
{
   entry_t *entry = new_entry(g, ENTRY_POLYGON);
   const bool four = g->r.command[0] == 0x4F38;
   const UINT16 *at;
   sent_polygon_t *q;
   int lights, corners, i;

   if (!entry)
      return;
   q          = &entry->u.polygon;
   q->type    = words[0];
   q->format  = word32(&words[1]);
   q->palette = word32(&words[3]);
   at         = &words[5];
   if (type != 0x0002)
   {
      q->depth = word32(at);
      at      += 2;
   }
   lights     = type == 0x0002 ? 4 : type == 0x000A ? 0 : four ? 4 : 3;
   corners    = type == 0x0000 && !four ? 3 : 4;
   for (i = 0; i < lights; i++, at += 2)
      q->light[i] = (INT32)word32(at);
   for (i = 0; i < corners; i++, at += 4)
   {
      q->u[i] = (INT32)word32(at);
      q->v[i] = (INT32)word32(at + 2);
   }
   for (i = 0; i < corners; i++, at += 6)
   {
      q->x[i] = (INT32)word32(at);
      q->y[i] = (INT32)word32(at + 2);
      q->z[i] = (INT32)word32(at + 4);
   }
}

/*
 * Three lines of 8 numbers: planes in the space of the camera for the right, the left, the top, the bottom and
 * the near side, and the focus. The first four go through the eye, so that they are lines on the screen.
 */
static void set_clip(namco23_geometry_t *g, const UINT16 *words)
{
   float *clip = &g->r.clip[g->r.clip_line * 8];
   int i;

   for (i = 0; i < 8; i++)
      clip[i] = floating(word32(&words[1 + 2 * i]));
   g->r.clip_line = (g->r.clip_line + 1) % 3;
   if (g->r.clip_line)
      return;
   for (i = 0; i < 4; i++)
   {
      g->r.window[i][0] = g->r.clip[4 * i];
      g->r.window[i][1] = g->r.clip[4 * i + 1];
      g->r.window[i][2] = g->r.clip[4 * i + 2] * g->r.clip[23];
   }
}

/* @words: what comes after the type */
static void run_setting(namco23_geometry_t *g, unsigned type, const UINT16 *words)
{
   if (type == 0x0001 && g->r.command[0] == 0x4F38)      /* a polygon is one with bit 0, too */
      type = 0x0000;
   switch (type)
   {
      case 0x0000: case 0x0002: case 0x000A:
         send_polygon(g, type, words);
         break;
      case 0x0001:
         g->memory.interrupt(g->memory.object, (words[0] & 1) != 0);
         break;
      case 0x0046:
      {
         const UINT32 centre = word32(&words[7]);
         g->r.centre_x    = SIGNED12(centre);
         g->r.centre_y    = SIGNED12(centre >> 12);
         g->r.layer       = words[3] & 7;
         g->r.flip_x      = (words[5] & 0x04) != 0;
         g->r.flip_y      = !(words[5] & 0x08);
         /* Race On! sorts by a half of the depth, and Rapid River with the other bit by a quarter */
         g->r.depth_shift = !(words[5] & 0x40) ? 0 : words[5] & 0x10 ? 2 : 1;
         break;
      }
      case 0x00C8:
         set_clip(g, words);
         break;
      case 0x0009:
         g->r.depth_offset = SIGNED18(word32(&words[15]));
         break;
   }
}

/*
 * Bit 6: the matrix is transposed. Bit 7: with a scale, which has a sign, but not if bit 8 says that it is between
 * two models: then there is how much of each in the place of the scale. Downhill Bikers has that with both bits.
 * Bit 9: u and v are added to those of the corners. Bit 10: all of it has the texel that is there. Bit 11: it has the
 * palette that is set, as it has with bit 10: Crisis Zone flashes what is shot in a white of palette 0.
 */
static void send_model(namco23_geometry_t *g)
{
   const UINT16 *command = g->r.command;
   const unsigned length = command[0] & 0xF;
   entry_t *entry;
   model_t *m;
   int i;

   if (!command[1])
   {
      g->memory.interrupt(g->memory.object, true);
      return;
   }
   entry = new_entry(g, ENTRY_MODEL);
   if (!entry)
      return;
   m                = &entry->u.model;
   m->number        = command[1];
   m->other         = length == 4 ? command[2] : 0;
   for (i = 0; i < 3; i++)
      m->scale[i]   = (command[0] & 0x180) == 0x80 ? g->r.scale[g->r.scale_mode & 0x8000 ? i : 0] : ONE;
   m->transposed    = command[0] >> 6 & 1;
   m->blend         = g->r.blend;
   m->one_texel     = command[0] >> 10 & 1;
   m->own_palette   = !(command[0] & 0xC00);
   m->palette       = g->r.palette & 0x7F;
   m->light_power   = g->r.light_power;
   m->light_ambient = g->r.light_ambient;
   if (command[0] & 0x600)
   {
      m->u = (INT16)g->r.u;
      m->v = (INT16)g->r.v;
   }
   memcpy(m->light_vector, g->r.light_vector, sizeof(m->light_vector));
   read_matrix(g, command[(length - 1) & 0xFF], false, m->matrix);
   memcpy(m->vector, read_vector(g, command[length]), sizeof(m->vector));
}

static void run_command(namco23_geometry_t *g)
{
   const UINT16 *command = g->r.command;
   unsigned length;

   switch (command[0] >> 14)
   {
      case 0:
         calculate(g);
         break;
      case 1:
         switch (command[0] >> 8 & 0x3F)
         {
            case 0x02: g->r.u             = command[1]; break;
            case 0x03: g->r.v             = command[1]; break;
            case 0x04: g->r.scale[0]      = (INT16)command[1]; break;
            case 0x05:                   /* the model says which of both it is */
               g->r.scale[1] = (INT16)command[1];
               g->r.blend    = command[1];
               break;
            case 0x06: g->r.palette       = command[1]; break;
            case 0x07: g->r.light_power   = command[1]; break;
            case 0x08: g->r.light_ambient = command[1]; break;
            case 0x09: g->r.scale[2]      = (INT16)command[1]; break;
            case 0x0A: g->r.scale_mode    = command[1]; break;   /* only Crisis Zone has this */
            case 0x0F:
               length = setting_length(command[1]);
               if ((length && (command[0] & 0xFF) == length) || command[0] == 0x4F38)
                  run_setting(g, command[1], &command[2]);
               break;
         }
         break;
      case 2:
         send_model(g);
         break;
      case 3:
         if (!(command[0] & 0xF))
            g->memory.flushed(g->memory.object, (command[0] >> 13 & 1) != 0);
         break;
   }
}

void namco23_geometry_write(namco23_geometry_t *g, UINT16 data)
{
   UINT32 first;

   if (g->r.sprite_mode)
   {
      /* two words that are of no use, where it goes to, twice, and what does */
      const UINT32 at = g->r.position++;
      if (at == 2 || at == 3)
         g->r.sprite_target = data;
      else if (at >= 4)
         g->sprite_list[(g->r.sprite_target + at - 4) & 0xFFFF] = data;
      return;
   }
   g->r.command[g->r.position++ & 0xFF] = data;
   first = g->r.command[0];
   if (g->r.position <= (first & 0x4000 ? first & 0xFF : first & 0xF))
      return;
   run_command(g);
   g->r.position = 0;
}

void namco23_geometry_restart(namco23_geometry_t *g)
{
   g->r.position = 0;
}

/* A setting without the command's word in front of it */
void namco23_geometry_write_setting(namco23_geometry_t *g, UINT16 data)
{
   g->r.command[g->r.position++ & 0xFF] = data;
   if (g->r.position < setting_length(g->r.command[0]))
      return;
   run_setting(g, g->r.command[0], &g->r.command[1]);
   g->r.position = 0;
}

void namco23_geometry_sprite_mode(namco23_geometry_t *g, bool on)
{
   g->r.sprite_mode = on && g->sprite_list;
   g->r.position    = 0;
}

static void add_direct(namco23_geometry_t *g)
{
   entry_t *entry = new_entry(g, ENTRY_DIRECT);

   if (entry)
      memcpy(entry->u.direct, g->r.direct, sizeof(entry->u.direct));
}

void namco23_geometry_open_direct(namco23_geometry_t *g, UINT16 data)
{
   g->r.direct_open     = data != 0;
   g->r.direct_position = 0;
}

void namco23_geometry_write_direct(namco23_geometry_t *g, UINT16 data)
{
   if (!g->r.direct_open)
      return;
   if (!g->r.direct_position++)          /* the first word is none of it */
      return;
   g->r.direct[(g->r.direct_position - 2) % NAMCO23_DIRECT_WORDS] = data;
   g->r.direct_used = true;
   if (g->r.direct_position > NAMCO23_DIRECT_WORDS)
   {
      add_direct(g);
      g->r.direct_used     = false;
      g->r.direct_position = 0;
   }
}

void namco23_geometry_write_control(namco23_geometry_t *g, UINT16 data)
{
   g->r.direct[g->r.direct_position++ % NAMCO23_DIRECT_WORDS] = data;
   if (data)
      g->r.direct_used = true;
   if (g->r.direct_position >= NAMCO23_DIRECT_WORDS)
   {
      if (g->r.direct_used && !(g->r.direct[0] & 0x8000))
         add_direct(g);
      g->r.direct_used     = false;
      g->r.direct_position = 0;
   }
}

/******************************************************************************
 Fog

 A table has distances in rising order. How many of them are nearer than the farthest corner of a
 polygon is how much fog all of it has. A distance is the high 13 bits of a depth.
******************************************************************************/

void namco23_geometry_set_fog(namco23_geometry_t *g, const UINT16 *distances)
{
   unsigned nearer = 0;
   unsigned distance;

   g->fog_on[0] = distances != NULL;
   if (!distances)
      return;
   for (distance = 0; distance < NAMCO23_FOG_DISTANCES; distance++)
   {
      while (nearer < 0xFF && (distances[nearer] & 0x1FFF) < distance)
         nearer++;
      g->fog[0][distance] = (UINT8)nearer;
   }
}

/* The tables are those of a Super System 22. Its registers: what is added to the fog of each table, then in 4
 * whether it is on (4) and counts down (2), and in 6 which one a type of polygon has. */
void namco23_geometry_set_fog_banks(namco23_geometry_t *g, const UINT16 *banks, const UINT16 *registers)
{
   int type, i;

   for (type = 0; type < NAMCO23_FOG_TYPES; type++)
   {
      const unsigned bank    = registers[6] >> (type * 2) & 3;
      const unsigned control = registers[4] >> (bank * 4) & 0xF;
      const int reverse      = control & 2 ? 0xFF : 0;
      const int added        = (int)(registers[bank] & 0xFF) - (registers[bank] & 0x8000 ? 0x100 : 0);
      int last               = reverse ^ 0xFF;
      int next               = 0;

      g->fog_on[type] = (control & 4) != 0;
      if (!g->fog_on[type])
         continue;
      for (i = 0; i <= 0x100; i++)
      {
         const int fog = i ^ reverse;
         const int end = i == 0x100 ? NAMCO23_FOG_DISTANCES : MIN(banks[bank * 0x100 + fog], NAMCO23_FOG_DISTANCES);
         int value;

         if (next >= end)
            continue;
         if (i < 0x100)
            last = fog;
         value = last + added;
         memset(&g->fog[type][next], value < 0 ? 0 : MIN(value, 0xFF), (size_t)(end - next));
         next  = end;
      }
   }
}

static UINT8 get_fog(const namco23_geometry_t *g, unsigned type, unsigned distance)
{
   return g->fog_on[type] ? g->fog[type][distance] : 0;
}

/******************************************************************************
 Cutting and Projection
******************************************************************************/

/*
 * Cuts a polygon at the near plane, so that no corner is at the eye, and then at the sides of the window.
 * Returns how many corners there are then, or 0 if there is nothing left. In space the sides are planes through
 * the eye, and what the corners have is linear along the edges.
 */
static int cut(int count, const vertex_t *in, vertex_t *out, window_t window, float focus)
{
   vertex_t buffers[2][NAMCO23_POLYGON_CORNERS];
   const vertex_t *from = in;
   int plane, i, k;
   int free_one         = 0;

   if (count < 3)
      return 0;
   for (plane = 0; plane < 5; plane++)
   {
      vertex_t *to = buffers[free_one];
      float distances[NAMCO23_POLYGON_CORNERS];
      float a = 0, b = 0, c = -1, d = NEAR_Z;
      int inside = 0, kept = 0;

      if (plane)
      {
         a = window[plane - 1][0] * focus;
         b = window[plane - 1][1] * focus;
         c = window[plane - 1][2];
         d = 0;
      }
      for (i = 0; i < count; i++)
      {
         distances[i] = a * from[i].x + b * from[i].y + c * from[i].z + d;
         inside      += distances[i] <= 0.0f;
      }
      if (!inside)
         return 0;
      if (inside == count)
         continue;
      for (i = 0; i < count && kept < NAMCO23_POLYGON_CORNERS - 1; i++)
      {
         const int next     = i + 1 < count ? i + 1 : 0;
         const vertex_t *v1 = &from[i];
         const vertex_t *v2 = &from[next];

         if (distances[i] <= 0.0f)
            to[kept++] = *v1;
         if ((distances[i] <= 0.0f) != (distances[next] <= 0.0f))
         {
            const float t = distances[i] / (distances[i] - distances[next]);
            vertex_t *v   = &to[kept++];
            v->x = v1->x + t * (v2->x - v1->x);
            v->y = v1->y + t * (v2->y - v1->y);
            v->z = v1->z + t * (v2->z - v1->z);
            for (k = 0; k < 3; k++)
               v->values[k] = v1->values[k] + t * (v2->values[k] - v1->values[k]);
         }
      }
      if (kept < 3)
         return 0;
      from      = to;
      count     = kept;
      free_one ^= 1;
   }
   memcpy(out, from, (size_t)count * sizeof(*out));
   return count;
}

/* A side that comes to that of the screen goes on past it */
static void widen(window_t window, int centre_x, int extension)
{
   int i;

   for (i = 0; i < 4; i++)
   {
      const float a = window[i][0];
      float x;

      if (a == 0 || window[i][1] != 0)
         continue;
      x = (float)(320 + centre_x) - window[i][2] / a;
      if (a > 0 ? x > NAMCO23_WIDTH - 0.5f : x < 0.5f)
         window[i][2] -= (float)fabs(a) * (float)extension;
   }
}

/*
 * The depth to sort by, of what the window has left: that of the nearest corner, the farthest or the middle, by
 * bits 8 and 9 of the format. The middle is as the screen has it, on which 1/z changes evenly. A viewport can have
 * less of the depth, but not of what is added to that, or of the keys that a game makes.
 */
static float sort_depth(const vertex_t *v, int count, UINT32 format, unsigned shift, float *farthest)
{
   const float scale = 1.0f / (float)(1 << shift);
   float near_z      = v[0].z * DEPTH_SCALE;
   float far_z       = 0.0f;
   int i;

   for (i = 0; i < count; i++)
   {
      near_z = MIN(near_z, v[i].z * DEPTH_SCALE);
      far_z  = MAX(far_z, v[i].z * DEPTH_SCALE);
   }
   *farthest = far_z * scale;            /* the fog's */
   if (!(format & 0x300))
      return near_z * scale;
   if ((format & 0x300) == 0x100)
      return far_z * scale;
   return 2.0f * near_z * far_z / (near_z + far_z) * scale;
}

/*
 * @word: what a polygon has for its depth. With bit 21 the others are the depth itself, else they are 18 bits
 * with a sign that are added to it, and 3 that are to the priority. That is above the depth, with the layer.
 */
static UINT32 sort_key(const settings_t *s, float depth, UINT32 word, bool limited)
{
   INT32 key       = (INT32)(MIN(depth, (float)DEPTH_MASK) + 0.5f);
   UINT32 priority = s->layer;

   if (word & (1u << DEPTH_BITS))
      key = (INT32)(word & DEPTH_MASK);
   else
   {
      key      += s->depth_offset + SIGNED18(word);
      priority += word >> 18 & 7;
   }
   key = MIN(key, DEPTH_MASK);
   if (limited)
      key = MAX(key, 0);
   return ((UINT32)key + (priority << DEPTH_BITS)) & 0xFFFFFF;
}

/*
 * The games clear the screen with a polygon that is as large, and send it first. It is the background and has no
 * colour of its own: Downhill Bikers' would be white. Boards show that it is black, as is the small one that Angler
 * King ends its frames with. That the farthest place and distance make it one is what the games send, and nobody
 * has tested the chip.
 */
static INLINE bool is_background(UINT32 key, unsigned distance)
{
   return key == 0xFFFFFF && distance == NAMCO23_FOG_DISTANCES - 1;
}

/* The next polygon, or NULL without room for one of 24 corners */
static namco23_polygon_t *new_polygon(namco23_geometry_t *g, const settings_t *s)
{
   namco23_polygon_t *q = &g->polygons[g->count];

   if (g->count >= NAMCO23_MAX_POLYGONS || g->corner_count + NAMCO23_POLYGON_CORNERS > NAMCO23_MAX_CORNERS)
      return NULL;
   memset(q, 0, sizeof(*q));
   q->first        = g->corner_count;
   q->polygon_fade = s->polygon_fade;
   q->alpha_pen    = s->alpha_pen;
   return q;
}

/* Cuts and projects it. NULL if there is nothing of it to be seen. */
static namco23_polygon_t *add_polygon(namco23_geometry_t *g, settings_t *s, vertex_t *v, int count,
      UINT32 format, UINT32 depth_word, bool limited)
{
   namco23_polygon_t *q = new_polygon(g, s);
   vertex_t kept[NAMCO23_POLYGON_CORNERS];
   float depth = 0.0f, farthest = 0.0f;
   unsigned distance;
   int left, i;

   if (!q)
      return NULL;
   left = cut(count, v, kept, s->window, s->focus);
   if (left)
      depth = sort_depth(kept, left, format, s->depth_shift, &farthest);
   if (g->extension)
   {
      /* It goes on past the window, but is sorted as if it didn't */
      const bool inside = left != 0;
      window_t wide;

      memcpy(wide, s->window, sizeof(wide));
      widen(wide, s->centre_x, g->extension);
      left = cut(count, v, kept, wide, s->focus);
      if (left && !inside)
         depth = sort_depth(kept, left, format, s->depth_shift, &farthest);
   }
   if (!left)
      return NULL;
   q->key     = sort_key(s, depth, depth_word, limited);
   distance   = (unsigned)MIN(farthest, (float)DEPTH_MASK) >> 8;
   q->fog     = get_fog(g, 0, distance);
   q->clears  = is_background(q->key, distance);
   q->corners = (UINT8)left;
   q->base[0] = v[0].values[0];
   q->base[1] = v[0].values[1];
   q->base[2] = v[0].values[2];
   for (i = 0; i < left; i++)
   {
      namco23_corner_t *corner = &g->corners[g->corner_count + i];
      float x                  = kept[i].x / kept[i].z;
      float y                  = kept[i].y / kept[i].z;
      const float over_z       = 1.0f / kept[i].z;
      int k;

      if (s->flip_x)
         x = -x;
      if (s->flip_y)
         y = -y;
      corner->x         = (float)(320 + s->centre_x) + s->focus * x;
      corner->y         = (float)(240 + s->centre_y) - s->focus * y;
      corner->values[0] = over_z;
      for (k = 0; k < 3; k++)
         corner->values[1 + k] = (kept[i].values[k] - q->base[k]) * over_z;
   }
   g->corner_count += (unsigned)left;
   g->count++;
   return q;
}

/******************************************************************************
 Models and Polygons
******************************************************************************/

typedef struct transform
{
   INT32 matrix[9];                      /* with the scales, so that they have 28 bits of a fraction */
   float vector[3];
} transform_t;

static INLINE float transform_axis(const transform_t *t, int axis, INT32 x, INT32 y, INT32 z)
{
   const INT32 *m = &t->matrix[3 * axis];
   return ((float)((m[0] * (INT64)x + m[1] * (INT64)y + m[2] * (INT64)z) >> 28) + t->vector[axis]) / 16384.0f;
}

/* With a length of 1 */
static void turn(const INT16 *m, INT32 x, INT32 y, INT32 z, float *to)
{
   float length = 0;
   int i;

   for (i = 0; i < 3; i++, m += 3)
      to[i] = (float)(INT32)((UINT32)m[0] * (UINT32)x + (UINT32)m[1] * (UINT32)y + (UINT32)m[2] * (UINT32)z) / 4194304.0f;
   length = (float)sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
   if (length != 0.0f)
      for (i = 0; i < 3; i++)
         to[i] /= length;
}

/* Of the normal of a corner, one of 10 bits for each axis. @other: with that of another model, or NULL */
static float light_corner(const model_t *m, const float *light, const UINT32 *normal, const UINT32 *other)
{
   const float far_part  = m->blend / 16384.0f;
   const float near_part = 1.0f - far_part;
   INT32 n[3];
   float turned[3];
   float amount;
   int i;

   for (i = 0; i < 3; i++)
   {
      n[i] = SIGNED10(*normal >> (20 - 10 * i));
      if (other)
         n[i] = (INT32)((float)n[i] * near_part + (float)SIGNED10(*other >> (20 - 10 * i)) * far_part);
   }
   turn(m->matrix, n[0], n[1], n[2], turned);
   amount = turned[0] * light[0] + turned[1] * light[1] + turned[2] * light[2];
   if (amount < 0)
      amount = 0;
   amount = (float)m->light_ambient + (float)m->light_power * amount;
   return amount < 0.0f ? 0.0f : MIN(amount, 255.0f);
}

/* Which side is seen of three corners */
static bool faces_away(const vertex_t *a, const vertex_t *b, const vertex_t *c)
{
   return (c->x * (a->z * b->y - a->y * b->z)) + (c->y * (a->x * b->z - a->z * b->x)) + (c->z * (a->y * b->x - a->x * b->y)) >= 0.0f;
}

/* Boards have the video in Motocross Go!'s attract, which is text, behind these, and Downhill Bikers' marker of the
 * course over its bar. 500 GP's fences, with half of their pixels, are behind the text: see draw_model(). */
static INLINE bool is_over_text(const namco23_polygon_t *q)
{
   return q->mode == 1;
}

/*
 * The first word of a polygon: 28-30 the bits of a texel, 24-27 and 31 the bank, 19-20 where the light comes from,
 * 16 that it is the last one, 12 that there is a word for the depth, 8-11 the corners. The second: 24-30 the
 * palette, 31 no fade nor fog, 11 with holes, 10 half of its pixels, 8-9 the depth to sort by, 5 it has one side.
 */
static void draw_model(namco23_geometry_t *g, entry_t *entry)
{
   const model_t *m      = &entry->u.model;
   settings_t *s         = &entry->settings;
   const UINT32 words    = g->memory.point_words;
   const UINT32 *data    = g->memory.point_rom;
   const UINT32 *other   = NULL;
   const float far_part  = m->blend / 16384.0f;
   const float near_part = 1.0f - far_part;
   UINT32 left, start;
   transform_t t;
   INT16 matrix[9];
   float light[3];
   int i;

   if (m->number >= words || m->other >= words)
      return;
   start = data[m->other];
   if (start >= words || data[m->number] >= words)
      return;
   left  = words - data[m->number];
   if (m->other)
      left = MIN(left, words - start);
   other = m->other ? data + start : NULL;
   data += data[m->number];

   memcpy(matrix, m->matrix, sizeof(matrix));
   if (m->transposed)
      transpose(matrix);
   for (i = 0; i < 9; i++)
      t.matrix[i] = matrix[i] * m->scale[i % 3];
   for (i = 0; i < 3; i++)
      t.vector[i] = (float)m->vector[i];
   turn(m->matrix, m->light_vector[0], m->light_vector[1], m->light_vector[2], light);

   for (;;)
   {
      vertex_t v[16];
      UINT32 type, format, depth_word = 0, lights = 0, at = 2;
      namco23_polygon_t *q;
      unsigned colour, source;
      int count;

      if (left < 5)
         return;
      type   = data[0];
      format = data[1];
      count  = type >> 8 & 0xF;
      source = type >> 19 & 3;
      if (type & 0x1000)
         depth_word = data[at++];
      if (source != 3)
         lights     = data[at++];
      else
         at        += (UINT32)count;
      if (at + 3 * (UINT32)count > left)
         return;

      for (i = 0; i < count; i++)
      {
         const UINT32 *c = &data[at + 3 * (UINT32)i];

         v[i].x = transform_axis(&t, 0, SIGNED24(c[0]), SIGNED24(c[1]), SIGNED24(c[2]));
         v[i].y = transform_axis(&t, 1, SIGNED24(c[0]), SIGNED24(c[1]), SIGNED24(c[2]));
         v[i].z = transform_axis(&t, 2, SIGNED24(c[0]), SIGNED24(c[1]), SIGNED24(c[2]));
         if (other)
         {
            const UINT32 *o = &other[at + 3 * (UINT32)i];
            v[i].x = v[i].x * near_part + transform_axis(&t, 0, SIGNED24(o[0]), SIGNED24(o[1]), SIGNED24(o[2])) * far_part;
            v[i].y = v[i].y * near_part + transform_axis(&t, 1, SIGNED24(o[0]), SIGNED24(o[1]), SIGNED24(o[2])) * far_part;
            v[i].z = v[i].z * near_part + transform_axis(&t, 2, SIGNED24(o[0]), SIGNED24(o[1]), SIGNED24(o[2])) * far_part;
         }
         v[i].values[0] = m->u;
         v[i].values[1] = m->v;
         if (!m->one_texel)
         {
            v[i].values[0] += (float)((c[0] >> 20 & 0xF00) | (c[1] >> 24));
            v[i].values[1] += (float)((c[0] >> 16 & 0xF00) | (c[2] >> 24));
         }
         if (source == 3)
            v[i].values[2] = light_corner(m, light, &data[at - (UINT32)count + (UINT32)i], other ? &other[at - (UINT32)count + (UINT32)i] : NULL);
         else
            v[i].values[2] = source == 2 ? 64.0f : (float)(lights >> (24 - 8 * (i & 3)) & 0xFF);
      }
      at += 3 * (UINT32)count;

      if (     count >= 3
            && !((format & 0x20) && faces_away(&v[0], &v[1], &v[2]) && (count == 3 || faces_away(&v[2], &v[3], &v[0]))))
      {
         q = add_polygon(g, s, v, count, format, depth_word, true);
         if (q)
         {
            colour       = m->own_palette ? format >> 24 & 0x7F : m->palette;
            q->palette   = (UINT16)(colour << 8);
            q->mode      = type >> 28 & 7;
            q->bank      = m->one_texel ? 0 : (type >> 24 & 0xF) << 12 | (type >> 31) << 16;
            q->all_alpha = colour != s->alpha_colour || (type >> 21 & 1);
            q->stencil   = format >> 11 & 1;
            q->half      = format >> 10 & 1;
            if (q->half && g->memory.is_super)
            {
               /* The mode is how it is drawn there, always with 256 colours: 1 with half of its pixels, 2 with all, as
                * the video on 500 GP's big screen */
               q->half   = q->mode != 2;
               q->mode   = 0;
            }
            q->over_text = is_over_text(q);
            q->clears    = 0;            /* Race On!'s sky is as far, and is seen */
            if (format & 0x80000000)
            {
               q->polygon_fade = 0xFFFFFF;
               q->fog          = 0;
            }
         }
         else if (g->count >= NAMCO23_MAX_POLYGONS)
            return;
      }
      if (type & 0x10000)
         return;
      data += at;
      left -= at;
      if (other)
         other += at;
   }
}

/* The corners are where those of a model come to */
static void draw_sent_polygon(namco23_geometry_t *g, entry_t *entry)
{
   const sent_polygon_t *sent = &entry->u.polygon;
   const int count            = MIN((int)(sent->type >> 8 & 0xF), 4);
   const UINT32 colour        = sent->palette >> 8 & 0x7F;
   vertex_t v[4];
   namco23_polygon_t *q;
   int i;

   for (i = 0; i < count; i++)
   {
      v[i].x         = SIGNED24(sent->x[i]) / 16384.0f;
      v[i].y         = SIGNED24(sent->y[i]) / 16384.0f;
      v[i].z         = SIGNED24(sent->z[i]) / 16384.0f;
      v[i].values[0] = (float)sent->u[i];
      v[i].values[1] = (float)sent->v[i];
      v[i].values[2] = (float)sent->light[i];
   }
   if (count < 1)
      return;
   q = add_polygon(g, &entry->settings, v, count, sent->format, sent->depth, false);
   if (!q)
      return;
   q->palette   = (UINT16)(colour << 8);
   q->all_alpha = colour != entry->settings.alpha_colour;
   q->stencil   = sent->format >> 11 & 1;
   q->half      = sent->format >> 10 & 1;
   if (sent->palette & 0x8000)
   {
      q->fog    = 0;
      q->clears = 0;
   }
}

/* One that is on the screen already, with its key and distance */
static void draw_direct(namco23_geometry_t *g, const entry_t *entry)
{
   const UINT16 *words  = entry->u.direct;
   namco23_polygon_t *q = new_polygon(g, &entry->settings);
   int i;

   if (!q)
      return;
   q->corners = 4;
   q->base[2] = (float)(words[8] >> 8);
   for (i = 0; i < 4; i++)
   {
      const UINT16 *from       = &words[4 + 6 * i];
      const int exponent       = from[4] & 0x3F;
      namco23_corner_t *corner = &g->corners[g->corner_count + (unsigned)i];
      float over_z             = 1.0f;

      if (from[5])
         over_z = (float)ldexp(from[5], exponent < 0x2E ? exponent - 0x2E : 0);
      corner->x         = (float)((INT16)from[2] + 320);
      corner->y         = (float)((INT16)from[3] + 240);
      corner->values[0] = over_z;
      corner->values[1] = (float)(from[0] >> 4) * over_z;
      corner->values[2] = (float)(from[1] >> 4) * over_z;
      corner->values[3] = ((float)(from[4] >> 8) - q->base[2]) * over_z;
   }
   g->corner_count += 4;
   g->count++;
   q->key       = (UINT32)(words[1] & 0xFFF) << 12 | (words[0] & 0xFFF);
   q->fog       = words[2] & 0x8000 ? 0 : get_fog(g, g->sprite_list ? words[3] & 3 : 0, words[3] >> 2 & 0x1FFF);
   q->palette   = words[2] & 0x7F00;
   q->bank      = (UINT32)(words[2] & 0xF) << 12 | (UINT32)(words[2] >> 7 & 1) << 16;
   q->mode      = words[2] >> 4 & 7;
   q->stencil   = words[8] >> 7 & 1;
   q->over_text = is_over_text(q);
   q->all_alpha = (words[2] >> 8 & 0x7F) != entry->settings.alpha_colour;
   q->clears    = !(words[2] & 0x8000) && is_background(q->key, words[3] >> 2 & 0x1FFF);
}

/* The farthest first, and of those at one place the one that came first: three passes, a byte of the key each */
static void sort_polygons(namco23_geometry_t *g)
{
   UINT32 *from = g->order;
   UINT32 *to   = g->spare;
   unsigned i, shift;

   for (i = 0; i < g->count; i++)
      from[i] = i;
   for (shift = 0; shift < 24; shift += 8)
   {
      UINT32 starts[256];
      UINT32 sum    = 0;
      UINT32 *other = from;

      memset(starts, 0, sizeof(starts));
      for (i = 0; i < g->count; i++)
         starts[g->polygons[i].key >> shift & 0xFF]++;
      for (i = 256; i-- > 0; )
      {
         const UINT32 count = starts[i];
         starts[i]          = sum;
         sum               += count;
      }
      for (i = 0; i < g->count; i++)
         to[starts[g->polygons[from[i]].key >> shift & 0xFF]++] = from[i];
      from = to;
      to   = other;
   }
   g->order = from;
   g->spare = to;
}

/******************************************************************************
 The Sprites of a System 22.5

 They are those of a Super System 22, but words of the list are 32 bits apart: 0 has whether they
 are off, 1 and 2 the first and the last one, 5 and 6 where the screen is, 100 windows, 400
 lists of tiles, 2000 the sprites, of 8 words each. The mixer has 4 for each: the key that it is
 sorted by with the polygons, the palette, and the fog.
******************************************************************************/

static unsigned sprite_word(const namco23_geometry_t *g, unsigned number)
{
   return g->sprite_list[2 * number & 0xFFFF];
}

unsigned namco23_geometry_sprite_tile(const namco23_geometry_t *g, const namco23_sprite_t *s, unsigned number)
{
   return ((unsigned)s->tile + (s->link == 0xFF ? number : sprite_word(g, 0x400 + s->link * 4 + number))) & 0x3FFF;
}

/* The polygons that a key is in front of, with those of the same one not among them */
static unsigned count_behind(const namco23_geometry_t *g, UINT32 key)
{
   unsigned first = 0;
   unsigned end   = g->count;

   while (first < end)
   {
      const unsigned middle = (first + end) / 2;
      if (g->polygons[g->order[middle]].key > key)
         first = middle + 1;
      else
         end   = middle;
   }
   return first;
}

static void read_sprites(namco23_geometry_t *g)
{
   const UINT16 *mixer  = g->memory.mixer;
   const unsigned flags = sprite_word(g, 0);
   const int lines      = flags & 4 ? 1 : 2;             /* that y is in */
   const int left       = (INT16)(sprite_word(g, 5) + 0x80);
   const int top        = (INT16)(sprite_word(g, 6) + (lines == 2 ? 0x15 : 0x2A));
   const int last       = (int)sprite_word(g, 2);
   int i, k;

   if (!(mixer[NAMCO23_LAYERS] & 2) || (flags & 1) || last >= NAMCO23_MAX_SPRITES)
      return;
   for (i = (int)sprite_word(g, 1); i <= last; i++)
   {
      const UINT16 *attributes = &g->memory.sprite_attributes[i * 4];
      namco23_sprite_t *s      = &g->sprites[g->sprite_count];
      unsigned words[8], window;

      for (k = 0; k < 8; k++)
         words[k] = sprite_word(g, 0x2000 + (unsigned)(i * 8 + k));
      s->x         = (int)(words[0] & 0x7FF) - left;
      s->y         = (int)(words[1] & 0x7FF) - top;
      s->width     = (int)(words[2] & 0xFF);
      s->height    = (int)(words[3] & 0xFF);
      s->link      = words[4] & 0xFF;
      s->rows      = words[5] & 7 ? (int)(words[5] & 7) : 8;
      s->columns   = words[5] >> 4 & 7 ? (int)(words[5] >> 4 & 7) : 8;
      s->tile      = (int)words[6];
      s->alpha     = (UINT8)(0xFF - (words[7] >> 8));
      s->palette   = (UINT16)((attributes[2] & 0x7F) << 8);
      s->all_alpha = (attributes[2] & 0x7F) != (mixer[NAMCO23_ALPHA_COLOUR] & 0xFF);
      s->fog       = (UINT8)(attributes[2] & 0x80 ? 0 : attributes[3]);
      s->over_text = (attributes[3] & 0xFF) == 0xFE;
      s->fades     = ((mixer[NAMCO23_FADE_FLAGS] & 2) || (attributes[3] & 0x8000)) && (mixer[NAMCO23_FADE_FACTOR] & 0xFF);

      if (words[5] & 0x200)              /* they are where its last tile ends */
         s->x -= s->width * s->columns - 1;
      if (words[5] & 0x100)
         s->y -= s->height * s->rows - 1;
      if (words[5] & 0x08)
      {
         s->y     += s->height * s->rows - 1;
         s->height = -s->height;
      }
      if (words[5] & 0x80)
      {
         s->x     += s->width * s->columns - 1;
         s->width  = -s->width;
      }
      s->y      *= lines;
      s->height *= lines;

      window    = 0x100 + (words[4] >> 8 & 7) * 4;
      s->left   = (INT16)sprite_word(g, window) - left;
      s->right  = (INT16)sprite_word(g, window + 1) - left + 1;
      s->top    = ((INT16)sprite_word(g, window + 2) - top) * lines;
      s->bottom = ((INT16)sprite_word(g, window + 3) - top + 1) * lines;
      s->left   = MAX(s->left, 0);
      s->top    = MAX(s->top, 0);
      s->right  = MIN(s->right, NAMCO23_WIDTH);
      s->bottom = MIN(s->bottom, NAMCO23_HEIGHT);
      if (!s->width || !s->height || s->left >= s->right || s->top >= s->bottom)
         continue;
      s->behind = count_behind(g, (UINT32)(attributes[0] & 0xFF) << 16 | attributes[1]);
      g->sprite_count++;
   }
}

/******************************************************************************
 A Frame
******************************************************************************/

/* Where frame @number goes. A state can go back, and then those from there on are not needed any more, else the oldest. */
static slot_t *find_free_slot(namco23_geometry_t *g, UINT32 number)
{
   slot_t *slot = g->slots;
   int i;

   for (i = 0; i < NAMCO23_FRAMES && !g->sprite_list; i++)
   {
      if (!g->slots[i].number || g->slots[i].number >= number)
         return &g->slots[i];
      if (g->slots[i].number < slot->number)
         slot = &g->slots[i];
   }
   return slot;
}

/* What is in the picture that frame @number is drawn to: the frame before the last one. If that was not drawn it is the
 * latest that was, if that isn't long ago. */
static const namco23_frame_t *find_before(const namco23_geometry_t *g, UINT32 number)
{
   const slot_t *latest = NULL;
   int i;

   if (g->sprite_list)                   /* those games have no polygon that clears it */
      return NULL;
   for (i = 0; i < NAMCO23_FRAMES; i++)
   {
      const slot_t *slot = &g->slots[i];
      if (!slot->number || slot->number >= number || slot->number + 8 < number)
         continue;
      if (slot->number + 2 == number)
         return &slot->frame;
      if (!latest || slot->number > latest->number)
         latest = slot;
   }
   return latest ? &latest->frame : NULL;
}

namco23_frame_t *namco23_geometry_finish(namco23_geometry_t *g, int extension, bool skip)
{
   entry_t *other         = g->shown;
   const UINT32 number    = g->number + 1;
   slot_t *slot           = find_free_slot(g, number);
   namco23_frame_t *frame = skip ? &g->nothing : &slot->frame;
   const bool is_on       = (g->memory.mixer[NAMCO23_LAYERS] & 1) != 0;
   unsigned i;

   g->extension    = extension;
   g->count        = 0;
   g->corner_count = 0;
   g->sprite_count = 0;
   if (!skip)
   {
      g->polygons   = frame->polygons;
      g->corners    = frame->corners;
      g->order      = slot->orders;
      g->spare      = slot->orders + NAMCO23_MAX_POLYGONS;
      slot->number  = 0;
      frame->before = is_on ? find_before(g, number) : NULL;
      slot->number  = number;
      if (is_on)
         for (i = 0; i < g->r.shown; i++)
         {
            entry_t *entry = &g->shown[i];
            switch (entry->kind)
            {
               case ENTRY_MODEL:
                  draw_model(g, entry);
                  break;
               case ENTRY_POLYGON:
                  draw_sent_polygon(g, entry);
                  break;
               default:
                  draw_direct(g, entry);
                  break;
            }
         }
      sort_polygons(g);
      if (g->sprite_list)
         read_sprites(g);
   }
   g->number    = number;
   g->shown     = g->entries;
   g->entries   = other;
   g->r.shown   = g->r.entries;
   g->r.entries = 0;
   if (skip)
      return frame;
   frame->order         = g->order;
   frame->spare         = g->spare;
   frame->count         = g->count;
   frame->polygon_count = g->count;
   frame->corner_count  = g->corner_count;
   frame->sprites       = g->sprites;
   frame->sprite_count  = g->sprite_count;
   return frame;
}

/******************************************************************************
 Interface
******************************************************************************/

static void forget_frames(namco23_geometry_t *g)
{
   int i;

   g->number = 0;
   for (i = 0; i < NAMCO23_FRAMES; i++)
      g->slots[i].number = 0;
}

void namco23_geometry_reset(namco23_geometry_t *g)
{
   memset(&g->r, 0, sizeof(g->r));
   forget_frames(g);
   g->r.scale[0] = ONE;
   reset_window(g->r.window);
   if (g->sprite_list)
      memset(g->sprite_list, 0, 0x10000 * sizeof(*g->sprite_list));
}

void namco23_geometry_free(namco23_geometry_t *g)
{
   int i;

   if (!g)
      return;
   for (i = 0; i < NAMCO23_FRAMES; i++)
   {
      free(g->slots[i].frame.polygons);
      free(g->slots[i].frame.corners);
      free(g->slots[i].orders);
   }
   free(g->entries < g->shown ? g->entries : g->shown);  /* one allocation */
   free(g->sprite_list);
   free(g);
}

namco23_geometry_t *namco23_geometry_create(const namco23_geometry_memory_t *memory)
{
   namco23_geometry_t *g = (namco23_geometry_t *)calloc(1, sizeof(*g));
   const unsigned slots  = memory->sprite_attributes ? 1 : NAMCO23_FRAMES;
   bool there            = true;
   unsigned i;

   if (!g)
      return NULL;
   g->memory   = *memory;
   g->entries  = (entry_t *)calloc(2 * NAMCO23_MAX_ENTRIES, sizeof(*g->entries));
   g->shown    = g->entries;
   for (i = 0; i < slots; i++)
   {
      slot_t *slot         = &g->slots[i];
      slot->frame.slot     = i;
      slot->frame.polygons = (namco23_polygon_t *)malloc(NAMCO23_MAX_POLYGONS * sizeof(namco23_polygon_t));
      slot->frame.corners  = (namco23_corner_t *)malloc(NAMCO23_MAX_CORNERS * sizeof(namco23_corner_t));
      slot->orders         = (UINT32 *)malloc(2 * NAMCO23_MAX_POLYGONS * sizeof(*slot->orders));
      there                = there && slot->frame.polygons && slot->frame.corners && slot->orders;
   }
   if (memory->sprite_attributes)
      g->sprite_list = (UINT16 *)malloc(0x10000 * sizeof(*g->sprite_list));
   if (!g->entries || !there || (memory->sprite_attributes && !g->sprite_list))
   {
      namco23_geometry_free(g);
      return NULL;
   }
   g->shown += NAMCO23_MAX_ENTRIES;
   namco23_geometry_reset(g);
   return g;
}

void namco23_geometry_save_state(const namco23_geometry_t *g, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 23 C435 2", "");
   blockfile_write(file, &g->r, sizeof(g->r));
   if (g->sprite_list)
      blockfile_write(file, g->sprite_list, 0x10000 * sizeof(*g->sprite_list));
   blockfile_write(file, g->entries, NAMCO23_MAX_ENTRIES * sizeof(*g->entries));
   blockfile_write(file, g->shown, NAMCO23_MAX_ENTRIES * sizeof(*g->shown));
   blockfile_new_block(file, NAMCO23_FRAMES_BLOCK, "");
   blockfile_write(file, &g->number, sizeof(g->number));
}

void namco23_geometry_load_state(namco23_geometry_t *g, blockfile_t *file)
{
   if (     !blockfile_find_block(file, "Namco System 23 C435 2")
         || !blockfile_read(file, &g->r, sizeof(g->r))
         || (g->sprite_list && !blockfile_read(file, g->sprite_list, 0x10000 * sizeof(*g->sprite_list)))
         || !blockfile_read(file, g->entries, NAMCO23_MAX_ENTRIES * sizeof(*g->entries))
         || !blockfile_read(file, g->shown, NAMCO23_MAX_ENTRIES * sizeof(*g->shown)))
      return;
   /* nothing in a state that is damaged leads out of the memories */
   g->r.entries   = MIN(g->r.entries, NAMCO23_MAX_ENTRIES);
   g->r.shown     = MIN(g->r.shown, NAMCO23_MAX_ENTRIES);
   g->r.clip_line = MIN(g->r.clip_line, 2);
   if (!g->sprite_list)
      g->r.sprite_mode = false;
   /* older ones do not have which frame it is, and then the picture begins empty */
   if (!blockfile_find_block(file, NAMCO23_FRAMES_BLOCK) || !blockfile_read(file, &g->number, sizeof(g->number)))
      forget_frames(g);
}
