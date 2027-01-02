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
 * H8.c
 *
 * See H8.h.
 *
 * Based on original work by Olivier Galibert in MAME. Portions Copyright (c) Olivier Galibert, used under the
 * BSD 3-Clause License.
 */

#include <string.h>

#include <retro_inline.h>

#include "H8.h"

#define MASK(addr) ((addr) & c->mask)

/******************************************************************************
 Registers and Memory
******************************************************************************/

/* 0 to 7 are the high bytes of R0 to R7, 8 to 15 their low ones */
static INLINE UINT8 get8(const h8_t *c, int n)
{
   return n < 8 ? (UINT8)(c->er[n] >> 8) : (UINT8)c->er[n - 8];
}

static INLINE void set8(h8_t *c, int n, UINT8 v)
{
   if (n < 8)
      c->er[n]     = (c->er[n] & 0xFFFF00FF) | ((UINT32)v << 8);
   else
      c->er[n - 8] = (c->er[n - 8] & 0xFFFFFF00) | v;
}

/* 0 to 7 are R0 to R7, 8 to 15 E0 to E7 */
static INLINE UINT16 get16(const h8_t *c, int n)
{
   return n < 8 ? (UINT16)c->er[n] : (UINT16)(c->er[n - 8] >> 16);
}

static INLINE void set16(h8_t *c, int n, UINT16 v)
{
   if (n < 8)
      c->er[n]     = (c->er[n] & 0xFFFF0000) | v;
   else
      c->er[n - 8] = (c->er[n - 8] & 0x0000FFFF) | ((UINT32)v << 16);
}

static INLINE UINT8 read8(h8_t *c, UINT32 addr)
{
   addr      &= c->mask;
   c->states += 2;
   if (addr < c->rom_size)
      return c->rom[addr];
   return c->bus.read8(c->bus.object, addr);
}

static INLINE UINT16 read16(h8_t *c, UINT32 addr)
{
   addr      &= c->mask & ~1u;
   c->states += 2;
   if (addr < c->rom_size)
      return (UINT16)((c->rom[addr] << 8) | c->rom[addr + 1]);
   return c->bus.read16(c->bus.object, addr);
}

static UINT32 read32(h8_t *c, UINT32 addr)
{
   const UINT32 high = read16(c, addr);
   return (high << 16) | read16(c, addr + 2);
}

static void write8(h8_t *c, UINT32 addr, UINT8 v)
{
   c->states += 2;
   c->bus.write8(c->bus.object, addr & c->mask, v);
}

static void write16(h8_t *c, UINT32 addr, UINT16 v)
{
   c->states += 2;
   c->bus.write16(c->bus.object, addr & c->mask & ~1u, v);
}

static void write32(h8_t *c, UINT32 addr, UINT32 v)
{
   write16(c, addr, (UINT16)(v >> 16));
   write16(c, addr + 2, (UINT16)v);
}

static INLINE UINT16 fetch(h8_t *c)
{
   const UINT16 word = read16(c, c->pc);
   c->pc = MASK(c->pc + 2);
   return word;
}

static UINT32 fetch32(h8_t *c)
{
   const UINT32 high = fetch(c);
   return (high << 16) | fetch(c);
}

/* Short addresses: in the last 256 bytes, or the first and the last 32 KB */
static UINT32 abs8(const h8_t *c, UINT8 addr)
{
   return MASK(0xFFFFFF00 | addr);
}

static UINT32 abs16(const h8_t *c, UINT16 addr)
{
   return MASK((UINT32)(INT32)(INT16)addr);
}

static void push_pc(h8_t *c, UINT32 pc)
{
   if (c->wide)
   {
      c->er[7] -= 4;
      write32(c, c->er[7], pc);
   }
   else
   {
      c->er[7] -= 2;
      write16(c, c->er[7], (UINT16)pc);
   }
}

static UINT32 pop_pc(h8_t *c)
{
   UINT32 pc;
   if (c->wide)
   {
      pc        = read32(c, c->er[7]);
      c->er[7] += 4;
   }
   else
   {
      pc        = read16(c, c->er[7]);
      c->er[7] += 2;
   }
   return MASK(pc);
}

static UINT32 load_vector(h8_t *c, int vector)
{
   return c->wide ? MASK(read32(c, 4 * (UINT32)vector)) : read16(c, 2 * (UINT32)vector);
}

static void interrupt(h8_t *c, int vector)
{
   c->idle.spoiled = true;
   c->states += 4;
   c->er[7]  -= 2;
   write16(c, c->er[7], (UINT16)c->pc);
   c->er[7]  -= 2;
   write16(c, c->er[7], (UINT16)((c->ccr << 8) | ((c->pc >> 16) & 0xFF)));
   c->ccr    |= c->exception_mask;
   c->pc      = load_vector(c, vector);
}

/******************************************************************************
 Flags
******************************************************************************/

/* For each condition the values of N, Z, V and C that meet it, a bit for each: always and never, and then BHI, BLS, BCC,
 * BCS, BNE, BEQ, BVC, BVS, BPL, BMI, BGE, BLT, BGT and BLE */
static const UINT16 conditions[16] =
{
   0xFFFF, 0x0000, 0x0505, 0xFAFA, 0x5555, 0xAAAA, 0x0F0F, 0xF0F0,
   0x3333, 0xCCCC, 0x00FF, 0xFF00, 0xCC33, 0x33CC, 0x0C03, 0xF3FC
};

