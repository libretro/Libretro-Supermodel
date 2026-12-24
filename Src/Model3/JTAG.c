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
 * JTAG.c
 *
 * The JTAG chain of the video board.
 */

#include <string.h>

#include "JTAG.h"
#include "OSD/Logger.h"

/* States keep a shift register as this many digits, the highest bit first */
#define STATE_DIGITS 262

enum jtag_state
{
   TEST_LOGIC_RESET = 0,
   RUN_TEST_IDLE,
   SELECT_DR_SCAN,
   CAPTURE_DR,
   SHIFT_DR,
   EXIT1_DR,
   PAUSE_DR,
   EXIT2_DR,
   UPDATE_DR,
   SELECT_IR_SCAN,
   CAPTURE_IR,
   SHIFT_IR,
   EXIT1_IR,
   PAUSE_IR,
   EXIT2_IR,
   UPDATE_IR,
   STATE_COUNT
};

/* What follows a state, by the level of TMS */
static const UINT8 jtag_next[STATE_COUNT][2] =
{
   { RUN_TEST_IDLE, TEST_LOGIC_RESET },         /* test logic reset */
   { RUN_TEST_IDLE, SELECT_DR_SCAN },           /* run test/idle */
   { CAPTURE_DR,    SELECT_IR_SCAN },           /* select DR scan */
   { SHIFT_DR,      EXIT1_DR },                 /* capture DR */
   { SHIFT_DR,      EXIT1_DR },                 /* shift DR */
   { PAUSE_DR,      UPDATE_DR },                /* exit1 DR */
   { PAUSE_DR,      EXIT2_DR },                 /* pause DR */
   { SHIFT_DR,      UPDATE_DR },                /* exit2 DR */
   { RUN_TEST_IDLE, SELECT_DR_SCAN },           /* update DR */
   { CAPTURE_IR,    TEST_LOGIC_RESET },         /* select IR scan */
   { SHIFT_IR,      EXIT1_IR },                 /* capture IR */
   { SHIFT_IR,      EXIT1_IR },                 /* shift IR */
   { PAUSE_IR,      UPDATE_IR },                /* exit1 IR */
   { PAUSE_IR,      EXIT2_IR },                 /* pause IR */
   { SHIFT_IR,      UPDATE_IR },                /* exit2 IR */
   { RUN_TEST_IDLE, SELECT_DR_SCAN }            /* update IR */
};

/* The devices in their order on step 2.x boards. Step 1.x has the first ten. */
static const UINT8 jtag_kinds[JTAG_MAX_DEVICES] =
{
   JTAG_JUPITER, JTAG_MERCURY, JTAG_VENUS, JTAG_EARTH, JTAG_3DRAM, JTAG_MARS,
   JTAG_MARS, JTAG_3DRAM, JTAG_3DRAM, JTAG_3DRAM, JTAG_EARTH, JTAG_3DRAM,
   JTAG_MARS, JTAG_MARS, JTAG_3DRAM, JTAG_3DRAM, JTAG_3DRAM
};

/* The first device of a kind is the one that reports its mode word */
#define JTAG_REPORTS(i) ((i) < 4 || (i) == 5)

#define ASIC_IDCODE   3
#define ASIC_MODEWORD 8

static void jtag_device_reset(jtag_device_t *d, bool asic)
{
   d->shift_size  = asic ? 32 : 1;
   d->shift       = asic ? d->id_code : 0;
   d->instruction = asic ? ASIC_IDCODE : 15;    /* 15: bypass */
}

static void jtag_reset_devices(jtag_t *jtag, unsigned count)
{
   unsigned i;

   for (i = 0; i < count; i++)
      jtag_device_reset(&jtag->devices[i], jtag_kinds[i] != JTAG_3DRAM);
}

