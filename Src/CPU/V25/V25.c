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
 * V25.c
 *
 * NEC V25: see V25.h.
 *
 * The bank of registers that is in use is part of its RAM, 32 bytes of it. Cycles are NEC's, and those of a word in
 * memory are for a bus of 8 bits. What is read ahead while instructions run is counted, but not when it is read.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "V25.h"

/* Places in a bank, of 16 bits */
enum { VECTOR_PC = 0x02, SAVED_PSW = 0x04, SAVED_PC = 0x06, DS0 = 0x08, SS = 0x0A, PS = 0x0C, DS1 = 0x0E,
       IY = 0x10, IX = 0x12, BP = 0x14, SP = 0x16, BW = 0x18, DW = 0x1A, CW = 0x1C, AW = 0x1E };
/* and of 8 */
enum { BL = 0x18, BH, DL, DH, CL, CH, AL, AH };

static const UINT8 words[8] = { AW, CW, DW, BW, SP, BP, IX, IY };
static const UINT8 bytes[8] = { AL, CL, DL, BL, AH, CH, DH, BH };

/* Sources of interrupts */
enum
{
   BRK    = 0,      INTR   = 1,       NMI    = 1 << 1,  INTTU0 = 1 << 2,  INTTU1 = 1 << 3,  INTTU2 = 1 << 4,
   INTD0  = 1 << 5, INTD1  = 1 << 6,  INTP0  = 1 << 7,  INTP1  = 1 << 8,  INTP2  = 1 << 9,  INTSER0 = 1 << 10,
   INTSR0 = 1 << 11, INTST0 = 1 << 12, INTSER1 = 1 << 13, INTSR1 = 1 << 14, INTST1 = 1 << 15, INTTB = 1 << 16,
   BRKN   = 1 << 17, BRKS  = 1 << 18
};
enum { OF_TIMERS = 0, OF_DMA, OF_PINS, OF_SERIAL0, OF_SERIAL1 };
enum { VECTOR_DIVIDE = 0, VECTOR_TRAP = 1, VECTOR_NMI = 2, VECTOR_OVERFLOW = 4, VECTOR_CHKIND = 5 };

/* All but INTR and NMI, the first of them first */
static const struct { UINT32 source; UINT8 vector, group; } sources[] =
{
   { INTTU0,  28, OF_TIMERS  }, { INTTU1, 29, OF_TIMERS  }, { INTTU2, 30, OF_TIMERS  },
   { INTD0,   20, OF_DMA     }, { INTD1,  21, OF_DMA     },
   { INTP0,   24, OF_PINS    }, { INTP1,  25, OF_PINS    }, { INTP2,  26, OF_PINS    },
   { INTSER0, 12, OF_SERIAL0 }, { INTSR0, 13, OF_SERIAL0 }, { INTST0, 14, OF_SERIAL0 },
   { INTSER1, 16, OF_SERIAL1 }, { INTSR1, 17, OF_SERIAL1 }, { INTST1, 18, OF_SERIAL1 }
};
#define VECTOR_TIME_BASE 31
#define NO_DMA           2
#define QUEUE            6
#define QUEUE_CYCLES     2
#define MAX_PREFIXES     64

#define BYTE(c, r)          ((c)->ram[(c)->bank + (r)])
#define WORD(c, r)          ((UINT16)((c)->ram[(c)->bank + (r)] | (c)->ram[(c)->bank + (r) + 1] << 8))
#define CLK(c, n)           ((c)->spent += (n), (c)->cycles -= (n))

#define CF(c)               ((c)->carry != 0)
#define ZF(c)               ((c)->not_zero == 0)
#define SF(c)               ((c)->sign < 0)
#define OF(c)               ((c)->overflow != 0)
#define AF(c)               ((c)->aux != 0)
#define PF(c)               ((c)->parity_of[(c)->parity & 0xFF])

static INLINE void set_word(v25_t *c, unsigned reg, UINT32 data)
{
   c->ram[c->bank + reg]     = (UINT8)data;
   c->ram[c->bank + reg + 1] = (UINT8)(data >> 8);
}

static INLINE UINT16 bank_word(const v25_t *c, unsigned at)
{
   return (UINT16)(c->ram[at] | c->ram[at + 1] << 8);
}

static INLINE void set_bank_word(v25_t *c, unsigned at, UINT32 data)
{
   c->ram[at]     = (UINT8)data;
   c->ram[at + 1] = (UINT8)(data >> 8);
}


/* Timers */

static void set_timer(v25_t *c, int n, INT64 clocks, UINT32 source, INT64 period)
{
   v25_timer_t *t = &c->timers[n];

   t->on     = true;
   t->left   = MAX(clocks, 1);
   t->period = period;
   t->passed = 0;
   t->source = source;
}

static UINT16 read_count1(const v25_t *c)
{
   if ((c->control1 & 0x80) && c->timers[2].on)
   {
      const INT64 ticks = c->timers[2].passed / (c->divider * (c->control1 & 0x40 ? 128 : 6));
      return (UINT16)(c->count1 - MIN(ticks, c->count1));
   }
   return c->count1;
}

static void write_count1(v25_t *c, UINT16 data)
{
   c->count1 = data;
   if (c->control1 & 0x80)
      set_timer(c, 2, (INT64)c->divider * ((INT64)data + 1) * (c->control1 & 0x40 ? 128 : 6), INTTU2, 0);
}

static void write_control0(v25_t *c, UINT8 data)
{
   c->control0     = data;
   c->timers[1].on = false;
   if (data & 1)                         /* Each of them does it once */
   {
      c->timers[0].on = false;
      if ((data & 0x80) && c->count0)
         set_timer(c, 0, (INT64)c->divider * c->count0 * (data & 0x40 ? 128 : 12), INTTU0, 0);
      if ((data & 0x20) && c->modulo0)
         set_timer(c, 1, (INT64)c->divider * c->modulo0 * (data & 0x10 ? 128 : 12), INTTU1, 0);
   }
   else if (data & 0x80)
   {
      const INT64 clocks = (INT64)c->divider * ((INT64)c->modulo0 + 1) * (data & 0x40 ? 128 : 6);
      set_timer(c, 0, clocks, INTTU0, clocks);
      c->count0 = c->modulo0;
   }
   else
      c->timers[0].on = false;
}

static void write_control1(v25_t *c, UINT8 data)
{
   c->count1   = read_count1(c);
   c->control1 = data & 0xC0;
   if (data & 0x80)
      write_count1(c, c->modulo1);
   else
      c->timers[2].on = false;
}

static void set_time_base(v25_t *c)
{
   const INT64 clocks = (INT64)c->divider << c->time_base;
   set_timer(c, 3, clocks, INTTB, clocks);
}

static void run_timers(v25_t *c, INT64 clocks)
{
   int n;

   for (n = 0; n < V25_TIMERS; n++)
   {
      v25_timer_t *t = &c->timers[n];

      if (!t->on)
         continue;
      t->passed += clocks;
      t->left   -= clocks;
      while (t->on && t->left <= 0)
      {
         UINT32 source = t->source;

         if (t->period > 0)
         {
            t->passed = -t->left;
            t->left  += t->period;
         }
         else
            t->on     = false;
         if (source == INTTU2)
         {
            write_count1(c, c->modulo1);
            if (!(c->control0 & 1))      /* Else that is of the other timer */
               source |= INTTU1;
         }
         c->pending  |= source;
      }
   }
}


/* Registers of the chip, from 100 on */

static const struct { UINT8 reg, group; UINT32 source; } controls[] =
{
   { 0x4C, OF_PINS,    INTP0   }, { 0x4D, 0xFF, INTP1  }, { 0x4E, 0xFF, INTP2  },
   { 0x6C, OF_SERIAL0, INTSER0 }, { 0x6D, 0xFF, INTSR0 }, { 0x6E, 0xFF, INTST0 },
   { 0x7C, OF_SERIAL1, INTSER1 }, { 0x7D, 0xFF, INTSR1 }, { 0x7E, 0xFF, INTST1 },
   { 0x9C, OF_TIMERS,  INTTU0  }, { 0x9D, 0xFF, INTTU1 }, { 0x9E, 0xFF, INTTU2 },
   { 0xAC, OF_DMA,     INTD0   }, { 0xAD, 0xFF, INTD1  }, { 0xEC, 0xFF, INTTB  }
};

static int find_control(unsigned reg)
{
   int i;

   for (i = 0; i < (int)ARRAY_SIZE(controls); i++)
      if (controls[i].reg == reg)
         return i;
   return -1;
}

static UINT32 set_bits(UINT32 value, UINT32 bits, bool on)
{
   return on ? value | bits : value & ~bits;
}

/* What of a serial port stays as it was written: the place in @serial, 0 if it is not there */
static const UINT8 serial_masks[16] = { 0, 0, 0, 0, 0, 0xF7, 0xF7, 0, 0xFF, 0x0F, 0xFF, 0, 0, 0, 0, 0 };

