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
 * M6809.c
 *
 * Motorola MC6809E: see M6809.h.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

#include "M6809.h"

/* Condition codes */
#define FLAG_C 0x01
#define FLAG_V 0x02
#define FLAG_Z 0x04
#define FLAG_N 0x08
#define FLAG_I 0x10                      /* no IRQ */
#define FLAG_H 0x20
#define FLAG_F 0x40                      /* no FIRQ */
#define FLAG_E 0x80                      /* all registers are on the stack */
#define FLAGS_NZ    (FLAG_N | FLAG_Z)
#define FLAGS_NZV   (FLAG_N | FLAG_Z | FLAG_V)
#define FLAGS_NZVC  (FLAG_N | FLAG_Z | FLAG_V | FLAG_C)
#define FLAGS_HNZVC (FLAG_H | FLAGS_NZVC)

enum { VECTOR_SWI3 = 0xFFF2, VECTOR_SWI2 = 0xFFF4, VECTOR_FIRQ = 0xFFF6, VECTOR_IRQ = 0xFFF8, VECTOR_SWI = 0xFFFA,
       VECTOR_NMI = 0xFFFC, VECTOR_RESET = 0xFFFE };

enum { WAITS_NOT = 0, WAITS_SYNC, WAITS_CWAI };

/* Where an operand is */
enum { IN_CODE = 0, IN_MEMORY, IN_A, IN_B };

enum { REG_X = 0, REG_Y, REG_U, REG_S, REG_D };

/******************************************************************************
 Accesses and Registers
******************************************************************************/

static INLINE UINT8 read8(m6809_t *c, unsigned addr)
{
   const UINT8 *page = c->bus->page[(addr & 0xFFFF) >> 12];
   c->cycles++;
   return page ? page[addr & 0xFFF] : c->bus->read(c->bus->object, addr & 0xFFFF);
}

static INLINE void write8(m6809_t *c, unsigned addr, unsigned data)
{
   c->cycles++;
   c->bus->write(c->bus->object, addr & 0xFFFF, (UINT8)data);
}

static INLINE UINT8 next8(m6809_t *c)
{
   const UINT8 data = read8(c, c->pc);
   c->pc++;
   return data;
}

static INLINE unsigned next16(m6809_t *c)
{
   const unsigned high = next8(c);
   return high << 8 | next8(c);
}

static INLINE unsigned read16(m6809_t *c, unsigned addr)
{
   const unsigned high = read8(c, addr);
   return high << 8 | read8(c, addr + 1);
}

#define IDLE(c, count) ((c)->cycles += (count))
#define SIGNED8(value) (((int)(value) ^ 0x80) - 0x80)
#define GET_D(c)       ((unsigned)(c)->a << 8 | (c)->b)

static INLINE UINT16 *index_register(m6809_t *c, unsigned reg)
{
   switch (reg)
   {
      case REG_X: return &c->x;
      case REG_Y: return &c->y;
      case REG_U: return &c->u;
   }
   return &c->s;
}

static void set_d(m6809_t *c, unsigned value)
{
   c->a = (UINT8)(value >> 8);
   c->b = (UINT8)value;
}

static unsigned get16(m6809_t *c, unsigned reg)
{
   return reg == REG_D ? GET_D(c) : *index_register(c, reg);
}

static void set16(m6809_t *c, unsigned reg, unsigned value)
{
   if (reg == REG_D)
      set_d(c, value);
   else
      *index_register(c, reg) = (UINT16)value;
}

/* @result: with a carry or borrow in the bit above */
static INLINE UINT8 flags8(m6809_t *c, unsigned mask, unsigned a, unsigned b, unsigned result)
{
   unsigned flags = (result >> 4 & FLAG_N) | (result & 0xFF ? 0 : FLAG_Z) | (result >> 8 & FLAG_C)
      | ((a ^ b ^ result ^ result >> 1) >> 6 & FLAG_V) | ((a ^ b ^ result) << 1 & FLAG_H);
   c->cc = (UINT8)((c->cc & ~mask) | (flags & mask));
   return (UINT8)result;
}

