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
 * H83334.c
 *
 * See H83334.h. There is RAM from FB80 and registers from FF80 up, and all else is outside of the chip.
 *
 * Based on original work by Olivier Galibert in MAME. Portions Copyright (c) Olivier Galibert, used under the
 * BSD 3-Clause License.
 */

#include <stddef.h>
#include <string.h>

#include "H83334.h"

#define RAM       0xFB80
#define REGISTERS 0xFF80

/* for each of CKS 1 to 3, with ICKS clear and set */
static const UINT16 timer_dividers[2][6] =
{
   { 8, 2, 64, 32, 1024, 256 },
   { 8, 2, 64, 128, 1024, 2048 }
};

/******************************************************************************
 Interrupts and the 16-bit Timer
******************************************************************************/

/* The lower vector comes first */
static int take_irq(void *object, UINT8 ccr)
{
   h83334_t *c = (h83334_t *)object;
   UINT32 requests;
   int vector;

   if (ccr & H8_FLAG_I)
      return -1;
   requests  = h8_timer8_requests(&c->timer[0]);         /* from vector 19 */
   requests |= h8_timer8_requests(&c->timer[1]) << 3;
   requests |= h8_sci_requests(&c->sci[0]) << 8;
   requests |= h8_sci_requests(&c->sci[1]) << 12;
   requests |= h8_adc_requests(&c->adc) ? 1u << 16 : 0;
   if (!requests)
      return -1;
   for (vector = 19; !(requests & 1); requests >>= 1)
      vector++;
   return vector;
}

/* It has flags, and is cleared by OCRA with CCLRA */
static void advance_frt(h83334_t *c, int states)
{
   static const UINT8 dividers[3] = { 2, 8, 32 };
   const unsigned clock           = c->frt_tcr & 3;

   if (clock == 3)
      return;
   for (c->frt_prescale += (UINT32)states; c->frt_prescale >= dividers[clock]; c->frt_prescale -= dividers[clock])
   {
      if (c->frc == c->ocr[1])
         c->frt_tcsr |= 0x04;
      if (c->frc == c->ocr[0])
      {
         c->frt_tcsr |= 0x08;
         if (c->frt_tcsr & 0x01)
         {
            c->frc = 0;
            continue;
         }
      }
      if (!++c->frc)
         c->frt_tcsr |= 0x02;
   }
}

/******************************************************************************
 Time

 As in H83002.c: the other parts follow where something happens or the CPU looks at them.
******************************************************************************/

static void advance(h83334_t *c, int states)
{
   const int used = states - c->synced;
   int i;

   if (!used)
      return;
   c->synced = states;
   for (i = 0; i < 2; i++)
   {
      if (c->sci[i].tx_busy || c->sci[i].rx_busy)
         h8_sci_advance(&c->sci[i], (unsigned)i, c->pins, used, 0);
      h8_timer8_advance(&c->timer[i], timer_dividers[i], used);
   }
   h8_adc_advance(&c->adc, c->pins, used);
   advance_frt(c, used);
}

/* The end of the CPU's run. The 16-bit timer has no interrupts here. */
static void find_next(h83334_t *c)
{
   int next = h8_adc_next(&c->adc);
   int i;

   for (i = 0; i < 2; i++)
   {
      next = MIN(next, h8_sci_next(&c->sci[i]));
      next = MIN(next, h8_timer8_next(&c->timer[i], timer_dividers[i], c->timer[i].tcr));
   }
   c->cpu.wanted = next < c->left - c->synced ? c->synced + next : c->left;
}

static void wait_for(h83334_t *c, int next)
{
   if (c->cpu.skips && next < c->cpu.wanted - c->synced)
      c->cpu.wanted = c->synced + next;
}

/* Registers of a part that has a time, and the one with a bit of the timers' clocks */
#define HAS_TIME(reg) \
   (((reg) >= 0x88 && (reg) <= 0x97) || (reg) == 0xC3 || ((reg) >= 0xC8 && (reg) <= 0xDD) || ((reg) >= 0xE0 && (reg) <= 0xE9))

/******************************************************************************
 Registers
******************************************************************************/

/* The number of the port that a register is of, or 0 */
static unsigned find_port(UINT32 reg, bool *direction)
{
   /* from B0 up, with 0x10 for a direction */
   static const UINT8 ports[] =
   {
      0x11, 0x12, 1, 2, 0x13, 0x14, 3, 4, 0x15, 0x16, 5, 6, 0, 0x18, 7, 8, 0x19, 9
   };
   if (reg < 0xB0 || reg >= 0xB0 + sizeof(ports))
      return 0;
   *direction = (ports[reg - 0xB0] & 0x10) != 0;
   return ports[reg - 0xB0] & 0x0F;
}