static UINT8 read_register(const v25_t *c, unsigned reg)
{
   const int control = find_control(reg);

   if (control >= 0)
   {
      const UINT32 source = controls[control].source;
      return (UINT8)((c->pending & source ? 0x80 : 0) | (c->enabled & source ? 0 : 0x40) | (c->macro & source ? 0x20 : 0)
            | (c->switches & source ? 0x10 : 0) | (controls[control].group == 0xFF ? 7 : c->priority[controls[control].group]));
   }
   if ((reg & 0xE0) == 0x60)
   {
      if ((reg & 15) == 0x0B)
         return 0x80;
      return serial_masks[reg & 15] ? c->serial[reg >> 4 & 1][reg & 7] : 0;
   }
   switch (reg)
   {
      case 0x00: case 0x10: case 0x38:   /* Ports, with nothing on them */
         return 0xFF;
      case 0x08:
         return (UINT8)(0xF0 | !c->line[V25_NMI] | !c->line[V25_INTP0] << 1 | !c->line[V25_INTP1] << 2
               | !c->line[V25_INTP2] << 3);
      case 0x40:
         return c->edges;
      case 0x44: case 0x45: case 0x46:
         return c->services[reg - 0x44];
      case 0x80:
         return (UINT8)c->count0;
      case 0x81:
         return (UINT8)(c->count0 >> 8);
      case 0x82:
         return (UINT8)c->modulo0;
      case 0x83:
         return (UINT8)(c->modulo0 >> 8);
      case 0x88:
         return (UINT8)read_count1(c);
      case 0x89:
         return (UINT8)(read_count1(c) >> 8);
      case 0x8A:
         return (UINT8)c->modulo1;
      case 0x8B:
         return (UINT8)(c->modulo1 >> 8);
      case 0x90:
         return c->control0;
      case 0x91:
         return c->control1;
      case 0x94: case 0x95: case 0x96:
         return c->services[reg - 0x94 + 4];
      case 0xA0: case 0xA2:
         return c->dma_control[reg >> 1 & 1];
      case 0xA1: case 0xA3:
         return c->dma_mode[reg >> 1 & 1];
      case 0xE1:
         return c->refresh;
      case 0xE8:
         return (UINT8)c->wait_control;
      case 0xE9:
         return (UINT8)(c->wait_control >> 8);
      case 0xEA:
         return (UINT8)(c->f0 << 3 | c->f1 << 5);
      case 0xEB:
         return (UINT8)((c->ram_enabled ? 0x40 : 0) | (c->time_base == 13 ? 4 : c->time_base == 16 ? 8 : c->time_base == 20 ? 12 : 0)
               | (c->divider == 4 ? 1 : c->divider == 8 ? 2 : 0));
      case 0xEF:
         return c->requested;
      case 0xFC:
         return c->in_service;
      case 0xFF:
         return (UINT8)(c->registers_at >> 12);
      default:
         break;
   }
   return 0;
}

static void write_register(v25_t *c, unsigned reg, UINT8 data)
{
   const int control = find_control(reg);

   if (control >= 0)
   {
      const UINT32 source = controls[control].source;

      if (controls[control].group != 0xFF)
         c->priority[controls[control].group] = data & 7;
      if (source == INTTB)
         data &= 0xC0;
      else if (source == INTSER0 || source == INTSER1)
         data &= 0xD0;
      c->pending  = set_bits(c->pending,  source, (data & 0x80) != 0);
      c->enabled  = set_bits(c->enabled,  source, !(data & 0x40));
      c->macro    = set_bits(c->macro,    source, (data & 0x20) != 0);
      c->switches = set_bits(c->switches, source, (data & 0x10) != 0);
      return;
   }
   if ((reg & 0xE0) == 0x60)
   {
      if (serial_masks[reg & 15])
         c->serial[reg >> 4 & 1][reg & 7] = data & serial_masks[reg & 15];
      return;
   }
   switch (reg)
   {
      case 0x40:
         c->edges        = data & 0x55;
         break;
      case 0x44: case 0x45: case 0x46:
         c->services[reg - 0x44] = data & 0xF7;
         break;
      case 0x80:
         c->count0       = (UINT16)((c->count0 & 0xFF00) | data);
         break;
      case 0x81:
         c->count0       = (UINT16)((c->count0 & 0xFF) | data << 8);
         break;
      case 0x82:
         c->modulo0      = (UINT16)((c->modulo0 & 0xFF00) | data);
         break;
      case 0x83:
         c->modulo0      = (UINT16)((c->modulo0 & 0xFF) | data << 8);
         break;
      case 0x88:
         write_count1(c, (UINT16)((c->count1 & 0xFF00) | data));
         break;
      case 0x89:
         write_count1(c, (UINT16)((c->count1 & 0xFF) | data << 8));
         break;
      case 0x8A:
         c->modulo1      = (UINT16)((c->modulo1 & 0xFF00) | data);
         break;
      case 0x8B:
         c->modulo1      = (UINT16)((c->modulo1 & 0xFF) | data << 8);
         break;
      case 0x90:
         write_control0(c, data);
         break;
      case 0x91:
         write_control1(c, data);
         break;
      case 0x94: case 0x95: case 0x96:
         c->services[reg - 0x94 + 4] = data & 0xF7;
         break;
      case 0xA0: case 0xA2:
         c->dma_control[reg >> 1 & 1] = data & 0x33;
         break;
      case 0xA1: case 0xA3:
         c->dma_mode[reg >> 1 & 1]    = data & 0xFC;
         break;
      case 0xE1:
         c->refresh      = data;
         break;
      case 0xE8:
         c->wait_control = (UINT16)((c->wait_control & 0xFF00) | data);
         break;
      case 0xE9:
         c->wait_control = (UINT16)((c->wait_control & 0xFF) | data << 8);
         break;
      case 0xEA:
         c->f0           = data >> 3 & 1;
         c->f1           = data >> 5 & 1;
         break;
      case 0xEB:
      {
         static const UINT8 time_bases[4] = { 10, 13, 16, 20 };
         static const UINT8 dividers[4]   = { 2, 4, 8, 8 };

         c->ram_enabled  = data >> 6 & 1;
         c->time_base    = time_bases[data >> 2 & 3];
         c->divider      = dividers[data & 3];
         set_time_base(c);
         break;
      }
      case 0xFF:
         c->registers_at = (UINT32)data << 12 | 0xE00;
         break;
      default:
         break;
   }
}


/* Memory. Its own RAM and registers are over 512 bytes of it, and the last byte is one of them in any case. */

#define IS_OWN(c, addr) (((addr) & 0xFFE00) == (c)->registers_at && ((c)->ram_enabled || ((addr) & 0x100)))

static INLINE UINT8 read_bus(const v25_t *c, UINT32 addr)
{
   const UINT8 *page = c->pages[addr >> 16 & 15];
   return page ? page[addr & 0xFFFF] : bus_read8(c->bus, addr & 0xFFFFF);
}

static UINT8 read_own(const v25_t *c, UINT32 addr)
{
   return addr & 0x100 ? read_register(c, addr & 0xFF) : c->ram[addr & 0xFF];
}

static void write_own(v25_t *c, UINT32 addr, UINT8 data)
{
   if (addr & 0x100)
      write_register(c, addr & 0xFF, data);
   else
      c->ram[addr & 0xFF] = data;
}

static UINT8 read_byte(const v25_t *c, UINT32 addr)
{
   if (IS_OWN(c, addr) || addr == 0xFFFFF)
      return read_own(c, addr);
   return read_bus(c, addr);
}

static void write_byte(v25_t *c, UINT32 addr, UINT8 data)
{
   if (IS_OWN(c, addr) || addr == 0xFFFFF)
      write_own(c, addr, data);
   else
      bus_write8(c->bus, addr & 0xFFFFF, data);
}

static UINT16 read_word(const v25_t *c, UINT32 addr)
{
   const UINT8 low = addr == 0xFFFFE ? read_bus(c, addr) : read_byte(c, addr);
   return (UINT16)(low | read_byte(c, addr + 1) << 8);
}

static void write_word(v25_t *c, UINT32 addr, UINT16 data)
{
   /* All of a register of 16 bits at once */
   if (!(addr & 1) && IS_OWN(c, addr) && (addr & 0x1FF) == 0x188)
   {
      write_count1(c, data);
      return;
   }
   if (addr == 0xFFFFE)
      bus_write8(c->bus, addr, (UINT8)data);
   else
      write_byte(c, addr, (UINT8)data);
   write_byte(c, addr + 1, (UINT8)(data >> 8));
}

static UINT16 read_port(const v25_t *c, UINT32 port)
{
   const UINT8 low = bus_io_read8(c->bus, port);
   return (UINT16)(low | bus_io_read8(c->bus, (port + 1) & 0xFFFF) << 8);
}

static void write_port(const v25_t *c, UINT32 port, UINT16 data)
{
   bus_io_write8(c->bus, port, (UINT8)data);
   bus_io_write8(c->bus, (port + 1) & 0xFFFF, (UINT8)(data >> 8));
}

static INLINE UINT8 fetch(v25_t *c)
{
   c->queue--;
   return read_bus(c, ((UINT32)WORD(c, PS) << 4) + c->ip++);
}

static UINT16 fetch_word(v25_t *c)
{
   const UINT8 low = fetch(c);
   return (UINT16)(low | fetch(c) << 8);
}

static INLINE UINT8 fetch_opcode(v25_t *c)
{
   const UINT8 op = fetch(c);
   return !c->native && c->table ? c->table[op] : op;
}

static INLINE UINT32 segment(const v25_t *c, unsigned seg)
{
   return (UINT32)WORD(c, seg) << 4;
}