static INLINE UINT16 flags16(m6809_t *c, unsigned mask, unsigned a, unsigned b, unsigned result)
{
   unsigned flags = (result >> 12 & FLAG_N) | (result & 0xFFFF ? 0 : FLAG_Z) | (result >> 16 & FLAG_C)
      | ((a ^ b ^ result ^ result >> 1) >> 14 & FLAG_V);
   c->cc = (UINT8)((c->cc & ~mask) | (flags & mask));
   return (UINT16)result;
}

#define TEST8(c, mask, value)  flags8(c, mask, 0, value, value)
#define TEST16(c, mask, value) flags16(c, mask, 0, value, value)

/* @which: the low bits of a branch */
static bool is_true(const m6809_t *c, unsigned which)
{
   const unsigned cc    = c->cc;
   const bool is_signed = ((cc & FLAG_N) != 0) == ((cc & FLAG_V) != 0);
   bool holds           = true;

   switch (which >> 1)
   {
      case 1: holds = !(cc & (FLAG_Z | FLAG_C)); break;                  /* BHI */
      case 2: holds = !(cc & FLAG_C); break;                             /* BCC */
      case 3: holds = !(cc & FLAG_Z); break;                             /* BNE */
      case 4: holds = !(cc & FLAG_V); break;                             /* BVC */
      case 5: holds = !(cc & FLAG_N); break;                             /* BPL */
      case 6: holds = is_signed; break;                                  /* BGE */
      case 7: holds = is_signed && !(cc & FLAG_Z); break;                /* BGT */
   }
   return holds != ((which & 1) != 0);
}

/******************************************************************************
 Addressing
******************************************************************************/

static void at_direct(m6809_t *c)
{
   c->address = (UINT16)(c->dp << 8 | next8(c));
   c->mode    = IN_MEMORY;
   IDLE(c, 1);
}

static void at_extended(m6809_t *c)
{
   c->address = (UINT16)next16(c);
   c->mode    = IN_MEMORY;
   IDLE(c, 1);
}

static void at_index(m6809_t *c)
{
   const unsigned post = next8(c);
   UINT16 *reg         = index_register(c, post >> 5 & 3);
   unsigned at         = 0;

   c->mode = IN_MEMORY;
   if (!(post & 0x80))
   {
      c->address = (UINT16)(*reg + (post & 0x0F) - (post & 0x10));
      IDLE(c, 2);
      return;
   }
   switch (post & 0x0F)
   {
      case 0x0: at = *reg; *reg = (UINT16)(at + 1); IDLE(c, 3); break;
      case 0x1: at = *reg; *reg = (UINT16)(at + 2); IDLE(c, 4); break;
      case 0x2: at = *reg - 1u; *reg = (UINT16)at; IDLE(c, 3); break;
      case 0x3: at = *reg - 2u; *reg = (UINT16)at; IDLE(c, 4); break;
      case 0x4: at = *reg; IDLE(c, 1); break;
      case 0x5: at = *reg + (unsigned)SIGNED8(c->b); IDLE(c, 2); break;
      case 0x6: at = *reg + (unsigned)SIGNED8(c->a); IDLE(c, 2); break;
      case 0x8: at = *reg + (unsigned)SIGNED8(next8(c)); IDLE(c, 1); break;
      case 0x9: at = *reg + next16(c); IDLE(c, 3); break;
      case 0xB: at = *reg + GET_D(c); IDLE(c, 5); break;
      case 0xC: at = (unsigned)SIGNED8(next8(c)); at += c->pc; IDLE(c, 1); break;
      case 0xD: at = next16(c); at += c->pc; IDLE(c, 4); break;
      case 0xF: at = next16(c); IDLE(c, 1); break;
   }
   if (post & 0x10)
   {
      at = read16(c, at);
      IDLE(c, 1);
   }
   c->address = (UINT16)at;
}

/* @mode: bits 4 and 5 of the opcodes from 80 on */
static void find_operand(m6809_t *c, unsigned mode)
{
   switch (mode)
   {
      case 0:  c->mode = IN_CODE; break;
      case 1:  at_direct(c); break;
      case 2:  at_index(c); break;
      default: at_extended(c); break;
   }
}

