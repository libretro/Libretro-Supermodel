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
 * nvram_namco22.c
 *
 * See nvram_namco22.h. The settings are a block of the EEPROM that ends in the checksum: the
 * complement of the sum of all before it, of bytes or of big endian words.
 */

#include <stddef.h>
#include <string.h>

#include <retro_miscellaneous.h>

#include "nvram_namco22.h"

typedef struct number_place
{
   const char *family;
   unsigned block, size;
   unsigned number, car;              /* where they are in it, from 0 */
   unsigned most;
   unsigned step;                     /* bytes that are added at once */
   const char *mark;                  /* in front of the checksum, or NULL */
} number_place_t;

static const number_place_t places[] =
{
   { "raverace", 0x2A0, 0x40, 0x20, 0x21, 8, 1, "V154" },
   { "ridgera2", 0x700, 0x20, 0x1C, 0x1D, 8, 2, NULL }
};

static const number_place_t *find_place(const char *family)
{
   unsigned i;

   for (i = 0; family && i < ARRAY_SIZE(places); i++)
      if (!strcmp(family, places[i].family))
         return &places[i];
   return NULL;
}

unsigned nvram_namco22_numbers(const char *family)
{
   const number_place_t *place = find_place(family);
   return place ? place->most : 0;
}

static uint16_t checksum(const number_place_t *place, const uint8_t *block)
{
   unsigned sum = 0;
   unsigned i;

   for (i = 0; i < place->size - 2; i++)
      sum += place->step == 2 && !(i & 1) ? (unsigned)block[i] << 8 : block[i];
   return (uint16_t)~sum;
}

enum nvram_result nvram_namco22_apply(const char *family, unsigned number, uint8_t *eeprom)
{
   const number_place_t *place = find_place(family);
   uint8_t *block, *sum;
   uint16_t value;

   if (!place)
      return NVRAM_UNSUPPORTED;
   block = &eeprom[place->block];
   sum   = &block[place->size - 2];
   value = checksum(place, block);
   if (     sum[0] != value >> 8 || sum[1] != (value & 0xFF)
         || block[place->number] >= place->most || block[place->car] >= place->most
         || (place->mark && memcmp(sum - strlen(place->mark), place->mark, strlen(place->mark))))
      return NVRAM_INVALID;
   number = MAX(1, MIN(number, place->most)) - 1;
   if (block[place->number] == number)
      return NVRAM_UNCHANGED;
   block[place->number] = (uint8_t)number;
   block[place->car]    = (uint8_t)number;
   value                = checksum(place, block);
   sum[0]               = (uint8_t)(value >> 8);
   sum[1]               = (uint8_t)value;
   return NVRAM_CHANGED;
}
