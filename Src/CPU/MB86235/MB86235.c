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
 * MB86235.c
 *
 * Fujitsu MB86235, the "TGPx4": see MB86235.h.
 */

#include <math.h>
#include <string.h>

#include <retro_inline.h>

#include "MB86235.h"
#include "CPU/AlwaysInline.h"
#include "OSD/Logger.h"

/* The flags that are used. Those of the ALU, except where only some operations have them, */
#define FLAG_AD         0x00000001u   /* invalid, */
#define FLAG_AU         0x00000002u   /* underflow, */
#define FLAG_AV         0x00000004u   /* overflow, */
#define FLAG_AZ         0x00000008u   /* zero, */
#define FLAG_AN         0x00000010u   /* negative */
#define FLAG_ZC         0x00000100u   /* clamped to zero */
#define FLAG_IL         0x00000200u   /* no logarithm, */
#define FLAG_NR         0x00000400u   /* no root, */
#define FLAG_ZD         0x00000800u   /* a division by zero */
#define FLAG_RP         0x00004000u   /* an instruction is repeated */
#define FLAG_LP         0x00008000u   /* and there is a loop to do again */
#define FLAG_MD         0x00010000u   /* and of the multiplier */
#define FLAG_MU         0x00020000u
#define FLAG_MV         0x00040000u
#define FLAG_MZ         0x00080000u
#define FLAG_MN         0x00100000u
#define FLAG_F0         0x10000000u
#define FLAG_F1         0x20000000u
#define FLAG_F2         0x40000000u

/* The two buses, each with a bank of memory and half of the registers */
#define BUS_A           0
#define BUS_B           1

#define ADDR_MASK       0x3FFF
#define EXTERNAL_MASK   0xFFC000      /* what EB adds to addresses of bus A that are not in the chip */
#define PC_MASK         0xFFF
#define NUM_PARAMS      24

#define REG_FIFO        0x31          /* the one that waits when it is read */

#define NAN_BITS        0xFFC00000u

/* Bits of an instruction, which is in two halves: those from @at on. They may be in both. */
#define UPPER(at, bits) (hi >> ((at) - 32) & ((1u << (bits)) - 1))
#define LOWER(at, bits) (lo >> (at) & ((1u << (bits)) - 1))
#define BOTH(at, bits)  ((lo >> (at) | hi << (32 - (at))) & ((1u << (bits)) - 1))

typedef union single
{
   float f;
   UINT32 bits;
} single_t;

static void fail(mb86235_t *chip, const char *what, UINT32 value)
{
   if (!chip->state.failed)
      ErrorLog("MB86235: stopped at %03X: %s (%X).", chip->at, what, value);
   chip->state.failed = true;
   chip->ends         = true;
}

/******************************************************************************
 Numbers
******************************************************************************/

static INLINE float to_float(UINT32 bits)
{
   single_t value;

   value.bits = bits;
   return value.f;
}

/* CPUs differ in what they have for one that is none */
static INLINE UINT32 to_bits(float number)
{
   single_t value;

   value.f = number;
   return (value.bits & 0x7FFFFFFF) > 0x7F800000 ? NAN_BITS : value.bits;
}

/* The logarithm to the base 2 of a number above 0, a bit at a time: libraries have
 * different ones */
static float logarithm(UINT32 bits)
{
   int exponent    = (int)(bits >> 23) - 127;
   UINT32 mantissa = (bits & 0x7FFFFF) | 0x800000;
   INT32 result;
   int i;

   if (exponent == 128)
      return to_float(bits);
   if (exponent == -127)
      return -126.0f;
   result          = exponent;
   for (i = 0; i < 16; i++)
   {
      const UINT64 square = (UINT64)mantissa * mantissa >> 23;
      const int carry     = square >> 24 ? 1 : 0;

      mantissa     = (UINT32)(square >> carry);
      result       = result * 2 + carry;
   }
   return (float)result / 65536.0f;
}

/******************************************************************************
 Registers and memory
******************************************************************************/

static INLINE UINT32 read_memory(mb86235_t *chip, int bus, UINT32 addr)
{
   if (bus == BUS_A && (addr & ADDR_MASK) >= MB86235_RAM_WORDS)
      return chip->ports->read(chip->ports->object, (addr & ADDR_MASK) + (chip->state.eb & EXTERNAL_MASK));
   return chip->state.ram[bus][addr & (MB86235_RAM_WORDS - 1)];
}

static INLINE void write_memory(mb86235_t *chip, int bus, UINT32 addr, UINT32 data)
{
   if (bus == BUS_A && (addr & ADDR_MASK) >= MB86235_RAM_WORDS)
      chip->ports->write(chip->ports->object, (addr & ADDR_MASK) + (chip->state.eb & EXTERNAL_MASK), data);
   else
      chip->state.ram[bus][addr & (MB86235_RAM_WORDS - 1)] = data;
}