/* Of data that is in DS0 or SS, unless there is a prefix */
static INLINE UINT32 data_segment(const v25_t *c, unsigned seg)
{
   return c->prefixed ? c->prefix_base : segment(c, seg);
}

static void push(v25_t *c, UINT16 data)
{
   const UINT16 sp = (UINT16)(WORD(c, SP) - 2);

   set_word(c, SP, sp);
   write_word(c, segment(c, SS) + sp, data);
}

static UINT16 pop(v25_t *c)
{
   const UINT16 sp = WORD(c, SP);

   set_word(c, SP, sp + 2);
   return read_word(c, segment(c, SS) + sp);
}


/* Operands: a register, or memory, where ea and offset stay for when it is written */

static void find_operand(v25_t *c, unsigned mod)
{
   unsigned seg  = DS0;
   UINT32 offset = 0;

   switch (mod & 7)
   {
      case 0:
         offset = WORD(c, BW) + WORD(c, IX);
         break;
      case 1:
         offset = WORD(c, BW) + WORD(c, IY);
         break;
      case 2:
         offset = WORD(c, BP) + WORD(c, IX);
         seg    = SS;
         break;
      case 3:
         offset = WORD(c, BP) + WORD(c, IY);
         seg    = SS;
         break;
      case 4:
         offset = WORD(c, IX);
         break;
      case 5:
         offset = WORD(c, IY);
         break;
      case 6:
         if (mod < 0x40)
            offset = fetch_word(c);
         else
         {
            offset = WORD(c, BP);
            seg    = SS;
         }
         break;
      case 7:
         offset = WORD(c, BW);
         break;
   }
   if (mod >= 0x80)
      offset += fetch_word(c);
   else if (mod >= 0x40)
      offset += (UINT32)(INT32)(INT8)fetch(c);
   c->offset = (UINT16)offset;
   c->ea     = data_segment(c, seg) + c->offset;
}

static UINT32 get_byte(v25_t *c, unsigned mod)
{
   if (mod >= 0xC0)
      return BYTE(c, bytes[mod & 7]);
   find_operand(c, mod);
   return read_byte(c, c->ea);
}

static UINT32 get_word(v25_t *c, unsigned mod)
{
   if (mod >= 0xC0)
      return WORD(c, words[mod & 7]);
   find_operand(c, mod);
   return read_word(c, c->ea);
}

static void put_byte(v25_t *c, unsigned mod, UINT32 data)
{
   if (mod >= 0xC0)
      BYTE(c, bytes[mod & 7]) = (UINT8)data;
   else
      write_byte(c, c->ea, (UINT8)data);
}

static void put_word(v25_t *c, unsigned mod, UINT32 data)
{
   if (mod >= 0xC0)
      set_word(c, words[mod & 7], data);
   else
      write_word(c, c->ea, (UINT16)data);
}

/* The one after it */
static UINT16 get_next_word(const v25_t *c)
{
   return read_word(c, c->ea - c->offset + (UINT16)(c->offset + 2));
}


/* Flags */

static UINT16 get_flags(const v25_t *c)
{
   return (UINT16)(CF(c) | c->ibrk << 1 | PF(c) << 2 | c->f0 << 3 | AF(c) << 4 | c->f1 << 5 | ZF(c) << 6 | SF(c) << 7
         | c->trap << 8 | c->interrupts << 9 | c->down << 10 | OF(c) << 11 | (c->bank >> 5) << 12 | c->native << 15);
}

/* But for the bank */
static void set_flags(v25_t *c, UINT32 flags)
{
   c->carry      = flags & 1;
   c->ibrk       = flags >> 1 & 1;
   c->parity     = !(flags & 4);
   c->f0         = flags >> 3 & 1;
   c->aux        = flags & 0x10;
   c->f1         = flags >> 5 & 1;
   c->not_zero   = !(flags & 0x40);
   c->sign       = flags & 0x80 ? -1 : 0;
   c->trap       = flags >> 8 & 1;
   c->interrupts = flags >> 9 & 1;
   c->down       = flags >> 10 & 1;
   c->overflow   = flags & 0x800;
   c->native     = flags >> 15 & 1;
}

static INLINE void set_result(v25_t *c, UINT32 value, bool word)
{
   c->sign     = word ? (INT16)value : (INT8)value;
   c->not_zero = (UINT32)c->sign;
   c->parity   = (UINT32)c->sign;
}

enum { ADD = 0, OR, ADDC, SUBC, AND, SUB, XOR, CMP };

/* By the three bits of an opcode, as above */
static UINT32 calculate(v25_t *c, unsigned what, UINT32 dst, UINT32 src, bool word)
{
   const UINT32 top = word ? 0x8000 : 0x80;
   UINT32 value     = 0;

   switch (what)
   {
      case ADDC:
      case ADD:
         value       = dst + src + (what == ADDC && CF(c));
         c->overflow = (value ^ src) & (value ^ dst) & top;
         break;
      case SUBC:
      case SUB:
      case CMP:
         value       = dst - src - (what == SUBC && CF(c));
         c->overflow = (dst ^ src) & (dst ^ value) & top;
         break;
      case OR:
         value       = dst | src;
         break;
      case AND:
         value       = dst & src;
         break;
      case XOR:
         value       = dst ^ src;
         break;
   }
   if (what == OR || what == AND || what == XOR)
      c->carry = c->overflow = c->aux = 0;
   else
   {
      c->carry = value & (top << 1);
      c->aux   = (value ^ src ^ dst) & 0x10;
   }
   set_result(c, value, word);
   return word ? value & 0xFFFF : value & 0xFF;
}

/* By 1 up or down, without the carry */
static UINT32 step(v25_t *c, UINT32 value, bool down, bool word)
{
   const UINT32 result = down ? value - 1 : value + 1;

   c->overflow = value == (word ? 0x7FFFu : 0x7Fu) + down;
   c->aux      = (result ^ value ^ 1) & 0x10;
   set_result(c, result, word);
   return result;
}

static void adjust(v25_t *c, bool subtract)
{
   const UINT32 al = BYTE(c, AL);

   if (AF(c) || (al & 15) > 9)
   {
      const UINT16 value = (UINT16)(subtract ? al - 6 : al + 6);

      BYTE(c, AL) = (UINT8)value;
      c->aux      = 1;
      c->carry   |= value & 0x100;
   }
   if (CF(c) || BYTE(c, AL) > 0x9F)
   {
      BYTE(c, AL) = (UINT8)(BYTE(c, AL) + (subtract ? -0x60 : 0x60));
      c->carry    = 1;
   }
   set_result(c, BYTE(c, AL), false);
}

static void adjust_unpacked(v25_t *c, bool subtract)
{
   const bool over = AF(c) || (BYTE(c, AL) & 15) > 9;

   if (over)
   {
      BYTE(c, AL) = (UINT8)(BYTE(c, AL) + (subtract ? -6 : 6));
      BYTE(c, AH) = (UINT8)(BYTE(c, AH) + (subtract ? -1 : 1));
   }
   c->aux = c->carry = over;
   BYTE(c, AL) &= 15;
}

/* Strings of two digits to a byte */
static void calculate_digits(v25_t *c, bool subtract, bool stores)
{
   int count        = (BYTE(c, CL) + 1) / 2;
   UINT32 at        = WORD(c, IY);
   UINT32 from      = WORD(c, IX);

   c->not_zero = c->carry = 0;
   while (count--)
   {
      const UINT32 to  = segment(c, DS1) + at++;
      const UINT32 src = read_byte(c, data_segment(c, DS0) + from++);
      const UINT32 dst = read_byte(c, to);
      const int other  = (int)((src >> 4) * 10 + (src & 15)) + (int)c->carry;
      int value        = (int)((dst >> 4) * 10 + (dst & 15));

      CLK(c, stores ? 27 : 23);
      value    = subtract ? value - other : value + other;
      c->carry = subtract ? value < 0 : value > 99;
      if (subtract && c->carry)
         value += 100;
      if (!subtract)
         value %= 100;
      value    = (value / 10) * 16 | value % 10;
      if (stores)
         write_byte(c, to, (UINT8)value);
      if (value)
         c->not_zero = 1;
   }
}

static void shift(v25_t *c, unsigned mod, UINT32 value, unsigned count, bool word, bool once)
{
   const unsigned what = mod >> 3 & 7;
   const UINT32 top    = word ? 0x8000 : 0x80;
   const UINT32 mask   = top * 2 - 1;
   unsigned i;

   if (what == 6)
      return;
   if (what >= 4)
      CLK(c, (int)count);
   else if (!once)
      CLK(c, (int)count * 2);
   for (i = 0; i < count; i++)
   {
      const UINT32 before = value;
      const UINT32 carry  = CF(c);

      c->carry = value & (what & 1 ? 1 : top);
      switch (what)
      {
         case 0:
            value = value << 1 | CF(c);
            break;
         case 1:
            value = value >> 1 | (CF(c) ? top : 0);
            break;
         case 2:
            value = value << 1 | carry;
            break;
         case 3:
            value = value >> 1 | (carry ? top : 0);
            break;
         case 4:
            value = value << 1;
            break;
         case 5:
            value = value >> 1;
            break;
         case 7:
            value = value >> 1 | (value & top);
            break;
      }
      value &= mask;
      if (once)
         c->overflow = what == 7 ? 0 : (before ^ value) & top;
   }
   if (count && what >= 4)
      set_result(c, value, word);
   if (word)
      put_word(c, mod, value);
   else
      put_byte(c, mod, value);
}


