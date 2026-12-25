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
 * libretroUI.h
 *
 * What is drawn over the finished frame: textured triangles, by the renderer that
 * there is.
 */

#ifndef INCLUDED_LIBRETROUI_H
#define INCLUDED_LIBRETROUI_H

#include <stdint.h>
#include <retro_common_api.h>

#include "Graphics/RHI/rhi.h"

RETRO_BEGIN_DECLS

/* While there is a context */
void ui_init(void);
void ui_free(void);

/* Gives one of the RHI_UI_* textures its texels, RGBA8 from the top. RHI_UI_WHITE is
 * there from the start. */
void ui_texture(unsigned slot, unsigned width, unsigned height, const uint32_t *texels);

/* With OpenGL into the framebuffer that is bound, @output_height high */
void ui_draw(const rhi_ui_t *ui, unsigned output_height);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROUI_H */
