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
 * M740.c
 *
 * Mitsubishi M37450: see M740.h.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

#include "M740.h"

/* Status */
#define FLAG_N 0x80
#define FLAG_V 0x40
#define FLAG_T 0x20                      /* arithmetic is with memory at X in place of A */
#define FLAG_B 0x10
#define FLAG_D 0x08
#define FLAG_I 0x04
#define FLAG_Z 0x02
#define FLAG_C 0x01

enum { STATE_RUNS = 0, STATE_WAITS, STATE_STUCK };

/* Addressing, by bits 2 to 4 of most opcodes */
enum { AT_X_INDIRECT = 0, AT_ZERO, AT_IMMEDIATE, AT_ABSOLUTE, AT_INDIRECT_Y, AT_ZERO_X, AT_ABSOLUTE_Y, AT_ABSOLUTE_X, AT_ZERO_Y };

#define CONVERSION       50              /* cycles that one takes */
#define ANALOG_DONE      0x08            /* of its control register */
#define REQUEST_ANALOG   0x20            /* of the second register */

/* An address with another low byte */
#define SAME_PAGE(base, value) ((UINT16)(((base) & 0xFF00) | ((value) & 0xFF)))
#define PUSHED(cpu)            ((cpu)->sp = SAME_PAGE((cpu)->sp, (cpu)->sp - 1))
#define PULLED(cpu)            ((cpu)->sp = SAME_PAGE((cpu)->sp, (cpu)->sp + 1))

/******************************************************************************
 Interrupts, Ports and Registers
******************************************************************************/

/* The one with the highest priority has the lowest vector below FFFC */
static void update_lines(m740_t *c)
{
   const unsigned first  = c->request[0] & c->enable[0];
   const unsigned second = c->request[1] & c->enable[1];
   unsigned i;

   c->lines = (first >> 2 & 7) << 2 | (second >> 3 & 7) << 11;
   if (c->lines)
   {
      for (i = 0; !(c->lines >> i & 1); i++)
         ;
      c->vector = (UINT16)(0xFFFC - 2 * i);
   }
}

void m740_set_line(m740_t *c, enum m740_line line, bool state)
{
   const unsigned bit = 4u << line;

   if (state)
      c->request[0] = (UINT8)(c->request[0] | bit);
   else
      c->request[0] = (UINT8)(c->request[0] & ~bit);
   update_lines(c);
}

static void end_conversion(m740_t *c)
{
   c->converts        = false;
   c->analog_control |= ANALOG_DONE;
   c->request[1]     |= REQUEST_ANALOG;
   update_lines(c);
}

static UINT8 read_register(m740_t *c, unsigned addr)
{
   switch (addr)
   {
      case 0xD6: case 0xD8: case 0xDA: case 0xDC:
      {
         const unsigned port = (addr - 0xD6) >> 1;
         const UINT8 pins    = c->bus->read_port(c->bus->object, port + 3);
         return (UINT8)((pins & ~c->direction[port]) | (c->port[port] & c->direction[port]));
      }
      case 0xD7: return c->direction[0];
      case 0xD9: return 0xFF;
      case 0xDB: return c->direction[2];
      case 0xDD: return c->direction[3];
      case 0xE2:
         c->request[1] &= (UINT8)~REQUEST_ANALOG;
         update_lines(c);
         return c->bus->read_analog(c->bus->object, c->analog_control & 7);
      case 0xE3: return c->analog_control;
      case 0xFC: return c->request[0];
      case 0xFD: return c->request[1];
      case 0xFE: return c->enable[0];
      case 0xFF: return c->enable[1];
   }
   return 0;
}