/* Interrupts */

static void interrupt(v25_t *c, unsigned vector, UINT32 source)
{
   UINT16 to, to_segment;

   c->repeats    = false;
   push(c, get_flags(c));
   CLK(c, 10);
   c->trap       = 0;
   c->interrupts = 0;
   c->native     = c->native_mode;
   if (source == BRKN)
      c->native  = 1;
   else if (source == BRKS && c->table)
      c->native  = 0;
   else if (source == INTR)
      vector     = 0xFF;
   to            = read_word(c, vector * 4);
   to_segment    = read_word(c, vector * 4 + 2);
   push(c, WORD(c, PS));
   push(c, c->ip);
   c->ip         = to;
   set_word(c, PS, to_segment);
   c->flushed    = true;
}

static void switch_bank(v25_t *c, unsigned bank)
{
   const UINT16 flags = get_flags(c);

   c->repeats    = false;
   c->trap       = 0;
   c->interrupts = 0;
   c->native     = c->native_mode;
   c->bank       = (UINT8)(bank << 5);
   set_word(c, SAVED_PSW, flags);
   set_word(c, SAVED_PC, c->ip);
   c->ip         = WORD(c, VECTOR_PC);
   c->flushed    = true;
}

/* The one that would be taken now, of those with a priority: its place in @sources, one past them for the time base,
 * or -1 */
static int find_interrupt(const v25_t *c, UINT32 pending, int *priority)
{
   int i, k;

   for (i = 0; i < 8 && !(c->in_service >> i & 1); i++)
   {
      *priority = i;
      for (k = 0; k < (int)ARRAY_SIZE(sources); k++)
         if ((pending & sources[k].source) && c->priority[sources[k].group] == i)
            return k;
      if (i == 7 && (pending & INTTB))
         return k;
   }
   return -1;
}

static void take_interrupt(v25_t *c)
{
   const UINT32 pending = c->pending & c->enabled;

   if (pending & NMI)
   {
      interrupt(c, VECTOR_NMI, NMI);
      c->pending &= ~(UINT32)NMI;
   }
   else if (pending & ~(UINT32)INTR)
   {
      int priority         = 0;
      const int found      = find_interrupt(c, pending, &priority);
      const bool of_time   = found == (int)ARRAY_SIZE(sources);
      const UINT32 source  = found < 0 ? 0 : of_time ? (UINT32)INTTB : sources[found].source;
      const unsigned vector = found < 0 ? 0 : of_time ? VECTOR_TIME_BASE : sources[found].vector;

      c->pending &= ~source;
      if (!source || (c->macro & source))
         return;
      c->requested   = (UINT8)vector;
      c->in_service |= 1 << priority;
      if (c->switches & source)
         switch_bank(c, (unsigned)priority);
      else
         interrupt(c, vector, source);
   }
   else if (pending & INTR)
   {
      interrupt(c, 0, INTR);
      c->line[V25_INT] = false;
      c->pending      &= ~(UINT32)INTR;
   }
}


/* DMA from memory to memory, which starts with a bit */

static bool wants_dma(const v25_t *c, unsigned n)
{
   return (c->dma_mode[n] & 0x6C) == 0x0C;
}

static void run_dma(v25_t *c)
{
   const unsigned at  = c->dma * 8u;
   const UINT8 mode   = c->dma_mode[c->dma];
   const UINT8 to_add = c->dma_control[c->dma];
   const bool word    = mode >> 4 & 1;
   const int size     = word ? 2 : 1;
   const UINT16 from  = bank_word(c, at);
   const UINT16 to    = bank_word(c, at + 2);
   const UINT16 high  = bank_word(c, at + 4);
   const UINT32 src   = ((UINT32)(high & 0xFF00) << 4) + from;
   const UINT32 dst   = ((UINT32)(high & 0xFF) << 12) + to;
   UINT16 left;

   if (word)
      write_word(c, dst, read_word(c, src));
   else
      write_byte(c, dst, read_byte(c, src));
   CLK(c, word ? 8 : 4);
   if ((to_add & 3) == 1 || (to_add & 3) == 2)
      set_bank_word(c, at, (UINT32)(from + ((to_add & 3) == 1 ? size : -size)));
   if ((to_add >> 4 & 3) == 1 || (to_add >> 4 & 3) == 2)
      set_bank_word(c, at + 2, (UINT32)(to + ((to_add >> 4 & 3) == 1 ? size : -size)));
   left = (UINT16)(bank_word(c, at + 6) - 1);
   set_bank_word(c, at + 6, left);
   if (!left)
   {
      c->dma_mode[c->dma] &= 0xF0;
      c->pending          |= c->dma ? INTD1 : INTD0;
   }
   if (!(mode >> 5) || (mode >> 5) > 4 || !left)
   {
      c->last_dma = c->dma;
      c->dma      = NO_DMA;
   }
}


/* Instructions */

static void jump_if(v25_t *c, bool taken)
{
   INT8 by;

   c->flushed = true;
   by         = (INT8)fetch(c);
   if (taken)
      c->ip   = (UINT16)(c->ip + by);
   CLK(c, taken ? 15 : 8);
}

static bool test_condition(const v25_t *c, unsigned which)
{
   bool is = false;

   switch (which >> 1 & 7)
   {
      case 0:
         is = OF(c);
         break;
      case 1:
         is = CF(c);
         break;
      case 2:
         is = ZF(c);
         break;
      case 3:
         is = CF(c) || ZF(c);
         break;
      case 4:
         is = SF(c);
         break;
      case 5:
         is = PF(c) != 0;
         break;
      case 6:
         is = SF(c) != OF(c);
         break;
      case 7:
         is = ZF(c) || SF(c) != OF(c);
         break;
   }
   return is != (which & 1);
}

/* Opcodes of operands, or of AL or AW and a number, for what is in bits 3 to 5 */
static void calculate_operands(v25_t *c, unsigned op)
{
   const unsigned what = op >> 3 & 7;
   const bool word     = op & 1;
   UINT32 value;

   if (op & 4)
   {
      const UINT32 src = word ? fetch_word(c) : fetch(c);

      value = calculate(c, what, word ? WORD(c, AW) : BYTE(c, AL), src, word);
      if (what != CMP)
      {
         if (word)
            set_word(c, AW, value);
         else
            BYTE(c, AL) = (UINT8)value;
      }
      CLK(c, word ? 6 : 5);
   }
   else
   {
      const unsigned mod = fetch(c);
      const unsigned reg = word ? words[mod >> 3 & 7] : bytes[mod >> 3 & 7];
      const bool to_reg  = (op & 2) != 0;
      const UINT32 mine  = word ? WORD(c, reg) : BYTE(c, reg);
      const UINT32 other = word ? get_word(c, mod) : get_byte(c, mod);

      value = calculate(c, what, to_reg ? mine : other, to_reg ? other : mine, word);
      if (what != CMP)
      {
         if (!to_reg)
         {
            if (word)
               put_word(c, mod, value);
            else
               put_byte(c, mod, value);
         }
         else if (word)
            set_word(c, reg, value);
         else
            BYTE(c, reg) = (UINT8)value;
      }
      CLK(c, mod >= 0xC0 ? 2 : (to_reg || what == CMP ? 9 : 11) + (word ? to_reg || what == CMP ? 2 : 4 : 0));
   }
}

/* 80 to 83: with a number */
static void calculate_number(v25_t *c, unsigned op)
{
   const unsigned mod  = fetch(c);
   const unsigned what = mod >> 3 & 7;
   const bool word     = op & 1;
   const UINT32 dst    = word ? get_word(c, mod) : get_byte(c, mod);
   const UINT32 src    = op == 0x81 ? fetch_word(c) : op == 0x83 ? (UINT16)(INT8)fetch(c) : fetch(c);
   UINT32 value;

   if (mod >= 0xC0)
      CLK(c, word ? 6 : 5);
   else if (what == CMP)
      CLK(c, word ? 13 : 10);
   else
      CLK(c, word ? 17 : 12);
   value = calculate(c, what, dst, src, word);
   if (what == CMP)
      return;
   if (word)
      put_word(c, mod, value);
   else
      put_byte(c, mod, value);
}

