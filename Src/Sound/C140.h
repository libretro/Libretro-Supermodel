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
 * C140.h
 *
 * Namco C140: 24 voices of samples of 12 bits, or 8 that stand for more, a timer, and two outputs. A
 * sample takes 288 of its clocks. This is it as the Namco System 21 has it, with a ROM of 16 bits.
 *
 * Based on original work by R. Belmont in MAME. Portions Copyright (c) R. Belmont, used under the BSD 3-Clause
 * License.
 */

#ifndef INCLUDED_C140_H
#define INCLUDED_C140_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define C140_VOICES 24

typedef struct c140_voice
{
   INT32 pos;                            /* in the sample */
   INT32 start, end, loop;
   INT32 last, difference;               /* the sample before, and what the next one has more */
   INT32 next;
   UINT16 fraction;                      /* between them */
   UINT8 bank, mode;
   UINT8 key;                            /* it is heard */
   UINT8 unused[3];
} c140_voice_t;

typedef struct c140
{
   /* What a state has comes first */
   c140_voice_t voices[C140_VOICES];
   INT32 timer;                          /* samples until it is over, -1 if it is off */
   UINT8 interrupt;                      /* asked for by the timer */
   UINT8 unused[3];
   UINT8 reg[0x200];

   const UINT16 *rom;
   UINT32 rom_words;
   INT16 expanded[0x100];                /* what the 8 bits stand for */
} c140_t;

/* @rom: words of the host. It has to stay. Past its end samples are 0. */
void c140_init(c140_t *chip, const UINT16 *rom, UINT32 rom_words);
void c140_reset(c140_t *chip);

/* These change @interrupt of it, as rendering does */
UINT8 c140_read(const c140_t *chip, unsigned reg);
void c140_write(c140_t *chip, unsigned reg, UINT8 data);

/* Left and right for each of the @frames, with 12 bits below a step of 16 bits */
void c140_render(c140_t *chip, INT32 *out, unsigned frames);

/* @name: the block's */
void c140_save_state(const c140_t *chip, blockfile_t *file, const char *name);
void c140_load_state(c140_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_C140_H */
