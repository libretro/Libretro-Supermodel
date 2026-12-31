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
 * MB86233.c
 *
 * Fujitsu MB86233, the "TGP": see MB86233.h.
 */

#include <math.h>
#include <string.h>

#include <retro_inline.h>

#include "MB86233.h"
#include "CPU/AlwaysInline.h"
#include "OSD/Logger.h"

/* The flags that are used, of 32 */
#define FLAG_D_ZERO      0x00000002u
#define FLAG_D_NEGATIVE  0x00000008u
#define FLAG_C0_DONE     0x40000000u
#define FLAG_C1_DONE     0x80000000u
/* Those that a result in D replaces: zero, negative, carry, overflow, division by 0 */
#define FLAGS_OF_D       0x000008AAu
#define FLAGS_AT_RESET   (0x38000003u | FLAG_C0_DONE | FLAG_C1_DONE)

typedef union single
{
   float f;
   UINT32 bits;
} single_t;

/* What the arithmetic unit makes of the registers as they were before the
 * instruction. It gets to them along with, or after, what the instruction moves. */
typedef struct result
{
   UINT32 d, p;
   UINT32 flags;
} result_t;

/******************************************************************************
 Numbers
******************************************************************************/

static INLINE float to_float(UINT32 bits)
{
   single_t value;

   if ((bits & 0x7F800000) == 0x7F800000)
      bits    = (bits & 0x80000000) | 0x7F7FFFFF;
   value.bits = bits;
   return value.f;
}

static INLINE UINT32 to_bits(float number)
{
   single_t value;

   value.f = number;
   if ((value.bits & 0x7F800000) == 0x7F800000)
      return (value.bits & 0x7FFFFF) ? 0 : (value.bits & 0x80000000) | 0x7F7FFFFF;
   return value.bits;
}

static UINT32 float_to_int(float number, int rounding)
{
   double value = number;

   switch (rounding)
   {
      case 0:                       /* to the nearest */
         value = value < 0.0 ? ceil(value - 0.5) : floor(value + 0.5);
         break;
      case 1:
         value = ceil(value);
         break;
      case 2:
         value = floor(value);
         break;
      default:                      /* towards 0 */
         break;
   }
   if (!(value > -2147483649.0 && value < 2147483648.0))
      return 0x80000000;
   return (UINT32)(INT32)value;
}

#define EXPONENT(value)              (((value) >> 23) & 0xFF)
#define MANTISSA(value)              (((value) & 0x80000000) ? (value) | 0x7F800000 : (value) & 0x807FFFFF)
#define WITH_EXPONENT(value, part)   (((value) & 0x807FFFFF) | (((part) & 0xFF) << 23))
#define WITH_MANTISSA(value, part)   (((value) & 0x7F800000) | (((part) & 0x800000) << 8) | ((part) & 0x7FFFFF))

#define SIGN_EXTEND(value, bits)     ((UINT32)((INT32)((value) << (32 - (bits))) >> (32 - (bits))))

/******************************************************************************
 Arithmetic
******************************************************************************/

#define ALU_BIT(n)     (1u << (n))
/* The operations by what they do to the registers. Integers get there before what
 * the instruction moves, floats after it. */
#define ALU_INT        (ALU_BIT(0x01) | ALU_BIT(0x02) | ALU_BIT(0x03) | ALU_BIT(0x04) | ALU_BIT(0x0E) | ALU_BIT(0x0F) \
                      | ALU_BIT(0x16) | ALU_BIT(0x17) | ALU_BIT(0x18) | ALU_BIT(0x19) | ALU_BIT(0x1A) | ALU_BIT(0x1B))
#define ALU_FLOAT_D    (ALU_BIT(0x06) | ALU_BIT(0x07) | ALU_BIT(0x0B) | ALU_BIT(0x0C) | ALU_BIT(0x10) | ALU_BIT(0x11) \
                      | ALU_BIT(0x13) | ALU_BIT(0x14))
#define ALU_FLOAT_P    ALU_BIT(0x08)
#define ALU_FLOAT_DP   (ALU_BIT(0x09) | ALU_BIT(0x0A) | ALU_BIT(0x0D))
#define ALU_COMPARE    ALU_BIT(0x05)
#define ALU_FLOAT      (ALU_FLOAT_D | ALU_FLOAT_P | ALU_FLOAT_DP | ALU_COMPARE)

