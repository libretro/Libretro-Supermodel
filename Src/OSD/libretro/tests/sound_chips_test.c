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
 * sound_chips_test.c
 *
 * Writes random values to the YM3438 and the MultiPCM, and stores and loads states in
 * between. The expected hashes are from when both had been compared with ymfm and MAME
 * over such writes. The former was the same, and the latter within what the tables of its
 * original are rounded by. The hash of the resampler is of music of 32 kHz.
 *
 * All machines have to have these: the audio is part of save states and network play.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "OSD/Logger.h"
#include "Sound/MultiPCM.h"
#include "Sound/Resampler.h"
#include "Sound/YM3438.h"

#define WRITES      20000
#define MAX_SAMPLES 512
#define ROM_PAGES   6
#define ROM_SIZE    (ROM_PAGES * MULTIPCM_PAGE)
#define STATE_SIZE  0x10000

#define YM_EXPECTED        0xD5854075u
#define PCM_EXPECTED       0x9120D021u
#define RESAMPLER_EXPECTED 0x72162CABu

static UINT32 seed = 1;
static INT32 left[MAX_SAMPLES], right[MAX_SAMPLES];
static UINT8 state[STATE_SIZE];

enum Result ErrorLog(const char *format, ...)
{
   va_list args;

   va_start(args, format);
   vprintf(format, args);
   va_end(args);
   return FAIL;
}

static UINT32 next_random(void)
{
   seed = seed * 1664525u + 1013904223u;
   return seed >> 12;
}

static UINT32 hash_of(UINT32 hash, unsigned count)
{
   unsigned i;

   for (i = 0; i < count; i++)
   {
      hash = (hash ^ (UINT32)left[i]) * 16777619u;
      hash = (hash ^ (UINT32)right[i]) * 16777619u;
   }
   return hash;
}

static UINT32 run_ym(void)
{
   static ym3438_t chip;
   blockfile_t file;
   UINT64 now  = 0;
   UINT64 made = 0;
   UINT32 hash = 2166136261u;
   unsigned i;

   ym3438_init(&chip, 1);
   for (i = 0; i < WRITES; i++)
   {
      static const UINT8 first[8] = { 0x28, 0x28, 0x28, 0x20, 0xA0, 0xA0, 0xB0, 0x30 };
      const unsigned kind = next_random() & 7;
      const unsigned high = kind < 4 ? 0 : next_random() & 2;
      const UINT8 reg     = (UINT8)(first[kind] + (kind < 3 ? 0 : next_random() % (kind == 7 ? 0x70 : 16)));
      const UINT8 data    = (UINT8)(reg == 0x2B ? 0 : next_random());

      now += next_random() % (i & 15 ? 300 : 40000);
      for (;;)
      {
         const UINT64 timer = ym3438_next_timer(&chip);
         const UINT64 until = timer < now ? timer : now;
         const UINT64 end   = (until + YM3438_CLOCKS - 1) / YM3438_CLOCKS;

         while (made < end)
         {
            const unsigned count = end - made > MAX_SAMPLES ? MAX_SAMPLES : (unsigned)(end - made);

            ym3438_generate(&chip, left, right, count);
            hash  = hash_of(hash, count);
            made += count;
         }
         if (timer > now)
            break;
         ym3438_run_timers(&chip, timer);
      }
      hash = (hash ^ ym3438_read(&chip, 0, now)) * 16777619u;
      ym3438_write(&chip, high, reg, now);
      ym3438_write(&chip, high + 1, data, now);
      if (i % 1000 == 999)
      {
         blockfile_open_write(&file, state, sizeof(state));
         ym3438_save_state(&chip, &file, "YM3438");
         blockfile_finish(&file);
         ym3438_init(&chip, 1);
         blockfile_open_read(&file, state, sizeof(state));
         ym3438_load_state(&chip, &file, "YM3438");
      }
   }
   return hash;
}

