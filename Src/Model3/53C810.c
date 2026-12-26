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
 * 53C810.c
 *
 * NCR 53C810 SCSI controller.
 *
 * To-Do List
 * ----------
 * - What happens if the interrupt instruction is executed in single step mode?
 * - The illegal instruction interrupt when source and destination of a memory
 *   move are not aligned the same way.
 * - Reading DSTAT should clear more of it according to the manual, but MAME
 *   never does.
 */

#include <string.h>

#include "53C810.h"
#include "CPU/PowerPC/ppc.h"
#include "OSD/Logger.h"

/* Instructions run in one go before the controller is taken to be stuck */
#define MAX_INSTRUCTIONS 100

#define DSTAT_SCRIPTS 0x04      /* interrupt instruction received */
#define DSTAT_STEP    0x08      /* single step */

static UINT32 scsi_fetch(const scsi_t *scsi, UINT32 offset)
{
   const UINT32 d = bus_read32(scsi->bus, scsi->dsp + offset);

   return (d >> 24) | ((d >> 8) & 0xFF00) | ((d << 8) & 0xFF0000) | (d << 24);
}

static void scsi_move_memory(scsi_t *scsi)
{
   const bus_t *bus = scsi->bus;
   UINT32 src       = scsi->dsps;
   UINT32 dst       = scsi_fetch(scsi, 8);
   unsigned count;

   DebugLog("53C810: Move Memory %08X -> %08X, %X\n", src, dst, scsi->dbc);
   ppc_memory_written(dst, scsi->dbc);
   for (count = scsi->dbc / 4; count; count--, src += 4, dst += 4)
      bus_write32(bus, dst, bus_read32(bus, src));
   for (count = scsi->dbc & 3; count; count--, src++, dst++)
      bus_write8(bus, dst, bus_read8(bus, src));
   scsi->dbc  = 0;
   scsi->dsps = src;
   scsi->temp = dst;
   scsi->dsp += 12;
}

/* Executes an instruction. False when that cannot be done. */
static bool scsi_execute(scsi_t *scsi)
{
   const UINT32 op = scsi_fetch(scsi, 0);

   scsi->dbc  = op & 0x00FFFFFF;
   scsi->dcmd = (UINT8)(op >> 24);
   scsi->dsps = scsi_fetch(scsi, 4);

   if ((scsi->dcmd & 0xE0) == 0xC0)
   {
      scsi_move_memory(scsi);
      return true;
   }
   if ((scsi->dcmd & 0xF8) == 0x98)
   {
      /* DSP stays where it is, Virtua Fighter 3 relies on that */
      scsi->halt   = true;
      scsi->istat |= 1;
      scsi->dstat |= DSTAT_SCRIPTS;
      if (scsi->dien & DSTAT_SCRIPTS)
         irq_assert(scsi->irq, scsi->irq_bit);
      if (!(scsi->dbc & 0x100000))
         return true;
      ErrorLog("53C810 INTFLY instruction not emulated!");
      return false;
   }
   DebugLog("53C810 encountered an unrecognized instruction (%02X%06X, DSP=%08X)\n!", scsi->dcmd, scsi->dbc, scsi->dsp);
   return false;
}

static void scsi_step(scsi_t *scsi)
{
   scsi_execute(scsi);
   scsi->istat |= 1;
   scsi->dstat |= DSTAT_STEP;
   if (scsi->dien & DSTAT_STEP)
      irq_assert(scsi->irq, scsi->irq_bit);
}

static void scsi_run(scsi_t *scsi)
{
   unsigned i;

   for (i = 0; i < MAX_INSTRUCTIONS && !scsi->halt; i++)
   {
      if (!scsi_execute(scsi))
         break;
   }
}

/* A byte of one of the 32-bit registers */
static UINT32 *scsi_long(scsi_t *scsi, unsigned reg)
{
   switch (reg & ~3u)
   {
      case 0x1C:
         return &scsi->temp;
      case 0x24:
         return &scsi->dbc;
      case 0x2C:
         return &scsi->dsp;
      case 0x30:
         return &scsi->dsps;
      default:
         break;
   }
   return NULL;
}