static ALWAYS_INLINE void calculate(const mb86233_t *tgp, UINT32 alu, result_t *result)
{
   const UINT32 a = tgp->a;
   const UINT32 d = tgp->d;
   UINT32 value   = 0;

   switch (alu)
   {
      case 0x01:
         value = d & a;
         break;
      case 0x02:
         value = d | a;
         break;
      case 0x03:
         value = d ^ a;
         break;
      case 0x04:
         value = ~d;
         break;
      case 0x05:
      case 0x07:
         value = to_bits(to_float(d) - to_float(a));
         break;
      case 0x06:
         value = to_bits(to_float(d) + to_float(a));
         break;
      case 0x08:
         result->p = to_bits(to_float(a) * to_float(tgp->b));
         return;
      case 0x09:
         value     = to_bits(to_float(d) + to_float(tgp->p));
         result->p = to_bits(to_float(a) * to_float(tgp->b));
         break;
      case 0x0A:
         value     = to_bits(to_float(d) - to_float(tgp->p));
         result->p = to_bits(to_float(a) * to_float(tgp->b));
         break;
      case 0x0B:
         value = d & 0x7FFFFFFF;
         break;
      case 0x0C:
         value = to_bits(to_float(d) + to_float(tgp->p));
         break;
      case 0x0D:
         value     = tgp->p;
         result->p = to_bits(to_float(a) * to_float(tgp->b));
         break;
      case 0x0E:
         value = to_bits((float)(INT32)d);
         break;
      case 0x0F:
         value = float_to_int(to_float(d), (tgp->mode >> 1) & 3);
         break;
      case 0x10:
         value = to_bits(to_float(d) / to_float(a));
         break;
      case 0x11:
         value = d ? d ^ 0x80000000 : 0;
         break;
      case 0x13:
         value = to_bits(to_float(tgp->b) + to_float(a));
         break;
      case 0x14:
         value = to_bits(to_float(tgp->b) - to_float(a));
         break;
      case 0x16:
         value = d >> (tgp->shift & 31);
         break;
      case 0x17:
      case 0x19:
         value = d << (tgp->shift & 31);
         break;
      case 0x18:
         value = (UINT32)((INT32)d >> (tgp->shift & 31));
         break;
      case 0x1A:
         value = d + a;
         break;
      case 0x1B:
         value = d - a;
         break;
      default:
         DebugLog("MB86233: %04X: no operation %02X\n", tgp->ppc, (unsigned)alu);
         return;
   }

   result->d     = value;
   /* A float is 0 with either sign */
   if (ALU_FLOAT & ALU_BIT(alu))
      value     &= (value & 0x7FFFFFFF) ? ~0u : 0;
   result->flags = value ? (value & 0x80000000 ? FLAG_D_NEGATIVE : 0) : FLAG_D_ZERO;
}

static INLINE void finish_int(mb86233_t *tgp, UINT32 alu, const result_t *result)
{
   if (!(ALU_INT & ALU_BIT(alu)))
      return;
   tgp->d  = result->d;
   tgp->st = (tgp->st & ~FLAGS_OF_D) | result->flags;
}

static INLINE void finish_float(mb86233_t *tgp, UINT32 alu, const result_t *result)
{
   const UINT32 bit = ALU_BIT(alu);

   if (!(bit & ALU_FLOAT))
      return;
   if (bit & (ALU_FLOAT_P | ALU_FLOAT_DP))
      tgp->p  = result->p;
   if (bit & (ALU_FLOAT_D | ALU_FLOAT_DP))
      tgp->d  = result->d;
   if (bit & ~ALU_FLOAT_P)
      tgp->st = (tgp->st & ~FLAGS_OF_D) | result->flags;
   tgp->icount--;
}

/******************************************************************************
 Memory and registers
******************************************************************************/

/* The banks of RAM: every 100 there is one, but for the second */
#define IS_RAM(addr) ((addr) < 0x400 && ((addr) & 0x300) != 0x100)

/* The rest is the machine's, if it has something there */
static UINT32 read_outside(const mb86233_t *tgp, UINT32 addr)
{
   return tgp->ports->read_data ? tgp->ports->read_data(tgp->ports->object, addr) : 0;
}

static void write_outside(const mb86233_t *tgp, UINT32 addr, UINT32 data)
{
   if (tgp->ports->write_data)
      tgp->ports->write_data(tgp->ports->object, addr, data);
}

/* Within an instruction: ends it if it has to be executed again */
#define READ_DATA(tgp, from, to) do { \
   const UINT32 at = (from) & 0xFFFF; \
   if (IS_RAM(at)) \
      (to) = (tgp)->ram[at]; \
   else \
   { \
      (to) = read_outside(tgp, at); \
      if ((tgp)->stalled) \
         return false; \
   } \
} while (0)

static INLINE void write_data(mb86233_t *tgp, UINT32 addr, UINT32 data)
{
   addr &= 0xFFFF;
   if (IS_RAM(addr))
      tgp->ram[addr] = data;
   else
      write_outside(tgp, addr, data);
}

#define READ_PROGRAM(tgp, addr) ((addr) < (tgp)->program_words ? (tgp)->program[addr] : 0)

/* An operand in memory, with one of the two sets of address registers */
static ALWAYS_INLINE UINT32 address(const mb86233_t *tgp, UINT32 field, UINT32 base, UINT32 index)
{
   switch (field & 0x180)
   {
      case 0x000:
         return field & 0x7F;
      case 0x080:
      case 0x100:
         return ((field & 0x7F) + base + index) & 0xFFFF;
      default:
         break;
   }
   if (field & 0x40)
      index &= tgp->index_mask;
   return ((field & 0x20) ? index : base + index) & 0xFFFF;
}