static void write_register(m740_t *c, unsigned addr, UINT8 data)
{
   switch (addr)
   {
      case 0xD6: case 0xD8: case 0xDA: case 0xDC:
      {
         const unsigned port = (addr - 0xD6) >> 1;
         c->bus->write_port(c->bus->object, port + 3, (UINT8)(data & c->direction[port]));
         c->port[port] = data;
         break;
      }
      case 0xD7: case 0xDB: case 0xDD:   /* port 4 has none */
      {
         const unsigned port = (addr - 0xD7) >> 1;
         c->bus->write_port(c->bus->object, port + 3, (UINT8)(data & c->port[port]));
         c->direction[port] = data;
         break;
      }
      case 0xE3:
         c->analog_control = data;
         if (!(data & ANALOG_DONE))
         {
            c->converts       = true;
            c->conversion_end = c->time + (UINT64)(INT64)(c->cycles - 1 + CONVERSION);
         }
         break;
      case 0xFC: c->request[0] = data; update_lines(c); break;
      case 0xFD: c->request[1] = data; update_lines(c); break;
      case 0xFE: c->enable[0]  = data; update_lines(c); break;
      case 0xFF: c->enable[1]  = data; update_lines(c); break;
   }
}

/******************************************************************************
 Accesses
******************************************************************************/

static INLINE void begin_cycle(m740_t *c)
{
   if (c->converts && c->time + (UINT64)(INT64)c->cycles >= c->conversion_end)
      end_conversion(c);
   c->cycles++;
}

static INLINE UINT8 read_memory(m740_t *c, unsigned addr)
{
   if (addr >= 0x200)
      return c->bus->read(c->bus->object, addr);
   return addr - 0xC0 < 0x40 ? read_register(c, addr) : c->ram[addr];
}

static INLINE UINT8 read8(m740_t *c, unsigned addr)
{
   begin_cycle(c);
   c->sampled = c->lines != 0;
   return read_memory(c, addr);
}

static INLINE void write8(m740_t *c, unsigned addr, UINT8 data)
{
   begin_cycle(c);
   c->sampled = c->lines != 0;
   if (addr >= 0x200)
      c->bus->write(c->bus->object, addr, data);
   else if (addr - 0xC0 < 0x40)
      write_register(c, addr, data);
   else
      c->ram[addr] = data;
}

/* What is after the opcode: only looked at, */
#define PEEK(c)  read8(c, (c)->pc)
/* or used */
static INLINE UINT8 next8(m740_t *c)
{
   const UINT8 data = read8(c, c->pc);
   c->pc++;
   return data;
}

static INLINE unsigned next16(m740_t *c)
{
   const unsigned low = next8(c);
   return low | (unsigned)next8(c) << 8;
}

static INLINE unsigned read16(m740_t *c, unsigned addr, unsigned next)
{
   const unsigned low = read8(c, addr);
   return low | (unsigned)read8(c, next) << 8;
}

/* The next opcode, or an interrupt in its place */
static void prefetch(m740_t *c)
{
   begin_cycle(c);
   c->opcode = read_memory(c, c->pc);
   if (c->sampled && !(c->p & FLAG_I))
   {
      c->taken  = true;
      c->opcode = 0x00;
   }
   else
      c->pc++;
}

/* @old: SBC with it does another access than the rest, as that of a 6502 */
static unsigned address(m740_t *c, unsigned mode, bool old)
{
   unsigned at, to;

   switch (mode)
   {
      case AT_X_INDIRECT:
         at = PEEK(c);
         read8(c, c->pc & 0xFF);
         c->pc++;
         at = (at + c->x) & 0xFF;
         return read16(c, at, (at + 1) & 0xFF);
      case AT_ZERO:
         return next8(c);
      case AT_ABSOLUTE:
         return next16(c);
      case AT_INDIRECT_Y:
         at = next8(c);
         at = read16(c, at, (at + 1) & 0xFF);
         to = at + c->y;
         read8(c, SAME_PAGE(at, to));
         return to & 0xFFFF;
      case AT_ZERO_X:
      case AT_ZERO_Y:
         at = PEEK(c);
         read8(c, old ? at : c->pc & 0xFFu);
         c->pc++;
         return (at + (mode == AT_ZERO_X ? c->x : c->y)) & 0xFF;
      case AT_ABSOLUTE_X:
      case AT_ABSOLUTE_Y:
         at = next16(c);
         to = at + (mode == AT_ABSOLUTE_X ? c->x : c->y);
         read8(c, SAME_PAGE(at, to));
         return to & 0xFFFF;
   }
   return 0;
}

static UINT8 operand(m740_t *c, unsigned mode, bool old)
{
   return mode == AT_IMMEDIATE ? next8(c) : read8(c, address(c, mode, old));
}

