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
 * YM2151.h
 *
 * Yamaha YM2151 (OPM): eight channels of FM synthesis with four operators each, noise, an LFO and two timers.
 *
 * How it works is from ymfm. Portions Copyright (c) 2021, Aaron Giles, used under the BSD 3-Clause License: see
 * Docs/THIRD_PARTY_NOTICES.txt.
 *
 * Whoever has it tells it the time with every access, in its own clocks.
 */

#ifndef INCLUDED_YM2151_H
#define INCLUDED_YM2151_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"
#include "YMOperator.h"

#ifdef __cplusplus
extern "C" {
#endif

#define YM2151_CHANNELS  8
#define YM2151_OPERATORS 4
#define YM2151_CLOCKS    64           /* to a sample */

/* All that changes */
typedef struct ym2151_state
{
   UINT64 busy_end;
   UINT64 timer_end[2];               /* all ones if it is not running */
   UINT32 envelope_clock;
   UINT32 lfo_clock;
   UINT32 lfo_level;                  /* what it takes off the volume */
   UINT32 noise;                      /* a shift register of 17 bits from 8 on, and what has left it below */
   UINT32 since_prepared;
   ym_operator_t operators[YM2151_CHANNELS][YM2151_OPERATORS];
   INT16 feedback[YM2151_CHANNELS][3];   /* the last ones of the first operator, oldest first */
   UINT8 lfo_noise[0x100];            /* the last wave of the LFO */
   UINT8 regs[0x100];
   UINT8 timer_running[2];
   UINT8 noise_clock;
   UINT8 noise_out;
   UINT8 address;
   UINT8 active;                      /* channels that may be heard */
   UINT8 modified;                    /* whether there were writes */
   UINT8 status;
   UINT8 clocks;
   UINT8 unused[7];
} ym2151_state_t;

/* What its registers make of an operator */
typedef struct ym2151_setting
{
   UINT32 step;                       /* of the phase, unless it is modulated */
   UINT32 note;                       /* octave, key and a fraction of 6 bits */
   INT32 detune, detune_more;
   UINT32 multiple;
   UINT32 total_level;
   UINT32 sustain;
   UINT8 rates[4];                    /* by the state of the envelope */
   bool modulated;
   bool tremolo;
} ym2151_setting_t;

typedef struct ym2151
{
   ym2151_state_t state;
   ym2151_setting_t settings[YM2151_CHANNELS][YM2151_OPERATORS];
} ym2151_t;

void ym2151_init(ym2151_t *chip);
void ym2151_reset(ym2151_t *chip);

/* @port: 0 or 1. The samples before @now have been made. */
UINT8 ym2151_read(const ym2151_t *chip, unsigned port, UINT64 now);
void ym2151_write(ym2151_t *chip, unsigned port, UINT8 data, UINT64 now);

/* What happens when a timer runs out, for those that do up to @now */
void ym2151_run_timers(ym2151_t *chip, UINT64 now);

/* Samples of 16 bits, left and right, as the YM3012 that comes after it has them: 10 bits and an exponent */
void ym2151_generate(ym2151_t *chip, INT16 *out, unsigned count);

void ym2151_save_state(const ym2151_t *chip, blockfile_t *file, const char *name);
void ym2151_load_state(ym2151_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_YM2151_H */