#define ADDRESS0(field) address(tgp, field, tgp->b0, tgp->x0)
#define ADDRESS1(field) address(tgp, field, tgp->b1, tgp->x1)

/* How far the index moves after that */
#define STEP(field, increment)  (((field) & 0x80) ? SIGN_EXTEND(field, 5) : (increment))
#define ADVANCE0(field) do { if ((field) & 0x100) tgp->x0 = (UINT16)(tgp->x0 + STEP(field, tgp->i0)); } while (0)
#define ADVANCE1(field) do { if ((field) & 0x100) tgp->x1 = (UINT16)(tgp->x1 + STEP(field, tgp->i1)); } while (0)

static UINT32 read_other_register(mb86233_t *tgp, UINT32 reg)
{
   if ((reg & 0x30) == 0x20)
      return tgp->ports->read_port(tgp->ports->object, reg & 15);
   switch (reg)
   {
      case 0x00:
         return tgp->b0;
      case 0x01:
         return tgp->b1;
      case 0x02:
         return tgp->x0;
      case 0x03:
         return tgp->x1;
      case 0x0C:
         return tgp->c0;
      case 0x0D:
         return tgp->c1;
      case 0x11:
         return EXPONENT(tgp->a);
      case 0x12:
         return MANTISSA(tgp->a);
      case 0x14:
         return EXPONENT(tgp->b);
      case 0x15:
         return MANTISSA(tgp->b);
      case 0x1A:
         return EXPONENT(tgp->d);
      case 0x1B:
         return MANTISSA(tgp->d);
      case 0x1D:
         return EXPONENT(tgp->p);
      case 0x1E:
         return MANTISSA(tgp->p);
      case 0x1F:
         return tgp->shift;
      case 0x34:
         return tgp->rpc;
      default:
         break;
   }
   DebugLog("MB86233: %04X: no register %02X to read\n", tgp->ppc, (unsigned)reg);
   return 0;
}

static void write_other_register(mb86233_t *tgp, UINT32 reg, UINT32 data)
{
   if ((reg & 0x30) == 0x20)
   {
      tgp->ports->write_port(tgp->ports->object, reg & 15, data);
      return;
   }
   switch (reg)
   {
      case 0x00:
         tgp->b0 = (UINT16)data;
         break;
      case 0x01:
         tgp->b1 = (UINT16)data;
         break;
      case 0x02:
         tgp->x0 = (UINT16)data;
         break;
      case 0x03:
         tgp->x1 = (UINT16)data;
         break;
      case 0x05:
         tgp->i0 = (UINT16)data;
         break;
      case 0x06:
         tgp->i1 = (UINT16)data;
         break;
      case 0x08:
         tgp->sp = (UINT16)data;
         break;
      case 0x0A:
         tgp->index_mask = (UINT16)((8u << (data & 7)) - 1);
         break;
      case 0x0C:
         tgp->c0 = (UINT8)data;
         tgp->st = (tgp->st & ~FLAG_C0_DONE) | (tgp->c0 == 1 ? FLAG_C0_DONE : 0);
         break;
      case 0x0D:
         tgp->c1 = (UINT8)data;
         tgp->st = (tgp->st & ~FLAG_C1_DONE) | (tgp->c1 == 1 ? FLAG_C1_DONE : 0);
         break;
      case 0x0F:
         break;
      case 0x11:
         tgp->a = WITH_EXPONENT(tgp->a, data);
         break;
      case 0x12:
         tgp->a = WITH_MANTISSA(tgp->a, data);
         break;
      case 0x14:
         tgp->b = WITH_EXPONENT(tgp->b, data);
         break;
      case 0x15:
         tgp->b = WITH_MANTISSA(tgp->b, data);
         break;
      case 0x1A:
         tgp->d = WITH_EXPONENT(tgp->d, data);
         break;
      case 0x1B:
         tgp->d = WITH_MANTISSA(tgp->d, data);
         break;
      case 0x1D:
         tgp->p = WITH_EXPONENT(tgp->p, data);
         break;
      case 0x1E:
         tgp->p = WITH_MANTISSA(tgp->p, data);
         break;
      case 0x1F:
         tgp->shift = (UINT8)data;
         break;
      case 0x34:
         tgp->rpc = (UINT8)data;
         break;
      case 0x3C:
         tgp->irq_mask = (UINT16)data;
         break;
      default:
         DebugLog("MB86233: %04X: no register %02X to write\n", tgp->ppc, (unsigned)reg);
         break;
   }
}

static INLINE UINT32 read_register(mb86233_t *tgp, UINT32 reg)
{
   switch (reg & 0x3F)
   {
      case 0x10:
         return tgp->a;
      case 0x13:
         return tgp->b;
      case 0x19:
         return tgp->d;
      case 0x1C:
         return tgp->p;
      default:
         return read_other_register(tgp, reg & 0x3F);
   }
}