/* An address by @mode, of AR[@x] and AR[@y]. The latter, or the only one, may change. */
static UINT32 make_address(mb86235_t *chip, int bus, unsigned mode, unsigned x, unsigned y, UINT32 offset)
{
   UINT32 *ar         = chip->state.ar;
   const UINT32 base  = ar[x];
   const UINT32 index = ar[y];
   /* A buffer in a circle of 4 to 512 words */
   const UINT32 mask  = 0x1FFu >> (7 - (chip->state.mod >> (bus == BUS_B ? 8 : 12) & 7));

   switch (mode)
   {
      case 0x0:
         return base;
      case 0x1:
         ar[x] = (base + 1) & ADDR_MASK;
         return base;
      case 0x2:
         ar[x] = (base - 1) & ADDR_MASK;
         return base;
      case 0x3:
         ar[x] = (base + offset) & ADDR_MASK;
         return base;
      case 0x4:
         return base + index;
      case 0x5:
         ar[y] = (index + 1) & ADDR_MASK;
         return base + index;
      case 0x6:
         ar[y] = (index - 1) & ADDR_MASK;
         return base + index;
      case 0x7:
         ar[y] = (index + offset) & ADDR_MASK;
         return base + index;
      case 0x8:                       /* a half of the index for each bus */
         return base + (bus == BUS_B ? index & 0x7F : index >> 7);
      case 0x9:
         return base + (bus == BUS_B ? index >> 7 : index & 0x7F);
      case 0xA:
         return base + offset;
      case 0xB:
         return base + index + offset;
      case 0xD:
         ar[y] = (index + 1) & ADDR_MASK;
         return base + (index & mask);
      case 0xE:
         ar[y] = (index - 1) & ADDR_MASK;
         return base + (index & mask);
      case 0xF:
         ar[y] = (index + offset) & ADDR_MASK;
         return base + (index & mask);
      default:
         fail(chip, "an addressing mode that there is not", mode);
         return 0;
   }
}

static UINT32 read_register(mb86235_t *chip, unsigned reg)
{
   mb86235_state_t *s = &chip->state;

   switch (reg >> 3)
   {
      case 0:
      case 4:
         return s->factors[reg >> 5][reg & 7];
      case 1:
      case 5:
         return s->inputs[reg >> 5][reg & 7];
      case 3:
         return s->ar[reg & 7];
      default:
         break;
   }
   switch (reg)
   {
      case 0x10:
         return s->eb;
      case 0x11:
         return s->eb >> 14;
      case 0x12:
         return s->eb & ADDR_MASK;
      case 0x13:
         return s->eo;
      case 0x14:
         return s->sp;
      case 0x15:
         return s->st;
      case 0x16:
         return s->mod;
      case 0x17:
         return s->loops;
      case 0x30:
         return s->params[s->param_read];
      case REG_FIFO:
         return chip->ports->read_fifo(chip->ports->object);
      case 0x34:
         return s->pdr;
      case 0x35:
         return s->ddr;
      case 0x36:
         return s->param_read;
      case 0x37:
         return s->param_write;
      default:
         fail(chip, "reads a register that there is not", reg);
         return 0;
   }
}

static void write_register(mb86235_t *chip, unsigned reg, UINT32 data)
{
   mb86235_state_t *s = &chip->state;

   switch (reg >> 3)
   {
      case 0:
      case 4:
         s->factors[reg >> 5][reg & 7] = data;
         return;
      case 1:
      case 5:
         s->inputs[reg >> 5][reg & 7]  = data;
         return;
      case 3:
         s->ar[reg & 7]                = data & ADDR_MASK;
         return;
      default:
         break;
   }
   switch (reg)
   {
      case 0x10:
         s->eb          = data;
         break;
      case 0x11:
         s->eb          = (s->eb & ADDR_MASK) | data << 14;
         break;
      case 0x12:
         s->eb          = (s->eb & EXTERNAL_MASK) | (data & ADDR_MASK);
         break;
      case 0x13:
         s->eo          = data;
         break;
      case 0x14:
         s->sp          = data;
         break;
      case 0x15:
         s->st          = data;
         break;
      case 0x16:
         s->mod         = data;
         break;
      case 0x17:
         s->loops       = data;
         break;
      case 0x30:
         s->params[s->param_write] = data;
         s->param_write = s->param_write == NUM_PARAMS - 1 ? 0 : s->param_write + 1;
         break;
      case 0x32:
      case 0x33:                      /* with the 33rd bit */
         chip->ports->write_fifo(chip->ports->object, data);
         break;
      case 0x34:
         s->pdr         = data;
         break;
      case 0x35:
         s->ddr         = data;
         break;
      case 0x36:
      case 0x37:
         if (data >= NUM_PARAMS)
            fail(chip, "an index of a parameter that there is not", data);
         else if (reg == 0x36)
            s->param_read  = data;
         else
            s->param_write = data;
         break;
      default:
         fail(chip, "writes a register that there is not", reg);
         break;
   }
}

/******************************************************************************
 Calculations
******************************************************************************/

/* A parameter, and where the next one is read */
static UINT32 read_param(mb86235_t *chip, unsigned which)
{
   mb86235_state_t *s = &chip->state;
   const UINT32 value = s->params[s->param_read];

   switch (which)
   {
      case 0:
         break;
      case 1:
         s->param_read = s->param_read == NUM_PARAMS - 1 ? 0 : s->param_read + 1;
         break;
      case 2:
         s->param_read = s->param_read ? s->param_read - 1 : NUM_PARAMS - 1;
         break;
      case 3:
         s->param_read = 0;
         break;
      default:
         fail(chip, "a parameter that there is not", which);
         break;
   }
   return value;
}