static unsigned get_operand8(m6809_t *c)
{
   switch (c->mode)
   {
      case IN_MEMORY: return read8(c, c->address);
      case IN_CODE:   return next8(c);
      case IN_A:      return c->a;
   }
   return c->b;
}

static unsigned get_operand16(m6809_t *c)
{
   return c->mode == IN_CODE ? next16(c) : read16(c, c->address);
}

static void put_operand8(m6809_t *c, unsigned value)
{
   switch (c->mode)
   {
      case IN_MEMORY: write8(c, c->address, value); break;
      case IN_A:      c->a = (UINT8)value; break;
      case IN_B:      c->b = (UINT8)value; break;
   }
}

/******************************************************************************
 Stacks and Interrupts
******************************************************************************/

static void push8(m6809_t *c, UINT16 *stack, unsigned value)
{
   *stack = (UINT16)(*stack - 1);
   write8(c, *stack, value);
}

static void push16(m6809_t *c, UINT16 *stack, unsigned value)
{
   push8(c, stack, value);
   push8(c, stack, value >> 8);
}

static UINT8 pull8(m6809_t *c, UINT16 *stack)
{
   const UINT8 value = read8(c, *stack);
   *stack            = (UINT16)(*stack + 1);
   return value;
}

static UINT16 pull16(m6809_t *c, UINT16 *stack)
{
   const unsigned high = pull8(c, stack);
   return (UINT16)(high << 8 | pull8(c, stack));
}

static void push(m6809_t *c, bool user, unsigned which)
{
   UINT16 *stack = user ? &c->u : &c->s;

   if (which & 0x80) push16(c, stack, c->pc);
   if (which & 0x40) push16(c, stack, user ? c->s : c->u);
   if (which & 0x20) push16(c, stack, c->y);
   if (which & 0x10) push16(c, stack, c->x);
   if (which & 0x08) push8(c, stack, c->dp);
   if (which & 0x04) push8(c, stack, c->b);
   if (which & 0x02) push8(c, stack, c->a);
   if (which & 0x01) push8(c, stack, c->cc);
}

static void pull(m6809_t *c, bool user, unsigned which)
{
   UINT16 *stack = user ? &c->u : &c->s;

   if (which & 0x01) c->cc = pull8(c, stack);
   if (which & 0x02) c->a  = pull8(c, stack);
   if (which & 0x04) c->b  = pull8(c, stack);
   if (which & 0x08) c->dp = pull8(c, stack);
   if (which & 0x10) c->x  = pull16(c, stack);
   if (which & 0x20) c->y  = pull16(c, stack);
   if (which & 0x40)
   {
      const UINT16 other = pull16(c, stack);
      if (user)
         c->s = other;
      else
         c->u = other;
   }
   if (which & 0x80) c->pc = pull16(c, stack);
   IDLE(c, 1);
}

static void go_to_vector(m6809_t *c, unsigned vector)
{
   IDLE(c, 2);
   c->pc = (UINT16)read16(c, vector);
}

static unsigned find_interrupt(const m6809_t *c)
{
   if (c->nmi)
      return VECTOR_NMI;
   if (c->line[M6809_FIRQ] && !(c->cc & FLAG_F))
      return VECTOR_FIRQ;
   if (c->line[M6809_IRQ] && !(c->cc & FLAG_I))
      return VECTOR_IRQ;
   return 0;
}

static void take_interrupt(m6809_t *c, unsigned vector)
{
   IDLE(c, 3);
   if (vector == VECTOR_FIRQ)
   {
      c->cc &= (UINT8)~FLAG_E;
      push(c, false, 0x81);
   }
   else
   {
      c->cc |= FLAG_E;
      push(c, false, 0xFF);
   }
   if (vector == VECTOR_NMI)
      c->nmi = false;
   c->cc |= vector == VECTOR_IRQ ? FLAG_I : FLAG_I | FLAG_F;
   go_to_vector(c, vector);
}

