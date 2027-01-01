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
 * 93C46.c
 *
 * 93C46 serial EEPROM.
 *
 * To-Do List
 * ----------
 * - Manual says that when a READ command is issued, the data will be preceded
 *   by a leading 0. This seems to cause problems. Perhaps DO should just be set
 *   to 0?
 */

#include <string.h>

#include "93C46.h"
#include "OSD/Logger.h"

/* Words go out with bit 15 first */
static UINT32 eeprom_reverse(UINT32 word)
{
   word = ((word >> 1) & 0x5555) | ((word & 0x5555) << 1);
   word = ((word >> 2) & 0x3333) | ((word & 0x3333) << 2);
   word = ((word >> 4) & 0x0F0F) | ((word & 0x0F0F) << 4);
   return (word >> 8) | ((word & 0xFF) << 8);
}

static void eeprom_fill(eeprom_t *eeprom, UINT16 word)
{
   unsigned i;

   for (i = 0; i < 64; i++)
      eeprom->regs[i] = word;
}

/* The clock does nothing then until the chip is selected again */
#define AFTER_COMMAND (-1)

static void finish_command(eeprom_t *eeprom, UINT64 time, bool programs)
{
   const eeprom_times_t *times = eeprom->times;

   if (programs)
      eeprom->data_out         = 1;
   if (!times)
      return;
   eeprom->busy                = AFTER_COMMAND;
   if (programs && !eeprom->locked)
      eeprom->ready            = times->clock(times->object) + time;
}

#define TIME_OF(eeprom, what) ((eeprom)->times ? (eeprom)->times->what : 0)

/* The bits of a command are complete once its start bit is where it belongs */
static void eeprom_command(eeprom_t *eeprom)
{
   const UINT32 in = eeprom->bits_in;

   if ((in & 0xFFFFFFC0) == 0x180)
   {
      eeprom->addr      = in & 0x3F;
      eeprom->bits_out  = eeprom_reverse(eeprom->regs[eeprom->addr]);
      eeprom->out_count = 0;
      eeprom->receiving = false;
      if (eeprom->times)
         eeprom->data_out = 0;  /* the leading 0 */
      DebugLog("93C46: READ %X\n", eeprom->addr);
   }
   else if (in == 0x13)
   {
      eeprom->locked = false;
      finish_command(eeprom, 0, false);
      DebugLog("93C46: WEN\n");
   }
   else if (in == 0x10)
   {
      eeprom->locked = true;
      finish_command(eeprom, 0, false);
      DebugLog("93C46: WDS\n");
   }
   else if ((in & 0xFFC00000) == 0x01400000)
   {
      if (!eeprom->locked)
         eeprom->regs[(in >> 16) & 0x3F] = (UINT16)in;
      finish_command(eeprom, TIME_OF(eeprom, write), true);
      DebugLog("93C46: WRITE %X=%04X (lock=%d)\n", (in >> 16) & 0x3F, in & 0xFFFF, eeprom->locked);
   }
   else if ((in & 0xFFF00000) == 0x01100000)
   {
      if (!eeprom->locked)
         eeprom_fill(eeprom, (UINT16)in);
      finish_command(eeprom, TIME_OF(eeprom, write_all), true);
      DebugLog("93C46: WRALL %04X (lock=%d)\n", in & 0xFFFF, eeprom->locked);
   }
   else if ((in & 0xFFFFFFC0) == 0x1C0)
   {
      if (!eeprom->locked)
         eeprom->regs[in & 0x3F] = 0xFFFF;
      finish_command(eeprom, TIME_OF(eeprom, erase), true);
      DebugLog("93C46: ERASE %X (lock=%d)\n", in & 0x3F, eeprom->locked);
   }
   else if ((in & 0xFFFFFFF0) == 0x120)
   {
      if (!eeprom->locked)
         eeprom_fill(eeprom, 0xFFFF);
      finish_command(eeprom, TIME_OF(eeprom, erase_all), true);
      DebugLog("93C46: ERALL (lock=%d)\n", eeprom->locked);
   }
}