/* What is calculated with: a register of @registers, a parameter or a constant */
static ALWAYS_INLINE UINT32 read_operand(mb86235_t *chip, UINT32 (*registers)[8], unsigned which, bool is_float)
{
   /* -1, 0, 0.5, 1, 1.5, 2, 3 and 5 */
   static const UINT32 floats[8] =
   {
      0xBF800000, 0x00000000, 0x3F000000, 0x3F800000, 0x3FC00000, 0x40000000, 0x40400000, 0x40A00000
   };

   if (which < 0x10)
      return registers[which >> 3][which & 7];
   if (which < 0x18)
      return read_param(chip, which & 7);
   if (is_float)
      return floats[which & 7];
   if (which > 0x1A)
      fail(chip, "a constant that there is not", which);
   return which == 0x1A ? 0xFFFFFFFFu : which & 1;
}

static INLINE void write_result(mb86235_state_t *s, unsigned which, UINT32 value)
{
   if (which < 0x10)
      s->factors[which >> 3][which & 7]       = value;
   else
      s->inputs[(which >> 3) & 1][which & 7]  = value;
}

static INLINE void set_alu_flags(mb86235_state_t *s, bool is_negative, bool is_zero)
{
   s->st = (s->st & ~(FLAG_AN | FLAG_AZ)) | (is_negative ? FLAG_AN : 0) | (is_zero ? FLAG_AZ : 0);
}

static INLINE void set_flag(mb86235_state_t *s, UINT32 flag, bool is_set)
{
   s->st = (s->st & ~flag) | (is_set ? flag : 0);
}

/* Those that read a second operand, even if they have no use for it. The others may have a
 * number in its place. */
static INLINE bool has_two_operands(unsigned operation)
{
   return operation < 0x08 ? operation != 0x05 : operation >= 0x10 && operation < 0x1C && (operation < 0x15 || operation > 0x17);
}

static ALWAYS_INLINE void calculate(mb86235_t *chip, unsigned operation, UINT32 x, UINT32 y, unsigned number, unsigned to)
{
   mb86235_state_t *s = &chip->state;
   UINT32 result;
   float f;

   switch (operation)
   {
      case 0x00:                      /* FADD, FSUB, and with a result that is not below zero */
      case 0x01:
      case 0x02:
      case 0x03:
         f         = operation & 2 ? to_float(y) - to_float(x) : to_float(x) + to_float(y);
         if (operation & 1)
         {
            set_flag(s, FLAG_ZC, f < 0.0f);
            if (f < 0.0f)
               f   = 0.0f;
         }
         break;
      case 0x04:                      /* FCMP */
         f         = to_float(y) - to_float(x);
         set_alu_flags(s, f < 0.0f, f == 0.0f);
         return;
      case 0x05:                      /* FABS */
         f         = to_float(x & 0x7FFFFFFF);
         break;
      case 0x06:                      /* FABC: compares the absolute values */
         f         = to_float(y & 0x7FFFFFFF) - to_float(x & 0x7FFFFFFF);
         set_alu_flags(s, f < 0.0f, f == 0.0f);
         return;
      case 0x07:
         return;
      case 0x08:                      /* FEA, FES: with another exponent */
      case 0x09:
         f         = to_float((x & 0x807FFFFF) | (((x >> 23) + (operation & 1 ? 0u - number : number)) & 0xFF) << 23);
         break;
      case 0x0A:                      /* FRCP */
         f         = to_float(x);
         set_flag(s, FLAG_ZD, f == 0.0f);
         f         = 1.0f / f;
         break;
      case 0x0B:                      /* FRSQ */
         f         = to_float(x);
         set_flag(s, FLAG_NR, f <= 0.0f);
         f         = (float)sqrt(f);
         f         = 1.0f / f;
         break;
      case 0x0C:                      /* FLOG */
         f         = to_float(x);
         set_flag(s, FLAG_IL, f <= 0.0f);
         f         = f > 0.0f ? logarithm(x) : to_float(f == 0.0f ? 0xFF800000 : NAN_BITS);
         break;
      case 0x0D:                      /* CIF: from an integer */
         f         = (float)(INT32)x;
         break;
      case 0x0E:                      /* CFI: to one */
         f         = to_float(x);
         result    = f >= -2147483648.0f && f < 2147483648.0f ? (UINT32)(INT32)f : 0x80000000u;
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      case 0x0F:                      /* CFIB: to one of 8 bits */
         f         = to_float(x);
         result    = f >= 256.0f ? 255 : f > 0.0f ? (UINT32)(INT32)f : 0;
         if (f < 0.0f)
            s->st |= FLAG_AU;
         if (f >= 256.0f)
            s->st |= FLAG_AV;
         set_flag(s, FLAG_AZ, !result);
         write_result(s, to, result);
         return;
      case 0x10:                      /* ADD, SUB */
      case 0x11:
      case 0x12:
      case 0x13:
         result    = operation & 2 ? y - x : x + y;
         if (operation & 1)
         {
            set_flag(s, FLAG_ZC, (result >> 31) != 0);
            if (result >> 31)
               result = 0;
         }
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      case 0x14:                      /* CMP */
         result    = y - x;
         set_alu_flags(s, (result >> 31) != 0, !result);
         return;
      case 0x16:                      /* ATR: only moves it */
      case 0x17:
         if (operation & 1)
         {
            set_flag(s, FLAG_ZC, (x >> 31) != 0);
            if (x >> 31)
               x   = 0;
         }
         write_result(s, to, x);
         return;
      case 0x15:                      /* ABS */
         result    = x >> 31 ? 0u - x : x;
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      case 0x18:
         result    = x & y;
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      case 0x19:
         result    = x | y;
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      case 0x1A:
         result    = x ^ y;
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      case 0x1B:
         result    = ~x;
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      case 0x1C:                      /* LSR, LSL, ASR, ASL */
         result    = x >> number;
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      case 0x1E:
         result    = (UINT32)((INT32)x >> number);
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
      default:
         result    = x << number;
         set_alu_flags(s, (result >> 31) != 0, !result);
         write_result(s, to, result);
         return;
   }
   set_alu_flags(s, f < 0.0f, f == 0.0f);
   write_result(s, to, to_bits(f));
}

