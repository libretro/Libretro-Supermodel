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
 * Hitachi HD63705Z0: see HD63705.h.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

#include "HD63705.h"

/* Condition codes */
#define FLAG_C 0x01
#define FLAG_Z 0x02
#define FLAG_N 0x04
#define FLAG_I 0x08                      /* no interrupts */
#define FLAG_H 0x10

#define STACK_TOP    0x17F
#define STACK_BOTTOM 0x100
#define RAM_START    0x40
#define ROM_START    0x1C0
#define IRQ_CYCLES   11

/* Vectors are in the ROM */
enum { VECTOR_SWI = 0x1FFA, VECTOR_NMI = 0x1FFC, VECTOR_RESET = 0x1FFE };

/* 4 for those that are no instructions */
static const UINT8 cycles_of[256] =
{
   5, 5,  5,  5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
   5, 5,  5,  5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
   3, 3,  3,  3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
   5, 4,  4,  5, 5, 4, 5, 5, 5, 5, 5, 4, 5, 4, 4, 5,
   2, 4, 11,  2, 2, 4, 2, 2, 2, 2, 2, 4, 2, 2, 4, 2,
   2, 4,  4,  2, 2, 4, 2, 2, 2, 2, 2, 4, 2, 2, 4, 2,
   6, 4,  4,  6, 6, 4, 6, 6, 6, 6, 6, 4, 6, 5, 4, 6,
   5, 4,  4,  5, 5, 4, 5, 5, 5, 5, 5, 4, 5, 4, 4, 5,
   9, 6,  4, 11, 4, 4, 4, 4, 4, 4, 4, 4, 4, 2, 4, 4,
   4, 4,  4,  4, 4, 4, 4, 2, 1, 1, 2, 2, 2, 1, 4, 2,
   2, 2,  2,  2, 2, 2, 2, 4, 2, 2, 2, 2, 4, 6, 2, 4,
   3, 3,  3,  3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 6, 3, 3,
   4, 4,  4,  4, 4, 4, 4, 4, 4, 4, 4, 4, 3, 7, 4, 4,
   5, 5,  5,  5, 5, 5, 5, 5, 5, 5, 5, 5, 4, 7, 5, 5,
   4, 4,  4,  4, 4, 4, 4, 4, 4, 4, 4, 4, 3, 6, 4, 4,
   3, 3,  3,  3, 3, 3, 3, 4, 3, 3, 3, 3, 2, 6, 3, 4
};

/******************************************************************************
 Accesses and Flags
******************************************************************************/

static INLINE UINT8 read8(const hd63705_t *c, unsigned addr)
{
   addr &= 0xFFFF;
   if (addr >= RAM_START && addr < ROM_START)
      return c->ram[addr - RAM_START];
   if (addr >= ROM_START && addr < HD63705_ROM_SIZE)
      return c->bus->rom[addr];
   return c->bus->read(c->bus->object, addr);
}

static INLINE void write8(hd63705_t *c, unsigned addr, unsigned data)
{
   addr &= 0xFFFF;
   if (addr >= RAM_START && addr < ROM_START)
      c->ram[addr - RAM_START] = (UINT8)data;
   else if (addr < RAM_START || addr >= HD63705_ROM_SIZE)
      c->bus->write(c->bus->object, addr, (UINT8)data);
}

static INLINE UINT8 next8(hd63705_t *c)
{
   return read8(c, c->pc++);
}

static INLINE unsigned next16(hd63705_t *c)
{
   const unsigned high = next8(c);
   return high << 8 | next8(c);
}

static UINT16 read_vector(const hd63705_t *c, unsigned addr)
{
   return (UINT16)(read8(c, addr) << 8 | read8(c, addr + 1));
}

static INLINE void push(hd63705_t *c, unsigned data)
{
   c->ram[c->s - RAM_START] = (UINT8)data;
   c->s = c->s == STACK_BOTTOM ? STACK_TOP : (UINT16)(c->s - 1);
}

