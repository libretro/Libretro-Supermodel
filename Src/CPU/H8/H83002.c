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
 * H83002.c
 *
 * See H83002.h. There is RAM from FFFD10 and registers from FFFF10 up, and all else is outside of the chip.
 *
 * Based on original work by Olivier Galibert in MAME. Portions Copyright (c) Olivier Galibert, used under the
 * BSD 3-Clause License.
 */

#include <stddef.h>
#include <string.h>

#include "H83002.h"

#define RAM       0xFFFD10
#define REGISTERS 0xFFFF10

#define VECTOR_IRQ0   12
#define VECTOR_ADC    23
#define VECTOR_TIMERS 24
#define VECTOR_SERIAL 52

static const UINT8 port_numbers[H83002_PORTS] = { 4, 6, 7, 8, 9, 0xA, 0xB };
static const UINT8 timer_registers[5]         = { 0x64, 0x6E, 0x78, 0x82, 0x92 };

/******************************************************************************
 Interrupts
******************************************************************************/

/* The bit of ICRA, and from 8 up of ICRB, that a vector has its priority from */
static unsigned priority_bit(unsigned vector)
{
   if (vector < 16)
      return (vector == 15 ? 2 : vector - 12) ^ 7;
   return (vector / 4 - 1) ^ 7;
}

static int take_irq(void *object, UINT8 ccr)
{
   h83002_t *c            = (h83002_t *)object;
   const unsigned masked  = ccr & (c->syscr & 8 ? H8_FLAG_I : H8_FLAG_I | H8_FLAG_UI);
   const unsigned icr     = (unsigned)(c->icrb << 8) | c->icra;
   const unsigned pins    = c->isr & c->ier & 0x3F;
   bool only_high         = false;
   int best               = -1;
   unsigned requests, vector, i;

   if (c->syscr & 8)
   {
      if (masked)
         return -1;
   }
   else if (masked == (H8_FLAG_I | H8_FLAG_UI))
      return -1;
   else
      only_high = (masked & H8_FLAG_I) != 0;

/* the first of the high ones, or else of the others */
#define REQUESTS(bits, first) \
   for (requests = (bits), vector = (first); requests; requests >>= 1, vector++) \
      if (requests & 1) \
      { \
         if ((icr >> priority_bit(vector)) & 1) \
         { \
            best = (int)vector; \
            goto found; \
         } \
         if (best < 0) \
            best = (int)vector; \
      }

   REQUESTS(pins, VECTOR_IRQ0)
   REQUESTS(h8_adc_requests(&c->adc) ? 1u : 0u, VECTOR_ADC)
   for (i = 0; i < 5; i++)
      REQUESTS(h8_timer16_requests(&c->timer[i]), VECTOR_TIMERS + 4 * i)
   for (i = 0; i < 2; i++)
      REQUESTS(h8_sci_requests(&c->sci[i]), VECTOR_SERIAL + 4 * i)
#undef REQUESTS
   if (only_high)
      return -1;

found:
   if (best >= VECTOR_IRQ0 && best < VECTOR_IRQ0 + 6)
   {
      const UINT8 mask = (UINT8)(1 << (best - VECTOR_IRQ0));
      if ((c->iscr & mask) || !(c->irq_pins & mask))
         c->isr &= (UINT8)~mask;
   }
   return best;
}

void h83002_set_irq(h83002_t *c, unsigned line, bool low)
{
   const UINT8 mask = (UINT8)(1 << line);

   /* by the edge or the level */
   if (low && (!(c->iscr & mask) || !(c->irq_pins & mask)))
      c->isr |= mask;
   if (low)
      c->irq_pins |= mask;
   else
      c->irq_pins &= (UINT8)~mask;
   h8_check_irq(&c->cpu);
}

/******************************************************************************
 Time

 The CPU runs up to where something happens in the other parts of the chip. They only follow then, or if it
 looks at one of them.
******************************************************************************/

/* They are where the CPU is at the start of the instruction, or @states of its run */
static void advance(h83002_t *c, int states)
{
   const int used = states - c->synced;
   int i;

   if (!used)
      return;
   c->synced = states;
   for (i = 0; i < 2; i++)
      if (c->sci[i].tx_busy || c->sci[i].rx_busy)
         h8_sci_advance(&c->sci[i], (unsigned)i, c->pins, used, c->serial_bit[i]);
   for (i = 0; i < 5; i++)
      if ((c->tstr >> i) & 1)
         h8_timer16_advance(&c->timer[i], used);
   h8_adc_advance(&c->adc, c->pins, used);
}