static void software_interrupt(m6809_t *c, unsigned vector, unsigned before, unsigned after)
{
   c->cc |= (UINT8)before;
   IDLE(c, 2);
   push(c, false, 0xFF);
   c->cc |= (UINT8)after;
   go_to_vector(c, vector);
}

/******************************************************************************
 Operations
******************************************************************************/

/* Those that change what they read */
static void change(m6809_t *c, unsigned which)
{
   const unsigned carry = c->cc & FLAG_C;
   unsigned value, result = 0;

   if (which == 0xE && c->mode == IN_MEMORY)                             /* JMP */
   {
      c->pc = c->address;
      return;
   }
   if (which == 0x2)                                                     /* not in the manual */
      which = carry ? 0x3 : 0x0;
   value = get_operand8(c);
   switch (which)
   {
      case 0x0: case 0x1:                                                /* NEG */
         result = flags8(c, FLAGS_NZVC, 0, value, 0 - value);
         break;
      case 0x3:                                                          /* COM */
         c->cc  = (UINT8)((c->cc & ~FLAG_V) | FLAG_C);
         result = TEST8(c, FLAGS_NZ, ~value & 0xFF);
         break;
      case 0x4: case 0x5:                                                /* LSR */
         c->cc  = (UINT8)((c->cc & ~FLAG_C) | (value & 1));
         result = TEST8(c, FLAGS_NZ, value >> 1);
         break;
      case 0x6:                                                          /* ROR */
         c->cc  = (UINT8)((c->cc & ~FLAG_C) | (value & 1));
         result = TEST8(c, FLAGS_NZ, value >> 1 | carry << 7);
         break;
      case 0x7:                                                          /* ASR */
         c->cc  = (UINT8)((c->cc & ~FLAG_C) | (value & 1));
         result = TEST8(c, FLAGS_NZ, value >> 1 | (value & 0x80));
         break;
      case 0x8:                                                          /* ASL */
         result = flags8(c, FLAGS_NZVC, value, value, value << 1);
         break;
      case 0x9:                                                          /* ROL */
         result = flags8(c, FLAGS_NZVC, value, value, value << 1 | carry);
         break;
      case 0xB:                                                          /* DEC, with this not in the manual */
         c->cc  = (UINT8)((c->cc & ~FLAG_C) | (value ? FLAG_C : 0));
         /* fall through */
      case 0xA:
         result = flags8(c, FLAGS_NZV, value, 1, value - 1);
         break;
      case 0xC:                                                          /* INC */
         result = flags8(c, FLAGS_NZV, value, 1, value + 1);
         break;
      case 0xD:                                                          /* TST */
         TEST8(c, FLAGS_NZV, value);
         IDLE(c, c->mode == IN_MEMORY ? 2 : 1);
         return;
      case 0xE:                                                          /* CLR that keeps the carry */
         c->cc  = (UINT8)((c->cc & ~FLAGS_NZV) | FLAG_Z);
         break;
      default:                                                           /* CLR */
         c->cc  = (UINT8)((c->cc & ~FLAGS_NZVC) | FLAG_Z);
         break;
   }
   IDLE(c, 1);
   put_operand8(c, result);
}

/* A store to what would be an operand in the code writes nothing useful */
static void store8_in_code(m6809_t *c, unsigned value)
{
   next8(c);
   TEST8(c, FLAGS_NZV, value);
}

static void store16_in_code(m6809_t *c, unsigned value)
{
   next8(c);
   write8(c, c->pc, value);
   c->pc++;
   TEST16(c, FLAGS_NZV, value);
}

