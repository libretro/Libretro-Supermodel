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
 * SHARC.c
 *
 * Analog Devices ADSP-21062: see SHARC.h.
 */

#include <string.h>

#include <retro_inline.h>

#include "SHARC.h"
#include "CPU/AlwaysInline.h"
#include "OSD/Logger.h"

/* ASTAT */
#define AZ              0x00000001u   /* ALU: zero, overflow, negative, carry, sign, invalid */
#define AV              0x00000002u
#define AN              0x00000004u
#define AC              0x00000008u
#define AS              0x00000010u
#define AI              0x00000020u
#define MN              0x00000040u   /* multiplier: negative, overflow, underflow, invalid */
#define MV              0x00000080u
#define MU              0x00000100u
#define MI              0x00000200u
#define AF              0x00000400u   /* the last ALU operation was one with floats */
#define SV              0x00000800u   /* shifter: overflow, zero, sign */
#define SZ              0x00001000u
#define SS              0x00002000u
#define BTF             0x00040000u   /* bit test */
#define FLAG_SHIFT      19            /* the four pins */
#define FLAG_MASK       (15u << FLAG_SHIFT)
#define ALU_FLAGS       (AZ | AV | AN | AC | AS | AI | AF)
#define MUL_FLAGS       (MN | MV | MU | MI)
#define SHIFT_FLAGS     (SV | SZ | SS)

/* STKY */
#define AUS             0x00000001u   /* ALU: underflow, overflow, of integers, invalid */
#define AVS             0x00000002u
#define AOS             0x00000004u
#define AIS             0x00000020u
#define MVS             0x00000080u
#define MUS             0x00000100u
#define MIS             0x00000200u
#define PCFL            0x00200000u   /* stacks: PC full and empty, status empty, loops empty */
#define PCEM            0x00400000u
#define SSEM            0x01000000u
#define LSEM            0x04000000u
#define STACK_FLAGS     0x07E00000u

/* MODE1 */
#define MODE1_UNUSED    0x00000007u   /* bit reversal, the alternate multiplier registers */
#define MODE1_DAGS      0x00000078u
#define MODE1_R8_15     0x00000080u
#define MODE1_R0_7      0x00000400u
#define MODE1_IRPTEN    0x00001000u
#define MODE1_ALUSAT    0x00002000u
#define MODE1_SSE       0x00004000u
#define MODE1_TRUNCATE  0x00008000u

#define MODE2_FLAG_OUT  15            /* and the next three bits */

#define EMPTY_LOOP      0xFFFFFFFFu
#define PC_BASE         0x20000
#define ADDR_MASK       0xFFFFFF

#define UREG_MODE1      0x7B
#define UREG_ASTAT      0x7C
#define UREG_PX         0xDB          /* 48 bits if it is with program memory */

#define NAN_BITS        0xFFFFFFFFu
#define INF_BITS        0x7F800000u
#define MAX_BITS        0x7F7FFFFFu
#define SIGN_BIT        0x80000000u

/* DAGs */
#define DM              0
#define PM              1

/* Kinds of instructions */
enum
{
   OP_NOP = 0,
   OP_COMPUTE,
   OP_SHIFT,
   OP_COMPUTE_MODIFY,
   OP_MOVE_DIRECT,
   OP_BIT_SYSTEM,
   OP_MODIFY,
   OP_LOAD_UREG,
   OP_DUAL_MOVE,
   OP_MOVE_UREG,                      /* memory and a register, */
   OP_MOVE_NEAR,                      /* and with an offset of 6 bits */
   OP_UREG_TO_UREG,
   OP_SHIFT_MOVE,
   OP_STORE_IMMEDIATE,
   OP_MOVE_INDIRECT,
   /* These have to do with what is executed next */
   OP_JUMP,                           /* or call: to an address, */
   OP_JUMP_RELATIVE,
   OP_JUMP_INDIRECT,                  /* I + M, or nearby, with a calculation */
   OP_JUMP_NEAR,
   OP_JUMP_OR_MOVE,
   OP_RTS,
   OP_RTI,
   OP_DO_COUNT,
   OP_DO_COUNT_UREG,
   OP_DO_UNTIL,
   OP_STACKS,
   OP_IDLE,
   OP_UNKNOWN
};

#define SIGN_EXTEND(value, bits) ((UINT32)((INT32)((UINT32)(value) << (32 - (bits))) >> (32 - (bits))))

static void fail(sharc_t *sharc, const char *what, UINT32 value)
{
   if (!sharc->state.failed)
      ErrorLog("SHARC: stopped at %05X: %s (%08X).", sharc->state.pc, what, value);
   sharc->state.failed = true;
   sharc->icount       = 0;
}

/******************************************************************************
 Floats

 In integers: programs have them rounded towards zero, and all machines have to
 calculate the same. There are no denormals, they are zero.
******************************************************************************/

#define IS_ZERO(bits)   (!((bits) & INF_BITS))
#define IS_NAN(bits)    (((bits) & ~SIGN_BIT) > INF_BITS)
#define IS_INF(bits)    (((bits) & ~SIGN_BIT) == INF_BITS)

/* What a result was */
#define WAS_OVERFLOW    1
#define WAS_UNDERFLOW   2
#define WAS_INVALID     4

/* A float of @mantissa * 2 ^ (@exponent - 127 - 62), where the upper bit that is set is 62
 * or 61. The lowest is also set if something is left below it. */
static INLINE UINT32 make_float(UINT32 sign, int exponent, UINT64 mantissa, bool truncate, unsigned *was)
{
   UINT32 bits;

   if (!(mantissa >> 62))
   {
      mantissa <<= 1;
      exponent--;
   }
   bits         = (UINT32)(mantissa >> 39);
   if (!truncate)
   {
      const UINT64 rest = mantissa & (((UINT64)1 << 39) - 1);
      const UINT64 half = (UINT64)1 << 38;

      if (rest > half || (rest == half && (bits & 1)))
         bits++;
   }
   if (exponent + (int)(bits >> 24) <= 0)
   {
      *was |= WAS_UNDERFLOW;
      return sign;
   }
   /* A carry goes to the exponent */
   bits        += (UINT32)(exponent - 1) << 23;
   if (exponent >= 255 || bits >= INF_BITS)
   {
      *was |= WAS_OVERFLOW;
      return sign | (truncate ? MAX_BITS : INF_BITS);
   }
   return sign | bits;
}

/* (@a + @b) * 2 ^ @scale */
static UINT32 add_floats(UINT32 a, UINT32 b, int scale, bool truncate, unsigned *was)
{
   int exponent, distance;
   UINT64 sum, other;
   UINT32 sign;

   if (((a & ~SIGN_BIT) >= INF_BITS) || ((b & ~SIGN_BIT) >= INF_BITS))
   {
      if (IS_NAN(a) || IS_NAN(b) || (IS_INF(a) && IS_INF(b) && a != b))
      {
         *was |= WAS_INVALID;
         return NAN_BITS;
      }
      *was |= WAS_OVERFLOW;
      return IS_INF(a) ? a : b;
   }
   if ((a & ~SIGN_BIT) < (b & ~SIGN_BIT))
   {
      const UINT32 c = a;
      a = b;
      b = c;
   }
   sign     = a & SIGN_BIT;
   exponent = (int)(a >> 23) & 255;
   if (!exponent)
      return a & b & SIGN_BIT;
   distance = exponent - ((int)(b >> 23) & 255);
   sum      = (UINT64)((a & 0x7FFFFF) | 0x800000) << 38;
   if (!IS_ZERO(b))
   {
      other = (UINT64)((b & 0x7FFFFF) | 0x800000) << 38;
      if (distance > 40)
         other = 1;
      else if (distance)
         other = (other >> distance) | ((other & (((UINT64)1 << distance) - 1)) != 0);
      sum   = (a ^ b) & SIGN_BIT ? sum - other : sum + other;
      if (!sum)
         return 0;
      if (!(sum >> 61))
      {
         /* Most of it is gone */
         if (!(sum >> 31))
         {
            sum     <<= 30;
            exponent -= 30;
         }
         while (!(sum >> 53))
         {
            sum     <<= 8;
            exponent -= 8;
         }
         while (!(sum >> 61))
         {
            sum     <<= 1;
            exponent--;
         }
      }
   }
   return make_float(sign, exponent + 1 + scale, sum, truncate, was);
}

static INLINE UINT32 multiply_floats(UINT32 a, UINT32 b, bool truncate, unsigned *was)
{
   const UINT32 sign = (a ^ b) & SIGN_BIT;
   const int ea      = (int)(a >> 23) & 255;
   const int eb      = (int)(b >> 23) & 255;

   if (ea == 255 || eb == 255)
   {
      if (IS_NAN(a) || IS_NAN(b) || !ea || !eb)
      {
         *was |= WAS_INVALID;
         return NAN_BITS;
      }
      *was |= WAS_OVERFLOW;
      return sign | INF_BITS;
   }
   if (!ea || !eb)
      return sign;
   return make_float(sign, ea + eb - 126, (UINT64)((a & 0x7FFFFF) | 0x800000) * (((b & 0x7FFFFF) | 0x800000) << 7) << 8,
         truncate, was);
}

/* Of a number that is not 0 */
static INLINE unsigned leading_zeros(UINT64 value)
{
#if defined(__GNUC__)
   return (unsigned)__builtin_clzll(value);
#else
   unsigned count = 0;
   unsigned step;

   for (step = 32; step; step >>= 1)
      if (!(value >> (64 - step)))
      {
         value <<= step;
         count  += step;
      }
   return count;
#endif
}

/* The same for the usual numbers: 0 if it is not one of those, or the result might not be. @exponent is
 * that of the upper bit of @mantissa. */
static INLINE UINT32 make_usual_float(UINT32 sign, int exponent, UINT64 mantissa, bool truncate)
{
   UINT32 bits = (UINT32)(mantissa >> 40);

   if ((unsigned)(exponent - 1) >= 253)
      return 0;
   if (!truncate)
   {
      const UINT64 rest = mantissa & (((UINT64)1 << 40) - 1);
      const UINT64 half = (UINT64)1 << 39;

      bits += rest > half || (rest == half && (bits & 1));
   }
   return sign | (((UINT32)(exponent - 1) << 23) + bits);
}

#define IS_USUAL(bits) (((bits) >> 23 & 255) - 1u < 254u)

static INLINE UINT32 add_usual_floats(UINT32 a, UINT32 b, int scale, bool truncate)
{
   const bool swapped     = (a & ~SIGN_BIT) < (b & ~SIGN_BIT);
   const UINT32 larger    = swapped ? b : a;
   const UINT32 smaller   = swapped ? a : b;
   const UINT64 subtracts = (UINT64)0 - ((a ^ b) >> 31);
   const int exponent     = (int)(larger >> 23) & 255;
   int distance           = exponent - ((int)(smaller >> 23) & 255);
   const UINT64 other     = (UINT64)((smaller & 0x7FFFFF) | 0x800000) << 38;
   UINT64 sum;
   unsigned zeros;

   if (!IS_USUAL(a) || !IS_USUAL(b))
      return 0;
   /* The lowest bit is set for what is shifted out. From that far on it is all the same. */
   distance = distance > 40 ? 40 : distance;
   sum      = (other >> distance) | ((other & (((UINT64)1 << distance) - 1)) != 0);
   sum      = ((UINT64)((larger & 0x7FFFFF) | 0x800000) << 38) + ((sum ^ subtracts) - subtracts);
   if (!sum)
      return 0;
   zeros    = leading_zeros(sum);
   return make_usual_float(larger & SIGN_BIT, exponent + 2 - (int)zeros + scale, sum << zeros, truncate);
}

static INLINE UINT32 multiply_usual_floats(UINT32 a, UINT32 b, bool truncate)
{
   const UINT64 product = (UINT64)((a & 0x7FFFFF) | 0x800000) * ((b & 0x7FFFFF) | 0x800000);
   const unsigned upper = (unsigned)(product >> 47);

   if (!IS_USUAL(a) || !IS_USUAL(b))
      return 0;
   return make_usual_float((a ^ b) & SIGN_BIT, ((int)(a >> 23) & 255) + ((int)(b >> 23) & 255) - 127 + (int)upper,
         product << (17 - upper), truncate);
}