static UINT8 read_register(h83334_t *c, UINT32 reg)
{
   bool direction;
   const unsigned number = find_port(reg, &direction);

   if (HAS_TIME(reg))
      advance(c, c->cpu.before);
   if (number)
      return direction ? 0xFF : h8_port_read(&c->port[number - 1], c->pins, number);
   if (reg >= 0x88 && reg <= 0x8D)
   {
      wait_for(c, h8_sci_next(&c->sci[1]));
      return h8_sci_read(&c->sci[1], reg - 0x88);
   }
   if (reg >= 0xD8 && reg <= 0xDD)
   {
      wait_for(c, h8_sci_next(&c->sci[0]));
      return h8_sci_read(&c->sci[0], reg - 0xD8);
   }
   if (reg >= 0xC8 && reg <= 0xCC)
   {
      if (reg == 0xCC)
         c->cpu.idle.spoiled = true;
      else
         wait_for(c, h8_timer8_next(&c->timer[0], timer_dividers[0], 0xE0));
      return h8_timer8_read(&c->timer[0], reg - 0xC8);
   }
   if (reg >= 0xD0 && reg <= 0xD4)
   {
      if (reg == 0xD4)
         c->cpu.idle.spoiled = true;
      else
         wait_for(c, h8_timer8_next(&c->timer[1], timer_dividers[1], 0xE0));
      return h8_timer8_read(&c->timer[1], reg - 0xD0);
   }
   if (reg >= 0xE0 && reg <= 0xE9)
   {
      wait_for(c, h8_adc_next(&c->adc));
      return h8_adc_read(&c->adc, reg - 0xE0);
   }
   if (reg >= 0x90 && reg <= 0x97)
      c->cpu.idle.spoiled = true;
   switch (reg)
   {
      case 0x91:
         c->frt_tcsr_read = c->frt_tcsr & 0xFE;
         return c->frt_tcsr;
      case 0x92:                                         /* the low byte is latched with the high one */
         c->frt_latch = (UINT8)c->frc;
         return (UINT8)(c->frc >> 8);
      case 0x94:
         c->frt_latch = (UINT8)c->ocr[(c->frt_tocr >> 4) & 1];
         return (UINT8)(c->ocr[(c->frt_tocr >> 4) & 1] >> 8);
      case 0x93: case 0x95:
         return c->frt_latch;
      case 0x96: return c->frt_tcr;
      case 0x97: return c->frt_tocr;
      case 0xC3: return c->stcr;
      case 0xC4: return c->syscr;
      case 0xC6: return c->iscr;
      case 0xC7: return c->ier;
   }
   return c->other[reg & 0x7F];
}

static void write_plain(h83334_t *c, UINT32 reg, UINT8 data)
{
   bool direction;
   const unsigned number = find_port(reg, &direction);

   if (number)
   {
      h8_port_t *port = &c->port[number - 1];
      if (number == 7)                                   /* only an input */
         return;
      if (direction)
         port->ddr = data | port->mask;
      else
         port->dr  = data;
      h8_port_drive(port, c->pins, number, &c->driven[number - 1]);
   }
   else if (reg >= 0x88 && reg <= 0x8D)
      h8_sci_write(&c->sci[1], reg - 0x88, data, 0);
   else if (reg >= 0xD8 && reg <= 0xDD)
      h8_sci_write(&c->sci[0], reg - 0xD8, data, 0);
   else if (reg >= 0xC8 && reg <= 0xCC)
      h8_timer8_write(&c->timer[0], reg - 0xC8, data);
   else if (reg >= 0xD0 && reg <= 0xD4)
      h8_timer8_write(&c->timer[1], reg - 0xD0, data);
   else if (reg >= 0xE0 && reg <= 0xE9)
      h8_adc_write(&c->adc, reg - 0xE0, data);
   else switch (reg)
   {
      case 0x91:                                         /* flags are cleared by a 0 after a 1 was read */
         c->frt_tcsr      = (UINT8)((c->frt_tcsr & 0xFE & (data | ~c->frt_tcsr_read)) | (data & 1));
         c->frt_tcsr_read = 0;
         break;
      case 0x92: case 0x94:
         c->frt_latch = data;
         break;
      case 0x93:
         c->frc = (UINT16)((c->frt_latch << 8) | data);
         break;
      case 0x95:
         c->ocr[(c->frt_tocr >> 4) & 1] = (UINT16)((c->frt_latch << 8) | data);
         break;
      case 0x96:
         c->frt_tcr  = data;
         break;
      case 0x97:
         c->frt_tocr = data | 0xE0;
         break;
      case 0xC3:
         c->stcr           = data;
         c->timer[0].extra = data & 1;
         c->timer[1].extra = (data >> 1) & 1;
         break;
      case 0xC4:
         c->syscr = (UINT8)((c->syscr & 0x08) | (data & ~0x08));
         break;
      case 0xC6:
         c->iscr = data;
         break;
      case 0xC7:
         c->ier  = data;
         break;
      default:
         c->other[reg & 0x7F] = data;
         break;
   }
}

static void write_register(h83334_t *c, UINT32 reg, UINT8 data)
{
   h8_check_irq(&c->cpu);
   if (HAS_TIME(reg))
   {
      advance(c, c->cpu.before);
      write_plain(c, reg, data);
      find_next(c);
   }
   else
      write_plain(c, reg, data);
}

