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
 * R4650.c
 *
 * See R4650.h.
 *
 * Based on original work by Aaron Giles and others in MAME. Portions Copyright (c) Aaron Giles, used under the
 * BSD 3-Clause License.
 */

#include <math.h>
#include <stddef.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "OSD/Logger.h"
#include "R4650.h"
#include "R4650Jit.h"

enum { EXC_INT = 0, EXC_ADEL = 4, EXC_ADES = 5, EXC_SYS = 8, EXC_BP = 9, EXC_RI = 10, EXC_CPU = 11, EXC_OV = 12, EXC_TR = 13 };
enum { C0_BADVADDR = 8, C0_COUNT = 9, C0_COMPARE = 11, C0_STATUS = 12, C0_CAUSE = 13, C0_EPC = 14, C0_PRID = 15, C0_CONFIG = 16, C0_ERROREPC = 30 };
#define SR_IE  0x00000001
#define SR_EXL 0x00000002
#define SR_ERL 0x00000004
#define SR_KSU 0x00000018
#define SR_BEV 0x00400000
#define SR_FR  0x04000000
#define SR_CU1 0x20000000

#define RS     ((op >> 21) & 31)
#define RT     ((op >> 16) & 31)
#define RD     ((op >> 11) & 31)
#define SHIFT  ((op >> 6) & 31)
#define SIMM   ((UINT32)(INT32)(INT16)op)
#define UIMM   (op & 0xFFFF)
#define SX(v)  ((UINT64)(INT64)(INT32)(v))

#define NOW(c) ((c)->time + (UINT64)(INT64)((c)->requested - (c)->cycles))

#define LEAVE(c) ((c)->stop = R4650_LEAVE)

/* It can have been a program */
#ifdef R4650_JIT
#define WRITTEN(c, addr, size) \
   if ((c)->jit) \
      r4650_jit_written(c, addr, size)
#else
#define WRITTEN(c, addr, size) ((void)0)
#endif

/******************************************************************************
 Exceptions
******************************************************************************/

static void take_exception(r4650_t *c, UINT32 code, UINT32 unit)
{
   UINT32 cause = (c->cp0[C0_CAUSE] & 0xFF00) | (code << 2) | (unit << 28);

   c->idle.spoiled = true;
   if (c->cp0[C0_STATUS] & SR_EXL)
      cause |= c->cp0[C0_CAUSE] & 0x80000000;
   else
   {
      c->cp0[C0_EPC] = c->this_pc;
      if (c->this_delay)
      {
         c->cp0[C0_EPC] -= 4;
         cause          |= 0x80000000;
      }
      c->cp0[C0_STATUS] |= SR_EXL;
   }
   c->cp0[C0_CAUSE] = cause;
   c->pc            = (c->cp0[C0_STATUS] & SR_BEV ? 0xBFC00200 : 0x80000000) + 0x180;
   c->next_pc       = c->pc + 4;
   c->in_delay      = false;
}

static void address_error(r4650_t *c, UINT32 addr, UINT32 code)
{
   c->cp0[C0_BADVADDR] = addr;
   take_exception(c, code, 0);
}

static void check_irqs(r4650_t *c)
{
   const UINT32 sr = c->cp0[C0_STATUS];
   const UINT32 ip = (c->cp0[C0_CAUSE] | c->lines) & 0xFC00;
   const bool take = (ip & sr) && (sr & (SR_IE | SR_EXL | SR_ERL)) == SR_IE;

   if (take && c->in_delay)             /* after the delay slot */
      return;
   c->check_irq = false;
   if (!take)
      return;
   c->this_pc    = c->pc;
   c->this_delay = false;
   take_exception(c, EXC_INT, 0);
}

void r4650_set_irq(r4650_t *c, unsigned line, bool state)
{
   if (state)
      c->lines |= 0x400u << line;
   else
      c->lines &= ~(0x400u << line);
   c->check_irq = true;
   LEAVE(c);
}

/******************************************************************************
 Memory
******************************************************************************/

#define PAGE(pages, addr) (c->pages[(addr) >> 16])
#define WORD(page, addr)  ((page)[((addr) & 0xFFFF) >> 2])

/* What a wait can't be in */
#define READ_OUTSIDE(addr) \
   if (c->idle.watched && !c->steady(c->bus->object, addr)) \
      c->idle.spoiled = true

static INLINE UINT32 fetch(r4650_t *c, UINT32 addr)
{
   const UINT32 *page;

   addr &= c->mask;
   page  = PAGE(read_page, addr);
   return page ? WORD(page, addr) : bus_read32(c->bus, addr);
}

static INLINE UINT8 load8(r4650_t *c, UINT32 addr)
{
   const UINT32 *page;
   UINT8 v;

   addr &= c->mask;
   page  = PAGE(read_page, addr);
   if (page)
      return (UINT8)(WORD(page, addr) >> ((~addr & 3) * 8));
   v = bus_read8(c->bus, addr);
   READ_OUTSIDE(addr);
   return v;
}

/* False, and an exception, if the address isn't aligned */
static INLINE bool load16(r4650_t *c, UINT32 addr, UINT16 *v)
{
   const UINT32 *page;

   if (addr & 1)
   {
      address_error(c, addr, EXC_ADEL);
      return false;
   }
   addr &= c->mask;
   page  = PAGE(read_page, addr);
   if (page)
      *v = (UINT16)(WORD(page, addr) >> ((~addr & 2) * 8));
   else
   {
      *v = bus_read16(c->bus, addr);
      READ_OUTSIDE(addr);
   }
   return true;
}

static INLINE bool load32(r4650_t *c, UINT32 addr, UINT32 *v)
{
   const UINT32 *page;

   if (addr & 3)
   {
      address_error(c, addr, EXC_ADEL);
      return false;
   }
   addr &= c->mask;
   page  = PAGE(read_page, addr);
   if (page)
      *v = WORD(page, addr);
   else
   {
      *v = bus_read32(c->bus, addr);
      READ_OUTSIDE(addr);
   }
   return true;
}

static bool load64(r4650_t *c, UINT32 addr, UINT64 *v)
{
   const UINT32 *page;

   if (addr & 7)
   {
      address_error(c, addr, EXC_ADEL);
      return false;
   }
   addr &= c->mask;
   page  = PAGE(read_page, addr);
   if (page)
      *v = ((UINT64)WORD(page, addr) << 32) | WORD(page, addr + 4);
   else
   {
      const UINT64 high = bus_read32(c->bus, addr);
      *v                = (high << 32) | bus_read32(c->bus, addr + 4);
      c->idle.spoiled   = true;
   }
   return true;
}

static INLINE void store8(r4650_t *c, UINT32 addr, UINT8 v)
{
   UINT32 *page;

   addr &= c->mask;
   page  = PAGE(write_page, addr);
   if (page)
   {
      const unsigned shift = (~addr & 3) * 8;
      const UINT32 word    = (WORD(page, addr) & ~((UINT32)0xFF << shift)) | ((UINT32)v << shift);
      c->idle.spoiled     |= word != WORD(page, addr);
      WORD(page, addr)     = word;
      WRITTEN(c, addr, 1);
   }
   else
   {
      bus_write8(c->bus, addr, v);
      c->idle.spoiled = true;
   }
}

static INLINE void store16(r4650_t *c, UINT32 addr, UINT16 v)
{
   UINT32 *page;

   if (addr & 1)
   {
      address_error(c, addr, EXC_ADES);
      return;
   }
   addr &= c->mask;
   page  = PAGE(write_page, addr);
   if (page)
   {
      const unsigned shift = (~addr & 2) * 8;
      const UINT32 word    = (WORD(page, addr) & ~((UINT32)0xFFFF << shift)) | ((UINT32)v << shift);
      c->idle.spoiled     |= word != WORD(page, addr);
      WORD(page, addr)     = word;
      WRITTEN(c, addr, 2);
   }
   else
   {
      bus_write16(c->bus, addr, v);
      c->idle.spoiled = true;
   }
}

static INLINE bool store32(r4650_t *c, UINT32 addr, UINT32 v)
{
   UINT32 *page;

   if (addr & 3)
   {
      address_error(c, addr, EXC_ADES);
      return false;
   }
   addr &= c->mask;
   page  = PAGE(write_page, addr);
   if (page)
   {
      c->idle.spoiled |= v != WORD(page, addr);
      WORD(page, addr) = v;
      WRITTEN(c, addr, 4);
   }
   else
   {
      bus_write32(c->bus, addr, v);
      c->idle.spoiled = true;
   }
   return true;
}

