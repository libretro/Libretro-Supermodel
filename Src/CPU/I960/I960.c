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
 * I960.c
 *
 * Intel 80960KB: see I960.h.
 */

#include <math.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "I960.h"
#include "CPU/AlwaysInline.h"
#include "OSD/Logger.h"

#define OLDMATH_LOGARITHMS
#include "Util/OldMath.h"

#define LN2          0.69314718055994530942

/* What the process and arithmetic controls consist of */
#define PC_PRIORITY(pc)  (((pc) >> 16) & 31)
#define PC_INTERRUPTED   0x2000
#define AC_LESS          4
#define AC_EQUAL         2
#define AC_GREATER       1
#define AC_CONDITION     7

/* Kinds of calls, kept with the previous frame pointer */
#define CALL_LOCAL       0
#define CALL_INTERRUPT   7

enum
{
   IRQ_CLEAR = 0,
   IRQ_ASSERTED,
   IRQ_HELD                         /* asserted, and has not been taken yet */
};

/* A latched one, or any line that is held: they are looked at together */
static INLINE UINT32 any_irq(const i960_t *cpu)
{
   UINT32 lines;

   memcpy(&lines, cpu->irq_lines, sizeof(lines));
   return (lines & IRQ_HELD * 0x01010101u) | cpu->irq_latched;
}
#define ANY_IRQ(cpu) (any_irq(cpu) != 0)

/* Fields of an instruction */
#define OPCODE(op)       ((op) >> 24)
#define FUNCTION(op)     (((op) >> 7) & 15)
#define SRC1(op)         ((op) & 31)
#define SRC2(op)         (((op) >> 14) & 31)
#define DST(op)          (((op) >> 19) & 31)
#define LITERAL1         0x0800
#define LITERAL2         0x1000
#define LITERAL_DST      0x2000

/* Those with a function, by both */
#define REG_OPCODE(op)   ((((op) >> 20) & 0xFF0) | FUNCTION(op))

#ifdef MSB_FIRST
#define BYTE_LANE(addr)  ((addr) ^ 3)
#define HALF_LANE(addr)  ((addr) ^ 2)
#else
#define BYTE_LANE(addr)  (addr)
#define HALF_LANE(addr)  (addr)
#endif

typedef union number
{
   double d;
   UINT64 bits;
} number_t;

typedef union single
{
   float f;
   UINT32 bits;
} single_t;

/******************************************************************************
 Memory
******************************************************************************/

static i960_page_t no_page;         /* of size 0 */

#define PAGE_OF(cpu, addr)  ((addr) >> I960_PAGE_SHIFT < I960_PAGES ? &(cpu)->pages[(addr) >> I960_PAGE_SHIFT] : &no_page)
#define OFFSET_OF(addr)     ((addr) & ((1u << I960_PAGE_SHIFT) - 1))

static UINT8 read8(i960_t *cpu, UINT32 addr)
{
   const i960_page_t *page = PAGE_OF(cpu, addr);
   const UINT32 offset     = OFFSET_OF(addr);

   if (offset < page->size)
   {
      cpu->icount -= page->waits;
      return page->read[BYTE_LANE(offset & page->mask)];
   }
   return bus_read8(cpu->bus, addr);
}

static UINT16 read16(i960_t *cpu, UINT32 addr)
{
   const i960_page_t *page = PAGE_OF(cpu, addr);
   const UINT32 offset     = OFFSET_OF(addr);
   UINT16 low;

   if (addr & 1)
   {
      low = read8(cpu, addr);
      return (UINT16)(low | (read8(cpu, addr + 1) << 8));
   }
   if (offset < page->size)
   {
      cpu->icount -= page->waits;
      memcpy(&low, page->read + HALF_LANE(offset & page->mask), sizeof(low));
      return low;
   }
   return bus_read16(cpu->bus, addr);
}

static UINT32 read32(i960_t *cpu, UINT32 addr)
{
   const i960_page_t *page = PAGE_OF(cpu, addr);
   const UINT32 offset     = OFFSET_OF(addr);

   if (addr & 3)
   {
      UINT32 data = read8(cpu, addr);

      data |= (UINT32)read8(cpu, addr + 1) << 8;
      data |= (UINT32)read8(cpu, addr + 2) << 16;
      return data | ((UINT32)read8(cpu, addr + 3) << 24);
   }
   if (offset < page->size)
   {
      UINT32 data;

      cpu->icount -= page->waits;
      memcpy(&data, page->read + (offset & page->mask), sizeof(data));
      return data;
   }
   return bus_read32(cpu->bus, addr);
}

static void write8(i960_t *cpu, UINT32 addr, UINT32 data)
{
   const i960_page_t *page = PAGE_OF(cpu, addr);
   const UINT32 offset     = OFFSET_OF(addr);

   if (offset < page->size && page->write)
   {
      cpu->icount -= page->waits;
      page->write[BYTE_LANE(offset & page->mask)] = (UINT8)data;
   }
   else
      bus_write8(cpu->bus, addr, (UINT8)data);
}

static void write16(i960_t *cpu, UINT32 addr, UINT32 data)
{
   const i960_page_t *page = PAGE_OF(cpu, addr);
   const UINT32 offset     = OFFSET_OF(addr);

   if (addr & 1)
   {
      write8(cpu, addr, data);
      write8(cpu, addr + 1, data >> 8);
   }
   else if (offset < page->size && page->write)
   {
      const UINT16 half = (UINT16)data;

      cpu->icount -= page->waits;
      memcpy(page->write + HALF_LANE(offset & page->mask), &half, sizeof(half));
   }
   else
      bus_write16(cpu->bus, addr, (UINT16)data);
}

static void write32(i960_t *cpu, UINT32 addr, UINT32 data)
{
   const i960_page_t *page = PAGE_OF(cpu, addr);
   const UINT32 offset     = OFFSET_OF(addr);

   if (addr & 3)
   {
      write8(cpu, addr, data);
      write8(cpu, addr + 1, data >> 8);
      write8(cpu, addr + 2, data >> 16);
      write8(cpu, addr + 3, data >> 24);
   }
   else if (offset < page->size && page->write)
   {
      cpu->icount -= page->waits;
      memcpy(page->write + (offset & page->mask), &data, sizeof(data));
   }
   else
      bus_write32(cpu->bus, addr, data);
}

/* What the CPU accesses for itself is always aligned */
#define READ_WORD(cpu, addr)         read32(cpu, (addr) & ~3u)
#define WRITE_WORD(cpu, addr, data)  write32(cpu, (addr) & ~3u, data)

/* The 16 local registers of a call, to or from where they are on the stack: a multiple of 64 bytes, so
 * that all of them are in the same memory if one is */
static INLINE UINT8 *find_frame(i960_t *cpu, UINT32 fp, bool writes)
{
   const i960_page_t *page = PAGE_OF(cpu, fp);
   const UINT32 offset     = OFFSET_OF(fp);

   if (offset + 64 > page->size || !page->write || (page->mask & 63) != 63)
      return NULL;
   cpu->icount            -= page->waits * 16;
   return writes ? page->write + (offset & page->mask) : (UINT8*)page->read + (offset & page->mask);
}

static void write_frame(i960_t *cpu, UINT32 fp, const UINT32 *registers)
{
   UINT8 *memory = find_frame(cpu, fp, true);
   int i;

   if (memory)
      memcpy(memory, registers, 64);
   else
      for (i = 0; i < 16; i++)
         WRITE_WORD(cpu, fp + i * 4, registers[i]);
}

static void read_frame(i960_t *cpu, UINT32 fp, UINT32 *registers)
{
   const UINT8 *memory = find_frame(cpu, fp, false);
   int i;

   if (memory)
      memcpy(registers, memory, 64);
   else
      for (i = 0; i < 16; i++)
         registers[i] = READ_WORD(cpu, fp + i * 4);
}

/* Instructions are said to come out of the cache, and wait for nothing */
static INLINE UINT32 fetch(i960_t *cpu)
{
   const UINT32 addr       = cpu->ip;
   const i960_page_t *page = PAGE_OF(cpu, addr);
   const UINT32 offset     = OFFSET_OF(addr);
   UINT32 data;

   cpu->ip = addr + 4;
   if (offset < page->size && !(addr & 3))
   {
      memcpy(&data, page->read + (offset & page->mask), sizeof(data));
      return data;
   }
   cpu->fetching = true;
   data          = bus_read32(cpu->bus, addr);
   cpu->fetching = false;
   return data;
}

static void stop(i960_t *cpu, const char *why, UINT32 what)
{
   if (cpu->fatal)
      return;
   ErrorLog("i960: %08X: %s (%08X)", (unsigned)cpu->pip, why, (unsigned)what);
   cpu->fatal  = true;
   cpu->icount = 0;
}

/* The address of a load, a store or an extended branch */
static ALWAYS_INLINE UINT32 effective_address(i960_t *cpu, UINT32 op)
{
   const UINT32 base = cpu->r[SRC2(op)];
   UINT32 scaled;

   if (!(op & 0x1000))
      return (op & 0x1FFF) + ((op & 0x2000) ? base : 0);

   scaled = cpu->r[SRC1(op)] << ((op >> 7) & 7);
   switch ((op >> 10) & 15)
   {
      case 0x4:
         return base;
      case 0x5:                     /* from the next instruction on */
         scaled = fetch(cpu);
         return scaled + cpu->ip;
      case 0x7:
         return base + scaled;
      case 0xC:
         return fetch(cpu);
      case 0xD:
         return fetch(cpu) + base;
      case 0xE:
         return fetch(cpu) + scaled;
      case 0xF:
         return fetch(cpu) + base + scaled;
      default:
         break;
   }
   stop(cpu, "no such addressing mode", op);
   return 0;
}

/******************************************************************************
 Calls and interrupts
******************************************************************************/

static void call(i960_t *cpu, UINT32 address, UINT32 kind, UINT32 stack)
{
   UINT32 *r         = cpu->r;
   const UINT32 fp   = r[I960_FP] & ~63u;

   cpu->icount      -= 9;
   r[I960_RIP]       = cpu->ip;
   if (cpu->depth < I960_CACHED_FRAMES)
   {
      memcpy(cpu->frames[cpu->depth], r, sizeof(cpu->frames[0]));
      cpu->frame_addresses[cpu->depth] = fp;
   }
   else
      write_frame(cpu, fp, r);
   cpu->depth++;

   cpu->ip           = address;
   r[I960_PFP]       = (r[I960_FP] & ~7u) | kind;
   /* The stack is passed as the one of what was interrupted would be lost otherwise */
   r[I960_FP]        = (stack + 63) & ~63u;
   r[I960_SP]        = r[I960_FP] + 64;
}

static void leave_frame(i960_t *cpu)
{
   UINT32 *r = cpu->r;

   r[I960_FP] = r[I960_PFP] & ~63u;
   cpu->depth--;
   if (cpu->depth >= 0 && cpu->depth < I960_CACHED_FRAMES)
      memcpy(r, cpu->frames[cpu->depth], sizeof(cpu->frames[0]));
   else
   {
      read_frame(cpu, r[I960_FP], r);
      /* The cached ones have been written to memory by then */
      if (cpu->depth < 0)
         cpu->depth = 0;
   }
   cpu->ip = r[I960_RIP];
}

static void take_interrupt(i960_t *cpu, UINT32 vector, UINT32 priority)
{
   const UINT32 table   = READ_WORD(cpu, cpu->prcb + 20);
   UINT32 stack         = READ_WORD(cpu, cpu->prcb + 24);
   const UINT32 handler = READ_WORD(cpu, table + 36 + (vector - 8) * 4);
   UINT32 fp;

   if (cpu->pc & PC_INTERRUPTED)    /* an interrupt within another stays on the stack */
      stack = cpu->r[I960_SP];
   call(cpu, handler, CALL_INTERRUPT, ((stack + 63) & ~63u) + 64);

   fp = cpu->r[I960_FP];
   WRITE_WORD(cpu, fp - 16, cpu->pc);
   WRITE_WORD(cpu, fp - 12, cpu->ac);
   WRITE_WORD(cpu, fp - 8, vector - 8);

   /* No tracing, supervisor mode, interrupted */
   cpu->pc = (cpu->pc & ~0x001F0401u) | (priority << 16) | 0x2002;
}

#define CAN_TAKE(cpu, priority) (PC_PRIORITY((cpu)->pc) < (UINT32)(priority) || (priority) == 31)