static ALWAYS_INLINE void multiply(mb86235_state_t *s, bool is_float, UINT32 x, UINT32 y, unsigned to)
{
   UINT32 flags = 0;
   UINT32 result;

   if (is_float)
   {
      const float f = to_float(x) * to_float(y);

      result        = to_bits(f);
      if (result == NAN_BITS)
         flags     |= FLAG_MD;
      else if ((result & 0x7FFFFFFF) == 0x7F800000)
         flags     |= FLAG_MV;
      else if ((result & 0x7FFFFFFF) < 0x00800000)
         flags     |= FLAG_MU;
      if (f < 0.0f)
         flags     |= FLAG_MN;
      if (f == 0.0f)
         flags     |= FLAG_MZ;
      /* Those of overflows and underflows stay */
      s->st         = (s->st & ~(FLAG_MN | FLAG_MZ | FLAG_MD)) | flags;
   }
   else
   {
      result        = x * y;
      s->st         = (s->st & ~(FLAG_MN | FLAG_MZ)) | (result >> 31 ? FLAG_MN : 0) | (result ? 0 : FLAG_MZ);
   }
   write_result(s, to, result);
}

/* The operations of an instruction: of the ALU and the multiplier, or of the one that a bit
 * says. All operands are read before there is a result. */
static ALWAYS_INLINE void compute_inline(mb86235_t *chip, UINT32 hi, UINT32 lo)
{
   mb86235_state_t *s       = &chip->state;
   const unsigned operation = UPPER(56, 5);
   const unsigned second    = UPPER(47, 5);
   const unsigned to        = UPPER(42, 5);
   const bool has_both      = !(hi >> 31);
   UINT32 x, y;

   if (has_both || UPPER(41, 1))
   {
      x = s->inputs[UPPER(55, 1)][UPPER(52, 3)];
      y = has_two_operands(operation) ? read_operand(chip, s->inputs, second, operation < 0x10) : 0;
      if (has_both)
      {
         const bool is_float = UPPER(41, 1) != 0;
         const UINT32 xm     = s->factors[UPPER(40, 1)][UPPER(37, 3)];
         const UINT32 ym     = read_operand(chip, s->factors, UPPER(32, 5), is_float);

         calculate(chip, operation, x, y, second, to);
         multiply(s, is_float, xm, ym, LOWER(27, 5));
      }
      else
         calculate(chip, operation, x, y, second, to);
   }
   else
   {
      x = s->factors[UPPER(55, 1)][UPPER(52, 3)];
      y = read_operand(chip, s->factors, second, operation != 0);
      multiply(s, operation != 0, x, y, to);
   }
}

static void compute(mb86235_t *chip, UINT32 hi, UINT32 lo)
{
   compute_inline(chip, hi, lo);
}

static void compute_nothing(mb86235_t *chip, UINT32 hi, UINT32 lo)
{
   (void)chip;
   (void)hi;
   (void)lo;
}

/* Those that there are most of have a function each. Of the ALU, of the multiplier, and of both
 * with floats, by the operation of the former. */
#define OPERATION_BITS(operation) ((UINT32)(operation) << 24)
#define ONE_BIT                   0x80000000u
#define FLOAT_BIT                 0x00000200u     /* or, if there is one operation, that of the ALU */

#define CALCULATIONS(ALU, MUL, BOTH) \
   ALU(0x00) ALU(0x02) ALU(0x04) ALU(0x0A) ALU(0x0D) ALU(0x0E) ALU(0x10) ALU(0x12) ALU(0x14) ALU(0x16) ALU(0x18) ALU(0x1C) \
   MUL(0) MUL(1) BOTH(0x00) BOTH(0x02) BOTH(0x07) BOTH(0x1C) BOTH(0x1D)