/* In the order of the numbers, for those that are not NaN */
static INLINE INT32 float_order(UINT32 bits)
{
   if (IS_ZERO(bits))
      return 0;
   return bits & SIGN_BIT ? -(INT32)(bits & ~SIGN_BIT) : (INT32)bits;
}

/* @bits * 2 ^ @power */
static UINT32 scale_float(UINT32 bits, INT32 power, bool truncate, unsigned *was)
{
   const UINT32 sign  = bits & SIGN_BIT;
   const INT64 result = (INT64)((bits >> 23) & 255) + power;

   if (IS_ZERO(bits))
      return sign;
   if (IS_INF(bits))
      *was |= WAS_OVERFLOW;
   if (IS_INF(bits) || IS_NAN(bits))
      return bits;
   if (result >= 255)
   {
      *was |= WAS_OVERFLOW;
      return sign | (truncate ? MAX_BITS : INF_BITS);
   }
   if (result <= 0)
   {
      *was |= WAS_UNDERFLOW;
      return sign;
   }
   return sign | (UINT32)result << 23 | (bits & 0x7FFFFF);
}

static UINT32 int_to_float(UINT32 value, bool truncate)
{
   const UINT32 sign = value & SIGN_BIT;
   int exponent      = 127 + 31;
   unsigned was      = 0;

   if (!value)
      return 0;
   if (sign)
      value = 0u - value;
   if (!(value >> 16))
   {
      value   <<= 16;
      exponent -= 16;
   }
   while (!(value >> 31))
   {
      value   <<= 1;
      exponent--;
   }
   return make_float(sign, exponent, (UINT64)value << 31, truncate, &was);
}

/* Towards minus infinity if results are truncated, as the chip has it, otherwise to the nearest */
static UINT32 float_to_int(UINT32 bits, bool truncate, bool saturate, unsigned *was)
{
   const bool minus   = (bits & SIGN_BIT) != 0;
   const int exponent = (int)((bits >> 23) & 255) - 127;
   const UINT32 mantissa = (bits & 0x7FFFFF) | 0x800000;
   UINT32 value;

   if (IS_NAN(bits))
   {
      *was |= WAS_INVALID;
      return 0xFFFFFFFFu;
   }
   if (exponent >= 31 && bits != 0xCF000000)
   {
      *was |= WAS_OVERFLOW;
      return !saturate ? 0xFFFFFFFFu : minus ? 0x80000000u : 0x7FFFFFFFu;
   }
   if (IS_ZERO(bits))
      return 0;
   if (exponent >= 23)
      value = mantissa << (exponent - 23);
   else if (exponent < -1)
      value = truncate && minus;
   else
   {
      const int shift   = 23 - exponent;
      const UINT32 rest = mantissa & ((1u << shift) - 1);
      const UINT32 half = 1u << (shift - 1);

      value = mantissa >> shift;
      if (truncate ? minus && rest : rest > half || (rest == half && (value & 1)))
         value++;
   }
   return minus ? 0u - value : value;
}

/* The mantissas that the chip starts 1 / x with, by the upper bits of that of x */
static const UINT8 reciprocals[128] =
{
   0x7F, 0x7E, 0x7C, 0x7A, 0x78, 0x76, 0x74, 0x72, 0x70, 0x6F, 0x6D, 0x6B, 0x6A, 0x68, 0x66, 0x65,
   0x63, 0x61, 0x60, 0x5E, 0x5D, 0x5B, 0x5A, 0x59, 0x57, 0x56, 0x54, 0x53, 0x52, 0x50, 0x4F, 0x4E,
   0x4C, 0x4B, 0x4A, 0x49, 0x47, 0x46, 0x45, 0x44, 0x43, 0x41, 0x40, 0x3F, 0x3E, 0x3D, 0x3C, 0x3B,
   0x3A, 0x39, 0x38, 0x37, 0x36, 0x35, 0x34, 0x33, 0x32, 0x31, 0x30, 0x2F, 0x2E, 0x2D, 0x2C, 0x2B,
   0x2A, 0x29, 0x28, 0x28, 0x27, 0x26, 0x25, 0x24, 0x23, 0x23, 0x22, 0x21, 0x20, 0x1F, 0x1F, 0x1E,
   0x1D, 0x1C, 0x1C, 0x1B, 0x1A, 0x19, 0x19, 0x18, 0x17, 0x17, 0x16, 0x15, 0x14, 0x14, 0x13, 0x12,
   0x12, 0x11, 0x10, 0x10, 0x0F, 0x0F, 0x0E, 0x0D, 0x0D, 0x0C, 0x0C, 0x0B, 0x0A, 0x0A, 0x09, 0x09,
   0x08, 0x07, 0x07, 0x06, 0x06, 0x05, 0x05, 0x04, 0x04, 0x03, 0x03, 0x02, 0x02, 0x01, 0x01, 0x00
};

/* and 1 / sqrt(x): by the lowest bit of its exponent as well */
static const UINT8 reciprocal_roots[128] =
{
   0x35, 0x33, 0x32, 0x30, 0x2F, 0x2E, 0x2D, 0x2B, 0x2A, 0x29, 0x28, 0x27, 0x26, 0x25, 0x23, 0x22,
   0x21, 0x20, 0x1F, 0x1E, 0x1E, 0x1D, 0x1C, 0x1B, 0x1A, 0x19, 0x18, 0x17, 0x16, 0x16, 0x15, 0x14,
   0x13, 0x13, 0x12, 0x11, 0x10, 0x10, 0x0F, 0x0E, 0x0E, 0x0D, 0x0C, 0x0B, 0x0B, 0x0A, 0x0A, 0x09,
   0x08, 0x08, 0x07, 0x07, 0x06, 0x05, 0x05, 0x04, 0x04, 0x03, 0x03, 0x02, 0x02, 0x01, 0x01, 0x00,
   0x7F, 0x7E, 0x7C, 0x7A, 0x78, 0x76, 0x74, 0x73, 0x71, 0x6F, 0x6E, 0x6C, 0x6A, 0x69, 0x67, 0x66,
   0x64, 0x63, 0x62, 0x60, 0x5F, 0x5E, 0x5C, 0x5B, 0x5A, 0x59, 0x57, 0x56, 0x55, 0x54, 0x53, 0x52,
   0x51, 0x4F, 0x4E, 0x4D, 0x4C, 0x4B, 0x4A, 0x49, 0x48, 0x47, 0x46, 0x45, 0x45, 0x44, 0x43, 0x42,
   0x41, 0x40, 0x3F, 0x3E, 0x3E, 0x3D, 0x3C, 0x3B, 0x3A, 0x3A, 0x39, 0x38, 0x37, 0x37, 0x36, 0x35
};

/* That of 1 is the only one with more bits */
#define SEED(table, index) ((UINT32)(table)[index] << 16 | ((table)[index] == 0x7F ? 0x8000 : 0))

/******************************************************************************
 Memory

 A block has columns of 4 K words. Instructions take one and a half, and lie
 across them in turn.
******************************************************************************/

/* Where the upper 32 bits of an instruction are, and the word with the rest */
#define UPPER_WORD(offset) (((offset) & 0xFFF) + ((offset) >> 13) * 0x3000 + ((offset) & 0x1000 ? 0x2000 : 0))
#define LOWER_WORD(offset) (((offset) & 0xFFF) + ((offset) >> 13) * 0x3000 + 0x1000)

#define PM_WORDS           0x5000     /* in each block */
#define IS_PM(addr)        (((addr) & ~0x1FFFFu) == 0x20000 && ((addr) & 0x7FFF) < PM_WORDS)
#define BLOCK(addr)        ((addr) & 0x18000 ? 1 : 0)

static void start_dma(sharc_t *sharc, int channel);

static UINT32 read_register(sharc_t *sharc, UINT32 reg)
{
   const sharc_state_t *s = &sharc->state;

   if (reg == 0x37)
      return s->dma_busy;
   if (reg >= 0x08 && reg < 0x10)
      return s->messages[reg & 7];
   if (reg)
      DebugLog("SHARC: %05X reads the I/O register %02X.", s->pc, reg);
   return 0;
}

static void write_register(sharc_t *sharc, UINT32 reg, UINT32 data)
{
   sharc_state_t *s = &sharc->state;

   switch (reg)
   {
      case 0x00:
         s->syscon                = data;
         break;
      case 0x04:
         sharc_write_host_dma(sharc, s->host_shift, data);
         s->host_shift            = s->host_shift == 2 ? 0 : s->host_shift + 1;
         break;
      case 0x08:
      case 0x09:
      case 0x0A:
      case 0x0B:
      case 0x0C:
      case 0x0D:
      case 0x0E:
      case 0x0F:
         s->messages[reg & 7]     = data;
         break;
      case 0x1C:
      case 0x1D:
         s->dma[reg & 1].control  = data;
         if (data & 1)
         {
            s->dma_starting       = reg & 1;
            s->dma_delay          = reg & 1 ? 30 : 1;
         }
         break;
      default:
         if (reg >= 0x40 && reg < 0x50)
            (&s->dma[(reg >> 3) & 1].int_index)[reg & 7] = data;
         else if (reg != 0x02 && reg != 0x14 && reg != 0x17 && reg != 0x20)
            DebugLog("SHARC: %05X writes %08X to the I/O register %02X.", s->pc, data, reg);
         break;
   }
}

static UINT32 read_other_dm(sharc_t *sharc, UINT32 addr)
{
   if (addr >= 0x80000)
      return sharc->ports->read(sharc->ports->object, addr);
   if (addr >= 0x40000)
   {
      const UINT32 half = sharc->state.ram[addr & 0x30000 ? 1 : 0][(addr >> 1) & 0x7FFF] >> ((addr & 1) * 16);

      return sharc->state.sign_extend ? SIGN_EXTEND(half, 16) : half & 0xFFFF;
   }
   return addr < 0x100 ? read_register(sharc, addr) : 0;
}

static INLINE UINT32 read_dm(sharc_t *sharc, UINT32 addr)
{
   if ((addr & ~0x1FFFFu) == 0x20000)
      return sharc->state.ram[BLOCK(addr)][addr & 0x7FFF];
   return read_other_dm(sharc, addr);
}

static void write_other_dm(sharc_t *sharc, UINT32 addr, UINT32 data)
{
   if (addr >= 0x80000)
      sharc->ports->write(sharc->ports->object, addr, data);
   else if (addr >= 0x40000)
   {
      UINT32 *word         = &sharc->state.ram[addr & 0x30000 ? 1 : 0][(addr >> 1) & 0x7FFF];
      const unsigned shift = (addr & 1) * 16;

      *word                = (*word & ~(0xFFFFu << shift)) | (data & 0xFFFF) << shift;
   }
   else if (addr < 0x100)
      write_register(sharc, addr, data);
}

static INLINE void write_dm(sharc_t *sharc, UINT32 addr, UINT32 data)
{
   if ((addr & ~0x1FFFFu) == 0x20000)
      sharc->state.ram[BLOCK(addr)][addr & 0x7FFF] = data;
   else
      write_other_dm(sharc, addr, data);
}

/* 32 bits are the upper ones of an instruction. Nothing is connected to the program bus outside. */
static INLINE UINT32 read_pm(const sharc_t *sharc, UINT32 addr)
{
   const UINT32 offset = addr & 0x7FFF;

   addr               &= ADDR_MASK;
   return IS_PM(addr) ? sharc->state.ram[BLOCK(addr)][UPPER_WORD(offset)] : 0;
}

static INLINE void write_pm(sharc_t *sharc, UINT32 addr, UINT32 data)
{
   const UINT32 offset = addr & 0x7FFF;

   addr               &= ADDR_MASK;
   if (IS_PM(addr))
      sharc->state.ram[BLOCK(addr)][UPPER_WORD(offset)] = data;
}

/* 16 bits: the rest of it */
static INLINE UINT32 read_pm_low(const sharc_t *sharc, UINT32 addr)
{
   const UINT32 offset = addr & 0x7FFF;

   addr               &= ADDR_MASK;
   return IS_PM(addr) ? (sharc->state.ram[BLOCK(addr)][LOWER_WORD(offset)] >> (offset & 0x1000 ? 0 : 16)) & 0xFFFF : 0;
}

