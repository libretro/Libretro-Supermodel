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
 * Namco22PolygonsCore.h
 *
 * What there is of a frame's polygons and sprites, for those that draw them: Namco22Polygons.c,
 * which does it itself, and Namco22Render.c, which has a GPU do it.
 */

#ifndef INCLUDED_NAMCO22POLYGONSCORE_H
#define INCLUDED_NAMCO22POLYGONSCORE_H

#include "Namco22Polygons.h"
#include "OSD/libretro/board_bands.h"

#define MAX_QUADS   16384           /* of a frame, */
#define MAX_SPRITES 0x400           /* sprites */
#define MAX_CORNERS (4 + 5)         /* one more for each plane that a quad is cut at */
#define MAX_LIGHTS  0x80

/* On the screen: 1/z, and u, v and brightness over z. From those the first corner's are
 * taken off before. */
typedef struct corner
{
   float x, y;
   float values[4];
} corner_t;

typedef struct polygon
{
   UINT32 depth;
   INT32 cz;                        /* the depth for the fog */
   UINT32 cz_adjust;
   float base[3];                   /* u, v and brightness of the first corner */
   INT16 left, top, right, bottom;  /* of the window, all within the screen */
   UINT8 mode;                      /* how many bits a texel has, */
   UINT8 bank;                      /* where in the textures it is */
   UINT8 colour;
   UINT8 cz_type;
   UINT8 flags;                     /* of the object */
   UINT8 corners;
   corner_t corner[MAX_CORNERS];
} polygon_t;

/* From the first to before the last */
typedef struct rect
{
   int left, top, right, bottom;
} rect_t;

typedef struct sprite
{
   UINT32 depth;
   int x, y, width, height;         /* of a tile. The size is negative for one that is turned. */
   int left, top, right, bottom;    /* of the window */
   int tile;
   UINT8 columns, rows;
   UINT8 link;                      /* the list of its tiles, FF for one after the other */
   UINT8 flip_x, flip_y;
   UINT8 alpha, colour, fog;
   UINT8 fades;
   UINT8 over_text;
   rect_t seen;                     /* what it has of the screen, or nothing */
} sprite_t;

/* What the slave DSP keeps between two display lists */
typedef struct slave
{
   float view[4][4];
   float zoom;
   float light[3];
   INT32 centre_x, centre_y;        /* from that of the screen */
   INT32 up, down, left, right;     /* the window, from there */
   INT32 ambient, power;
   INT32 priority, reflection;
   INT32 cz_adjust, shift, flags;   /* of the objects to come */
   UINT32 light_count, light_index;
   INT32 light_width, light_gouraud, light_triangles, light_strength;
   UINT8 lights[MAX_LIGHTS];
} slave_t;

/* The mixer's part in it, on a Super System 22 */
typedef struct mix
{
   UINT32 polygon_fade, fog, fade;
   UINT32 fade_factor, flags;
   UINT32 alpha_colour, alpha_pen, alpha;
} mix_t;

/* What a run of pixels has. This is done in steps, each of which is a loop that can be done for
 * several of them at a time. */
typedef struct run
{
   INT32 u[NAMCO22_WIDTH], v[NAMCO22_WIDTH];           /* then u is the texel */
   INT32 light[NAMCO22_WIDTH];                         /* 100 for a colour as it is */
   UINT32 rgb[NAMCO22_WIDTH];
} run_t;

typedef struct span span_t;

struct namco22_polygons
{
   namco22_polygons_memory_t memory;
   namco22_video_t *video;
   slave_t slave;
   UINT8 fog[NAMCO22_CZ_BANKS][NAMCO22_CZ_DEPTHS];     /* by the depth, made of the tables */
   UINT8 fog_changed[NAMCO22_CZ_BANKS];
   bool skip_commands;
   bool full;
   bool keeps;                      /* a frame, until the next begins: a GPU draws it, */
   bool drawn;                      /* and it is done with */
   int extension;                   /* pixels that there are at each side of the screen */

   unsigned count, sprite_count;
   polygon_t *quads;
   UINT32 *order, *spare;           /* the quads, those to be drawn first before others */
   INT16 (*rows)[2];                /* of each quad the first, and that after the last */
   sprite_t sprites[MAX_SPRITES];

   /* Of a Super System 22: the depth of the polygon at each pixel, and the layer that the
    * sprites are drawn to before both are mixed */
   UINT32 *depths, *sprite_depths, *sprite_rgb;
   UINT32 *owners;                  /* and its number */
   UINT16 *sprite_pens;             /* for a GPU: of each pixel, */
   UINT16 *sprite_numbers;          /* and of which sprite it is, from 1 on */
   UINT8 *sprite_alpha;             /* FF for none */
   UINT8 *sprite_there;

   UINT32 open[NAMCO22_HEIGHT][NAMCO22_WIDTH / 32];    /* a bit for each pixel that has no polygon yet, */
   UINT16 open_count[NAMCO22_HEIGHT];                  /* and how many a row has */
   void (*project_run)(const polygon_t *q, const span_t *span, int from, int count, run_t *run);
   run_t runs[BOARD_BANDS_THREADS];
   mix_t mix;                       /* of the frame */
   UINT8 texel[16][256];            /* where one of a tile is, by how that is turned */
};

/* How the pixels of a quad get their colour */
typedef struct look
{
   UINT32 pen, pen_shift, pen_mask; /* of a texel */
   UINT32 bank;
   bool texture, shade;
   bool shade_first;                /* before the fog */
   UINT32 fog;                      /* FF for none */
   UINT32 fog_rgb;
   /* A Super System 22 */
   UINT32 fade, fade_rgb;           /* FF for none */
   UINT32 polygon_fade;             /* FFFFFF for none */
   UINT32 alpha;                    /* FF for none, */
   bool all_translucent;            /* or all but this pen has none */
   UINT32 alpha_pen;
   bool spot_light;
   UINT8 priority;
} look_t;

/* The mixer's part in a frame of a Super System 22 */
void namco22_polygons_read_mix(const namco22_polygons_t *p, mix_t *mix);
/* @mix: NULL for a System 22 */
void namco22_polygons_get_look(const namco22_polygons_t *p, const polygon_t *q, const mix_t *mix, look_t *look);

#endif  /* INCLUDED_NAMCO22POLYGONSCORE_H */