/* The end of the CPU's run */
static void find_next(h83002_t *c)
{
   int next = h8_adc_next(&c->adc);
   int i;

   for (i = 0; i < 2; i++)
      next = MIN(next, h8_sci_next(&c->sci[i]));
   for (i = 0; i < 5; i++)
      if ((c->tstr >> i) & 1)
         next = MIN(next, h8_timer16_next(&c->timer[i], c->timer[i].tier));
   c->cpu.wanted = next < c->wanted - c->elapsed - c->synced ? c->synced + next : c->wanted - c->elapsed;
}

/* A register is read that stays as it is up to then, from now on. A loop that waits for it can be skipped up to there. */
static void wait_for(h83002_t *c, int next)
{
   if (c->cpu.skips && next < c->cpu.wanted - c->synced)
      c->cpu.wanted = c->synced + next;
}

/* Registers of a part that has a time */
#define HAS_TIME(reg) (((reg) >= 0x60 && (reg) <= 0xBD) || ((reg) >= 0xE0 && (reg) <= 0xE9))

/******************************************************************************
 Registers
******************************************************************************/

/* The port that a register is of, or NULL */
static h8_port_t *find_port(h83002_t *c, UINT32 reg, bool *direction)
{
   static const struct { UINT8 reg, port, direction; } ports[] =
   {
      { 0xC5, 0, 1 }, { 0xC7, 0, 0 }, { 0xC9, 1, 1 }, { 0xCB, 1, 0 }, { 0xCD, 3, 1 }, { 0xCE, 2, 0 }, { 0xCF, 3, 0 },
      { 0xD0, 4, 1 }, { 0xD1, 5, 1 }, { 0xD2, 4, 0 }, { 0xD3, 5, 0 }, { 0xD4, 6, 1 }, { 0xD6, 6, 0 }
   };
   unsigned i;

   if (reg >= 0xC5 && reg <= 0xD6)
      for (i = 0; i < sizeof(ports) / sizeof(ports[0]); i++)
         if (ports[i].reg == reg)
         {
            *direction = ports[i].direction != 0;
            return &c->port[ports[i].port];
         }
   return NULL;
}

static void drive_port(h83002_t *c, unsigned i)
{
   h8_port_drive(&c->port[i], c->pins, port_numbers[i], &c->driven[i]);
}

/* The timer that a register is of, and which one it is there, or NULL */
static h8_timer16_t *find_timer(h83002_t *c, UINT32 reg, unsigned *offset)
{
   int i;

   if (reg < 0x64 || reg >= 0xA0 || reg == 0x90 || reg == 0x91)
      return NULL;
   for (i = 4; reg < timer_registers[i]; i--)
      ;
   *offset = reg - timer_registers[i];
   return &c->timer[i];
}

/* Those with one byte that nothing happens with but that it is kept, and the bits of it that are always 1 */
static UINT8 *find_plain(h83002_t *c, UINT32 reg, UINT8 *ones)
{
   *ones = 0;
   switch (reg)
   {
      case 0x60: *ones = 0xE0; return &c->tstr;
      case 0x61: *ones = 0xE0; return &c->tsnc;
      case 0x62: *ones = 0x80; return &c->tmdr;
      case 0x63: *ones = 0xC0; return &c->tfcr;
      case 0x90: *ones = 0xC0; return &c->toer;
      case 0x91: *ones = 0xEC; return &c->tocr;
      case 0xF2: return &c->syscr;
      case 0xF4: return &c->iscr;
      case 0xF5: return &c->ier;
      case 0xF8: return &c->icra;
      case 0xF9: return &c->icrb;
      default:   return &c->other[reg];
   }
}

static UINT8 read_register(h83002_t *c, UINT32 reg)
{
   h8_timer16_t *timer;
   h8_port_t *port;
   bool direction;
   unsigned offset;
   UINT8 ones;

   if (HAS_TIME(reg))
      advance(c, c->cpu.before);
   port = find_port(c, reg, &direction);
   if (port)
      return direction ? 0xFF : h8_port_read(port, c->pins, port_numbers[port - c->port]);
   timer = find_timer(c, reg, &offset);
   if (timer)
   {
      UINT16 word;
      if (offset < 4)
      {
         if (offset == 3 && (c->tstr >> (timer - c->timer) & 1))
            wait_for(c, h8_timer16_next(timer, 7));
         return h8_timer16_read8(timer, offset);
      }
      if (offset < 6)
         c->cpu.idle.spoiled = true;
      word = *h8_timer16_word(timer, (offset - 4) >> 1);
      return (UINT8)(offset & 1 ? word : word >> 8);
   }
   if (reg >= 0xB0 && reg <= 0xB5)
   {
      wait_for(c, h8_sci_next(&c->sci[0]));
      return h8_sci_read(&c->sci[0], reg - 0xB0);
   }
   if (reg >= 0xB8 && reg <= 0xBD)
   {
      wait_for(c, h8_sci_next(&c->sci[1]));
      return h8_sci_read(&c->sci[1], reg - 0xB8);
   }
   if (reg >= 0xE0 && reg <= 0xE9)
   {
      wait_for(c, h8_adc_next(&c->adc));
      return h8_adc_read(&c->adc, reg - 0xE0);
   }
   if (reg == 0xF6)
   {
      c->isr_read = c->isr;
      return c->isr;
   }
   return *find_plain(c, reg, &ones);
}

