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
 * Resampler.h
 *
 * Brings stereo sound of one rate to another. That is only for boards whose chips have
 * different rates: the frontend gets one, and does the rest itself.
 *
 * It is all in integers, for the same result on all machines. Samples have whatever scale,
 * below 2^30.
 *
 * The position between two samples is counted in fractions of @to, so that streams of any
 * rate play at their speed, and exactly. If there are more such positions than rows in the filter, it
 * has as many of them as there are, and between these is a line.
 */

#ifndef INCLUDED_RESAMPLER_H
#define INCLUDED_RESAMPLER_H

#include <boolean.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A sample is made of this many, half of them before it */
#define RESAMPLER_TAPS 32

typedef struct resampler
{
   UINT32 from, to;
   UINT32 step;                 /* of the phase from one row of the filter to the next */
   INT32 (*filter)[RESAMPLER_TAPS];
   unsigned rows;               /* that there is room for */
   bool between;                /* it has not a row for each position */

   /* What changes: the last samples of each channel, twice, where the oldest is, and where
    * the output is between the two in the middle (in 1 / @to) */
   INT32 history[2][2 * RESAMPLER_TAPS];
   int newest;
   UINT32 phase;
} resampler_t;

/* Makes the filter, for which @to / (the greatest common divisor of both) rows are best */
void resampler_set_rates(resampler_t *r, UINT32 from, UINT32 to);

/* The next sample of the output. Then as many of the input have to be put in as
 * resampler_advance() says. */
void resampler_get(const resampler_t *r, INT32 *out);
unsigned resampler_advance(resampler_t *r);
void resampler_put(resampler_t *r, INT32 left, INT32 right);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_RESAMPLER_H */
