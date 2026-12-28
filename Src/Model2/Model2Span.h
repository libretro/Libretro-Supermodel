/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 ** FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 ** details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * Model2Span.h
 *
 * The tiles of a line, for Model2Tilemap.c. It has defined:
 *
 *    SPAN(name)                            the name of a function
 *    SPAN_TARGET                           what goes before one
 *    SPAN_OPAQUE(out, pixels, colours)     8 pixels of 4 bits, the first one in the upper ones
 *    SPAN_PIXELS(out, pixels, colours)     the same, where they are not 0
 */

/* The pixels @x to @end of a line. Gives whether all of the tiles are empty, with one background. */
SPAN_TARGET static bool SPAN(draw_span)(const layer_t *layer, int x, int end)
{
   const UINT16 *char_ram = layer->tilemap->char_ram;
   const UINT32 *palette  = layer->tilemap->palette;
   const UINT16 *tiles    = layer->tiles;
   const UINT32 tile_mask = layer->tilemap->tile_mask;
   const UINT32 row       = layer->row;
   const bool opaque      = layer->opaque;
   const bool split       = layer->split;
   UINT32 *behind         = layer->behind;
   UINT32 *in_front       = layer->front;
   UINT32 column          = ((UINT32)x + layer->scroll) & 511;
   const UINT32 first     = tiles[column >> 3];
   UINT64 patterns        = 0;
   UINT64 groups          = 0;
   UINT32 used            = 0;

   while (x < end)
   {
      const UINT32 tile     = tiles[column >> 3];
      const UINT32 address  = ((tile & tile_mask) * 16 + row) & (MODEL2_CHAR_RAM_WORDS - 1);
      const UINT32 *colours = &palette[((tile >> 7) & 0xFF) * 16];
      const bool front      = (tile & 0x8000) != 0;
      UINT32 pixels         = ((UINT32)char_ram[address] << 16) | char_ram[address + 1];
      int count             = 8 - (int)(column & 7);

      patterns             |= (UINT64)1 << (address >> 12);
      groups               |= (UINT64)1 << ((tile >> 9) & 63);
      /* Colour 0 only shows of a tile that is opaque */
      used                 |= pixels | (opaque ? (tile ^ first) & 0x7F80 : 0);
      pixels              <<= (column & 7) * 4;
      if (count > end - x)
         count              = end - x;
      if (opaque && (!front || !split))
      {
         if (count == 8)
            SPAN_OPAQUE(&behind[x], pixels, colours);
         else
            draw_opaque(&behind[x], pixels, colours, count);
      }
      if (pixels && (front || !opaque))
      {
         UINT32 *out        = front ? in_front : behind;

         if (count == 8)
            SPAN_PIXELS(&out[x], pixels, colours);
         else
            draw_pixels(&out[x], pixels, colours, count);
      }
      x                    += count;
      column                = (column + (UINT32)count) & 511;
   }
   layer->patterns[0]      |= (UINT32)patterns;
   layer->patterns[1]      |= (UINT32)(patterns >> 32);
   layer->colours[0]       |= (UINT32)groups;
   layer->colours[1]       |= (UINT32)(groups >> 32);
   return !used;
}