static INLINE void write_register(mb86233_t *tgp, UINT32 reg, UINT32 data)
{
   switch (reg & 0x3F)
   {
      case 0x10:
         tgp->a = data;
         break;
      case 0x13:
         tgp->b = data;
         break;
      case 0x19:
         tgp->d = data;
         break;
      case 0x1C:
         tgp->p = data;
         break;
      default:
         write_other_register(tgp, reg & 0x3F, data);
         break;
   }
}

/******************************************************************************
 Instructions

 Each returns false if it has to be executed again, having changed nothing.
******************************************************************************/

/* Loads A and B, with an operation */
static ALWAYS_INLINE bool load_ab(mb86233_t *tgp, UINT32 op)
{
   const UINT32 field0 = op & 0x1FF;
   const UINT32 field1 = (op >> 9) & 0x1FF;
   const UINT32 alu    = (op >> 21) & 0x1F;
   const UINT32 kind   = (op >> 18) & 7;
   result_t result     = { 0, 0, 0 };
   UINT32 a, b;

   if (alu)
      calculate(tgp, alu, &result);
   if (kind == 0 || kind == 1 || kind == 3 || kind == 4)
   {
      READ_DATA(tgp, ADDRESS0(field0) + (kind == 4 ? 0x200 : 0), a);
      if (kind < 2)
      {
         b = tgp->ports->read_io(tgp->ports->object, ADDRESS1(field1));
         if (tgp->stalled)
            return false;
      }
      else
         READ_DATA(tgp, ADDRESS1(field1) + (kind == 3 ? 0x200 : 0), b);
      ADVANCE0(field0);
      ADVANCE1(field1);
      tgp->a = a;
      tgp->b = b;
   }
   finish_int(tgp, alu, &result);
   finish_float(tgp, alu, &result);
   return true;
}

/* Moves between memory and registers, with an operation */
static ALWAYS_INLINE bool move(mb86233_t *tgp, UINT32 op)
{
   const UINT32 field0 = op & 0x1FF;
   const UINT32 field1 = (op >> 9) & 0x1FF;
   const UINT32 alu    = (op >> 21) & 0x1F;
   const UINT32 kind   = (op >> 18) & 7;
   result_t result     = { 0, 0, 0 };
   UINT32 data, addr;

   if (alu)
      calculate(tgp, alu, &result);

   /* Kind 7 has a register, and the bits left over there tell what the other is */
   switch (kind == 7 ? 8 + (field1 >> 6) : kind)
   {
      case 0:                       /* data to I/O */
      case 1:
         READ_DATA(tgp, ADDRESS0(field0), data);
         ADVANCE0(field0);
         finish_int(tgp, alu, &result);
         addr = ADDRESS1(field1);
         tgp->ports->write_io(tgp->ports->object, addr, data);
         ADVANCE1(field1);
         break;
      case 2:                       /* I/O to data */
         data = tgp->ports->read_io(tgp->ports->object, ADDRESS0(field0));
         if (tgp->stalled)
            return false;
         ADVANCE0(field0);
         finish_int(tgp, alu, &result);
         write_data(tgp, ADDRESS1(field1), data);
         ADVANCE1(field1);
         break;
      case 3:                       /* data to data, in the upper bank */
         READ_DATA(tgp, ADDRESS0(field0), data);
         ADVANCE0(field0);
         finish_int(tgp, alu, &result);
         write_data(tgp, ADDRESS1(field1) + 0x200, data);
         ADVANCE1(field1);
         break;
      case 4:                       /* and from there */
         READ_DATA(tgp, ADDRESS0(field0) + 0x200, data);
         ADVANCE0(field0);
         finish_int(tgp, alu, &result);
         write_data(tgp, ADDRESS1(field1), data);
         ADVANCE1(field1);
         break;
      case 5:                       /* program to data */
         addr = ADDRESS0(field0);
         data = READ_PROGRAM(tgp, addr);
         ADVANCE0(field0);
         finish_int(tgp, alu, &result);
         write_data(tgp, ADDRESS1(field1), data);
         ADVANCE1(field1);
         break;

      case 8:                       /* register to data */
         data = read_register(tgp, field1);
         if (tgp->stalled)
            return false;
         finish_int(tgp, alu, &result);
         write_data(tgp, ADDRESS1(field0), data);
         ADVANCE1(field0);
         break;
      case 9:                       /* register to I/O */
         data = read_register(tgp, field1);
         if (tgp->stalled)
            return false;
         finish_int(tgp, alu, &result);
         addr = ADDRESS1(field0);
         tgp->ports->write_io(tgp->ports->object, addr, data);
         ADVANCE1(field0);
         break;
      case 10:                      /* data in the upper bank to register */
         READ_DATA(tgp, ADDRESS1(field0) + 0x200, data);
         ADVANCE1(field0);
         finish_int(tgp, alu, &result);
         write_register(tgp, field1, data);
         break;
      case 11:                      /* data to register */
         READ_DATA(tgp, ADDRESS1(field0), data);
         ADVANCE1(field0);
         finish_int(tgp, alu, &result);
         write_register(tgp, field1, data);
         break;
      case 12:                      /* I/O to register */
         data = tgp->ports->read_io(tgp->ports->object, ADDRESS1(field0));
         if (tgp->stalled)
            return false;
         ADVANCE1(field0);
         finish_int(tgp, alu, &result);
         write_register(tgp, field1, data);
         break;
      case 13:                      /* program to register */
         addr = ADDRESS0(field0);
         data = READ_PROGRAM(tgp, addr);
         ADVANCE0(field0);
         finish_int(tgp, alu, &result);
         write_register(tgp, field1, data);
         break;
      case 14:                      /* register to register */
         data = read_register(tgp, field0);
         if (tgp->stalled)
            return false;
         finish_int(tgp, alu, &result);
         write_register(tgp, field1, data);
         break;

      default:
         finish_int(tgp, alu, &result);
         DebugLog("MB86233: %04X: no move %08X\n", tgp->ppc, (unsigned)op);
         break;
   }
   finish_float(tgp, alu, &result);
   return true;
}