static void branch(m740_t *c, bool taken)
{
   if (taken)
   {
      const unsigned offset = PEEK(c);
      read8(c, SAME_PAGE(c->pc, c->pc + 1));
      c->pc++;
      read8(c, SAME_PAGE(c->pc, c->pc + offset));
      c->pc = (UINT16)(c->pc + offset - ((offset & 0x80) << 1));
   }
   else
   {
      PEEK(c);
      c->pc++;
   }
}

static void push(m740_t *c, unsigned data)
{
   write8(c, c->sp, (UINT8)data);
   PUSHED(c);
}

static UINT8 pull(m740_t *c)
{
   PULLED(c);
   return read8(c, c->sp);
}

static void pull_pc(m740_t *c)
{
   const unsigned low = pull(c);
   c->pc = (UINT16)(low | (unsigned)pull(c) << 8);
}

/******************************************************************************
 Arithmetic
******************************************************************************/

static INLINE void set_nz(m740_t *c, unsigned value)
{
   c->p = (UINT8)((c->p & ~(FLAG_N | FLAG_Z)) | (value & 0x80) | (value & 0xFF ? 0 : FLAG_Z));
}

static INLINE void set_nzc(m740_t *c, unsigned value, bool carry)
{
   c->p = (UINT8)((c->p & ~(FLAG_N | FLAG_Z | FLAG_C)) | (value & 0x80) | (value & 0xFF ? 0 : FLAG_Z) | (carry ? FLAG_C : 0));
}

static UINT8 add(m740_t *c, unsigned a, unsigned value)
{
   const unsigned carry = c->p & FLAG_C;
   unsigned sum         = a + value + carry;
   unsigned flags       = sum & 0xFF ? 0 : FLAG_Z;

   if (c->p & FLAG_D)
   {
      unsigned low  = (a & 15) + (value & 15) + carry;
      unsigned high;
      if (low > 9)
         low  += 6;
      high = (a >> 4) + (value >> 4) + (low > 15);
      if (!flags && (high & 8))
         flags = FLAG_N;
      if (~(a ^ value) & (a ^ high << 4) & 0x80)
         flags |= FLAG_V;
      if (high > 9)
         high += 6;
      if (high > 15)
         flags |= FLAG_C;
      sum = high << 4 | (low & 15);
   }
   else
      flags |= (sum & 0x80) | (~(a ^ value) & (a ^ sum) & 0x80 ? FLAG_V : 0) | (sum > 0xFF ? FLAG_C : 0);
   c->p = (UINT8)((c->p & ~(FLAG_N | FLAG_V | FLAG_Z | FLAG_C)) | flags);
   return (UINT8)sum;
}

static UINT8 subtract(m740_t *c, unsigned a, unsigned value)
{
   const unsigned borrow = ~c->p & FLAG_C;
   unsigned result       = a - value - borrow;
   const unsigned flags  = (result & 0xFF ? 0 : FLAG_Z) | (result & 0x80) | ((a ^ value) & (a ^ result) & 0x80 ? FLAG_V : 0)
      | (result & 0xFF00 ? 0 : FLAG_C);

   if (c->p & FLAG_D)
   {
      unsigned low  = (a & 15) - (value & 15) - borrow;
      unsigned high = (a >> 4) - (value >> 4) - (low >> 7 & 1);
      if (low & 0x80)
         low  -= 6;
      if (high & 0x80)
         high -= 6;
      result = high << 4 | (low & 15);
   }
   c->p = (UINT8)((c->p & ~(FLAG_N | FLAG_V | FLAG_Z | FLAG_C)) | flags);
   return (UINT8)result;
}

static INLINE void compare(m740_t *c, unsigned a, unsigned value)
{
   set_nzc(c, a - value, a >= value);
}

/* @which: bits 5 to 7 of the opcode */
static UINT8 change(m740_t *c, unsigned which, unsigned value)
{
   const unsigned carry = c->p & FLAG_C;
   unsigned result;

   switch (which)
   {
      case 0:  result = value << 1;                 set_nzc(c, result, (value & 0x80) != 0); break;    /* ASL */
      case 1:  result = value << 1 | carry;         set_nzc(c, result, (value & 0x80) != 0); break;    /* ROL */
      case 2:  result = value >> 1;                 set_nzc(c, result, (value & 1) != 0);    break;    /* LSR */
      case 3:  result = value >> 1 | carry << 7;    set_nzc(c, result, (value & 1) != 0);    break;    /* ROR */
      case 6:  result = value - 1;                  set_nz(c, result);                       break;    /* DEC */
      default: result = value + 1;                  set_nz(c, result);                       break;    /* INC */
   }
   return (UINT8)result;
}