static void check_lines(i960_t *cpu)
{
   int line;

   if (!cpu->irq_latched)
   {
      for (line = 3; line >= 0; line--)
      {
         const INT32 vector = (cpu->icr >> (8 * line)) & 0xFF;

         if (cpu->irq_lines[line] == IRQ_HELD && vector && (!cpu->irq_latched || vector / 8 > cpu->irq_priority)
               && CAN_TAKE(cpu, vector / 8))
         {
            cpu->irq_latched  = true;
            cpu->irq_vector   = vector;
            cpu->irq_priority = vector / 8;
         }
      }
      if (!cpu->irq_latched)
         return;
      for (line = 0; line < 4; line++)
      {
         if (cpu->irq_lines[line] == IRQ_HELD && (INT32)((cpu->icr >> (8 * line)) & 0xFF) == cpu->irq_vector)
            cpu->irq_lines[line] = IRQ_ASSERTED;
      }
   }
   if (CAN_TAKE(cpu, cpu->irq_priority))
   {
      take_interrupt(cpu, (UINT32)cpu->irq_vector, (UINT32)cpu->irq_priority);
      cpu->irq_latched = false;
   }
}

/* Those that programs request, by bits in the interrupt table */
static void check_pending(i960_t *cpu)
{
   const UINT32 table = READ_WORD(cpu, cpu->prcb + 20);
   UINT32 priorities  = READ_WORD(cpu, table);
   int priority, bit;

   for (priority = 31; priority >= 0; priority--)
   {
      const UINT32 address = table + 4 + (priority / 4) * 4;
      const UINT32 vectors = 0xFFu << ((priority & 3) * 8);
      UINT32 pending;

      if (!(priorities & (1u << priority)) || !CAN_TAKE(cpu, priority))
         continue;
      pending = READ_WORD(cpu, address);
      for (bit = (priority & 3) * 8 + 7; bit >= (priority & 3) * 8; bit--)
      {
         if (!(pending & (1u << bit)))
            continue;
         pending &= ~(1u << bit);
         WRITE_WORD(cpu, address, pending);
         break;
      }
      if (!(pending & vectors))
         WRITE_WORD(cpu, table, priorities & ~(1u << priority));
      if (bit >= (priority & 3) * 8)
         take_interrupt(cpu, (UINT32)(bit + (priority / 4) * 32), (UINT32)priority);
      return;
   }
}

static void return_from_call(i960_t *cpu)
{
   const UINT32 fp   = cpu->r[I960_FP];
   const UINT32 kind = cpu->r[I960_PFP] & 7;

   cpu->icount -= 7;
   if (kind == CALL_LOCAL)
      leave_frame(cpu);
   else if (kind == CALL_INTERRUPT)
   {
      const UINT32 pc = READ_WORD(cpu, fp - 16);
      const UINT32 ac = READ_WORD(cpu, fp - 12);

      leave_frame(cpu);
      cpu->ac = ac;
      cpu->pc = pc;
      check_pending(cpu);
   }
   else
      stop(cpu, "no such kind of return", kind);
}

/* A message from one agent of the bus to another, here always from the CPU to itself */
static void inter_agent_message(i960_t *cpu, UINT32 address)
{
   UINT32 message[4];
   int i;

   for (i = 0; i < 4; i++)
      message[i] = READ_WORD(cpu, address + i * 4);
   switch (message[0] >> 24)
   {
      case 0x41:                    /* test for pending interrupts */
         check_pending(cpu);
         break;
      case 0x80:                    /* store the system's addresses */
         WRITE_WORD(cpu, message[1], cpu->sat);
         WRITE_WORD(cpu, message[1] + 4, cpu->prcb);
         break;
      case 0x93:                    /* start again */
         cpu->sat  = message[1];
         cpu->prcb = message[2];
         cpu->ip   = message[3];
         break;
      case 0x40:                    /* interrupt */
      case 0x89:                    /* purge the instruction cache */
      case 0x8F:                    /* breakpoints */
      case 0x91:                    /* stop */
      case 0x92:                    /* continue initialization */
         break;
      default:
         stop(cpu, "no such message", message[0]);
         break;
   }
}

/******************************************************************************
 Operands
******************************************************************************/

#define INT1(op)   (((op) & LITERAL1) ? SRC1(op) : r[SRC1(op)])
#define INT2(op)   (((op) & LITERAL2) ? SRC2(op) : r[SRC2(op)])

static INLINE void set_int(i960_t *cpu, UINT32 op, UINT32 value)
{
   if (op & LITERAL_DST)
      stop(cpu, "a result that goes nowhere", op);
   else
      cpu->r[DST(op)] = value;
}

static INLINE void set_ints(i960_t *cpu, UINT32 op, UINT32 low, UINT32 high)
{
   if (op & LITERAL_DST)
   {
      stop(cpu, "a result that goes nowhere", op);
      return;
   }
   cpu->r[DST(op)]     = low;
   cpu->r[DST(op) + 1] = high;
}

/* A register that floating point instructions address as a literal is one of
 * theirs, or a constant */
static double float_literal(const i960_t *cpu, UINT32 index)
{
   if (index < 4)
      return cpu->fp[index];
   return index == 0x16 ? 1.0 : 0.0;
}

static INLINE double get_single(const i960_t *cpu, UINT32 op, UINT32 literal, UINT32 index)
{
   single_t value;

   if (op & literal)
      return float_literal(cpu, index);
   value.bits = cpu->r[index];
   return value.f;
}

static INLINE double get_double(const i960_t *cpu, UINT32 op, UINT32 literal, UINT32 index)
{
   number_t value;

   if (op & literal)
      return float_literal(cpu, index);
   value.bits = cpu->r[index & 30] | ((UINT64)cpu->r[(index & 30) + 1] << 32);
   return value.d;
}

#define SINGLE1(op) get_single(cpu, op, LITERAL1, SRC1(op))
#define SINGLE2(op) get_single(cpu, op, LITERAL2, SRC2(op))
#define DOUBLE1(op) get_double(cpu, op, LITERAL1, SRC1(op))
#define DOUBLE2(op) get_double(cpu, op, LITERAL2, SRC2(op))

static void set_float_register(i960_t *cpu, UINT32 op, double value)
{
   if (DST(op) & 0x1C)
      stop(cpu, "a result that goes nowhere", op);
   else
      cpu->fp[DST(op)] = value;
}

static INLINE void set_single(i960_t *cpu, UINT32 op, double value)
{
   single_t rounded;

   if (op & LITERAL_DST)
      set_float_register(cpu, op, value);
   else
   {
      rounded.f       = (float)value;
      cpu->r[DST(op)] = rounded.bits;
   }
}

static INLINE void set_double(i960_t *cpu, UINT32 op, double value)
{
   number_t number;

   if (op & LITERAL_DST)
      set_float_register(cpu, op, value);
   else
   {
      number.d                   = value;
      cpu->r[DST(op) & 30]       = (UINT32)number.bits;
      cpu->r[(DST(op) & 30) + 1] = (UINT32)(number.bits >> 32);
   }
}

/* As the rounding mode has it */
static double round_float(const i960_t *cpu, double value)
{
   switch (cpu->ac >> 30)
   {
      case 0:
         return nearbyint(value);
      case 1:
         return floor(value);
      case 2:
         return ceil(value);
      default:
         return trunc(value);
   }
}

/* What does not fit becomes the largest or smallest there is */
static UINT32 float_to_int(double value)
{
   if (value >= 2147483647.0)
      return 0x7FFFFFFF;
   if (!(value > -2147483648.0))
      return 0x80000000;
   return (UINT32)(INT32)value;
}

static UINT64 float_to_long(double value)
{
   if (value >= 9223372036854775808.0)
      return ~((UINT64)1 << 63);
   if (!(value > -9223372036854775808.0))
      return (UINT64)1 << 63;
   return (UINT64)(INT64)value;
}

/* Extended reals: 64 bits of fraction, the integer bit included, then 15 of
 * exponent and the sign. The registers of the CPU have only the precision of a
 * double here. */
static void to_extended(double value, UINT32 *words)
{
   number_t number;
   UINT64 fraction;
   UINT32 exponent;

   number.d = value;
   exponent = (UINT32)(number.bits >> 52) & 0x7FF;
   fraction = (number.bits & (((UINT64)1 << 52) - 1)) << 11;
   if (exponent == 0x7FF)
   {
      fraction |= (UINT64)1 << 63;
      exponent  = 0x7FFF;
   }
   else if (exponent)
   {
      fraction |= (UINT64)1 << 63;
      exponent += 16383 - 1023;
   }
   else if (fraction)               /* denormal as a double only */
   {
      exponent  = 16383 - 1022;
      while (!(fraction >> 63))
      {
         fraction <<= 1;
         exponent--;
      }
   }
   words[0] = (UINT32)fraction;
   words[1] = (UINT32)(fraction >> 32);
   words[2] = ((UINT32)(number.bits >> 63) << 15) | exponent;
}

static double from_extended(const UINT32 *words)
{
   const UINT64 fraction = words[0] | ((UINT64)words[1] << 32);
   const UINT32 exponent = words[2] & 0x7FFF;
   number_t number;

   if (exponent == 0x7FFF)          /* infinity, or what fits of a NaN */
   {
      number.bits = (UINT64)0x7FF << 52;
      if (fraction << 1)
         number.bits |= ((UINT64)1 << 51) | ((fraction << 1) >> 12);
   }
   else
   {
      /* Not every compiler converts 64 bits without a sign */
      const double value = fraction >> 63 ? 2.0 * (double)(INT64)((fraction >> 1) | (fraction & 1)) : (double)(INT64)fraction;

      number.d = ldexp(value, (int)(exponent ? exponent : 1) - 16383 - 63);
   }
   return (words[2] & 0x8000) ? -number.d : number.d;
}

/******************************************************************************
 Instructions
******************************************************************************/

#define COMPARE(a, b)  ((a) < (b) ? AC_LESS : (a) == (b) ? AC_EQUAL : AC_GREATER)
#define SET_CONDITION(value)  (cpu->ac = (cpu->ac & ~(UINT32)AC_CONDITION) | (value))
#define BIT(n)         (1u << ((n) & 31))

/* The displacements count from the instruction, @ip is after it. The lower two
 * bits of an address are always 0. */
#define DISPLACEMENT24(op) ((UINT32)((INT32)((op) << 8) >> 8) - 4)
#define DISPLACEMENT13(op) ((UINT32)((INT32)((op) << 19) >> 19) - 4)

/* The highest bit that is set, ~0 if there is none */
static UINT32 highest_bit(UINT32 value)
{
   UINT32 bit = 31;

   if (!value)
      return ~0u;
   while (!(value & (1u << bit)))
      bit--;
   return bit;
}

static void move_registers(i960_t *cpu, UINT32 op, int count)
{
   UINT32 *to = &cpu->r[DST(op) & (count == 2 ? 30 : 28)];
   int i;

   if (op & LITERAL1)
   {
      for (i = 0; i < count; i++)
         to[i] = SRC1(op);
   }
   else
      memmove(to, &cpu->r[SRC1(op)], count * sizeof(*to));
}

static void move_extended(i960_t *cpu, UINT32 op)
{
   UINT32 words[3];

   if (op & LITERAL1)
      to_extended(float_literal(cpu, SRC1(op)), words);
   else
   {
      memcpy(words, &cpu->r[SRC1(op) & 28], sizeof(words));
      words[2] &= 0xFFFF;
   }
   if (op & LITERAL_DST)
      set_float_register(cpu, op, from_extended(words));
   else
      memcpy(&cpu->r[DST(op) & 28], words, sizeof(words));
}