/* The condition of a branch */
static INLINE bool holds(const mb86233_t *tgp, UINT32 op)
{
   bool result = false;

   switch ((op >> 20) & 0x1F)
   {
      case 0x00:                    /* D = 0 */
         result = (tgp->st & FLAG_D_ZERO) != 0;
         break;
      case 0x01:                    /* D >= 0 */
         result = !(tgp->st & FLAG_D_NEGATIVE);
         break;
      case 0x02:                    /* D <= 0 */
         result = (tgp->st & (FLAG_D_ZERO | FLAG_D_NEGATIVE)) != 0;
         break;
      case 0x0A:
         result = tgp->inputs[0];
         break;
      case 0x0B:
         result = tgp->inputs[1];
         break;
      case 0x0C:
         result = tgp->inputs[2];
         break;
      case 0x10:                    /* loops */
         result = !(tgp->st & FLAG_C0_DONE);
         break;
      case 0x11:
         result = !(tgp->st & FLAG_C1_DONE);
         break;
      case 0x12:
         result = tgp->inputs[3];
         break;
      case 0x16:                    /* always */
         result = true;
         break;
      default:
         DebugLog("MB86233: %04X: no condition %02X\n", tgp->ppc, (unsigned)((op >> 20) & 0x1F));
         break;
   }
   return (op & 0x40000000) ? !result : result;
}

static bool branch(mb86233_t *tgp, UINT32 op)
{
   const UINT32 condition = (op >> 20) & 0x1F;
   const UINT32 kind      = (op >> 17) & 7;
   UINT32 to              = op & 0xFFFF;

   if (!holds(tgp, op))
      return true;

   if (kind == 1 || kind == 3)      /* where a register or the memory says */
   {
      if (op & 0x4000)
      {
         to = read_register(tgp, op);
         if (tgp->stalled)
            return false;
      }
      else
      {
         READ_DATA(tgp, ADDRESS0(op), to);
         ADVANCE0(op);
      }
   }
   switch (kind)
   {
      case 0:
      case 1:
         tgp->pc = (UINT16)to;
         break;
      case 2:                       /* subroutines */
      case 3:
         memmove(&tgp->callers[1], &tgp->callers[0], 3 * sizeof(tgp->callers[0]));
         tgp->callers[0] = tgp->pc;
         tgp->pc         = (UINT16)to;
         break;
      case 5:
         tgp->pc         = tgp->callers[0];
         memmove(&tgp->callers[0], &tgp->callers[1], 3 * sizeof(tgp->callers[0]));
         break;
      case 6:                       /* a conditional load */
         READ_DATA(tgp, ADDRESS0(op), to);
         ADVANCE0(op);
         write_register(tgp, op >> 9, to);
         break;
      default:
         DebugLog("MB86233: %04X: no branch %08X\n", tgp->ppc, (unsigned)op);
         break;
   }

   /* The counters only count when the loop goes on */
   if (kind < 2 && condition == 0x10 && tgp->c0 != 1 && --tgp->c0 == 1)
      tgp->st |= FLAG_C0_DONE;
   if (kind < 2 && condition == 0x11 && tgp->c1 != 1 && --tgp->c1 == 1)
      tgp->st |= FLAG_C1_DONE;
   return true;
}

