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
 * BMPFile.c
 *
 * Writes pictures as BMP files.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Util/BMPFile.h"
#include "OSD/Logger.h"

#define HEADER_SIZE 122   /* the file's header and a BITMAPV4HEADER */

static void put16(uint8_t *dest, unsigned value)
{
   dest[0] = (uint8_t)value;
   dest[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *dest, uint32_t value)
{
   put16(dest, value & 0xFFFF);
   put16(dest + 2, value >> 16);
}

/* 4 and 5 bits as 8 */
#define EXPAND4(x) ((uint8_t)(((x) & 0xF) * 17))
#define EXPAND5(x) ((uint8_t)(((x) & 0x1F) * 255 / 31))

static void convert_pixel(uint8_t *bgra, enum bmp_format format, unsigned pixel)
{
   uint8_t light = 0;
   uint8_t alpha = 0xFF;

   switch (format)
   {
      case BMP_FORMAT_T1RGB5:
         if (pixel & 0x8000)
            alpha = 0;
         /* fall-through */
      case BMP_FORMAT_T1RGB5_OPAQUE:
         bgra[0] = EXPAND5(pixel);
         bgra[1] = EXPAND5(pixel >> 5);
         bgra[2] = EXPAND5(pixel >> 10);
         bgra[3] = alpha;
         return;
      case BMP_FORMAT_RGBA4:
         bgra[0] = EXPAND4(pixel >> 4);
         bgra[1] = EXPAND4(pixel >> 8);
         bgra[2] = EXPAND4(pixel >> 12);
         bgra[3] = EXPAND4(pixel);
         return;
      case BMP_FORMAT_A4L4_HIGH:
         pixel >>= 8;
         /* fall-through */
      case BMP_FORMAT_A4L4_LOW:
         light = EXPAND4(pixel);
         alpha = EXPAND4(pixel >> 4);
         break;
      case BMP_FORMAT_L4A4_HIGH:
         pixel >>= 8;
         /* fall-through */
      case BMP_FORMAT_L4A4_LOW:
         light = EXPAND4(pixel >> 4);
         alpha = EXPAND4(pixel);
         break;
      case BMP_FORMAT_L8_HIGH:
         pixel >>= 8;
         /* fall-through */
      case BMP_FORMAT_L8_LOW:
         light = (uint8_t)pixel;
         alpha = light == 0xFF ? 0 : 0xFF;
         break;
      default:
         light = EXPAND4(pixel >> ((format - BMP_FORMAT_L4_0) * 4));
         alpha = light == 0xFF ? 0 : 0xFF;
         break;
   }
   bgra[0] = light;
   bgra[1] = light;
   bgra[2] = light;
   bgra[3] = alpha;
}

bool bmp_write(const char *path, enum bmp_format format, const uint8_t *pixels,
      unsigned width, unsigned height, bool bottom_up)
{
   const size_t src_pitch = (size_t)width * (format == BMP_FORMAT_RGBA8 ? 4 : 2);
   const size_t pitch     = (size_t)width * 4;
   uint8_t header[HEADER_SIZE];
   uint8_t *row           = (uint8_t*)malloc(pitch);
   FILE *file             = row ? fopen(path, "wb") : NULL;
   bool written;
   unsigned y;

   if (!file)
   {
      free(row);
      ErrorLog("Unable to open '%s' for writing.", path);
      return false;
   }

   memset(header, 0, sizeof(header));
   header[0] = 'B';
   header[1] = 'M';
   put32(header + 2, (uint32_t)(HEADER_SIZE + pitch * height));
   put32(header + 10, HEADER_SIZE);
   put32(header + 14, HEADER_SIZE - 14);
   put32(header + 18, width);
   put32(header + 22, height);
   put16(header + 26, 1);                        /* planes */
   put16(header + 28, 32);                       /* bits of a pixel */
   put32(header + 30, 3);                        /* BI_BITFIELDS */
   put32(header + 34, (uint32_t)(pitch * height));
   put32(header + 38, 2835);                     /* 72 dpi */
   put32(header + 42, 2835);
   put32(header + 54, 0x00FF0000);
   put32(header + 58, 0x0000FF00);
   put32(header + 62, 0x000000FF);
   put32(header + 66, 0xFF000000);
   put32(header + 70, 1);                        /* LCS_DEVICE_RGB */
   written = fwrite(header, 1, sizeof(header), file) == sizeof(header);

   for (y = 0; written && y < height; y++)
   {
      const uint8_t *src = pixels + src_pitch * (bottom_up ? y : height - 1 - y);
      uint8_t *dest      = row;
      unsigned x;

      for (x = 0; x < width; x++, dest += 4)
      {
         if (format == BMP_FORMAT_RGBA8)
         {
            dest[0] = src[2];
            dest[1] = src[1];
            dest[2] = src[0];
            dest[3] = src[3];
            src    += 4;
         }
         else
         {
            uint16_t pixel;
            memcpy(&pixel, src, sizeof(pixel));
            convert_pixel(dest, format, pixel);
            src += 2;
         }
      }
      written = fwrite(row, 1, pitch, file) == pitch;
   }

   if (fclose(file))
      written = false;
   free(row);
   if (!written)
      ErrorLog("Unable to write '%s'.", path);
   return written;
}