static void write_plain(h83002_t *c, UINT32 reg, UINT8 data)
{
   h8_timer16_t *timer;
   h8_port_t *port;
   bool direction;
   unsigned offset;
   UINT8 ones, *plain;

   port = find_port(c, reg, &direction);
   if (port)
   {
      if (reg == 0xCE)                                   /* only an input */
         return;
      if (direction)
         port->ddr = data;
      else
         port->dr  = data;
      drive_port(c, (unsigned)(port - c->port));
      return;
   }
   timer = find_timer(c, reg, &offset);
   if (timer)
   {
      if (offset < 4)
         h8_timer16_write8(timer, offset, data);
      else
      {
         UINT16 *word = h8_timer16_word(timer, (offset - 4) >> 1);
         *word        = (UINT16)(offset & 1 ? (*word & 0xFF00) | data : (*word & 0x00FF) | (data << 8));
      }
   }
   else if (reg >= 0xB0 && reg <= 0xB5)
      h8_sci_write(&c->sci[0], reg - 0xB0, data, c->serial_bit[0]);
   else if (reg >= 0xB8 && reg <= 0xBD)
      h8_sci_write(&c->sci[1], reg - 0xB8, data, c->serial_bit[1]);
   else if (reg >= 0xE0 && reg <= 0xE9)
      h8_adc_write(&c->adc, reg - 0xE0, data);
   else if (reg == 0xF6)                                 /* a low level sets its flag again */
      c->isr = (c->isr & data) | (c->irq_pins & ~c->iscr & 0x3F);
   else
   {
      plain  = find_plain(c, reg, &ones);
      *plain = data | ones;
      if (reg == 0xF2)
         c->cpu.exception_mask = data & 8 ? H8_FLAG_I : H8_FLAG_I | H8_FLAG_UI;
   }
}

static void write_register(h83002_t *c, UINT32 reg, UINT8 data)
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

/* Words of the timers are read and written as such */
static UINT16 *find_timer_word(h83002_t *c, UINT32 reg)
{
   unsigned offset;
   h8_timer16_t *timer = find_timer(c, reg, &offset);

   if (!timer || offset < 4 || offset >= (timer - c->timer >= 3 ? 14u : 10u))
      return NULL;
   return h8_timer16_word(timer, (offset - 4) >> 1);
}

/******************************************************************************
 Memory
******************************************************************************/

/* What a wait can't be in */
#define READ_OUTSIDE(c, addr) \
   if ((c)->cpu.skips && !(c)->steady((c)->bus->object, addr)) \
      (c)->cpu.idle.spoiled = true

#define WRITE_OUTSIDE(c, addr, data) \
   if ((c)->cpu.skips && (c)->steady((c)->bus->object, addr)) \
      h8_wrote(&(c)->cpu, addr, data); \
   else \
      (c)->cpu.idle.spoiled = true

static UINT8 read8(void *object, UINT32 addr)
{
   h83002_t *c = (h83002_t *)object;

   if (addr < RAM)
   {
      READ_OUTSIDE(c, addr);
      return bus_read8(c->bus, addr);
   }
   if (addr < REGISTERS)
      return c->ram[addr - RAM];
   return read_register(c, addr & 0xFF);
}

static UINT16 read16(void *object, UINT32 addr)
{
   h83002_t *c = (h83002_t *)object;
   const UINT16 *word;
   UINT8 high;

   if (addr < RAM)
   {
      READ_OUTSIDE(c, addr);
      return bus_read16(c->bus, addr);
   }
   if (addr < REGISTERS)
   {
      const UINT8 *ram = &c->ram[addr - RAM];
      return (UINT16)((ram[0] << 8) | ram[1]);
   }
   word = find_timer_word(c, addr & 0xFF);
   if (word)
   {
      c->cpu.idle.spoiled = true;
      advance(c, c->cpu.before);
      return *word;
   }
   high = read_register(c, addr & 0xFF);
   return (UINT16)((high << 8) | read_register(c, (addr & 0xFF) + 1));
}