#define ALU_FUNCTION(op)  COMPUTE_FUNCTION(compute_alu_ ## op, ONE_BIT | FLOAT_BIT | OPERATION_BITS(op))
#define MUL_FUNCTION(op)  COMPUTE_FUNCTION(compute_mul_ ## op, ONE_BIT | OPERATION_BITS(op))
#define BOTH_FUNCTION(op) COMPUTE_FUNCTION(compute_both_ ## op, FLOAT_BIT | OPERATION_BITS(op))
#define COMPUTE_BITS      (ONE_BIT | FLOAT_BIT | OPERATION_BITS(0x1F))
#define COMPUTE_FUNCTION(name, bits) \
static void name(mb86235_t *chip, UINT32 hi, UINT32 lo) \
{ \
   compute_inline(chip, (hi & ~COMPUTE_BITS) | (bits), lo); \
}

CALCULATIONS(ALU_FUNCTION, MUL_FUNCTION, BOTH_FUNCTION)

typedef void (*compute_t)(mb86235_t *chip, UINT32 hi, UINT32 lo);

#define ALU_CASE(op)      case ONE_BIT | FLOAT_BIT | OPERATION_BITS(op): return compute_alu_ ## op;
#define MUL_CASE(op)      case ONE_BIT | OPERATION_BITS(op): return compute_mul_ ## op;
#define BOTH_CASE(op)     case FLOAT_BIT | OPERATION_BITS(op): return compute_both_ ## op;

static compute_t find_compute(UINT32 hi)
{
   /* It would read a parameter */
   if ((hi & COMPUTE_BITS) == (ONE_BIT | FLOAT_BIT | OPERATION_BITS(0x07)) && UPPER(47, 5) < 0x10)
      return compute_nothing;
   switch (hi & COMPUTE_BITS)
   {
      CALCULATIONS(ALU_CASE, MUL_CASE, BOTH_CASE)
      default:
         return compute;
   }
}

/******************************************************************************
 Moves
******************************************************************************/

/* Where a word is: a register, or if bit 6 is set memory of the bus in bit 5. It is addressed
 * by the rest of the bits, and the lowest ones of the instruction. */
#define IS_MEMORY(place)   ((place) & 0x40)
#define IS_IMMEDIATE(place) ((place) == 0x58)
#define BUS_OF(place)      ((place) >> 5 & 1)

static UINT32 read_place(mb86235_t *chip, unsigned place, UINT32 lo, UINT32 offset)
{
   if (!IS_MEMORY(place))
      return read_register(chip, place);
   return read_memory(chip, BUS_OF(place), make_address(chip, BUS_OF(place), lo & 15, place & 7, LOWER(4, 3), offset));
}

static void write_place(mb86235_t *chip, unsigned place, UINT32 lo, UINT32 offset, UINT32 data)
{
   if (!IS_MEMORY(place))
      write_register(chip, place, data);
   else
      write_memory(chip, BUS_OF(place), make_address(chip, BUS_OF(place), lo & 15, place & 7, LOWER(4, 3), offset), data);
}

/* A word goes between @place and the external memory, whose address then changes. That within
 * the chip has 10 bits, so that it is there also on bus A. */
static void move_external(mb86235_t *chip, const mb86235_op_t *op, UINT32 hi, UINT32 lo, bool is_load, unsigned place, UINT32 offset, UINT32 step)
{
   mb86235_state_t *s = &chip->state;
   UINT32 data        = 0;

   if (is_load)
      data = chip->ports->read(chip->ports->object, (s->eb + s->eo) & 0xFFFFFF);
   else if (IS_IMMEDIATE(place) && hi >> 31)
      data = lo & 0xFFFFFF;
   else if (IS_MEMORY(place))
      data = s->ram[BUS_OF(place)][make_address(chip, BUS_OF(place), lo & 15, place & 7, LOWER(4, 3), offset) & (MB86235_RAM_WORDS - 1)];
   else
      data = read_register(chip, place);
   if (chip->stalled)
      return;
   op->compute(chip, hi, lo);
   if (!is_load)
      chip->ports->write(chip->ports->object, (s->eb + s->eo) & 0xFFFFFF, data);
   else if (IS_MEMORY(place))
      s->ram[BUS_OF(place)][make_address(chip, BUS_OF(place), lo & 15, place & 7, LOWER(4, 3), offset) & (MB86235_RAM_WORDS - 1)] = data;
   else
      write_register(chip, place, data);
   s->eo  += step & 0x20 ? step - 0x40 : step;
}

/* A word: from one place to another, which may both be memory */
static ALWAYS_INLINE void move_one(mb86235_t *chip, const mb86235_op_t *op, UINT32 hi, UINT32 lo)
{
   const bool is_short   = !(hi >> 31);      /* with both operations there is less room */
   const unsigned from   = is_short ? LOWER(19, 7) : BOTH(31, 7);
   const unsigned to     = is_short ? LOWER(12, 7) : LOWER(24, 7);
   const UINT32 offset   = is_short ? LOWER(7, 5) : LOWER(7, 14);
   const bool is_external = is_short ? LOWER(26, 1) != 0 : UPPER(38, 1) != 0;
   UINT32 data;

   if (is_external)
   {
      move_external(chip, op, hi, lo, is_short ? LOWER(25, 1) != 0 : UPPER(37, 1) != 0, to, offset,
            is_short ? LOWER(19, 6) : BOTH(31, 6));
      return;
   }
   data = IS_IMMEDIATE(from) ? lo & (is_short ? 0xFFFu : 0xFFFFFFu) : read_place(chip, from, lo, offset);
   if (chip->stalled)
      return;
   op->compute(chip, hi, lo);
   if (IS_IMMEDIATE(to))
      fail(chip, "writes to a number", to);
   else
      write_place(chip, to, lo, offset, data);
}