/* The instructions that work on registers */
static ALWAYS_INLINE void execute_reg(i960_t *cpu, UINT32 op)
{
   UINT32 *r = cpu->r;
   UINT32 a, b;
   UINT64 wide;
   number_t number;

   switch (REG_OPCODE(op))
   {
      case 0x580:                   /* notbit */
         cpu->icount -= 2;
         set_int(cpu, op, INT2(op) ^ BIT(INT1(op)));
         break;
      case 0x581:                   /* and */
         cpu->icount--;
         set_int(cpu, op, INT2(op) & INT1(op));
         break;
      case 0x582:                   /* andnot */
         cpu->icount--;
         set_int(cpu, op, INT2(op) & ~INT1(op));
         break;
      case 0x583:                   /* setbit */
         cpu->icount -= 2;
         set_int(cpu, op, INT2(op) | BIT(INT1(op)));
         break;
      case 0x584:                   /* notand */
         cpu->icount--;
         set_int(cpu, op, ~INT2(op) & INT1(op));
         break;
      case 0x586:                   /* xor */
         cpu->icount--;
         set_int(cpu, op, INT2(op) ^ INT1(op));
         break;
      case 0x587:                   /* or */
         cpu->icount--;
         set_int(cpu, op, INT2(op) | INT1(op));
         break;
      case 0x588:                   /* nor */
         cpu->icount--;
         set_int(cpu, op, ~(INT2(op) | INT1(op)));
         break;
      case 0x589:                   /* xnor */
         cpu->icount--;
         set_int(cpu, op, ~(INT2(op) ^ INT1(op)));
         break;
      case 0x58A:                   /* not */
         cpu->icount--;
         set_int(cpu, op, ~INT1(op));
         break;
      case 0x58B:                   /* ornot */
         cpu->icount--;
         set_int(cpu, op, INT2(op) | ~INT1(op));
         break;
      case 0x58C:                   /* clrbit */
         cpu->icount -= 2;
         set_int(cpu, op, INT2(op) & ~BIT(INT1(op)));
         break;
      case 0x58D:                   /* notor */
         cpu->icount--;
         set_int(cpu, op, ~INT2(op) | INT1(op));
         break;
      case 0x58E:                   /* nand */
         cpu->icount -= 2;
         set_int(cpu, op, ~(INT2(op) & INT1(op)));
         break;
      case 0x58F:                   /* alterbit */
         cpu->icount -= 2;
         set_int(cpu, op, (cpu->ac & AC_EQUAL) ? INT2(op) | BIT(INT1(op)) : INT2(op) & ~BIT(INT1(op)));
         break;

      case 0x590:                   /* addo */
      case 0x591:                   /* addi */
         cpu->icount--;
         set_int(cpu, op, INT2(op) + INT1(op));
         break;
      case 0x592:                   /* subo */
      case 0x593:                   /* subi */
         cpu->icount--;
         set_int(cpu, op, INT2(op) - INT1(op));
         break;
      case 0x598:                   /* shro */
         cpu->icount--;
         a = INT1(op);
         set_int(cpu, op, a < 32 ? INT2(op) >> a : 0);
         break;
      case 0x59A:                   /* shrdi: divides, rounding towards 0 */
         cpu->icount--;
         a = INT1(op);
         b = INT2(op);
         if (a >= 32)
            b = 0;
         else if ((b & 0x80000000) && (b & ((1u << a) - 1)))
            b = (UINT32)((INT32)b >> a) + 1;
         else
            b = (UINT32)((INT32)b >> a);
         set_int(cpu, op, b);
         break;
      case 0x59B:                   /* shri */
         cpu->icount--;
         a = INT1(op);
         set_int(cpu, op, (UINT32)((INT32)INT2(op) >> (a < 32 ? a : 31)));
         break;
      case 0x59C:                   /* shlo */
      case 0x59E:                   /* shli */
         cpu->icount--;
         a = INT1(op);
         set_int(cpu, op, a < 32 ? INT2(op) << a : 0);
         break;
      case 0x59D:                   /* rotate */
         cpu->icount--;
         a = INT1(op) & 31;
         b = INT2(op);
         set_int(cpu, op, (b << a) | (b >> ((32 - a) & 31)));
         break;

      case 0x5A0:                   /* cmpo */
         cpu->icount--;
         a = INT1(op);
         b = INT2(op);
         SET_CONDITION(COMPARE(a, b));
         break;
      case 0x5A1:                   /* cmpi */
         cpu->icount--;
         a = INT1(op);
         b = INT2(op);
         SET_CONDITION(COMPARE((INT32)a, (INT32)b));
         break;
      case 0x5A2:                   /* concmpo: the second half of a check for a range */
         cpu->icount--;
         if (!(cpu->ac & AC_LESS))
            SET_CONDITION(INT1(op) <= INT2(op) ? AC_EQUAL : AC_GREATER);
         break;
      case 0x5A3:                   /* concmpi */
         cpu->icount--;
         if (!(cpu->ac & AC_LESS))
            SET_CONDITION((INT32)INT1(op) <= (INT32)INT2(op) ? AC_EQUAL : AC_GREATER);
         break;
      case 0x5A4:                   /* cmpinco */
         cpu->icount -= 2;
         a = INT1(op);
         b = INT2(op);
         SET_CONDITION(COMPARE(a, b));
         set_int(cpu, op, b + 1);
         break;
      case 0x5A5:                   /* cmpinci */
         cpu->icount -= 2;
         a = INT1(op);
         b = INT2(op);
         SET_CONDITION(COMPARE((INT32)a, (INT32)b));
         set_int(cpu, op, b + 1);
         break;
      case 0x5A6:                   /* cmpdeco */
         cpu->icount -= 2;
         a = INT1(op);
         b = INT2(op);
         SET_CONDITION(COMPARE(a, b));
         set_int(cpu, op, b - 1);
         break;
      case 0x5A7:                   /* cmpdeci */
         cpu->icount -= 2;
         a = INT1(op);
         b = INT2(op);
         SET_CONDITION(COMPARE((INT32)a, (INT32)b));
         set_int(cpu, op, b - 1);
         break;
      case 0x5AC:                   /* scanbyte: is any byte the same? */
         cpu->icount -= 2;
         a = INT1(op) ^ INT2(op);
         SET_CONDITION(!(a & 0xFF000000) || !(a & 0xFF0000) || !(a & 0xFF00) || !(a & 0xFF) ? AC_EQUAL : 0);
         break;
      case 0x5AE:                   /* chkbit */
         cpu->icount -= 2;
         SET_CONDITION((INT2(op) & BIT(INT1(op))) ? AC_EQUAL : 0);
         break;

      case 0x5B0:                   /* addc: the carry is where "equal" would be, the overflow at "greater" */
         cpu->icount -= 2;
         a    = INT1(op);
         b    = INT2(op);
         wide = (UINT64)b + a + ((cpu->ac >> 1) & 1);
         set_int(cpu, op, (UINT32)wide);
         SET_CONDITION(((UINT32)(wide >> 32) << 1) | ((((UINT32)wide ^ a) & ((UINT32)wide ^ b)) >> 31));
         break;
      case 0x5B2:                   /* subc */
         cpu->icount -= 2;
         a    = INT1(op);
         b    = INT2(op);
         wide = (UINT64)b + (UINT32)~a + ((cpu->ac >> 1) & 1);
         set_int(cpu, op, (UINT32)wide);
         SET_CONDITION(((UINT32)(wide >> 32) << 1) | (((b ^ a) & (b ^ (UINT32)wide)) >> 31));
         break;

      case 0x5CC:                   /* mov */
         cpu->icount -= 2;
         set_int(cpu, op, INT1(op));
         break;
      case 0x5DC:                   /* movl */
         cpu->icount -= 2;
         move_registers(cpu, op, 2);
         break;
      case 0x5EC:                   /* movt */
         cpu->icount -= 3;
         move_registers(cpu, op, 3);
         break;
      case 0x5FC:                   /* movq */
         cpu->icount -= 4;
         move_registers(cpu, op, 4);
         break;

      case 0x600:                   /* synmov */
         cpu->icount -= 6;
         a = INT1(op);
         b = READ_WORD(cpu, INT2(op));
         if (a == 0xFF000004)
            cpu->icr = b;
         else
            WRITE_WORD(cpu, a, b);
         SET_CONDITION(AC_EQUAL);
         break;
      case 0x602:                   /* synmovq */
         cpu->icount -= 12;
         a = INT1(op);
         b = INT2(op);
         if (a == 0xFF000010)
            inter_agent_message(cpu, b);
         else
         {
            WRITE_WORD(cpu, a,      READ_WORD(cpu, b));
            WRITE_WORD(cpu, a + 4,  READ_WORD(cpu, b + 4));
            WRITE_WORD(cpu, a + 8,  READ_WORD(cpu, b + 8));
            WRITE_WORD(cpu, a + 12, READ_WORD(cpu, b + 12));
         }
         SET_CONDITION(AC_EQUAL);
         break;

      case 0x640:                   /* spanbit: the highest that is clear */
         cpu->icount -= 10;
         a = highest_bit(~INT1(op));
         SET_CONDITION(a < 32 ? AC_EQUAL : 0);
         set_int(cpu, op, a);
         break;
      case 0x641:                   /* scanbit: the highest that is set */
         cpu->icount -= 10;
         a = highest_bit(INT1(op));
         SET_CONDITION(a < 32 ? AC_EQUAL : 0);
         set_int(cpu, op, a);
         break;
      case 0x644:                   /* dmovt: tells whether it is a decimal digit in ASCII */
         cpu->icount -= 7;
         a = INT1(op);
         SET_CONDITION(((a - '0') & 0xFF) > 9 ? AC_EQUAL : 0);
         set_int(cpu, op, a);
         break;
      case 0x645:                   /* modac */
         cpu->icount -= 10;
         a = INT1(op);
         b = INT2(op);
         set_int(cpu, op, cpu->ac);
         cpu->ac = (cpu->ac & ~a) | (b & a);
         break;

      case 0x650:                   /* modify */
         cpu->icount -= 4;
         a = INT1(op);
         set_int(cpu, op, (INT2(op) & a) | (r[DST(op)] & ~a));
         break;
      case 0x651:                   /* extract */
         cpu->icount -= 7;
         a = INT1(op);
         a = a < 32 ? r[DST(op)] >> a : 0;
         b = INT2(op);
         set_int(cpu, op, b < 32 ? a & ((1u << b) - 1) : a);
         break;
      case 0x655:                   /* modpc */
         cpu->icount -= 10;
         a = cpu->pc;
         b = INT2(op);
         cpu->pc = (a & ~b) | (r[DST(op)] & b);
         set_int(cpu, op, a);
         if (PC_PRIORITY(a) > PC_PRIORITY(cpu->pc))
            check_pending(cpu);
         break;

      case 0x660:                   /* calls */
         a = INT1(op);
         b = READ_WORD(cpu, cpu->sat + 152);     /* the table of system procedures */
         b = READ_WORD(cpu, b + 48 + a * 4);
         if (b & 3)
            stop(cpu, "a call of a supervisor", b);
         else
            call(cpu, b, CALL_LOCAL, r[I960_SP]);
         break;
      case 0x66D:                   /* flushreg */
      {
         int frame;

         for (frame = 0; frame < cpu->depth && frame < I960_CACHED_FRAMES; frame++)
            write_frame(cpu, cpu->frame_addresses[frame], cpu->frames[frame]);
         cpu->depth = 0;
         break;
      }
      case 0x66F:                   /* syncf */
         cpu->icount -= 4;
         break;

      case 0x670:                   /* emul */
         cpu->icount -= 37;
         wide = (UINT64)INT1(op) * INT2(op);
         set_ints(cpu, op, (UINT32)wide, (UINT32)(wide >> 32));
         break;
      case 0x671:                   /* ediv. Nothing happens in a division by 0. */
         cpu->icount -= 37;
         a    = INT1(op);
         wide = (op & LITERAL2) ? SRC2(op) : r[SRC2(op)] | ((UINT64)r[SRC2(op) + 1] << 32);
         if (a)
            set_ints(cpu, op, (UINT32)(wide % a), (UINT32)(wide / a));
         break;
      case 0x674:                   /* cvtir */
         cpu->icount -= 30;
         set_single(cpu, op, (double)(INT32)INT1(op));
         break;
      case 0x675:                   /* cvtilr */
         cpu->icount -= 30;
         set_double(cpu, op, (double)(INT32)INT1(op));
         break;
      case 0x676:                   /* scalerl */
         cpu->icount -= 30;
         set_double(cpu, op, ldexp(DOUBLE2(op), (INT32)INT1(op)));
         break;
      case 0x677:                   /* scaler */
         cpu->icount -= 30;
         set_single(cpu, op, ldexp(SINGLE2(op), (INT32)INT1(op)));
         break;

      case 0x680:                   /* atanr */
         cpu->icount -= 267;
         set_single(cpu, op, atan2(SINGLE2(op), SINGLE1(op)));
         break;
      case 0x681:                   /* logepr */
         cpu->icount -= 400;
         set_single(cpu, op, SINGLE2(op) * log1p(SINGLE1(op)) / LN2);
         break;
      case 0x682:                   /* logr */
         cpu->icount -= 438;
         set_single(cpu, op, SINGLE2(op) * log2(SINGLE1(op)));
         break;
      case 0x683:                   /* remr: from 67 up to 75878 cycles */
         cpu->icount -= 67;
         set_single(cpu, op, fmod(SINGLE2(op), SINGLE1(op)));
         break;
      case 0x685:                   /* cmpr */
         cpu->icount -= 10;
         {
            const double x = SINGLE1(op);
            const double y = SINGLE2(op);

            SET_CONDITION(x < y ? AC_LESS : x == y ? AC_EQUAL : x > y ? AC_GREATER : 0);
         }
         break;
      case 0x688:                   /* sqrtr */
         cpu->icount -= 104;
         set_single(cpu, op, sqrt(SINGLE1(op)));
         break;
      case 0x689:                   /* expr */
         cpu->icount -= 334;
         set_single(cpu, op, expm1(SINGLE1(op) * LN2));
         break;
      case 0x68A:                   /* logbnr */
         cpu->icount -= 37;
         set_single(cpu, op, logb(SINGLE1(op)));
         break;
      case 0x68B:                   /* roundr */
         cpu->icount -= 69;
         set_single(cpu, op, round_float(cpu, SINGLE1(op)));
         break;
      case 0x68C:                   /* sinr */
         cpu->icount -= 406;
         set_single(cpu, op, sin(SINGLE1(op)));
         break;
      case 0x68D:                   /* cosr */
         cpu->icount -= 406;
         set_single(cpu, op, cos(SINGLE1(op)));
         break;
      case 0x68E:                   /* tanr */
         cpu->icount -= 293;
         set_single(cpu, op, tan(SINGLE1(op)));
         break;

      case 0x690:                   /* atanrl */
         cpu->icount -= 350;
         set_double(cpu, op, atan2(DOUBLE2(op), DOUBLE1(op)));
         break;
      case 0x692:                   /* logrl */
         cpu->icount -= 438;
         set_double(cpu, op, DOUBLE2(op) * log2(DOUBLE1(op)));
         break;
      case 0x695:                   /* cmprl */
         cpu->icount -= 12;
         {
            const double x = DOUBLE1(op);
            const double y = DOUBLE2(op);

            SET_CONDITION(x < y ? AC_LESS : x == y ? AC_EQUAL : x > y ? AC_GREATER : 0);
         }
         break;
      case 0x698:                   /* sqrtrl */
         cpu->icount -= 104;
         set_double(cpu, op, sqrt(DOUBLE1(op)));
         break;
      case 0x699:                   /* exprl */
         cpu->icount -= 334;
         set_double(cpu, op, expm1(DOUBLE1(op) * LN2));
         break;
      case 0x69A:                   /* logbnrl */
         cpu->icount -= 37;
         set_double(cpu, op, logb(DOUBLE1(op)));
         break;
      case 0x69B:                   /* roundrl */
         cpu->icount -= 70;
         set_double(cpu, op, round_float(cpu, DOUBLE1(op)));
         break;
      case 0x69C:                   /* sinrl */
         cpu->icount -= 441;
         set_double(cpu, op, sin(DOUBLE1(op)));
         break;
      case 0x69D:                   /* cosrl */
         cpu->icount -= 441;
         set_double(cpu, op, cos(DOUBLE1(op)));
         break;
      case 0x69E:                   /* tanrl */
         cpu->icount -= 323;
         set_double(cpu, op, tan(DOUBLE1(op)));
         break;

      case 0x6C0:                   /* cvtri */
         cpu->icount -= 33;
         set_int(cpu, op, float_to_int(round_float(cpu, SINGLE1(op))));
         break;
      case 0x6C1:                   /* cvtril */
         cpu->icount -= 35;
         wide = float_to_long(round_float(cpu, SINGLE1(op)));
         set_ints(cpu, op, (UINT32)wide, (UINT32)(wide >> 32));
         break;
      case 0x6C2:                   /* cvtzri */
         cpu->icount -= 43;
         set_int(cpu, op, float_to_int(SINGLE1(op)));
         break;
      case 0x6C3:                   /* cvtzril */
         cpu->icount -= 44;
         wide = float_to_long(SINGLE1(op));
         set_ints(cpu, op, (UINT32)wide, (UINT32)(wide >> 32));
         break;
      case 0x6C9:                   /* movr */
         cpu->icount -= 5;
         set_single(cpu, op, SINGLE1(op));
         break;
      case 0x6D9:                   /* movrl */
         cpu->icount -= 6;
         set_double(cpu, op, DOUBLE1(op));
         break;
      case 0x6E1:                   /* movre, as Dead or Alive has it */
      case 0x6E9:                   /* movre */
         cpu->icount -= 8;
         move_extended(cpu, op);
         break;
      case 0x6E2:                   /* cpysre */
         cpu->icount -= 8;
         number.d = DOUBLE2(op);
         set_double(cpu, op, (number.bits >> 63) ? -fabs(DOUBLE1(op)) : fabs(DOUBLE1(op)));
         break;

      case 0x701:                   /* mulo */
      case 0x741:                   /* muli */
         cpu->icount -= 18;
         set_int(cpu, op, INT2(op) * INT1(op));
         break;
      case 0x708:                   /* remo */
         cpu->icount -= 37;
         a = INT1(op);
         if (a)
            set_int(cpu, op, INT2(op) % a);
         break;
      case 0x70B:                   /* divo: a game needs the 0 */
         cpu->icount -= 37;
         a = INT1(op);
         set_int(cpu, op, a ? INT2(op) / a : 0);
         break;
      case 0x748:                   /* remi */
         cpu->icount -= 37;
         a = INT1(op);
         if (a)
            set_int(cpu, op, a == ~0u ? 0 : (UINT32)((INT32)INT2(op) % (INT32)a));
         break;
      case 0x749:                   /* modi: has the sign of the divisor */
         cpu->icount -= 37;
         a = INT1(op);
         b = INT2(op);
         if (a)
         {
            UINT32 rest = a == ~0u ? 0 : (UINT32)((INT32)b % (INT32)a);

            if (rest && ((a ^ b) & 0x80000000))
               rest += a;
            set_int(cpu, op, rest);
         }
         break;
      case 0x74B:                   /* divi */
         cpu->icount -= 37;
         a = INT1(op);
         if (a)
            set_int(cpu, op, a == ~0u ? 0 - INT2(op) : (UINT32)((INT32)INT2(op) / (INT32)a));
         break;

      case 0x78B:                   /* divr */
         cpu->icount -= 35;
         set_single(cpu, op, SINGLE2(op) / SINGLE1(op));
         break;
      case 0x78C:                   /* mulr */
         cpu->icount -= 18;
         set_single(cpu, op, SINGLE2(op) * SINGLE1(op));
         break;
      case 0x78D:                   /* subr */
         cpu->icount -= 10;
         set_single(cpu, op, SINGLE2(op) - SINGLE1(op));
         break;
      case 0x78F:                   /* addr */
         cpu->icount -= 10;
         set_single(cpu, op, SINGLE2(op) + SINGLE1(op));
         break;
      case 0x79B:                   /* divrl */
         cpu->icount -= 77;
         set_double(cpu, op, DOUBLE2(op) / DOUBLE1(op));
         break;
      case 0x79C:                   /* mulrl */
         cpu->icount -= 36;
         set_double(cpu, op, DOUBLE2(op) * DOUBLE1(op));
         break;
      case 0x79D:                   /* subrl */
         cpu->icount -= 13;
         set_double(cpu, op, DOUBLE2(op) - DOUBLE1(op));
         break;
      case 0x79F:                   /* addrl */
         cpu->icount -= 13;
         set_double(cpu, op, DOUBLE2(op) + DOUBLE1(op));
         break;

      default:
         stop(cpu, "no such instruction", op);
         break;
   }
}