/* One step of 6C to 6F and A4 to AF */
static void run_string(v25_t *c, unsigned op)
{
   const bool word      = op & 1;
   const INT32 by       = c->down ? (word ? -2 : -1) : (word ? 2 : 1);
   const unsigned what  = op >> 1 & 7;
   bool from = true, to = true;

   switch (what)
   {
      case 6:                            /* 6C, in, or AC, load */
         if (op < 0x80)
         {
            if (word)
               write_word(c, segment(c, DS1) + WORD(c, IY), read_port(c, WORD(c, DW)));
            else
               write_byte(c, segment(c, DS1) + WORD(c, IY), bus_io_read8(c->bus, WORD(c, DW)));
            from = false;
            CLK(c, word ? 21 : 19);
         }
         else
         {
            if (word)
               set_word(c, AW, read_word(c, data_segment(c, DS0) + WORD(c, IX)));
            else
               BYTE(c, AL) = read_byte(c, data_segment(c, DS0) + WORD(c, IX));
            to   = false;
            CLK(c, word ? 14 : 12);
         }
         break;
      case 7:                            /* 6E, out, or AE, compare with AW */
         if (op < 0x80)
         {
            if (word)
               write_port(c, WORD(c, DW), read_word(c, data_segment(c, DS0) + WORD(c, IX)));
            else
               bus_io_write8(c->bus, WORD(c, DW), read_byte(c, data_segment(c, DS0) + WORD(c, IX)));
            to   = false;
            CLK(c, word ? 21 : 19);
         }
         else
         {
            if (word)
               calculate(c, CMP, WORD(c, AW), read_word(c, segment(c, DS1) + WORD(c, IY)), true);
            else
               calculate(c, CMP, BYTE(c, AL), read_byte(c, segment(c, DS1) + WORD(c, IY)), false);
            from = false;
            CLK(c, word ? 19 : 17);
         }
         break;
      case 2:                            /* A4, move */
         if (word)
            write_word(c, segment(c, DS1) + WORD(c, IY), read_word(c, data_segment(c, DS0) + WORD(c, IX)));
         else
            write_byte(c, segment(c, DS1) + WORD(c, IY), read_byte(c, data_segment(c, DS0) + WORD(c, IX)));
         CLK(c, word ? 24 : 20);
         break;
      case 3:                            /* A6, compare */
      {
         const UINT32 other = segment(c, DS1) + WORD(c, IY);
         const UINT32 mine  = data_segment(c, DS0) + WORD(c, IX);

         if (word)
         {
            const UINT32 src = read_word(c, other);
            calculate(c, CMP, read_word(c, mine), src, true);
         }
         else
         {
            const UINT32 src = read_byte(c, other);
            calculate(c, CMP, read_byte(c, mine), src, false);
         }
         CLK(c, word ? 27 : 23);
         break;
      }
      case 5:                            /* AA, store */
         if (word)
            write_word(c, segment(c, DS1) + WORD(c, IY), WORD(c, AW));
         else
            write_byte(c, segment(c, DS1) + WORD(c, IY), BYTE(c, AL));
         from = false;
         CLK(c, word ? 14 : 12);
         break;
   }
   if (from)
      set_word(c, IX, (UINT32)(WORD(c, IX) + by));
   if (to)
      set_word(c, IY, (UINT32)(WORD(c, IY) + by));
}

static bool is_string(unsigned op)
{
   return (op >= 0x6C && op <= 0x6F) || (op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF);
}

enum { WHILE_NO_CARRY = 0, WHILE_CARRY, WHILE_NOT_ZERO, WHILE_ZERO };

static bool goes_on(const v25_t *c, unsigned op, unsigned how)
{
   if (how == WHILE_NO_CARRY || how == WHILE_CARRY)
      return CF(c) == (how == WHILE_CARRY);
   return (op & 0x86) != 0x86 || ZF(c) == (how == WHILE_ZERO);
}

/* It may be that it goes on in the next run. @start: of the instruction. */
static void repeat_string(v25_t *c, unsigned op, unsigned how, UINT16 start)
{
   UINT16 count = WORD(c, CW);

   CLK(c, 2);
   if (count)
   {
      do
      {
         run_string(c, op);
         count--;
      } while (count && goes_on(c, op, how) && c->cycles > 0);
   }
   set_word(c, CW, count);
   if (count && goes_on(c, op, how))
   {
      c->repeat_ip = c->ip;
      c->ip        = start;
      c->repeats   = true;
      c->repeat    = (UINT16)(op << 8 | how | (c->prefixed ? 4 : 0));
   }
   c->prefixed     = false;
}

static void divide(v25_t *c, unsigned mod, UINT32 by, bool word)
{
   const bool is_signed = mod >> 3 & 1;
   bool over            = true;

   c->carry = c->overflow = 0;
   if (by && !is_signed)
   {
      const UINT32 value = word ? (UINT32)WORD(c, DW) << 16 | WORD(c, AW) : WORD(c, AW);
      const UINT32 ratio = value / by;
      const UINT32 rest  = value % by;

      over = ratio > (word ? 0xFFFFu : 0xFFu);
      if (!over)
      {
         set_word(c, AW, word ? ratio : ratio | rest << 8);
         if (word)
            set_word(c, DW, rest);
      }
   }
   else if (by)
   {
      const INT64 value  = word ? (INT32)((UINT32)WORD(c, DW) << 16 | WORD(c, AW)) : (INT16)WORD(c, AW);
      const INT64 other  = word ? (INT16)by : (INT8)by;
      const INT32 ratio  = (INT32)(UINT32)(value / other);
      const INT32 rest   = (INT32)(value % other);
      const INT32 most   = word ? 0x7FFF : 0x7F;

      over = ratio > most || ratio < -most;
      if (!over)
      {
         set_word(c, AW, word ? (UINT32)ratio : (UINT32)((ratio & 0xFF) | rest << 8));
         if (word)
            set_word(c, DW, (UINT32)rest);
      }
   }
   if (over)
      interrupt(c, VECTOR_DIVIDE, BRK);
   else
      c->carry = c->overflow = 1;
   if (is_signed)
      CLK(c, mod >= 0xC0 ? (word ? 54 : 46) : (word ? 61 : 51));
   else
      CLK(c, mod >= 0xC0 ? (word ? 39 : 31) : (word ? 46 : 36));
}

/* F6 and F7 */
static void calculate_one(v25_t *c, bool word)
{
   const unsigned mod  = fetch(c);
   const bool is_reg   = mod >= 0xC0;
   const unsigned what = mod >> 3 & 7;
   const UINT32 value  = word ? get_word(c, mod) : get_byte(c, mod);

   switch (what)
   {
      case 0:                            /* TEST */
         calculate(c, AND, value, word ? fetch_word(c) : fetch(c), word);
         CLK(c, word ? (is_reg ? 4 : 11) : (is_reg ? 7 : 14));
         break;
      case 2:                            /* NOT */
      case 3:                            /* NEG */
      {
         const UINT32 result = what == 2 ? ~value : calculate(c, SUB, 0, value, word);

         if (word)
            put_word(c, mod, result);
         else
            put_byte(c, mod, result);
         CLK(c, is_reg ? 5 : word ? 18 : 14);
         break;
      }
      case 4:                            /* MULU */
         if (word)
         {
            const UINT32 result = (UINT32)WORD(c, AW) * value;

            set_word(c, AW, result);
            set_word(c, DW, result >> 16);
            c->carry = result >> 16;
         }
         else
         {
            const UINT32 result = BYTE(c, AL) * value;

            set_word(c, AW, result);
            c->carry = result >> 8;
         }
         c->carry    = c->carry != 0;
         c->overflow = c->carry;
         CLK(c, word ? (is_reg ? 32 : 37) : (is_reg ? 24 : 29));
         break;
      case 5:                            /* MUL */
         if (word)
         {
            const INT32 result = (INT32)(INT16)WORD(c, AW) * (INT16)value;

            set_word(c, AW, (UINT32)result);
            set_word(c, DW, (UINT32)result >> 16);
            c->carry = result != (INT16)result;
         }
         else
         {
            const INT32 result = (INT8)BYTE(c, AL) * (INT8)value;

            set_word(c, AW, (UINT32)result);
            c->carry = result != (INT8)result;
         }
         c->overflow = c->carry;
         CLK(c, word ? (is_reg ? 39 : 46) : (is_reg ? 31 : 36));
         break;
      case 6:
      case 7:
         divide(c, mod, value, word);
         break;
      default:
         break;
   }
}

/* FE and FF */
static void run_group(v25_t *c, bool word)
{
   const unsigned mod  = fetch(c);
   const bool is_reg   = mod >= 0xC0;
   const unsigned what = mod >> 3 & 7;
   const UINT32 value  = word ? get_word(c, mod) : get_byte(c, mod);

   if (what < 2)
   {
      const UINT32 result = step(c, value, what == 1, word);

      if (word)
         put_word(c, mod, result);
      else
         put_byte(c, mod, result);
      CLK(c, word ? (is_reg ? 2 : 18) : (is_reg ? 5 : 14));
      return;
   }
   if (!word)
      return;
   switch (what)
   {
      case 2:                            /* CALL */
         push(c, c->ip);
         CLK(c, is_reg ? 22 : 29);
         break;
      case 3:                            /* to another segment */
      {
         const UINT16 old = WORD(c, PS);

         set_word(c, PS, get_next_word(c));
         push(c, old);
         push(c, c->ip);
         CLK(c, is_reg ? 38 : 39);
         break;
      }
      case 4:                            /* BR */
         CLK(c, 13);
         break;
      case 5:
         set_word(c, PS, get_next_word(c));
         CLK(c, 15);
         break;
      case 6:
         push(c, is_reg && (mod & 7) == 4 ? (UINT16)(WORD(c, SP) - 2) : (UINT16)value);
         CLK(c, 4);
         return;
      default:
         return;
   }
   c->ip      = (UINT16)value;
   c->flushed = true;
}