/* What a bus moves if both do: between registers, or a register and memory */
typedef struct move
{
   unsigned kind;                     /* 0: registers, 1: to memory, 2: from it */
   unsigned from, to;
   unsigned mode, x, y;
   UINT32 offset;
} move_t;

static ALWAYS_INLINE void move_two(mb86235_t *chip, const mb86235_op_t *op, UINT32 hi, UINT32 lo, const move_t *moves)
{
   UINT32 data[2];
   int bus;

   /* Nothing may have changed if there is something to wait for */
   for (bus = 0; bus < 2; bus++)
      if (moves[bus].kind < 2 && moves[bus].from == REG_FIFO)
         data[bus] = read_register(chip, REG_FIFO);
   if (chip->stalled)
      return;
   for (bus = 0; bus < 2; bus++)
   {
      const move_t *m = &moves[bus];

      if (m->kind == 2)
         data[bus]    = read_memory(chip, bus, make_address(chip, bus, m->mode, m->x, m->y, m->offset));
      else if (m->kind == 3)
         fail(chip, "a move that there is not", bus);
      else if (m->from != REG_FIFO)
         data[bus]    = read_register(chip, m->from);
   }
   if (chip->state.failed)
      return;
   op->compute(chip, hi, lo);
   for (bus = 0; bus < 2; bus++)
   {
      const move_t *m = &moves[bus];

      if (m->kind == 1)
         write_memory(chip, bus, make_address(chip, bus, m->mode, m->x, m->y, m->offset), data[bus]);
      else
         write_register(chip, m->to, data[bus]);
   }
}

static ALWAYS_INLINE void move_two_short(mb86235_t *chip, const mb86235_op_t *op, UINT32 hi, UINT32 lo)
{
   move_t moves[2];

   moves[0].kind   = moves[1].kind   = LOWER(25, 2);
   moves[0].mode   = moves[1].mode   = lo & 15;
   moves[0].offset = moves[1].offset = 0;
   moves[0].from   = moves[0].to     = LOWER(20, 5);
   moves[1].from   = moves[1].to     = LOWER(10, 4) | 0x20;
   moves[0].x      = LOWER(17, 3);
   moves[0].y      = LOWER(14, 3);
   moves[1].x      = LOWER(7, 3);
   moves[1].y      = LOWER(4, 3);
   move_two(chip, op, hi, lo, moves);
}

/* The registers of a move that has memory at one end are in the same bits for both directions */
static ALWAYS_INLINE void move_two_long(mb86235_t *chip, const mb86235_op_t *op, UINT32 hi, UINT32 lo)
{
   move_t moves[2];

   moves[0].kind   = UPPER(38, 2);
   moves[0].from   = UPPER(33, 5);
   moves[0].to     = moves[0].kind ? moves[0].from : BOTH(28, 5);
   moves[0].x      = BOTH(30, 3);
   moves[0].y      = LOWER(27, 3);
   moves[0].offset = LOWER(24, 3);
   moves[0].mode   = LOWER(20, 4);
   moves[1].kind   = LOWER(18, 2);
   moves[1].from   = LOWER(13, 5) | 0x20;
   moves[1].to     = moves[1].kind ? moves[1].from : LOWER(8, 5) | 0x20;
   moves[1].x      = LOWER(10, 3);
   moves[1].y      = LOWER(7, 3);
   moves[1].offset = LOWER(4, 3);
   moves[1].mode   = lo & 15;
   move_two(chip, op, hi, lo, moves);
}

/******************************************************************************
 Control
******************************************************************************/

static UINT32 target_of(mb86235_t *chip, UINT32 lo)
{
   mb86235_state_t *s   = &chip->state;
   const unsigned reg   = LOWER(6, 3);
   const unsigned which = LOWER(11, 1);
   UINT32 addr;

   switch (LOWER(13, 3))
   {
      case 0:
         addr = lo;
         break;
      case 1:
         addr = s->ar[reg];
         break;
      case 2:
         addr = s->inputs[which][reg];
         break;
      case 3:
         addr = s->factors[which][reg];
         break;
      case 4:
      case 5:
         addr = s->ram[LOWER(13, 1)][lo & (MB86235_RAM_WORDS - 1)];
         break;
      default:
         addr = read_memory(chip, LOWER(13, 1), s->ar[reg]);
         break;
   }
   if (LOWER(12, 1))                  /* from here */
   {
      chip->icount--;
      addr  = (LOWER(13, 3) ? addr : lo & PC_MASK) + s->pc;
   }
   return addr & PC_MASK;
}

static INLINE void branch(mb86235_state_t *s, UINT32 to)
{
   s->is_delayed = true;
   s->delayed_pc = to & PC_MASK;
}