/* Loads and stores of more than one word. @cost: what each takes, when it goes on after a wait. */
static void run_burst(i960_t *cpu, UINT32 address, int first, int index, int count, bool writes, bool steps, int cost)
{
   for (; index < count; index++)
   {
      cpu->icount -= cost;
      if (writes)
         write32(cpu, address, cpu->r[first + index]);
      else
      {
         const UINT32 data = read32(cpu, address);

         if (!cpu->stalled)
            cpu->r[first + index] = data;
      }
      if (cpu->stalled)
      {
         cpu->in_burst       = true;
         cpu->burst_writes   = writes;
         cpu->burst_address  = address;
         cpu->burst_register = first;
         cpu->burst_index    = index;
         cpu->burst_count    = count;
         return;
      }
      if (steps)
         address += 4;
   }
   cpu->in_burst = false;
}

static INLINE void burst(i960_t *cpu, UINT32 op, int count, bool writes)
{
   const UINT32 address    = effective_address(cpu, op);
   const i960_page_t *page = PAGE_OF(cpu, address);

   run_burst(cpu, address, (int)(DST(op) & (count == 2 ? 30 : 28)), 0, count, writes,
         OFFSET_OF(address) < page->size || cpu->burst(cpu->bus->object, address), 0);
}

/* After a branch: whether it went back, and not far. For most it is known that there is nothing
 * else to it. */
#define FOLLOW_LOOP(cpu) do { \
      if ((cpu)->pip - (cpu)->ip <= I960_LOOP_SIZE && !(cpu)->in_loop \
            && (cpu)->other_branches[((cpu)->pip >> 2) % I960_BRANCHES] != (cpu)->pip) \
         follow_loop(cpu); \
   } while (0)
static void follow_loop(i960_t *cpu);