static void jtag_capture_dr(jtag_t *jtag)
{
   unsigned i;

   for (i = 0; i < jtag->count; i++)
   {
      jtag_device_t *d = &jtag->devices[i];
      const bool asic  = jtag_kinds[i] != JTAG_3DRAM;

      d->shift_size = 32;
      if (asic && d->instruction == ASIC_IDCODE)
         d->shift = d->id_code;
      else if (asic && d->instruction == ASIC_MODEWORD)
         d->shift = d->modeword;
      else
      {
         /* bypass */
         d->shift_size = 1;
         d->shift      = 0;
      }
   }
}

static void jtag_capture_ir(jtag_t *jtag)
{
   unsigned i;

   for (i = 0; i < jtag->count; i++)
   {
      const bool asic = jtag_kinds[i] != JTAG_3DRAM;

      jtag->devices[i].shift_size = asic ? 5 : 4;
      jtag->devices[i].shift      = asic ? 1 : 9;
   }
}

static void jtag_shift(jtag_t *jtag, UINT32 bit)
{
   unsigned i;

   for (i = 0; i < jtag->count; i++)
   {
      jtag_device_t *d   = &jtag->devices[i];
      const UINT32 out   = d->shift & 1;
      const unsigned top = d->shift_size - 1;

      d->shift = ((d->shift >> 1) & ~((UINT32)1 << top)) | (bit << top);
      bit      = out;
   }
}

static void jtag_update_dr(jtag_t *jtag)
{
   unsigned i;

   for (i = 0; i < jtag->count; i++)
   {
      jtag_device_t *d = &jtag->devices[i];

      if (jtag_kinds[i] == JTAG_3DRAM || d->instruction != ASIC_MODEWORD)
         continue;
      d->modeword = d->shift;
      if (JTAG_REPORTS(i))
         jtag->modeword(jtag->object, (enum jtag_asic)jtag_kinds[i], d->modeword);
   }
}

static void jtag_update_ir(jtag_t *jtag)
{
   unsigned i;

   for (i = 0; i < jtag->count; i++)
      jtag->devices[i].instruction = (UINT8)jtag->devices[i].shift;
}

void jtag_write(jtag_t *jtag, bool tck, bool tms, bool tdi, bool trst)
{
   if (!trst)
   {
      jtag_reset_devices(jtag, jtag->count);
      return;
   }
   if (jtag->tck == tck)
      return;
   jtag->tck = tck;

   if (tck)
   {
      switch (jtag->state)
      {
         case TEST_LOGIC_RESET:
            jtag_reset_devices(jtag, jtag->count);
            break;
         case CAPTURE_DR:
            jtag_capture_dr(jtag);
            break;
         case CAPTURE_IR:
            jtag_capture_ir(jtag);
            break;
         case SHIFT_DR:
         case SHIFT_IR:
            jtag_shift(jtag, tdi ? 1 : 0);
            break;
         default:
            break;
      }
      jtag->state = jtag_next[jtag->state][tms ? 1 : 0];
      return;
   }
   switch (jtag->state)
   {
      case SHIFT_DR:
      case SHIFT_IR:
         jtag->tdo = (jtag->devices[jtag->count - 1].shift & 1) != 0;
         break;
      case UPDATE_DR:
         jtag_update_dr(jtag);
         break;
      case UPDATE_IR:
         jtag_update_ir(jtag);
         break;
      default:
         break;
   }
}

void jtag_reset(jtag_t *jtag)
{
   jtag->state = TEST_LOGIC_RESET;
   jtag_reset_devices(jtag, JTAG_MAX_DEVICES);
   DebugLog("JTAG reset\n");
}

void jtag_set_stepping(jtag_t *jtag, int stepping)
{
   /* by enum jtag_asic */
   static const UINT32 step21[JTAG_ASIC_KINDS] = { 0x416c3057, 0x316c4057, 0x516c5057, 0x316c6057, 0x516c7057 };
   static const UINT32 step20[JTAG_ASIC_KINDS] = { 0x416c3057, 0x316c4057, 0x416c5057, 0x316c6057, 0x416c7057 };
   static const UINT32 step15[JTAG_ASIC_KINDS] = { 0x316c3057, 0x216c4057, 0x316c5057, 0x216c6057, 0x316c7057 };
   static const UINT32 step10[JTAG_ASIC_KINDS] = { 0x216c3057, 0x116c4057, 0x216c5057, 0x116c6057, 0x116c7057 };
   const UINT32 *codes = step10;
   unsigned i;

   jtag->count = 10;
   if (stepping == 0x15)
      codes = step15;
   else if (stepping == 0x20 || stepping == 0x21)
   {
      codes       = stepping == 0x20 ? step20 : step21;
      jtag->count = JTAG_MAX_DEVICES;
   }
   for (i = 0; i < jtag->count; i++)
   {
      if (jtag_kinds[i] != JTAG_3DRAM)
         jtag->devices[i].id_code = codes[jtag_kinds[i]];
   }
}