static INLINE UINT8 pull(hd63705_t *c)
{
   c->s = c->s == STACK_TOP ? STACK_BOTTOM : (UINT16)(c->s + 1);
   return c->ram[c->s - RAM_START];
}

static void push_pc(hd63705_t *c)
{
   push(c, c->pc);
   push(c, c->pc >> 8);
}

static void pull_pc(hd63705_t *c)
{
   const unsigned high = pull(c);
   c->pc               = (UINT16)(high << 8 | pull(c));
}

static void push_all(hd63705_t *c)
{
   push_pc(c);
   push(c, c->x);
   push(c, c->a);
   push(c, c->cc);
   c->cc |= FLAG_I;
}

/* @result: with a carry or borrow above it for those that have one */
static INLINE UINT8 set_nz(hd63705_t *c, unsigned result)
{
   c->cc = (UINT8)((c->cc & ~(FLAG_N | FLAG_Z)) | (result >> 5 & FLAG_N) | (result & 0xFF ? 0 : FLAG_Z));
   return (UINT8)result;
}

static INLINE UINT8 set_nzc(hd63705_t *c, unsigned result)
{
   c->cc = (UINT8)((c->cc & ~FLAG_C) | (result >> 8 & FLAG_C));
   return set_nz(c, result);
}

static INLINE void branch(hd63705_t *c, bool holds)
{
   const int offset = (next8(c) ^ 0x80) - 0x80;
   if (holds)
      c->pc         = (UINT16)(c->pc + offset);
}

/******************************************************************************
 Instructions
******************************************************************************/

/* @mode: the high half of the opcode */
static unsigned find_operand(hd63705_t *c, unsigned mode)
{
   switch (mode)
   {
      case 0x3:
      case 0xB: return next8(c);
      case 0xC: return next16(c);
      case 0xD: return (next16(c) + c->x) & 0xFFFF;
      case 0x6:
      case 0xE: return next8(c) + c->x;
   }
   return c->x;                          /* 7 and F */
}

static bool is_true(const hd63705_t *c, unsigned which)
{
   unsigned flags = 0;

   switch (which >> 1)
   {
      case 1: flags = c->cc & (FLAG_C | FLAG_Z); break;                  /* BHI */
      case 2: flags = c->cc & FLAG_C; break;                             /* BCC */
      case 3: flags = c->cc & FLAG_Z; break;                             /* BNE */
      case 4: flags = c->cc & FLAG_H; break;                             /* BHCC */
      case 5: flags = c->cc & FLAG_N; break;                             /* BPL */
      case 6: flags = c->cc & FLAG_I; break;                             /* BMC */
      case 7: flags = 1; break;                                          /* BIL: nothing is at the pin of the NMI */
   }
   return !flags != ((which & 1) != 0);
}

/* A bit of a byte: 0 branches by it, 1 sets or clears it */
static void do_bit(hd63705_t *c, unsigned op)
{
   const unsigned addr = next8(c);
   const unsigned data = read8(c, addr);
   const unsigned bit  = op >> 1 & 7;

   if (op & 0x10)
      write8(c, addr, op & 1 ? data & ~(1u << bit) : data | 1u << bit);
   else
   {
      c->cc = (UINT8)((c->cc & ~FLAG_C) | (data >> bit & 1));
      branch(c, (data >> bit & 1) != (op & 1));
   }
}