static bool store64(r4650_t *c, UINT32 addr, UINT64 v)
{
   UINT32 *page;

   if (addr & 7)
   {
      address_error(c, addr, EXC_ADES);
      return false;
   }
   addr           &= c->mask;
   page            = PAGE(write_page, addr);
   c->idle.spoiled = true;
   if (page)
   {
      WORD(page, addr)     = (UINT32)(v >> 32);
      WORD(page, addr + 4) = (UINT32)v;
      WRITTEN(c, addr, 8);
   }
   else
   {
      bus_write32(c->bus, addr, (UINT32)(v >> 32));
      bus_write32(c->bus, addr + 4, (UINT32)v);
   }
   return true;
}

void r4650_map(r4650_t *c, UINT32 start, UINT32 size, UINT32 *words, bool writable)
{
   UINT32 i;

   for (i = 0; i < size; i += 0x10000)
   {
      c->read_page[(start + i) >> 16]  = words + i / 4;
      c->write_page[(start + i) >> 16] = writable ? words + i / 4 : NULL;
   }
#ifdef R4650_JIT
   r4650_jit_flush(c);
#endif
}

/******************************************************************************
 The System Coprocessor
******************************************************************************/

static void update_compare(r4650_t *c)
{
   const UINT64 since = NOW(c) - c->count_base;
   const UINT32 left  = c->cp0[C0_COMPARE] - (UINT32)(since / 2);

   c->compare_time = NOW(c) + 2 * (left ? (UINT64)left : (UINT64)1 << 32) - (since & 1);
   LEAVE(c);
}

static UINT32 get_cop0(const r4650_t *c, unsigned reg)
{
   if (reg == C0_COUNT)
      return (UINT32)((NOW(c) - c->count_base) / 2);
   if (reg == C0_CAUSE)
      return c->cp0[C0_CAUSE] | c->lines;
   return c->cp0[reg];
}

static void set_cop0(r4650_t *c, unsigned reg, UINT32 v)
{
   switch (reg)
   {
      case C0_COUNT:
         c->count_base = NOW(c) - 2 * (UINT64)v;
         update_compare(c);
         break;
      case C0_COMPARE:
         c->cp0[C0_COMPARE] = v;
         c->cp0[C0_CAUSE]  &= ~0x8000u;
         update_compare(c);
         break;
      case C0_STATUS:
         if ((v & SR_KSU) && !(v & (SR_EXL | SR_ERL)))
            DebugLog("R4650: user mode at %08X\n", c->this_pc);
         c->cp0[C0_STATUS] = v;
         c->check_irq      = true;
         LEAVE(c);
         break;
      case C0_CAUSE:
         c->cp0[C0_CAUSE] = (c->cp0[C0_CAUSE] & ~0x0300u) | (v & 0x0300);
         c->check_irq     = true;
         LEAVE(c);
         break;
      case C0_PRID: case C0_BADVADDR:
         break;
      default:
         c->cp0[reg] = v;
         break;
   }
}

static void execute_cop0(r4650_t *c, UINT32 op)
{
   if (op == 0x42000020)                /* WAIT, which is what it says */
      return;
   c->idle.spoiled = true;
   if (RS >= 0x10)
   {
      switch (op & 0x3F)
      {
         case 0x18:                     /* ERET */
            if (c->cp0[C0_STATUS] & SR_ERL)
            {
               c->pc              = c->cp0[C0_ERROREPC];
               c->cp0[C0_STATUS] &= ~(UINT32)SR_ERL;
            }
            else
            {
               c->pc              = c->cp0[C0_EPC];
               c->cp0[C0_STATUS] &= ~(UINT32)SR_EXL;
            }
            c->next_pc   = c->pc + 4;
            c->in_delay  = false;
            c->linked    = false;
            c->check_irq = true;
            LEAVE(c);
            break;
         case 0x01: case 0x02: case 0x06: case 0x08: case 0x20:       /* for a TLB */
            break;
         default:
            take_exception(c, EXC_RI, 0);
            break;
      }
   }
   else if (RS == 0 || RS == 1)
   {
      if (RT)
         c->r[RT] = SX(get_cop0(c, RD));
   }
   else if (RS == 4 || RS == 5)
      set_cop0(c, RD, (UINT32)c->r[RT]);
   else
      take_exception(c, EXC_RI, 0);
}

/******************************************************************************
 The FPU
******************************************************************************/

typedef union { UINT32 u; float f; } bits32_t;
typedef union { UINT64 u; double f; } bits64_t;

static INLINE UINT32 get_f32(const r4650_t *c, unsigned n)
{
   if (c->cp0[C0_STATUS] & SR_FR)
      return (UINT32)c->f[n];
   return (UINT32)(c->f[n & ~1u] >> (32 * (n & 1)));
}

static INLINE void set_f32(r4650_t *c, unsigned n, UINT32 v)
{
   const bool full      = (c->cp0[C0_STATUS] & SR_FR) != 0;
   const unsigned shift = full ? 0 : 32 * (n & 1);
   UINT64 *f            = &c->f[full ? n : n & ~1u];

   *f = (*f & ~((UINT64)0xFFFFFFFF << shift)) | ((UINT64)v << shift);
}

#define F64(n) (c->f[c->cp0[C0_STATUS] & SR_FR ? (n) : (n) & ~1u])

static INLINE float get_single(const r4650_t *c, unsigned n)
{
   bits32_t b;
   b.u = get_f32(c, n);
   return b.f;
}

static INLINE void set_single(r4650_t *c, unsigned n, float v)
{
   bits32_t b;
   b.f = v;
   set_f32(c, n, b.u);
}

static INLINE double get_double(const r4650_t *c, unsigned n)
{
   bits64_t b;
   b.u = F64(n);
   return b.f;
}

static INLINE void set_double(r4650_t *c, unsigned n, double v)
{
   bits64_t b;
   b.f    = v;
   F64(n) = b.u;
}

/* A result. With FS set one that is too small to be a normal number is 0, or the smallest of these if it is rounded that
 * way. Games have it set, and count on it: a value that fades out is soon 0, and not slow for the host all the time. */
#define FCR_FS 0x01000000

static INLINE UINT32 flush(UINT32 fcr31, bool is_negative, UINT32 smallest)
{
   return (fcr31 & 3) == (is_negative ? 3u : 2u) ? smallest : 0;
}

static INLINE void put_single(r4650_t *c, unsigned n, float v)
{
   bits32_t b;

   b.f    = v;
   if (!(b.u & 0x7F800000) && (b.u & 0x7FFFFF) && (c->fcr31 & FCR_FS))
      b.u = (b.u & 0x80000000) | flush(c->fcr31, b.u >> 31 != 0, 0x00800000);
   set_f32(c, n, b.u);
}

static INLINE void put_double(r4650_t *c, unsigned n, double v)
{
   bits64_t b;
   UINT32 high;

   b.f    = v;
   high   = (UINT32)(b.u >> 32);
   if (!(high & 0x7FF00000) && (b.u << 1) && (c->fcr31 & FCR_FS))
      b.u = (UINT64)((high & 0x80000000) | flush(c->fcr31, high >> 31 != 0, 0x00100000)) << 32;
   F64(n) = b.u;
}

/* @mode: to the nearest, and the even one of two, towards 0, up and down. What does not fit is as x86 has it. */
static INT64 to_integer(double v, unsigned mode)
{
   double r;

   if (!(v >= -9223372036854775808.0 && v < 9223372036854775808.0))
      return (INT64)((UINT64)1 << 63);
   if (mode == 1)
      return (INT64)v;
   if (mode == 2)
      return (INT64)ceil(v);
   r = floor(v);
   if (mode == 0)
   {
      const double rest = v - r;
      if (rest > 0.5 || (rest == 0.5 && ((INT64)r & 1)))
         r += 1.0;
   }
   return (INT64)r;
}

static bool fpu_usable(r4650_t *c)
{
   if (c->cp0[C0_STATUS] & SR_CU1)
      return true;
   take_exception(c, EXC_CPU, 1);
   return false;
}

