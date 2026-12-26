/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2012 Bart Trzynadlowski, Nik Henson 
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
 * TileGen.h
 *
 * The tile generator: the Model 3's 2D layers, a variant of the System 24's.
 * Four layers in two pairs, drawn a line at a time into two surfaces, one
 * below the 3D graphics and one above them.
 */

#ifndef INCLUDED_TILEGEN_H
#define INCLUDED_TILEGEN_H

#include <boolean.h>

#include "BlockFile.h"
#include "IRQ.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The 2D is two pixels to the left of the 3D and above it: that many more columns and lines
 * than the 496 by 384 of the display are seen on the other side. Games have them. */
#define TILEGEN_WIDTH   512   /* the pitch, */
#define TILEGEN_SHOWN   498   /* and what is shown of it */
#define TILEGEN_HEIGHT  386

/* A surface the layers are drawn to, ABGR with the alpha 0 or 255 */
typedef struct tilegen_buffer
{
   UINT32 data[TILEGEN_WIDTH * TILEGEN_HEIGHT];
   bool used;        /* has visible pixels. If not, it is all zero and does not have to be uploaded or drawn. */
   UINT32 version;   /* another one if there is something else in it than before, and never 0 */
   UINT32 base;      /* the version it only differs from in these rows, or 0 */
   int first_row, num_rows;
} tilegen_buffer_t;

/*
 * What the pixels of a line come from. If all of it is as it was for the last frame, so are
 * the pixels, and the line does not have to be drawn. Memory that is written to with what it
 * has already does not count as changed, nor do names that are cleared and written again
 * before a line is drawn with them. The colours are looked after apart from this.
 */
typedef struct tilegen_source
{
   UINT32 patterns;                 /* the version of all patterns, */
   UINT32 names[4];                 /* and of each layer's row of names */
   UINT32 scroll[4];                /* line scrolling */
   UINT32 mask;
   UINT32 regs[7];                  /* 0x20, 0x40, 0x44, 0x60 to 0x6C */
} tilegen_source_t;

typedef struct tilegen_line
{
   tilegen_source_t source;
   UINT32 uses[4];                  /* a bit for each 256 colours that it may have any of, */
   UINT32 colours;                  /* and the version of all colours when those were current */
   UINT32 tables;                   /* the version of what is not for patterns, if some of it was taken for one */
   bool reads_tables;
   bool known;                      /* the above is all there is to it */
   UINT32 pixels[2];                /* a number for what each surface has in this row, whatever it is
                                     * made from: 0 if there is nothing to see, which is all zero */
} tilegen_line_t;

/* A colour offset register, and what it makes of each 5-bit component: the
 * 8-bit one at its position in the output colour */
typedef struct tilegen_colour_offset
{
   INT32 r, g, b;
   UINT32 table_r[32];
   UINT32 table_g[32];
   UINT32 table_b[32];
} tilegen_colour_offset_t;

typedef struct tilegen
{
   irq_t  *irq;                     /* IRQ controller the tile generator is attached to */
   UINT8  *vram;                    /* 1.125 MB: 1 MB of VRAM and the palette after it */
   UINT32 *pal[2];                  /* decoded palettes: 0 for layers 0 and 1, 1 for layers 2 and 3 */
   tilegen_buffer_t *draw[2];       /* drawn to: 0 below the 3D graphics, 1 above */
   tilegen_buffer_t *shown[2];      /* the last finished ones, for the renderer, which may be in another thread */
   tilegen_colour_offset_t colour_offset[2];
   UINT32 regs[64];
   /* A changed colour offset changes a whole palette. Its colours are only made again when
    * they are drawn with: those of 16 or 256 are current if they have the palette's version. */
   UINT32 pal_version[2];
   UINT32 pal16_version[2][0x8000 / 16];
   UINT32 pal256_version[2][0x8000 / 256];

   UINT32 patterns_version;
   UINT32 colours_version;          /* of all colours, */
   UINT32 colours_changed[0x8000 / 256];  /* and what it was when one of these 256 changed last */
   UINT32 names_version[4][64];     /* of each row as it was when it was looked at last, */
   UINT32 names_seen[4][64][32];    /* what it was then, */
   bool   names_written[4][64];     /* and whether it has been written to since */
   UINT32 tables_version;           /* all that is not for patterns */
   /* Of the surfaces drawn to and of those shown. The former still have the frame before the one
    * shown, and rows that are the same stay as they are. */
   tilegen_line_t *lines;
   tilegen_line_t *shown_lines;
   UINT32 last_pixels;              /* the last number given to a row */
   int    next_line;                /* the lines before this one are done */
   bool   in_order;                 /* they have been, one after the other */
   bool   unchanged;                /* and are all as shown: nothing has been drawn */
   bool   reads_tables;             /* a pattern of the line was in the tables */
   UINT32 uses[4];                  /* the colours of the line */
} tilegen_t;

/* False if there is no memory */
bool   tilegen_init(tilegen_t *tilegen, irq_t *irq);
void   tilegen_free(tilegen_t *tilegen);
void   tilegen_reset(tilegen_t *tilegen);

void   tilegen_save_state(tilegen_t *tilegen, blockfile_t *file);
void   tilegen_load_state(tilegen_t *tilegen, blockfile_t *file);
/* The frame that is shown, in a block of its own: for when it is still to be rendered.
 * Without that block it is made of what the memory has. */
#define TILEGEN_FRAME_BLOCK "Tile Generator Picture"
void   tilegen_save_frame(const tilegen_t *tilegen, blockfile_t *file);
void   tilegen_load_frame(tilegen_t *tilegen, blockfile_t *file);
/* Draws all lines from the memory as it is and shows them */
void   tilegen_redraw_frame(tilegen_t *tilegen);

/* Start of the vertical blank: a new frame is drawn from here on */
void   tilegen_begin_vblank(tilegen_t *tilegen);
/* A line, 0 to 385, of every layer that is on */
void   tilegen_draw_line(tilegen_t *tilegen, int line);
/* The frame is drawn: its surfaces become the ones shown, if they are any different */
void   tilegen_sync_snapshots(tilegen_t *tilegen);

/* VRAM, with addresses from its start. Data is as the little endian host has it. */
#define tilegen_read_ram8(tilegen, addr)   ((tilegen)->vram[addr])
#define tilegen_read_ram16(tilegen, addr)  (*(const UINT16 *)&(tilegen)->vram[addr])
#define tilegen_read_ram32(tilegen, addr)  (*(const UINT32 *)&(tilegen)->vram[addr])
void   tilegen_write_ram8(tilegen_t *tilegen, unsigned addr, UINT8 data);
void   tilegen_write_ram16(tilegen_t *tilegen, unsigned addr, UINT16 data);
void   tilegen_write_ram32(tilegen_t *tilegen, unsigned addr, UINT32 data);

#define tilegen_read_register(tilegen, reg) ((tilegen)->regs[((reg) & 0xFF) / 4])
void   tilegen_write_register(tilegen_t *tilegen, unsigned reg, UINT32 data);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_TILEGEN_H */
