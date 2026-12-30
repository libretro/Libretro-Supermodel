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
 * Namco22RenderCore.h
 *
 * What Namco22Render.c, Namco21/Namco21Render.c and Namco23/Namco23Render.c have in common: a GPU's picture of the
 * Namco Systems.
 */

#ifndef INCLUDED_NAMCO22RENDERCORE_H
#define INCLUDED_NAMCO22RENDERCORE_H

#include <boolean.h>

#include "Graphics/RHI/rhi.h"
#include "Graphics/Render3D.h"
#include "Namco22RenderGL.h"
#include "Types.h"

/* The System 21 is less wide, and what it has in the place of the text takes less rows */
#define SCREEN_WIDTH    640
#define SCREEN_21_WIDTH 496
#define SCREEN_HEIGHT   480
#define SCREEN_PIXELS   (SCREEN_WIDTH * SCREEN_HEIGHT)
#define SCREEN_ROWS     (SCREEN_PIXELS / RHI_BANK_WIDTH)
#define NO_TEXT         0xFFFF

/* Where all is: see namco22_bank.inc */
#define PAGE_FRAME      0
#define PAGE_TILES      1
#define PAGE_TEXELS     2
#define ROW_SPRITES     150
#define ROW_NUMBERS     300
#define ROW_PENS        450
#define ROW_TABLES      482
#define ROW_LOOKS       486
#define ROW_STENCIL     645
#define ROW_TURNS       709
#define PLACES          8
#define TABLES          (2 * 256 * 6 + 3 * 256 + 16 + 2 + PLACES)

/* Bits of a vertex, as in namco22.frag */
#define IS_TEXTURED     1
#define IS_SHADED       2
#define IS_SUPER        4
#define IS_CUT          8
#define IS_SPRITE       16
#define IS_BACKGROUND   32
#define IS_LIT          64
#define IS_OVER_TEXT    128
#define IS_RIGHT        0x80         /* above the pen */
/* and of what is with its texture */
#define KIND_BANK_4     0x10000
#define KIND_SYSTEM_23  0x20000
#define KIND_STENCIL    0x40000
#define KIND_HALF       0x80000
#define KIND_SYSTEM_21  0x100000     /* the distance is below that */
/* What place 6 says, as in namco22_mix.frag */
#define MIX_IS_UP       1
#define MIX_SYSTEM_21   2
#define MIX_IS_ON       4
#define MIX_BY_DEPTH    8
#define MIX_DRIVER      16
#define MIX_BITMAP      32

#define CORNERS         24           /* that a polygon can have */
#define MOST_PARTS      (2 * CORNERS)
#define MOST_VERTICES   (6 * MOST_PARTS)

/* What can be drawn at once */
enum
{
   PART_POLYGONS = 0,
   PART_TRANSLUCENT,
   PART_SPRITES,
   PART_TRANSLUCENT_SPRITES,
   PARTS
};

typedef struct tables
{
   UINT16 text[2][256][6];
   UINT16 gamma[3][256];
   UINT16 light[16];
   UINT16 background[2];
   UINT16 place[PLACES];
   UINT16 unused[2 * RHI_BANK_WIDTH - TABLES];
} tables_t;

struct namco22_render;

typedef struct namco22_render_system
{
   const char *name;
   int width;                        /* of the screen */
   unsigned pages;
   unsigned looks, look_words;       /* how many there can be of them, and what one takes */
   bool one_depth;                   /* what is over the text is still behind polygons that are nearer */
   bool nudges;                      /* polygons end in the middle of rows a lot, as those cut at a window do */
   void (*send_memory)(struct namco22_render *r);
   /* All but the vertices. Returns how many of them there are mostly less than, and sets look_count. */
   unsigned (*send_frame)(struct namco22_render *r);
   void (*put)(struct namco22_render *r, bool over_text, unsigned part);
} namco22_render_system_t;

typedef struct namco22_render
{
   const rhi_backend_t *rhi;         /* NULL for OpenGL */
   namco22_gl_t gl;
   const namco22_render_system_t *system;
   const void *scene;                /* what that has to draw */
   bool wide_screen;
   bool memory_sent;
   unsigned target;
   int extension;                    /* pixels of the board that are seen at each side of its own */
   rhi_rect_t viewport;              /* y up */
   int left, top, width, height;     /* the screen in it, y down */
   unsigned last_row;
   unsigned first[2][PARTS];         /* vertices, by whether they are over the text */
   unsigned count[2][PARTS];
   unsigned background;              /* the first of its vertices, the last ones of the first polygons */
   rhi_vertex_t *vertices, *next, *end;
   bool full;
   UINT16 *sent_text;                /* what the GPU has */
   UINT16 *looks;
   unsigned look_count;
   tables_t tables;
} namco22_render_t;

/* What the vertices of one have in common */
typedef struct common
{
   float depth, kind, look;
   UINT8 bits, fog;
   UINT32 pen;
} common_t;

/* On the screen: 1/z, and u, v and brightness over z. From those what is times 1/z in @base is taken off. */
typedef struct render_corner
{
   float x, y;
   float values[4];
} render_corner_t;

void namco22_render_upload(namco22_render_t *r, unsigned page, unsigned row, unsigned count, const void *data);
/* In parts, as it has to go through a buffer */
void namco22_render_upload_all(namco22_render_t *r, unsigned page, unsigned row, unsigned count, const void *data);
/* The rows of the screen, up to a whole one of the memory */
void namco22_render_send_text(namco22_render_t *r, const UINT16 *text);
/* With the places. @mix: MIX_... of a System 21, else 0. */
void namco22_render_send_tables(namco22_render_t *r, unsigned mix);

/* False if there is no room for so many vertices */
bool namco22_render_has_room(namco22_render_t *r, int count);
void namco22_render_set_look(UINT16 *to, UINT32 fog, UINT32 fade, UINT32 fade_factor, UINT32 factors, UINT32 alpha, UINT32 only);
/* There has to be room for MOST_VERTICES, */
void namco22_render_put_polygon(namco22_render_t *r, const common_t *c, const render_corner_t *corners, int count, const float *base);
/* or for 6. */
void namco22_render_put_rectangle(namco22_render_t *r, const common_t *c, int left, int top, int right, int bottom);
/* It is behind all, and so it is the last of the polygons that are drawn */
void namco22_render_put_background(namco22_render_t *r, unsigned bits);

/* Its interface. @rhi: NULL for OpenGL, whose context has to be current. Only the callbacks of @render that have to
 * do with the display and its object are set. False if the GPU can't do it. */
bool namco22_render_create_for(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen, const namco22_render_system_t *system);
/* @scene: has to stay */
void namco22_render_attach_scene(namco22_render_t *r, const void *scene);
void namco22_render_draw_scene(namco22_render_t *r);

#endif  /* INCLUDED_NAMCO22RENDERCORE_H */