void eeprom_write(eeprom_t *eeprom, unsigned cs, unsigned clk, unsigned di)
{
   const unsigned previous = eeprom->clk;

   eeprom->cs  = cs != 0;
   eeprom->clk = clk != 0;
   eeprom->di  = di != 0;

   if (!eeprom->cs)
   {
      eeprom->bits_in   = 0;    /* only 0s can come before a command */
      eeprom->receiving = true;
      eeprom->busy      = 5;    /* some games need the chip to take time while writing */
      return;
   }
   if (previous || !eeprom->clk)
      return;                   /* it acts on the rising edge */

   if (eeprom->receiving)
   {
      const eeprom_times_t *times = eeprom->times;

      /* No command starts while a change goes on */
      if (times && (eeprom->busy == AFTER_COMMAND || (!eeprom->bits_in && eeprom->di && times->clock(times->object) < eeprom->ready)))
         return;
      eeprom->bits_in = (eeprom->bits_in << 1) | eeprom->di;
      eeprom_command(eeprom);
      return;
   }
   if (eeprom->times)
   {
      /* only 0s follow for as long again, and then 1s */
      eeprom->data_out  = eeprom->out_count < 16 ? eeprom->bits_out & 1 : eeprom->out_count >= 32;
      eeprom->bits_out >>= 1;
      eeprom->out_count += eeprom->out_count < 32;
      return;
   }
   eeprom->data_out = eeprom->bits_out & 1;
   eeprom->bits_out >>= 1;
   if (++eeprom->out_count == 16)
   {
      /* the next word follows on, without a leading 0 */
      eeprom->addr      = (eeprom->addr + 1) & 0x3F;
      eeprom->bits_out  = eeprom_reverse(eeprom->regs[eeprom->addr]);
      eeprom->out_count = 0;
      DebugLog("93C46: Next word loaded: %X\n", eeprom->addr);
   }
}

unsigned eeprom_read(eeprom_t *eeprom)
{
   if (!eeprom->receiving)
      return eeprom->data_out;
   /* the pin tells whether the chip is ready, or is not driven */
   if (eeprom->times)
      return !eeprom->cs || eeprom->bits_in || eeprom->busy == AFTER_COMMAND || eeprom->times->clock(eeprom->times->object) >= eeprom->ready;
   if (eeprom->busy <= 0)
      return 1;
   eeprom->busy--;
   return 0;
}

void eeprom_clear(eeprom_t *eeprom)
{
   eeprom_fill(eeprom, 0xFFFF);
}

void eeprom_reset(eeprom_t *eeprom)
{
   eeprom->receiving = true;
   eeprom->locked    = true;
   eeprom->bits_in   = 0;
   eeprom->bits_out  = 0;
   eeprom->addr      = 0;
   eeprom->busy      = 0;
   eeprom->cs        = 0;
   eeprom->ready     = 0;
}

void eeprom_init(eeprom_t *eeprom)
{
   eeprom_clear(eeprom);
   eeprom->times     = NULL;
   eeprom->clk       = 0;
   eeprom->di        = 0;
   eeprom->data_out  = 0;
   eeprom->out_count = 0;
   eeprom_reset(eeprom);
}

void eeprom_save_state(const eeprom_t *eeprom, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "Src/Model3/93C46.cpp");
   blockfile_write(file, eeprom->regs, sizeof(eeprom->regs));
   blockfile_write(file, &eeprom->cs, sizeof(eeprom->cs));
   blockfile_write(file, &eeprom->clk, sizeof(eeprom->clk));
   blockfile_write(file, &eeprom->di, sizeof(eeprom->di));
   blockfile_write(file, &eeprom->data_out, sizeof(eeprom->data_out));
   blockfile_write(file, &eeprom->bits_out, sizeof(eeprom->bits_out));
   blockfile_write(file, &eeprom->bits_in, sizeof(eeprom->bits_in));
   blockfile_write(file, &eeprom->out_count, sizeof(eeprom->out_count));
   blockfile_write(file, &eeprom->receiving, 1);
   blockfile_write(file, &eeprom->addr, sizeof(eeprom->addr));
   blockfile_write(file, &eeprom->busy, sizeof(eeprom->busy));
   blockfile_write(file, &eeprom->locked, 1);
}

void eeprom_load_state(eeprom_t *eeprom, blockfile_t *file, const char *name)
{
   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load EEPROM state. File is corrupt.");
      return;
   }
   blockfile_read(file, eeprom->regs, sizeof(eeprom->regs));
   blockfile_read(file, &eeprom->cs, sizeof(eeprom->cs));
   blockfile_read(file, &eeprom->clk, sizeof(eeprom->clk));
   blockfile_read(file, &eeprom->di, sizeof(eeprom->di));
   blockfile_read(file, &eeprom->data_out, sizeof(eeprom->data_out));
   blockfile_read(file, &eeprom->bits_out, sizeof(eeprom->bits_out));
   blockfile_read(file, &eeprom->bits_in, sizeof(eeprom->bits_in));
   blockfile_read(file, &eeprom->out_count, sizeof(eeprom->out_count));
   blockfile_read_bool(file, &eeprom->receiving);
   blockfile_read(file, &eeprom->addr, sizeof(eeprom->addr));
   blockfile_read(file, &eeprom->busy, sizeof(eeprom->busy));
   blockfile_read_bool(file, &eeprom->locked);
   eeprom->addr      &= 0x3F;
   if (!eeprom->times)
      eeprom->out_count &= 15;
}
