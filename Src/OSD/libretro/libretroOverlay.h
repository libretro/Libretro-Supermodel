/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * libretroOverlay.h
 *
 * The timing overlay: what a frame takes, in the corner of the picture.
 */

#ifndef INCLUDED_LIBRETROOVERLAY_H
#define INCLUDED_LIBRETROOVERLAY_H

#include <stdint.h>
#include <retro_common_api.h>

#include "Model3/Model3.h"

RETRO_BEGIN_DECLS

/* Averages of the core, in percent of the time from one frame to the next, and that
 * time in ticks */
typedef struct core_timings
{
   uint64_t interval;
   float engine;
   float audio;
   float overlay;
   float other;
   float core;
   float present;
   float retro_run;
   float worst;
} core_timings_t;

/* After ui_init() */
void overlay_init(void);

/* The GPU's time is in milliseconds, 0 if it is not known */
void overlay_draw(const frame_timings_t *frame, const core_timings_t *core, float gpu_ms,
      unsigned output_width, unsigned output_height);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROOVERLAY_H */