void scsi_write(scsi_t *scsi, unsigned reg, UINT8 data)
{
   UINT32 *value;

   if (reg >= SCSI_REGISTERS)
   {
      DebugLog("Write to invalid 53C810 register (%02X).", reg);
      return;
   }
   DebugLog("53C810 write: %02X=%02X (PC=%08X, LR=%08X)\n", reg, data, ppc_get_pc(), ppc_get_lr());
   scsi->regs[reg] = data;

   /* to do: read-only registers can be written here */
   switch (reg)
   {
      case 0x14:
         scsi->istat = data;
         return;
      case 0x1B:
         scsi->regs[reg] &= ~0x04;      /* CTEST3: the DMA FIFO is cleared at once */
         return;
      case 0x4F:
         scsi->regs[reg] &= ~0x02;      /* STEST3: and so is the SCSI FIFO */
         return;
      case 0x27:
         scsi->dcmd = data;
         return;
      case 0x38:
         scsi->dmode = data;
         return;
      case 0x39:
         scsi->dien = data;
         return;
      case 0x3B:
         scsi->dcntl = data;
         if ((data & 0x14) == 0x14)
            scsi_step(scsi);
         else if (data & 0x04)
            scsi_run(scsi);
         return;
      default:
         break;
   }
   value = scsi_long(scsi, reg);
   if (!value)
      return;
   *value = (*value & ~((UINT32)0xFF << ((reg & 3) * 8))) | ((UINT32)data << ((reg & 3) * 8));
   if (reg == 0x2F)
   {
      /* its top byte ends a halt (pg.6-31 of the LSI manual), and starts the
       * controller unless that is to be done by hand */
      scsi->halt = false;
      if (!(scsi->dmode & 1))
         scsi_run(scsi);
   }
}

UINT8 scsi_read(scsi_t *scsi, unsigned reg)
{
   const UINT32 *value;
   UINT8 data;

   if (reg >= SCSI_REGISTERS)
   {
      DebugLog("Read from invalid 53C810 register (%02X).", reg);
      return 0;
   }
   DebugLog("53C810 read: %02X (PC=%08X, LR=%08X)\n", reg, ppc_get_pc(), ppc_get_lr());
   switch (reg)
   {
      case 0x0C:
         /* interrupts do not stack, so this always ends the pending one */
         data         = scsi->dstat;
         scsi->istat &= ~1;
         scsi->dstat &= ~DSTAT_STEP;
         irq_deassert(scsi->irq, scsi->irq_bit);
         return data;
      case 0x14:
         return scsi->istat;
      case 0x27:
         return scsi->dcmd;
      case 0x38:
         return scsi->dmode;
      case 0x39:
         return scsi->dien;
      case 0x3B:
         return scsi->dcntl;
      default:
         break;
   }
   value = scsi_long(scsi, reg);
   return value ? (UINT8)(*value >> ((reg & 3) * 8)) : scsi->regs[reg];
}

UINT32 scsi_pci_read(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset)
{
   /* Device ID and vendor ID: a 53C810A by LSI Logic. Little endian. */
   const UINT32 id = 0x00100100;

   (void)object;
   (void)device;
   if (reg == 0x00 && bits == 16)
      return (id >> ((2 - offset) * 8)) & 0xFFFF;
   if (reg == 0x00 && bits == 32)
      return id;
   DebugLog("53C810 PCI read request for reg=%02X (%u-bit)\n", reg, bits);
   return 0;
}

void scsi_pci_write(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset, UINT32 data)
{
   (void)device;
   (void)bits;
   (void)offset;
   DebugLog("53C810 PCI %u-bit write request for reg=%02X, data=%08X\n", bits, reg, data);
   if (reg == 4)
      ((scsi_t *)object)->base_address = (UINT8)data;
}