static void branch(r4650_t *c, UINT32 op, bool taken, bool likely);

/* All but the branches, if the FPU can be used. False for what is not an instruction. */
static bool compute(r4650_t *c, UINT32 op)
{
   const unsigned ft       = RT;
   const unsigned fs       = RD;
   const unsigned fd       = SHIFT;
   const unsigned format   = RS;
   const unsigned function = op & 0x3F;

   c->idle.spoiled = true;
   switch (format)
   {
      case 0x00:                        /* MFC1 */
         if (ft)
            c->r[ft] = SX(get_f32(c, fs));
         return true;
      case 0x01:                        /* DMFC1 */
         if (ft)
            c->r[ft] = F64(fs);
         return true;
      case 0x02:                        /* CFC1 */
         if (ft)
            c->r[ft] = SX(fs == 31 ? c->fcr31 : fs == 0 ? 0x2200 : 0);
         return true;
      case 0x04:                        /* MTC1 */
         set_f32(c, fs, (UINT32)c->r[ft]);
         return true;
      case 0x05:                        /* DMTC1 */
         F64(fs) = c->r[ft];
         return true;
      case 0x06:                        /* CTC1 */
         if (fs == 31)
            c->fcr31 = (UINT32)c->r[ft];
         return true;
   }

   if (function >= 0x30 && (format == 0x10 || format == 0x11))         /* C.cond */
   {
      const double a       = format == 0x10 ? get_single(c, fs) : get_double(c, fs);
      const double b       = format == 0x10 ? get_single(c, ft) : get_double(c, ft);
      const bool unordered = a != a || b != b;

      if (unordered ? (function & 1) != 0 : ((function & 2) && a == b) || ((function & 4) && a < b))
         c->fcr31 |= 0x800000;
      else
         c->fcr31 &= ~0x800000u;
      return true;
   }
   if (format == 0x10)
   {
      const float a = get_single(c, fs);
      const float b = get_single(c, ft);

      switch (function)
      {
         case 0x00: put_single(c, fd, a + b);                      return true;
         case 0x01: put_single(c, fd, a - b);                      return true;
         case 0x02: put_single(c, fd, a * b);                      return true;
         case 0x03: put_single(c, fd, a / b);                      return true;
         case 0x04: set_single(c, fd, (float)sqrt(a));             return true;
         case 0x05: set_single(c, fd, (float)fabs(a));             return true;
         case 0x06: set_f32(c, fd, get_f32(c, fs));                return true;
         case 0x07: set_single(c, fd, -a);                         return true;
         case 0x08: case 0x09: case 0x0A: case 0x0B:
            F64(fd) = (UINT64)to_integer(a, function & 3);
            return true;
         case 0x0C: case 0x0D: case 0x0E: case 0x0F:
            set_f32(c, fd, (UINT32)to_integer(a, function & 3));
            return true;
         case 0x21: set_double(c, fd, a);                          return true;
         case 0x24: set_f32(c, fd, (UINT32)to_integer(a, c->fcr31 & 3)); return true;
         case 0x25: F64(fd) = (UINT64)to_integer(a, c->fcr31 & 3); return true;
      }
   }
   else if (format == 0x11)
   {
      const double a = get_double(c, fs);
      const double b = get_double(c, ft);

      switch (function)
      {
         case 0x00: put_double(c, fd, a + b);                      return true;
         case 0x01: put_double(c, fd, a - b);                      return true;
         case 0x02: put_double(c, fd, a * b);                      return true;
         case 0x03: put_double(c, fd, a / b);                      return true;
         case 0x04: set_double(c, fd, sqrt(a));                    return true;
         case 0x05: set_double(c, fd, fabs(a));                    return true;
         case 0x06: F64(fd) = F64(fs);                             return true;
         case 0x07: set_double(c, fd, -a);                         return true;
         case 0x08: case 0x09: case 0x0A: case 0x0B:
            F64(fd) = (UINT64)to_integer(a, function & 3);
            return true;
         case 0x0C: case 0x0D: case 0x0E: case 0x0F:
            set_f32(c, fd, (UINT32)to_integer(a, function & 3));
            return true;
         case 0x20: put_single(c, fd, (float)a);                   return true;
         case 0x24: set_f32(c, fd, (UINT32)to_integer(a, c->fcr31 & 3)); return true;
         case 0x25: F64(fd) = (UINT64)to_integer(a, c->fcr31 & 3); return true;
      }
   }
   else if (format == 0x14 && function == 0x20)
   {
      set_single(c, fd, (float)(INT32)get_f32(c, fs));
      return true;
   }
   else if (format == 0x14 && function == 0x21)
   {
      set_double(c, fd, (INT32)get_f32(c, fs));
      return true;
   }
   else if (format == 0x15 && function == 0x20)
   {
      set_single(c, fd, (float)(INT64)F64(fs));
      return true;
   }
   else if (format == 0x15 && function == 0x21)
   {
      set_double(c, fd, (double)(INT64)F64(fs));
      return true;
   }
   return false;
}

static void execute_cop1(r4650_t *c, UINT32 op)
{
   c->idle.spoiled = true;
   if (!fpu_usable(c))
      return;
   if (RS == 0x08)                      /* BC1F, BC1T, BC1FL, BC1TL */
      branch(c, op, ((c->fcr31 >> 23) & 1) == (RT & 1), (RT & 2) != 0);
   else if (!compute(c, op))
      take_exception(c, EXC_RI, 0);
}

/******************************************************************************
 Branches
******************************************************************************/

/* How many cycles there are to skip at a branch back, whose own is still to be counted */
static UINT64 cycles_left(const r4650_t *c)
{
   const UINT64 now  = NOW(c);
   const UINT64 left = c->cycles > 1 ? (UINT64)(c->cycles - 1) : 0;

   if (c->compare_time <= now)
      return 0;
   return MIN(left, c->compare_time - now - 1);
}

static UINT32 *find_word(r4650_t *c, UINT32 **pages, UINT32 addr)
{
   UINT32 *page = pages[(addr & c->mask) >> 16];

   return page && !(addr & 3) ? &WORD(page, addr) : NULL;
}

/*
 * Final Furlong waits for the picture in a loop that calls a function for each pass:
 *
 *    while (!flag)
 *       seed = seed * 5 + 1;
 *
 * What the seed is after so many passes can be told without them. It is the same as if they had been run, in
 * the registers as well.
 */
#define SEED_CYCLES 15                  /* of a pass */

static bool skip_seeds(r4650_t *c)
{
   static const UINT32 loop[6][2] =     /* instructions, and which bits of them have to be so */
   {
      { 0x0C000000, 0xFC000000 },       /* JAL   next_seed */
      { 0x00000000, 0xFFFFFFFF },       /* NOP */
      { 0x3C020000, 0xFFFF0000 },       /* LUI   v0, flag */
      { 0x8C420000, 0xFFFF0000 },       /* LW    v0, flag(v0) */
      { 0x1040FFFB, 0xFFFFFFFF },       /* BEQ   v0, zero, loop */
      { 0x00000000, 0xFFFFFFFF }        /* NOP */
   };
   static const UINT32 next_seed[9][2] =
   {
      { 0x3C030000, 0xFFFF0000 },       /* LUI   v1, seed */
      { 0x8C630000, 0xFFFF0000 },       /* LW    v1, seed(v1) */
      { 0x00031080, 0xFFFFFFFF },       /* SLL   v0, v1, 2 */
      { 0x00431021, 0xFFFFFFFF },       /* ADDU  v0, v0, v1 */
      { 0x24420001, 0xFFFFFFFF },       /* ADDIU v0, v0, 1 */
      { 0x3C010000, 0xFFFF0000 },       /* LUI   at, seed */
      { 0xAC220000, 0xFFFF0000 },       /* SW    v0, seed(at) */
      { 0x03E00008, 0xFFFFFFFF },       /* JR    ra */
      { 0x00000000, 0xFFFFFFFF }        /* NOP */
   };
   const UINT32 *words, *function, *flag;
   UINT32 *from, *to;
   const UINT32 start = c->this_pc - 16;
   UINT32 factor      = 5;              /* of so many passes, as a power of two: seed * factor + added */
   UINT32 added       = 1;
   UINT32 seed, target;
   UINT64 left;
   int i;

   if ((start & 0xFFFF) > 0x10000 - sizeof(loop) / 2 || !(words = find_word(c, c->read_page, start)))
      return false;
   for (i = 0; i < 6; i++)
      if ((words[i] & loop[i][1]) != loop[i][0])
         return false;
   target = (start & 0xF0000000) | ((words[0] & 0x03FFFFFF) << 2);
   if ((target & 0xFFFF) > 0x10000 - sizeof(next_seed) / 2 || !(function = find_word(c, c->read_page, target)))
      return false;
   for (i = 0; i < 9; i++)
      if ((function[i] & next_seed[i][1]) != next_seed[i][0])
         return false;
   from = find_word(c, c->read_page, (function[0] << 16) + (UINT32)(INT32)(INT16)function[1]);
   to   = find_word(c, c->write_page, (function[5] << 16) + (UINT32)(INT32)(INT16)function[6]);
   flag = find_word(c, c->read_page, (words[2] << 16) + (UINT32)(INT32)(INT16)words[3]);
   if (!from || from != to || !flag || from == flag)
      return false;

   /* The flag can have been set since this pass has read it */
   left = *flag ? 0 : cycles_left(c) / SEED_CYCLES;
   if (!left)
      return true;
   c->cycles -= (int)left * SEED_CYCLES;
   /* The last pass leaves the seed before it in a register */
   seed = *from;
   for (left--; left; left >>= 1)
   {
      if (left & 1)
         seed  = seed * factor + added;
      added    = added * factor + added;
      factor  *= factor;
   }
   c->r[3]         = SX(seed);
   *to             = seed * 5 + 1;
   c->idle.spoiled = true;
   return true;
}