static void calculate8(m6809_t *c, unsigned which, UINT8 *reg)
{
   const unsigned r     = *reg;
   const unsigned carry = c->cc & FLAG_C;
   unsigned value;

   if (which == 0x7)                                                     /* ST */
   {
      if (c->mode == IN_CODE)
         store8_in_code(c, r);
      else
         write8(c, c->address, TEST8(c, FLAGS_NZV, r));
      return;
   }
   value = get_operand8(c);
   switch (which)
   {
      case 0x0: *reg = flags8(c, FLAGS_NZVC, r, value, r - value); break;                    /* SUB */
      case 0x1: flags8(c, FLAGS_NZVC, r, value, r - value); break;                           /* CMP */
      case 0x2: *reg = flags8(c, FLAGS_NZVC, r, value, r - value - carry); break;            /* SBC */
      case 0x4: c->cc &= (UINT8)~FLAG_V; *reg = TEST8(c, FLAGS_NZ, r & value); break;        /* AND */
      case 0x5: c->cc &= (UINT8)~FLAG_V; TEST8(c, FLAGS_NZ, r & value); break;               /* BIT */
      case 0x6: *reg = TEST8(c, FLAGS_NZV, value); break;                                    /* LD */
      case 0x8: c->cc &= (UINT8)~FLAG_V; *reg = TEST8(c, FLAGS_NZ, r ^ value); break;        /* EOR */
      case 0x9: *reg = flags8(c, FLAGS_HNZVC, r, value, r + value + carry); break;           /* ADC */
      case 0xA: c->cc &= (UINT8)~FLAG_V; *reg = TEST8(c, FLAGS_NZ, r | value); break;        /* OR */
      default:  *reg = flags8(c, FLAGS_HNZVC, r, value, r + value); break;                   /* ADD */
   }
}

static unsigned add16(m6809_t *c, unsigned value)
{
   const unsigned other  = get_operand16(c);
   const unsigned result = flags16(c, FLAGS_NZVC, value, other, value + other);
   IDLE(c, 1);
   return result;
}

static unsigned subtract16(m6809_t *c, unsigned value)
{
   const unsigned other  = get_operand16(c);
   const unsigned result = flags16(c, FLAGS_NZVC, value, other, value - other);
   IDLE(c, 1);
   return result;
}

static void load16(m6809_t *c, unsigned reg)
{
   const unsigned value = get_operand16(c);

   set16(c, reg, value);
   TEST16(c, FLAGS_NZV, value);
   if (reg == REG_S)
      c->nmi_enabled = true;
}

static void store16(m6809_t *c, unsigned reg)
{
   const unsigned value = get16(c, reg);

   if (c->mode == IN_CODE)
      store16_in_code(c, value);
   else
   {
      write8(c, c->address, value >> 8);
      write8(c, c->address + 1u, value);
      TEST16(c, FLAGS_NZV, value);
   }
}

static void call(m6809_t *c, unsigned to)
{
   push16(c, &c->s, c->pc);
   c->pc = (UINT16)to;
}

static void long_branch(m6809_t *c, bool taken)
{
   const unsigned offset = next16(c);

   IDLE(c, 1);
   if (taken)
   {
      c->pc = (UINT16)(c->pc + offset);
      IDLE(c, 1);
   }
}

/* Registers as TFR and EXG name them. @short_flags: CC and DP have ones above them, else themselves. */
static unsigned get_named(const m6809_t *c, unsigned name, bool short_flags)
{
   switch (name & 15)
   {
      case 0:  return GET_D(c);
      case 1:  return c->x;
      case 2:  return c->y;
      case 3:  return c->u;
      case 4:  return c->s;
      case 5:  return c->pc;
      case 8:  return 0xFF00u | c->a;
      case 9:  return 0xFF00u | c->b;
      case 10: return (short_flags ? 0xFF00u : (unsigned)c->cc << 8) | c->cc;
      case 11: return (short_flags ? 0xFF00u : (unsigned)c->dp << 8) | c->dp;
   }
   return 0xFFFF;
}

static void set_named(m6809_t *c, unsigned name, unsigned value)
{
   switch (name & 15)
   {
      case 0:  set_d(c, value); break;
      case 1:  c->x  = (UINT16)value; break;
      case 2:  c->y  = (UINT16)value; break;
      case 3:  c->u  = (UINT16)value; break;
      case 4:  c->s  = (UINT16)value; break;
      case 5:  c->pc = (UINT16)value; break;
      case 8:  c->a  = (UINT8)value; break;
      case 9:  c->b  = (UINT8)value; break;
      case 10: c->cc = (UINT8)value; break;
      case 11: c->dp = (UINT8)value; break;
   }
}