static void write_pm_low(sharc_t *sharc, UINT32 addr, UINT32 data)
{
   const UINT32 offset = addr & 0x7FFF;

   addr               &= ADDR_MASK;
   if (IS_PM(addr))
   {
      UINT32 *word         = &sharc->state.ram[BLOCK(addr)][LOWER_WORD(offset)];
      const unsigned shift = offset & 0x1000 ? 0 : 16;

      *word                = (*word & ~(0xFFFFu << shift)) | (data & 0xFFFF) << shift;
   }
}

static INLINE UINT32 read_memory(sharc_t *sharc, int bus, UINT32 addr)
{
   return bus == PM ? read_pm(sharc, addr) : read_dm(sharc, addr);
}

static INLINE void write_memory(sharc_t *sharc, int bus, UINT32 addr, UINT32 data)
{
   if (bus == PM)
      write_pm(sharc, addr, data);
   else
      write_dm(sharc, addr, data);
}

/* Adds to an index, within its circular buffer if it has one */
static INLINE void modify_index(sharc_dag_t *dag, unsigned index, UINT32 by)
{
   UINT32 value = dag->i[index] + by;

   if (dag->l[index])
   {
      if (value >= dag->b[index] + dag->l[index])
         value -= dag->l[index];
      else if (value < dag->b[index])
         value += dag->l[index];
   }
   dag->i[index] = value;
}

/******************************************************************************
 DMA between the memories, of channels 6 and 7
******************************************************************************/

#define PACK_NONE     0
#define PACK_16_TO_32 1
#define PACK_8_TO_48  4

#define DMA_IRQ(channel) (1u << (16 + (channel)))

static void begin_transfer(sharc_t *sharc, int channel, UINT32 int_index, UINT32 int_modifier, UINT32 int_count,
      UINT32 ext_index, UINT32 ext_modifier, UINT32 ext_count, UINT32 next, UINT32 packing, bool chained)
{
   sharc_dma_t *dma    = &sharc->state.dma[channel];
   const bool out      = dma->to_external != 0;

   dma->from           = out ? int_index : ext_index;
   dma->from_modifier  = out ? int_modifier : ext_modifier;
   dma->count          = (INT32)(out ? int_count : ext_count);
   dma->to             = out ? ext_index : int_index;
   dma->to_modifier    = out ? ext_modifier : int_modifier;
   dma->next           = next;
   dma->packing        = packing;
   dma->chained        = chained;
   sharc->state.dma_busy |= 0x40u << channel;
}

/* What is to be transferred is in memory */
static void begin_chained(sharc_t *sharc, int channel, UINT32 pointer)
{
   const UINT32 at = 0x20000 + (pointer & 0x1FFFF);

   begin_transfer(sharc, channel, read_dm(sharc, at), read_dm(sharc, at - 1), read_dm(sharc, at - 2),
         read_dm(sharc, at - 5), read_dm(sharc, at - 6), read_dm(sharc, at - 7), read_dm(sharc, at - 3), PACK_NONE, true);
}

static void start_dma(sharc_t *sharc, int channel)
{
   sharc_dma_t *dma     = &sharc->state.dma[channel];
   const UINT32 control = dma->control;

   if (sharc->state.dma_busy & (0x40u << channel))
   {
      fail(sharc, "a DMA channel is started that is running", control);
      return;
   }
   if (control & 0xC00)
   {
      fail(sharc, "handshakes and single words of the DMA are not emulated", control);
      return;
   }
   dma->to_external     = (control >> 2) & 1;
   if (control & 2)
      begin_chained(sharc, channel, dma->chain);
   else
      begin_transfer(sharc, channel, (dma->int_index & 0x1FFFF) | 0x20000, dma->int_modifier, dma->int_count,
            dma->ext_index, dma->ext_modifier, dma->ext_count, 0, control & 0x20 ? PACK_8_TO_48 : (control >> 6) & 3, false);
}

/* A word */
static void run_dma(sharc_t *sharc, int channel)
{
   sharc_state_t *s = &sharc->state;
   sharc_dma_t *dma = &s->dma[channel];
   UINT32 words     = 1;

   switch (dma->packing)
   {
      case PACK_NONE:
         write_dm(sharc, dma->to, read_dm(sharc, dma->from));
         break;
      case PACK_16_TO_32:
      {
         const UINT32 upper = read_dm(sharc, dma->from) << 16;

         words              = 2;
         write_dm(sharc, dma->to, upper | (read_dm(sharc, dma->from + 1) & 0xFFFF));
         break;
      }
      case PACK_8_TO_48:
      {
         UINT32 bytes[6];

         for (words = 0; words < 6; words++)
            bytes[words]    = read_dm(sharc, dma->from + words) & 0xFF;
         write_pm_low(sharc, dma->to, bytes[0] | bytes[1] << 8);
         write_pm(sharc, dma->to, bytes[2] | bytes[3] << 8 | bytes[4] << 16 | bytes[5] << 24);
         break;
      }
      default:
         fail(sharc, "words are packed in a way that is not emulated", dma->control);
         return;
   }
   dma->from  += dma->from_modifier * words;
   dma->to    += dma->to_modifier;
   dma->count -= (INT32)words;
   if (dma->count > 0)
      return;
   s->dma_busy &= ~(0x40u << channel);
   if (!dma->chained || (dma->next & 0x20000))
   {
      s->irptl |= DMA_IRQ(channel);
      if (s->imask & DMA_IRQ(channel))
         s->irqs |= DMA_IRQ(channel);
   }
   if (dma->next & 0x1FFFF)
      begin_chained(sharc, channel, dma->next);
}

static void run_dmas(sharc_t *sharc)
{
   if (sharc->state.dma_busy & 0x40)
      run_dma(sharc, 0);
   if (sharc->state.dma_busy & 0x80)
      run_dma(sharc, 1);
}

static void count_dma_delay(sharc_t *sharc, UINT32 cycles)
{
   sharc_state_t *s = &sharc->state;

   if (!s->dma_delay)
      return;
   s->dma_delay     = s->dma_delay > cycles ? s->dma_delay - cycles : 0;
   if (!s->dma_delay)
      start_dma(sharc, (int)s->dma_starting);
}

/******************************************************************************
 Stacks
******************************************************************************/

static INLINE void go_to(sharc_state_t *s, UINT32 addr)
{
   s->pc     = addr;
   s->daddr  = addr;
   s->faddr  = addr + 1;
   s->nfaddr = addr + 2;
}

/* The two instructions after this one are executed before that */
static INLINE void go_to_delayed(sharc_state_t *s, UINT32 addr)
{
   s->nfaddr         = addr;
   s->delay_slots[0] = s->pc;
   s->delay_slots[1] = s->daddr;
}

static void push_pc(sharc_t *sharc, UINT32 pc)
{
   sharc_state_t *s = &sharc->state;

   if (s->pcstkp >= 30)
   {
      fail(sharc, "the PC stack is full", s->pcstkp);
      return;
   }
   if (s->pcstkp)
      s->pc_stack[s->pcstkp - 1] = s->pcstk;
   s->pcstkp++;
   s->pcstk  = pc;
   s->stky  &= ~PCEM;
   if (s->pcstkp == 30)
      s->stky |= PCFL;
}

static UINT32 pop_pc(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;
   const UINT32 pc  = s->pcstk;

   if (!s->pcstkp)
   {
      fail(sharc, "the PC stack is empty", 0);
      return pc;
   }
   s->pc_stack[--s->pcstkp] = pc;
   s->stky                 &= ~PCFL;
   if (s->pcstkp)
      s->pcstk              = s->pc_stack[s->pcstkp - 1];
   else
   {
      s->pcstk              = ADDR_MASK;
      s->stky              |= PCEM;
   }
   return pc;
}

static void set_pc_stack_pointer(sharc_t *sharc, UINT32 pointer)
{
   sharc_state_t *s    = &sharc->state;
   const UINT32 before = s->pcstkp;

   if (pointer > 30)
   {
      fail(sharc, "the PC stack is full", pointer);
      return;
   }
   if (before)
      s->pc_stack[before - 1] = s->pcstk;
   s->pcstkp = pointer;
   s->pcstk  = pointer ? s->pc_stack[pointer - 1] : ADDR_MASK;
   s->stky  &= ~(PCEM | PCFL);
   if (!pointer)
      s->stky |= PCEM;
   if (pointer == 30)
      s->stky |= PCFL;
}

/* The counter that is set for the next loop is above the top of the stack */
static void push_loop(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;

   if (s->lstkp >= 6)
   {
      fail(sharc, "the loop stack is full", s->lstkp);
      return;
   }
   if (s->lstkp)
   {
      s->loop_counts[s->lstkp - 1] = s->curlcntr;
      s->loop_addrs[s->lstkp - 1]  = s->laddr;
   }
   s->curlcntr = s->lcntr;
   s->laddr    = s->loop_addrs[s->lstkp++];
   s->lcntr    = s->lstkp < 6 ? s->loop_counts[s->lstkp] : EMPTY_LOOP;
   s->stky    &= ~LSEM;
}

static void pop_loop(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;

   if (!s->lstkp)
   {
      fail(sharc, "the loop stack is empty", 0);
      return;
   }
   s->lcntr                  = s->curlcntr;
   s->loop_addrs[--s->lstkp] = s->laddr;
   if (s->lstkp)
   {
      s->curlcntr            = s->loop_counts[s->lstkp - 1];
      s->laddr               = s->loop_addrs[s->lstkp - 1];
   }
   else
   {
      s->curlcntr            = EMPTY_LOOP;
      s->laddr               = EMPTY_LOOP;
      s->stky               |= LSEM;
   }
}

/******************************************************************************
 Registers
******************************************************************************/

static void swap_words(UINT32 *a, UINT32 *b, unsigned count)
{
   while (count--)
   {
      const UINT32 word = *a;

      *a++ = *b;
      *b++ = word;
   }
}

/* What MODE1 selects, a while after it was written */
static void apply_mode1(sharc_t *sharc)
{
   sharc_state_t *s     = &sharc->state;
   const UINT32 changed = s->mode1_new ^ s->mode1_old;
   int i;

   s->mode1_delay       = 0;
   s->mode1             = s->mode1_new;
   if (changed & MODE1_UNUSED)
      fail(sharc, "a mode that is not emulated", s->mode1);
   /* I4-I7, I0-I3, I12-I15 and I8-I11 with what belongs to them */
   for (i = 0; changed & MODE1_DAGS && i < 4; i++)
      if (changed & (8u << i))
      {
         sharc_dag_t *dag    = &s->dag[i >> 1];
         sharc_dag_t *other  = &s->other_dag[i >> 1];
         const int first     = i & 1 ? 0 : 4;

         swap_words(&dag->i[first], &other->i[first], 4);
         swap_words(&dag->m[first], &other->m[first], 4);
         swap_words(&dag->b[first], &other->b[first], 4);
         swap_words(&dag->l[first], &other->l[first], 4);
      }
   if (changed & MODE1_R8_15)
      swap_words(&s->r[8], &s->other_r[8], 8);
   if (changed & MODE1_R0_7)
      swap_words(&s->r[0], &s->other_r[0], 8);
   s->sign_extend       = (s->mode1 & MODE1_SSE) != 0;
}

static void check_irqs(sharc_t *sharc);

static UINT32 read_ureg(sharc_t *sharc, unsigned reg)
{
   sharc_state_t *s       = &sharc->state;
   const sharc_dag_t *dag = &s->dag[(reg >> 3) & 1];

   switch (reg >> 4)
   {
      case 0x0:
         return s->r[reg & 15];
      case 0x1:
         return dag->i[reg & 7];
      case 0x2:
         return reg & 8 ? SIGN_EXTEND(dag->m[reg & 7], 24) : dag->m[reg & 7];
      case 0x3:
         return dag->l[reg & 7];
      case 0x4:
         return dag->b[reg & 7];
      default:
         break;
   }
   switch (reg)
   {
      case 0x64:
         return s->pcstk;
      case 0x65:
         return s->pcstkp;
      case 0x67:
         return s->curlcntr;
      case 0x68:
         return s->lcntr;
      case 0x70:
      case 0x71:
         return s->ustat[reg & 1];
      case 0x79:
         return s->irptl;
      case 0x7A:
         return s->mode2;
      case UREG_MODE1:
         return s->mode1;
      case UREG_ASTAT:
      {
         const UINT32 outputs = (s->mode2 >> MODE2_FLAG_OUT & 15) << FLAG_SHIFT;
         const UINT32 pins    = (s->flags[0] | s->flags[1] << 1 | s->flags[2] << 2 | s->flags[3] << 3) << FLAG_SHIFT;

         return (s->astat & (outputs | ~FLAG_MASK)) | (pins & ~outputs);
      }
      case 0x7D:
         return s->imask;
      case 0x7E:
         return s->stky;
      case UREG_PX:
         return s->px[0];
      case UREG_PX + 1:
         return s->px[0] & 0xFFFF;
      case UREG_PX + 2:
         return s->px[0] >> 16 | s->px[1] << 16;
      default:
         fail(sharc, "reads a register that is not emulated", reg);
         return 0;
   }
}