static ALWAYS_INLINE void execute_inline(i960_t *cpu, UINT32 op)
{
   UINT32 *r = cpu->r;
   UINT32 a, b;

   switch (OPCODE(op))
   {
      case 0x08:                    /* b */
         cpu->icount--;
         cpu->ip += DISPLACEMENT24(op);
         FOLLOW_LOOP(cpu);
         break;
      case 0x09:                    /* call */
         call(cpu, cpu->ip + DISPLACEMENT24(op), CALL_LOCAL, r[I960_SP]);
         break;
      case 0x0A:                    /* ret */
         return_from_call(cpu);
         break;
      case 0x0B:                    /* bal */
         cpu->icount -= 5;
         r[I960_G14] = cpu->ip;
         cpu->ip    += DISPLACEMENT24(op);
         break;

      case 0x10:                    /* bno */
         cpu->icount--;
         if (!(cpu->ac & AC_CONDITION))
         {
            cpu->ip += DISPLACEMENT24(op);
            FOLLOW_LOOP(cpu);
         }
         break;
      case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: /* bg to bo */
         cpu->icount--;
         if (cpu->ac & OPCODE(op) & AC_CONDITION)
         {
            cpu->ip = (cpu->ip + DISPLACEMENT24(op)) & ~3u;
            FOLLOW_LOOP(cpu);
         }
         break;

      case 0x18:                    /* faultno */
         cpu->icount--;
         break;
      case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: /* faultg to faulto */
         cpu->icount--;
         if (cpu->ac & OPCODE(op) & AC_CONDITION)
            stop(cpu, "a fault", op);
         break;

      case 0x20:                    /* testno */
         cpu->icount--;
         r[DST(op)] = !(cpu->ac & AC_CONDITION);
         break;
      case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27: /* testg to testo */
         cpu->icount--;
         r[DST(op)] = (cpu->ac & OPCODE(op) & AC_CONDITION) != 0;
         break;

      /* The first operand has the place of a result here */
      case 0x30:                    /* bbc */
      case 0x37:                    /* bbs */
         cpu->icount -= 4;
         a = (op & LITERAL_DST) ? DST(op) : r[DST(op)];
         if (((r[SRC2(op)] >> (a & 31)) & 1) == (OPCODE(op) & 1))
         {
            SET_CONDITION(AC_EQUAL);
            cpu->ip += DISPLACEMENT13(op);
            FOLLOW_LOOP(cpu);
         }
         else
            SET_CONDITION(0);
         break;
      case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: /* cmpobg to cmpoble */
         cpu->icount -= 4;
         a = (op & LITERAL_DST) ? DST(op) : r[DST(op)];
         b = r[SRC2(op)];
         a = COMPARE(a, b);
         SET_CONDITION(a);
         if (a & OPCODE(op))
         {
            cpu->ip = (cpu->ip + DISPLACEMENT13(op)) & ~3u;
            FOLLOW_LOOP(cpu);
         }
         break;
      case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F: /* cmpibno to cmpibo */
         cpu->icount -= 4;
         a = (op & LITERAL_DST) ? DST(op) : r[DST(op)];
         b = r[SRC2(op)];
         a = COMPARE((INT32)a, (INT32)b);
         SET_CONDITION(a);
         if (a & OPCODE(op))
         {
            cpu->ip = (cpu->ip + DISPLACEMENT13(op)) & ~3u;
            FOLLOW_LOOP(cpu);
         }
         break;

      case 0x80:                    /* ldob */
         cpu->icount -= 4;
         a = read8(cpu, effective_address(cpu, op));
         if (!cpu->stalled)
            r[DST(op)] = a;
         break;
      case 0x82:                    /* stob */
      case 0xC2:                    /* stib */
         cpu->icount -= 2;
         a = effective_address(cpu, op);
         write8(cpu, a, r[DST(op)]);
         break;
      case 0x84:                    /* bx */
         cpu->icount -= 3;
         cpu->ip = effective_address(cpu, op);
         break;
      case 0x85:                    /* balx */
         cpu->icount -= 5;
         a = effective_address(cpu, op);
         r[DST(op)] = cpu->ip;
         cpu->ip    = a;
         break;
      case 0x86:                    /* callx */
         a = effective_address(cpu, op);
         call(cpu, a, CALL_LOCAL, r[I960_SP]);
         break;
      case 0x88:                    /* ldos */
         cpu->icount -= 4;
         a = read16(cpu, effective_address(cpu, op));
         if (!cpu->stalled)
            r[DST(op)] = a;
         break;
      case 0x8A:                    /* stos */
      case 0xCA:                    /* stis */
         cpu->icount -= 2;
         a = effective_address(cpu, op);
         write16(cpu, a, r[DST(op)]);
         break;
      case 0x8C:                    /* lda */
         cpu->icount--;
         a = effective_address(cpu, op);
         r[DST(op)] = a;
         break;
      case 0x90:                    /* ld */
         cpu->icount -= 4;
         a = read32(cpu, effective_address(cpu, op));
         if (!cpu->stalled)
            r[DST(op)] = a;
         break;
      case 0x92:                    /* st */
         cpu->icount -= 2;
         a = effective_address(cpu, op);
         write32(cpu, a, r[DST(op)]);
         break;
      case 0x98:                    /* ldl */
         cpu->icount -= 5;
         burst(cpu, op, 2, false);
         break;
      case 0x9A:                    /* stl */
         cpu->icount -= 3;
         burst(cpu, op, 2, true);
         break;
      case 0xA0:                    /* ldt */
         cpu->icount -= 6;
         burst(cpu, op, 3, false);
         break;
      case 0xA2:                    /* stt */
         cpu->icount -= 4;
         burst(cpu, op, 3, true);
         break;
      case 0xB0:                    /* ldq */
         cpu->icount -= 7;
         burst(cpu, op, 4, false);
         break;
      case 0xB2:                    /* stq */
         cpu->icount -= 5;
         burst(cpu, op, 4, true);
         break;
      case 0xC0:                    /* ldib */
         cpu->icount -= 4;
         a = read8(cpu, effective_address(cpu, op));
         if (!cpu->stalled)
            r[DST(op)] = (UINT32)(INT32)(INT8)a;
         break;
      case 0xC8:                    /* ldis */
         cpu->icount -= 4;
         a = read16(cpu, effective_address(cpu, op));
         if (!cpu->stalled)
            r[DST(op)] = (UINT32)(INT32)(INT16)a;
         break;

      default:
         execute_reg(cpu, op);
         break;
   }
}

/******************************************************************************
 Waiting

 Games poll the video's status, or memory that an interrupt changes, until a frame is
 over: for most of the time that there is. While the CPU runs nothing else does. Such a
 loop then does the same again and again, and once an iteration has been seen the others
 are only counted.
******************************************************************************/

static void execute_any(i960_t *cpu, UINT32 op)
{
   execute_inline(cpu, op);
}

/* Those that there are most of have functions of their own, by the bits that say what they do: the
 * opcode, and which operands are literals, or how the address is made. */
#define REG_BITS(op, literals)  ((UINT32)(0x ## op >> 4) << 24 | (0x ## op & 15) << 7 | (literals) << 11)
#define MEMA_BITS(op, mode)     ((UINT32)0x ## op << 24 | (mode) << 13)
#define MEMB_BITS(op, mode)     ((UINT32)0x ## op << 24 | (mode) << 10)
#define COBR_BITS(op, literal)  ((UINT32)0x ## op << 24 | (literal) << 13)
#define CTRL_BITS(op)           ((UINT32)0x ## op << 24)

#define INSTRUCTIONS(REG, MEMA, MEMB, COBR, CTRL) \
   REG(580, 1)  REG(581, 0)  REG(581, 1)  REG(581, 2)  REG(582, 1)  REG(583, 1)  REG(586, 0)  REG(587, 0) \
   REG(587, 1)  REG(587, 2)  REG(58C, 1)  REG(590, 0)  REG(590, 1)  REG(590, 2)  REG(591, 0)  REG(591, 1) \
   REG(591, 2)  REG(592, 0)  REG(592, 1)  REG(592, 2)  REG(593, 0)  REG(598, 1)  REG(59C, 1)  REG(59E, 1) \
   REG(5A0, 4)  REG(5A0, 5)  REG(5A0, 6)  REG(5A1, 4)  REG(5A1, 5)  REG(5A1, 6)  REG(5A6, 1)  REG(5A6, 0) \
   REG(5AC, 4)  REG(5CC, 0)  REG(5CC, 1)  REG(5CC, 2)  REG(5CC, 3)  REG(5DC, 0)  REG(5EC, 0)  REG(5FC, 0) \
   REG(701, 0)  REG(741, 0)  REG(684, 4)  REG(6C0, 0)  REG(6C3, 3)  REG(6C9, 6)  REG(6C9, 0)  REG(78B, 0) \
   REG(78C, 0)  REG(78D, 0)  REG(78F, 0) \
   MEMA(80, 1)  MEMA(82, 1)  MEMA(88, 1)  MEMA(8A, 1)  MEMA(8C, 0)  MEMA(8C, 1)  MEMA(90, 0)  MEMA(90, 1) \
   MEMA(92, 1)  MEMA(C0, 1)  MEMA(C8, 1)  MEMA(CA, 1) \
   MEMB(80, 4)  MEMB(80, 7)  MEMB(80, 12) MEMB(82, 4)  MEMB(82, 12) MEMB(84, 4)  MEMB(88, 4)  MEMB(88, 7) \
   MEMB(88, 12) MEMB(88, 14) MEMB(8A, 4)  MEMB(8A, 12) MEMB(8C, 7)  MEMB(8C, 12) MEMB(8C, 13) MEMB(90, 4) \
   MEMB(90, 7)  MEMB(90, 12) MEMB(90, 13) MEMB(90, 14) MEMB(90, 15) MEMB(92, 4)  MEMB(92, 7)  MEMB(92, 12) \
   MEMB(92, 13) MEMB(92, 15) MEMB(98, 4)  MEMB(9A, 4)  MEMB(B0, 4)  MEMB(B2, 4)  MEMB(B2, 12) MEMB(C0, 4) \
   MEMB(C8, 4)  MEMB(CA, 4) \
   COBR(30, 0)  COBR(30, 1)  COBR(37, 0)  COBR(37, 1)  COBR(31, 0)  COBR(32, 0)  COBR(32, 1)  COBR(33, 0) \
   COBR(34, 0)  COBR(35, 0)  COBR(35, 1)  COBR(36, 0)  COBR(39, 0)  COBR(39, 1)  COBR(3A, 0)  COBR(3A, 1) \
   COBR(3B, 0)  COBR(3B, 1)  COBR(3C, 0)  COBR(3C, 1)  COBR(3D, 0)  COBR(3D, 1)  COBR(3E, 0)  COBR(3E, 1) \
   CTRL(08)     CTRL(09)     CTRL(0A)     CTRL(0B)     CTRL(11)     CTRL(12)     CTRL(13)     CTRL(14) \
   CTRL(15)     CTRL(16)

#define REG_MASK                0xFF003F80u
#define MEMA_MASK               0xFF003000u
#define MEMB_MASK               0xFF003C00u
#define COBR_MASK               0xFF002000u
#define CTRL_MASK               0xFF000000u

#define FUNCTION_OF(name, mask, bits) \
   static void name(i960_t *cpu, UINT32 op) { execute_inline(cpu, (op & ~(mask)) | (bits)); }
#define REG_FUNCTION(op, literals)  FUNCTION_OF(reg_ ## op ## _ ## literals, REG_MASK, REG_BITS(op, literals))
#define MEMA_FUNCTION(op, mode)     FUNCTION_OF(mema_ ## op ## _ ## mode, MEMA_MASK, MEMA_BITS(op, mode))
#define MEMB_FUNCTION(op, mode)     FUNCTION_OF(memb_ ## op ## _ ## mode, MEMB_MASK, MEMB_BITS(op, mode))
#define COBR_FUNCTION(op, literal)  FUNCTION_OF(cobr_ ## op ## _ ## literal, COBR_MASK, COBR_BITS(op, literal))
#define CTRL_FUNCTION(op)           FUNCTION_OF(ctrl_ ## op, CTRL_MASK, CTRL_BITS(op))

INSTRUCTIONS(REG_FUNCTION, MEMA_FUNCTION, MEMB_FUNCTION, COBR_FUNCTION, CTRL_FUNCTION)

#define REG_ENTRY(op, literals)     { reg_ ## op ## _ ## literals, REG_MASK, REG_BITS(op, literals) },
#define MEMA_ENTRY(op, mode)        { mema_ ## op ## _ ## mode, MEMA_MASK, MEMA_BITS(op, mode) },
#define MEMB_ENTRY(op, mode)        { memb_ ## op ## _ ## mode, MEMB_MASK, MEMB_BITS(op, mode) },
#define COBR_ENTRY(op, literal)     { cobr_ ## op ## _ ## literal, COBR_MASK, COBR_BITS(op, literal) },
#define CTRL_ENTRY(op)              { ctrl_ ## op, CTRL_MASK, CTRL_BITS(op) },

/* The last one is for all others */
static const struct
{
   void (*execute)(i960_t *cpu, UINT32 op);
   UINT32 mask, bits;
} instructions[] =
{
   INSTRUCTIONS(REG_ENTRY, MEMA_ENTRY, MEMB_ENTRY, COBR_ENTRY, CTRL_ENTRY)
   { execute_any, 0, 0 }
};

/* All masks are of these 15 bits */
#define KIND_OF(op)             ((op) >> 24 << 7 | ((op) >> 7 & 0x7F))
#define EXECUTE(cpu, op)        instructions[(cpu)->kinds[KIND_OF(op)]].execute(cpu, op)

static void find_kinds(i960_t *cpu)
{
   const unsigned any = sizeof(instructions) / sizeof(instructions[0]) - 1;
   unsigned i;
   UINT32 low;

   memset(cpu->kinds, (int)any, sizeof(cpu->kinds));
   for (i = 0; i < any; i++)
      for (low = 0; low < 0x80; low++)
         if (((instructions[i].bits ^ low << 7) & instructions[i].mask & 0x3F80) == 0)
            cpu->kinds[KIND_OF(instructions[i].bits | low << 7)] = (UINT8)i;
}

/* Their numbers have to be of 8 bits */
typedef char instructions_fit[sizeof(instructions) / sizeof(instructions[0]) <= 256 ? 1 : -1];

#define CODE_AT(page, addr) ((page)->read + (OFFSET_OF(addr) & (page)->mask))

/* What one instruction of a loop reads and writes, registers by bit. False if it is none of
 * those that such loops are made of. */