/* 0F */
static void run_extended(v25_t *c)
{
   const unsigned op = fetch(c);

   if (op >= 0x10 && op < 0x20)          /* A bit of an operand */
   {
      const bool word    = op & 1;
      const unsigned mod = fetch(c);
      UINT32 value       = word ? get_word(c, mod) : get_byte(c, mod);
      const UINT32 bit   = (UINT32)1 << ((op & 8 ? fetch(c) : BYTE(c, CL)) & (word ? 15 : 7));

      CLK(c, op & 8 ? ((op & 6) == 2 ? 7 : 6) : ((op & 6) == 2 ? 8 : 7));
      switch (op >> 1 & 3)
      {
         case 0:
            c->not_zero = (value & bit) != 0;
            c->carry    = c->overflow = 0;
            return;
         case 1:
            value &= ~bit;
            break;
         case 2:
            value |= bit;
            break;
         case 3:
            value ^= bit;
            break;
      }
      if (word)
         put_word(c, mod, value);
      else
         put_byte(c, mod, value);
      return;
   }
   switch (op)
   {
      case 0x20:
      case 0x22:
      case 0x26:
         calculate_digits(c, op != 0x20, op != 0x26);
         CLK(c, 7);
         break;
      case 0x25:                         /* The stack of the bank that was before */
      {
         const unsigned from = (WORD(c, SAVED_PSW) & 0x7000) >> 7;

         set_word(c, SS, bank_word(c, from + SS));
         set_word(c, SP, bank_word(c, from + SP));
         CLK(c, 16);
         break;
      }
      case 0x28:                         /* A digit goes around */
      {
         const unsigned mod = fetch(c);
         const UINT32 value = get_byte(c, mod) << 4 | (BYTE(c, AL) & 15);

         BYTE(c, AL) = (UINT8)((BYTE(c, AL) & 0xF0) | (value >> 8 & 15));
         put_byte(c, mod, value);
         CLK(c, mod >= 0xC0 ? 17 : 21);
         break;
      }
      case 0x2A:
      {
         const unsigned mod = fetch(c);
         const UINT32 value = get_byte(c, mod);
         const UINT32 al    = BYTE(c, AL);

         BYTE(c, AL) = (UINT8)((al & 0xF0) | (value & 15));
         put_byte(c, mod, (al & 15) << 4 | value >> 4);
         CLK(c, mod >= 0xC0 ? 21 : 27);
         break;
      }
      case 0x2D:
      case 0x94:
      case 0x95:
      {
         const unsigned mod  = fetch(c);
         const unsigned bank = mod >= 0xC0 ? WORD(c, words[mod & 7]) & 7 : 0;

         if (op == 0x2D)
         {
            switch_bank(c, bank);
            CLK(c, 15);
         }
         else if (op == 0x94)            /* To another task */
         {
            set_word(c, SAVED_PSW, get_flags(c));
            set_word(c, SAVED_PC, c->ip);
            c->bank    = (UINT8)(bank << 5);
            c->ip      = WORD(c, SAVED_PC);
            set_flags(c, WORD(c, SAVED_PSW));
            c->flushed = true;
            CLK(c, 20);
         }
         else
         {
            set_bank_word(c, bank * 32 + SS, WORD(c, SS));
            set_bank_word(c, bank * 32 + SP, WORD(c, SP));
            CLK(c, 11);
         }
         break;
      }
      case 0x31:                         /* Fields of bits, which are not done */
      case 0x33:
         fetch(c);
         break;
      case 0x91:                         /* Back from a switch of banks */
      {
         const UINT16 flags = WORD(c, SAVED_PSW);

         c->ip      = WORD(c, SAVED_PC);
         set_flags(c, flags);
         c->bank    = (UINT8)((flags & 0x7000) >> 7);
         c->flushed = true;
         CLK(c, 12);
         break;
      }
      case 0x92:                         /* The end of the interrupt of the highest priority */
         c->in_service &= c->in_service - 1;
         c->blocked     = 1;
         CLK(c, 2);
         break;
      case 0x9C:                         /* Jumps if a bit of a register is set, which it clears */
      {
         const unsigned reg = fetch(c);
         const UINT8 bit    = (UINT8)(1 << (fetch(c) & 7));
         const INT8 by      = (INT8)fetch(c);
         const UINT8 value  = read_register(c, reg);

         if (value & bit)
         {
            write_register(c, reg, (UINT8)(value & ~bit));
            c->ip      = (UINT16)(c->ip + by);
            c->flushed = true;
         }
         CLK(c, value & bit ? 29 : 21);
         break;
      }
      case 0x9E:                         /* STOP */
         c->cycles = 0;
         break;
      default:
         break;
   }
}

static void move_segment(v25_t *c, unsigned op)
{
   static const UINT8 segments[4] = { DS1, PS, SS, DS0 };
   const unsigned mod = fetch(c);
   const unsigned seg = segments[mod >> 3 & 3];

   if (op == 0x8C)
   {
      if (mod & 0x20)
         return;
      if (mod < 0xC0)
         find_operand(c, mod);
      put_word(c, mod, WORD(c, seg));
      CLK(c, mod >= 0xC0 ? 3 : 10);
   }
   else
   {
      const UINT32 value = get_word(c, mod);

      if (!(mod & 0x20))
         set_word(c, seg, value);
      c->blocked = 1;
      CLK(c, mod >= 0xC0 ? 4 : 13);
   }
}

static void enter(v25_t *c)
{
   const UINT16 size    = fetch_word(c);
   const unsigned level = fetch(c);
   unsigned i;

   push(c, WORD(c, BP));
   set_word(c, BP, WORD(c, SP));
   set_word(c, SP, (UINT32)(WORD(c, SP) - size));
   for (i = 1; i < level; i++)
   {
      /* SP comes first, which may be in what is read */
      const UINT16 sp = (UINT16)(WORD(c, SP) - 2);

      set_word(c, SP, sp);
      write_word(c, segment(c, SS) + sp, read_word(c, data_segment(c, SS) + WORD(c, BP) - i * 2));
   }
   if (level)
      push(c, WORD(c, BP));
   CLK(c, 27 + (level > 1 ? (int)(level - 1) * 19 : 0));
}