/* Repeats the next instruction, or clears registers with an operation */
static bool control(mb86233_t *tgp, UINT32 op)
{
   const UINT32 alu = (op >> 20) & 0x1F;
   result_t result  = { 0, 0, 0 };

   if (((op >> 17) & 7) == 2)
   {
      const UINT32 count = (op & 0x8000) ? read_register(tgp, op) : op;

      if (tgp->stalled)
         return false;
      tgp->repeat = (UINT8)count;
      return true;
   }

   if (alu)
      calculate(tgp, alu, &result);
   if (((op >> 17) & 7) == 0)
   {
      if (op & 0x04)
         tgp->a = 0;
      if (op & 0x08)
         tgp->b = 0;
      if (op & 0x10)
         tgp->d = 0;
   }
   /* The others change flags that are not known */
   finish_int(tgp, alu, &result);
   if (tgp->repeat != 1)
   {
      tgp->pc = tgp->ppc;
      tgp->repeat--;
   }
   return true;
}

/* What there is to be done after an instruction */
enum
{
   STALLED = 0,
   DONE,
   DONE_REPEAT                      /* it has seen to being repeated itself */
};

static ALWAYS_INLINE int execute(mb86233_t *tgp, UINT32 op)
{
   switch (op >> 26)
   {
      case 0x00:
         return load_ab(tgp, op) ? DONE : STALLED;
      case 0x07:
         return move(tgp, op) ? DONE : STALLED;
      case 0x0D:
         if (((op >> 17) & 7) == 5)
            tgp->mode = (UINT16)op;
         else
            DebugLog("MB86233: %04X: no instruction %08X\n", tgp->ppc, (unsigned)op);
         break;
      case 0x0E:                    /* 24 bits */
         switch ((op >> 24) & 3)
         {
            case 0:
               tgp->p = (tgp->p & 0xFF000000) | (op & 0xFFFFFF);
               break;
            case 1:
               tgp->a = SIGN_EXTEND(op, 24);
               break;
            case 2:
               tgp->b = SIGN_EXTEND(op, 24);
               break;
            default:
               tgp->d = SIGN_EXTEND(op, 24);
               break;
         }
         break;
      case 0x0F:
         return control(tgp, op) ? DONE_REPEAT : STALLED;
      case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
      case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
         write_register(tgp, op >> 24, SIGN_EXTEND(op, 24));
         break;
      case 0x2F:
      case 0x3F:
         return branch(tgp, op) ? DONE : STALLED;
      default:
         DebugLog("MB86233: %04X: no instruction %08X\n", tgp->ppc, (unsigned)op);
         break;
   }
   return DONE;
}

static int execute_any(mb86233_t *tgp, UINT32 op)
{
   return execute(tgp, op);
}

/* Those that there are most of have functions of their own, by the bits that say what they do: the
 * opcode, the operation, and what is moved. Moves of a register have three bits more for that. */
#define INSTRUCTIONS(LOAD, MOVE, REGISTER, CALCULATE) \
   LOAD(0x00, 3) LOAD(0x00, 4) LOAD(0x08, 3) LOAD(0x08, 4) LOAD(0x09, 3) LOAD(0x09, 4) LOAD(0x0A, 3) LOAD(0x0A, 4) \
   LOAD(0x0D, 3) LOAD(0x0D, 4) \
   MOVE(0x00, 1) MOVE(0x00, 2) MOVE(0x00, 3) MOVE(0x00, 4) \
   REGISTER(0x00, 0) REGISTER(0x00, 1) REGISTER(0x00, 2) REGISTER(0x00, 3) REGISTER(0x00, 4) REGISTER(0x00, 5) \
   REGISTER(0x00, 6) \
   CALCULATE(0x01) CALCULATE(0x07) CALCULATE(0x08) CALCULATE(0x09) CALCULATE(0x0A) CALCULATE(0x0C) CALCULATE(0x0D) \
   CALCULATE(0x1A) CALCULATE(0x1B)

#define LOAD_BITS(alu, kind)        ((UINT32)(alu) << 21 | (kind) << 18)
#define MOVE_BITS(alu, kind)        (0x1C000000u | (UINT32)(alu) << 21 | (kind) << 18)
#define REGISTER_BITS(alu, kind)    (0x1C1C0000u | (UINT32)(alu) << 21 | (kind) << 15)
#define CALCULATE_BITS(alu)         (0x1C1C0000u | (UINT32)(alu) << 21)
#define KIND_MASK                   0xFFFC0000u
#define REGISTER_MASK               0xFFFF8000u

#define FUNCTION_OF(name, mask, bits) \
   static int name(mb86233_t *tgp, UINT32 op) { return execute(tgp, (op & ~(mask)) | (bits)); }
#define LOAD_FUNCTION(alu, kind)     FUNCTION_OF(load_ ## alu ## _ ## kind, KIND_MASK, LOAD_BITS(alu, kind))
#define MOVE_FUNCTION(alu, kind)     FUNCTION_OF(move_ ## alu ## _ ## kind, KIND_MASK, MOVE_BITS(alu, kind))
#define REGISTER_FUNCTION(alu, kind) FUNCTION_OF(register_ ## alu ## _ ## kind, REGISTER_MASK, REGISTER_BITS(alu, kind))
#define CALCULATE_FUNCTION(alu)      FUNCTION_OF(calculate_ ## alu, KIND_MASK, CALCULATE_BITS(alu))