/* Of one operand: memory, A or X */
static void do_one(hd63705_t *c, unsigned op)
{
   const unsigned mode  = op >> 4;
   const unsigned carry = c->cc & FLAG_C;
   unsigned addr        = 0;
   unsigned value, result;

   if (op == 0x42)                       /* MUL */
   {
      result = (unsigned)c->a * c->x;
      c->cc &= (UINT8)~(FLAG_H | FLAG_C);
      c->x   = (UINT8)(result >> 8);
      c->a   = (UINT8)result;
      return;
   }
   if (mode == 4)
      value  = c->a;
   else if (mode == 5)
      value  = c->x;
   else
   {
      addr   = find_operand(c, mode);
      value  = (op & 15) == 15 ? 0 : read8(c, addr);
   }
   switch (op & 15)
   {
      case 0x0: result = set_nzc(c, 0u - value); break;                  /* NEG */
      case 0x3:                                                          /* COM */
         result = set_nz(c, value ^ 0xFF);
         c->cc |= FLAG_C;
         break;
      case 0x4:                                                          /* LSR */
      case 0x6:                                                          /* ROR */
      case 0x7:                                                          /* ASR */
         result = value >> 1 | ((op & 15) == 6 ? carry << 7 : (op & 15) == 7 ? value & 0x80 : 0);
         c->cc  = (UINT8)((c->cc & ~FLAG_C) | (value & 1));
         set_nz(c, result);
         break;
      case 0x8: result = set_nzc(c, value << 1); break;                  /* LSL */
      case 0x9: result = set_nzc(c, value << 1 | carry); break;          /* ROL */
      case 0xA: result = set_nz(c, value - 1); break;                    /* DEC */
      case 0xC: result = set_nz(c, value + 1); break;                    /* INC */
      case 0xD: set_nz(c, value); return;                                /* TST */
      case 0xF: result = set_nz(c, 0); break;                            /* CLR */
      default:  return;
   }
   if (mode == 4)
      c->a = (UINT8)result;
   else if (mode == 5)
      c->x = (UINT8)result;
   else
      write8(c, addr, result);
}

static void do_other(hd63705_t *c, unsigned op)
{
   switch (op)
   {
      case 0x80:                                                         /* RTI */
         c->cc = pull(c);
         c->a  = pull(c);
         c->x  = pull(c);
         pull_pc(c);
         break;
      case 0x81: pull_pc(c); break;                                      /* RTS */
      case 0x83:                                                         /* SWI */
         push_all(c);
         c->pc = read_vector(c, VECTOR_SWI);
         break;
      case 0x97: c->x = c->a; break;                                     /* TAX */
      case 0x98: c->cc &= (UINT8)~FLAG_C; break;                         /* CLC */
      case 0x99: c->cc |= FLAG_C; break;                                 /* SEC */
      case 0x9A: c->cc &= (UINT8)~FLAG_I; break;                         /* CLI */
      case 0x9B: c->cc |= FLAG_I; break;                                 /* SEI */
      case 0x9C: c->s = STACK_TOP; break;                                /* RSP */
      case 0x9F: c->a = c->x; break;                                     /* TXA */
   }
}

/* A or X and an operand, and jumps */
static void do_two(hd63705_t *c, unsigned op)
{
   const unsigned mode = op >> 4;
   unsigned addr       = 0;
   unsigned value      = 0;

   if (op == 0xAD)                       /* BSR */
   {
      const int offset = (next8(c) ^ 0x80) - 0x80;
      push_pc(c);
      c->pc = (UINT16)(c->pc + offset);
      return;
   }
   if (mode != 0xA)
      addr  = find_operand(c, mode);
   else if (op == 0xA7 || op == 0xAC || op == 0xAF)
      return;
   else
      value = next8(c);
   if (mode != 0xA && (op & 15) != 0x7 && (op & 15) != 0xC && (op & 15) != 0xD && (op & 15) != 0xF)
      value = read8(c, addr);
   switch (op & 15)
   {
      case 0x0: c->a = set_nzc(c, (unsigned)c->a - value); break;        /* SUB */
      case 0x1: set_nzc(c, (unsigned)c->a - value); break;               /* CMP */
      case 0x2: c->a = set_nzc(c, (unsigned)c->a - value - (c->cc & FLAG_C)); break;                 /* SBC */
      case 0x3: set_nzc(c, (unsigned)c->x - value); break;               /* CPX */
      case 0x4: c->a = set_nz(c, c->a & value); break;                   /* AND */
      case 0x5: set_nz(c, c->a & value); break;                          /* BIT */
      case 0x6: c->a = set_nz(c, value); break;                          /* LDA */
      case 0x7:                                                          /* STA */
         set_nz(c, c->a);
         write8(c, addr, c->a);
         break;
      case 0x8: c->a = set_nz(c, c->a ^ value); break;                   /* EOR */
      case 0x9:                                                          /* ADC */
      case 0xB:                                                          /* ADD */
      {
         const unsigned result = c->a + value + ((op & 15) == 9 ? c->cc & FLAG_C : 0);
         c->cc = (UINT8)((c->cc & ~FLAG_H) | ((c->a ^ value ^ result) & FLAG_H));
         c->a  = set_nzc(c, result);
         break;
      }
      case 0xA: c->a = set_nz(c, c->a | value); break;                   /* ORA */
      case 0xC: c->pc = (UINT16)addr; break;                             /* JMP */
      case 0xD:                                                          /* JSR */
         push_pc(c);
         c->pc = (UINT16)addr;
         break;
      case 0xE: c->x = set_nz(c, value); break;                          /* LDX */
      case 0xF:                                                          /* STX */
         set_nz(c, c->x);
         write8(c, addr, c->x);
         break;
   }
}