/* ORA, AND, EOR, ADC, STA, LDA, CMP, SBC */
static UINT8 calculate(m740_t *c, unsigned which, unsigned a, unsigned value)
{
   switch (which)
   {
      case 0:  a |= value; break;
      case 1:  a &= value; break;
      case 2:  a ^= value; break;
      case 3:  return add(c, a, value);
      case 5:  a  = value; break;
      default: return subtract(c, a, value);
   }
   set_nz(c, a);
   return (UINT8)a;
}

/******************************************************************************
 Instructions
******************************************************************************/

static void come_out_of_reset(m740_t *c)
{
   int i;

   c->in_reset = false;
   c->p       |= FLAG_I;
   for (i = 0; i < 3; i++)
   {
      read8(c, c->sp);
      PUSHED(c);
   }
   c->pc = (UINT16)read16(c, 0xFFFE, 0xFFFF);
   prefetch(c);
}

/* BRK, or an interrupt */
static void interrupt(m740_t *c, bool taken)
{
   PEEK(c);
   if (!taken)
      c->pc++;
   push(c, c->pc >> 8);
   push(c, c->pc);
   write8(c, c->sp, (UINT8)(taken ? c->p & ~FLAG_B : c->p));
   PUSHED(c);
   c->pc     = (UINT16)read16(c, c->vector, (c->vector + 1) & 0xFFFFu);
   c->taken  = false;
   c->p     |= FLAG_I;
   prefetch(c);
}

static void run_arithmetic(m740_t *c, unsigned op)
{
   const unsigned which = op >> 5;
   const unsigned mode  = op >> 2 & 7;
   UINT8 value;

   if (which == 4)                       /* STA. It reads there before. */
   {
      if (mode == AT_IMMEDIATE)
         next8(c);
      else
      {
         const unsigned at = address(c, mode, false);
         read8(c, at);
         write8(c, at, c->a);
      }
      return;
   }
   value = operand(c, mode, op == 0xF5 && !c->memory_mode);
   if (!c->memory_mode)
   {
      if (which == 6)
         compare(c, c->a, value);
      else
         c->a = calculate(c, which, c->a, value);
   }
   else if (which == 6)
      compare(c, read8(c, c->x), value);
   else
   {
      const unsigned at = read8(c, c->x);
      if (which != 5)
         read8(c, c->x);
      write8(c, c->x, calculate(c, which, at, value));
   }
}

/* Of one bit: branches by it, and those that set or clear it, in A or the zero page */
static void run_bits(m740_t *c, unsigned op)
{
   const unsigned mask = 1u << (op >> 5);
   const bool set      = !(op & 0x10);
   unsigned at, value;

   switch (op & 0x0C)
   {
      case 0x00:
         PEEK(c);
         PEEK(c);
         branch(c, ((c->a & mask) != 0) == set);
         break;
      case 0x04:
         value = read8(c, next8(c));
         PEEK(c);
         branch(c, ((value & mask) != 0) == set);
         break;
      case 0x08:
         PEEK(c);
         c->a  = (UINT8)(set ? c->a | mask : c->a & ~mask);
         break;
      default:
         at    = next8(c);
         value = read8(c, at);
         read8(c, at);
         write8(c, at, (UINT8)(set ? value | mask : value & ~mask));
         break;
   }
}

/* A store of X or Y */
static void store(m740_t *c, unsigned mode, UINT8 value)
{
   const unsigned at = address(c, mode, false);
   read8(c, at);
   write8(c, at, value);
}

static void load(m740_t *c, UINT8 *to, unsigned mode)
{
   *to = operand(c, mode, false);
   set_nz(c, *to);
}

/* One of those that only look at the byte after the opcode */
static void move(m740_t *c, UINT8 *to, unsigned value)
{
   PEEK(c);
   *to = (UINT8)value;
   set_nz(c, value);
}

