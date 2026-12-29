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
 * YMOperator.h
 *
 * What the operators of Yamaha's FM chips have in common: a sine whose phase something else can move, and an
 * envelope, all as logarithms. Used by YM2151.c and YM3438.c.
 *
 * How it works is from ymfm. Portions Copyright (c) 2021, Aaron Giles, used under the BSD
 * 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_YMOPERATOR_H
#define INCLUDED_YMOPERATOR_H

#include <boolean.h>
#include <retro_inline.h>

#include "Types.h"

#define YM_SILENT      0x380           /* attenuation */
#define YM_ATTENUATION 0x3FF

enum { YM_ATTACK = 0, YM_DECAY, YM_SUSTAIN, YM_RELEASE };

typedef struct ym_operator
{
   UINT32 phase;                      /* 10 bits of a period, and 10 of a fraction */
   UINT16 attenuation;
   UINT8 envelope;
   UINT8 inverted;
   UINT8 key;                         /* on or off */
   UINT8 key_sources;                 /* what holds it down */
   UINT8 unused[2];
} ym_operator_t;

/* The logarithm of a quarter of a sine */
extern const UINT16 ym_sines[256];
/* 2 to the power of a fraction, without the first bit */
extern const UINT16 ym_powers[256];
/* How much an envelope changes by its rate, in each of eight steps */
extern const UINT32 ym_increments[64];

/* @key: the upper bits of the frequency */
static INLINE INT32 ym_detune(unsigned detune, unsigned key)
{
   static const UINT8 steps[32][4] =
   {
      { 0,  0,  1,  2 }, { 0,  0,  1,  2 }, { 0,  0,  1,  2 }, { 0,  0,  1,  2 },
      { 0,  1,  2,  2 }, { 0,  1,  2,  3 }, { 0,  1,  2,  3 }, { 0,  1,  2,  3 },
      { 0,  1,  2,  4 }, { 0,  1,  3,  4 }, { 0,  1,  3,  4 }, { 0,  1,  3,  5 },
      { 0,  2,  4,  5 }, { 0,  2,  4,  6 }, { 0,  2,  4,  6 }, { 0,  2,  5,  7 },
      { 0,  2,  5,  8 }, { 0,  3,  6,  8 }, { 0,  3,  6,  9 }, { 0,  3,  7, 10 },
      { 0,  4,  8, 11 }, { 0,  4,  8, 12 }, { 0,  4,  9, 13 }, { 0,  5, 10, 14 },
      { 0,  5, 11, 16 }, { 0,  6, 12, 17 }, { 0,  6, 13, 19 }, { 0,  7, 14, 20 },
      { 0,  8, 16, 22 }, { 0,  8, 16, 22 }, { 0,  8, 16, 22 }, { 0,  8, 16, 22 }
   };
   const INT32 step = steps[key][detune & 3];

   return (detune & 4) ? -step : step;
}

static INLINE UINT8 ym_envelope_rate(unsigned rate, unsigned scaling)
{
   if (!rate)
      return 0;
   return (UINT8)(rate + scaling > 63 ? 63 : rate + scaling);
}

/* @rates: by the state of the envelope. @clock: of the envelopes. @ssg: it is one of an SSG. */
static INLINE void ym_clock_envelope(ym_operator_t *op, const UINT8 *rates, UINT32 sustain, UINT32 clock, bool ssg)
{
   unsigned rate, shift;
   UINT32 increment;

   if (op->envelope == YM_ATTACK && !op->attenuation)
      op->envelope = YM_DECAY;
   if (op->envelope == YM_DECAY && op->attenuation >= sustain)
      op->envelope = YM_SUSTAIN;

   rate            = rates[op->envelope];
   shift           = rate >> 2;
   clock         <<= shift;
   if (clock & 0x7FF)
      return;
   increment       = (ym_increments[rate] >> (((clock >> (shift <= 11 ? 11 : shift)) & 7) * 4)) & 15;

   if (op->envelope == YM_ATTACK)
   {
      if (rate < 62)
         op->attenuation = (UINT16)(op->attenuation + ((~(INT32)op->attenuation * (INT32)increment) >> 4));
      return;
   }
   if (!ssg)
      op->attenuation    = (UINT16)(op->attenuation + increment);
   else if (op->attenuation < 0x200)
      op->attenuation    = (UINT16)(op->attenuation + 4 * increment);
   if (op->attenuation > YM_ATTENUATION)
      op->attenuation    = YM_ATTENUATION;
}

/* 14 bits. @level: the attenuation. */
static INLINE INT32 ym_volume(UINT32 phase, UINT32 level)
{
   INT32 value;

   level = (level << 2) + ym_sines[((phase & 0x100) ? ~phase : phase) & 0xFF];
   value = (INT32)(((ym_powers[level & 0xFF] | 0x400u) << 2) >> (level >> 8));
   return (phase & 0x200) ? -value : value;
}

#endif  /* INCLUDED_YMOPERATOR_H */