#define condition(c, code) ((conditions[code] >> ((c)->ccr & 15)) & 1)

/* After a branch back */
static void check_idle(h8_t *c)
{
   h8_idle_t *idle  = &c->idle;
   const UINT32 now = c->time + (UINT32)c->states;

   if (     idle->known && !idle->spoiled && idle->pc == c->pc && idle->ccr == c->ccr && idle->written == idle->written_before
         && !memcmp(idle->er, c->er, sizeof(c->er)))
   {
      const int length = (int)(now - idle->time);

      idle->time    = now;
      idle->written = 0;
      if (!c->check_irq && c->states < c->wanted)
      {
         /* The last pass can't be the one that the run ends in */
         const int skipped = (c->wanted - 1 - c->states) / length * length;
         c->states        += skipped;
         idle->time       += (UINT32)skipped;
      }
      return;
   }
   memcpy(idle->er, c->er, sizeof(c->er));
   idle->pc      = c->pc;
   idle->ccr     = c->ccr;
   idle->time    = now;
   idle->known   = true;
   idle->spoiled = false;
   idle->written_before = idle->written;
   idle->written        = 0;
}

/* @type of @bits, whose highest is @msb */
#define ARITHMETIC(bits, type, msb) \
static INLINE void nzv##bits(h8_t *c, type v) \
{ \
   c->ccr = (UINT8)((c->ccr & ~(H8_FLAG_N | H8_FLAG_Z | H8_FLAG_V)) | (v & (msb) ? H8_FLAG_N : 0) | (v ? 0 : H8_FLAG_Z)); \
} \
static type add##bits(h8_t *c, type a, type b) \
{ \
   const type r = (type)(a + b); \
   const UINT32 carries = ((UINT32)a & b) | (((UINT32)a | b) & ~(UINT32)r);     /* out of each bit */ \
   UINT32 f     = c->ccr & ~(UINT32)(H8_FLAG_N | H8_FLAG_V | H8_FLAG_Z | H8_FLAG_C | H8_FLAG_H); \
   if (carries & ((msb) >> 4)) f |= H8_FLAG_H; \
   if (carries & (msb))        f |= H8_FLAG_C; \
   if (~((UINT32)a ^ b) & ((UINT32)a ^ r) & (msb)) f |= H8_FLAG_V; \
   if (!r)                     f |= H8_FLAG_Z; \
   if (r & (msb))              f |= H8_FLAG_N; \
   c->ccr = (UINT8)f; \
   return r; \
} \
static type sub##bits(h8_t *c, type a, type b) \
{ \
   const type r = (type)(a - b); \
   const UINT32 borrows = (~(UINT32)a & b) | ((~(UINT32)a | b) & (UINT32)r); \
   UINT32 f     = c->ccr & ~(UINT32)(H8_FLAG_N | H8_FLAG_V | H8_FLAG_Z | H8_FLAG_C | H8_FLAG_H); \
   if (borrows & ((msb) >> 4)) f |= H8_FLAG_H; \
   if (borrows & (msb))        f |= H8_FLAG_C; \
   if (((UINT32)a ^ b) & ((UINT32)a ^ r) & (msb)) f |= H8_FLAG_V; \
   if (!r)                     f |= H8_FLAG_Z; \
   if (r & (msb))              f |= H8_FLAG_N; \
   c->ccr = (UINT8)f; \
   return r; \
} \
static type inc##bits(h8_t *c, type a, type b) \
{ \
   const type r = (type)(a + b); \
   nzv##bits(c, r); \
   if (~((UINT32)a ^ b) & ((UINT32)a ^ r) & (msb)) c->ccr |= H8_FLAG_V; \
   return r; \
} \
static type dec##bits(h8_t *c, type a, type b) \
{ \
   const type r = (type)(a - b); \
   nzv##bits(c, r); \
   if (((UINT32)a ^ b) & ((UINT32)a ^ r) & (msb)) c->ccr |= H8_FLAG_V; \
   return r; \
} \
/* shll, shal, shlr, shar, rotxl, rotl, rotxr and rotr */ \
static type shift##bits(h8_t *c, int kind, type v) \
{ \
   const UINT32 extend = c->ccr & H8_FLAG_C; \
   const bool right    = (kind & 2) != 0; \
   const UINT32 out    = right ? v & 1 : (v & (msb)) != 0; \
   type r              = right ? (type)(v >> 1) : (type)((UINT32)v << 1); \
   switch (kind) \
   { \
      case 3: r |= v & (msb);                        break; \
      case 4: r |= extend;                           break; \
      case 5: r |= out;                              break; \
      case 6: r |= extend ? (msb) : 0;               break; \
      case 7: r |= out ? (msb) : 0;                  break; \
   } \
   nzv##bits(c, r); \
   c->ccr = (UINT8)((c->ccr & ~H8_FLAG_C) | out); \
   if (kind == 1 && ((v ^ r) & (msb))) c->ccr |= H8_FLAG_V; \
   return r; \
}

ARITHMETIC(8, UINT8, 0x80u)
ARITHMETIC(16, UINT16, 0x8000u)
ARITHMETIC(32, UINT32, 0x80000000u)