static bool decode_simple(UINT32 op, UINT32 *reads, UINT32 *writes, bool *is_long, bool *is_counter)
{
   const UINT32 base  = 1u << SRC2(op);
   const UINT32 index = 1u << SRC1(op);

   *reads      = 0;
   *writes     = 1u << DST(op);
   *is_long    = false;
   *is_counter = false;
   switch (OPCODE(op))
   {
      case 0x80: case 0x88: case 0x8C: case 0x90: case 0xC0: case 0xC8:   /* loads, lda */
         if (!(op & 0x1000))
         {
            *reads   = (op & 0x2000) ? base : 0;
            return true;
         }
         *is_long    = (op & 0x3000) == 0x3000;
         switch ((op >> 10) & 15)
         {
            case 0xC:
               return true;
            case 0x4: case 0xD:
               *reads = base;
               return true;
            case 0xE:
               *reads = index;
               return true;
            case 0x7: case 0xF:
               *reads = base | index;
               return true;
            default:
               return false;
         }
      case 0x58: case 0x59: case 0x5A: case 0x5C:
         *reads = ((op & LITERAL1) ? 0 : index) | ((op & LITERAL2) ? 0 : base);
         switch (REG_OPCODE(op))
         {
            case 0x590: case 0x591: case 0x592: case 0x593:   /* add and subtract */
               /* of a register and a number, which can be on either side of a sum */
               if ((op & (LITERAL1 | LITERAL2)) == LITERAL1)
                  *is_counter = DST(op) == SRC2(op);
               else if ((op & (LITERAL1 | LITERAL2)) == LITERAL2)
                  *is_counter = DST(op) == SRC1(op) && FUNCTION(op) < 2;
               return true;
            case 0x581: case 0x582: case 0x584: case 0x586: case 0x587:   /* and to or */
            case 0x598: case 0x59B: case 0x59C: case 0x59E:   /* shifts */
               return true;
            case 0x5A0: case 0x5A1: /* cmpo, cmpi */
               *writes = 0;
               return true;
            case 0x5CC:             /* mov */
               *reads  = (op & LITERAL1) ? 0 : index;
               return true;
            default:
               return false;
         }
      default:                      /* those that compare and branch */
         *writes = 0;
         *reads  = ((op & LITERAL_DST) ? 0 : 1u << DST(op)) | base;
         return OPCODE(op) >= 0x30 && OPCODE(op) <= 0x3F;
   }
}

/* Virtua Fighter 2 and others wait for a byte that an interrupt changes, but no longer than up to some time. They load
 * two timers at once, of which only the second counts:
 *
 *    ldob address,rA; cmpobne 0,rA,out;
 *    ldl address,rN; lda FFFFF,rN; and rN+1,rN,rN+1; cmpobe rN+1,rN,out; cmpobg rN+1,rM,back
 */
#define TIMED_LOOP 40                  /* bytes */
static bool find_timed_loop(const i960_t *cpu, i960_loop_t *loop, UINT32 size)
{
   const UINT32 *code = loop->code;
   const UINT32 low   = DST(code[3]);
   const UINT32 high  = low + 1;
   const UINT32 limit = SRC2(code[9]);

   /* ...or for a time alone, as House of the Dead: ldl address,rN; cmpibg rN+1,rM,back */
   if (     cpu->timers && size == 12 && (code[0] & 0xFF003C00) == 0x98003000 && cpu->timers(cpu->bus->object, code[1])
         && !(DST(code[0]) & 1) && (code[2] & 0xFF002000) == 0x39000000 && DST(code[2]) == DST(code[0]) + 1
         && SRC2(code[2]) != DST(code[0]) && SRC2(code[2]) != DST(code[2]))
   {
      loop->value     = (int)DST(code[2]);
      loop->limit     = (int)SRC2(code[2]);
      return true;
   }
   if (!cpu->timers || size != TIMED_LOOP || limit == low || limit == high || limit == DST(code[0]) || (low & 1))
      return false;
   if ((code[0] & 0xFF003C00) != 0x80003000 || (code[2] & 0xFF002000) != 0x35002000 || SRC2(code[2]) != DST(code[0]))
      return false;
   if (     (code[3] & 0xFF003C00) != 0x98003000 || !cpu->timers(cpu->bus->object, code[4])
         || (code[5] & 0xFF003C00) != 0x8C003000 || DST(code[5]) != low)
      return false;
   if (     (code[7] & 0xFF003F80) != 0x58000080 || DST(code[7]) != high
         || !(     (SRC1(code[7]) == low && SRC2(code[7]) == high) || (SRC1(code[7]) == high && SRC2(code[7]) == low)))
      return false;
   if (     (code[8] & 0xFF002000) != 0x32000000 || DST(code[8]) != high || SRC2(code[8]) != low
         || (code[9] & 0xFF002000) != 0x31000000 || DST(code[9]) != high)
      return false;
   /* All branches but the last leave it */
   if (12 + DISPLACEMENT13(code[2]) < size || 36 + DISPLACEMENT13(code[8]) < size)
      return false;
   loop->value        = (int)high;
   loop->limit        = (int)limit;
   return true;
}

/* Whether the loop from @head to the branch @last does the same each time as long as what it
 * loads does not change */
static bool find_loop(i960_t *cpu, i960_loop_t *loop, UINT32 head, UINT32 last)
{
   const i960_page_t *page = PAGE_OF(cpu, head);
   UINT32 counters = 0, used = 0, early = 0, written = 0;
   bool compared   = false;
   UINT32 addr;

   loop->branch    = 0;
   if (     OFFSET_OF(last) >= page->size || PAGE_OF(cpu, last) != page || (head & 3)
         || (last & page->mask) - (head & page->mask) != last - head)
      return false;
   memcpy(loop->code, CODE_AT(page, head), last + 4 - head);
   loop->is_timed  = find_timed_loop(cpu, loop, last + 4 - head);
   loop->counts    = false;
   loop->failures  = 0;
   if (loop->is_timed)
   {
      loop->branch   = last;
      loop->head     = head;
      loop->counters = 0;
      return true;
   }
   for (addr = head; addr <= last; addr += 4)
   {
      UINT32 op, to, reads, writes;
      bool is_long, is_counter;

      op = loop->code[(addr - head) / 4];
      if (OPCODE(op) == 0x08 || (OPCODE(op) >= 0x10 && OPCODE(op) <= 0x17))
      {
         /* b, only at the end, or a branch by a comparison, which has to be of this iteration */
         if (OPCODE(op) == 0x08 ? addr != last : !compared)
            return false;
         to = addr + 4 + DISPLACEMENT24(op);
      }
      else
      {
         if (!decode_simple(op, &reads, &writes, &is_long, &is_counter))
            return false;
         if (is_counter)
         {
            if (counters & writes)
               return false;
            counters |= writes;
            continue;
         }
         if (!writes)
            compared  = true;
         early       |= reads & ~written;
         used        |= reads | writes;
         written     |= writes;
         if (is_long)
            addr     += 4;
         if (OPCODE(op) >= 0x40)
            continue;
         to = addr + 4 + DISPLACEMENT13(op);
      }
      /* All branches but the last leave it */
      if (addr != last && to - head <= last - head)
         return false;
   }
   /* Nothing but the counters is taken over from one iteration to the next */
   if (addr != last + 4 || (counters & used) || (early & written))
      return false;
   loop->branch    = last;
   loop->head      = head;
   loop->counters  = counters;
   return true;
}

/* That it goes on for @iterations more. An interrupted one may be among them. */
static int cycles_left(UINT32 iterations, int cost)
{
   const INT64 cycles = ((INT64)iterations - 1) * cost;

   return cycles <= 0 ? 0 : cycles > 0x7FFFFFFF ? 0x7FFFFFFF : (int)cycles;
}

/* How many iterations there are before a timer is where it is waited for. The last one that there is time for is not
 * among them, so that it is read then. */
static int skip_timed(i960_t *cpu, const i960_loop_t *loop, UINT32 before, int cost, bool alone)
{
   const UINT32 now   = cpu->r[loop->value];
   const UINT32 limit = cpu->r[loop->limit];
   UINT32 iterations, count;

   /* It may stand still, or have been set to something else. It has 20 bits: a limit that is higher than all it can be
    * is none that is waited for, whether it is below 0 or not. */
   if (before - now != (UINT32)cost || now <= limit)
      return 0;
   iterations       = (now - limit - 1) / (UINT32)cost;
   count            = MIN(iterations, (UINT32)(cpu->icount - 1) / (UINT32)cost);
   cpu->r[loop->value] -= count * (UINT32)cost;
   if (alone)
      cpu->waits    = cycles_left(iterations - count, cost);
   return (int)count;
}

/******************************************************************************
 Counting

 Many games lose time in loops that do nothing but count down, in a register or in a variable on the stack, and some
 have hardly another instruction in a frame. If each value that a loop has is one that changes by the same amount from
 one iteration to the next, all of them can be calculated, for as long as each comparison has the same result.
******************************************************************************/

/* A value in the next iteration, and what is added to it in each after that */
typedef struct linear
{
   UINT32 at;
   UINT32 step;
} linear_t;

typedef struct count
{
   linear_t r[32];
   linear_t cell;                   /* the variable, */
   UINT32 address;
   const UINT8 *cell_at;            /* and where it is, 1 and NULL if there is none. It may be seen at other addresses. */
   UINT32 iterations;               /* for which all comparisons have the same results */
   UINT32 condition;                /* that of the last one, 0 if there is none */
   linear_t locals[16];             /* what a call in it puts aside, */
   UINT8 *frame;                    /* in memory there if the CPU has no room for it */
   bool calls;                      /* if there is one */
   bool sees_frame;                 /* it reads or writes there by itself */
} count_t;

/* Instructions of an iteration, those of a function that is called included */
#define COUNT_LENGTH 48

/* The word of simple memory there, or NULL */
static UINT8 *find_cell(i960_t *cpu, UINT32 addr, bool writes)
{
   const i960_page_t *page = PAGE_OF(cpu, addr);

   if ((addr & 3) || OFFSET_OF(addr) >= page->size || (writes && !page->write))
      return NULL;
   return (writes ? page->write : (UINT8 *)page->read) + (OFFSET_OF(addr) & page->mask);
}

/* The iterations from the first on for which @from + @step * n is not outside of 0 to @range */
static UINT32 iterations_within(INT64 from, INT64 step, INT64 range)
{
   INT64 count;

   if (!step)
      return 0xFFFFFFFF;
   count = (step > 0 ? range - from : from) / (step > 0 ? step : -step) + 1;
   return count > (INT64)0xFFFFFFFF ? 0xFFFFFFFF : (UINT32)count;
}

static void compare_linear(count_t *c, const linear_t *a, const linear_t *b, bool is_signed)
{
   const UINT32 bias = is_signed ? 0x80000000 : 0;     /* then both are in order without a sign */
   const INT64 x     = (INT64)(a->at ^ bias);
   const INT64 y     = (INT64)(b->at ^ bias);
   const INT64 less  = (INT64)(INT32)b->step - (INT32)a->step;      /* what is added to y - x */
   UINT32 count      = MIN(iterations_within(x, (INT32)a->step, 0xFFFFFFFF), iterations_within(y, (INT32)b->step, 0xFFFFFFFF));

   c->condition      = x < y ? AC_LESS : x == y ? AC_EQUAL : AC_GREATER;
   if (x == y)
      count          = less ? 1 : count;
   else if (x < y)
      count          = MIN(count, less < 0 ? iterations_within(y - x - 1, less, 0) : 0xFFFFFFFF);
   else
      count          = MIN(count, less > 0 ? iterations_within(x - y - 1, -less, 0) : 0xFFFFFFFF);
   c->iterations     = MIN(c->iterations, count);
}

/* The address of a load, a store or lda. @word: the one after the instruction */
static bool linear_address(const count_t *c, UINT32 op, UINT32 word, linear_t *addr, bool *is_long)
{
   const linear_t *base = &c->r[SRC2(op)];
   UINT32 mode          = 4;

   *is_long   = false;
   addr->at   = op & 0x1FFF;
   addr->step = 0;
   if (!(op & 0x1000))
   {
      if (!(op & 0x2000))
         return true;
   }
   else
   {
      mode     = (op >> 10) & 15;
      *is_long = mode == 0xC || mode == 0xD;
      addr->at = *is_long ? word : 0;
      if (mode == 0xC)
         return true;
   }
   addr->at  += base->at;
   addr->step = base->step;
   return mode == 4 || mode == 0xD;
}

/* An instruction of the loop, or of a function that it calls. That has to be in ROM. */
static bool get_instruction(i960_t *cpu, const i960_loop_t *loop, UINT32 addr, UINT32 *op)
{
   const i960_page_t *page = PAGE_OF(cpu, addr);

   *op = 0;
   if (addr - loop->head <= loop->branch - loop->head)
      *op = loop->code[(addr - loop->head) / 4];
   else if ((addr & 3) || OFFSET_OF(addr) >= page->size || page->write)
      return false;
   else
      memcpy(op, CODE_AT(page, addr), sizeof(*op));
   return true;
}