void scsi_reset(scsi_t *scsi)
{
   memset(scsi->regs, 0, sizeof(scsi->regs));
   scsi->regs[0x00] = 0xC0;     /* SCNTL0 */
   scsi->regs[0x0C] = 0x80;     /* DSTAT */
   scsi->regs[0x0F] = 0x02;     /* SSTAT2 */
   scsi->regs[0x18] = 0xFF;     /* reserved */
   scsi->regs[0x19] = 0xF0;     /* CTEST1 */
   scsi->regs[0x1A] = 0x01;     /* CTEST2 */
   scsi->regs[0x46] = 0x60;     /* MACNTL */
   scsi->regs[0x47] = 0x0F;     /* GPCNTL */
   scsi->regs[0x4C] = 0x03;     /* STEST0 */
   scsi->temp  = 0;
   scsi->dsp   = 0;
   scsi->dsps  = 0;
   scsi->dbc   = 0;
   scsi->dcmd  = 0;
   scsi->dcntl = 0;
   scsi->dmode = 0;
   scsi->dstat = 0x80;          /* DMA FIFO empty */
   scsi->dien  = 0;
   scsi->istat = 0;
   scsi->halt  = false;
   DebugLog("53C810 reset\n");
}

void scsi_init(scsi_t *scsi, const bus_t *bus, irq_t *irq, unsigned irq_bit)
{
   scsi->bus          = bus;
   scsi->irq          = irq;
   scsi->irq_bit      = irq_bit;
   scsi->base_address = 0;
   scsi_reset(scsi);
}

#define SCSI_SCRIPTS_BLOCK "53C810 SCRIPTS"

void scsi_save_state(const scsi_t *scsi, blockfile_t *file)
{
   blockfile_new_block(file, "53C810", "Src/Model3/53C810.cpp");
   blockfile_write(file, scsi->regs, sizeof(scsi->regs));
   blockfile_write(file, &scsi->temp, sizeof(scsi->temp));
   blockfile_write(file, &scsi->dsp, sizeof(scsi->dsp));
   blockfile_write(file, &scsi->dsps, sizeof(scsi->dsps));
   blockfile_write(file, &scsi->dbc, sizeof(scsi->dbc));
   blockfile_write(file, &scsi->dcmd, sizeof(scsi->dcmd));
   blockfile_write(file, &scsi->dcntl, sizeof(scsi->dcntl));
   blockfile_write(file, &scsi->dmode, sizeof(scsi->dmode));
   blockfile_write(file, &scsi->dstat, sizeof(scsi->dstat));
   blockfile_write(file, &scsi->dien, sizeof(scsi->dien));
   blockfile_write(file, &scsi->istat, sizeof(scsi->istat));
   blockfile_new_block(file, SCSI_SCRIPTS_BLOCK, "Src/Model3/53C810.c");
   blockfile_write(file, &scsi->base_address, sizeof(scsi->base_address));
   blockfile_write(file, &scsi->halt, 1);
}

void scsi_load_state(scsi_t *scsi, blockfile_t *file)
{
   if (!blockfile_find_block(file, "53C810"))
   {
      ErrorLog("Unable to load 53C810 state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, scsi->regs, sizeof(scsi->regs));
   blockfile_read(file, &scsi->temp, sizeof(scsi->temp));
   blockfile_read(file, &scsi->dsp, sizeof(scsi->dsp));
   blockfile_read(file, &scsi->dsps, sizeof(scsi->dsps));
   blockfile_read(file, &scsi->dbc, sizeof(scsi->dbc));
   blockfile_read(file, &scsi->dcmd, sizeof(scsi->dcmd));
   blockfile_read(file, &scsi->dcntl, sizeof(scsi->dcntl));
   blockfile_read(file, &scsi->dmode, sizeof(scsi->dmode));
   blockfile_read(file, &scsi->dstat, sizeof(scsi->dstat));
   blockfile_read(file, &scsi->dien, sizeof(scsi->dien));
   blockfile_read(file, &scsi->istat, sizeof(scsi->istat));
   if (blockfile_find_block(file, SCSI_SCRIPTS_BLOCK))
   {
      blockfile_read(file, &scsi->base_address, sizeof(scsi->base_address));
      blockfile_read_bool(file, &scsi->halt);
   }
   else if (!scsi->base_address)
      scsi->base_address = 0xC0;    /* where games that put it anywhere have it */
}