/* With the carry. Z is only cleared. */
static UINT8 addx(h8_t *c, UINT8 a, UINT8 b)
{
   const unsigned carry = c->ccr & H8_FLAG_C;
   const unsigned r     = a + b + carry;
   unsigned f           = c->ccr & ~(unsigned)(H8_FLAG_N | H8_FLAG_V | H8_FLAG_C | H8_FLAG_H);

   if (((a & 0xF) + (b & 0xF) + carry) & 0x10)
      f |= H8_FLAG_H;
   if (r & 0xFF)
      f &= ~(unsigned)H8_FLAG_Z;
   if (r & 0x80)
      f |= H8_FLAG_N;
   if (~(a ^ b) & (a ^ r) & 0x80)
      f |= H8_FLAG_V;
   if (r & 0x100)
      f |= H8_FLAG_C;
   c->ccr = (UINT8)f;
   return (UINT8)r;
}

static UINT8 subx(h8_t *c, UINT8 a, UINT8 b)
{
   const unsigned carry = c->ccr & H8_FLAG_C;
   const unsigned r     = (unsigned)a - b - carry;
   unsigned f           = c->ccr & ~(unsigned)(H8_FLAG_N | H8_FLAG_V | H8_FLAG_C | H8_FLAG_H);

   if (((a & 0xFu) - (b & 0xFu) - carry) & 0x10)
      f |= H8_FLAG_H;
   if (r & 0xFF)
      f &= ~(unsigned)H8_FLAG_Z;
   if (r & 0x80)
      f |= H8_FLAG_N;
   if ((a ^ b) & (a ^ r) & 0x80)
      f |= H8_FLAG_V;
   if (r & 0x100)
      f |= H8_FLAG_C;
   c->ccr = (UINT8)f;
   return (UINT8)r;
}

/******************************************************************************
 Bits
******************************************************************************/

enum { BSET = 0, BNOT, BCLR, BTST, BOR, BIOR, BXOR, BIXOR, BAND, BIAND, BLD, BILD, BST, BIST };

/* @op and @lo: the instruction's bytes. @reg: what is in the register that has the number of the bit, for those
 * that have one. False if it is none of these. */
static bool decode_bit(UINT8 op, UINT8 lo, UINT8 reg, int *kind, int *bit)
{
   const int inverted = lo >> 7;

   *bit = (lo >> 4) & 7;
   switch (op)
   {
      case 0x60: case 0x61: case 0x62: case 0x63:
         *kind = BSET + (op & 3);
         *bit  = reg & 7;
         return true;
      case 0x70: case 0x71: case 0x72: case 0x73:
         *kind = BSET + (op & 3);
         return true;
      case 0x74: case 0x75: case 0x76: case 0x77:
         *kind = BOR + (op & 3) * 2 + inverted;
         return true;
      case 0x67:
         *kind = BST + inverted;
         return true;
   }
   return false;
}

/* True if @value is to be written back */
static bool bit_op(h8_t *c, int kind, int bit, UINT8 *value)
{
   const UINT8 mask = (UINT8)(1 << bit);
   bool set         = (*value & mask) != 0;

   switch (kind)
   {
      case BSET:
         *value |= mask;
         return true;
      case BNOT:
         *value ^= mask;
         return true;
      case BCLR:
         *value &= (UINT8)~mask;
         return true;
      case BST: case BIST:
         if (((c->ccr & H8_FLAG_C) != 0) == (kind == BST))
            *value |= mask;
         else
            *value &= (UINT8)~mask;
         return true;
      case BTST:
         c->ccr = (UINT8)(set ? c->ccr & ~H8_FLAG_Z : c->ccr | H8_FLAG_Z);
         return false;
   }
   /* the others work on C, every second one with the bit inverted */
   if (kind & 1)
      set = !set;
   switch (kind & ~1)
   {
      case BOR:
         if (set)
            c->ccr |= H8_FLAG_C;
         break;
      case BXOR:
         if (set)
            c->ccr ^= H8_FLAG_C;
         break;
      case BAND:
         if (!set)
            c->ccr &= (UINT8)~H8_FLAG_C;
         break;
      case BLD:
         c->ccr = (UINT8)((c->ccr & ~H8_FLAG_C) | (set ? H8_FLAG_C : 0));
         break;
   }
   return false;
}

/******************************************************************************
 Instructions
******************************************************************************/

static void execute_6a6b(h8_t *c, UINT16 op)
{
   const int r = op & 15;
   const bool word = (op & 0x0100) != 0;
   UINT32 a;
   switch (op & 0xF0)
   {
   case 0x00: case 0x80: a = abs16(c, fetch(c)); break;
   case 0x20: case 0xA0: a = MASK(fetch32(c)); break;
   default:
      return;
   }
   if (op & 0x80)
   {
      if (word) { const UINT16 v = get16(c, r); nzv16(c, v); write16(c, a, v); }
      else { const UINT8 v = get8(c, r); nzv8(c, v); write8(c, a, v); }
   }
   else
   {
      if (word) { const UINT16 v = read16(c, a); nzv16(c, v); set16(c, r, v); }
      else { const UINT8 v = read8(c, a); nzv8(c, v); set8(c, r, v); }
   }
}

/* 7C/7D: bit instructions on @erd; 7E/7F: on @aa:8. 7C and 7E only test. */
static void execute_7c7f(h8_t *c, UINT16 op)
{
   const UINT16 op2 = fetch(c);
   const UINT8 hi = (UINT8)(op >> 8);
   const UINT32 a = hi <= 0x7D ? c->er[(op >> 4) & 7] : abs8(c, (UINT8)op);
   int kind, bit;
   UINT8 v;

   if (!decode_bit((UINT8)(op2 >> 8), (UINT8)op2, get8(c, (op2 >> 4) & 15), &kind, &bit))
      return;
   v = read8(c, a);
   if (bit_op(c, kind, bit, &v) && (hi & 1))
      write8(c, a, v);
}