/******************************************************************************
 Memory
******************************************************************************/

static UINT8 read8(void *object, UINT32 addr)
{
   h83334_t *c = (h83334_t *)object;

   if (addr < RAM)
   {
      if (c->cpu.skips && !c->steady(c->bus->object, addr))
         c->cpu.idle.spoiled = true;
      return bus_read8(c->bus, addr);
   }
   if (addr < REGISTERS)
      return c->ram[addr - RAM];
   return read_register(c, addr & 0xFF);
}

static UINT16 read16(void *object, UINT32 addr)
{
   const UINT8 high = read8(object, addr);
   return (UINT16)((high << 8) | read8(object, addr + 1));
}

static void write8(void *object, UINT32 addr, UINT8 data)
{
   h83334_t *c = (h83334_t *)object;

   if (addr < RAM)
   {
      if (c->cpu.skips && c->steady(c->bus->object, addr))
         h8_wrote(&c->cpu, addr, data);
      else
         c->cpu.idle.spoiled = true;
      bus_write8(c->bus, addr, data);
   }
   else if (addr < REGISTERS)
   {
      h8_wrote(&c->cpu, addr, data);
      c->ram[addr - RAM] = data;
   }
   else
   {
      c->cpu.idle.spoiled = true;
      write_register(c, addr & 0xFF, data);
   }
}

static void write16(void *object, UINT32 addr, UINT16 data)
{
   if (addr == 0xFFA8)                                   /* the watchdog's: the high byte says which */
   {
      ((h83334_t *)object)->cpu.idle.spoiled = true;
      ((h83334_t *)object)->other[0x28 + (data >> 8 == 0x5A ? 1 : 0)] = (UINT8)data;
      return;
   }
   write8(object, addr, (UINT8)(data >> 8));
   write8(object, addr + 1, (UINT8)data);
}

/******************************************************************************
 Interface
******************************************************************************/

int h83334_run(h83334_t *c, int states)
{
   int done = 0;

   while (done < states)
   {
      int used;

      /* What a loop waits for can have come */
      h8_forget_idle(&c->cpu);
      c->synced = 0;
      c->left   = states - done;
      find_next(c);
      used = h8_run(&c->cpu, c->cpu.wanted);
      advance(c, used);
      h8_check_irq(&c->cpu);
      done += used;
   }
   c->cpu.before = 0;
   c->synced     = 0;
   return done;
}

void h83334_serial_in(h83334_t *c, unsigned channel, UINT8 data)
{
   h8_sci_receive(&c->sci[channel], data);
   h8_check_irq(&c->cpu);
}

void h83334_init(h83334_t *c, const bus_t *bus, const h8_pins_t *pins, const UINT8 *rom, UINT32 rom_size)
{
   h8_bus_t inside;

   memset(c, 0, sizeof(*c));
   c->bus          = bus;
   c->pins         = pins;
   inside.object   = c;
   inside.read8    = read8;
   inside.read16   = read16;
   inside.write8   = write8;
   inside.write16  = write16;
   inside.take_irq = take_irq;
   h8_init(&c->cpu, &inside, rom, rom_size < RAM ? rom_size : RAM, false);
}

void h83334_skip_idle(h83334_t *c, bool (*steady)(void *object, UINT32 addr))
{
   c->steady    = steady;
   c->cpu.skips = steady != NULL;
}

/* The RAM is not cleared */
void h83334_reset(h83334_t *c)
{
   unsigned i;

   for (i = 0; i < 2; i++)
   {
      h8_sci_reset(&c->sci[i]);
      h8_timer8_reset(&c->timer[i]);
      c->ocr[i] = 0xFFFF;
   }
   h8_adc_reset(&c->adc);
   c->frt_prescale  = 0;
   c->frc           = 0;
   c->frt_latch     = 0;
   c->frt_tcsr      = 0;
   c->frt_tcsr_read = 0;
   c->frt_tcr       = 0;
   c->frt_tocr      = 0xE0;
   c->stcr          = 0;
   c->syscr         = 0x09;
   c->iscr          = 0;
   c->ier           = 0;
   memset(c->port, 0, sizeof(c->port));
   c->port[4].ddr   = 0xF8;
   c->port[4].mask  = 0xF8;
   c->port[7].ddr   = 0x80;
   c->port[7].mask  = 0x80;
   for (i = 0; i < 9; i++)
   {
      c->driven[i] = 0xFFFF;
      h8_port_drive(&c->port[i], c->pins, i + 1, &c->driven[i]);
   }
   h8_reset(&c->cpu);
}

#define STATE_SIZE (offsetof(h83334_t, cpu) + offsetof(h8_t, bus))

void h83334_save_state(const h83334_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, STATE_SIZE);
}

void h83334_load_state(h83334_t *c, blockfile_t *file, const char *name)
{
   if (blockfile_find_block(file, name) && blockfile_read(file, c, STATE_SIZE))
      h8_check_irq(&c->cpu);
}