static void write_ureg(sharc_t *sharc, unsigned reg, UINT32 data)
{
   sharc_state_t *s = &sharc->state;
   sharc_dag_t *dag = &s->dag[(reg >> 3) & 1];

   switch (reg >> 4)
   {
      case 0x0:
         s->r[reg & 15]  = data;
         return;
      case 0x1:
         dag->i[reg & 7] = data;
         return;
      case 0x2:
         dag->m[reg & 7] = data;
         return;
      case 0x3:
         dag->l[reg & 7] = data;
         return;
      case 0x4:
         dag->b[reg & 7] = data;
         dag->i[reg & 7] = data;
         return;
      default:
         break;
   }
   switch (reg)
   {
      case 0x64:
         if (s->pcstkp)
            s->pcstk     = data & ADDR_MASK;
         break;
      case 0x65:
         set_pc_stack_pointer(sharc, data & 31);
         break;
      case 0x67:
         if (s->lstkp)
            s->curlcntr  = data;
         break;
      case 0x68:
         if (s->lstkp < 6)
            s->lcntr     = data;
         break;
      case 0x70:
      case 0x71:
         s->ustat[reg & 1] = data;
         break;
      case 0x79:
         s->irptl        = data;
         break;
      case 0x7A:
         s->mode2        = data;
         break;
      case UREG_MODE1:
         if (s->mode1_delay)
            apply_mode1(sharc);
         s->mode1_old    = s->mode1;
         s->mode1_new    = data;
         s->mode1_delay  = 2;
         s->mode1        = data;
         break;
      case UREG_ASTAT:
         s->astat        = data;
         break;
      case 0x7D:
         check_irqs(sharc);
         s->imask        = data;
         break;
      case 0x7E:
         s->stky         = (s->stky & STACK_FLAGS) | (data & ~STACK_FLAGS);
         break;
      case UREG_PX + 1:
         s->px[0]        = (s->px[0] & 0xFFFF0000) | (data & 0xFFFF);
         break;
      case UREG_PX + 2:
         s->px[0]        = (s->px[0] & 0xFFFF) | data << 16;
         s->px[1]        = data >> 16;
         break;
      default:
         fail(sharc, "writes a register that is not emulated", reg);
         break;
   }
}

static void push_status(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;

   if (s->status_stkp >= 5)
   {
      fail(sharc, "the status stack is full", s->status_stkp);
      return;
   }
   s->status_stack[s->status_stkp][0]   = s->mode1;
   s->status_stack[s->status_stkp++][1] = read_ureg(sharc, UREG_ASTAT);
   s->stky &= ~SSEM;
}

static void pop_status(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;

   if (!s->status_stkp)
   {
      fail(sharc, "the status stack is empty", 0);
      return;
   }
   s->status_stkp--;
   write_ureg(sharc, UREG_MODE1, s->status_stack[s->status_stkp][0]);
   s->astat = (s->astat & FLAG_MASK) | (s->status_stack[s->status_stkp][1] & ~FLAG_MASK);
   if (!s->status_stkp)
      s->stky |= SSEM;
}

/******************************************************************************
 Interrupts
******************************************************************************/

/* Those of the pins push the status as well */
#define PUSHES_STATUS(irq) ((irq) >= 6 && (irq) <= 8)

static void check_irqs(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;
   unsigned irq     = 0;

   if (!(s->imask & s->irqs) || !(s->mode1 & MODE1_IRPTEN) || s->in_irq || s->pc == s->delay_slots[0] || s->pc == s->delay_slots[1])
      return;
   while (!(s->irqs >> irq & 1))
      irq++;
   push_pc(sharc, s->idle ? s->pc + 1 : s->daddr);
   s->irptl     |= 1u << irq;
   if (PUSHES_STATUS(irq))
      push_status(sharc);
   go_to(s, PC_BASE + irq * 4);
   s->active_irq = irq;
   s->irqs      &= ~(1u << irq);
   s->in_irq     = true;
}

static void finish_irq(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;

   s->irptl        &= ~(1u << s->active_irq);
   if (PUSHES_STATUS(s->active_irq))
      pop_status(sharc);
   s->in_irq        = false;
}

/******************************************************************************
 Calculations
******************************************************************************/

#define TRUNCATES(s) (((s)->mode1 & MODE1_TRUNCATE) != 0)

/* @a + @b + @carry. A subtraction adds the complement and 1. */
static UINT32 alu_add(sharc_state_t *s, UINT32 a, UINT32 b, UINT32 carry)
{
   const UINT64 sum = (UINT64)a + b + carry;
   UINT32 result    = (UINT32)sum;
   UINT32 flags     = sum >> 32 ? AC : 0;

   if (~(a ^ b) & (a ^ result) & SIGN_BIT)
   {
      flags        |= AV;
      s->stky      |= AOS;
      if (s->mode1 & MODE1_ALUSAT)
         result     = result & SIGN_BIT ? 0x7FFFFFFF : 0x80000000;
   }
   if (!result)
      flags        |= AZ;
   if (result & SIGN_BIT)
      flags        |= AN;
   s->astat        |= flags;
   return result;
}

/* An integer or a set of bits, with its flags */
static INLINE UINT32 alu_result(sharc_state_t *s, UINT32 result)
{
   s->astat |= (result ? 0 : AZ) | (result & SIGN_BIT ? AN : 0);
   return result;
}

/* The flags of a float */
static INLINE UINT32 alu_float(sharc_state_t *s, UINT32 result, unsigned was)
{
   UINT32 flags = AF;

   if (was & WAS_INVALID)
   {
      flags    |= AI;
      s->stky  |= AIS;
   }
   else
   {
      if (was & WAS_OVERFLOW)
      {
         flags    |= AV;
         s->stky  |= AVS;
      }
      if (was & WAS_UNDERFLOW)
         s->stky  |= AUS;
      if (IS_ZERO(result))
         flags    |= AZ;
      if (result & SIGN_BIT)
         flags    |= AN;
   }
   s->astat |= flags;
   return result;
}

static UINT32 alu_add_floats(sharc_state_t *s, UINT32 a, UINT32 b, int scale)
{
   unsigned was  = 0;
   UINT32 result = add_usual_floats(a, b, scale, TRUNCATES(s));

   if (result)
   {
      s->astat  |= result & SIGN_BIT ? AF | AN : AF;
      return result;
   }
   result        = add_floats(a, b, scale, TRUNCATES(s), &was);
   return alu_float(s, result, was);
}

/* A comparison also goes into the upper bits of ASTAT, where the last eight are */
static void alu_compare(sharc_state_t *s, bool less, bool equal, bool invalid)
{
   if (invalid)
      s->stky  |= AIS;
   s->astat    |= invalid ? AI : equal ? AZ : less ? AN : 0;
   s->astat     = (s->astat & ADDR_MASK) | (s->astat >> 1 & 0x7F000000) | (s->astat & (AZ | AN) ? 0 : SIGN_BIT);
}

static UINT32 alu_absolute(sharc_state_t *s, UINT32 bits)
{
   if (IS_NAN(bits))
      return alu_float(s, NAN_BITS, WAS_INVALID);
   if (bits & SIGN_BIT)
      s->astat |= AS;
   return alu_float(s, IS_ZERO(bits) ? 0 : bits & ~SIGN_BIT, 0);
}

/* The smaller of two, or the larger one */
static UINT32 alu_select(sharc_state_t *s, UINT32 a, UINT32 b, bool larger)
{
   if (IS_NAN(a) || IS_NAN(b))
      return alu_float(s, NAN_BITS, WAS_INVALID);
   if (larger ? float_order(a) < float_order(b) : float_order(b) < float_order(a))
      a = b;
   return alu_float(s, IS_ZERO(a) ? a & SIGN_BIT : a, 0);
}

static UINT32 alu_clip(sharc_state_t *s, UINT32 bits, UINT32 limit)
{
   if (IS_NAN(bits) || IS_NAN(limit))
      return alu_float(s, NAN_BITS, WAS_INVALID);
   if ((bits & ~SIGN_BIT) > (limit & ~SIGN_BIT))
      bits = (bits & SIGN_BIT) | (limit & ~SIGN_BIT);
   return alu_float(s, IS_ZERO(bits) ? bits & SIGN_BIT : bits, 0);
}

static UINT32 alu_scale(sharc_state_t *s, UINT32 bits, UINT32 power)
{
   unsigned was = 0;

   if (IS_NAN(bits))
      return alu_float(s, NAN_BITS, WAS_INVALID);
   bits         = scale_float(bits, (INT32)power, TRUNCATES(s), &was);
   return alu_float(s, bits, was);
}

/* An integer of @bits * 2 ^ @power */
static UINT32 alu_fix(sharc_state_t *s, UINT32 bits, UINT32 power)
{
   unsigned was = 0;
   UINT32 result;

   if (!IS_NAN(bits))
      bits      = scale_float(bits, (INT32)power, TRUNCATES(s), &was);
   result       = float_to_int(bits, TRUNCATES(s), (s->mode1 & MODE1_ALUSAT) != 0, &was);
   if (was & WAS_INVALID)
      s->stky  |= AIS;
   if (was & WAS_OVERFLOW)
      s->stky  |= AVS;
   if (was & WAS_UNDERFLOW)
      s->stky  |= AUS;
   s->astat    |= AF | (was & WAS_INVALID ? AI : 0) | (was & WAS_OVERFLOW ? AV : 0);
   return alu_result(s, result);
}

static UINT32 alu_logarithm(sharc_state_t *s, UINT32 bits)
{
   s->astat    |= AF;
   if (IS_NAN(bits))
      return alu_float(s, NAN_BITS, WAS_INVALID);
   if (IS_INF(bits) || IS_ZERO(bits))
   {
      s->astat |= AV;
      return IS_INF(bits) ? INF_BITS : SIGN_BIT | INF_BITS;
   }
   return alu_result(s, (bits >> 23 & 255) - 127);
}

static UINT32 alu_reciprocal(sharc_state_t *s, UINT32 bits)
{
   const int exponent = 253 - (int)(bits >> 23 & 255);
   const UINT32 sign  = bits & SIGN_BIT;

   s->astat    |= AF;
   if (IS_NAN(bits))
      return alu_float(s, NAN_BITS, WAS_INVALID);
   if (IS_ZERO(bits))
   {
      s->astat |= AV;
      return sign | INF_BITS;
   }
   /* The numbers that it would be a denormal of are too large */
   return alu_float(s, exponent < 1 ? sign : sign | (UINT32)exponent << 23 | SEED(reciprocals, bits >> 16 & 127), 0);
}

static UINT32 alu_reciprocal_root(sharc_state_t *s, UINT32 bits)
{
   s->astat    |= AF;
   if (IS_ZERO(bits))
   {
      s->astat |= AV | (bits & SIGN_BIT ? AN : 0);
      return (bits & SIGN_BIT) | INF_BITS;
   }
   if (IS_NAN(bits) || (bits & SIGN_BIT))
      return alu_float(s, NAN_BITS, WAS_INVALID);
   if (IS_INF(bits))
   {
      s->astat |= AZ;
      return 0;
   }
   return (UINT32)(126 - (((int)(bits >> 23) - 127) >> 1)) << 23 | SEED(reciprocal_roots, bits >> 17 & 127);
}

static UINT32 multiply(sharc_state_t *s, UINT32 a, UINT32 b)
{
   unsigned was     = 0;
   UINT32 result    = multiply_usual_floats(a, b, TRUNCATES(s));

   if (result)
   {
      s->astat      = (s->astat & ~MUL_FLAGS) | (result & SIGN_BIT ? MN : 0);
      return result;
   }
   result           = multiply_floats(a, b, TRUNCATES(s), &was);
   s->astat        &= ~MUL_FLAGS;
   if (was & WAS_INVALID)
   {
      s->astat        |= MI;
      s->stky         |= MIS;
      return result;
   }
   if (was)
   {
      s->astat        |= was & WAS_OVERFLOW ? MV : MU;
      s->stky         |= was & WAS_OVERFLOW ? MVS : MUS;
   }
   if (result & SIGN_BIT)
      s->astat        |= MN;
   return result;
}