static void execute_bit(h8_t *c, UINT8 hi, UINT8 lo)
{
   int kind, bit;

   if (decode_bit(hi, lo, get8(c, lo >> 4), &kind, &bit))
   {
      UINT8 v = get8(c, lo & 15);
      if (bit_op(c, kind, bit, &v))
         set8(c, lo & 15, v);
   }
}

static void execute_01(h8_t *c, UINT16 op)
{
   switch (op)
   {
   case 0x0100:   /* mov.l */
   {
      const UINT16 op2 = fetch(c);
      const int r = op2 & 7, er = (op2 >> 4) & 7;
      UINT32 a = 0;
      switch (op2 & 0xFF00)
      {
      case 0x6900: a = c->er[er]; break;
      case 0x6B00:
         a = (op2 & 0x20) ? MASK(fetch32(c)) : abs16(c, fetch(c));
         break;
      case 0x6D00:
         if (op2 & 0x80) { c->er[er] -= 4; a = c->er[er]; }
         else { a = c->er[er]; }
         c->states += 2;
         break;
      case 0x6F00: a = c->er[er] + (UINT32)(INT32)(INT16)fetch(c); break;
      case 0x7800:
      {
         const UINT16 op3 = fetch(c);
         const int r3    = op3 & 7;
         a               = fetch32(c);
         a              += c->er[er];
         if (op3 & 0x80) { const UINT32 v = c->er[r3]; nzv32(c, v); write32(c, a, v); }
         else { const UINT32 v = read32(c, a); nzv32(c, v); c->er[r3] = v; }
         return;
      }
      default:
         return;
      }
      if (op2 & 0x80) { const UINT32 v = c->er[r]; nzv32(c, v); write32(c, a, v); }
      else
      {
         const UINT32 v = read32(c, a);
         if ((op2 & 0xFF00) == 0x6D00) c->er[er] += 4;
         nzv32(c, v);
         c->er[r] = v;
      }
      return;
   }
   case 0x0140:   /* ldc/stc.w ccr */
   {
      const UINT16 op2 = fetch(c);
      const int er = (op2 >> 4) & 7;
      UINT32 a = 0;
      bool postinc = false;
      switch (op2 & 0xFF00)
      {
      case 0x6900: a = c->er[er]; break;
      case 0x6B00: a = (op2 & 0x20) ? MASK(fetch32(c)) : abs16(c, fetch(c)); break;
      case 0x6D00:
         if (op2 & 0x80) { c->er[er] -= 2; a = c->er[er]; }
         else { a = c->er[er]; postinc = true; }
         break;
      case 0x6F00: a = c->er[er] + (UINT32)(INT32)(INT16)fetch(c); break;
      case 0x7800:
      {
         const UINT16 op3 = fetch(c);
         a = c->er[er] + (fetch32(c));
         if (op3 & 0x80) write16(c, a, (UINT16)(c->ccr << 8));
         else { c->ccr = (UINT8)(read16(c, a) >> 8); c->check_irq = true; }
         return;
      }
      default:
         return;
      }
      if (op2 & 0x80) write16(c, a, (UINT16)(c->ccr << 8));
      else
      {
         c->ccr = (UINT8)(read16(c, a) >> 8);
         c->check_irq = true;
         if (postinc) c->er[er] += 2;
      }
      return;
   }
   case 0x0180:   /* sleep */
      c->sleeping = true;
      c->check_irq = true;
      return;
   case 0x01C0:   /* mulxs */
   {
      const UINT16 op2 = fetch(c);
      const int rs = (op2 >> 4) & 15, rd = op2 & 15;
      if ((op2 & 0xFF00) == 0x5000)
      {
         const UINT16 v = (UINT16)((INT16)(INT8)get16(c, rd) * (INT16)((INT8)get8(c, rs)));
         c->ccr = (UINT8)((c->ccr & ~(H8_FLAG_N | H8_FLAG_Z)) | (v & 0x8000 ? H8_FLAG_N : 0) | (v ? 0 : H8_FLAG_Z));
         set16(c, rd, v);
         c->states += 22;
      }
      else if ((op2 & 0xFF00) == 0x5200)
      {
         const UINT32 v = (UINT32)((INT32)((INT16)c->er[rd & 7]) * (INT32)((INT16)get16(c, rs)));
         c->ccr = (UINT8)((c->ccr & ~(H8_FLAG_N | H8_FLAG_Z)) | (v & 0x80000000 ? H8_FLAG_N : 0) | (v ? 0 : H8_FLAG_Z));
         c->er[rd & 7] = v;
         c->states += 38;
      }
      return;
   }
   case 0x01D0:   /* divxs */
   {
      const UINT16 op2 = fetch(c);
      const int rs = (op2 >> 4) & 15, rd = op2 & 15;
      c->ccr &= ~(H8_FLAG_Z | H8_FLAG_N);
      if ((op2 & 0xFF00) == 0x5100)
      {
         const INT32 p = (INT16)get16(c, rd), d = (INT8)get8(c, rs);
         c->states    += 22;
         if (!d) c->ccr |= H8_FLAG_Z;
         else
         {
            const INT32 q = p / d, r = p % d;
            if (q < 0) c->ccr |= H8_FLAG_N;
            set16(c, rd, (UINT16)((q & 0xFF) | ((r & 0xFF) << 8)));
         }
      }
      else if ((op2 & 0xFF00) == 0x5300)
      {
         const INT64 p = (INT32)c->er[rd & 7], d = (INT16)get16(c, rs);
         c->states    += 38;
         if (!d) c->ccr |= H8_FLAG_Z;
         else
         {
            const INT64 q = p / d, r = p % d;
            if (q < 0) c->ccr |= H8_FLAG_N;
            c->er[rd & 7] = (UINT32)((q & 0xFFFF) | ((r & 0xFFFF) << 16));
         }
      }
      return;
   }
   case 0x01F0:   /* or/xor/and.l ers,erd */
   {
      const UINT16 op2 = fetch(c);
      const int ers = (op2 >> 4) & 7, erd = op2 & 7;
      UINT32 v;
      switch (op2 & 0xFF00)
      {
      case 0x6400: v = c->er[erd] | c->er[ers]; break;
      case 0x6500: v = c->er[erd] ^ c->er[ers]; break;
      case 0x6600: v = c->er[erd] & c->er[ers]; break;
      default:
         return;
      }
      nzv32(c, v);
      c->er[erd] = v;
      return;
   }
   default:
      return;
   }
}

