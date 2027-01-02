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
 * System32Video.h
 *
 * The picture of the Sega System 32: four tilemaps, of which two are zoomed and two have a scroll for each line, a
 * layer of text, one of plain pixels, sprites that are drawn into a frame buffer of their own, and a mixer that can
 * blend two of them.
 *
 * How it works is what MAME found out (Aaron Giles), with the corrections of Supermodel's port of it. Portions Copyright
 * (c) Aaron Giles, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_SYSTEM32VIDEO_H
#define INCLUDED_SYSTEM32VIDEO_H

#include <stddef.h>

#include <boolean.h>

#include "BlockFile.h"
#include "OSD/libretro/board_bands.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYSTEM32_WIDTH        320
#define SYSTEM32_MAX_WIDTH    416
#define SYSTEM32_HEIGHT       224
#define SYSTEM32_MAX_SCALE    8

/* Pictures of sprites that are kept: the two in use, and those of states that may come back */
#define SYSTEM32_FINE_SLOTS   4

#define SYSTEM32_VIDEO_WORDS  0x10000
#define SYSTEM32_SPRITE_WORDS 0x10000
#define SYSTEM32_COLOURS      0x4000
#define SYSTEM32_MIXER_WORDS  0x40
#define SYSTEM32_TILE_ROM     0x400000
#define SYSTEM32_SPRITE_ROM   0x1000000

/* What the board has for it. It has to stay. Words are in the order of the host. */
typedef struct system32_video_memory
{
   const UINT16 *video_ram;
   const UINT16 *sprite_ram;
   const UINT16 *palette[2];             /* 15 bits, red lowest */
   const UINT16 *mixer[2];
   const UINT8 *tiles;                   /* a pen for each pixel, 256 of them to a tile. See system32_video_unpack(). */
   const UINT32 *sprites;                /* the first pixel highest */
   UINT32 tile_mask;                     /* of their numbers */
   UINT32 sprite_banks;                  /* of 4 MB */
   bool multi32;                         /* there are two screens */
} system32_video_memory_t;

struct system32_fine_job;

/* The lines that the mixer needs, one of each layer */
typedef struct system32_lines
{
   UINT16 layers[8][SYSTEM32_MAX_WIDTH];
   UINT32 empty;                         /* a bit for each layer with nothing in its line */
   UINT16 *fine[2];                      /* of the tilemaps that are zoomed, at the scale */
   UINT32 *values;                       /* a row of a sprite, there as well, */
   UINT32 *picture;                      /* and one of the picture, if that is slow to read */
   UINT32 *cover;                        /* and which pixels of a band have one */
} system32_lines_t;

/* The columns of a line, of the board, outside of which there are no sprites */
typedef struct system32_extent
{
   INT16 from, to;
} system32_extent_t;

enum { SYSTEM32_LIST_DONE = 0, SYSTEM32_LIST_WAITS, SYSTEM32_LIST_DRAWS };

typedef struct system32_video
{
   system32_video_memory_t memory;

   /* What a state has: */
   struct
   {
      INT32 clip_in[4], clip_out[4];     /* left, right, top, bottom */
      INT32 x, y;                        /* what is added to where sprites are */
      INT32 budget;                      /* pixels until the line is over, if it draws after a wait */
      UINT32 list;                       /* whether it waits, or draws after that */
      UINT32 entry, entries;
      INT32 delay;                       /* frames until sprites are drawn again */
      UINT8 front;                       /* the buffer that is shown */
      UINT8 control[8];                  /* registers of the sprites, as written */
      UINT8 latched[8];                  /* and as they are since the buffers were swapped */
      UINT8 unused[7];
   } state;
   /* and these, for each screen and each of its two buffers */
   UINT16 (*pixels[2])[SYSTEM32_HEIGHT][SYSTEM32_MAX_WIDTH];
   UINT8 (*blended[2])[SYSTEM32_HEIGHT][SYSTEM32_MAX_WIDTH];      /* the sprite there lets a layer below through */
   UINT8 *buffers;

   system32_lines_t lines[BOARD_BANDS_THREADS];    /* the first ones without a scale */

   /* With a scale above 1 the sprites are also drawn at that many times the size, where all of their own pixels are. This
    * is no part of the state: what the board has is always drawn as well, and a state that comes back finds the pictures
    * that belong to its own, or makes them out of those. */
   int scale;
   UINT32 *fine;                         /* a pixel, and 16 whether it is blended */
   UINT32 *fine_slots[2][SYSTEM32_FINE_SLOTS];
   UINT32 colours[3][SYSTEM32_COLOURS];  /* of the picture that is drawn: see show_palette() */
   const UINT32 *shown[3];
   bool is_slow_to_read;                 /* the memory that it is drawn to, which then is only written */
   system32_extent_t extents[2][SYSTEM32_FINE_SLOTS][SYSTEM32_HEIGHT];
   UINT64 fine_hashes[SYSTEM32_FINE_SLOTS];
   UINT32 fine_ages[SYSTEM32_FINE_SLOTS];
   UINT32 fine_age;
   UINT8 fine_from[SYSTEM32_FINE_SLOTS]; /* the buffer that it was the picture of then: both can look the same to the board */
   bool fine_kept[SYSTEM32_FINE_SLOTS];  /* a state has it, and this is the hash of the board's */
   UINT8 fine_of[2];                     /* the slot of each buffer */
   struct system32_fine_job *jobs;       /* sprites that wait to be drawn */
   int job_count;
   board_bands_t *bands;                 /* other threads that help with these, or NULL */
} system32_video_t;

/* False if there is no memory */
bool system32_video_init(system32_video_t *v, const system32_video_memory_t *memory);
void system32_video_free(system32_video_t *v);
void system32_video_reset(system32_video_t *v);

/* How many times as large the picture is in both directions, 1 to SYSTEM32_MAX_SCALE. False if there is no memory for it: it
 * is 1 then. */
bool system32_video_set_scale(system32_video_t *v, int scale);

/* A ROM of tiles as they are wanted: @to has two bytes for each of its */
void system32_video_unpack(UINT8 *to, const UINT8 *rom, size_t size);

/* The registers of the sprites */
UINT8 system32_video_read_control(const system32_video_t *v, unsigned reg);
void system32_video_write_control(system32_video_t *v, unsigned reg, UINT8 data);

/* Once a frame, a moment after the vertical blank: what the registers ask for */
void system32_video_run_sprites(system32_video_t *v);
/* Each line: a list that waits goes on if it was changed */
void system32_video_poll_sprites(system32_video_t *v);

/* As the registers have it */
unsigned system32_video_width(const system32_video_t *v);
/* Draws a screen of 0xXXRRGGBB. @width: of the picture, without the scale. @bank: of the tiles, from outside. */
void system32_video_draw(system32_video_t *v, int screen, UINT32 *picture, size_t pitch, unsigned width, bool is_on,
      UINT8 bank);

/* @name: the block's */
void system32_video_save_state(system32_video_t *v, blockfile_t *file, const char *name);
void system32_video_load_state(system32_video_t *v, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_SYSTEM32VIDEO_H */