static void adjust_decimal(m6809_t *c)
{
   const unsigned high = c->a & 0xF0u;
   const unsigned low  = c->a & 0x0Fu;
   unsigned more       = 0;
   unsigned sum;

   if (low > 0x09 || (c->cc & FLAG_H))
      more  = 0x06;
   if (high > 0x90 || (high > 0x80 && low > 0x09) || (c->cc & FLAG_C))
      more |= 0x60;
   sum      = c->a + more;
   c->cc    = (UINT8)((c->cc & ~FLAG_V) | (sum >> 8 & FLAG_C));
   c->a     = TEST8(c, FLAGS_NZ, sum & 0xFF);
}

/******************************************************************************
 Instructions
******************************************************************************/

/* 10 to 3F */
static void run_other(m6809_t *c, unsigned op)
{
   unsigned value, other;

   switch (op)
   {
      case 0x12: case 0x1B:                                              /* NOP */
         IDLE(c, 1);
         break;
      case 0x13:                                                         /* SYNC */
         IDLE(c, 1);
         c->waits = WAITS_SYNC;
         break;
      case 0x14: case 0x15:
         c->runs_away = true;
         break;
      case 0x16:                                                         /* LBRA */
         long_branch(c, true);
         break;
      case 0x17:                                                         /* LBSR */
         value = next16(c);
         IDLE(c, 4);
         call(c, c->pc + value);
         break;
      case 0x18:
         value = (unsigned)(c->cc & read8(c, c->pc)) << 1;
         c->cc = (UINT8)(value | (c->cc & FLAG_Z) >> 1);
         break;
      case 0x19:                                                         /* DAA */
         adjust_decimal(c);
         IDLE(c, 1);
         break;
      case 0x1A:                                                         /* ORCC */
         c->cc |= next8(c);
         IDLE(c, 1);
         break;
      case 0x38:                                                         /* not in the manual */
         IDLE(c, 1);
         /* fall through */
      case 0x1C:                                                         /* ANDCC */
         c->cc &= next8(c);
         IDLE(c, 1);
         break;
      case 0x1D:                                                         /* SEX */
         value = (unsigned)SIGNED8(c->b) & 0xFFFF;
         TEST16(c, FLAGS_NZ, value);
         set_d(c, value);
         IDLE(c, 1);
         break;
      case 0x1E:                                                         /* EXG */
         op    = next8(c);
         value = get_named(c, op >> 4, !(op & 0x80));
         other = get_named(c, op, !(op & 0x80));
         set_named(c, op, value);
         set_named(c, op >> 4, other);
         IDLE(c, 6);
         break;
      case 0x1F:                                                         /* TFR */
         op = next8(c);
         set_named(c, op, get_named(c, op >> 4, false));
         if ((op & 15) == 4)
            c->nmi_enabled = true;
         IDLE(c, 4);
         break;
      case 0x30: case 0x31: case 0x32: case 0x33:                        /* LEAX, LEAY, LEAS, LEAU */
         at_index(c);
         if (op < 0x32)
            TEST16(c, FLAG_Z, c->address);
         else if (op == 0x32)
            c->nmi_enabled = true;
         *index_register(c, op < 0x32 ? op & 1 : op == 0x32 ? REG_S : REG_U) = c->address;
         IDLE(c, 1);
         break;
      case 0x34: case 0x36:                                              /* PSHS, PSHU */
         value = next8(c);
         IDLE(c, 3);
         push(c, op == 0x36, value);
         break;
      case 0x35: case 0x37:                                              /* PULS, PULU */
         value = next8(c);
         IDLE(c, 2);
         pull(c, op == 0x37, value);
         break;
      case 0x39:                                                         /* RTS */
         IDLE(c, 1);
         pull(c, false, 0x80);
         break;
      case 0x3A:                                                         /* ABX */
         c->x = (UINT16)(c->x + c->b);
         IDLE(c, 2);
         break;
      case 0x3B:                                                         /* RTI */
         IDLE(c, 1);
         c->cc = pull8(c, &c->s);
         pull(c, false, c->cc & FLAG_E ? 0xFE : 0x80);
         break;
      case 0x3C:                                                         /* CWAI */
         c->cc &= next8(c);
         IDLE(c, 2);
         c->cc |= FLAG_E;
         push(c, false, 0xFF);
         c->waits = WAITS_CWAI;
         break;
      case 0x3D:                                                         /* MUL */
         value = (unsigned)c->a * c->b;
         TEST16(c, FLAG_Z, value);
         c->cc = (UINT8)((c->cc & ~FLAG_C) | (value >> 7 & FLAG_C));
         set_d(c, value);
         IDLE(c, 10);
         break;
      case 0x3E:
         software_interrupt(c, VECTOR_RESET, 0, 0);
         break;
      case 0x3F:                                                         /* SWI */
         software_interrupt(c, VECTOR_SWI, FLAG_E, FLAG_I | FLAG_F);
         break;
      default:
         value = next8(c);
         IDLE(c, 1);
         if (is_true(c, op & 15))
            c->pc = (UINT16)(c->pc + SIGNED8(value));
         break;
   }
}