/* At a branch back. A loop that is not idle is looked at less and less. */
static void check_idle(r4650_t *c)
{
   r4650_idle_t *idle = &c->idle;

   if (c->this_pc != idle->pc)
   {
      idle->pc      = c->this_pc;
      idle->wait    = 4;
      idle->tries   = 0;
      idle->watched = false;
      idle->found   = false;
      idle->seeds   = false;
      return;
   }
   if (idle->seeds)
   {
      idle->seeds   = skip_seeds(c);
      return;
   }
   if (idle->wait)
   {
      idle->wait--;
      return;
   }
   if (idle->watched)
   {
      if (     !idle->spoiled && !c->check_irq && idle->hi == c->hi && idle->lo == c->lo
            && !memcmp(idle->r, c->r, sizeof(c->r)))
      {
         const UINT64 length = NOW(c) - idle->time;
         const UINT64 left   = cycles_left(c);

         idle->found = true;
         idle->tries = 0;
         c->cycles  -= (int)(left / length * length);
      }
      else if (++idle->tries >= 3)
      {
         idle->found   = false;
         idle->watched = false;
         idle->wait    = 1u << (2 * idle->tries < 24 ? 2 * idle->tries : 24);
         idle->seeds   = skip_seeds(c);
         if (idle->seeds)
            idle->wait = 0;
         return;
      }
   }
   idle->watched = true;
   idle->spoiled = false;
   idle->time    = NOW(c);
   idle->hi      = c->hi;
   idle->lo      = c->lo;
   memcpy(idle->r, c->r, sizeof(c->r));
}

static INLINE void jump(r4650_t *c, UINT32 target)
{
   c->next_pc  = target;
   c->in_delay = true;
}

static INLINE void branch_to(r4650_t *c, UINT32 target)
{
   jump(c, target);
   if (target <= c->this_pc)
      check_idle(c);
}

/* With @likely the delay slot is only executed if it is taken */
static INLINE void branch(r4650_t *c, UINT32 op, bool taken, bool likely)
{
   if (taken)
      branch_to(c, c->this_pc + 4 + (SIMM << 2));
   else if (likely)
   {
      c->pc       = c->next_pc;
      c->next_pc += 4;
   }
   else
      c->in_delay = true;
}

/******************************************************************************
 Integers
******************************************************************************/

