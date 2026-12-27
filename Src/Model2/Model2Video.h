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
 * Model2Video.h
 *
 * The 3D of the Sega Model 2: the geometry engine, which walks the display list
 * that the game has made in the buffer RAM, and the rasterizer, which sorts the
 * polygons it gets by their depth.
 *
 * How the hardware works is what MAME found out (R. Belmont, Olivier Galibert,
 * ElSemi, Angelo Salese, Matthew Daniels), with the corrections of Supermodel's
 * port of it. Portions Copyright (c) R. Belmont, Olivier Galibert, ElSemi,
 * Angelo Salese and Matthew Daniels, used under the BSD 3-Clause License: see
 * Docs/THIRD_PARTY_NOTICES.txt.
 *
 * The geometry engine is a DSP. Its program is in a ROM that has not been read
 * out, except on the 2B and 2C, where games upload it. What it does is imitated
 * here. model2_video_push() is for its output if the program is run instead.
 */

#ifndef INCLUDED_MODEL2VIDEO_H
#define INCLUDED_MODEL2VIDEO_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODEL2_WIDTH        496
#define MODEL2_HEIGHT       384

#define MODEL2_BUFFER_WORDS 0x8000    /* of the buffer RAM */
#define MODEL2_SHEET_WORDS  0x80000   /* of 32 bits, in each of the two of textures */
#define MODEL2_LOGS         128

/* What of the memory of the board is looked at. All has to stay there. */
typedef struct model2_memory
{
   const UINT32 *buffer_ram;
   const UINT16 *palette_ram;         /* 0x2000 words */
   const UINT16 *colour_tables;       /* 0x6000: for red, green and blue */
   const UINT8  *luma_ram;            /* 0x8000 bytes */
   const UINT32 *sheets[2];
   const UINT8  *gamma;               /* of 256 */
   const UINT32 *polygon_rom;
   const UINT16 *texture_rom;         /* coordinates and headers, not texels */
   UINT32 polygon_rom_mask;           /* the ROMs have a power of 2 of words, less 1 */
   UINT32 texture_rom_mask;
} model2_memory_t;

enum model2_features
{
   MODEL2_INDEXED_LIGHTS = 1,         /* 2B and 2C: materials are numbered, not addressed */
   MODEL2_MESHES         = 2,         /* the engine has commands for environment maps */
   MODEL2_TWO_MATRICES   = 4          /* and for objects with vertices in either of two spaces */
};

/* A vertex for the GPU. The corners of a polygon differ in the first five only. */
typedef struct model2_vertex
{
   float x, y, w;                     /* pixels once divided by w, which is the distance; y down */
   float u, v;                        /* texels */
   float clip[4];                     /* the viewport: left, top, right, bottom, all inside */
   UINT32 header01;                   /* the texture header, */
   UINT32 header23;                   /* the lower halves first */
   UINT32 luma_lod;                   /* luma: 0-7, LOD: 16-31, with a sign */
} model2_vertex_t;

typedef struct model2_video model2_video_t;

/* NULL if there is no memory */
model2_video_t *model2_video_new(const model2_memory_t *memory, unsigned features);
void model2_video_free(model2_video_t *video);
void model2_video_reset(model2_video_t *video);

/* A frame begins: goes through the display list at an address of the buffer RAM */
void model2_video_parse(model2_video_t *video, UINT32 address);

/* The same from the output of the geometry engine's program */
void model2_video_begin(model2_video_t *video);
void model2_video_push(model2_video_t *video, UINT32 data);

/* Registers */
void model2_video_set_hsync(model2_video_t *video, UINT16 data);
void model2_video_set_vsync(model2_video_t *video, UINT16 data);
void model2_video_set_z_clip(model2_video_t *video, UINT8 data);
unsigned model2_video_num_polygons(const model2_video_t *video);

/* Where the tilemaps and the frame buffer are to it */
void model2_video_get_offset(const model2_video_t *video, int *x, int *y);

/* Lets viewports at the left and right side of the screen reach that many pixels
 * beyond it */
void model2_video_set_extension(model2_video_t *video, int pixels);

/* Whether model2_video_draw() has quads as Model2Quad.h tells, or as if they were flat */
void model2_video_set_quads(model2_video_t *video, bool on);

/* Draws the polygons over a picture of MODEL2_WIDTH by MODEL2_HEIGHT pixels of
 * 8 bits a colour, red in the lowest and 0xFF in the upper ones. @pitch: pixels from row to row. */
void model2_video_draw(model2_video_t *video, UINT32 *picture, unsigned pitch);

/* The polygons from back to front, four vertices each: a triangle has the last one
 * twice. Gives their number. *@changed: whether they are others than the last time. */
unsigned model2_video_build(model2_video_t *video, const model2_vertex_t **vertices, bool *changed);

/* What the pixels are calculated with: the 64 colours of one of 1024, from dark to
 * bright, and the logarithm to the base 2 of 1 + @number / 128, times 256 */
void model2_video_colours(const model2_video_t *video, unsigned number, UINT32 *colours);
UINT8 model2_video_log(unsigned number);

void model2_video_save_state(model2_video_t *video, blockfile_t *file);
void model2_video_load_state(model2_video_t *video, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2VIDEO_H */
