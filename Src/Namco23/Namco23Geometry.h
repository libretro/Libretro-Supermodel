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
 * Namco23Geometry.h
 *
 * The C435 of the Namco System 23 and what comes after it: commands with matrices, vectors, models and polygons
 * go in, and a frame's polygons come out, cut, on the screen and sorted. The sprites of a System 22.5 come out
 * with them.
 *
 * How the hardware works is what MAME found out (Ville Linde, Olivier Galibert, R. Belmont and others), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Ville Linde, Olivier Galibert, R. Belmont, used
 * under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO23GEOMETRY_H
#define INCLUDED_NAMCO23GEOMETRY_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO23_WIDTH          640
#define NAMCO23_HEIGHT         480
#define NAMCO23_PIXELS         (NAMCO23_WIDTH * NAMCO23_HEIGHT)

#define NAMCO23_MAX_ENTRIES    4000      /* models and polygons that are sent for a frame */
#define NAMCO23_MAX_POLYGONS   40000     /* that they make */
#define NAMCO23_MAX_CORNERS    0x40000   /* of all of these */
#define NAMCO23_MAX_SPRITES    0x280
#define NAMCO23_FRAMES         3         /* that are kept */
#define NAMCO23_POLYGON_CORNERS 24       /* 15, and one more for each plane that it is cut at */
#define NAMCO23_DIRECT_WORDS   28
#define NAMCO23_FOG_DISTANCES  0x2000
#define NAMCO23_FOG_TYPES      4

/* Registers of the C404, the mixer: 16 bits each, of which these use the low 8 */
enum namco23_mixer
{
   NAMCO23_POLYGON_FADE = 0x00,          /* red, green, blue */
   NAMCO23_FOG_COLOUR   = 0x05,
   NAMCO23_BACKGROUND   = 0x08,
   NAMCO23_ALPHA_COLOUR = 0x0F,
   NAMCO23_ALPHA_PEN    = 0x10,
   NAMCO23_ALPHA        = 0x11,
   NAMCO23_TEXT_FIRST   = 0x12,          /* pens from here */
   NAMCO23_TEXT_LAST    = 0x13,          /* to here have the alpha of the text, */
   NAMCO23_TEXT_PEN     = 0x14,          /* as has this one of every 16 */
   NAMCO23_TEXT_ALPHA   = 0x15,
   NAMCO23_FADE_COLOUR  = 0x16,
   NAMCO23_FADE_FACTOR  = 0x19,
   NAMCO23_FADE_FLAGS   = 0x1A,          /* 1: the polygons, 2: the text */
   NAMCO23_TEXT_PALETTE = 0x1B,
   NAMCO23_LAYERS       = 0x1F,          /* 1: the polygons, 2: sprites, 4: the text */
   NAMCO23_GAMMA        = 0x100          /* for each of red, green and blue 0x100 */
};

/* On the screen: 1/z, and u, v and brightness over z. From those the first corner's are taken off before. */
typedef struct namco23_corner
{
   float x, y;
   float values[4];
} namco23_corner_t;

typedef struct namco23_polygon
{
   UINT32 key;                           /* those with a larger one are farther */
   UINT32 first;                         /* of its corners */
   float base[3];                        /* u, v and brightness of the first corner that it had */
   UINT32 polygon_fade;                  /* 0xRRGGBB, FFFFFF for none */
   UINT32 bank;                          /* where in the textures it is */
   UINT16 palette;                       /* the first of its 256 pens */
   UINT8 corners;
   UINT8 mode;                           /* how many bits a texel has */
   UINT8 fog;                            /* how much of it: 0 for none */
   UINT8 alpha_pen;                      /* the alpha is for this one, */
   UINT8 all_alpha;                      /* or for every one */
   UINT8 stencil;                        /* it has holes */
   UINT8 half;                           /* only every second pixel is drawn */
   UINT8 over_text;                      /* where it is seen the text is not */
   UINT8 clears;                         /* it is the background, and not a polygon */
   UINT8 unused[3];
} namco23_polygon_t;