static UINT32 run_pcm(void)
{
   static multipcm_t chip;
   blockfile_t file;
   UINT8 *rom  = (UINT8*)malloc(ROM_SIZE);
   UINT32 hash = 2166136261u;
   unsigned i, k;

   if (!rom)
      return 0;
   for (i = 0; i < ROM_SIZE; i++)
      rom[i] = (UINT8)(i < 512 * 12 ? next_random() : (i & 0x80 ? 255 - i * 2 : i * 2) + (i >> 14));
   for (i = 0; i < 512; i++)
   {
      const UINT32 start  = 0x2000 + next_random() % (ROM_SIZE - 0x10000);
      const UINT32 length = 200 + next_random() % 20000;
      const UINT32 loop   = next_random() % length;

      rom[i * 12]         = (UINT8)((start >> 16) | ((i & 1) << 6));
      rom[i * 12 + 1]     = (UINT8)(start >> 8);
      rom[i * 12 + 2]     = (UINT8)start;
      rom[i * 12 + 3]     = (UINT8)(loop >> 8);
      rom[i * 12 + 4]     = (UINT8)loop;
      rom[i * 12 + 5]     = (UINT8)((0x10000 - length) >> 8);
      rom[i * 12 + 6]     = (UINT8)(0x10000 - length);
   }
   multipcm_init(&chip, 10000000);
   for (i = 0; i < WRITES; i++)
   {
      const unsigned count = next_random() % (i & 15 ? 20 : MAX_SAMPLES);
      unsigned reg         = next_random() % 11;
      UINT8 data           = (UINT8)next_random();

      for (k = 0; k < ROM_PAGES; k++)
         multipcm_set_page(&chip, k, rom + k * MULTIPCM_PAGE);
      multipcm_generate(&chip, left, right, count);
      hash = hash_of(hash, count);
      if (!(next_random() & 3))
      {
         reg               = 4;
         data              = 0x80;
      }
      else if (reg == 3)                 /* octaves -3 to 2 */
         data              = (UINT8)((data & 15) | ((next_random() % 6 + 13) << 4));
      multipcm_write(&chip, 1, (UINT8)next_random());
      multipcm_write(&chip, 2, (UINT8)reg);
      multipcm_write(&chip, 0, data);
      if (i % 1000 == 999)
      {
         blockfile_open_write(&file, state, sizeof(state));
         multipcm_save_state(&chip, &file, "MultiPCM");
         blockfile_finish(&file);
         multipcm_init(&chip, 10000000);
         blockfile_open_read(&file, state, sizeof(state));
         multipcm_load_state(&chip, &file, "MultiPCM");
      }
   }
   free(rom);
   return hash;
}

static UINT32 run_resampler(void)
{
   static INT32 filter[441][RESAMPLER_TAPS];
   resampler_t r;
   UINT32 hash = 2166136261u;
   unsigned i, k, next;

   memset(&r, 0, sizeof(r));
   r.filter = filter;
   r.rows   = 441;
   resampler_set_rates(&r, 32000, 44100);
   for (i = 0; i < 100; i++)
   {
      for (k = 0; k < MAX_SAMPLES; k++)
      {
         INT32 both[2];

         resampler_get(&r, both);
         left[k]  = both[0];
         right[k] = both[1];
         for (next = resampler_advance(&r); next; next--)
         {
            const INT32 l = (INT32)(next_random() & 0xFFFF) - 32768;
            const INT32 c = (INT32)(next_random() & 0xFFFF) - 32768;

            resampler_put(&r, l * 4096, c * 4096);
         }
      }
      hash = hash_of(hash, MAX_SAMPLES);
   }
   return hash;
}

int main(void)
{
   const UINT32 res = run_resampler();
   const UINT32 ym  = run_ym();
   const UINT32 pcm = run_pcm();

   if (ym != YM_EXPECTED || pcm != PCM_EXPECTED || res != RESAMPLER_EXPECTED)
   {
      printf("sound_chips_test: YM3438 %08lX, MultiPCM %08lX, resampler %08lX\n", (unsigned long)ym, (unsigned long)pcm,
            (unsigned long)res);
      return 1;
   }
   printf("sound_chips_test: ok\n");
   return 0;
}