void jtag_init(jtag_t *jtag, void *object, jtag_modeword_t modeword)
{
   memset(jtag->devices, 0, sizeof(jtag->devices));
   jtag->modeword = modeword;
   jtag->object   = object;
   jtag->tck      = false;
   jtag->tdo      = false;
   jtag_set_stepping(jtag, 0x10);
   jtag_reset(jtag);
}

void jtag_save_state(const jtag_t *jtag, blockfile_t *file)
{
   char digits[STATE_DIGITS + 1];
   unsigned i, bit;

   blockfile_new_block(file, "JTAG2", "Src/Model3/JTAG.cpp");
   blockfile_write(file, &jtag->state, sizeof(jtag->state));
   blockfile_write(file, &jtag->tck, 1);
   blockfile_write(file, &jtag->tdo, 1);
   blockfile_write(file, &jtag->count, sizeof(jtag->count));
   memset(digits, '0', STATE_DIGITS);
   digits[STATE_DIGITS] = '\0';
   for (i = 0; i < JTAG_MAX_DEVICES; i++)
   {
      const jtag_device_t *d = &jtag->devices[i];

      for (bit = 0; bit < 32; bit++)
         digits[STATE_DIGITS - 1 - bit] = (char)('0' + ((d->shift >> bit) & 1));
      blockfile_write(file, digits, sizeof(digits));
      blockfile_write(file, &d->shift_size, sizeof(d->shift_size));
      blockfile_write(file, &d->instruction, sizeof(d->instruction));
      if (jtag_kinds[i] != JTAG_3DRAM)
      {
         blockfile_write(file, &d->id_code, sizeof(d->id_code));
         blockfile_write(file, &d->modeword, sizeof(d->modeword));
      }
   }
}

void jtag_load_state(jtag_t *jtag, blockfile_t *file)
{
   char digits[STATE_DIGITS + 1];
   unsigned i, bit;

   if (!blockfile_find_block(file, "JTAG2"))
   {
      ErrorLog("Unable to load JTAG state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, &jtag->state, sizeof(jtag->state));
   blockfile_read_bool(file, &jtag->tck);
   blockfile_read_bool(file, &jtag->tdo);
   blockfile_read(file, &jtag->count, sizeof(jtag->count));
   for (i = 0; i < JTAG_MAX_DEVICES; i++)
   {
      jtag_device_t *d = &jtag->devices[i];

      if (blockfile_read(file, digits, sizeof(digits)))
      {
         d->shift = 0;
         for (bit = 0; bit < 32; bit++)
            d->shift |= (UINT32)(digits[STATE_DIGITS - 1 - bit] == '1') << bit;
      }
      blockfile_read(file, &d->shift_size, sizeof(d->shift_size));
      blockfile_read(file, &d->instruction, sizeof(d->instruction));
      if (jtag_kinds[i] != JTAG_3DRAM)
      {
         blockfile_read(file, &d->id_code, sizeof(d->id_code));
         blockfile_read(file, &d->modeword, sizeof(d->modeword));
      }
      if (!d->shift_size || d->shift_size > 32)
         d->shift_size = 1;
   }
   if (jtag->state < 0 || jtag->state >= STATE_COUNT)
      jtag->state = TEST_LOGIC_RESET;
   if (!jtag->count || jtag->count > JTAG_MAX_DEVICES)
      jtag->count = JTAG_MAX_DEVICES;
}
