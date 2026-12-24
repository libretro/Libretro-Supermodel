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
#ifndef INCLUDED_RHI_FLOAT_H
#define INCLUDED_RHI_FLOAT_H

#include "rhi.h"

/* What a pixel shader reads of the view and of a draw, in rows of four. The
 * meaning of each is told in shaders/hlsl/d3d9.hlsl, registers c0 and c8 on. */
#define RHI_FLOAT_VIEW 8
#define RHI_FLOAT_DRAW 13

void rhi_float_view(float (*c)[4], const rhi_view_t *view, unsigned pass);
void rhi_float_draw(float (*c)[4], const rhi_draw_t *draw, const rhi_view_t *view, unsigned pass);

#endif  /* INCLUDED_RHI_FLOAT_H */