static void run_instruction(v25_t *c)
{
   static const UINT8 segments[4] = { DS1, PS, SS, DS0 };
   const UINT16 start = c->ip;
   unsigned traps     = 0;
   unsigned prefixes  = 0;
   int late           = 0;               /* cycles that are not to keep strings from going on */
   unsigned op, mod;

   if (c->repeats)
   {
      op          = c->repeat >> 8;
      c->ip       = c->repeat_ip;
      c->prefixed = c->repeat >> 2 & 1;
      c->repeats  = false;
      repeat_string(c, op, c->repeat & 3, start);
      return;
   }

again:
   op = fetch_opcode(c);
decoded:
   switch (op)
   {
      case 0x26: case 0x2E: case 0x36: case 0x3E:
         c->prefixed    = true;
         c->prefix_base = segment(c, segments[op >> 3 & 3]);
         CLK(c, 2);
         if (++prefixes < MAX_PREFIXES)
            goto again;
         break;                          /* No program does that */
      case 0x64: case 0x65: case 0xF2: case 0xF3:
      {
         const unsigned how = (op & 1) | (op & 0x80 ? 2 : 0);

         op = fetch_opcode(c);
         if ((op & 0xE7) == 0x26)
         {
            c->prefixed    = true;
            c->prefix_base = segment(c, segments[op >> 3 & 3]);
            CLK(c, 2);
            op             = fetch_opcode(c);
         }
         if (is_string(op))
         {
            repeat_string(c, op, how, start);
            break;
         }
         if (++prefixes < MAX_PREFIXES)
            goto decoded;
         break;
      }

      case 0x06: case 0x0E: case 0x16: case 0x1E:
         push(c, WORD(c, segments[op >> 3]));
         CLK(c, 11);
         break;
      case 0x07: case 0x17: case 0x1F:
         set_word(c, segments[op >> 3], pop(c));
         CLK(c, 13);
         if (op == 0x17)
            c->blocked = 1;
         break;
      case 0x0F:
         run_extended(c);
         break;
      case 0x27: case 0x2F:
         adjust(c, op == 0x2F);
         CLK(c, 9);
         break;
      case 0x37: case 0x3F:
         adjust_unpacked(c, op == 0x3F);
         CLK(c, 17);
         break;

      case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
         set_word(c, words[op & 7], step(c, WORD(c, words[op & 7]), (op & 8) != 0, true));
         CLK(c, 2);
         break;
      case 0x50: case 0x51: case 0x52: case 0x53: case 0x55: case 0x56: case 0x57:
         push(c, WORD(c, words[op & 7]));
         CLK(c, 10);
         break;
      case 0x54:                         /* SP as it is after that */
         push(c, (UINT16)(WORD(c, SP) - 2));
         CLK(c, 10);
         break;
      case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
      {
         const UINT16 value = pop(c);
         set_word(c, words[op & 7], value);
         CLK(c, 12);
         break;
      }
      case 0x60:
      {
         const UINT16 sp = WORD(c, SP);
         int i;

         for (i = 0; i < 8; i++)
            push(c, i == 4 ? sp : WORD(c, words[i]));
         CLK(c, 82);
         break;
      }
      case 0x61:
      {
         int i;

         for (i = 7; i >= 0; i--)
         {
            const UINT16 value = pop(c);
            if (i != 4)
               set_word(c, words[i], value);
         }
         CLK(c, 82);
         break;
      }
      case 0x62:
      {
         INT16 low, high, value;

         mod   = fetch(c);
         low   = (INT16)get_word(c, mod);
         high  = (INT16)get_next_word(c);
         value = (INT16)WORD(c, words[mod >> 3 & 7]);
         if (value < low || value > high)
            interrupt(c, VECTOR_CHKIND, BRK);
         CLK(c, 29);
         break;
      }
      case 0x63:
         interrupt(c, fetch(c), BRKN);
         CLK(c, 56);
         break;
      case 0x68:
         push(c, fetch_word(c));
         CLK(c, 14);
         break;
      case 0x6A:
         push(c, (UINT16)(INT8)fetch(c));
         CLK(c, 13);
         break;
      case 0x69: case 0x6B:
      {
         INT32 value;

         mod         = fetch(c);
         value       = (INT16)get_word(c, mod);
         value      *= op == 0x69 ? (INT16)fetch_word(c) : (INT8)fetch(c);
         c->carry    = value != (INT16)value;
         c->overflow = c->carry;
         set_word(c, words[mod >> 3 & 7], (UINT32)value);
         CLK(c, (mod >= 0xC0 ? 39 : 46) + (op == 0x69));
         break;
      }
      case 0x6C: case 0x6D: case 0x6E: case 0x6F:
      case 0xA4: case 0xA5: case 0xA6: case 0xA7:
      case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
         run_string(c, op);
         break;

      case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
      case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
         jump_if(c, test_condition(c, op));
         break;
      case 0x80: case 0x81: case 0x82: case 0x83:
         calculate_number(c, op);
         break;
      case 0x84: case 0x85:
         mod = fetch(c);
         if (op & 1)
            calculate(c, AND, get_word(c, mod), WORD(c, words[mod >> 3 & 7]), true);
         else
            calculate(c, AND, get_byte(c, mod), BYTE(c, bytes[mod >> 3 & 7]), false);
         CLK(c, mod >= 0xC0 ? 4 : op & 1 ? 13 : 11);
         break;
      case 0x86: case 0x87:
      {
         UINT32 mine, other;

         mod      = fetch(c);
         if (op & 1)
         {
            mine  = WORD(c, words[mod >> 3 & 7]);
            other = get_word(c, mod);
            set_word(c, words[mod >> 3 & 7], other);
            put_word(c, mod, mine);
         }
         else
         {
            mine  = BYTE(c, bytes[mod >> 3 & 7]);
            other = get_byte(c, mod);
            BYTE(c, bytes[mod >> 3 & 7]) = (UINT8)other;
            put_byte(c, mod, mine);
         }
         CLK(c, mod >= 0xC0 ? 3 : op & 1 ? 17 : 13);
         break;
      }
      case 0x88: case 0x89:
         mod = fetch(c);
         if (mod < 0xC0)
            find_operand(c, mod);
         if (op & 1)
            put_word(c, mod, WORD(c, words[mod >> 3 & 7]));
         else
            put_byte(c, mod, BYTE(c, bytes[mod >> 3 & 7]));
         CLK(c, mod >= 0xC0 ? 2 : op & 1 ? 9 : 7);
         break;
      case 0x8A:
      {
         UINT32 value;

         mod   = fetch(c);
         value = get_byte(c, mod);
         BYTE(c, bytes[mod >> 3 & 7]) = (UINT8)value;
         CLK(c, mod >= 0xC0 ? 2 : 9);
         break;
      }
      case 0x8B:
         mod = fetch(c);
         set_word(c, words[mod >> 3 & 7], get_word(c, mod));
         CLK(c, mod >= 0xC0 ? 2 : 11);
         break;
      case 0x8C: case 0x8E:
         move_segment(c, op);
         break;
      case 0x8D:
         mod = fetch(c);
         if (mod < 0xC0)
         {
            find_operand(c, mod);
            set_word(c, words[mod >> 3 & 7], c->offset);
         }
         CLK(c, 5);
         break;
      case 0x8F:
      {
         UINT16 value;

         mod   = fetch(c);
         value = pop(c);
         if (mod < 0xC0)
            find_operand(c, mod);
         put_word(c, mod, value);
         CLK(c, 19);
         break;
      }
      case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
      {
         const UINT16 value = WORD(c, words[op & 7]);

         set_word(c, words[op & 7], WORD(c, AW));
         set_word(c, AW, value);
         CLK(c, 4);
         break;
      }
      case 0x98:
         BYTE(c, AH) = BYTE(c, AL) & 0x80 ? 0xFF : 0;
         CLK(c, 3);
         break;
      case 0x99:
         set_word(c, DW, BYTE(c, AH) & 0x80 ? 0xFFFF : 0);
         CLK(c, 8);
         break;
      case 0x9A:
      {
         const UINT16 to   = fetch_word(c);
         const UINT16 into = fetch_word(c);

         push(c, WORD(c, PS));
         push(c, c->ip);
         c->ip      = to;
         set_word(c, PS, into);
         c->flushed = true;
         CLK(c, 38);
         break;
      }
      case 0x9B:                         /* Nothing keeps POLL waiting */
         CLK(c, 5);
         break;
      case 0x9C:
         push(c, get_flags(c));
         CLK(c, 10);
         break;
      case 0x9D: case 0xCF:
         if (op == 0xCF)
         {
            c->ip      = pop(c);
            set_word(c, PS, pop(c));
            c->flushed = true;
            late      += 45;
         }
         set_flags(c, pop(c));
         CLK(c, 14);
         if (c->trap)                    /* After the next instruction */
         {
            traps++;
            if (++prefixes < MAX_PREFIXES)
               goto again;
         }
         break;
      case 0x9E:
         set_flags(c, (get_flags(c) & 0xFF00u) | (BYTE(c, AH) & 0xD5));
         CLK(c, 3);
         break;
      case 0x9F:
         BYTE(c, AH) = (UINT8)get_flags(c);
         CLK(c, 2);
         break;
      case 0xA0:
         BYTE(c, AL) = read_byte(c, data_segment(c, DS0) + fetch_word(c));
         CLK(c, 9);
         break;
      case 0xA1:
         set_word(c, AW, read_word(c, data_segment(c, DS0) + fetch_word(c)));
         CLK(c, 11);
         break;
      case 0xA2:
         write_byte(c, data_segment(c, DS0) + fetch_word(c), BYTE(c, AL));
         CLK(c, 7);
         break;
      case 0xA3:
         write_word(c, data_segment(c, DS0) + fetch_word(c), WORD(c, AW));
         CLK(c, 9);
         break;
      case 0xA8:
         calculate(c, AND, BYTE(c, AL), fetch(c), false);
         CLK(c, 5);
         break;
      case 0xA9:
         calculate(c, AND, WORD(c, AW), fetch_word(c), true);
         CLK(c, 6);
         break;
      case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
         BYTE(c, bytes[op & 7]) = fetch(c);
         CLK(c, 5);
         break;
      case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
         set_word(c, words[op & 7], fetch_word(c));
         CLK(c, 6);
         break;

      case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
      {
         const bool word = op & 1;
         UINT32 value;
         unsigned count  = 1;

         mod   = fetch(c);
         value = word ? get_word(c, mod) : get_byte(c, mod);
         if (op < 0xD0)
            count = fetch(c);
         else if (op & 2)
            count = BYTE(c, CL);
         CLK(c, (op < 0xD0 ? 9 : op & 2 ? 11 : 8) + (mod >= 0xC0 ? 0 : (op & 0xFC) == 0xC0 ? (word ? 11 : 7) : (word ? 13 : 9)));
         if (count)
            shift(c, mod, value, count, word, (op & 0xFE) == 0xD0);
         break;
      }
      case 0xC2: case 0xC3: case 0xCA: case 0xCB:
      {
         const UINT16 more = op & 1 ? 0 : fetch_word(c);

         c->ip      = pop(c);
         if (op & 8)
            set_word(c, PS, pop(c));
         set_word(c, SP, (UINT32)(WORD(c, SP) + more));
         c->flushed = true;
         CLK(c, op & 8 ? (op & 1 ? 29 : 30) : 20);
         break;
      }
      case 0xC4: case 0xC5:
         mod = fetch(c);
         set_word(c, words[mod >> 3 & 7], get_word(c, mod));
         set_word(c, op & 1 ? DS0 : DS1, get_next_word(c));
         CLK(c, 22);
         break;
      case 0xC6: case 0xC7:
         mod = fetch(c);
         if (mod < 0xC0)
            find_operand(c, mod);
         if (op & 1)
            put_word(c, mod, fetch_word(c));
         else
            put_byte(c, mod, fetch(c));
         CLK(c, mod < 0xC0 ? 8 : op & 1 ? 6 : 5);
         break;
      case 0xC8:
         enter(c);
         break;
      case 0xC9:
         set_word(c, SP, WORD(c, BP));
         set_word(c, BP, pop(c));
         CLK(c, 12);
         break;
      case 0xCC:
         interrupt(c, 3, BRK);
         CLK(c, 55);
         break;
      case 0xCD:
         interrupt(c, fetch(c), BRK);
         CLK(c, 56);
         break;
      case 0xCE:
         if (OF(c))
         {
            interrupt(c, VECTOR_OVERFLOW, BRK);
            CLK(c, 55);
         }
         else
            CLK(c, 3);
         break;

      case 0xD4:
         fetch(c);
         BYTE(c, AH) = BYTE(c, AL) / 10;
         BYTE(c, AL) = BYTE(c, AL) % 10;
         set_result(c, WORD(c, AW), true);
         CLK(c, 19);
         break;
      case 0xD5:
         fetch(c);
         BYTE(c, AL) = (UINT8)(BYTE(c, AL) + BYTE(c, AH) * 10);
         BYTE(c, AH) = 0;
         set_result(c, BYTE(c, AL), false);
         CLK(c, 20);
         break;
      case 0xD6:
         BYTE(c, AL) = CF(c) ? 0xFF : 0;
         CLK(c, 3);
         break;
      case 0xD7:
         BYTE(c, AL) = read_byte(c, data_segment(c, DS0) + (UINT16)(WORD(c, BW) + BYTE(c, AL)));
         CLK(c, 10);
         break;
      case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
         get_byte(c, fetch(c));
         CLK(c, 2);
         break;

      case 0xE0: case 0xE1: case 0xE2: case 0xE3:
      {
         const INT8 by = (INT8)fetch(c);
         bool taken;

         if (op == 0xE3)
            taken = WORD(c, CW) == 0;
         else
         {
            set_word(c, CW, WORD(c, CW) - 1u);
            taken = WORD(c, CW) && (op == 0xE2 || ZF(c) == (op == 0xE1));
         }
         if (taken)
            c->ip = (UINT16)(c->ip + by);
         CLK(c, taken ? (op == 0xE3 ? 15 : 17) : 8);
         break;
      }
      case 0xE4:
         BYTE(c, AL) = bus_io_read8(c->bus, fetch(c));
         CLK(c, 14);
         break;
      case 0xE5:
         set_word(c, AW, read_port(c, fetch(c)));
         CLK(c, 16);
         break;
      case 0xE6:
         bus_io_write8(c->bus, fetch(c), BYTE(c, AL));
         CLK(c, 10);
         break;
      case 0xE7:
         write_port(c, fetch(c), WORD(c, AW));
         CLK(c, 10);
         break;
      case 0xE8: case 0xE9:
      {
         const UINT16 by = fetch_word(c);

         if (op == 0xE8)
            push(c, c->ip);
         c->ip      = (UINT16)(c->ip + by);
         c->flushed = true;
         CLK(c, op == 0xE8 ? 22 : 12);
         break;
      }
      case 0xEA:
      {
         const UINT16 to   = fetch_word(c);
         const UINT16 into = fetch_word(c);

         c->ip      = to;
         set_word(c, PS, into);
         c->flushed = true;
         CLK(c, 15);
         break;
      }
      case 0xEB:
      {
         const INT8 by = (INT8)fetch(c);

         c->ip = (UINT16)(c->ip + by);
         CLK(c, 12);
         break;
      }
      case 0xEC:
         BYTE(c, AL) = bus_io_read8(c->bus, WORD(c, DW));
         CLK(c, 13);
         break;
      case 0xED:
         set_word(c, AW, read_port(c, WORD(c, DW)));
         CLK(c, 15);
         break;
      case 0xEE:
         bus_io_write8(c->bus, WORD(c, DW), BYTE(c, AL));
         CLK(c, 9);
         break;
      case 0xEF:
         write_port(c, WORD(c, DW), WORD(c, AW));
         CLK(c, 9);
         break;

      case 0xF0:
         c->blocked    = 1;
         CLK(c, 2);
         break;
      case 0xF1:
         interrupt(c, fetch(c), BRKS);
         CLK(c, 56);
         break;
      case 0xF4:
         c->halted     = true;
         c->cycles     = 0;
         break;
      case 0xF5:
         c->carry      = !CF(c);
         CLK(c, 2);
         break;
      case 0xF6: case 0xF7:
         calculate_one(c, op & 1);
         break;
      case 0xF8: case 0xF9:
         c->carry      = op & 1;
         CLK(c, 2);
         break;
      case 0xFA: case 0xFB:
         c->interrupts = op & 1;
         CLK(c, op & 1 ? 12 : 4);
         break;
      case 0xFC: case 0xFD:
         c->down       = op & 1;
         CLK(c, 2);
         break;
      case 0xFE: case 0xFF:
         run_group(c, op & 1);
         break;

      case 0x66: case 0x67:
         CLK(c, 10);
         break;
      default:                           /* Below 40 */
         calculate_operands(c, op);
         break;
   }
   c->prefixed = false;
   while (traps--)
      interrupt(c, VECTOR_TRAP, BRK);
   CLK(c, late);
}

