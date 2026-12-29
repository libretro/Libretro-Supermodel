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
 * C352.h
 *
 * Namco C352: 32 voices of 8-bit samples, linear or in mu-law, and four outputs of 16
 * bits: left, right, rear left, rear right. A sample takes 288 clocks.
 *
 * Based on original work by R. Belmont and superctr in MAME. Portions Copyright (c)
 * R. Belmont and superctr, used under the BSD 3-Clause License.
 */

#ifndef INCLUDED_C352_H
#define INCLUDED_C352_H

#include <stddef.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define C352_VOICES   32
#define C352_OUTPUTS  4
#define C352_CLOCKS   288

typedef struct c352_voice
{
   UINT32 pos;                      /* in the ROM */
   UINT32 counter;                  /* 16 bits of what is between two samples */
   INT16 sample, last_sample;
   UINT16 reg[8];
   UINT8 volume[C352_OUTPUTS];      /* on its way to that of the registers */
} c352_voice_t;

typedef struct c352
{
   c352_voice_t voices[C352_VOICES];
   UINT16 random;
   UINT16 control;
   INT16 mulaw[256];
   const UINT8 *rom;
   UINT32 rom_size;
   /* For whoever adds front and rear: a voice that is upside down at only one of both, of which the left ones each
    * have a flag, would be gone then. With this the rear left one is as the front left one. */
   bool rear_as_front;
} c352_t;

/* @rom has to stay. Past its end samples are 0. */
void c352_init(c352_t *chip, const UINT8 *rom, UINT32 rom_size);
void c352_reset(c352_t *chip);

/* Registers are of 16 bits, and so are the @reg */
UINT16 c352_read(const c352_t *chip, unsigned reg);
void c352_write(c352_t *chip, unsigned reg, UINT16 data, UINT16 mask);

/* C352_OUTPUTS samples for each of the @frames */
void c352_render(c352_t *chip, INT16 *out, unsigned frames);

/* @name: the block's */
void c352_save_state(const c352_t *chip, blockfile_t *file, const char *name);
void c352_load_state(c352_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_C352_H */
