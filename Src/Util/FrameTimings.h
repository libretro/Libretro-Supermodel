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
 * FrameTimings.h
 */

#ifndef INCLUDED_FRAMETIMINGS_H
#define INCLUDED_FRAMETIMINGS_H

#include "Types.h"

/* What the last frame took, in ticks of the CPU's performance counter. All 0 unless
 * the timing overlay is on. */
typedef struct frame_timings
{
   UINT64 ppc;        /* or the other main CPU, with what runs beside it */
   UINT64 sync;       /* handing the frame to the renderers */
   UINT64 render;
   UINT64 sound;
   UINT64 frame;
} frame_timings_t;

#endif  /* INCLUDED_FRAMETIMINGS_H */
