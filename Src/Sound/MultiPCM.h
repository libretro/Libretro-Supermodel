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
 * MultiPCM.h
 *
 * Sega 315-5560 "MultiPCM", the Yamaha YMW-258-F (GEW8): 28 voices that play samples of 8 or
 * 12 bits from ROM.
 *
 * How it works is from MAME. Portions Copyright (c) Miguel Angel Horna, used under the BSD
 * 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * Not emulated: the bus to an effects processor, which arcade boards have none of.
 */

#ifndef INCLUDED_MULTIPCM_H
#define INCLUDED_MULTIPCM_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MULTIPCM_VOICES 28
#define MULTIPCM_CLOCKS 224           /* of its clock to a sample */
#define MULTIPCM_PAGE   0x80000       /* of its 4 MB of ROM */

typedef struct multipcm_voice
{
   UINT64 position;                   /* in the sample, 24 bits are a fraction */
   UINT64 step;
   UINT32 level;                      /* attenuation, 12 bits are a fraction */
   UINT32 target_level;
   INT32 level_step;
   INT32 previous;                    /* the sample before */
   INT32 envelope;                    /* 10 bits, and 16 of a fraction */
   INT32 attack, decay, sustain, release;   /* what is added or subtracted */
   UINT32 start;                      /* the sample's address, and in samples: */
   UINT32 loop;
   UINT32 end;
   UINT32 vibrato_step;               /* of a period of 2^32 */
   UINT32 tremolo_step;
   UINT32 vibrato_phase;
   UINT32 tremolo_phase;
   UINT8 regs[11];
   UINT8 phase;                       /* of the envelope */
   UINT8 decay_end;
   UINT8 playing;
   UINT8 packed;                      /* 12 bits */
   UINT8 unused;
} multipcm_voice_t;

/* All that changes */
typedef struct multipcm_state
{
   multipcm_voice_t voices[MULTIPCM_VOICES];
   UINT32 voice;                      /* the one written to, MULTIPCM_VOICES for none */
   UINT32 address;
} multipcm_state_t;

typedef struct multipcm
{
   multipcm_state_t state;
   const UINT8 *pages[8];             /* NULL reads as 0 */

   /* Factors, 1 << 30 is 1: */
   UINT32 left[16][128];              /* by the pan and the level */
   UINT32 right[16][128];
   UINT32 volume[1024];               /* of the envelope */
   INT32 attack_steps[64];
   INT32 decay_steps[64];
   INT32 level_down, level_up;
   UINT32 lfo_steps[8];
   UINT32 vibrato[8][256];            /* by its depth and phase */
   UINT32 tremolo[8][256];
} multipcm_t;

/* @clock: its own, in Hz */
void multipcm_init(multipcm_t *chip, UINT32 clock);
void multipcm_reset(multipcm_t *chip);

/* The samples of before have been made. @port: 0 data, 1 voice, 2 register. */
void multipcm_write(multipcm_t *chip, unsigned port, UINT8 data);
void multipcm_set_page(multipcm_t *chip, unsigned page, const UINT8 *rom);

/* Samples of 16 bits, and 12 more below */
void multipcm_generate(multipcm_t *chip, INT32 *left, INT32 *right, unsigned count);

void multipcm_save_state(const multipcm_t *chip, blockfile_t *file, const char *name);
void multipcm_load_state(multipcm_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MULTIPCM_H */