typedef struct namco23_sprite
{
   int x, y, width, height;              /* of a tile. The size is negative for one that is turned. */
   int left, top, right, bottom;         /* of the window, to before the last */
   int rows, columns;
   int tile;
   unsigned link;                        /* the list of its tiles, FF for one after the other */
   unsigned behind;                      /* how many polygons are farther */
   UINT16 palette;
   UINT8 fog, alpha;                     /* 0 and FF for none */
   bool all_alpha;                       /* else only the last pens have it */
   bool fades;
   bool over_text;
} namco23_sprite_t;

typedef struct namco23_geometry_memory
{
   const UINT32 *point_rom;              /* models */
   UINT32 point_words;
   const UINT16 *mixer;                  /* 0x400 registers of the C404 */
   const UINT16 *sprite_attributes;      /* NAMCO23_MAX_SPRITES * 4, only of a System 22.5 */
   bool is_super;                        /* of a Super System 23 */
   void *object;                         /* what these are called with */
   void (*interrupt)(void *object, bool state);          /* a command asks for one, or takes it away, */
   void (*flushed)(void *object, bool state);            /* or for that at the end of a list */
} namco23_geometry_memory_t;

struct namco23_geometry;
typedef struct namco23_geometry namco23_geometry_t;

/*
 * What there is to draw, farthest first.
 *
 * The board has two pictures, one that is shown while the other is drawn, and only polygons of the game clear them:
 * what those leave of it is what the picture had before. That is @before, or NULL if there is none. Then
 * Namco23Picture.c puts the polygons of it that are still seen behind the others: there is room for NAMCO23_MAX_...
 */
typedef struct namco23_frame
{
   namco23_polygon_t *polygons;
   namco23_corner_t *corners;
   UINT32 *order;                        /* the polygons' numbers, */
   unsigned count;                       /* of which there are so many */
   UINT32 *spare;                        /* memory for another order */
   unsigned polygon_count, corner_count; /* that the memories have */
   const struct namco23_frame *before;
   unsigned slot;                        /* below NAMCO23_FRAMES. It is another one than that of @before. */
   const namco23_sprite_t *sprites;      /* the first is on top */
   unsigned sprite_count;
} namco23_frame_t;

/* NULL if there is no memory */
namco23_geometry_t *namco23_geometry_create(const namco23_geometry_memory_t *memory);
void namco23_geometry_free(namco23_geometry_t *g);
void namco23_geometry_reset(namco23_geometry_t *g);

/* Its ports: a word of a command, */
void namco23_geometry_write(namco23_geometry_t *g, UINT16 data);
void namco23_geometry_restart(namco23_geometry_t *g);    /* the next one is the first */
void namco23_geometry_write_setting(namco23_geometry_t *g, UINT16 data);
/* and polygons that come from the CPU as they are to be drawn */
void namco23_geometry_open_direct(namco23_geometry_t *g, UINT16 data);
void namco23_geometry_write_direct(namco23_geometry_t *g, UINT16 data);
void namco23_geometry_write_control(namco23_geometry_t *g, UINT16 data);
/* On a System 22.5: words of commands are for the list of sprites */
void namco23_geometry_sprite_mode(namco23_geometry_t *g, bool on);

/* The fog. @distances: 0x100 in rising order, or NULL for none */
void namco23_geometry_set_fog(namco23_geometry_t *g, const UINT16 *distances);
/* That of a System 22.5: 4 tables of 0x100, and 8 registers */
void namco23_geometry_set_fog_banks(namco23_geometry_t *g, const UINT16 *banks, const UINT16 *registers);

/* The frame is over: what was sent before the last call is to be drawn. It stays until the next one, with the fog
 * that was set before the last call, too.
 * @extension: pixels that are seen at each side of the screen, where windows that reach its sides go on.
 * @skip: nothing is to be drawn. */
namco23_frame_t *namco23_geometry_finish(namco23_geometry_t *g, int extension, bool skip);

/* The number of a sprite's tile, from left to right and then down */
unsigned namco23_geometry_sprite_tile(const namco23_geometry_t *g, const namco23_sprite_t *s, unsigned number);

#define NAMCO23_FRAMES_BLOCK "Namco System 23 C435 Frames"

void namco23_geometry_save_state(const namco23_geometry_t *g, blockfile_t *file);
void namco23_geometry_load_state(namco23_geometry_t *g, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO23GEOMETRY_H */