static bool condition(mb86235_t *chip, unsigned code)
{
   static const UINT32 flags[25] =
   {
      FLAG_MN, FLAG_MZ, FLAG_MV, FLAG_MU, FLAG_ZD, FLAG_NR, FLAG_IL, FLAG_ZC, FLAG_AN, FLAG_AZ, FLAG_AV, FLAG_AU,
      FLAG_MD, FLAG_AD, 0, 0, FLAG_F0, FLAG_F1, FLAG_F2, 0,
      MB86235_INPUT_FULL, MB86235_INPUT_EMPTY, MB86235_OUTPUT_FULL, MB86235_OUTPUT_EMPTY, 0
   };

   if (code < 19)
      return (chip->state.st & flags[code]) != 0;
   if (code < 25 && code != 19)
      return (chip->ports->test_fifos(chip->ports->object) & flags[code]) != 0;
   fail(chip, "a condition that there is not", code);
   return false;
}

static INLINE void set_mode(mb86235_state_t *s, UINT32 mask, UINT32 bits)
{
   s->mod = (s->mod & ~mask) | (bits & 0xFFFF);
}

static ALWAYS_INLINE void control(mb86235_t *chip, const mb86235_op_t *op, UINT32 hi, UINT32 lo)
{
   mb86235_state_t *s       = &chip->state;
   const unsigned operation = LOWER(22, 5);
   const unsigned number    = LOWER(16, 6);
   const unsigned reg       = LOWER(6, 6);
   UINT32 count, data;

   switch (operation)
   {
      case 0x00:
         break;
      case 0x01:                      /* REP: the next instruction */
      case 0x02:                      /* SETL: of DBLP */
         count       = number == 0x3F ? s->ar[LOWER(13, 3)] : LOWER(0, 16);
         if (operation == 0x02)
         {
            s->loops = count;
            s->st   |= FLAG_LP;
         }
         else if (count > 1)
         {
            s->repeats = count;
            s->st   |= FLAG_RP;
         }
         break;
      case 0x03:
         chip->ports->clear_fifos(chip->ports->object, (number & 1) != 0, (number & 2) != 0);
         break;
      case 0x04:                      /* PUSH */
         data        = read_register(chip, reg);
         if (chip->stalled)
            return;
         s->sp       = (s->sp - 1) & (MB86235_RAM_WORDS - 1);
         s->ram[BUS_B][s->sp] = data;
         break;
      case 0x05:                      /* POP: once there are results */
         break;
      case 0x08:                      /* SETM, and parts of it */
         set_mode(s, 0xFFFF, lo);
         break;
      case 0x09:
         set_mode(s, 0x7000, lo);
         break;
      case 0x0A:
         set_mode(s, 0x0E00, lo);
         break;
      case 0x0B:
         set_mode(s, 0x0080, lo);
         break;
      case 0x0C:
         set_mode(s, 0x0010, lo);
         break;
      case 0x0D:
         set_mode(s, 0x0007, lo);
         break;
      case 0x10:                      /* if a condition is true, or if not */
      case 0x11:
         if (condition(chip, number) != (operation == 0x11))
            branch(s, target_of(chip, lo));
         chip->icount--;
         break;
      case 0x12:
         branch(s, target_of(chip, lo));
         chip->icount--;
         break;
      case 0x13:                      /* the loop */
         if (s->st & FLAG_LP)
            branch(s, s->pc + (lo & PC_MASK));
         if (--s->loops == 1)
            s->st   &= ~FLAG_LP;
         break;
      case 0x14:                      /* if a bit of an address is clear, or if it is set */
      case 0x15:
         if ((s->ar[LOWER(13, 3)] >> LOWER(16, 4) & 1) == (operation & 1))
            branch(s, s->pc + (lo & PC_MASK));
         chip->icount -= 2;
         break;
      case 0x18:                      /* the same with calls */
      case 0x19:
      case 0x1A:
         if (operation == 0x1A || condition(chip, number) != (operation == 0x19))
         {
            branch(s, target_of(chip, lo));
            s->callers[s->num_callers] = s->pc + 1;
            s->num_callers             = (s->num_callers + 1) & 3;
         }
         if (operation != 0x1A)
            chip->icount--;
         break;
      case 0x1B:
         s->num_callers = (s->num_callers - 1) & 3;
         branch(s, s->callers[s->num_callers]);
         break;
      default:
         fail(chip, "an operation that there is not", operation);
         return;
   }
   op->compute(chip, hi, lo);
   if (operation == 0x05)
   {
      write_register(chip, reg, s->ram[BUS_B][s->sp & (MB86235_RAM_WORDS - 1)]);
      s->sp          = (s->sp + 1) & (MB86235_RAM_WORDS - 1);
   }
}

/******************************************************************************
 Instructions
******************************************************************************/

static ALWAYS_INLINE void execute(mb86235_t *chip, const mb86235_op_t *op, UINT32 hi, UINT32 lo)
{
   switch (hi >> 29)
   {
      case 0:
         move_two_short(chip, op, hi, lo);
         break;
      case 1:
      case 5:
         move_one(chip, op, hi, lo);
         break;
      case 2:
      case 6:
         control(chip, op, hi, lo);
         break;
      case 4:
         move_two_long(chip, op, hi, lo);
         break;
      case 7:                      /* a number of 32 bits */
         write_place(chip, LOWER(19, 7), lo, LOWER(7, 12), hi << 5 | lo >> 27);
         break;
      default:
         fail(chip, "an instruction that there is not", hi);
         break;
   }
}