INSTRUCTIONS(LOAD_FUNCTION, MOVE_FUNCTION, REGISTER_FUNCTION, CALCULATE_FUNCTION)

/* What is left of the opcodes */
#define PART_FUNCTION(name, mask, bits) \
   static int name(mb86233_t *tgp, UINT32 op) { return execute(tgp, (op & ~(mask)) | (bits)); }
PART_FUNCTION(branch_always,   0xFFFE0000u, 0xBF600000u)
PART_FUNCTION(branch_call,     0xFFFE4000u, 0xBF640000u)
PART_FUNCTION(branch_return,   0xFFFE0000u, 0xBF6A0000u)
PART_FUNCTION(branch_register, 0xFFFE4000u, 0xBF624000u)
PART_FUNCTION(branch_until_c0, 0xFFFE0000u, 0xFE000000u)
PART_FUNCTION(branch_until_c1, 0xFFFE0000u, 0xFE200000u)
PART_FUNCTION(branch_if,       0xFC000000u, 0xBC000000u)
PART_FUNCTION(branch_unless,   0xFC000000u, 0xFC000000u)
PART_FUNCTION(load_any,        0xFC000000u, 0x00000000u)
PART_FUNCTION(register_any,    0xFC1C0000u, 0x1C1C0000u)
PART_FUNCTION(move_any,        0xFC000000u, 0x1C000000u)
PART_FUNCTION(set_a,           0xFF000000u, 0x39000000u)
PART_FUNCTION(set_b,           0xFF000000u, 0x3A000000u)
PART_FUNCTION(set_d,           0xFF000000u, 0x3B000000u)
PART_FUNCTION(control_any,     0xFC000000u, 0x3C000000u)

/* Opcodes 10 to 1F are all the same */
static int set_register(mb86233_t *tgp, UINT32 op)
{
   write_register(tgp, op >> 24, SIGN_EXTEND(op, 24));
   return DONE;
}

#define LOAD_ENTRY(alu, kind)       { load_ ## alu ## _ ## kind, KIND_MASK, LOAD_BITS(alu, kind) },
#define MOVE_ENTRY(alu, kind)       { move_ ## alu ## _ ## kind, KIND_MASK, MOVE_BITS(alu, kind) },
#define REGISTER_ENTRY(alu, kind)   { register_ ## alu ## _ ## kind, REGISTER_MASK, REGISTER_BITS(alu, kind) },
#define CALCULATE_ENTRY(alu)        { calculate_ ## alu, KIND_MASK, CALCULATE_BITS(alu) },

/* The first one that fits, and the last one is for all others */
static const struct
{
   int (*execute)(mb86233_t *tgp, UINT32 op);
   UINT32 mask, bits;
} instructions[] =
{
   INSTRUCTIONS(LOAD_ENTRY, MOVE_ENTRY, REGISTER_ENTRY, CALCULATE_ENTRY)
   /* The rest of each opcode, where fewer bits say what it is */
   { branch_always,    0xFFFE0000u, 0xBF600000u },
   { branch_call,      0xFFFE4000u, 0xBF640000u },
   { branch_return,    0xFFFE0000u, 0xBF6A0000u },
   { branch_register,  0xFFFE4000u, 0xBF624000u },
   { branch_until_c0,  0xFFFE0000u, 0xFE000000u },
   { branch_until_c1,  0xFFFE0000u, 0xFE200000u },
   { branch_if,        0xFC000000u, 0xBC000000u },
   { branch_unless,    0xFC000000u, 0xFC000000u },
   { load_any,         0xFC000000u, 0x00000000u },
   { register_any,     0xFC1C0000u, 0x1C1C0000u },
   { move_any,         0xFC000000u, 0x1C000000u },
   { set_a,            0xFF000000u, 0x39000000u },
   { set_b,            0xFF000000u, 0x3A000000u },
   { set_d,            0xFF000000u, 0x3B000000u },
   { set_register,     0xC0000000u, 0x40000000u },
   { control_any,      0xFC000000u, 0x3C000000u },
   { execute_any, 0, 0 }
};

/* Their numbers have to be of 8 bits */
typedef char instructions_fit[sizeof(instructions) / sizeof(instructions[0]) <= MB86233_UNKNOWN ? 1 : -1];

static UINT8 find_kind(UINT32 op)
{
   unsigned i = 0;

   while ((op & instructions[i].mask) != instructions[i].bits)
      i++;
   return (UINT8)i;
}