static void run_instruction(m6809_t *c, unsigned op)
{
   const bool second = (op & 0x40) != 0;

   if (op < 0x10 || (op >= 0x40 && op < 0x80))
   {
      switch (op >> 4)
      {
         case 0x0: at_direct(c); break;
         case 0x4: c->mode = IN_A; break;
         case 0x5: c->mode = IN_B; break;
         case 0x6: at_index(c); break;
         default:  at_extended(c); break;
      }
      change(c, op & 15);
      return;
   }
   if (op < 0x80)
   {
      run_other(c, op);
      return;
   }
   if (op == 0x8D)                                                       /* BSR */
   {
      const unsigned offset = (unsigned)SIGNED8(next8(c));
      IDLE(c, 3);
      call(c, c->pc + offset);
      return;
   }
   if (op == 0xCD)
   {
      c->runs_away = true;
      return;
   }
   find_operand(c, op >> 4 & 3);
   switch (op & 15)
   {
      case 0x3:                                                          /* SUBD, ADDD */
         set_d(c, second ? add16(c, GET_D(c)) : subtract16(c, GET_D(c)));
         break;
      case 0xC:                                                          /* CMPX, LDD */
         if (second)
            load16(c, REG_D);
         else
            subtract16(c, c->x);
         break;
      case 0xD:                                                          /* JSR, STD */
         if (second)
            store16(c, REG_D);
         else
         {
            IDLE(c, 2);
            call(c, c->address);
         }
         break;
      case 0xE:                                                          /* LDX, LDU */
         load16(c, second ? REG_U : REG_X);
         break;
      case 0xF:                                                          /* STX, STU */
         store16(c, second ? REG_U : REG_X);
         break;
      default:
         calculate8(c, op & 15, second ? &c->b : &c->a);
         break;
   }
}

/* After 10. False for one that there is not: then the 10 is as if it weren't there. */
static bool run_page_2(m6809_t *c, unsigned op)
{
   const bool second   = (op & 0x40) != 0;
   const unsigned mode = op >> 4 & 3;
   const unsigned low  = op & 15;

   if ((op & 0xF0) == 0x20)
   {
      long_branch(c, is_true(c, low));
      return true;
   }
   if (op == 0x3E || op == 0x3F)                                         /* SWI2 */
   {
      software_interrupt(c, VECTOR_SWI2, op & 1 ? FLAG_E : 0, 0);
      return true;
   }
   if (op < 0x80 || !(low == 0x3 || low == 0xE || low == 0xF || (low == 0xC && !second) || (low == 0x7 && !mode)))
      return false;
   find_operand(c, mode);
   switch (low)
   {
      case 0x3:                                                          /* CMPD */
         if (second)
            add16(c, GET_D(c));
         else
            subtract16(c, GET_D(c));
         break;
      case 0x7: store8_in_code(c, second ? c->b : c->a); break;
      case 0xC: subtract16(c, c->y); break;                              /* CMPY */
      case 0xE: load16(c, second ? REG_S : REG_Y); break;                /* LDY, LDS */
      default:  store16(c, second ? REG_S : REG_Y); break;               /* STY, STS */
   }
   return true;
}

