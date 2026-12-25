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
 * ByteSwap.c
 */

#include "Util/ByteSwap.h"

void byte_swap16(uint8_t *data, size_t size)
{
   size_t i;
   for (i = 0; i + 2 <= size; i += 2)
   {
      const uint8_t a = data[i];
      data[i]         = data[i + 1];
      data[i + 1]     = a;
   }
}

void byte_swap32(uint8_t *data, size_t size)
{
   size_t i;
   for (i = 0; i + 4 <= size; i += 4)
   {
      const uint8_t a = data[i];
      const uint8_t b = data[i + 1];
      data[i]         = data[i + 3];
      data[i + 1]     = data[i + 2];
      data[i + 2]     = b;
      data[i + 3]     = a;
   }
}