int mb86233_run(mb86233_t *tgp, int cycles)
{
   tgp->icount    = cycles;
   tgp->requested = cycles;

   while (tgp->icount > 0)
   {
      const UINT32 pc = tgp->pc;
      UINT32 op     = 0;
      unsigned kind = MB86233_UNKNOWN;
      int done;

      if (pc < tgp->program_words)
      {
         op   = tgp->program[pc];
         kind = tgp->kinds[pc];
      }
      if (kind == MB86233_UNKNOWN)
      {
         kind = find_kind(op);
         if (pc < tgp->program_words)
            tgp->kinds[pc] = (UINT8)kind;
      }
      tgp->ppc = (UINT16)pc;
      tgp->pc  = (UINT16)(pc + 1);
      done     = instructions[kind].execute(tgp, op);
      if (done == STALLED)
      {
         tgp->pc      = tgp->ppc;
         tgp->stalled = false;
         mb86233_end_run(tgp);
      }
      else if (tgp->repeat != 1 && done == DONE)
      {
         tgp->pc = tgp->ppc;
         tgp->repeat--;
      }
      tgp->icount--;
   }

   cycles         = tgp->requested - tgp->icount;
   tgp->requested = 0;
   tgp->icount    = 0;
   return cycles;
}

/******************************************************************************
 Interface
******************************************************************************/

void mb86233_reset(mb86233_t *tgp)
{
   tgp->pc         = 0;
   tgp->ppc        = 0;
   tgp->st         = FLAGS_AT_RESET;
   tgp->sp         = 0;
   tgp->a          = 0;
   tgp->b          = 0;
   tgp->d          = 0;
   tgp->p          = 0;
   tgp->repeat     = 1;
   tgp->rpc        = 1;
   tgp->c0         = 1;
   tgp->c1         = 1;
   tgp->b0         = 0;
   tgp->b1         = 0;
   tgp->x0         = 0;
   tgp->x1         = 0;
   tgp->i0         = 0;
   tgp->i1         = 0;
   tgp->shift      = 0;
   tgp->index_mask = 7;
   tgp->irq_mask   = 0;
   tgp->mode       = 1;
   tgp->stalled    = false;
   memset(tgp->callers, 0, sizeof(tgp->callers));
   memset(tgp->kinds, MB86233_UNKNOWN, sizeof(tgp->kinds));
}

void mb86233_init(mb86233_t *tgp, const mb86233_ports_t *ports, const UINT32 *program, UINT32 program_words)
{
   memset(tgp, 0, sizeof(*tgp));
   tgp->ports         = ports;
   tgp->program       = program;
   tgp->program_words = program_words;
   mb86233_reset(tgp);
}

/* What a state holds, in order */
static void transfer_state(mb86233_t *tgp, blockfile_t *file)
{
   int i;

   blockfile_transfer(file, &tgp->st, sizeof(tgp->st));
   blockfile_transfer(file, &tgp->a, sizeof(tgp->a));
   blockfile_transfer(file, &tgp->b, sizeof(tgp->b));
   blockfile_transfer(file, &tgp->d, sizeof(tgp->d));
   blockfile_transfer(file, &tgp->p, sizeof(tgp->p));
   blockfile_transfer(file, tgp->ram, sizeof(tgp->ram));
   blockfile_transfer(file, &tgp->ppc, sizeof(tgp->ppc));
   blockfile_transfer(file, &tgp->pc, sizeof(tgp->pc));
   blockfile_transfer(file, &tgp->b0, sizeof(tgp->b0));
   blockfile_transfer(file, &tgp->b1, sizeof(tgp->b1));
   blockfile_transfer(file, &tgp->x0, sizeof(tgp->x0));
   blockfile_transfer(file, &tgp->x1, sizeof(tgp->x1));
   blockfile_transfer(file, &tgp->i0, sizeof(tgp->i0));
   blockfile_transfer(file, &tgp->i1, sizeof(tgp->i1));
   blockfile_transfer(file, &tgp->index_mask, sizeof(tgp->index_mask));
   blockfile_transfer(file, tgp->callers, sizeof(tgp->callers));
   blockfile_transfer(file, &tgp->sp, sizeof(tgp->sp));
   blockfile_transfer(file, &tgp->irq_mask, sizeof(tgp->irq_mask));
   blockfile_transfer(file, &tgp->mode, sizeof(tgp->mode));
   blockfile_transfer(file, &tgp->repeat, sizeof(tgp->repeat));
   blockfile_transfer(file, &tgp->rpc, sizeof(tgp->rpc));
   blockfile_transfer(file, &tgp->c0, sizeof(tgp->c0));
   blockfile_transfer(file, &tgp->c1, sizeof(tgp->c1));
   blockfile_transfer(file, &tgp->shift, sizeof(tgp->shift));
   for (i = 0; i < 4; i++)
      blockfile_transfer_bool(file, &tgp->inputs[i]);
}

void mb86233_save_state(const mb86233_t *tgp, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   transfer_state((mb86233_t *)tgp, file);
}

void mb86233_load_state(mb86233_t *tgp, blockfile_t *file, const char *name)
{
   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load MB86233 state. Save state file is corrupt.");
      return;
   }
   transfer_state(tgp, file);
   tgp->stalled = false;
   memset(tgp->kinds, MB86233_UNKNOWN, sizeof(tgp->kinds));
}