static void multiply64(UINT64 a, UINT64 b, UINT64 *high, UINT64 *low)
{
   const UINT64 a0  = (UINT32)a;
   const UINT64 a1  = a >> 32;
   const UINT64 b0  = (UINT32)b;
   const UINT64 b1  = b >> 32;
   const UINT64 p00 = a0 * b0;
   const UINT64 p01 = a0 * b1;
   const UINT64 p10 = a1 * b0;
   const UINT64 mid = (p00 >> 32) + (UINT32)p01 + (UINT32)p10;

   *low  = (mid << 32) | (UINT32)p00;
   *high = a1 * b1 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

static void set_product(r4650_t *c, UINT64 p)
{
   c->lo = SX((UINT32)p);
   c->hi = SX((UINT32)(p >> 32));
}

static void divide(r4650_t *c, UINT32 op)
{
   const UINT64 a = c->r[RS];
   const UINT64 b = c->r[RT];

   switch (op & 0x3F)
   {
      case 0x1A:                        /* DIV */
         if ((UINT32)a == 0x80000000 && (UINT32)b == 0xFFFFFFFF)
         {
            c->lo = SX(0x80000000);
            c->hi = 0;
         }
         else if ((UINT32)b)
         {
            c->lo = SX((INT32)a / (INT32)b);
            c->hi = SX((INT32)a % (INT32)b);
         }
         c->cycles -= 35;
         break;
      case 0x1B:                        /* DIVU */
         if ((UINT32)b)
         {
            c->lo = SX((UINT32)a / (UINT32)b);
            c->hi = SX((UINT32)a % (UINT32)b);
         }
         c->cycles -= 35;
         break;
      case 0x1E:                        /* DDIV */
         if (a == (UINT64)1 << 63 && b == ~(UINT64)0)
         {
            c->lo = a;
            c->hi = 0;
         }
         else if (b)
         {
            c->lo = (UINT64)((INT64)a / (INT64)b);
            c->hi = (UINT64)((INT64)a % (INT64)b);
         }
         c->cycles -= 67;
         break;
      default:                          /* DDIVU */
         if (b)
         {
            c->lo = a / b;
            c->hi = a % b;
         }
         c->cycles -= 67;
         break;
   }
}

/* MAD, MADU and MUL, which are IDT's */
static void execute_idt(r4650_t *c, UINT32 op)
{
   const UINT32 a = (UINT32)c->r[RS];
   const UINT32 b = (UINT32)c->r[RT];
   const UINT64 sum = ((UINT64)(UINT32)c->hi << 32) | (UINT32)c->lo;

   switch (op & 0x1F)
   {
      case 0x00:
         set_product(c, sum + (UINT64)((INT64)(INT32)a * (INT32)b));
         break;
      case 0x01:
         set_product(c, sum + (UINT64)a * b);
         break;
      case 0x02:
         if (RD)
            c->r[RD] = SX(a * b);
         break;
      default:
         take_exception(c, EXC_RI, 0);
         return;
   }
   c->cycles -= 3;
}

/* A result goes to r[0] as well, which is cleared after every instruction */
#define SET(reg, v)   (c->r[reg] = (v)); break
#define SET32(reg, v) (c->r[reg] = SX(v)); break
#define TRAP(cond)    if (cond) take_exception(c, EXC_TR, 0); break

static INLINE void execute_special(r4650_t *c, UINT32 op)
{
   const UINT64 a = c->r[RS];
   const UINT64 b = c->r[RT];
   UINT64 v;

   switch (op & 0x3F)
   {
      case 0x00: SET32(RD, (UINT32)b << SHIFT);                    /* SLL */
      case 0x02: SET32(RD, (UINT32)b >> SHIFT);                    /* SRL */
      case 0x03: SET32(RD, (INT32)b >> SHIFT);                     /* SRA */
      case 0x04: SET32(RD, (UINT32)b << (a & 31));                 /* SLLV */
      case 0x06: SET32(RD, (UINT32)b >> (a & 31));                 /* SRLV */
      case 0x07: SET32(RD, (INT32)b >> (a & 31));                  /* SRAV */
      case 0x08:                                                   /* JR */
         jump(c, (UINT32)a);
         break;
      case 0x09:                                                   /* JALR */
         jump(c, (UINT32)a);
         SET32(RD, c->this_pc + 8);
      case 0x0C:                                                   /* SYSCALL */
         take_exception(c, EXC_SYS, 0);
         break;
      case 0x0D:                                                   /* BREAK */
         take_exception(c, EXC_BP, 0);
         break;
      case 0x0F:                                                   /* SYNC */
         break;
      case 0x10: SET(RD, c->hi);                                   /* MFHI */
      case 0x11:                                                   /* MTHI */
         c->hi = a;
         break;
      case 0x12: SET(RD, c->lo);                                   /* MFLO */
      case 0x13:                                                   /* MTLO */
         c->lo = a;
         break;
      case 0x14: SET(RD, b << (a & 63));                           /* DSLLV */
      case 0x16: SET(RD, b >> (a & 63));                           /* DSRLV */
      case 0x17: SET(RD, (UINT64)((INT64)b >> (a & 63)));          /* DSRAV */
      case 0x18:                                                   /* MULT */
         set_product(c, (UINT64)((INT64)(INT32)a * (INT32)b));
         c->cycles -= 3;
         break;
      case 0x19:                                                   /* MULTU */
         set_product(c, (UINT64)(UINT32)a * (UINT32)b);
         c->cycles -= 3;
         break;
      case 0x1C:                                                   /* DMULT */
         multiply64(a, b, &c->hi, &c->lo);
         if ((INT64)a < 0)
            c->hi -= b;
         if ((INT64)b < 0)
            c->hi -= a;
         c->cycles -= 7;
         break;
      case 0x1D:                                                   /* DMULTU */
         multiply64(a, b, &c->hi, &c->lo);
         c->cycles -= 7;
         break;
      case 0x1A: case 0x1B: case 0x1E: case 0x1F:
         divide(c, op);
         break;
      case 0x20:                                                   /* ADD */
         v = SX((UINT32)a + (UINT32)b);
         if (~(a ^ b) & (a ^ v) & 0x80000000)
         {
            take_exception(c, EXC_OV, 0);
            break;
         }
         SET(RD, v);
      case 0x21: SET32(RD, (UINT32)a + (UINT32)b);                 /* ADDU */
      case 0x22:                                                   /* SUB */
         v = SX((UINT32)a - (UINT32)b);
         if ((a ^ b) & (a ^ v) & 0x80000000)
         {
            take_exception(c, EXC_OV, 0);
            break;
         }
         SET(RD, v);
      case 0x23: SET32(RD, (UINT32)a - (UINT32)b);                 /* SUBU */
      case 0x24: SET(RD, a & b);                                   /* AND */
      case 0x25: SET(RD, a | b);                                   /* OR */
      case 0x26: SET(RD, a ^ b);                                   /* XOR */
      case 0x27: SET(RD, ~(a | b));                                /* NOR */
      case 0x2A: SET(RD, (INT64)a < (INT64)b);                     /* SLT */
      case 0x2B: SET(RD, a < b);                                   /* SLTU */
      case 0x2C:                                                   /* DADD */
         v = a + b;
         if ((INT64)(~(a ^ b) & (a ^ v)) < 0)
         {
            take_exception(c, EXC_OV, 0);
            break;
         }
         SET(RD, v);
      case 0x2D: SET(RD, a + b);                                   /* DADDU */
      case 0x2E:                                                   /* DSUB */
         v = a - b;
         if ((INT64)((a ^ b) & (a ^ v)) < 0)
         {
            take_exception(c, EXC_OV, 0);
            break;
         }
         SET(RD, v);
      case 0x2F: SET(RD, a - b);                                   /* DSUBU */
      case 0x30: TRAP((INT64)a >= (INT64)b);                       /* TGE */
      case 0x31: TRAP(a >= b);                                     /* TGEU */
      case 0x32: TRAP((INT64)a < (INT64)b);                        /* TLT */
      case 0x33: TRAP(a < b);                                      /* TLTU */
      case 0x34: TRAP(a == b);                                     /* TEQ */
      case 0x36: TRAP(a != b);                                     /* TNE */
      case 0x38: SET(RD, b << SHIFT);                              /* DSLL */
      case 0x3A: SET(RD, b >> SHIFT);                              /* DSRL */
      case 0x3B: SET(RD, (UINT64)((INT64)b >> SHIFT));             /* DSRA */
      case 0x3C: SET(RD, b << (SHIFT + 32));                       /* DSLL32 */
      case 0x3E: SET(RD, b >> (SHIFT + 32));                       /* DSRL32 */
      case 0x3F: SET(RD, (UINT64)((INT64)b >> (SHIFT + 32)));      /* DSRA32 */
      default:
         take_exception(c, EXC_RI, 0);
         break;
   }
}

static void execute_regimm(r4650_t *c, UINT32 op)
{
   const INT64 a   = (INT64)c->r[RS];
   const INT64 imm = (INT16)op;
   const unsigned function = RT;

   switch (function)
   {
      case 0x10: case 0x11: case 0x12: case 0x13:                  /* and link */
         c->r[31] = SX(c->this_pc + 8);
         /* fall through */
      case 0x00: case 0x01: case 0x02: case 0x03:                  /* BLTZ, BGEZ, BLTZL, BGEZL */
         branch(c, op, (a < 0) == !(function & 1), (function & 2) != 0);
         break;
      case 0x08: TRAP(a >= imm);                                   /* TGEI */
      case 0x09: TRAP((UINT64)a >= (UINT64)imm);                   /* TGEIU */
      case 0x0A: TRAP(a < imm);                                    /* TLTI */
      case 0x0B: TRAP((UINT64)a < (UINT64)imm);                    /* TLTIU */
      case 0x0C: TRAP(a == imm);                                   /* TEQI */
      case 0x0E: TRAP(a != imm);                                   /* TNEI */
      default:
         take_exception(c, EXC_RI, 0);
         break;
   }
}

/* The loads and stores of a part of a word, up to or from an address that isn't aligned */
static void execute_part(r4650_t *c, UINT32 op, UINT32 addr)
{
   const UINT64 b   = c->r[RT];
   const UINT32 at4 = addr & ~3u;
   const UINT32 at8 = addr & ~7u;
   unsigned shift;
   UINT64 v64;
   UINT32 v;

   switch (op >> 26)
   {
      case 0x1A:                                                   /* LDL */
         shift = 8 * (addr & 7);
         if (load64(c, at8, &v64))
            c->r[RT] = (b & ~(~(UINT64)0 << shift)) | (v64 << shift);
         break;
      case 0x1B:                                                   /* LDR */
         shift = 8 * (~addr & 7);
         if (load64(c, at8, &v64))
            c->r[RT] = (b & ~(~(UINT64)0 >> shift)) | (v64 >> shift);
         break;
      case 0x22:                                                   /* LWL */
         shift = 8 * (addr & 3);
         if (load32(c, at4, &v))
            c->r[RT] = SX(((UINT32)b & ~(~(UINT32)0 << shift)) | (v << shift));
         break;
      case 0x26:                                                   /* LWR */
         shift = 8 * (~addr & 3);
         if (load32(c, at4, &v))
            c->r[RT] = SX(((UINT32)b & ~(~(UINT32)0 >> shift)) | (v >> shift));
         break;
      case 0x2A:                                                   /* SWL */
         shift = 8 * (addr & 3);
         if (!shift)
            store32(c, at4, (UINT32)b);
         else if (load32(c, at4, &v))
            store32(c, at4, (v & ~(~(UINT32)0 >> shift)) | ((UINT32)b >> shift));
         break;
      case 0x2E:                                                   /* SWR */
         shift = 8 * (~addr & 3);
         if (!shift)
            store32(c, at4, (UINT32)b);
         else if (load32(c, at4, &v))
            store32(c, at4, (v & ~(~(UINT32)0 << shift)) | ((UINT32)b << shift));
         break;
      case 0x2C:                                                   /* SDL */
         shift = 8 * (addr & 7);
         if (!shift)
            store64(c, at8, b);
         else if (load64(c, at8, &v64))
            store64(c, at8, (v64 & ~(~(UINT64)0 >> shift)) | (b >> shift));
         break;
      case 0x2D:                                                   /* SDR */
         shift = 8 * (~addr & 7);
         if (!shift)
            store64(c, at8, b);
         else if (load64(c, at8, &v64))
            store64(c, at8, (v64 & ~(~(UINT64)0 << shift)) | (b << shift));
         break;
   }
}

static INLINE void execute(r4650_t *c, UINT32 op)
{
   const UINT64 a    = c->r[RS];
   const UINT64 b    = c->r[RT];
   const UINT32 addr = (UINT32)a + SIMM;
   UINT64 v64;
   UINT32 v;
   UINT16 v16;

   switch (op >> 26)
   {
      case 0x00:
         execute_special(c, op);
         break;
      case 0x01:
         execute_regimm(c, op);
         break;
      case 0x02:                                                   /* J */
         branch_to(c, (c->this_pc & 0xF0000000) | ((op & 0x03FFFFFF) << 2));
         break;
      case 0x03:                                                   /* JAL */
         jump(c, (c->this_pc & 0xF0000000) | ((op & 0x03FFFFFF) << 2));
         SET32(31, c->this_pc + 8);
      case 0x04:                                                   /* BEQ, BNE, BLEZ, BGTZ */
         branch(c, op, a == b, false);
         break;
      case 0x05:
         branch(c, op, a != b, false);
         break;
      case 0x06:
         branch(c, op, (INT64)a <= 0, false);
         break;
      case 0x07:
         branch(c, op, (INT64)a > 0, false);
         break;
      case 0x08:                                                   /* ADDI */
         if (~(a ^ SIMM) & (a ^ addr) & 0x80000000)
         {
            take_exception(c, EXC_OV, 0);
            break;
         }
         SET32(RT, addr);
      case 0x09: SET32(RT, addr);                                  /* ADDIU */
      case 0x0A: SET(RT, (INT64)a < (INT16)op);                    /* SLTI */
      case 0x0B: SET(RT, a < (UINT64)(INT64)(INT16)op);            /* SLTIU */
      case 0x0C: SET(RT, a & UIMM);                                /* ANDI */
      case 0x0D: SET(RT, a | UIMM);                                /* ORI */
      case 0x0E: SET(RT, a ^ UIMM);                                /* XORI */
      case 0x0F: SET32(RT, UIMM << 16);                            /* LUI */
      case 0x10:
         execute_cop0(c, op);
         break;
      case 0x11:
         execute_cop1(c, op);
         break;
      case 0x14:                                                   /* BEQL, BNEL, BLEZL, BGTZL */
         branch(c, op, a == b, true);
         break;
      case 0x15:
         branch(c, op, a != b, true);
         break;
      case 0x16:
         branch(c, op, (INT64)a <= 0, true);
         break;
      case 0x17:
         branch(c, op, (INT64)a > 0, true);
         break;
      case 0x18:                                                   /* DADDI */
         v64 = a + (UINT64)(INT64)(INT16)op;
         if ((INT64)(~(a ^ (UINT64)(INT64)(INT16)op) & (a ^ v64)) < 0)
         {
            take_exception(c, EXC_OV, 0);
            break;
         }
         SET(RT, v64);
      case 0x19: SET(RT, a + (UINT64)(INT64)(INT16)op);            /* DADDIU */
      case 0x1A: case 0x1B: case 0x22: case 0x26: case 0x2A: case 0x2C: case 0x2D: case 0x2E:
         execute_part(c, op, addr);
         break;
      case 0x1C:
         execute_idt(c, op);
         break;
      case 0x20: SET(RT, (UINT64)(INT64)(INT8)load8(c, addr));     /* LB */
      case 0x21:                                                   /* LH */
         if (load16(c, addr, &v16))
            c->r[RT] = (UINT64)(INT64)(INT16)v16;
         break;
      case 0x23:                                                   /* LW */
         if (load32(c, addr, &v))
            c->r[RT] = SX(v);
         break;
      case 0x24: SET(RT, load8(c, addr));                          /* LBU */
      case 0x25:                                                   /* LHU */
         if (load16(c, addr, &v16))
            c->r[RT] = v16;
         break;
      case 0x27:                                                   /* LWU */
         if (load32(c, addr, &v))
            c->r[RT] = v;
         break;
      case 0x28:                                                   /* SB */
         store8(c, addr, (UINT8)b);
         break;
      case 0x29:                                                   /* SH */
         store16(c, addr, (UINT16)b);
         break;
      case 0x2B:                                                   /* SW */
         store32(c, addr, (UINT32)b);
         break;
      case 0x2F: case 0x33:                                        /* CACHE, PREF */
         break;
      case 0x30:                                                   /* LL */
         if (load32(c, addr, &v))
         {
            c->r[RT]        = SX(v);
            c->linked       = true;
            c->idle.spoiled = true;
         }
         break;
      case 0x31:                                                   /* LWC1 */
         if (fpu_usable(c) && load32(c, addr, &v))
            set_f32(c, RT, v);
         break;
      case 0x34:                                                   /* LLD */
         if (load64(c, addr, &v64))
         {
            c->r[RT]        = v64;
            c->linked       = true;
            c->idle.spoiled = true;
         }
         break;
      case 0x35:                                                   /* LDC1 */
         if (fpu_usable(c) && load64(c, addr, &v64))
            F64(RT) = v64;
         break;
      case 0x37:                                                   /* LD */
         if (load64(c, addr, &v64))
            c->r[RT] = v64;
         break;
      case 0x38:                                                   /* SC */
         if (!c->linked)
            c->r[RT] = 0;
         else if (store32(c, addr, (UINT32)b))
            c->r[RT] = 1;
         break;
      case 0x39:                                                   /* SWC1 */
         if (fpu_usable(c))
            store32(c, addr, get_f32(c, RT));
         break;
      case 0x3C:                                                   /* SCD */
         if (!c->linked)
            c->r[RT] = 0;
         else if (store64(c, addr, b))
            c->r[RT] = 1;
         break;
      case 0x3D:                                                   /* SDC1 */
         if (fpu_usable(c))
            store64(c, addr, F64(RT));
         break;
      case 0x3F:                                                   /* SD */
         store64(c, addr, b);
         break;
      case 0x12: case 0x32: case 0x36: case 0x3A: case 0x3E:       /* there is no coprocessor 2 */
         take_exception(c, EXC_CPU, 2);
         break;
      default:
         take_exception(c, EXC_RI, 0);
         break;
   }
}

/******************************************************************************
 The Loop
******************************************************************************/

/* Whatever run() does not do itself */
static void step(r4650_t *c)
{
   const UINT32 pc = c->pc;

   c->this_pc    = pc;
   c->this_delay = c->in_delay;
   c->in_delay   = false;
   c->pc         = c->next_pc;
   c->next_pc   += 4;
   if (pc & 3)
      address_error(c, pc, EXC_ADEL);
   else
      execute(c, fetch(c, pc));
}

#define SPECIAL(function) (0x40 | (function))

/* The memory at an address, if it is there without the bus. If the address isn't aligned step() has to do it. */
#define FIND(pages, align, without) \
   addr = ((UINT32)c->r[RS] + SIMM) & c->mask; \
   if (addr & (align)) \
      goto other; \
   page = c->pages[addr >> 16]; \
   if (!page) \
      goto without

/* What the bus does can take the time, and have the loop left for an interrupt */
#define READ_BUS(read) \
   c->cycles = cycles; \
   v         = read(c->bus, addr); \
   READ_OUTSIDE(addr); \
   stop      = c->stop

#define WRITE_BUS(write, v) \
   c->cycles       = cycles; \
   write(c->bus, addr, v); \
   c->idle.spoiled = true; \
   stop            = c->stop; \
   break

#define PUT(mask, v) \
   word             = (WORD(page, addr) & ~(mask)) | (v); \
   c->idle.spoiled |= word != WORD(page, addr); \
   WORD(page, addr) = word; \
   WRITTEN(c, addr & ~3u, 4); \
   break

#define BRANCH(condition) \
   target = pc + 4 + (SIMM << 2); \
   if (condition) \
      goto taken; \
   delay = true; \
   goto next
#define BRANCH_LIKELY(condition) \
   target = pc + 4 + (SIMM << 2); \
   if (condition) \
      goto taken; \
   after += 4; \
   break

/* What no program counter is with only the bits that are compared, 0xFFFF0003 */
#define NO_CODE 4

/*
 * Until c->cycles is down to c->stop. Nearly all that programs do are the few simple instructions that are here, where
 * the program counters and the cycles don't have to go through memory. None of them can raise an exception, so
 * that only the others, for which all is written back, see where they are.
 */
static void run(r4650_t *c)
{
   const UINT32 *code = NULL;
   UINT32 code_at     = NO_CODE;        /* the address of its 64 KB */
   UINT32 pc          = c->pc;
   UINT32 after       = c->next_pc;
   bool delay         = c->in_delay;
   int cycles         = c->cycles;
   int stop           = c->stop;

   do
   {
      UINT32 op, addr, word, target, v;
      UINT32 *page;

      if ((pc & 0xFFFF0003) != code_at)
      {
         code = pc & 3 ? NULL : PAGE(read_page, pc & c->mask);
         if (!code)
         {
            code_at = NO_CODE;
            goto other;
         }
         code_at = pc & 0xFFFF0000;
      }
      op = WORD(code, pc);
      switch (op >> 26 ? op >> 26 : SPECIAL(op & 0x3F))
      {
         case SPECIAL(0x00): SET32(RD, (UINT32)c->r[RT] << SHIFT);                    /* SLL */
         case SPECIAL(0x02): SET32(RD, (UINT32)c->r[RT] >> SHIFT);                    /* SRL */
         case SPECIAL(0x03): SET32(RD, (INT32)c->r[RT] >> SHIFT);                     /* SRA */
         case SPECIAL(0x04): SET32(RD, (UINT32)c->r[RT] << (c->r[RS] & 31));          /* SLLV */
         case SPECIAL(0x06): SET32(RD, (UINT32)c->r[RT] >> (c->r[RS] & 31));          /* SRLV */
         case SPECIAL(0x07): SET32(RD, (INT32)c->r[RT] >> (c->r[RS] & 31));           /* SRAV */
         case SPECIAL(0x08):                                                          /* JR */
            target = (UINT32)c->r[RS];
            goto jumped;
         case SPECIAL(0x09):                                                          /* JALR */
            target   = (UINT32)c->r[RS];
            c->r[RD] = SX(pc + 8);
            goto jumped;
         case SPECIAL(0x10): SET(RD, c->hi);                                          /* MFHI */
         case SPECIAL(0x12): SET(RD, c->lo);                                          /* MFLO */
         case SPECIAL(0x21): SET32(RD, (UINT32)c->r[RS] + (UINT32)c->r[RT]);          /* ADDU */
         case SPECIAL(0x23): SET32(RD, (UINT32)c->r[RS] - (UINT32)c->r[RT]);          /* SUBU */
         case SPECIAL(0x24): SET(RD, c->r[RS] & c->r[RT]);                            /* AND */
         case SPECIAL(0x25): SET(RD, c->r[RS] | c->r[RT]);                            /* OR */
         case SPECIAL(0x26): SET(RD, c->r[RS] ^ c->r[RT]);                            /* XOR */
         case SPECIAL(0x27): SET(RD, ~(c->r[RS] | c->r[RT]));                         /* NOR */
         case SPECIAL(0x2A): SET(RD, (INT64)c->r[RS] < (INT64)c->r[RT]);              /* SLT */
         case SPECIAL(0x2B): SET(RD, c->r[RS] < c->r[RT]);                            /* SLTU */
         case SPECIAL(0x2D): SET(RD, c->r[RS] + c->r[RT]);                            /* DADDU */
         case 0x01:
            if (RT > 3)
               goto other;
            if (RT & 2)                                                               /* BLTZL, BGEZL */
            {
               BRANCH_LIKELY(((INT64)c->r[RS] < 0) == !(RT & 1));
            }
            BRANCH(((INT64)c->r[RS] < 0) == !(RT & 1));                               /* BLTZ, BGEZ */
         case 0x02:                                                                   /* J */
            target = (pc & 0xF0000000) | ((op & 0x03FFFFFF) << 2);
            goto taken;
         case 0x03:                                                                   /* JAL */
            target   = (pc & 0xF0000000) | ((op & 0x03FFFFFF) << 2);
            c->r[31] = SX(pc + 8);
            goto jumped;
         case 0x04: BRANCH(c->r[RS] == c->r[RT]);                                     /* BEQ, BNE, BLEZ, BGTZ */
         case 0x05: BRANCH(c->r[RS] != c->r[RT]);
         case 0x06: BRANCH((INT64)c->r[RS] <= 0);
         case 0x07: BRANCH((INT64)c->r[RS] > 0);
         case 0x09: SET32(RT, (UINT32)c->r[RS] + SIMM);                               /* ADDIU */
         case 0x0A: SET(RT, (INT64)c->r[RS] < (INT16)op);                             /* SLTI */
         case 0x0B: SET(RT, c->r[RS] < (UINT64)(INT64)(INT16)op);                     /* SLTIU */
         case 0x0C: SET(RT, c->r[RS] & UIMM);                                         /* ANDI */
         case 0x0D: SET(RT, c->r[RS] | UIMM);                                         /* ORI */
         case 0x0E: SET(RT, c->r[RS] ^ UIMM);                                         /* XORI */
         case 0x0F: SET32(RT, UIMM << 16);                                            /* LUI */
         case 0x14: BRANCH_LIKELY(c->r[RS] == c->r[RT]);                              /* BEQL, BNEL, BLEZL, BGTZL */
         case 0x15: BRANCH_LIKELY(c->r[RS] != c->r[RT]);
         case 0x16: BRANCH_LIKELY((INT64)c->r[RS] <= 0);
         case 0x17: BRANCH_LIKELY((INT64)c->r[RS] > 0);
         case 0x20:                                                                   /* LB */
            FIND(read_page, 0, read_bus);
            SET(RT, (UINT64)(INT64)(INT8)(WORD(page, addr) >> ((~addr & 3) * 8)));
         case 0x21:                                                                   /* LH */
            FIND(read_page, 1, read_bus);
            SET(RT, (UINT64)(INT64)(INT16)(WORD(page, addr) >> ((~addr & 2) * 8)));
         case 0x23:                                                                   /* LW */
            FIND(read_page, 3, read_bus);
            SET32(RT, WORD(page, addr));
         case 0x24:                                                                   /* LBU */
            FIND(read_page, 0, read_bus);
            SET(RT, (UINT8)(WORD(page, addr) >> ((~addr & 3) * 8)));
         case 0x25:                                                                   /* LHU */
            FIND(read_page, 1, read_bus);
            SET(RT, (UINT16)(WORD(page, addr) >> ((~addr & 2) * 8)));
         case 0x27:                                                                   /* LWU */
            FIND(read_page, 3, read_bus);
            SET(RT, WORD(page, addr));
         case 0x28:                                                                   /* SB */
            FIND(write_page, 0, write_bus);
            PUT((UINT32)0xFF << ((~addr & 3) * 8), (UINT32)(UINT8)c->r[RT] << ((~addr & 3) * 8));
         case 0x29:                                                                   /* SH */
            FIND(write_page, 1, write_bus);
            PUT((UINT32)0xFFFF << ((~addr & 2) * 8), (UINT32)(UINT16)c->r[RT] << ((~addr & 2) * 8));
         case 0x2B:                                                                   /* SW */
            FIND(write_page, 3, write_bus);
            PUT(~(UINT32)0, (UINT32)c->r[RT]);
         case 0x11:                                                                   /* the FPU */
            if (!(c->cp0[C0_STATUS] & SR_CU1))
               goto other;
            if (RS == 0x08)                                                           /* BC1F, BC1T, BC1FL, BC1TL */
            {
               c->idle.spoiled = true;
               if (RT & 2)
               {
                  BRANCH_LIKELY(((c->fcr31 >> 23) & 1) == (RT & 1));
               }
               BRANCH(((c->fcr31 >> 23) & 1) == (RT & 1));
            }
            if (!compute(c, op))
               goto other;
            break;
         case 0x31:                                                                   /* LWC1 */
            if (!(c->cp0[C0_STATUS] & SR_CU1))
               goto other;
            FIND(read_page, 3, other);
            set_f32(c, RT, WORD(page, addr));
            break;
         case 0x39:                                                                   /* SWC1 */
            if (!(c->cp0[C0_STATUS] & SR_CU1))
               goto other;
            FIND(write_page, 3, write_bus);
            PUT(~(UINT32)0, get_f32(c, RT));
         default:
            goto other;

read_bus:
            switch (op >> 26)
            {
               case 0x20: READ_BUS(bus_read8);  SET(RT, (UINT64)(INT64)(INT8)v);      /* LB, LH, LW, LBU, LHU, LWU */
               case 0x21: READ_BUS(bus_read16); SET(RT, (UINT64)(INT64)(INT16)v);
               case 0x23: READ_BUS(bus_read32); SET32(RT, v);
               case 0x24: READ_BUS(bus_read8);  SET(RT, v);
               case 0x25: READ_BUS(bus_read16); SET(RT, v);
               default:   READ_BUS(bus_read32); SET(RT, v);
            }
            break;

write_bus:
            switch (op >> 26)
            {
               case 0x28: WRITE_BUS(bus_write8, (UINT8)c->r[RT]);                     /* SB, SH, SW, SWC1 */
               case 0x29: WRITE_BUS(bus_write16, (UINT16)c->r[RT]);
               case 0x2B: WRITE_BUS(bus_write32, (UINT32)c->r[RT]);
               default:   WRITE_BUS(bus_write32, get_f32(c, RT));
            }
            break;
      }
      delay = false;
next:
      c->r[0] = 0;
      pc      = after;
      after  += 4;
      cycles--;
      continue;

taken:
      if (target <= pc)
      {
         if (c->idle.pc == pc && c->idle.wait)
            c->idle.wait--;
         else
         {
            c->this_pc = pc;
            c->cycles  = cycles;
            check_idle(c);
            cycles     = c->cycles;
         }
      }
jumped:
      c->r[0] = 0;
      delay   = true;
      pc      = after;
      after   = target;
      cycles--;
      continue;

other:
      c->pc       = pc;
      c->next_pc  = after;
      c->in_delay = delay;
      c->cycles   = cycles;
      step(c);
      c->r[0]     = 0;
      pc          = c->pc;
      after       = c->next_pc;
      delay       = c->in_delay != 0;
      cycles      = c->cycles - 1;
      stop        = c->stop;
   } while (cycles > stop);
   c->pc       = pc;
   c->next_pc  = after;
   c->in_delay = delay;
   c->cycles   = cycles;
}

/******************************************************************************
 For the Recompiler
******************************************************************************/

#ifdef R4650_JIT
void r4650_interpret(r4650_t *c)
{
   run(c);
}

void r4650_step(r4650_t *c)
{
   step(c);
   c->r[0] = 0;
   c->cycles--;
}

bool r4650_step_in_block(r4650_t *c, UINT32 pc)
{
   c->pc       = pc;
   c->next_pc  = pc + 4;
   c->in_delay = false;
   r4650_step(c);
   return c->pc == pc + 4 && c->next_pc == pc + 8 && c->stop != R4650_LEAVE;
}

bool r4650_looped(r4650_t *c)
{
   check_idle(c);
   return c->cycles - c->stop >= 2;
}

void r4650_compute(r4650_t *c, UINT32 op)
{
   compute(c, op);
}

UINT32 r4650_flush32(const r4650_t *c, UINT32 v)
{
   if (c->fcr31 & FCR_FS)
      v = (v & 0x80000000) | flush(c->fcr31, v >> 31 != 0, 0x00800000);
   return v;
}

UINT64 r4650_flush64(const r4650_t *c, UINT64 v)
{
   const UINT32 high = (UINT32)(v >> 32);

   if (c->fcr31 & FCR_FS)
      v = (UINT64)((high & 0x80000000) | flush(c->fcr31, high >> 31 != 0, 0x00100000)) << 32;
   return v;
}

UINT64 r4650_load(r4650_t *c, UINT32 addr, UINT32 op)
{
   UINT64 v64 = 0;
   UINT32 v   = 0;
   UINT16 v16 = 0;

   switch (op >> 26)
   {
      case 0x20: return (UINT64)(INT64)(INT8)load8(c, addr);       /* LB */
      case 0x24: return load8(c, addr);                            /* LBU */
      case 0x21: load16(c, addr, &v16); return (UINT64)(INT64)(INT16)v16;
      case 0x25: load16(c, addr, &v16); return v16;
      case 0x23: load32(c, addr, &v);   return SX(v);
      case 0x35: case 0x37:                                        /* LDC1, LD */
         load64(c, addr, &v64);
         return v64;
      default:   load32(c, addr, &v);   return v;                  /* LWU, LWC1 */
   }
}

void r4650_store(r4650_t *c, UINT32 addr, UINT64 value, UINT32 op)
{
   switch (op >> 26)
   {
      case 0x28: store8(c, addr, (UINT8)value);   break;
      case 0x29: store16(c, addr, (UINT16)value); break;
      case 0x3D: case 0x3F:                                        /* SDC1, SD */
         store64(c, addr, value);
         break;
      default:   store32(c, addr, (UINT32)value); break;           /* SW, SWC1 */
   }
}
#endif

/******************************************************************************
 Interface
******************************************************************************/

static bool jit_enabled = true;

void r4650_set_jit_enabled(bool on)
{
   jit_enabled = on;
}

bool r4650_get_jit_enabled(void)
{
   return jit_enabled;
}

void r4650_use_jit(r4650_t *c, bool on)
{
#ifdef R4650_JIT
   if (on && !c->jit && !c->jit_failed)
      c->jit_failed = !r4650_jit_create(c);
   else if (!on && c->jit)
      r4650_jit_free(c);
#else
   (void)c;
   (void)on;
#endif
}

void r4650_written(r4650_t *c, UINT32 addr)
{
   WRITTEN(c, addr & ~3u, 4);
}

void r4650_free(r4650_t *c)
{
   r4650_use_jit(c, false);
}

int r4650_run(r4650_t *c, int cycles)
{
   /* What a pass read before can have changed since */
   c->idle.watched = false;
   if (c->idle.found)
      c->idle.tries = 0;

   c->requested = cycles;
   c->cycles    = cycles;
   while (c->cycles > 0)
   {
      const UINT64 now = NOW(c);

      if (now >= c->compare_time)
      {
         c->cp0[C0_CAUSE] |= 0x8000;
         c->compare_time  += (UINT64)2 << 32;
         c->check_irq      = true;
      }
      if (c->check_irq)
         check_irqs(c);
      if (c->check_irq)
         c->stop = c->cycles - 1;
      else
         c->stop = c->compare_time - now < (UINT64)c->cycles ? c->cycles - (int)(c->compare_time - now) : 0;
#ifdef R4650_JIT
      if (c->jit)
      {
         r4650_jit_run(c);
         continue;
      }
#endif
      run(c);
   }
   cycles      -= c->cycles;
   c->time     += (UINT64)(INT64)cycles;
   c->requested = 0;
   c->cycles    = 0;
   return cycles;
}

void r4650_init(r4650_t *c, const bus_t *bus, bool (*steady)(void *object, UINT32 addr), bool wide)
{
   memset(c, 0, sizeof(*c));
   c->bus    = bus;
   c->steady = steady;
   c->mask   = wide ? 0x1FFFFFFF : 0x0FFFFFFF;
}

/* Time goes on */
void r4650_reset(r4650_t *c)
{
   memset(c->r, 0, sizeof(c->r));
   memset(c->f, 0, sizeof(c->f));
   memset(c->cp0, 0, sizeof(c->cp0));
   c->hi              = 0;
   c->lo              = 0;
   c->fcr31           = 0;
   c->cp0[C0_STATUS]  = SR_BEV | SR_ERL;
   c->cp0[C0_COMPARE] = 0xFFFFFFFF;
   c->cp0[C0_PRID]    = 0x2200;
   c->cp0[C0_CONFIG]  = 0x0002E270;     /* caches of 8 KB with lines of 32 bytes */
   c->pc              = 0xBFC00000;
   c->next_pc         = c->pc + 4;
   c->in_delay        = false;
   c->linked          = false;
   c->lines           = 0;
   c->check_irq       = false;
   c->count_base      = NOW(c);
   update_compare(c);
#ifdef R4650_JIT
   r4650_jit_flush(c);
#endif
}

void r4650_save_state(const r4650_t *c, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, c, offsetof(r4650_t, read_page));
}

void r4650_load_state(r4650_t *c, blockfile_t *file, const char *name)
{
   if (!blockfile_find_block(file, name) || !blockfile_read(file, c, offsetof(r4650_t, read_page)))
      return;
   c->check_irq = true;
   memset(&c->idle, 0, sizeof(c->idle));
#ifdef R4650_JIT
   /* The memory is another one, too */
   r4650_jit_flush(c);
#endif
}