/******************************************************************************
 Interrupts and Running
******************************************************************************/

static void take_interrupt(hd63705_t *c)
{
   static const UINT16 vectors[HD63705_LINES] = { 0x1FF8, 0x1FEC, 0x1FEA, 0x1FF6, 0x1FF4, 0x1FF2, 0x1FF0, 0x1FEE, VECTOR_NMI };
   unsigned line = HD63705_NMI;

   if (!(c->pending >> HD63705_NMI & 1))
   {
      if (c->cc & FLAG_I)
         return;
      for (line = 0; !(c->pending >> line & 1); line++)
         ;
   }
   push_all(c);
   c->irq1     = 0;
   c->pending &= (UINT16)~(1u << line);
   c->pc       = read_vector(c, vectors[line]);
   c->cycles  += IRQ_CYCLES;
}

int hd63705_run(hd63705_t *c, int cycles)
{
   c->cycles = 0;
   while (c->cycles < cycles)
   {
      unsigned op;

      if (c->pending)
         take_interrupt(c);
      op         = next8(c);
      c->cycles += cycles_of[op];
      switch (op >> 4)
      {
         case 0x0:
         case 0x1: do_bit(c, op); break;
         case 0x2: branch(c, is_true(c, op & 15)); break;
         case 0x3:
         case 0x4:
         case 0x5:
         case 0x6:
         case 0x7: do_one(c, op); break;
         case 0x8:
         case 0x9: do_other(c, op); break;
         default:  do_two(c, op); break;
      }
   }
   return c->cycles;
}

void hd63705_interrupt(hd63705_t *c, enum hd63705_line line)
{
   if (line == HD63705_IRQ1)
   {
      if (c->irq1)
         return;
      c->irq1 = 1;
   }
   c->pending |= (UINT16)(1u << line);
}

/******************************************************************************
 Setup and States
******************************************************************************/

void hd63705_reset(hd63705_t *c)
{
   c->s       = STACK_TOP;
   c->a       = 0;
   c->x       = 0;
   c->cc      = FLAG_I;
   c->pending = 0;
   c->pc      = read_vector(c, VECTOR_RESET);
}

void hd63705_init(hd63705_t *c, const hd63705_bus_t *bus)
{
   memset(c, 0, sizeof(*c));
   c->bus = bus;
   c->s   = STACK_TOP;
}

void hd63705_save_state(const hd63705_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, offsetof(hd63705_t, bus));
}

void hd63705_load_state(hd63705_t *c, blockfile_t *file, const char *name)
{
   if (blockfile_find_block(file, name))
      blockfile_read(file, c, offsetof(hd63705_t, bus));
   if (c->s < STACK_BOTTOM || c->s > STACK_TOP)
      c->s = STACK_TOP;
}
