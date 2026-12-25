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
 * libretroCrosshair.h
 *
 * Where the light guns point.
 */

#ifndef INCLUDED_LIBRETROCROSSHAIR_H
#define INCLUDED_LIBRETROCROSSHAIR_H

#include <boolean.h>
#include <retro_common_api.h>

#include "Graphics/RHI/rhi.h"
#include "Inputs/Inputs.h"

RETRO_BEGIN_DECLS

/* The style is "vector" or "bmp", which is p1crosshair.bmp and p2crosshair.bmp in the
 * directory. Without those it is "vector" too. Comes after ui_init(). */
void crosshair_init(const char *style, const char *directory);

/* Draws those of the players in the mask, but for guns that point off the screen.
 * The game's area is given in pixels from the top. */
void crosshair_draw(const inputs_t *inputs, uint32_t game_inputs, unsigned players,
      const rhi_rect_t *view, unsigned output_height);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROCROSSHAIR_H */