static void execute(h8_t *c, UINT16 op)
{
   const UINT8 hi = (UINT8)(op >> 8), lo = (UINT8)op;
   const int rs = (lo >> 4) & 15, rd = lo & 15;
   const int ers = (lo >> 4) & 7, erd = lo & 7;
   int r;

   switch (hi)
   {
   case 0x00: return;   /* nop */
   case 0x01: execute_01(c, op); return;
   case 0x02: if ((lo & 0xF0) == 0) set8(c, rd, c->ccr); return;   /* stc ccr,rd */
   case 0x03: if ((lo & 0xF0) == 0) { c->ccr = get8(c, rd); c->check_irq = true; } return;   /* ldc rs,ccr */
   case 0x04: c->ccr |= lo; c->check_irq = true; return;   /* orc */
   case 0x05: c->ccr ^= lo; c->check_irq = true; return;   /* xorc */
   case 0x06: c->ccr &= lo; c->check_irq = true; return;   /* andc */
   case 0x07: c->ccr = lo; c->check_irq = true; return;   /* ldc #,ccr */
   case 0x08: set8(c, rd, add8(c, get8(c, rd), get8(c, rs))); return;
   case 0x09: set16(c, rd, add16(c, get16(c, rd), get16(c, rs))); return;
   case 0x0A:
      if ((lo & 0xF0) == 0x00) set8(c, rd, inc8(c, get8(c, rd), 1));
      else if ((lo & 0x88) == 0x80) c->er[erd] = add32(c, c->er[erd], c->er[ers]);
      return;
   case 0x0B:
      switch (lo & 0xF0)
      {
      case 0x00: c->er[erd] += 1; break;   /* adds #1 */
      case 0x50: set16(c, rd, inc16(c, get16(c, rd), 1)); break;
      case 0x70: c->er[erd] = inc32(c, c->er[erd], 1); break;
      case 0x80: c->er[erd] += 2; break;
      case 0x90: c->er[erd] += 4; break;
      case 0xD0: set16(c, rd, inc16(c, get16(c, rd), 2)); break;
      case 0xF0: c->er[erd] = inc32(c, c->er[erd], 2); break;
      }
      return;
   case 0x0C: { const UINT8 v = get8(c, rs); nzv8(c, v); set8(c, rd, v); return; }
   case 0x0D: { const UINT16 v = get16(c, rs); nzv16(c, v); set16(c, rd, v); return; }
   case 0x0E: set8(c, rd, addx(c, get8(c, rd), get8(c, rs))); return;
   case 0x0F:
      if ((lo & 0xF0) == 0x00)   /* daa */
      {
         const UINT8 v = get8(c, rd);
         UINT8 adj = 0;
         if (c->ccr & H8_FLAG_C)
         {
            if (c->ccr & H8_FLAG_H) { if ((v & 0xF0) <= 0x30 && (v & 0x0F) <= 3) adj = 0x66; }
            else if ((v & 0xF0) <= 0x20) adj = (v & 0x0F) <= 9 ? 0x60 : 0x66;
         }
         else
         {
            if (c->ccr & H8_FLAG_H) { if ((v & 0x0F) <= 3) adj = (v & 0xF0) <= 0x90 ? 0x06 : 0x66; }
            else if ((v & 0x0F) <= 9) adj = (v & 0xF0) <= 0x90 ? 0x00 : 0x60;
            else adj = (v & 0xF0) <= 0x80 ? 0x06 : 0x66;
         }
         set8(c, rd, add8(c, v, adj));
      }
      else if ((lo & 0x88) == 0x80) { const UINT32 v = c->er[ers]; nzv32(c, v); c->er[erd] = v; }
      return;
   case 0x10: case 0x11: case 0x12: case 0x13:
   {
      const int kind = (hi - 0x10) * 2 + ((lo >> 7) & 1);
      switch ((lo >> 4) & 7)
      {
      case 0: set8(c, rd, shift8(c, kind, get8(c, rd))); break;
      case 1: set16(c, rd, shift16(c, kind, get16(c, rd))); break;
      case 3: c->er[erd] = shift32(c, kind, c->er[erd]); break;
      }
      return;
   }
   case 0x14: { const UINT8 v = get8(c, rd) | get8(c, rs); nzv8(c, v); set8(c, rd, v); return; }
   case 0x15: { const UINT8 v = get8(c, rd) ^ get8(c, rs); nzv8(c, v); set8(c, rd, v); return; }
   case 0x16: { const UINT8 v = get8(c, rd) & get8(c, rs); nzv8(c, v); set8(c, rd, v); return; }
   case 0x17:
      switch (lo & 0xF0)
      {
      case 0x00: { const UINT8 v = (UINT8)(~get8(c, rd)); nzv8(c, v); set8(c, rd, v); break; }
      case 0x10: { const UINT16 v = (UINT16)(~get16(c, rd)); nzv16(c, v); set16(c, rd, v); break; }
      case 0x30: { const UINT32 v = ~c->er[erd]; nzv32(c, v); c->er[erd] = v; break; }
      case 0x50: { const UINT16 v = (UINT8)get16(c, rd); nzv16(c, v); set16(c, rd, v); break; }
      case 0x70: { const UINT32 v = (UINT16)c->er[erd]; nzv32(c, v); c->er[erd] = v; break; }
      case 0x80: set8(c, rd, sub8(c, 0, get8(c, rd))); break;
      case 0x90: set16(c, rd, sub16(c, 0, get16(c, rd))); break;
      case 0xB0: c->er[erd] = sub32(c, 0, c->er[erd]); break;
      case 0xD0: { const UINT16 v = (UINT16)(INT16)(INT8)get16(c, rd); nzv16(c, v); set16(c, rd, v); break; }
      case 0xF0: { const UINT32 v = (UINT32)(INT32)(INT16)c->er[erd]; nzv32(c, v); c->er[erd] = v; break; }
      }
      return;
   case 0x18: set8(c, rd, sub8(c, get8(c, rd), get8(c, rs))); return;
   case 0x19: set16(c, rd, sub16(c, get16(c, rd), get16(c, rs))); return;
   case 0x1A:
      if ((lo & 0xF0) == 0x00) set8(c, rd, dec8(c, get8(c, rd), 1));
      else if ((lo & 0x88) == 0x80) c->er[erd] = sub32(c, c->er[erd], c->er[ers]);
      return;
   case 0x1B:
      switch (lo & 0xF0)
      {
      case 0x00: c->er[erd] -= 1; break;
      case 0x50: set16(c, rd, dec16(c, get16(c, rd), 1)); break;
      case 0x70: c->er[erd] = dec32(c, c->er[erd], 1); break;
      case 0x80: c->er[erd] -= 2; break;
      case 0x90: c->er[erd] -= 4; break;
      case 0xD0: set16(c, rd, dec16(c, get16(c, rd), 2)); break;
      case 0xF0: c->er[erd] = dec32(c, c->er[erd], 2); break;
      }
      return;
   case 0x1C: sub8(c, get8(c, rd), get8(c, rs)); return;
   case 0x1D: sub16(c, get16(c, rd), get16(c, rs)); return;
   case 0x1E: set8(c, rd, subx(c, get8(c, rd), get8(c, rs))); return;
   case 0x1F:
      if ((lo & 0xF0) == 0x00)   /* das */
      {
         const UINT8 v = get8(c, rd);
         UINT8 adj = 0;
         if (c->ccr & H8_FLAG_C)
         {
            if (c->ccr & H8_FLAG_H) { if ((v & 0xF0) >= 0x60 && (v & 0x0F) >= 6) adj = 0x9A; }
            else if ((v & 0xF0) >= 0x70 && (v & 0x0F) <= 9) adj = 0xA0;
         }
         else if ((c->ccr & H8_FLAG_H) && (v & 0xF0) <= 0x80 && (v & 0x0F) >= 6)
            adj = 0xFA;
         set8(c, rd, add8(c, v, adj));
      }
      else if ((lo & 0x88) == 0x80) sub32(c, c->er[erd], c->er[ers]);
      return;
   case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
   case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
      c->states += 2;
      if (condition(c, hi & 15))
      {
         c->pc = MASK(c->pc + (UINT32)(INT32)(INT8)lo);
         if (c->skips && (lo & 0x80))
            check_idle(c);
      }
      return;
   case 0x50: set16(c, rd, (UINT16)((UINT8)get16(c, rd) * get8(c, rs))); c->states += 22; return;   /* mulxu.b */
   case 0x51:   /* divxu.b */
   {
      const UINT16 p = get16(c, rd);
      const UINT8 d  = get8(c, rs);
      c->states     += 22;
      c->ccr &= ~(H8_FLAG_Z | H8_FLAG_N);
      if (d & 0x80) c->ccr |= H8_FLAG_N;
      if (!d) c->ccr |= H8_FLAG_Z;
      else set16(c, rd, (UINT16)(((p / d) & 0xFF) | (((p % d) & 0xFF) << 8)));
      return;
   }
   case 0x52: c->er[erd] = (UINT32)(UINT16)c->er[erd] * get16(c, rs); c->states += 38; return;   /* mulxu.w */
   case 0x53:   /* divxu.w */
   {
      const UINT32 p = c->er[erd];
      const UINT16 d = get16(c, rs);
      c->states     += 38;
      c->ccr &= ~(H8_FLAG_Z | H8_FLAG_N);
      if (d & 0x8000) c->ccr |= H8_FLAG_N;
      if (!d) c->ccr |= H8_FLAG_Z;
      else c->er[erd] = ((p / d) & 0xFFFF) | (((p % d) & 0xFFFF) << 16);
      return;
   }
   case 0x54: c->pc = pop_pc(c); c->states += 2; return;   /* rts */
   case 0x55: push_pc(c, c->pc); c->pc = MASK(c->pc + (UINT32)(INT32)(INT8)lo); return;   /* bsr */
   case 0x56:   /* rte */
   {
      const UINT16 w = read16(c, c->er[7]);
      UINT32 pc      = read16(c, c->er[7] + 2);
      c->ccr         = (UINT8)(w >> 8);
      if (c->wide)
         pc |= (UINT32)(w & 0xFF) << 16;
      c->er[7] += 4;
      c->pc = MASK(pc);
      c->states += 2;
      c->check_irq = true;
      return;
   }
   case 0x57: interrupt(c, 8 + ((lo >> 4) & 3)); return;   /* trapa */
   case 0x58:
   {
      const UINT16 disp = fetch(c);
      if (condition(c, lo >> 4))
         c->pc = MASK(c->pc + (UINT32)(INT32)(INT16)disp);
      c->states += 2;
      return;
   }
   case 0x59: c->pc = MASK(c->er[ers]); c->states += 2; return;   /* jmp @ern */
   case 0x5A: { const UINT16 w = fetch(c); c->pc = MASK(((UINT32)lo << 16) | w); c->states += 2; return; }
   case 0x5B: c->pc = c->wide ? (read32(c, lo) & 0xFFFFFF) : read16(c, lo); c->states += 2; return;
   case 0x5C: { const UINT16 disp = fetch(c); push_pc(c, c->pc); c->pc = MASK(c->pc + (UINT32)(INT32)(INT16)disp); c->states += 2; return; }
   case 0x5D: push_pc(c, c->pc); c->pc = MASK(c->er[ers]); return;   /* jsr @ern */
   case 0x5E: { const UINT16 w = fetch(c); push_pc(c, c->pc); c->pc = MASK(((UINT32)lo << 16) | w); return; }
   case 0x5F: { const UINT32 t = c->wide ? (read32(c, lo) & 0xFFFFFF) : read16(c, lo); push_pc(c, c->pc); c->pc = t; return; }
   case 0x60: case 0x61: case 0x62: case 0x63: case 0x67:
   case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
      execute_bit(c, hi, lo);
      return;
   case 0x64: { const UINT16 v = get16(c, rd) | get16(c, rs); nzv16(c, v); set16(c, rd, v); return; }
   case 0x65: { const UINT16 v = get16(c, rd) ^ get16(c, rs); nzv16(c, v); set16(c, rd, v); return; }
   case 0x66: { const UINT16 v = get16(c, rd) & get16(c, rs); nzv16(c, v); set16(c, rd, v); return; }
   case 0x68:
      if (lo & 0x80) { const UINT8 v = get8(c, rd); nzv8(c, v); write8(c, c->er[ers], v); }
      else { const UINT8 v = read8(c, c->er[ers]); nzv8(c, v); set8(c, rd, v); }
      return;
   case 0x69:
      if (lo & 0x80) { const UINT16 v = get16(c, rd); nzv16(c, v); write16(c, c->er[ers], v); }
      else { const UINT16 v = read16(c, c->er[ers]); nzv16(c, v); set16(c, rd, v); }
      return;
   case 0x6A: case 0x6B:
      execute_6a6b(c, op);
      return;
   case 0x6C:
      if (lo & 0x80) { const UINT8 v = get8(c, rd); nzv8(c, v); c->er[ers] -= 1; write8(c, c->er[ers], v); }
      else { const UINT8 v = read8(c, c->er[ers]); c->er[ers] += 1; nzv8(c, v); set8(c, rd, v); }
      c->states += 2;
      return;
   case 0x6D:
      if (lo & 0x80) { const UINT16 v = get16(c, rd); nzv16(c, v); c->er[ers] -= 2; write16(c, c->er[ers], v); }
      else { const UINT16 v = read16(c, c->er[ers]); c->er[ers] += 2; nzv16(c, v); set16(c, rd, v); }
      c->states += 2;
      return;
   case 0x6E:
   {
      const UINT32 a = c->er[ers] + (UINT32)(INT32)(INT16)fetch(c);
      if (lo & 0x80) { const UINT8 v = get8(c, rd); nzv8(c, v); write8(c, a, v); }
      else { const UINT8 v = read8(c, a); nzv8(c, v); set8(c, rd, v); }
      return;
   }
   case 0x6F:
   {
      const UINT32 a = c->er[ers] + (UINT32)(INT32)(INT16)fetch(c);
      if (lo & 0x80) { const UINT16 v = get16(c, rd); nzv16(c, v); write16(c, a, v); }
      else { const UINT16 v = read16(c, a); nzv16(c, v); set16(c, rd, v); }
      return;
   }
   case 0x78:   /* @(d:24,ers) */
   {
      const UINT16 op2 = fetch(c);
      const UINT32 a   = fetch32(c) + c->er[ers];
      r = op2 & 15;
      switch (op2 & 0xFFF0)
      {
      case 0x6A20: { const UINT8 v = read8(c, a); nzv8(c, v); set8(c, r, v); break; }
      case 0x6AA0: { const UINT8 v = get8(c, r); nzv8(c, v); write8(c, a, v); break; }
      case 0x6B20: { const UINT16 v = read16(c, a); nzv16(c, v); set16(c, r, v); break; }
      case 0x6BA0: { const UINT16 v = get16(c, r); nzv16(c, v); write16(c, a, v); break; }
      }
      return;
   }
   case 0x79:
   {
      const UINT16 imm = fetch(c);
      switch (lo & 0xF0)
      {
      case 0x00: nzv16(c, imm); set16(c, rd, imm); break;
      case 0x10: set16(c, rd, add16(c, get16(c, rd), imm)); break;
      case 0x20: sub16(c, get16(c, rd), imm); break;
      case 0x30: set16(c, rd, sub16(c, get16(c, rd), imm)); break;
      case 0x40: { const UINT16 v = get16(c, rd) | imm; nzv16(c, v); set16(c, rd, v); break; }
      case 0x50: { const UINT16 v = get16(c, rd) ^ imm; nzv16(c, v); set16(c, rd, v); break; }
      case 0x60: { const UINT16 v = get16(c, rd) & imm; nzv16(c, v); set16(c, rd, v); break; }
      }
      return;
   }
   case 0x7A:
   {
      const UINT32 imm = fetch32(c);
      switch (lo & 0xF0)
      {
      case 0x00: nzv32(c, imm); c->er[erd] = imm; break;
      case 0x10: c->er[erd] = add32(c, c->er[erd], imm); break;
      case 0x20: sub32(c, c->er[erd], imm); break;
      case 0x30: c->er[erd] = sub32(c, c->er[erd], imm); break;
      case 0x40: { const UINT32 v = c->er[erd] | imm; nzv32(c, v); c->er[erd] = v; break; }
      case 0x50: { const UINT32 v = c->er[erd] ^ imm; nzv32(c, v); c->er[erd] = v; break; }
      case 0x60: { const UINT32 v = c->er[erd] & imm; nzv32(c, v); c->er[erd] = v; break; }
      }
      return;
   }
   case 0x7B:   /* eepmov */
   {
      fetch(c);   /* 598F */
      if (lo == 0x5C)
      {
         while (get8(c, 12))
         {
            write8(c, c->er[6], read8(c, c->er[5]));
            c->er[5] += 1; c->er[6] += 1;
            set8(c, 12, (UINT8)(get8(c, 12) - 1));
         }
      }
      else
      {
         while (get16(c, 4))
         {
            write8(c, c->er[6], read8(c, c->er[5]));
            c->er[5] += 1; c->er[6] += 1;
            set16(c, 4, (UINT16)(get16(c, 4) - 1));
         }
      }
      return;
   }
   case 0x7C: case 0x7D: case 0x7E: case 0x7F:
      execute_7c7f(c, op);
      return;
   default:
      break;
   }

   /* the 8-bit immediate and @aa:8 forms */
   r = hi & 15;
   switch (hi >> 4)
   {
   case 0x2: { const UINT8 v = read8(c, abs8(c, lo)); nzv8(c, v); set8(c, r, v); return; }
   case 0x3: { const UINT8 v = get8(c, r); nzv8(c, v); write8(c, abs8(c, lo), v); return; }
   case 0x8: set8(c, r, add8(c, get8(c, r), lo)); return;
   case 0x9: set8(c, r, addx(c, get8(c, r), lo)); return;
   case 0xA: sub8(c, get8(c, r), lo); return;
   case 0xB: set8(c, r, subx(c, get8(c, r), lo)); return;
   case 0xC: { const UINT8 v = get8(c, r) | lo; nzv8(c, v); set8(c, r, v); return; }
   case 0xD: { const UINT8 v = get8(c, r) ^ lo; nzv8(c, v); set8(c, r, v); return; }
   case 0xE: { const UINT8 v = get8(c, r) & lo; nzv8(c, v); set8(c, r, v); return; }
   case 0xF: nzv8(c, lo); set8(c, r, lo); return;
   }
}