static void set_flags(m740_t *c, unsigned clear, unsigned set)
{
   PEEK(c);
   c->p = (UINT8)((c->p & ~clear) | set);
}

/* Those that others are not like. False if the opcode after it was read already. */
static bool run_other(m740_t *c, unsigned op)
{
   unsigned at, value;

   switch (op)
   {
      case 0x10: branch(c, !(c->p & FLAG_N)); break;
      case 0x30: branch(c, (c->p & FLAG_N) != 0); break;
      case 0x50: branch(c, !(c->p & FLAG_V)); break;
      case 0x70: branch(c, (c->p & FLAG_V) != 0); break;
      case 0x80: branch(c, true); break;
      case 0x90: branch(c, !(c->p & FLAG_C)); break;
      case 0xB0: branch(c, (c->p & FLAG_C) != 0); break;
      case 0xD0: branch(c, !(c->p & FLAG_Z)); break;
      case 0xF0: branch(c, (c->p & FLAG_Z) != 0); break;

      case 0x20:                         /* JSR */
         value = next8(c);
         read8(c, c->sp);
         push(c, c->pc >> 8);
         push(c, c->pc);
         c->pc = (UINT16)(value | (unsigned)read8(c, c->pc) << 8);
         break;
      case 0x02:                         /* JSR by the zero page, */
         value = PEEK(c);
         read8(c, c->sp);
         push(c, c->pc >> 8);
         push(c, c->pc);
         c->pc = (UINT16)read16(c, value, (value + 1) & 0xFF);
         break;
      case 0x22:                         /* and to the last one */
         value = PEEK(c);
         read8(c, c->sp);
         push(c, c->pc >> 8);
         push(c, c->pc);
         c->pc = (UINT16)(0xFF00 | value);
         break;
      case 0x40:                         /* RTI */
         PEEK(c);
         read8(c, c->sp);
         c->p           = (UINT8)(pull(c) | FLAG_B);
         c->memory_mode = (c->p & FLAG_T) != 0;
         pull_pc(c);
         break;
      case 0x60:                         /* RTS */
         PEEK(c);
         read8(c, c->sp);
         pull_pc(c);
         read8(c, c->pc);
         c->pc++;
         break;
      case 0x4C: c->pc = (UINT16)next16(c); break;
      case 0x6C:                         /* JMP indirect, which stays in the page */
         at    = next16(c);
         c->pc = (UINT16)read16(c, at, SAME_PAGE(at, at + 1));
         break;
      case 0xB2:
         at    = PEEK(c);
         c->pc = (UINT16)read16(c, at, (at + 1) & 0xFF);
         break;

      case 0x12: set_flags(c, FLAG_T, 0); c->memory_mode = false; break;
      case 0x32: set_flags(c, 0, FLAG_T); c->memory_mode = true;  break;
      case 0x18: set_flags(c, FLAG_C, 0); break;
      case 0x38: set_flags(c, 0, FLAG_C); break;
      case 0xB8: set_flags(c, FLAG_V, 0); break;
      case 0xD8: set_flags(c, FLAG_D, 0); break;
      case 0xF8: set_flags(c, 0, FLAG_D); break;
      case 0x58:                         /* CLI and SEI, whose I is not there yet for the next instruction */
      case 0x78:
         PEEK(c);
         prefetch(c);
         c->p = (UINT8)(op == 0x58 ? c->p & ~FLAG_I : c->p | FLAG_I);
         return false;
      case 0x08: PEEK(c); push(c, c->p); break;
      case 0x48: PEEK(c); push(c, c->a); break;
      case 0x68:
         PEEK(c);
         read8(c, c->sp);
         c->a = pull(c);
         set_nz(c, c->a);
         break;
      case 0x28:                         /* nor is that of PLP */
         PEEK(c);
         read8(c, c->sp);
         value          = pull(c) | FLAG_B;
         c->memory_mode = (value & FLAG_T) != 0;
         prefetch(c);
         c->p           = (UINT8)value;
         return false;

      case 0x42:                         /* STP */
      case 0xC2:                         /* WIT */
         PEEK(c);
         if (c->lines)
            break;
         c->state = STATE_WAITS;
         return false;
      case 0x52: case 0x62: case 0x72: case 0x92: case 0xD2: case 0xF2:
         PEEK(c);
         read8(c, 0xFFFF);
         read8(c, 0xFFFE);
         read8(c, 0xFFFE);
         c->state = STATE_STUCK;
         return false;

      case 0x82:                         /* RRF: the halves of a byte trade places */
         at    = next8(c);
         value = read8(c, at);
         read8(c, at);
         read8(c, at);
         read8(c, at);
         read8(c, at);
         write8(c, at, (UINT8)(value << 4 | value >> 4));
         break;
      case 0x44:                         /* COM */
         at    = next8(c);
         value = read8(c, at) ^ 0xFFu;
         read8(c, at);
         set_nz(c, value);
         write8(c, at, (UINT8)value);
         break;
      case 0x64: set_nz(c, read8(c, next8(c))); break;                                       /* TST */
      case 0x3C: value = next8(c); at = next8(c); write8(c, at, (UINT8)value); break;        /* LDM */
      case 0x24:                         /* BIT */
      case 0x2C:
         value = operand(c, op == 0x24 ? AT_ZERO : AT_ABSOLUTE, false);
         c->p  = (UINT8)((c->p & ~(FLAG_N | FLAG_Z | FLAG_V)) | (value & (FLAG_N | FLAG_V)) | (c->a & value ? 0 : FLAG_Z));
         break;

      case 0x84: store(c, AT_ZERO, c->y); break;
      case 0x8C: store(c, AT_ABSOLUTE, c->y); break;
      case 0x94: store(c, AT_ZERO_X, c->y); break;
      case 0x86: store(c, AT_ZERO, c->x); break;
      case 0x8E: store(c, AT_ABSOLUTE, c->x); break;
      case 0x96: store(c, AT_ZERO_Y, c->x); break;
      case 0xA0: load(c, &c->y, AT_IMMEDIATE); break;
      case 0xA4: load(c, &c->y, AT_ZERO); break;
      case 0xAC: load(c, &c->y, AT_ABSOLUTE); break;
      case 0xB4: load(c, &c->y, AT_ZERO_X); break;
      case 0xBC: load(c, &c->y, AT_ABSOLUTE_X); break;
      case 0xA2: load(c, &c->x, AT_IMMEDIATE); break;
      case 0xA6: load(c, &c->x, AT_ZERO); break;
      case 0xAE: load(c, &c->x, AT_ABSOLUTE); break;
      case 0xB6: load(c, &c->x, AT_ZERO_Y); break;
      case 0xBE: load(c, &c->x, AT_ABSOLUTE_Y); break;
      case 0xC0: compare(c, c->y, operand(c, AT_IMMEDIATE, false)); break;
      case 0xC4: compare(c, c->y, operand(c, AT_ZERO, false)); break;
      case 0xCC: compare(c, c->y, operand(c, AT_ABSOLUTE, false)); break;
      case 0xE0: compare(c, c->x, operand(c, AT_IMMEDIATE, false)); break;
      case 0xE4: compare(c, c->x, operand(c, AT_ZERO, false)); break;
      case 0xEC: compare(c, c->x, operand(c, AT_ABSOLUTE, false)); break;

      case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E:
      case 0x46: case 0x4E: case 0x56: case 0x5E: case 0x66: case 0x6E: case 0x76: case 0x7E:
      case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE:
         at    = address(c, op >> 2 & 7, false);
         value = read8(c, at);
         read8(c, at);
         write8(c, at, change(c, op >> 5, value));
         break;
      case 0x0A: case 0x2A: case 0x4A: case 0x6A: PEEK(c); c->a = change(c, op >> 5, c->a); break;
      case 0x1A: PEEK(c); c->a = change(c, 6, c->a); break;
      case 0x3A: PEEK(c); c->a = change(c, 7, c->a); break;
      case 0x88: PEEK(c); c->y = change(c, 6, c->y); break;
      case 0xC8: PEEK(c); c->y = change(c, 7, c->y); break;
      case 0xCA: PEEK(c); c->x = change(c, 6, c->x); break;
      case 0xE8: PEEK(c); c->x = change(c, 7, c->x); break;
      case 0x98: move(c, &c->a, c->y); break;
      case 0xA8: move(c, &c->y, c->a); break;
      case 0x8A: move(c, &c->a, c->x); break;
      case 0xAA: move(c, &c->x, c->a); break;
      case 0xBA: move(c, &c->x, c->sp & 0xFFu); break;
      case 0x9A: PEEK(c); c->sp = SAME_PAGE(c->sp, c->x); break;

      /* These do nothing */
      case 0xE2: next8(c); break;
      case 0x04: read8(c, next8(c)); break;
      case 0x0C: read8(c, next16(c)); break;
      case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4:
         at = next8(c);
         read8(c, at);
         read8(c, (at + c->x) & 0xFF);
         break;
      case 0x1C: case 0x5C: case 0x7C: case 0xDC: case 0xFC:
         at    = next16(c);
         value = at + c->x;
         if ((at ^ value) & 0xFF00)
            read8(c, SAME_PAGE(at, value));
         read8(c, value & 0xFFFF);
         break;
      case 0x9C:                         /* and these something strange: SHY and SHX */
      case 0x9E:
      {
         const unsigned from  = op == 0x9C ? c->y : c->x;
         const unsigned index = op == 0x9C ? c->x : c->y;
         unsigned to;
         at    = next16(c);
         to    = (at + index) & 0xFFFF;
         read8(c, SAME_PAGE(at, to));
         value = from & ((at >> 8) + 1);
         if ((at ^ (at + index)) & 0xFF00)
            to = (to & 0xFF) | value << 8;
         write8(c, to, (UINT8)value);
         break;
      }
      default:
         PEEK(c);
         break;
   }
   return true;
}