/* What it reads ahead takes the bus while an instruction does not, or the next one waits */
static void read_ahead(v25_t *c)
{
   while (c->queue < 0)
   {
      c->queue++;
      if (c->spent > QUEUE_CYCLES)
         c->spent  -= QUEUE_CYCLES;
      else
         c->cycles -= QUEUE_CYCLES;
   }
   if (c->flushed)
   {
      c->queue   = 0;
      c->flushed = false;
      return;
   }
   while (c->spent >= QUEUE_CYCLES && c->queue < QUEUE)
   {
      c->spent -= QUEUE_CYCLES;
      c->queue++;
   }
}

void v25_run(v25_t *c, int clocks)
{
   const int divider = c->divider;
   const int total   = clocks + c->clocks_left;

   c->cycles      = total / divider;
   c->clocks_left = total % divider;
   while (c->cycles > 0)
   {
      const INT32 before = c->cycles;

      if (c->halted)
      {
         int priority;

         if (find_interrupt(c, c->pending & c->enabled, &priority) < 0)
         {
            /* A few at a time */
            c->cycles -= MIN(c->cycles, 16);
            run_timers(c, (INT64)(before - c->cycles) * divider);
            continue;
         }
         c->halted = false;
      }
      if (c->dma != NO_DMA)
         run_dma(c);
      else
      {
         if (!c->blocked && (c->pending & c->enabled) && ((c->pending & NMI) || c->interrupts))
            take_interrupt(c);
         if (c->blocked)
            c->blocked--;
         c->spent = 0;
         run_instruction(c);
         read_ahead(c);
         if (wants_dma(c, 0) || wants_dma(c, 1))
            c->dma = wants_dma(c, !c->last_dma) ? !c->last_dma : c->last_dma;
      }
      run_timers(c, (INT64)(before - c->cycles) * divider);
   }
}

void v25_set_line(v25_t *c, enum v25_line line, bool on)
{
   const bool was = c->line[line] != 0;

   c->line[line] = on;
   if (line == V25_INT)
   {
      c->pending = set_bits(c->pending, INTR, on);
      if (on)
         c->halted = false;
   }
   else if (on && !was)
   {
      c->pending  |= line == V25_NMI ? (UINT32)NMI : (UINT32)INTP0 << (line - V25_INTP0);
      if (line == V25_NMI)
         c->halted = false;
   }
}

UINT32 v25_get_pc(const v25_t *c)
{
   return segment(c, PS) + c->ip;
}

void v25_reset(v25_t *c)
{
   memset(c->timers,      0, sizeof(c->timers));
   memset(c->line,        0, sizeof(c->line));
   memset(c->serial[0],   0, sizeof(c->serial));
   memset(c->dma_mode,    0, sizeof(c->dma_mode));
   memset(c->priority,    7, sizeof(c->priority));
   c->sign         = 0;
   c->aux          = c->overflow = c->carry = 0;
   c->not_zero     = c->parity = 1;
   c->pending      = c->macro = c->switches = 0;
   c->enabled      = INTR | NMI;
   c->queue        = 0;
   c->clocks_left  = 0;
   c->ip           = 0;
   c->repeats      = false;
   c->bank         = 7 << 5;
   c->ibrk         = 1;
   c->f0           = c->f1 = c->trap = c->interrupts = c->down = 0;
   c->native       = c->native_mode = c->table == NULL;
   c->requested    = c->in_service = 0;
   c->edges        = 0;
   c->blocked      = 0;
   c->halted       = false;
   c->control0     = c->control1 = 0;
   c->dma          = NO_DMA;
   c->last_dma     = 0;
   c->prefixed     = false;
   c->flushed      = true;
   c->ram_enabled  = true;
   c->time_base    = 20;
   c->divider      = 8;
   c->refresh      = 0xFC;
   c->wait_control = 0xFFFF;
   c->registers_at = 0xFFE00;
   set_time_base(c);
   set_word(c, PS,  0xFFFF);
   set_word(c, SS,  0);
   set_word(c, DS0, 0);
   set_word(c, DS1, 0);
}

void v25_init(v25_t *c, const bus_t *bus, const UINT8 *table)
{
   int i;

   memset(c, 0, sizeof(*c));
   c->bus   = bus;
   c->table = table;
   for (i = 0; i < 256; i++)
   {
      const int folded = i ^ i >> 4;
      c->parity_of[i]  = (UINT8)(~(0x6996 >> (folded & 15)) & 1);
   }
   v25_reset(c);
}

void v25_save_state(const v25_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, offsetof(v25_t, bus));
}

void v25_load_state(v25_t *c, blockfile_t *file, const char *name)
{
   if (!blockfile_find_block(file, name))
      return;
   blockfile_read(file, c, offsetof(v25_t, bus));
   c->bank &= 7 << 5;
   if (!c->divider)
      c->divider = 8;
   if (c->dma > NO_DMA)
      c->dma     = NO_DMA;
   c->last_dma &= 1;
}
