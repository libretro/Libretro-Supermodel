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
 * rhi_float.c
 *
 * The scene's constants for shaders without integers: what rhi_draw_t's bits
 * choose becomes factors. Direct3D 9 and the ARB2 renderer read these.
 */

#include <string.h>

#include "rhi_float.h"

/* The rows that make a component from a texel's nibbles, highest first */
static void float_decode(float (*rows)[4], unsigned format)
{
   unsigned i;

   memset(rows, 0, 5 * sizeof(*rows));
   rows[4][1] = 1.0f;
   if (format == 7)             /* RGBA4 */
   {
      for (i = 0; i < 4; i++)
         rows[i][i] = 1.0f / 15.0f;
   }
   else if (format && format <= 4)      /* L4A4 and A4L4, low or high byte */
   {
      unsigned byte = format >= 3 ? 0 : 2;

      for (i = 0; i < 3; i++)
         rows[i][byte + (format & 1)] = 1.0f / 15.0f;
      rows[3][byte + 1 - (format & 1)] = 1.0f / 15.0f;
   }
   else if (format == 5 || format == 6) /* L8, low or high byte */
   {
      unsigned byte = format == 6 ? 0 : 2;

      for (i = 0; i < 4; i++)
      {
         rows[i][byte]     = 16.0f / 255.0f;
         rows[i][byte + 1] = 1.0f / 255.0f;
      }
      rows[4][0] = 1.0f;
   }
   else if (format >= 8)                /* L4, one of four nibbles; there is nothing past those */
   {
      for (i = 0; i < 4 && format < 12; i++)
         rows[i][11 - format] = 1.0f / 15.0f;
      rows[4][0] = 1.0f;
   }
}

void rhi_float_view(float (*c)[4], const rhi_view_t *view)
{
   memcpy(c[0], view->fog_colour, sizeof(c[0]));
   memcpy(c[1], view->fog_params, sizeof(c[1]));
   c[2][0] = view->spot_ellipse[0];
   c[2][1] = view->spot_ellipse[1];
   c[2][2] = view->spot_ellipse[2] != 0.0f ? 1.0f / view->spot_ellipse[2] : 1e9f;
   c[2][3] = view->spot_ellipse[3] != 0.0f ? 1.0f / view->spot_ellipse[3] : 1e9f;
   c[3][0] = view->spot_range[0];
   c[3][1] = view->spot_range[1] < 0.0f ? -view->spot_range[1] : view->spot_range[1];
   c[3][2] = 1.0f / (1.0f + c[3][1]);
   c[3][3] = view->spot_range[1] != 0.0f ? 1.0f : 0.0f;
   memcpy(c[4], view->spot_colour, sizeof(c[4]));
   c[4][3] = view->spot_colour[3] > 0.0f ? 1.0f : 0.0f;
   memcpy(c[5], view->spot_fog_colour, sizeof(c[5]));
   memcpy(c[6], view->sun_vector, sizeof(c[6]));
   c[7][0] = view->misc[0];
   c[7][1] = view->projection[14];
   c[7][2] = view->spot_range[3] > 0.0f ? 1.0f : 1e9f;
   c[7][3] = view->misc[3];
}