/* The lower half of a product of integers, and of what is added to it */
static UINT32 multiply_integers(sharc_state_t *s, UINT64 product)
{
   const UINT32 upper = (UINT32)(product >> 32);

   s->astat          &= ~MUL_FLAGS;
   if ((UINT32)product & SIGN_BIT)
      s->astat       |= MN;
   if (upper && upper != 0xFFFFFFFFu)
      s->astat       |= MV;
   if (!upper && (UINT32)product)
      s->astat       |= MU;
   return (UINT32)product;
}

#define SIGNED_PRODUCT(a, b) ((UINT64)((INT64)(INT32)(a) * (INT32)(b)))
#define PAIR(words)          ((words)[0] | (UINT64)(words)[1] << 32)

/* @by: a number of bits, or a field: 6 bits for its position and 6 for its length. Bits
 * that go past the upper end are an overflow. */
static void shift(sharc_t *sharc, unsigned operation, unsigned rn, UINT32 x, UINT32 by)
{
   sharc_state_t *s      = &sharc->state;
   const int amount      = (INT8)by;
   const unsigned at     = by & 63;
   const unsigned length = by >> 6 & 63;
   const UINT32 mask     = length >= 32 ? 0xFFFFFFFFu : (1u << length) - 1;
   UINT32 result         = 0;
   bool overflow         = at + length > 32;

   s->astat             &= ~SHIFT_FLAGS;
   if (operation < 0x10)
      overflow           = amount > 0 && operation != 0x02;
   else if (operation >= 0x30)
      overflow           = by >= 32;
   switch (operation)
   {
      case 0x00:                      /* LSHIFT */
      case 0x08:                      /* OR LSHIFT */
         if (amount > -32 && amount < 32)
            result       = amount < 0 ? x >> -amount : x << amount;
         break;
      case 0x01:                      /* ASHIFT */
         if (amount < 0)
            result       = (UINT32)((INT32)x >> (amount > -32 ? -amount : 31));
         else if (amount < 32)
            result       = x << amount;
         break;
      case 0x02:                      /* ROT */
         result          = amount & 31 ? x << (amount & 31) | x >> (32 - (amount & 31)) : x;
         break;
      case 0x10:                      /* FEXT */
         if (at < 32)
            result       = x >> at & mask;
         break;
      case 0x12:                      /* FEXT, with the sign */
         if (at < 32 && length)
            result       = overflow ? x >> at : SIGN_EXTEND(x >> at, length);
         break;
      case 0x11:                      /* FDEP */
      case 0x19:                      /* OR FDEP */
         if (at < 32)
            result       = (x & mask) << at;
         break;
      case 0x13:                      /* FDEP, with the sign */
         if (at < 32 && length)
            result       = (length < 32 ? SIGN_EXTEND(x, length) : x) << at;
         break;
      case 0x30:                      /* BSET */
         result          = x | (overflow ? 0 : 1u << by);
         break;
      case 0x31:                      /* BCLR */
         result          = x & ~(overflow ? 0 : 1u << by);
         break;
      case 0x32:                      /* BTGL */
         result          = x ^ (overflow ? 0 : 1u << by);
         break;
      case 0x33:                      /* BTST */
         s->astat       |= overflow ? SZ | SV : x >> by & 1 ? 0 : SZ;
         return;
      default:
         fail(sharc, "a shift that is not emulated", operation);
         return;
   }
   if (overflow)
      s->astat          |= SV;
   /* The flags of LSHIFT are those of what is shifted, of the others those of all */
   if (operation == 0x08)
      s->astat          |= result ? 0 : SZ;
   if (operation == 0x08 || operation == 0x19)
      result            |= s->r[rn];
   if (operation != 0x08)
      s->astat          |= result ? 0 : SZ;
   s->r[rn]              = result;
}

/* Of the ALU, the multiplier or the shifter alone */
static ALWAYS_INLINE void compute_one(sharc_t *sharc, UINT32 opcode)
{
   sharc_state_t *s     = &sharc->state;
   const unsigned unit  = opcode >> 20 & 3;
   const unsigned op    = opcode >> 12 & 0xFF;
   const unsigned rn    = opcode >> 8 & 15;
   const UINT32 x       = s->r[opcode >> 4 & 15];
   const UINT32 y       = s->r[opcode & 15];
   UINT32 carry, limit, result;

   if (unit == 1)
   {
      switch (op)
      {
         case 0x14:
            s->mrf[0]   = s->mrf[1] = 0;
            break;
         case 0x16:
            s->mrb[0]   = s->mrb[1] = 0;
            break;
         case 0x30:
            s->r[rn]    = multiply(s, x, y);
            break;
         case 0x40:
            s->r[rn]    = multiply_integers(s, (UINT64)x * y);
            break;
         case 0x70:
            s->r[rn]    = multiply_integers(s, SIGNED_PRODUCT(x, y));
            break;
         case 0xB0:
            s->r[rn]    = multiply_integers(s, PAIR(s->mrf) + SIGNED_PRODUCT(x, y));
            break;
         case 0xB2:
            s->r[rn]    = multiply_integers(s, PAIR(s->mrb) + SIGNED_PRODUCT(x, y));
            break;
         default:
            fail(sharc, "a multiplication that is not emulated", opcode);
            break;
      }
      return;
   }
   if (unit == 2)
   {
      shift(sharc, op >> 2, rn, x, y);
      return;
   }
   if (unit)
   {
      fail(sharc, "a calculation that is not emulated", opcode);
      return;
   }

   carry     = s->astat & AC ? 1 : 0;
   s->astat &= ~ALU_FLAGS;
   switch (op)
   {
      case 0x01:
         result = alu_add(s, x, y, 0);
         break;
      case 0x02:
         result = alu_add(s, x, ~y, 1);
         break;
      case 0x05:
         result = alu_add(s, x, y, carry);
         break;
      case 0x06:
         result = alu_add(s, x, ~y, carry);
         break;
      case 0x0A:
         alu_compare(s, (INT32)x < (INT32)y, x == y, false);
         return;
      case 0x21:                      /* PASS */
         result = alu_result(s, x);
         break;
      case 0x22:
         result = alu_add(s, 0, ~x, 1);
         break;
      case 0x25:
         result = alu_add(s, x, 0, carry);
         break;
      case 0x26:
         result = alu_add(s, x, 0xFFFFFFFFu, carry);
         break;
      case 0x29:
         result = alu_add(s, x, 0, 1);
         break;
      case 0x2A:
         result = alu_add(s, x, 0xFFFFFFFFu, 0);
         break;
      case 0x30:                      /* ABS */
         result = x & SIGN_BIT ? 0u - x : x;
         if (x & SIGN_BIT)
            s->astat   |= AS;
         if (result & SIGN_BIT)
         {
            s->astat   |= AV;
            s->stky    |= AOS;
            if (s->mode1 & MODE1_ALUSAT)
               result   = 0x7FFFFFFF;
         }
         alu_result(s, result);
         break;
      case 0x40:
         result = alu_result(s, x & y);
         break;
      case 0x41:
         result = alu_result(s, x | y);
         break;
      case 0x42:
         result = alu_result(s, x ^ y);
         break;
      case 0x43:
         result = alu_result(s, ~x);
         break;
      case 0x61:
         result = alu_result(s, (INT32)y < (INT32)x ? y : x);
         break;
      case 0x62:
         result = alu_result(s, (INT32)x < (INT32)y ? y : x);
         break;
      case 0x63:                      /* CLIP */
         limit  = y & SIGN_BIT ? 0u - y : y;
         result = x & SIGN_BIT ? 0u - x : x;
         result = result > limit ? (x & SIGN_BIT ? 0u - limit : limit) : x;
         alu_result(s, result);
         break;
      case 0x81:
         result = alu_add_floats(s, x, y, 0);
         break;
      case 0x82:
         result = alu_add_floats(s, x, y ^ SIGN_BIT, 0);
         break;
      case 0x89:                      /* half of the sum */
         result = alu_add_floats(s, x, y, -1);
         break;
      case 0x8A:
         alu_compare(s, float_order(x) < float_order(y), float_order(x) == float_order(y), IS_NAN(x) || IS_NAN(y));
         s->astat |= AF;
         return;
      case 0x91:                      /* the absolute value of the sum */
      case 0x92:
         result = alu_add_floats(s, x, op & 1 ? y : y ^ SIGN_BIT, 0);
         if (!(s->astat & AI))
         {
            result     &= ~SIGN_BIT;
            s->astat   &= ~AN;
         }
         break;
      case 0xA1:                      /* PASS */
      case 0xA2:                      /* and with the other sign */
         result = x ^ (op & 1 ? 0 : SIGN_BIT);
         result = IS_NAN(x) ? alu_float(s, NAN_BITS, WAS_INVALID) : alu_float(s, IS_ZERO(x) ? result & SIGN_BIT : result, 0);
         break;
      case 0xB0:
         result = alu_absolute(s, x);
         break;
      case 0xBD:
         result = alu_scale(s, x, y);
         break;
      case 0xC1:
         result = alu_logarithm(s, x);
         break;
      case 0xC4:
         result = alu_reciprocal(s, x);
         break;
      case 0xC5:
         result = alu_reciprocal_root(s, x);
         break;
      case 0xC9:
      case 0xD9:
         result = alu_fix(s, x, op & 0x10 ? y : 0);
         break;
      case 0xCA:
      case 0xDA:
         result = alu_scale(s, int_to_float(x, TRUNCATES(s)), op & 0x10 ? y : 0);
         break;
      case 0xE0:                      /* COPYSIGN */
         if (IS_NAN(x) || IS_NAN(y))
            result = alu_float(s, NAN_BITS, WAS_INVALID);
         else
            result = alu_float(s, (y & SIGN_BIT) | (IS_ZERO(x) ? 0 : x & ~SIGN_BIT), 0);
         break;
      case 0xE1:
      case 0xE2:
         result = alu_select(s, x, y, op == 0xE2);
         break;
      case 0xE3:
         result = alu_clip(s, x, y);
         break;
      default:
         /* The sum and the difference, the latter to where the lower bits of the operation say */
         if ((op & 0xF0) == 0x70)
         {
            result          = alu_add(s, x, y, 0);
            s->r[op & 15]   = alu_add(s, x, ~y, 1);
         }
         else if (op >= 0xF0)
         {
            result          = alu_add_floats(s, x, y, 0);
            s->r[op & 15]   = alu_add_floats(s, x, y ^ SIGN_BIT, 0);
         }
         else
         {
            fail(sharc, "an operation that is not emulated", opcode);
            return;
         }
         if ((op & 15) == rn)
            return;
         break;
   }
   s->r[rn] = result;
}