static void run_instruction(m740_t *c)
{
   const unsigned op = c->opcode;

   if (!op)
   {
      interrupt(c, c->taken);
      return;
   }
   if ((op & 3) == 1)
      run_arithmetic(c, op);
   else if ((op & 3) == 3)
      run_bits(c, op);
   else if (!run_other(c, op))
      return;
   prefetch(c);
}

int m740_run(m740_t *c, int cycles)
{
   c->cycles = 0;
   while (c->cycles < cycles)
   {
      if (c->state == STATE_RUNS)
      {
         if (c->in_reset)
            come_out_of_reset(c);
         else
            run_instruction(c);
      }
      else if (c->state == STATE_WAITS && c->lines)
      {
         c->state = STATE_RUNS;
         prefetch(c);
      }
      else
      {
         /* Only the converter can still do something */
         const UINT64 now = c->time + (UINT64)(INT64)c->cycles;
         if (!c->converts || c->conversion_end >= now + (UINT64)(INT64)(cycles - c->cycles))
         {
            c->cycles = cycles;
            break;
         }
         if (c->conversion_end > now)
            c->cycles += (int)(c->conversion_end - now);
         end_conversion(c);
      }
   }
   c->time += (UINT64)(INT64)c->cycles;
   return c->cycles;
}

/******************************************************************************
 Setup and States
******************************************************************************/

