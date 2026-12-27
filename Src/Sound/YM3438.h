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
 * YM3438.h
 *
 * Yamaha YM3438 (OPN2C): six channels of FM synthesis with four operators each, two
 * timers, and a DAC in the place of the last channel.
 *
 * How it works is from ymfm. Portions Copyright (c) 2021, Aaron Giles, used under the BSD
 * 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * Whoever has it tells it the time with every access, in ticks of its own choosing.
 */

#ifndef INCLUDED_YM3438_H
#define INCLUDED_YM3438_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define YM3438_CHANNELS  6
#define YM3438_OPERATORS 4
#define YM3438_CLOCKS    144          /* of its clock to a sample */
#define YM3438_NEVER     (~(UINT64)0)

typedef struct ym3438_operator
{
   UINT32 phase;                      /* 10 bits of a period, and 10 of a fraction */
   UINT16 attenuation;
   UINT8 envelope;
   UINT8 inverted;
   UINT8 key;                         /* on or off */
   UINT8 key_sources;                 /* what holds it down */
   UINT8 unused[2];
} ym3438_operator_t;

/* All that changes */
typedef struct ym3438_state
{
   UINT64 busy_end;
   UINT64 timer_end[2];               /* YM3438_NEVER if it is not running */
   UINT32 envelope_clock;
   UINT32 lfo_clock;
   UINT32 since_prepared;
   ym3438_operator_t operators[YM3438_CHANNELS][YM3438_OPERATORS];
   INT16 feedback[YM3438_CHANNELS][3];   /* the last ones of the first operator, oldest first */
   UINT16 address;
   UINT16 dac;
   UINT8 dac_enabled;
   UINT8 lfo_level;
   UINT8 active;                      /* channels that may be heard */
   UINT8 modified;                    /* whether there were writes */
   UINT8 status;
   UINT8 clocks;
   UINT8 timer_running[2];
   UINT8 regs[0x200];
} ym3438_state_t;

/* What its registers make of an operator */
typedef struct ym3438_setting
{
   UINT32 step;                       /* of the phase, unless it is modulated */
   UINT32 frequency;
   INT32 detune;
   UINT32 multiple;
   UINT32 total_level;
   UINT32 sustain;
   UINT8 rates[4];                    /* by the state of the envelope */
   bool modulated;
} ym3438_setting_t;

typedef struct ym3438
{
   ym3438_state_t state;
   ym3438_setting_t settings[YM3438_CHANNELS][YM3438_OPERATORS];
   UINT32 clock_ticks;                /* ticks to one of its clocks */
} ym3438_t;

void ym3438_init(ym3438_t *chip, UINT32 clock_ticks);
void ym3438_reset(ym3438_t *chip);

/* @port: 0 to 3. The samples before @now have been made. */
UINT8 ym3438_read(const ym3438_t *chip, unsigned port, UINT64 now);
void ym3438_write(ym3438_t *chip, unsigned port, UINT8 data, UINT64 now);

/* The next time a timer runs out, and what happens then */
UINT64 ym3438_next_timer(const ym3438_t *chip);
void ym3438_run_timers(ym3438_t *chip, UINT64 now);

/* The sums of what the channels make, each of 9 bits. The chip has them one after the other
 * at its output, so that a sixth of this is what is heard. */
void ym3438_generate(ym3438_t *chip, INT32 *left, INT32 *right, unsigned count);

void ym3438_save_state(const ym3438_t *chip, blockfile_t *file, const char *name);
void ym3438_load_state(ym3438_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_YM3438_H */