/* The multiplier and the ALU at the same time, each with registers of its own */
static ALWAYS_INLINE void compute_both(sharc_t *sharc, UINT32 opcode)
{
   sharc_state_t *s   = &sharc->state;
   const unsigned op  = opcode >> 16 & 0x3F;
   const unsigned rm  = opcode >> 12 & 15;
   const unsigned ra  = opcode >> 8 & 15;
   const UINT32 xm    = s->r[opcode >> 6 & 3];
   const UINT32 ym    = s->r[4 + (opcode >> 4 & 3)];
   const UINT32 x     = s->r[8 + (opcode >> 2 & 3)];
   const UINT32 y     = s->r[12 + (opcode & 3)];
   UINT32 product, result, other;

   if (op < 2)
   {
      /* Between a register and a half of a result of the multiplier */
      UINT32 *half    = &(opcode >> 14 & 1 ? s->mrb : s->mrf)[opcode >> 12 & 1];

      if (opcode >> 13 & 1)
         fail(sharc, "the upper bits of the multiplier are not emulated", opcode);
      else if (op)
         *half        = s->r[ra];
      else
         s->r[ra]     = *half;
      s->astat       &= ~MUL_FLAGS;
      return;
   }
   if (op < 0x30 && (op < 0x18 || op > 0x1F) && op != 4 && op != 5)
   {
      fail(sharc, "a calculation that is not emulated", opcode);
      return;
   }
   if (op >= 0x18)
      product         = multiply(s, xm, ym);
   else
   {
      product         = (UINT32)((INT64)SIGNED_PRODUCT(xm, ym) >> 31);
      s->astat       &= ~MUL_FLAGS;
      if (product & SIGN_BIT)
         s->astat    |= MN;
   }
   s->astat          &= ~ALU_FLAGS;
   switch (op)
   {
      case 0x04:
         result       = alu_add(s, x, y, 0);
         break;
      case 0x05:
         result       = alu_add(s, x, ~y, 1);
         break;
      case 0x18:
         result       = alu_add_floats(s, x, y, 0);
         break;
      case 0x19:
         result       = alu_add_floats(s, x, y ^ SIGN_BIT, 0);
         break;
      case 0x1A:
         result       = alu_scale(s, int_to_float(x, TRUNCATES(s)), y);
         break;
      case 0x1B:
         result       = alu_fix(s, x, y);
         break;
      case 0x1C:
         result       = alu_add_floats(s, x, y, -1);
         break;
      case 0x1D:
         result       = alu_absolute(s, x);
         break;
      case 0x1E:
      case 0x1F:
         result       = alu_select(s, x, y, op == 0x1E);
         break;
      default:
         result       = alu_add_floats(s, x, y, 0);
         other        = alu_add_floats(s, x, y ^ SIGN_BIT, 0);
         s->r[rm]     = product;
         s->r[ra]     = result;
         s->r[op & 15] = other;
         return;
   }
   s->r[rm]           = product;
   s->r[ra]           = result;
}

static void compute(sharc_t *sharc, UINT32 opcode)
{
   opcode &= 0x7FFFFF;
   if (opcode & 0x400000)
      compute_both(sharc, opcode);
   else if (opcode)
      compute_one(sharc, opcode);
}

/* Those that there are most of have a function each */
#define CALCULATIONS(ONE, BOTH) \
   ONE(0x001) ONE(0x002) ONE(0x00A) ONE(0x021) ONE(0x029) ONE(0x02A) ONE(0x040) ONE(0x041) \
   ONE(0x081) ONE(0x082) ONE(0x08A) ONE(0x0A1) ONE(0x0A2) ONE(0x130) BOTH(0x18) BOTH(0x19)

#define ONE_FUNCTION(op)  static void compute_ ## op(sharc_t *sharc, UINT32 opcode) { compute_one(sharc, (opcode & 0xFFF) | (UINT32)op << 12); }
#define BOTH_FUNCTION(op) static void compute_both_ ## op(sharc_t *sharc, UINT32 opcode) { compute_both(sharc, (opcode & 0xFFFF) | (UINT32)op << 16 | 0x400000); }
#define ONE_CASE(op)      case op: return compute_ ## op;
#define BOTH_CASE(op)     case 0x400 | op: return compute_both_ ## op;

CALCULATIONS(ONE_FUNCTION, BOTH_FUNCTION)

typedef void (*calculation_t)(sharc_t *sharc, UINT32 opcode);

static calculation_t find_calculation(UINT32 opcode)
{
   switch (opcode & 0x400000 ? 0x400 | (opcode >> 16 & 0x3F) : opcode >> 12 & 0x7FF)
   {
      CALCULATIONS(ONE_CASE, BOTH_CASE)
      default:
         return compute;
   }
}

/******************************************************************************
 Instructions
******************************************************************************/

/* Whether the first number was less, of integers that may have overflowed as well */
static INLINE bool is_less(const sharc_state_t *s)
{
   const UINT32 astat = s->astat;

   if (astat & AF)
      return (astat & (AN | AZ)) == AN;
   return ((astat & AN) != 0) != ((astat & AV) && !(s->mode1 & MODE1_ALUSAT));
}

/* The conditions from 16 on are the opposites, but for the last ones */
static bool condition(const sharc_state_t *s, unsigned code)
{
   static const UINT32 masks[16] = { AZ, 0, 0, AC, AV, MV, MN, SV, SZ, 0, 0, 0, 0, BTF, 0, 0 };
   bool is_true;

   switch (code & 15)
   {
      case 0x1:
         is_true = is_less(s);
         break;
      case 0x2:
         is_true = (s->astat & AZ) || (s->astat & AF ? (s->astat & AN) != 0 : is_less(s));
         break;
      case 0x9:
      case 0xA:
      case 0xB:
      case 0xC:
         is_true = s->flags[(code & 15) - 9] != 0;
         break;
      case 0xE:                       /* bus master */
         is_true = false;
         break;
      default:
         is_true = (s->astat & masks[code & 15]) != 0;
         break;
   }
   return is_true != (code >= 16);
}

/* 15 is "not the last pass" to instructions, and 31 always */
static INLINE bool if_condition(const sharc_state_t *s, unsigned code)
{
   if (code == 31)
      return true;
   return code == 15 ? s->curlcntr != 1 : condition(s, code);
}

/* What ends a loop: 15 is the last pass, and 31 never */
static INLINE bool do_condition(const sharc_state_t *s, unsigned code)
{
   if (code == 31)
      return false;
   return code == 15 ? s->curlcntr == 1 : condition(s, code);
}

/* The instruction does the same until something happens outside: that is after this run */
static INLINE void wait_for_pin(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;

   if (sharc->icount > 4 && !s->mode1_delay && !(s->dma_busy | s->dma_delay))
   {
      s->old_astat[0] = s->old_astat[1] = s->old_astat[2] = s->astat;
      sharc->waited   = sharc->icount - 1;
      sharc->icount   = 1;
   }
}

static void jump(sharc_t *sharc, UINT32 hi, UINT32 lo, UINT32 addr)
{
   sharc_state_t *s   = &sharc->state;
   const bool delayed = (lo >> 26 & 1) != 0;

   if (hi & 0x80)                     /* a call */
      push_pc(sharc, delayed ? s->nfaddr : s->daddr);
   else if (hi & 0x40)                /* the loop is left */
   {
      pop_pc(sharc);
      pop_loop(sharc);
   }
   if (delayed)
      go_to_delayed(s, addr);
   else
   {
      if (addr == s->pc && !(hi & 0xC0) && ((s->stky & LSEM) || s->pc != (s->laddr & ADDR_MASK)))
         wait_for_pin(sharc);
      go_to(s, addr);
   }
}

/* Of those with a calculation: it is done as well, or if there is no jump */
static bool jump_condition(sharc_t *sharc, UINT32 hi, UINT32 lo)
{
   const bool is_true = if_condition(&sharc->state, hi >> 1 & 31);

   if (is_true != ((lo >> 25 & 1) != 0))
      compute(sharc, lo);
   return is_true;
}

static void begin_loop(sharc_t *sharc, UINT32 lo, UINT32 code, bool counts)
{
   sharc_state_t *s    = &sharc->state;
   const UINT32 offset = SIGN_EXTEND(lo, 24);
   const UINT32 length = offset & SIGN_BIT ? 0u - offset : offset;

   push_pc(sharc, s->pc + 1);
   push_loop(sharc);
   s->laddr            = ((s->pc + offset) & ADDR_MASK) | code << 24 | (counts ? length == 1 ? 1u : length == 2 ? 2u : 3u : 0u) << 30;
}

static void bit_of_system(sharc_t *sharc, UINT32 hi, UINT32 data)
{
   sharc_state_t *s   = &sharc->state;
   const unsigned reg = 0x70 | (hi & 15);
   UINT32 value       = read_ureg(sharc, reg);

   switch (hi >> 5 & 7)
   {
      case 0:
         value |= data;
         break;
      case 1:
         value &= ~data;
         break;
      case 2:
         value ^= data;
         break;
      case 4:
      case 5:
         if (hi & 0x20 ? value == data : (value & data) == data)
            s->astat |= BTF;
         else
            s->astat &= ~BTF;
         return;
      default:
         fail(sharc, "a bit operation that is not emulated", hi);
         return;
   }
   write_ureg(sharc, reg, value);
}

static ALWAYS_INLINE void move_ureg(sharc_t *sharc, int bus, UINT32 addr, unsigned reg, bool store, UINT32 data)
{
   sharc_state_t *s = &sharc->state;

   if (reg == UREG_PX && bus == PM)
   {
      if (store)
      {
         write_pm_low(sharc, addr, s->px[0]);
         write_pm(sharc, addr, s->px[0] >> 16 | s->px[1] << 16);
      }
      else
      {
         const UINT32 upper = read_pm(sharc, addr);

         s->px[0]           = upper << 16 | read_pm_low(sharc, addr);
         s->px[1]           = upper >> 16;
      }
   }
   else if (store)
      write_memory(sharc, bus, addr, data);
   else
   {
      data = read_memory(sharc, bus, addr);
      if (reg < 16)
         s->r[reg] = data;
      else
         write_ureg(sharc, reg, data);
   }
}

#define CALCULATE() do { if (lo & 0x7FFFFF) calculate(sharc, lo); } while (0)

/* What an instruction before OP_JUMP does. @hi: its upper 16 bits. */
static ALWAYS_INLINE void execute_plain(sharc_t *sharc, unsigned kind, UINT32 hi, UINT32 lo, calculation_t calculate)
{
   sharc_state_t *s     = &sharc->state;
   const unsigned index = hi >> 9 & 7; /* of the first DAG that there is, */
   const unsigned mod   = hi >> 6 & 7; /* and what is added */
   const unsigned code  = hi >> 1 & 31;

   switch (kind)
   {
      case OP_NOP:
         break;
      case OP_COMPUTE:
         if (if_condition(s, code))
            CALCULATE();
         break;
      case OP_DUAL_MOVE:              /* both memories */
      {
         sharc_dag_t *dm       = &s->dag[DM];
         sharc_dag_t *pm       = &s->dag[PM];
         const unsigned pm_i   = (hi & 1) << 2 | lo >> 30;
         const unsigned pm_r   = lo >> 23 & 15;
         const unsigned dm_r   = hi >> 1 & 15;
         const UINT32 pm_data  = s->r[pm_r];
         const UINT32 dm_data  = s->r[dm_r];

         CALCULATE();
         if (hi & 0x20)
            write_pm(sharc, pm->i[pm_i], pm_data);
         else
            s->r[pm_r]         = read_pm(sharc, pm->i[pm_i]);
         modify_index(pm, pm_i, pm->m[lo >> 27 & 7]);
         if (hi & 0x1000)
            write_dm(sharc, dm->i[index], dm_data);
         else
            s->r[dm_r]         = read_dm(sharc, dm->i[index]);
         modify_index(dm, index, dm->m[mod]);
         break;
      }
      case OP_MOVE_UREG:
      {
         const int bus         = hi & 1;
         sharc_dag_t *dag      = &s->dag[bus];
         const unsigned reg    = lo >> 23 & 0xFF;
         const bool store      = (lo >> 31) != 0;
         const bool after      = (hi & 0x1000) != 0;
         UINT32 data, addr;

         if (!if_condition(s, code))
            break;
         /* The memory gets what was there before the calculation */
         data                  = store ? read_ureg(sharc, reg) : 0;
         addr                  = dag->i[index] + (after ? 0 : dag->m[mod]);
         CALCULATE();
         move_ureg(sharc, bus, addr, reg, store, data);
         if (after)
            modify_index(dag, index, dag->m[mod]);
         break;
      }
      case OP_MOVE_NEAR:
      {
         const int bus         = hi >> 8 & 1;
         sharc_dag_t *dag      = &s->dag[bus];
         const unsigned reg    = lo >> 23 & 15;
         const UINT32 data     = s->r[reg];
         const UINT32 offset   = SIGN_EXTEND((hi & 1) << 5 | lo >> 27, 6);
         const bool after      = (hi & 0x40) != 0;
         const UINT32 addr     = dag->i[index] + (after ? 0 : offset);

         if (!if_condition(s, code))
            break;
         CALCULATE();
         if (hi & 0x80)
            write_memory(sharc, bus, addr, data);
         else
            s->r[reg]          = read_memory(sharc, bus, addr);
         if (after)
            modify_index(dag, index, offset);
         break;
      }
      case OP_UREG_TO_UREG:
      {
         UINT32 data;

         if (!if_condition(s, (hi & 15) << 1 | lo >> 31))
            break;
         data                  = read_ureg(sharc, hi >> 4 & 0xFF);
         CALCULATE();
         write_ureg(sharc, lo >> 23 & 0xFF, data);
         break;
      }
      case OP_SHIFT:
      case OP_SHIFT_MOVE:
      {
         const int bus         = hi & 1;
         sharc_dag_t *dag      = &s->dag[bus];
         const unsigned reg    = lo >> 23 & 15;
         const UINT32 data     = s->r[reg];

         if (!if_condition(s, code))
            break;
         shift(sharc, lo >> 16 & 0x3F, lo >> 4 & 15, s->r[lo & 15], (lo >> 8 & 0xFF) | (lo >> 19 & 0xF00));
         if (!(hi & 0x8000))
            break;
         if (lo >> 31)
            write_memory(sharc, bus, dag->i[index], data);
         else
            s->r[reg]          = read_memory(sharc, bus, dag->i[index]);
         modify_index(dag, index, dag->m[mod]);
         break;
      }
      case OP_COMPUTE_MODIFY:
      {
         sharc_dag_t *dag      = &s->dag[hi >> 6 & 1];

         if (!if_condition(s, code))
            break;
         CALCULATE();
         modify_index(dag, (hi & 1) << 2 | lo >> 30, dag->m[lo >> 27 & 7]);
         break;
      }
      case OP_MOVE_DIRECT:
         move_ureg(sharc, hi >> 9 & 1, lo, hi & 0xFF, (hi & 0x100) != 0, hi & 0x100 ? read_ureg(sharc, hi & 0xFF) : 0);
         break;
      case OP_MOVE_INDIRECT:
         move_ureg(sharc, hi >> 12 & 1, s->dag[hi >> 12 & 1].i[index] + lo, hi & 0xFF, (hi & 0x100) != 0,
               hi & 0x100 ? read_ureg(sharc, hi & 0xFF) : 0);
         break;
      case OP_STORE_IMMEDIATE:
      {
         const int bus         = hi >> 5 & 1;

         write_memory(sharc, bus, s->dag[bus].i[index], lo);
         modify_index(&s->dag[bus], index, s->dag[bus].m[mod]);
         break;
      }
      case OP_LOAD_UREG:
         write_ureg(sharc, hi & 0xFF, lo);
         break;
      case OP_BIT_SYSTEM:
         bit_of_system(sharc, hi, lo);
         break;
      case OP_MODIFY:
         modify_index(&s->dag[hi >> 6 & 1], hi & 7, lo);
         break;
      default:
         break;
   }
}