/* After 11 */
static bool run_page_3(m6809_t *c, unsigned op)
{
   const bool second   = (op & 0x40) != 0;
   const unsigned mode = op >> 4 & 3;
   const unsigned low  = op & 15;

   if (op == 0x3E || op == 0x3F)                                         /* SWI3 */
   {
      software_interrupt(c, op & 1 ? VECTOR_SWI3 : VECTOR_FIRQ, op & 1 ? FLAG_E : 0, 0);
      return true;
   }
   if (op < 0x80 || !(low == 0x3 || (low == 0xC && !second) || ((low == 0x7 || low == 0xF) && !mode)))
      return false;
   find_operand(c, mode);
   switch (low)
   {
      case 0x3:                                                          /* CMPU */
         if (second)
            add16(c, c->u);
         else
            subtract16(c, c->u);
         break;
      case 0x7: store8_in_code(c, second ? c->b : c->a); break;
      case 0xC: subtract16(c, c->s); break;                              /* CMPS */
      default:  store16_in_code(c, second ? c->u : c->x); break;
   }
   return true;
}

static void run_next(m6809_t *c)
{
   unsigned op = next8(c);

   if ((op & 0xFE) == 0x10)
   {
      const unsigned page = op;
      do
         op = next8(c);
      while ((op & 0xFE) == 0x10);
      if (page == 0x10 ? run_page_2(c, op) : run_page_3(c, op))
         return;
   }
   run_instruction(c, op);
}

int m6809_run(m6809_t *c, int cycles)
{
   c->cycles = 0;
   while (c->cycles < cycles)
   {
      unsigned vector;

      if (c->in_reset)
      {
         c->in_reset = false;
         go_to_vector(c, VECTOR_RESET);
         continue;
      }
      if (c->waits == WAITS_SYNC)        /* any of them, if it is masked or not */
      {
         if (!c->nmi && !c->line[M6809_FIRQ] && !c->line[M6809_IRQ])
         {
            c->cycles = cycles;
            break;
         }
         c->waits = WAITS_NOT;
         IDLE(c, 1);
         continue;
      }
      vector = find_interrupt(c);
      if (c->waits == WAITS_CWAI)        /* the registers are on the stack already */
      {
         if (!vector)
         {
            c->cycles = cycles;
            break;
         }
         c->waits = WAITS_NOT;
         if (vector == VECTOR_NMI)
            c->nmi = false;
         c->cc |= vector == VECTOR_IRQ ? FLAG_I : FLAG_I | FLAG_F;
         go_to_vector(c, vector);
      }
      else if (vector)
         take_interrupt(c, vector);
      else if (c->runs_away)
         next8(c);
      else
         run_next(c);
   }
   return c->cycles;
}

void m6809_set_line(m6809_t *c, enum m6809_line line, bool state)
{
   if (line == M6809_NMI && state && !c->line[M6809_NMI] && c->nmi_enabled)
      c->nmi = true;
   c->line[line] = state;
}

/******************************************************************************
 Setup and States
******************************************************************************/

void m6809_reset(m6809_t *c)
{
   c->nmi         = false;
   c->nmi_enabled = false;
   c->runs_away   = false;
   c->dp          = 0;
   c->cc         |= FLAG_I | FLAG_F;
   c->waits       = WAITS_NOT;
   c->in_reset    = true;
}

void m6809_init(m6809_t *c, const m6809_bus_t *bus)
{
   memset(c, 0, sizeof(*c));
   c->bus = bus;
   m6809_reset(c);
}

void m6809_save_state(const m6809_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, offsetof(m6809_t, bus));
}

void m6809_load_state(m6809_t *c, blockfile_t *file, const char *name)
{
   if (blockfile_find_block(file, name))
      blockfile_read(file, c, offsetof(m6809_t, bus));
}