static void execute_any(mb86235_t *chip, const mb86235_op_t *op)
{
   execute(chip, op, op->hi, op->lo);
}

/* Again those that there are most of, by the bits that are known */
#define INSTRUCTIONS(X) \
   X(calculate,          0xE0000000, 0xC0000000, 0x07C00000, 0x00000000)     /* and nothing else */ \
   X(registers,          0xE0000060, 0xA0000000, 0x40000000, 0x00000000)     /* of one word: from a register to one, */ \
   X(load,               0xE0000060, 0xA0000020, 0x40000000, 0x00000000)     /* from memory, or a number, */ \
   X(store,              0xE0000060, 0xA0000000, 0x40000000, 0x40000000)     /* and to memory */ \
   X(both_registers,     0xE0000000, 0x00000000, 0x06000000, 0x00000000)     /* of two */ \
   X(both_store,         0xE0000000, 0x00000000, 0x06000000, 0x02000000) \
   X(both_load,          0xE0000000, 0x00000000, 0x06000000, 0x04000000)

#define INSTRUCTION_FUNCTION(name, hi_mask, hi_bits, lo_mask, lo_bits) \
static void execute_ ## name(mb86235_t *chip, const mb86235_op_t *op) \
{ \
   execute(chip, op, (op->hi & ~(UINT32)hi_mask) | hi_bits, (op->lo & ~(UINT32)lo_mask) | lo_bits); \
}
#define INSTRUCTION_ENTRY(name, hi_mask, hi_bits, lo_mask, lo_bits) { execute_ ## name, hi_mask, hi_bits, lo_mask, lo_bits },

INSTRUCTIONS(INSTRUCTION_FUNCTION)

/* For an instruction that is executed the first time, or after another one was in its place */
static void decode(mb86235_op_t *op, UINT32 hi, UINT32 lo)
{
   static const struct
   {
      void (*execute)(mb86235_t *chip, const mb86235_op_t *op);
      UINT32 hi_mask, hi_bits, lo_mask, lo_bits;
   } instructions[] = { INSTRUCTIONS(INSTRUCTION_ENTRY) };
   unsigned i;

   op->hi      = hi;
   op->lo      = lo;
   op->compute = find_compute(hi);
   op->execute = execute_any;
   for (i = 0; i < sizeof(instructions) / sizeof(instructions[0]); i++)
      if ((hi & instructions[i].hi_mask) == instructions[i].hi_bits && (lo & instructions[i].lo_mask) == instructions[i].lo_bits)
      {
         op->execute = instructions[i].execute;
         break;
      }
}

int mb86235_run(mb86235_t *chip, int cycles)
{
   mb86235_state_t *s = &chip->state;
   int ran;

   if (cycles <= 0)
      return 0;
   if (s->failed)
      return cycles;
   chip->icount       = cycles;
   chip->requested    = cycles;
   chip->ends         = false;
   while (chip->icount > 0 && !chip->ends)
   {
      const UINT32 pc         = s->pc;
      const UINT32 is_delayed = s->is_delayed;
      const UINT32 repeats    = s->repeats;
      const UINT32 st         = s->st;
      const UINT32 lo         = s->program[(pc & PC_MASK) * 2];
      const UINT32 hi         = s->program[(pc & PC_MASK) * 2 + 1];

      mb86235_op_t *op        = &chip->ops[pc & PC_MASK];

      if (op->hi != hi || op->lo != lo)
         decode(op, hi, lo);
      if (is_delayed)
      {
         s->pc         = s->delayed_pc;
         s->is_delayed = false;
      }
      else if (!(st & FLAG_RP))
         s->pc         = pc + 1;
      else if (--s->repeats == 1)
         s->st        &= ~FLAG_RP;

      chip->at         = pc & PC_MASK;
      chip->stalled    = false;
      op->execute(chip, op);
      chip->icount--;
      if (chip->stalled)
      {
         /* As if it had not begun */
         s->pc         = pc;
         s->is_delayed = is_delayed;
         s->repeats    = repeats;
         s->st         = st;
         break;
      }
   }
   ran             = s->failed && chip->icount > 0 ? cycles : cycles - chip->icount;
   chip->icount    = 0;
   chip->requested = 0;
   return ran;
}

/******************************************************************************
 The chip
******************************************************************************/

void mb86235_init(mb86235_t *chip, const mb86235_ports_t *ports)
{
   unsigned i;

   memset(chip, 0, sizeof(*chip));
   chip->ports = ports;
   for (i = 0; i < MB86235_PROGRAM_WORDS / 2; i++)
      decode(&chip->ops[i], 0, 0);
}

void mb86235_save_state(const mb86235_t *chip, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, &chip->state, sizeof(chip->state));
}

void mb86235_load_state(mb86235_t *chip, blockfile_t *file, const char *name)
{
   mb86235_state_t *s = &chip->state;

   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load MB86235 state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, s, sizeof(*s));
   s->num_callers  &= 3;
   if (s->param_read >= NUM_PARAMS)
      s->param_read  = 0;
   if (s->param_write >= NUM_PARAMS)
      s->param_write = 0;
}