static void execute_any(sharc_t *sharc, const sharc_op_t *op)
{
   execute_plain(sharc, sharc->kinds[op->hi >> 7], op->hi, op->lo, op->calculate);
}

/* Again those that there are most of, by the bits that are known. All are done always, and not on a condition. */
#define INSTRUCTIONS(X) \
   X(nop,          OP_NOP,           0x0000, 0x0000, 0x00000000, 0x00000000) \
   X(calculate,    OP_COMPUTE,       0x003E, 0x003E, 0x00000000, 0x00000000) \
   X(load_direct,  OP_MOVE_DIRECT,   0x03F0, 0x0000, 0x00000000, 0x00000000) \
   X(load,         OP_MOVE_INDIRECT, 0x11F0, 0x0000, 0x00000000, 0x00000000) \
   X(load_pm,      OP_MOVE_INDIRECT, 0x11F0, 0x1000, 0x00000000, 0x00000000) \
   X(store,        OP_MOVE_INDIRECT, 0x11F0, 0x0100, 0x00000000, 0x00000000) \
   X(store_value,  OP_STORE_IMMEDIATE, 0x0020, 0x0000, 0x00000000, 0x00000000) \
   X(set,          OP_LOAD_UREG,     0x00F0, 0x0000, 0x00000000, 0x00000000) \
   X(near_load,    OP_MOVE_NEAR,     0x01FE, 0x003E, 0x00000000, 0x00000000) \
   X(near_load_after,  OP_MOVE_NEAR, 0x01FE, 0x007E, 0x00000000, 0x00000000) \
   X(near_store,   OP_MOVE_NEAR,     0x01FE, 0x00BE, 0x00000000, 0x00000000) \
   X(near_store_after, OP_MOVE_NEAR, 0x01FE, 0x00FE, 0x00000000, 0x00000000) \
   X(move_load,    OP_MOVE_UREG,     0x103F, 0x003E, 0xF87FFFFF, 0x00000000) \
   X(move_load_after,  OP_MOVE_UREG, 0x103F, 0x103E, 0xF87FFFFF, 0x00000000) \
   X(move_store,   OP_MOVE_UREG,     0x103F, 0x003E, 0xF87FFFFF, 0x80000000) \
   X(move_store_after, OP_MOVE_UREG, 0x103F, 0x103E, 0xF87FFFFF, 0x80000000) \
   X(calculate_load,   OP_MOVE_UREG, 0x103F, 0x103E, 0xF8000000, 0x00000000) \
   X(calculate_store,  OP_MOVE_UREG, 0x103F, 0x103E, 0xF8000000, 0x80000000) \
   X(from_r,       OP_UREG_TO_UREG,  0x0F0F, 0x000F, 0x807FFFFF, 0x80000000) \
   X(shift,        OP_SHIFT,         0x003E, 0x003E, 0x00000000, 0x00000000) \
   X(dual_move,    OP_DUAL_MOVE,     0x0000, 0x0000, 0x00000000, 0x00000000)

#define INSTRUCTION_FUNCTION(name, kind, hi_mask, hi_bits, lo_mask, lo_bits) \
static void execute_ ## name(sharc_t *sharc, const sharc_op_t *op) \
{ \
   execute_plain(sharc, kind, (op->hi & ~(UINT32)hi_mask) | hi_bits, (op->lo & ~(UINT32)lo_mask) | lo_bits, op->calculate); \
}
#define INSTRUCTION_ENTRY(name, kind, hi_mask, hi_bits, lo_mask, lo_bits) { execute_ ## name, hi_mask, hi_bits, lo_mask, lo_bits, kind },

INSTRUCTIONS(INSTRUCTION_FUNCTION)

/* For an instruction that is executed the first time, or after another one was in its place */
static void decode(sharc_t *sharc, sharc_op_t *op, UINT32 hi, UINT32 lo)
{
   static const struct
   {
      void (*execute)(sharc_t *sharc, const sharc_op_t *op);
      UINT32 hi_mask, hi_bits, lo_mask, lo_bits;
      unsigned kind;
   } instructions[] = { INSTRUCTIONS(INSTRUCTION_ENTRY) };
   const unsigned kind = sharc->kinds[hi >> 7];
   unsigned i;

   op->hi        = hi;
   op->lo        = lo;
   op->calculate = find_calculation(lo & 0x7FFFFF);
   op->execute   = kind < OP_JUMP ? execute_any : NULL;
   for (i = 0; i < sizeof(instructions) / sizeof(instructions[0]); i++)
      if (kind == instructions[i].kind && (hi & instructions[i].hi_mask) == instructions[i].hi_bits
            && (lo & instructions[i].lo_mask) == instructions[i].lo_bits)
      {
         op->execute = instructions[i].execute;
         break;
      }
}

/* And the others */
static void execute_jump(sharc_t *sharc, UINT32 hi, UINT32 lo)
{
   sharc_state_t *s     = &sharc->state;
   const unsigned index = hi >> 9 & 7; /* of the first DAG that there is, */
   const unsigned mod   = hi >> 6 & 7; /* and what is added */
   const unsigned code  = hi >> 1 & 31;
   const unsigned kind  = sharc->kinds[hi >> 7];

   switch (kind)
   {
      case OP_JUMP:
      case OP_JUMP_RELATIVE:
         if (!if_condition(s, code))
            break;
         if ((lo >> 24 & 1) && !(hi & 0x80))
            finish_irq(sharc);
         jump(sharc, hi, lo, kind == OP_JUMP ? lo & ADDR_MASK : s->pc + SIGN_EXTEND(lo, 24));
         break;
      case OP_JUMP_INDIRECT:
      case OP_JUMP_NEAR:
         if ((lo >> 24 & 1) && !(hi & 0x80))
            finish_irq(sharc);
         if (jump_condition(sharc, hi, lo))
            jump(sharc, hi, lo, hi & 0x100 ? s->pc + SIGN_EXTEND((hi & 1) << 5 | lo >> 27, 6)
                  : s->dag[PM].i[(hi & 1) << 2 | lo >> 30] + s->dag[PM].m[lo >> 27 & 7]);
         break;
      case OP_JUMP_OR_MOVE:           /* a jump, or a calculation and data memory */
         if (if_condition(s, code))
            go_to(s, hi & 0x2000 ? s->pc + SIGN_EXTEND((hi & 1) << 5 | lo >> 27, 6)
                  : s->dag[PM].i[(hi & 1) << 2 | lo >> 30] + s->dag[PM].m[lo >> 27 & 7]);
         else
         {
            sharc_dag_t *dag   = &s->dag[DM];
            const unsigned reg = lo >> 23 & 15;
            const UINT32 data  = s->r[reg];

            compute(sharc, lo);
            if (hi & 0x1000)
               write_dm(sharc, dag->i[index], data);
            else
               s->r[reg]       = read_dm(sharc, dag->i[index]);
            modify_index(dag, index, dag->m[mod]);
         }
         break;
      case OP_RTS:
      case OP_RTI:
      {
         const bool from_irq   = kind == OP_RTI;

         if (from_irq)
            s->irptl          &= ~(1u << s->active_irq);
         if (jump_condition(sharc, hi, lo))
         {
            const UINT32 addr  = pop_pc(sharc);

            if (lo >> 26 & 1)
               go_to_delayed(s, addr);
            else
               go_to(s, addr);
         }
         if (from_irq)
         {
            finish_irq(sharc);
            check_irqs(sharc);
         }
         break;
      }
      case OP_DO_COUNT:
         s->lcntr              = (hi & 0xFF) << 8 | lo >> 24;
         begin_loop(sharc, lo, 15, true);
         break;
      case OP_DO_COUNT_UREG:
         s->lcntr              = read_ureg(sharc, hi & 0xFF);
         begin_loop(sharc, lo, 15, true);
         break;
      case OP_DO_UNTIL:
         begin_loop(sharc, lo, code, false);
         break;
      case OP_STACKS:
         if (hi & 0x80)
            push_loop(sharc);
         if (hi & 0x40)
            pop_loop(sharc);
         if (hi & 0x20)
            push_status(sharc);
         if (hi & 0x10)
            pop_status(sharc);
         if (hi & 0x08)
            push_pc(sharc, s->pcstk);
         if (hi & 0x04)
            pop_pc(sharc);
         break;
      case OP_IDLE:
         go_to(s, s->pc);
         s->idle               = true;
         break;
      default:
         fail(sharc, "an instruction that is not emulated", hi << 16 | lo >> 16);
         break;
   }
}

/* The end of a loop was fetched: goes to its beginning, or leaves it */
static void end_pass(sharc_t *sharc)
{
   sharc_state_t *s = &sharc->state;
   bool is_done;

   if (s->laddr >> 30)
      is_done       = !--s->curlcntr;
   else
   {
      const UINT32 astat = s->astat;

      /* The condition is that of a while ago. In short loops it is the last one. */
      if (s->pc - s->pcstk > 2)
         s->astat   = s->old_astat[2];
      is_done       = do_condition(s, s->laddr >> 24 & 31);
      s->astat      = astat;
   }
   if (is_done)
   {
      pop_loop(sharc);
      pop_pc(sharc);
   }
   else
      go_to(s, s->pcstk);
}

/* It is not delayed, and nothing else happens with it */
static INLINE bool is_simple_jump(const sharc_t *sharc, const sharc_op_t *op)
{
   const unsigned kind = sharc->kinds[op->hi >> 7];
   return (kind == OP_JUMP || kind == OP_JUMP_RELATIVE) && !(op->hi & 0xC0) && !(op->lo & 0x05000000);
}

/* Executes what comes one after another, with nothing else going on: only the program counter is
 * kept, and not all of the pipeline. Counted loops belong to it, and
 * most jumps. Stops at whatever is different. */