static void write8(void *object, UINT32 addr, UINT8 data)
{
   h83002_t *c = (h83002_t *)object;

   if (addr < RAM)
   {
      WRITE_OUTSIDE(c, addr, data);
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
   h83002_t *c = (h83002_t *)object;
   UINT16 *word;

   if (addr < RAM)
   {
      WRITE_OUTSIDE(c, addr, data);
      bus_write16(c->bus, addr, data);
      return;
   }
   if (addr < REGISTERS)
   {
      h8_wrote(&c->cpu, addr, data);
      c->ram[addr - RAM]     = (UINT8)(data >> 8);
      c->ram[addr - RAM + 1] = (UINT8)data;
      return;
   }
   c->cpu.idle.spoiled = true;
   addr               &= 0xFF;
   if (addr == 0xA8 || addr == 0xAA)                     /* the watchdog's: the high byte says which */
   {
      c->other[addr + (data >> 8 == 0x5A ? 1 : 0)] = (UINT8)data;
      return;
   }
   word = find_timer_word(c, addr);
   if (word)
   {
      advance(c, c->cpu.before);
      *word = data;
      find_next(c);
      return;
   }
   write_register(c, addr, (UINT8)(data >> 8));
   write_register(c, addr + 1, (UINT8)data);
}

/******************************************************************************
 Interface
******************************************************************************/

int h83002_run(h83002_t *c, int states)
{
   c->wanted = states;
   while (c->elapsed < states)
   {
      int used;

      /* What a loop waits for can have come */
      h8_forget_idle(&c->cpu);
      c->synced = 0;
      find_next(c);
      used = h8_run(&c->cpu, c->cpu.wanted);
      advance(c, used);
      h8_check_irq(&c->cpu);
      c->elapsed   += used;
      c->cpu.before = 0;
   }
   states     = c->elapsed;
   c->elapsed = 0;
   c->synced  = 0;
   return states;
}

void h83002_trigger_adc(h83002_t *c)
{
   h8_adc_trigger(&c->adc);
   h8_check_irq(&c->cpu);
}

void h83002_serial_in(h83002_t *c, unsigned channel, UINT8 data)
{
   h8_sci_receive(&c->sci[channel], data);
   h8_check_irq(&c->cpu);
}

void h83002_init(h83002_t *c, const bus_t *bus, const h8_pins_t *pins, const UINT8 *rom, UINT32 rom_size,
      int serial_bit0, int serial_bit1)
{
   h8_bus_t inside;

   memset(c, 0, sizeof(*c));
   c->bus           = bus;
   c->pins          = pins;
   c->serial_bit[0] = serial_bit0;
   c->serial_bit[1] = serial_bit1;
   inside.object    = c;
   inside.read8     = read8;
   inside.read16    = read16;
   inside.write8    = write8;
   inside.write16   = write16;
   inside.take_irq  = take_irq;
   h8_init(&c->cpu, &inside, rom, rom_size, true);
}

void h83002_skip_idle(h83002_t *c, bool (*steady)(void *object, UINT32 addr))
{
   c->steady    = steady;
   c->cpu.skips = steady != NULL;
}

/* The RAM is not cleared, and the pins stay as they are */
void h83002_reset(h83002_t *c)
{
   unsigned i;

   c->iscr     = 0;
   c->ier      = 0;
   c->isr      = 0;
   c->isr_read = 0;
   c->icra     = 0;
   c->icrb     = 0;
   c->syscr    = 0x09;
   c->tstr     = 0xE0;
   c->tsnc     = 0xE0;
   c->tmdr     = 0x98;
   c->tfcr     = 0xC0;
   c->toer     = 0xFF;
   c->tocr     = 0xFF;
   c->other[0xDA] = 0;
   for (i = 0; i < 2; i++)
      h8_sci_reset(&c->sci[i]);
   for (i = 0; i < 5; i++)
      h8_timer16_reset(&c->timer[i]);
   h8_adc_reset(&c->adc);
   memset(c->port, 0, sizeof(c->port));
   c->port[1].ddr  = 0x80;
   c->port[1].mask = 0x80;
   c->port[3].ddr  = 0xF0;
   c->port[3].mask = 0xE0;
   c->port[4].mask = 0xC0;
   for (i = 0; i < H83002_PORTS; i++)
   {
      c->driven[i] = 0xFFFF;
      drive_port(c, i);
   }
   c->cpu.exception_mask = H8_FLAG_I;
   h8_reset(&c->cpu);
}

#define STATE_SIZE (offsetof(h83002_t, cpu) + offsetof(h8_t, bus))

void h83002_save_state(const h83002_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, STATE_SIZE);
}

void h83002_load_state(h83002_t *c, blockfile_t *file, const char *name)
{
   if (blockfile_find_block(file, name) && blockfile_read(file, c, STATE_SIZE))
      h8_check_irq(&c->cpu);
}