/******************************************************************************
 Interface
******************************************************************************/

int h8_run(h8_t *c, int states)
{
   c->states = 0;
   c->wanted = states;
   while (c->states < c->wanted)
   {
      c->before = c->states;
      if (c->check_irq)
      {
         const int vector = c->bus.take_irq(c->bus.object, c->ccr);
         if (vector >= 0)
         {
            c->sleeping = false;
            interrupt(c, vector);
         }
         else
            c->check_irq = false;
      }
      if (c->sleeping)
      {
         c->states = c->wanted;
         c->before = c->states - 1;
         break;
      }
      execute(c, fetch(c));
   }
   c->time += (UINT32)c->states;
   return c->states;
}

void h8_init(h8_t *c, const h8_bus_t *bus, const UINT8 *rom, UINT32 rom_size, bool wide)
{
   memset(c, 0, sizeof(*c));
   c->bus            = *bus;
   c->rom            = rom;
   c->rom_size       = rom ? rom_size : 0;
   c->wide           = wide;
   c->mask           = wide ? 0xFFFFFF : 0xFFFF;
   c->exception_mask = H8_FLAG_I;
}

void h8_reset(h8_t *c)
{
   memset(c->er, 0, sizeof(c->er));
   c->ccr       = H8_FLAG_I;
   c->sleeping  = false;
   c->check_irq = true;
   c->pc        = load_vector(c, 0);
}