/* A load or a store of the loop */
static void note_access(i960_t *cpu, count_t *c, UINT32 addr)
{
   const UINT8 *at = find_cell(cpu, addr & ~3u, false);

   if (c->frame && at && at >= c->frame && at < c->frame + 64)
      c->sees_frame = true;
}

/* What a load gives, without taking time. False if it could be something else the next time. */
static bool load_constant(i960_t *cpu, UINT32 opcode, UINT32 addr, UINT32 *value)
{
   const int icount      = cpu->icount;
   const int requested   = cpu->requested;

   if ((OFFSET_OF(addr) | 3) >= PAGE_OF(cpu, addr)->size && !(cpu->steady && cpu->steady(cpu->bus->object, addr)))
      return false;
   switch (opcode)
   {
      case 0x80: *value = read8(cpu, addr);                         break;
      case 0x88: *value = read16(cpu, addr);                        break;
      case 0x90: *value = read32(cpu, addr);                        break;
      case 0xC0: *value = (UINT32)(INT32)(INT8)read8(cpu, addr);    break;
      default:   *value = (UINT32)(INT32)(INT16)read16(cpu, addr);  break;
   }
   cpu->icount    = icount;
   cpu->requested = requested;
   return true;
}

/* Goes through the next iteration. False if there is something in it that does not fit, or if it goes another way than
 * the one before, @path: it would not take the same time. */
static bool count_iteration(i960_t *cpu, const i960_loop_t *loop, const UINT32 *path, count_t *c)
{
   UINT32 pc = loop->head;
   bool called = false;
   int n;

   for (n = 0; n < COUNT_LENGTH; n++)
   {
      const UINT32 here = pc;
      UINT32 op, opcode, word;
      linear_t *to;
      linear_t a, b;
      bool is_long;

      if (here != path[n] || (!called && here - loop->head > loop->branch - loop->head) || !get_instruction(cpu, loop, here, &op))
         return false;
      get_instruction(cpu, loop, here + 4, &word);
      pc     += 4;
      opcode  = OPCODE(op);
      to      = &c->r[DST(op)];
      a.at    = SRC1(op);
      a.step  = 0;
      b.at    = SRC2(op);
      b.step  = 0;
      switch (opcode)
      {
         case 0x80:                 /* ldob, ldos, ld, ldib, ldis */
         case 0x88:
         case 0x90:
         case 0xC0:
         case 0xC8:
            if (!linear_address(c, op, word, &a, &is_long) || a.step)
               return false;
            pc      += is_long ? 4 : 0;
            note_access(cpu, c, a.at);
            if (c->cell_at && find_cell(cpu, a.at & ~3u, false) == c->cell_at)
            {
               if (opcode != 0x90 || (a.at & 3))
                  return false;
               *to   = c->cell;
               break;
            }
            if ((opcode == 0x90 && (a.at & 3)) || ((opcode & 8) && (a.at & 1)) || !load_constant(cpu, opcode, a.at, &to->at))
               return false;
            to->step = 0;
            break;
         case 0x92:                 /* st */
            if (!linear_address(c, op, word, &a, &is_long) || a.step || a.at != c->address)
               return false;
            pc      += is_long ? 4 : 0;
            note_access(cpu, c, a.at);
            c->cell  = *to;
            break;
         case 0x8C:                 /* lda */
            if (!linear_address(c, op, word, &a, &is_long))
               return false;
            pc      += is_long ? 4 : 0;
            *to      = a;
            break;

         case 0x58:
         case 0x59:
         case 0x5A:
         case 0x5C:
            if (!(op & LITERAL1))
               a = c->r[SRC1(op)];
            if (!(op & LITERAL2))
               b = c->r[SRC2(op)];
            if ((op & LITERAL_DST) && (opcode != 0x5A || FUNCTION(op) > 1))
               return false;
            switch (REG_OPCODE(op))
            {
               case 0x590:
               case 0x591:
                  to->at   = b.at + a.at;
                  to->step = b.step + a.step;
                  break;
               case 0x592:
               case 0x593:
                  to->at   = b.at - a.at;
                  to->step = b.step - a.step;
                  break;
               case 0x5CC:
                  *to      = a;
                  break;
               case 0x5A0:
               case 0x5A1:
                  compare_linear(c, &a, &b, FUNCTION(op) & 1);
                  break;
               case 0x5A4:
               case 0x5A5:
               case 0x5A6:
               case 0x5A7:
                  compare_linear(c, &a, &b, FUNCTION(op) & 1);
                  to->at   = b.at + ((FUNCTION(op) & 2) ? ~(UINT32)0 : 1);
                  to->step = b.step;
                  break;
               /* These only with what stays the same */
               case 0x581:
               case 0x586:
               case 0x587:
               case 0x598:
               case 0x59C:
               case 0x59E:
                  if (a.step || b.step)
                     return false;
                  to->step = 0;
                  to->at   = FUNCTION(op) == 1 ? b.at & a.at : FUNCTION(op) == 6 ? b.at ^ a.at : FUNCTION(op) == 7 ? b.at | a.at
                     : a.at > 31 ? 0 : FUNCTION(op) == 8 ? b.at >> a.at : b.at << a.at;
                  break;
               default:
                  return false;
            }
            break;

         case 0x08:
            pc += DISPLACEMENT24(op);
            break;
         case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
            if (!c->condition)
               return false;
            if (c->condition & opcode & AC_CONDITION)
               pc  = (pc + DISPLACEMENT24(op)) & ~3u;
            break;
         case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36:
         case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E:
            a.at = DST(op);
            if (!(op & LITERAL_DST))
               a = *to;
            b    = c->r[SRC2(op)];
            compare_linear(c, &a, &b, (opcode & 8) != 0);
            if (c->condition & opcode & AC_CONDITION)
               pc  = (pc + DISPLACEMENT13(op)) & ~3u;
            break;

         case 0x09:                 /* call() */
            if (     c->calls || c->r[I960_FP].step || c->r[I960_SP].step
                  || (cpu->depth >= I960_CACHED_FRAMES && (!c->frame || (c->r[I960_FP].at ^ cpu->r[I960_FP]) & ~63u)))
               return false;
            c->r[I960_RIP].at   = pc;
            c->r[I960_RIP].step = 0;
            memcpy(c->locals, c->r, sizeof(c->locals));
            c->r[I960_PFP].at   = c->r[I960_FP].at & ~7u;
            c->r[I960_PFP].step = 0;
            c->r[I960_FP].at    = (c->r[I960_SP].at + 63) & ~63u;
            c->r[I960_SP].at    = c->r[I960_FP].at + 64;
            c->calls            = true;
            called              = true;
            pc                 += DISPLACEMENT24(op);
            break;
         case 0x0A:                 /* leave_frame() */
            if (!called || c->r[I960_PFP].step || (c->r[I960_PFP].at & 7))
               return false;
            c->r[I960_FP].at    = c->r[I960_PFP].at & ~63u;
            c->r[I960_FP].step  = 0;
            memcpy(c->r, c->locals, sizeof(c->locals));
            called              = false;
            pc                  = c->r[I960_RIP].at;
            break;
         default:
            return false;
      }
      if (pc == loop->head)
         return here == loop->branch && !called && !(c->calls && c->sees_frame);
   }
   return false;
}

/* The one place that the loop writes to, 1 if there is none. Its address must not come from what the loop changes: that
 * would be seen later. */
static UINT32 find_counter_cell(const i960_t *cpu, const i960_loop_t *loop)
{
   const UINT32 size = loop->branch + 4 - loop->head;
   linear_t addr;
   bool is_long;
   count_t c;
   UINT32 at;
   int i;

   for (i = 0; i < 32; i++)
   {
      c.r[i].at   = cpu->r[i];
      c.r[i].step = 0;
   }
   for (at = 0; at < size; at += 4)
   {
      const UINT32 op = loop->code[at / 4];

      if (OPCODE(op) < 0x80)
         continue;
      if (!linear_address(&c, op, at + 4 < size ? loop->code[at / 4 + 1] : 0, &addr, &is_long))
         return 1;
      if (OPCODE(op) == 0x92)
         return addr.at;
      if (is_long)
         at      += 4;
   }
   return 1;
}

/* After an iteration of @cost cycles, before which the registers were @before and the cell @cell_before. False if it
 * does more than to count. */
static bool count_loop(i960_t *cpu, const i960_loop_t *loop, const UINT32 *before, UINT32 cell_before, UINT32 address,
      const UINT32 *path, int cost, bool alone)
{
   UINT8 *cell = address == 1 ? NULL : find_cell(cpu, address, true);
   linear_t first[33];
   UINT32 count;
   count_t c;
   int i;

   for (i = 0; i < 32; i++)
   {
      c.r[i].at   = cpu->r[i];
      c.r[i].step = cpu->r[i] - before[i];
   }
   c.address      = address;
   c.cell_at      = cell;
   c.cell.at      = 0;
   c.cell.step    = 0;
   if (cell)
   {
      memcpy(&c.cell.at, cell, sizeof(c.cell.at));
      c.cell.step = c.cell.at - cell_before;
   }
   c.iterations   = 0xFFFFFFFF;
   c.condition    = 0;
   c.calls        = false;
   c.sees_frame   = false;
   c.frame        = cpu->depth < I960_CACHED_FRAMES ? NULL : find_cell(cpu, cpu->r[I960_FP] & ~63u, true);
   if (c.frame && find_cell(cpu, (cpu->r[I960_FP] & ~63u) + 60, true) != c.frame + 60)
      c.frame = NULL;
   /* The loop itself may be in RAM */
   if (c.frame && CODE_AT(PAGE_OF(cpu, loop->head), loop->branch) >= c.frame
         && CODE_AT(PAGE_OF(cpu, loop->head), loop->head) < c.frame + 64)
      c.sees_frame = true;
   memcpy(first, c.r, sizeof(c.r));
   first[32]      = c.cell;
   if (!count_iteration(cpu, loop, path, &c))
      return false;
   /* What it was taken to be is what an iteration makes of it, and so on */
   for (i = 0; i < 33; i++)
   {
      const linear_t *now = i < 32 ? &c.r[i] : &c.cell;
      if (now->at != first[i].at + first[i].step || now->step != first[i].step)
         return false;
   }

   count          = MIN(c.iterations, (UINT32)(cpu->icount - 1) / (UINT32)cost);
   if (alone && !(c.calls && c.frame && PAGE_OF(cpu, cpu->r[I960_FP])->is_shared))
      cpu->waits  = cycles_left(c.iterations - count, cost);
   if (!count)
      return true;
   for (i = 0; i < 32; i++)
      cpu->r[i]  += first[i].step * count;
   if (cell)
   {
      const UINT32 value = first[32].at + first[32].step * count;
      memcpy(cell, &value, sizeof(value));
   }
   if (c.calls)
   {
      UINT32 locals[16];

      for (i = 0; i < 16; i++)
         locals[i] = c.locals[i].at + c.locals[i].step * (count - 1);
      memcpy(cpu->depth < I960_CACHED_FRAMES ? (UINT8 *)cpu->frames[cpu->depth] : c.frame, locals, sizeof(locals));
   }
   if (c.condition)
      SET_CONDITION(c.condition);
   cpu->icount   -= (int)count * cost;
   return true;
}

/* Those that find_loop() does not know may still be ones that count */
static bool find_counting_loop(i960_t *cpu, i960_loop_t *loop, UINT32 head, UINT32 last)
{
   const i960_page_t *page = PAGE_OF(cpu, head);
   UINT32 at;

   if (     OFFSET_OF(last) >= page->size || PAGE_OF(cpu, last) != page || (head & 3)
         || (last & page->mask) - (head & page->mask) != last - head)
      return false;
   for (at = 0; at <= last - head; at += 4)
   {
      const UINT32 op = loop->code[at / 4];

      switch (OPCODE(op))
      {
         case 0x80: case 0x88: case 0x8C: case 0x90: case 0x92: case 0xC0: case 0xC8:
            if ((op & 0x3000) == 0x3000)
               at += 4;
            break;
         case 0x08: case 0x09: case 0x58: case 0x59: case 0x5A: case 0x5C:
         case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
         case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36:
         case 0x39: case 0x3A: case 0x3B: case 0x3C: case 0x3D: case 0x3E:
            break;
         default:
            return false;
      }
   }
   loop->branch   = last;
   loop->head     = head;
   loop->is_timed = false;
   loop->counts   = true;
   return true;
}

/* A branch back has been taken, to cpu->ip. If the loop waits, does an iteration, and as many
 * more as there is time for. */