void m740_reset(m740_t *c)
{
   c->opcode         = 0;
   c->memory_mode    = false;
   c->taken          = false;
   c->sampled        = false;
   c->lines          = 0;
   c->vector         = 0xFFFC;
   c->sp             = 0x01FF;
   c->in_reset       = true;
   c->state          = STATE_RUNS;
   c->analog_control = 0;
   c->converts       = false;
   memset(c->port, 0, sizeof(c->port));
   memset(c->direction, 0, sizeof(c->direction));
   memset(c->request, 0, sizeof(c->request));
   memset(c->enable, 0, sizeof(c->enable));
}

void m740_init(m740_t *c, const m740_bus_t *bus)
{
   memset(c, 0, sizeof(*c));
   c->bus = bus;
   c->x   = 0x80;
   c->p   = 0x36;
   m740_reset(c);
}

void m740_save_state(const m740_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, offsetof(m740_t, bus));
}

void m740_load_state(m740_t *c, blockfile_t *file, const char *name)
{
   if (!blockfile_find_block(file, name))
      return;
   blockfile_read(file, c, offsetof(m740_t, bus));
   c->sp     &= 0x01FF;
   c->sp     |= 0x0100;
   c->state   = c->state > STATE_STUCK ? STATE_RUNS : c->state;
}