void rhi_float_draw(float (*c)[4], const rhi_draw_t *draw, const rhi_view_t *view)
{
   static const float exponent[4] = { 8.0f, 16.0f, 32.0f, 64.0f };
   static const float factor[4]   = { 1.6f, 1.6f, 2.4f, 3.2f };
   static const float micro[4]    = { 2.0f, 4.0f, 16.0f, 256.0f };
   uint32_t bits  = draw->bits[0];
   bool contour   = (bits & (RHI_BIT_TEXTURED | RHI_BIT_ALPHA_TEST | RHI_BIT_TRANS_EDGE)) == (RHI_BIT_TEXTURED | RHI_BIT_ALPHA_TEST);
   float width    = (float)(draw->bits[2] & 0xFFFFu);
   float height   = (float)(draw->bits[2] >> 16);
   float ambient  = view->misc[0];
   unsigned shine = (bits >> RHI_SHININESS_SHIFT) & 3u;
   unsigned id    = (bits >> RHI_MICRO_ID_SHIFT) & 7u;
   unsigned lod   = (bits >> RHI_MICRO_LOD_SHIFT) & 3u;
   unsigned wrap_u = (bits >> RHI_WRAP_U_SHIFT) & 3u;
   unsigned wrap_v = (bits >> RHI_WRAP_V_SHIFT) & 3u;
   unsigned smallest = (draw->bits[2] & 0xFFFFu) < (draw->bits[2] >> 16) ? (draw->bits[2] & 0xFFFFu) : (draw->bits[2] >> 16);
   int levels;

   memset(c, 0, RHI_FLOAT_DRAW * sizeof(*c));
   c[0][0] = draw->params[2];
   c[0][1] = draw->params[3];
   c[0][2] = (bits & RHI_BIT_SECOND_LAYER) ? 1.0f : 0.0f;
   c[0][3] = (bits & RHI_BIT_LIGHTING) ? 1.0f : 0.0f;
   c[1][0] = (bits & RHI_BIT_FIXED_SHADING) ? 1.0f : 0.0f;
   c[1][1] = (bits & RHI_BIT_SPECULAR) && (bits & RHI_BIT_LIGHTING) ? 1.0f : 0.0f;
   c[1][2] = (bits & RHI_BIT_SMOOTH_SHADING) ? 1.0f : 0.0f;
   c[1][3] = exponent[shine];
   c[2][0] = 1.0f;
   c[2][2] = factor[shine];
   if (view->spot_range[2] > 0.0f && !(bits & RHI_BIT_LIGHTING))
   {
      /* luminous polygons on step 1.5 */
      c[2][0] = (bits & RHI_BIT_FIXED_SHADING) ? 1.0f + ambient : 1.5f;
      c[2][1] = (bits & RHI_BIT_FIXED_SHADING) ? 1.0f : 0.0f;
   }
   if (bits & RHI_BIT_TEXTURED)
   {
      c[3][0] = (bits & RHI_BIT_ALPHA_TEST) ? 1.0f : 0.0f;
      /* a contour is one bit, what passes the test is opaque */
      c[3][1] = contour || !(bits & (RHI_BIT_TEXTURE_ALPHA | RHI_BIT_ALPHA_TEST)) ? 1.0f : 0.0f;
      c[3][2] = (bits & RHI_BIT_INVERTED) ? 1.0f : 0.0f;
      /* the Real3D generates levels down to 2 texels */
      for (levels = -2; smallest; smallest >>= 1)
         levels++;
      c[3][3] = levels > 0 ? (float)levels : 0.0f;
      c[4][0] = (float)(draw->bits[1] & 0xFFFFu);
      c[4][1] = (float)(draw->bits[1] >> 16);
      c[4][2] = width;
      c[4][3] = height;
      c[5][0] = wrap_u == 0 ? 1.0f : 0.0f;
      c[5][1] = wrap_v == 0 ? 1.0f : 0.0f;
      c[5][2] = wrap_u > 1 ? 1.0f : 0.0f;
      c[5][3] = wrap_v > 1 ? 1.0f : 0.0f;
      c[6][0] = (float)((id & 2) * 64);
      c[6][1] = (float)((id & 1) * 128 + (id >= 4 ? 256 : 0));
      c[6][2] = width / 128.0f * micro[lod];
      c[6][3] = height / 128.0f * micro[lod];
      c[7][0] = 0.5f / (float)(1u << lod);
   }
   float_decode(&c[8], (bits >> RHI_FORMAT_SHIFT) & 15u);
   if (bits & RHI_BIT_LAYERED)
      c[12][1] = 1.0f + 1.0f / 512.0f;
   if (contour)
      c[12][2] = 32.0f / 255.0f;
}

void rhi_float_namco(float (*vs)[4], float (*ps)[4], const rhi_view_t *view, uint32_t main_size, bool rows_up)
{
   const float *p     = view->projection;
   const unsigned mix = (unsigned)p[RHI_NAMCO_MIX];

   memset(vs, 0, RHI_FLOAT_NAMCO_VS * sizeof(*vs));
   memset(ps, 0, RHI_FLOAT_NAMCO_PS * sizeof(*ps));
   memcpy(vs[0], p, sizeof(vs[0]));
   vs[1][0] = p[RHI_NAMCO_LOOK] / 2.0f;
   vs[1][1] = p[RHI_NAMCO_LOOK] / (float)RHI_BANK_WIDTH;
   ps[0][0] = view->misc[0];
   ps[0][1] = p[RHI_NAMCO_WIDTH] / 640.0f;
   ps[0][2] = p[RHI_NAMCO_HEIGHT] / 480.0f;
   ps[0][3] = p[RHI_NAMCO_TILE_ROWS];
   ps[1][0] = p[RHI_NAMCO_LEFT];
   ps[1][1] = p[RHI_NAMCO_TOP];
   ps[1][2] = 1.0f / p[RHI_NAMCO_WIDTH];
   ps[1][3] = 1.0f / p[RHI_NAMCO_HEIGHT];
   ps[2][0] = p[RHI_NAMCO_EXTENSION];
   ps[2][1] = (float)RHI_Y(main_size) - 1.0f;
   ps[2][2] = p[RHI_NAMCO_COLUMNS];
   ps[2][3] = rows_up ? 1.0f : 0.0f;
   ps[3][0] = 1.0f / (float)RHI_X(main_size);
   ps[3][1] = 1.0f / (float)RHI_Y(main_size);
   /* is on, by depth, a driver's screen, a bitmap: from bit 2 on */
   ps[4][0] = (float)(mix >> 2 & 1);
   ps[4][1] = (float)(mix >> 3 & 1);
   ps[4][2] = (float)(mix >> 4 & 1);
   ps[4][3] = (float)(mix >> 5 & 1);
}

unsigned rhi_float_namco_shader(uint32_t bits)
{
   return bits & RHI_BIT_SPRITES ? RHI_FLOAT_NAMCO_SPRITES : bits & RHI_BIT_BACKGROUND ? RHI_FLOAT_NAMCO_BACKGROUND
      : RHI_FLOAT_NAMCO_POLYGONS;
}
