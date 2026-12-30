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

/* What shaders/hlsl/float_namco22.hlsl reads: its registers from c0 on, for vertices, but for c8, and for pixels */
#define RHI_FLOAT_NAMCO_VS 2
#define RHI_FLOAT_NAMCO_PS 5

/* The shaders are in tables: that of the vertices is RHI_FLOAT_NAMCO_SYSTEM(...) != 0, and those of the pixels
 * begin at this times 4, in the order of the enum */
enum rhi_float_namco
{
   RHI_FLOAT_NAMCO_POLYGONS = 0,
   RHI_FLOAT_NAMCO_SPRITES,
   RHI_FLOAT_NAMCO_BACKGROUND,
   RHI_FLOAT_NAMCO_MIX,
   RHI_FLOAT_NAMCO_SHADERS = 12
};
/* @pages: rhi_config_t.namco22 */
#define RHI_FLOAT_NAMCO_SYSTEM(pages) ((pages) == RHI_NAMCO21_PAGES ? 0u : (pages) == RHI_NAMCO22_PAGES ? 1u : 2u)

/* @rows_up: those of the picture are counted from the bottom */
void rhi_float_namco(float (*vs)[4], float (*ps)[4], const rhi_view_t *view, uint32_t main_size, bool rows_up);
/* Of the pixels, without the system */
unsigned rhi_float_namco_shader(uint32_t bits);

void rhi_float_view(float (*c)[4], const rhi_view_t *view);
void rhi_float_draw(float (*c)[4], const rhi_draw_t *draw, const rhi_view_t *view);

#endif  /* INCLUDED_RHI_FLOAT_H */
