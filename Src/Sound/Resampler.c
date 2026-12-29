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
 * Resampler.c
 *
 * Brings sound of one rate to another: see Resampler.h.
 */

#include <math.h>

#include "Resampler.h"

#define FRACTION 24             /* bits, of the filter */

/*
 * The filter: what a sample between two others is with all that is below half of the lower
 * rate. A row for each place in between that there is, normalized.
 *
 * The numbers are rounded to far less than what they are calculated with, so that it does not
 * matter how well a machine does that.
 */
void resampler_set_rates(resampler_t *r, UINT32 from, UINT32 to)
{
   const double pi     = 3.14159265358979323846;
   const double cutoff = from > to ? (double)to / from : 1.0;
   UINT32 step         = to;
   UINT32 rest         = from;
   unsigned rows, row;
   int i;

   while (rest)
   {
      const UINT32 next = step % rest;
      step = rest;
      rest = next;
   }
   r->from   = from;
   r->to     = to;
   r->step   = step;
   r->phase -= r->phase % step;
   r->between = to / step > r->rows;
   rows      = r->between ? r->rows : to / step;
   for (row = 0; row < rows; row++)
   {
      /* The last one is that of the next sample, if there have to be lines between them */
      const double at = (r->between ? (double)row / (rows - 1) : (double)row * step / to) + (RESAMPLER_TAPS / 2 - 1);
      double sum      = 0.0;
      INT32 rounded;
      double values[RESAMPLER_TAPS];

      for (i = 0; i < RESAMPLER_TAPS; i++)
      {
         const double x      = (i - at) * pi;
         const double angle  = x / (RESAMPLER_TAPS / 2);
         /* Blackman's window, 0 at the ends */
         const double window = 0.42 + 0.5 * cos(angle) + 0.08 * cos(2.0 * angle);

         values[i] = fabs(x) < 1e-9 ? 1.0
            : (fabs(i - at) >= RESAMPLER_TAPS / 2 ? 0.0 : sin(x * cutoff) / (x * cutoff) * window);
         sum      += values[i];
      }
      rounded         = 0;
      for (i = 0; i < RESAMPLER_TAPS; i++)
      {
         r->filter[row][i] = (INT32)floor(values[i] / sum * (1 << FRACTION) + 0.5);
         rounded          += r->filter[row][i];
      }
      /* They have to be 1 together, for silence to be silent */
      r->filter[row][RESAMPLER_TAPS / 2 - 1] += (1 << FRACTION) - rounded;
   }
}

/* The filter for this position */
static const INT32 *filter_of(const resampler_t *r, INT32 *made)
{
   const UINT64 at     = r->between ? ((UINT64)r->phase * (r->rows - 1) << 16) / r->to : 0;
   const INT64 further = (INT64)(at & 0xFFFF);
   const INT32 (*rows)[RESAMPLER_TAPS] = (const INT32 (*)[RESAMPLER_TAPS])r->filter;
   int i;

   if (!r->between)
      return rows[r->phase / r->step];
   rows               += at >> 16;
   for (i = 0; i < RESAMPLER_TAPS; i++)
      made[i]          = rows[0][i] + (INT32)((rows[1][i] - rows[0][i]) * further >> 16);
   return made;
}

void resampler_get(const resampler_t *r, INT32 *out)
{
   INT32 made[RESAMPLER_TAPS];
   const INT32 *filter = filter_of(r, made);
   const INT32 *left   = r->history[0] + r->newest;
   const INT32 *right  = r->history[1] + r->newest;
   INT64 sum[2];
   int i;

   sum[0] = sum[1] = 1 << (FRACTION - 1);
   for (i = 0; i < RESAMPLER_TAPS; i++)
   {
      sum[0] += (INT64)left[i] * filter[i];
      sum[1] += (INT64)right[i] * filter[i];
   }
   out[0] = (INT32)(sum[0] >> FRACTION);
   out[1] = (INT32)(sum[1] >> FRACTION);
}

unsigned resampler_advance(resampler_t *r)
{
   const UINT32 phase = r->phase + r->from;

   r->phase = phase % r->to;
   return phase / r->to;
}

void resampler_put(resampler_t *r, INT32 left, INT32 right)
{
   r->history[0][r->newest] = r->history[0][r->newest + RESAMPLER_TAPS] = left;
   r->history[1][r->newest] = r->history[1][r->newest + RESAMPLER_TAPS] = right;
   r->newest                = (r->newest + 1) % RESAMPLER_TAPS;
}