static void follow_loop(i960_t *cpu)
{
   const UINT32 last  = cpu->pip;
   const UINT32 head  = cpu->ip;
   i960_loop_t *loop  = &cpu->loops[(last >> 2) % I960_LOOPS];
   const int start    = cpu->icount;
   bool alone         = true;
   UINT32 address     = 1;
   UINT32 cell        = 0;
   UINT32 path[COUNT_LENGTH];
   UINT32 r[32];
   int i, cost, count, left;
   INT32 depth;

   if ((loop->branch != last || loop->head != head || memcmp(loop->code, CODE_AT(PAGE_OF(cpu, head), head), last + 4 - head))
         && !find_loop(cpu, loop, head, last) && !find_counting_loop(cpu, loop, head, last))
   {
      cpu->other_branches[(last >> 2) % I960_BRANCHES] = last;
      return;
   }
   if (cpu->delayed || start <= 0 || ANY_IRQ(cpu))
      return;

   memcpy(r, cpu->r, sizeof(r));
   if (loop->counts)
   {
      const UINT8 *memory;

      address         = find_counter_cell(cpu, loop);
      memory          = address == 1 ? NULL : find_cell(cpu, address, true);
      if ((address != 1 && !memory) || address - head <= last - head)
      {
         loop->branch = 0;
         cpu->other_branches[(last >> 2) % I960_BRANCHES] = last;
         return;
      }
      if (memory)
         memcpy(&cell, memory, sizeof(cell));
   }
   cpu->in_loop       = true;
   left               = COUNT_LENGTH;
   depth              = cpu->depth;
   do
   {
      UINT32 op;

      path[COUNT_LENGTH - left] = cpu->ip;
      cpu->pip        = cpu->ip;
      op              = fetch(cpu);
      if (OPCODE(op) >= 0x80 && OPCODE(op) != 0x8C)
      {
         const UINT32 next = cpu->ip;
         const UINT32 addr = effective_address(cpu, op);

         cpu->ip      = next;
         alone       &= !(PAGE_OF(cpu, addr)->is_shared && OFFSET_OF(addr) < PAGE_OF(cpu, addr)->size);
         if (     (OFFSET_OF(addr) | 3) >= PAGE_OF(cpu, addr)->size && !(loop->is_timed && OPCODE(op) == 0x98)
               && !(cpu->steady && cpu->steady(cpu->bus->object, addr)))
         {
            cpu->ip   = cpu->pip;
            break;
         }
      }
      EXECUTE(cpu, op);
   } while (   cpu->icount > 0 && --left && (cpu->pip != last || cpu->ip != head)
            && ((cpu->ip >= head && cpu->ip <= last) || cpu->depth == depth + 1));
   cpu->in_loop       = false;
   if (cpu->pip != last || cpu->ip != head || cpu->icount <= 0)
      return;

   cost               = start - cpu->icount;
   if (loop->is_timed)
   {
      cpu->icount    -= skip_timed(cpu, loop, r[loop->value], cost, alone) * cost;
      return;
   }
   if (loop->counts)
   {
      /* It may have been entered in the middle */
      if (!count_loop(cpu, loop, r, cell, address, path, cost, alone) && ++loop->failures >= 3)
      {
         loop->branch = 0;
         cpu->other_branches[(last >> 2) % I960_BRANCHES] = last;
      }
      return;
   }
   cpu->waits         = alone ? 0x7FFFFFFF : 0;
   count              = (cpu->icount - 1) / cost;
   cpu->icount       -= count * cost;
   if (loop->counters)
      for (i = 0; i < 32; i++)
         if (loop->counters & 1u << i)
            cpu->r[i] += (UINT32)count * (cpu->r[i] - r[i]);
}

/******************************************************************************
 Interface
******************************************************************************/

void i960_stall(i960_t *cpu)
{
   cpu->stalled    = true;
   cpu->ip         = cpu->pip;
   cpu->requested -= cpu->icount;
   cpu->icount     = 0;
}


int i960_run(i960_t *cpu, int cycles)
{
   if (cpu->fatal)
      return cycles;

   cpu->icount    = cycles;
   cpu->requested = cycles;
   cpu->running   = true;
   cpu->stalled   = false;                 /* a run ends where it stalls */
   cpu->waits     = 0;
   if (!cpu->in_burst)
      check_lines(cpu);

   while (cpu->icount > 0)
   {
      const int before = cpu->icount;
      UINT32 op;

      cpu->pip = cpu->ip;
      op       = fetch(cpu);
      if (!cpu->in_burst)
         EXECUTE(cpu, op);
      else
      {
         effective_address(cpu, op);          /* may consist of a second word */
         run_burst(cpu, cpu->burst_address, cpu->burst_register, cpu->burst_index, cpu->burst_count,
               cpu->burst_writes, false, 1);
      }

      if (cpu->delayed)
      {
         if (cpu->delay_armed)
            cpu->delay_armed = false;
         else if ((cpu->delay -= before - cpu->icount) <= 0)
            i960_flush_delayed(cpu);
      }
      /* An interrupt that the instruction has caused comes before the next. Games
       * mask those of the sound as they work on its queue. */
      if (ANY_IRQ(cpu) && !cpu->in_burst && !cpu->fatal && (!cpu->irq_latched || CAN_TAKE(cpu, cpu->irq_priority)))
         check_lines(cpu);
   }

   cpu->running = false;
   cycles       = cpu->requested - cpu->icount;
   cpu->icount  = 0;
   return cycles;
}

/* A line that has been asserted and whose interrupt cannot be taken yet is held.
 * The CPU would set a bit in the interrupt table for it, but Sky Target's is in
 * ROM, and games keep the lines asserted until they have dealt with them. */
void i960_set_irq(i960_t *cpu, int line, bool asserted)
{
   const INT32 vector = (cpu->icr >> (8 * line)) & 0xFF;

   if ((cpu->irq_lines[line] != IRQ_CLEAR) == asserted)
      return;
   cpu->irq_lines[line] = asserted ? IRQ_ASSERTED : IRQ_CLEAR;
   if (!asserted || !vector)
      return;
   if (!cpu->irq_latched && CAN_TAKE(cpu, vector / 8))
   {
      cpu->irq_latched  = true;
      cpu->irq_vector   = vector;
      cpu->irq_priority = vector / 8;
   }
   else
      cpu->irq_lines[line] = IRQ_HELD;
}

void i960_call_after(i960_t *cpu, int cycles, void (*function)(void *object))
{
   cpu->delayed     = function;
   cpu->delay       = cycles;
   cpu->delay_armed = true;
}

void i960_flush_delayed(i960_t *cpu)
{
   void (*function)(void *object) = cpu->delayed;

   cpu->delayed = NULL;
   if (function)
      function(cpu->bus->object);
}

void i960_reset(i960_t *cpu)
{
   cpu->fatal           = false;
   cpu->stalled         = false;
   cpu->running         = false;
   cpu->fetching        = false;
   cpu->in_burst        = false;
   cpu->burst_writes    = false;
   cpu->burst_address   = 0;
   cpu->burst_register  = 0;
   cpu->burst_index     = 0;
   cpu->burst_count     = 0;
   cpu->delayed         = NULL;
   cpu->delay_armed     = false;
   cpu->delay           = 0;
   cpu->irq_latched     = false;
   cpu->irq_vector      = 0;
   cpu->irq_priority    = 0;
   cpu->depth           = 0;
   memset(cpu->irq_lines, IRQ_CLEAR, sizeof(cpu->irq_lines));
   memset(cpu->fp, 0, sizeof(cpu->fp));
   memset(cpu->r, 0, sizeof(cpu->r));
   memset(cpu->frames, 0, sizeof(cpu->frames));
   memset(cpu->frame_addresses, 0, sizeof(cpu->frame_addresses));

   /* The initial memory image */
   cpu->sat             = READ_WORD(cpu, 0);
   cpu->prcb            = READ_WORD(cpu, 4);
   cpu->ip              = READ_WORD(cpu, 12);
   cpu->pip             = 0;
   cpu->pc              = 0x001F2002;
   cpu->ac              = 0;
   cpu->icr             = 0xFF000000;
   cpu->r[I960_FP]      = READ_WORD(cpu, cpu->prcb + 24);
   cpu->r[I960_SP]      = cpu->r[I960_FP] + 64;
   cpu->icount          = 0;
   cpu->requested       = 0;
}

void i960_map(i960_t *cpu, UINT32 base, UINT32 size, UINT32 mask, const void *read, void *write)
{
   const UINT32 page_size = 1u << I960_PAGE_SHIFT;

   while (size && base >> I960_PAGE_SHIFT < I960_PAGES)
   {
      i960_page_t *page = &cpu->pages[base >> I960_PAGE_SHIFT];

      page->size  = size < page_size ? size : page_size;
      page->mask  = mask & (page_size - 1);
      page->read  = (const UINT8 *)read;
      page->write = (UINT8 *)write;
      base       += page_size;
      size       -= page->size;
      if (mask >= page_size)
      {
         read     = (const UINT8 *)read + page_size;
         if (write)
            write = (UINT8 *)write + page_size;
      }
   }
}

void i960_set_waits(i960_t *cpu, UINT32 base, UINT32 size, int waits)
{
   UINT32 page;

   for (page = base >> I960_PAGE_SHIFT; page <= (base + size - 1) >> I960_PAGE_SHIFT && page < I960_PAGES; page++)
      cpu->pages[page].waits = waits;
}

void i960_share(i960_t *cpu, UINT32 base)
{
   cpu->pages[base >> I960_PAGE_SHIFT].is_shared = true;
}

void i960_init(i960_t *cpu, const bus_t *bus, bool (*burst)(void *object, UINT32 addr))
{
   memset(cpu, 0, sizeof(*cpu));
   cpu->bus   = bus;
   cpu->burst = burst;
   find_kinds(cpu);
}

/* What a state holds, in order */
static void transfer_state(i960_t *cpu, blockfile_t *file)
{
   blockfile_transfer(file, cpu->fp, sizeof(cpu->fp));
   blockfile_transfer(file, cpu->r, sizeof(cpu->r));
   blockfile_transfer(file, cpu->frames, sizeof(cpu->frames));
   blockfile_transfer(file, cpu->frame_addresses, sizeof(cpu->frame_addresses));
   blockfile_transfer(file, &cpu->depth, sizeof(cpu->depth));
   blockfile_transfer(file, &cpu->sat, sizeof(cpu->sat));
   blockfile_transfer(file, &cpu->prcb, sizeof(cpu->prcb));
   blockfile_transfer(file, &cpu->pc, sizeof(cpu->pc));
   blockfile_transfer(file, &cpu->ac, sizeof(cpu->ac));
   blockfile_transfer(file, &cpu->ip, sizeof(cpu->ip));
   blockfile_transfer(file, &cpu->pip, sizeof(cpu->pip));
   blockfile_transfer(file, &cpu->icr, sizeof(cpu->icr));
   blockfile_transfer(file, &cpu->irq_vector, sizeof(cpu->irq_vector));
   blockfile_transfer(file, &cpu->irq_priority, sizeof(cpu->irq_priority));
   blockfile_transfer(file, &cpu->burst_address, sizeof(cpu->burst_address));
   blockfile_transfer(file, &cpu->burst_register, sizeof(cpu->burst_register));
   blockfile_transfer(file, &cpu->burst_index, sizeof(cpu->burst_index));
   blockfile_transfer(file, &cpu->burst_count, sizeof(cpu->burst_count));
   blockfile_transfer(file, cpu->irq_lines, sizeof(cpu->irq_lines));
   blockfile_transfer_bool(file, &cpu->irq_latched);
   blockfile_transfer_bool(file, &cpu->in_burst);
   blockfile_transfer_bool(file, &cpu->burst_writes);
   blockfile_transfer_bool(file, &cpu->fatal);
}

void i960_save_state(const i960_t *cpu, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   transfer_state((i960_t *)cpu, file);
}

void i960_load_state(i960_t *cpu, blockfile_t *file, const char *name)
{
   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load i960 state. Save state file is corrupt.");
      return;
   }
   transfer_state(cpu, file);
   /* These are indices */
   if (cpu->depth < 0)
      cpu->depth = 0;
   if (cpu->burst_register < 0 || cpu->burst_register > 30 || cpu->burst_index < 0 || cpu->burst_count > 4)
      cpu->in_burst = false;
   cpu->delayed = NULL;
   cpu->stalled = false;
   cpu->waits   = 0;
}