static void run_straight(sharc_t *sharc)
{
   sharc_state_t *s  = &sharc->state;
   UINT32 pc         = s->daddr;
   unsigned executed = 3;
   UINT32 before[4];                  /* ASTAT, before the last instructions */

   before[0] = s->old_astat[2];
   before[1] = s->old_astat[1];
   before[2] = s->old_astat[0];
   do
   {
      /* Up to the end of the column, or of the loop */
      const UINT32 offset  = pc & 0x7FFF;
      const unsigned shift = offset & 0x1000 ? 0 : 16;
      const UINT32 last    = s->laddr & ADDR_MASK;
      const UINT32 *upper, *lower;
      sharc_op_t *op       = &sharc->ops[pc & (SHARC_OPS - 1)];
      UINT32 end           = pc | 0xFFF;
      UINT32 next;

      if (!IS_PM(pc))
         break;
      upper = &s->ram[BLOCK(pc)][UPPER_WORD(offset)];
      lower = &s->ram[BLOCK(pc)][LOWER_WORD(offset)];
      if (last >= pc && last < end)
         end = last;
      for (;;)
      {
         const UINT32 word = *upper++;
         const UINT32 lo   = word << 16 | (*lower++ >> shift & 0xFFFF);
         if (op->hi != word >> 16 || op->lo != lo)
            decode(sharc, op, word >> 16, lo);
         if (!op->execute)
         {
            /* Jumps end most runs, but the usual ones leave the pipeline as it is */
            if (pc == last || s->mode1_delay || !is_simple_jump(sharc, op))
               goto done;
            next    = sharc->kinds[op->hi >> 7] == OP_JUMP ? op->lo & ADDR_MASK : pc + SIGN_EXTEND(op->lo, 24);
            if (next == pc)           /* it may wait */
               goto done;
            if (if_condition(s, op->hi >> 1 & 31))
               s->pc = next;
            else
            {
               s->pc = pc;
               next  = pc + 1;
            }
            before[executed++ & 3] = s->astat;
            sharc->icount--;
            break;
         }
         before[executed & 3] = s->astat;
         s->pc                = pc;
         next                 = pc + 1;
         if (pc == end && pc == last)
         {
            if (!(s->laddr >> 30))    /* it has a condition */
               goto done;
            if (--s->curlcntr)
               s->pc = next = s->pcstk;
            else
            {
               pop_loop(sharc);
               pop_pc(sharc);
            }
         }
         executed++;
         op->execute(sharc, op);
         op++;
         sharc->icount--;
         if (s->mode1_delay | s->dma_delay)
         {
            /* It has started something */
            pc = next;
            if (s->mode1_delay && !--s->mode1_delay)
               apply_mode1(sharc);
            count_dma_delay(sharc, 1);
            goto done;
         }
         if (pc == end || sharc->icount <= 0)
            break;
         pc = next;
      }
      pc = next;
   } while (sharc->icount > 0);
done:
   s->daddr        = pc;
   s->faddr        = pc + 1;
   s->nfaddr       = pc + 2;
   s->old_astat[0] = before[(executed - 1) & 3];
   s->old_astat[1] = before[(executed - 2) & 3];
   s->old_astat[2] = before[(executed - 3) & 3];
}

int sharc_run(sharc_t *sharc, int cycles)
{
   sharc_state_t *s = &sharc->state;
   int ran;

   sharc->waited = 0;
   if (cycles <= 0)
      return 0;
   if (s->failed)
      return cycles;
   if (s->halted)
   {
      count_dma_delay(sharc, (UINT32)cycles);
      return cycles;
   }
   sharc->icount    = cycles;
   sharc->requested = cycles;
   if (s->idle && !s->irqs)
   {
      while (sharc->icount > 0 && s->dma_busy)
      {
         run_dmas(sharc);
         sharc->icount--;
      }
      count_dma_delay(sharc, (UINT32)cycles);
      sharc->icount = 0;
      return cycles;
   }
   if (s->irqs)
   {
      check_irqs(sharc);
      s->idle       = false;
   }
   while (sharc->icount > 0 && !s->idle)
   {
      UINT32 offset, hi, lo;
      sharc_op_t *op;

      /* The last instruction of a loop with a condition is often one that waits */
      if (s->faddr == s->daddr + 1 && s->nfaddr == s->daddr + 2 && (s->laddr >> 30 || s->daddr != (s->laddr & ADDR_MASK))
            && !(s->dma_busy | s->dma_delay | s->irqs))
      {
         run_straight(sharc);
         if (sharc->icount <= 0)
            break;
      }
      s->pc           = s->daddr;
      s->daddr        = s->faddr;
      s->faddr        = s->nfaddr++;
      s->old_astat[2] = s->old_astat[1];
      s->old_astat[1] = s->old_astat[0];
      s->old_astat[0] = s->astat;

      offset          = s->pc & 0x7FFF;
      hi              = 0;
      lo              = 0;
      if (IS_PM(s->pc))
      {
         const UINT32 *block = s->ram[BLOCK(s->pc)];

         hi           = block[UPPER_WORD(offset)];
         lo           = hi << 16 | (block[LOWER_WORD(offset)] >> (offset & 0x1000 ? 0 : 16) & 0xFFFF);
         hi         >>= 16;
      }
      if (s->pc == (s->laddr & ADDR_MASK) && !(s->stky & LSEM))
      {
         const UINT32 addr = s->pc;

         end_pass(sharc);
         /* That of one that waits is its only instruction, and does nothing */
         if (!(hi | lo) && s->daddr == addr && !(s->laddr >> 30))
            wait_for_pin(sharc);
      }
      op              = &sharc->ops[s->pc & (SHARC_OPS - 1)];
      if (op->hi != hi || op->lo != lo)
         decode(sharc, op, hi, lo);
      if (op->execute)
         op->execute(sharc, op);
      else
         execute_jump(sharc, hi, lo);
      if (s->mode1_delay && !--s->mode1_delay)
         apply_mode1(sharc);
      if (s->dma_busy)
         run_dmas(sharc);
      count_dma_delay(sharc, 1);
      sharc->icount--;
   }
   ran              = sharc->requested - (sharc->icount > 0 ? sharc->icount : 0);
   sharc->icount    = 0;
   sharc->requested = 0;
   return ran;
}

/******************************************************************************
 The outside
******************************************************************************/

void sharc_set_flag(sharc_t *sharc, unsigned flag, bool is_high)
{
   if (!(sharc->state.mode2 >> (MODE2_FLAG_OUT + flag) & 1))
      sharc->state.flags[flag] = is_high;
}

/* The host has 16 bits until the program sets another width, so that a word takes two writes */
void sharc_write_host(sharc_t *sharc, UINT32 reg, UINT32 data)
{
   sharc_state_t *s = &sharc->state;

   if ((s->syscon & 0x10) && reg != 0x04)
   {
      if (!(s->host_words++ & 1))
      {
         s->host_data  = data & 0xFFFF;
         return;
      }
      s->host_data    |= data << 16;
   }
   else
      s->host_data     = data;
   if (reg == 0x1C)
      s->dma[0].control = s->host_data;
   else
      write_dm(sharc, reg, s->host_data);
}

void sharc_write_host_dma(sharc_t *sharc, UINT32 count, UINT32 data)
{
   sharc_dma_t *dma     = &sharc->state.dma[0];
   const UINT32 addr    = (dma->int_index & 0x1FFFF) | 0x20000;
   const UINT32 packing = dma->control >> 6 & 3;
   UINT32 half          = count % 3;

   if (!packing)
   {
      if (dma->control & 0x20)
         write_pm(sharc, addr, data);
      else
         write_dm(sharc, addr, data);
      dma->int_index   += dma->int_modifier;
   }
   else if (packing == 2)
   {
      if (half == 2)
         dma->int_index += dma->int_modifier;
      if (dma->control & 0x100)       /* the upper bits come first */
         half           = 2 - half;
      if (!half)
         write_pm_low(sharc, addr, data);
      else
      {
         const UINT32 word = read_pm(sharc, addr);

         write_pm(sharc, addr, half == 1 ? (word & 0xFFFF0000) | (data & 0xFFFF) : (word & 0xFFFF) | data << 16);
      }
   }
   else
      fail(sharc, "the host's words are packed in a way that is not emulated", dma->control);
}

/******************************************************************************
 The chip
******************************************************************************/

static UINT8 kind_of(unsigned upper)
{
   static const struct
   {
      UINT16 mask, bits;
      UINT8 kind;
   } kinds[] =
   {
      { 0xFF80, 0x0000, OP_NOP },
      { 0xFF80, 0x0080, OP_IDLE },
      { 0xFF00, 0x0100, OP_COMPUTE },
      { 0xFF00, 0x0200, OP_SHIFT },
      { 0xFF00, 0x0400, OP_COMPUTE_MODIFY },
      { 0xFF00, 0x0600, OP_JUMP },
      { 0xFF00, 0x0700, OP_JUMP_RELATIVE },
      { 0xFF00, 0x0800, OP_JUMP_INDIRECT },
      { 0xFF00, 0x0900, OP_JUMP_NEAR },
      { 0xFF00, 0x0A00, OP_RTS },
      { 0xFF00, 0x0B00, OP_RTI },
      { 0xFF00, 0x0C00, OP_DO_COUNT },
      { 0xFF00, 0x0D00, OP_DO_COUNT_UREG },
      { 0xFF00, 0x0E00, OP_DO_UNTIL },
      { 0xFF00, 0x0F00, OP_LOAD_UREG },
      { 0xFC00, 0x1000, OP_MOVE_DIRECT },
      { 0xFF00, 0x1400, OP_BIT_SYSTEM },
      { 0xFF80, 0x1600, OP_MODIFY },
      { 0xFF00, 0x1700, OP_STACKS },
      { 0xE000, 0x2000, OP_DUAL_MOVE },
      { 0xE000, 0x4000, OP_MOVE_UREG },
      { 0xF000, 0x6000, OP_MOVE_NEAR },
      { 0xF000, 0x7000, OP_UREG_TO_UREG },
      { 0xF000, 0x8000, OP_SHIFT_MOVE },
      { 0xF000, 0x9000, OP_STORE_IMMEDIATE },
      { 0xE000, 0xA000, OP_MOVE_INDIRECT },
      { 0xC000, 0xC000, OP_JUMP_OR_MOVE }
   };
   unsigned i;

   for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
      if ((upper & kinds[i].mask) == kinds[i].bits)
         return kinds[i].kind;
   return OP_UNKNOWN;
}

void sharc_reset(sharc_t *sharc)
{
   sharc_state_t *s     = &sharc->state;

   memset(s, 0, sizeof(*s));
   /* The host's words go to the memory by DMA, three for an instruction */
   s->dma[0].int_index    = 0x20000;
   s->dma[0].int_modifier = 1;
   s->dma[0].int_count    = 0x100;
   s->dma[0].ext_index    = 0x400000;
   s->dma[0].ext_modifier = 1;
   s->dma[0].ext_count    = 0x600;
   s->dma[0].control      = 0xA1;

   go_to(s, PC_BASE + 5);
   s->pc                  = PC_BASE + 4;
   s->stky                = PCEM | SSEM | LSEM;
   s->imask               = 3;
   s->pcstk               = ADDR_MASK;
   s->curlcntr            = EMPTY_LOOP;
   s->laddr               = EMPTY_LOOP;
   s->syscon              = 0x10;
   sharc->icount          = 0;
   sharc->requested       = 0;
}

void sharc_init(sharc_t *sharc, const sharc_ports_t *ports)
{
   unsigned i;

   sharc->ports = ports;
   for (i = 0; i < 512; i++)
      sharc->kinds[i] = kind_of(i << 7);
   /* None is of an instruction */
   memset(sharc->ops, 0xFF, sizeof(sharc->ops));
   sharc_reset(sharc);
}

void sharc_save_state(const sharc_t *sharc, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, &sharc->state, sizeof(sharc->state));
}

void sharc_load_state(sharc_t *sharc, blockfile_t *file, const char *name)
{
   sharc_state_t *s = &sharc->state;

   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load SHARC state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, s, sizeof(*s));
   /* What is an index has to be one */
   if (s->pcstkp > 30)
      s->pcstkp      = 30;
   if (s->lstkp > 6)
      s->lstkp       = 6;
   if (s->status_stkp > 5)
      s->status_stkp = 5;
   s->active_irq    &= 31;
   s->dma_starting  &= 1;
   sharc->icount     = 0;
   sharc->requested  = 0;
}
