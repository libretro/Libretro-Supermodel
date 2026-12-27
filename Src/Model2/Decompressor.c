/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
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
 * Decompressor.c
 *
 * Sega's 317-0229: see Decompressor.h.
 */

#include <string.h>

#include "Decompressor.h"
#include "OSD/Logger.h"

#define SOURCE_MASK 0x007FFFFF

#define BIT(value, bit) (((value) >> (bit)) & 1u)

/* Four groups of 4 bits: 3 are from a table that other bits are looked up in, the last is of
 * the parity of some */
static UINT16 decrypt(unsigned word)
{
   static const UINT8 tables[4][8] =
   {
      { 6, 0, 5, 4, 7, 2, 1, 3 }, { 5, 6, 1, 3, 7, 0, 4, 2 }, { 2, 6, 0, 1, 3, 4, 7, 5 }, { 6, 5, 7, 4, 1, 3, 0, 2 }
   };
   static const UINT8 places[4][4]  = { { 0, 1, 7, 3 }, { 2, 5, 9, 8 }, { 4, 10, 13, 12 }, { 6, 11, 15, 14 } };
   static const UINT8 parities[4]   = { 0x12, 0x11, 0x04, 0x1A };
   const unsigned odd               = BIT(word, 0) | (BIT(word, 0) ^ BIT(word, 2)) << 1 | (BIT(word, 11) ^ BIT(word, 14)) << 2
      | (BIT(word, 4) ^ BIT(word, 13)) << 3 | 16;
   unsigned inputs[4];
   unsigned result = 0;
   int i, k;

   inputs[0]       = BIT(word, 3) | BIT(word, 4) << 1 | BIT(word, 10) << 2;
   inputs[1]       = (BIT(word, 1) ^ BIT(word, 8)) | BIT(word, 7) << 1 | BIT(word, 12) << 2;
   inputs[2]       = (BIT(word, 5) ^ BIT(word, 12)) | (BIT(word, 7) ^ BIT(word, 9)) << 1 | BIT(word, 14) << 2;
   inputs[3]       = BIT(word, 6) | BIT(word, 8) << 1 | BIT(word, 15) << 2;
   for (i = 0; i < 4; i++)
   {
      unsigned parity = odd & parities[i];

      parity      ^= parity >> 4;
      parity      ^= parity >> 2;
      parity      ^= parity >> 1;
      for (k = 0; k < 3; k++)
         result   |= BIT(tables[i][inputs[i]], k) << places[i][k];
      result      |= (parity & 1) << places[i][3];
   }
   return (UINT16)result;
}

static unsigned next_bit(decompressor_t *chip, const UINT32 *memory, UINT32 mask)
{
   if (!chip->bits)
   {
      chip->word   = decrypt((memory[(chip->source >> 1) & mask] >> ((chip->source & 1) * 16)) & 0xFFFF);
      chip->source = (chip->source + 1) & SOURCE_MASK;
      chip->bits   = 16;
   }
   chip->bits--;
   return BIT(chip->word, chip->bits);
}

/* Adds bits until they are a code. Those of a length go from the first one to what the next
 * ones begin with. */
static UINT8 next_byte(decompressor_t *chip, const UINT32 *memory, UINT32 mask)
{
   unsigned code = 0;
   unsigned length;
   int i, next;

   if (chip->failed || chip->num_codes != 2 * DECOMPRESSOR_CODES || chip->num_bytes != DECOMPRESSOR_BYTES)
      return 0xFF;
   for (length = 1; length <= 12; length++)
   {
      code = code << 1 | next_bit(chip, memory, mask);
      for (i = 0; i < DECOMPRESSOR_CODES; i++)
      {
         const UINT16 *entry  = chip->codes[i];
         const unsigned first = entry[1] >> (12 - length);
         unsigned end         = 1u << length;

         if ((unsigned)entry[0] >> 8 != length)
            continue;
         for (next = i + 1; next < DECOMPRESSOR_CODES; next++)
            if (chip->codes[next][1] != entry[1])
            {
               end            = chip->codes[next][1] >> (12 - length);
               break;
            }
         if (code >= first && code < end && (entry[0] & 0xFF) + code - first < DECOMPRESSOR_BYTES)
            return chip->bytes[(entry[0] & 0xFF) + code - first];
      }
   }
   chip->failed = true;
   return 0xFF;
}

UINT16 decompressor_read(decompressor_t *chip, const UINT32 *memory, UINT32 mask)
{
   UINT8 first;

   if (chip->begins)
   {
      chip->begins = false;
      return 0;
   }
   first = next_byte(chip, memory, mask);
   return (UINT16)(first << 8 | next_byte(chip, memory, mask));
}

void decompressor_set_source(decompressor_t *chip, UINT32 data, UINT32 mask)
{
   chip->source = ((chip->source & ~mask) | (data & mask)) & SOURCE_MASK;
   chip->bits   = 0;
   chip->failed = false;
   chip->begins = true;
}

void decompressor_write_table(decompressor_t *chip, bool is_data, UINT16 data)
{
   if (!is_data)
   {
      chip->writes_bytes    = (data & 0x80) != 0;
      if (chip->writes_bytes)
         chip->num_bytes    = 0;
      else
         chip->num_codes    = 0;
   }
   else if (!chip->writes_bytes)
   {
      if (chip->num_codes < 2 * DECOMPRESSOR_CODES)
      {
         chip->codes[chip->num_codes >> 1][chip->num_codes & 1] = data;
         chip->num_codes++;
      }
   }
   else if (chip->num_bytes < DECOMPRESSOR_BYTES)
   {
      chip->bytes[chip->num_bytes++] = (UINT8)(data >> 8);
      chip->bytes[chip->num_bytes++] = (UINT8)data;
   }
}

void decompressor_reset(decompressor_t *chip)
{
   memset(chip, 0, sizeof(*chip));
   chip->begins = true;
}

void decompressor_save_state(const decompressor_t *chip, blockfile_t *file)
{
   blockfile_new_block(file, "Decompressor", "");
   blockfile_write(file, chip, sizeof(*chip));
}

void decompressor_load_state(decompressor_t *chip, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Decompressor"))
   {
      ErrorLog("Unable to load the state of the protection chip. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, chip, sizeof(*chip));
   chip->bits      &= 15;
   chip->num_bytes &= ~1;
   if (chip->num_codes > 2 * DECOMPRESSOR_CODES)
      chip->num_codes = 0;
   if (chip->num_bytes > DECOMPRESSOR_BYTES)
      chip->num_bytes = 0;
}
