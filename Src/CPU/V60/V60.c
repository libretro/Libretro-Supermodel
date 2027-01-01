/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 ** FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 ** details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * V60.c
 *
 * NEC V60. See V60.h. The instructions are in the V60*.h files, which are parts of this one.
 */

#include <math.h>
#include <setjmp.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "V60.h"
#include "OSD/Logger.h"

#define ADDRESS_MASK    0xFFFFFF
#define NUM_REGISTERS   68
#define NUM_REGIONS     4
#define NUM_CHANGES     16

typedef UINT32 (*am_func)(void);
typedef UINT32 (*op6_func)(int reg);

typedef struct
{
   const bus_t *bus;
} space_t;

typedef struct
{
   UINT32 start, size;
   const UINT8 *data;
} region_t;

/* A loop that waits for something that only comes from outside is not found by its instructions, but by what a pass
 * does. If the registers are as they were a pass before, and nothing was done that can make the next one another, all of
 * them are the same up to the end of the run: they are only counted. */
/* What the time of an instruction comes from, if it is not the same for all: its work, the cycles of the bus, and what of
 * it was read ahead. That takes the bus while it is not used, and a jump makes it useless. */
typedef struct
{
   UINT8 table[16];                 /* clocks of a cycle of the bus, for each megabyte */
   INT32 bus;                       /* of this instruction */
   INT32 work;                      /* of it, 0 if it takes as much as most */
   UINT32 end;                      /* of its bytes */
   UINT32 instructions;
   INT32 queue;                     /* bytes, -1 if the first half of a word is not needed */
   INT32 idle;                      /* clocks of the bus */
   bool on;
} timing_t;

typedef struct
{
   UINT32 reg[NUM_REGISTERS];
   UINT8 flags[4];
   UINT32 start;                    /* of the loop that is looked at */
   int icount;
   UINT32 instructions;
   UINT32 wait;                     /* the passes until it is */
   int tries;                       /* in which it was not idle, one after the other */
   bool watched;                    /* there is a pass to compare with, of this run */
   bool spoiled;                    /* something was done that can make the next pass another */
   bool found;                      /* it was idle the last time */
} idle_t;

static struct
{
   space_t program, io;
   region_t regions[NUM_REGIONS];
   int num_regions;
   region_t current;                /* the one the last instruction was in, less its last bytes */
   v60_irq_ack_t irq_ack;
   void *object;
   bool (*steady)(void *object, UINT32 addr);
   idle_t idle;
   timing_t timing;

   bool runs;
   bool crashed;
   int cycles;                      /* that it was to run for, less those it was stopped before */
   bool changes[NUM_CHANGES];       /* of the interrupt line while it ran */
   int num_changes;

   UINT32 reg[NUM_REGISTERS];
   struct
   {
      UINT8 CY, OV, S, Z;
   } flags;
   UINT8 irq_line;
   UINT32 last_pc;
   int icount;
   int stall_io;

   /* Of the instruction that is done: its operands, */
   UINT32 op1, op2;
   UINT8 flag1, flag2;
   UINT8 instflags;
   UINT32 lenop1, lenop2;
   UINT8 subop;
   UINT32 bamoffset1, bamoffset2;
   UINT32 amlength1, amlength2;
   /* what an addressing mode gives, */
   UINT8 amflag;
   UINT32 amout;
   UINT32 bamoffset;
   /* and what it gets */
   UINT32 modadd;
   UINT8 modm;
   UINT8 modval;
   UINT8 modval2;
   UINT8 modwritevalb;
   UINT16 modwritevalh;
   UINT32 modwritevalw;
   UINT8 moddim;
} v60;

static jmp_buf v60_way_out;

/*
 * Memory
 */

#define CYCLE(a)        (v60.timing.bus += v60.timing.table[(a) >> 20 & 15])
#define EXEC_CLOCKS(n)  (v60.timing.work = (INT32)(n))

/* What a wait can't be in */
static INLINE void check_read(const space_t *space, UINT32 a)
{
   if (v60.idle.watched && (space != &v60.program || !v60.steady(v60.object, a & ADDRESS_MASK)))
      v60.idle.spoiled = true;
}

static UINT64 read_n(const space_t *space, UINT32 a, unsigned size)
{
   const bus_t *bus = space->bus;
   unsigned shift   = 0;
   UINT64 data      = 0;

   check_read(space, a);
   check_read(space, a + size - 1);
   if (!bus)
      return size >= 8 ? ~(UINT64)0 : ((UINT64)1 << (size * 8)) - 1;
   if (a & 1)
   {
      CYCLE(a);
      data  = bus_read8(bus, a & ADDRESS_MASK);
      shift = 8;
      a++;
      size--;
   }
   for (; size >= 2; size -= 2)
   {
      CYCLE(a);
      data  |= (UINT64)bus_read16(bus, a & ADDRESS_MASK) << shift;
      shift += 16;
      a     += 2;
   }
   if (size)
   {
      CYCLE(a);
      data |= (UINT64)bus_read8(bus, a & ADDRESS_MASK) << shift;
   }
   return data;
}

static void write_n(const space_t *space, UINT32 a, unsigned size, UINT64 data)
{
   const bus_t *bus = space->bus;

   v60.idle.spoiled = true;
   if (!bus)
      return;
   if (a & 1)
   {
      CYCLE(a);
      bus_write8(bus, a & ADDRESS_MASK, (UINT8)data);
      data >>= 8;
      a++;
      size--;
   }
   for (; size >= 2; size -= 2)
   {
      CYCLE(a);
      bus_write16(bus, a & ADDRESS_MASK, (UINT16)data);
      data >>= 16;
      a     += 2;
   }
   if (size)
   {
      CYCLE(a);
      bus_write8(bus, a & ADDRESS_MASK, (UINT8)data);
   }
}

static UINT8 read_byte(const space_t *space, UINT32 a)
{
   check_read(space, a);
   CYCLE(a);
   return space->bus ? bus_read8(space->bus, a & ADDRESS_MASK) : 0xFF;
}

static UINT16 read_word_unaligned(const space_t *space, UINT32 a)
{
   if (space->bus && !(a & 1))
   {
      check_read(space, a);
      CYCLE(a);
      return bus_read16(space->bus, a & ADDRESS_MASK);
   }
   return (UINT16)read_n(space, a, 2);
}

static UINT32 read_dword_unaligned(const space_t *space, UINT32 a)
{
   if (space->bus && !(a & 1))
   {
      UINT32 low;

      CYCLE(a);
      low = bus_read16(space->bus, a & ADDRESS_MASK);
      check_read(space, a);
      check_read(space, a + 2);
      CYCLE(a + 2);
      return low | (UINT32)bus_read16(space->bus, (a + 2) & ADDRESS_MASK) << 16;
   }
   return (UINT32)read_n(space, a, 4);
}

static UINT64 read_qword_unaligned(const space_t *space, UINT32 a)
{
   return read_n(space, a, 8);
}

static void write_byte(const space_t *space, UINT32 a, UINT8 data)
{
   v60.idle.spoiled = true;
   if (!space->bus)
      return;
   CYCLE(a);
   bus_write8(space->bus, a & ADDRESS_MASK, data);
}

static void write_word_unaligned(const space_t *space, UINT32 a, UINT16 data)
{
   write_n(space, a, 2, data);
}

static void write_dword_unaligned(const space_t *space, UINT32 a, UINT32 data)
{
   write_n(space, a, 4, data);
}

static void write_qword_unaligned(const space_t *space, UINT32 a, UINT64 data)
{
   write_n(space, a, 8, data);
}

/* So that no read from it goes over its end */
#define NEAR_END 3

static const UINT8 *find_region(UINT32 a, unsigned size)
{
   int i;

   for (i = 0; i < v60.num_regions; i++)
   {
      const region_t *region = &v60.regions[i];
      const UINT32 at        = a - region->start;

      if (at < region->size && region->size - at >= size)
      {
         v60.current      = *region;
         v60.current.size = region->size > NEAR_END ? region->size - NEAR_END : 0;
         return region->data + at;
      }
   }
   return NULL;
}

/* Where @size bytes of a program are, 4 at most, if that is in one of the regions */
static INLINE const UINT8 *find_program(UINT32 a, unsigned size)
{
   const UINT32 at = (a & ADDRESS_MASK) - v60.current.start;
   return at < v60.current.size ? v60.current.data + at : find_region(a & ADDRESS_MASK, size);
}

/* The cycles of the bus are those of reading ahead, and not of data */
static UINT32 read_program(UINT32 a, unsigned size)
{
   const INT32 bus   = v60.timing.bus;
   const UINT32 data = size == 1 ? read_byte(&v60.program, a) : size == 2 ? read_word_unaligned(&v60.program, a)
      : read_dword_unaligned(&v60.program, a);

   v60.timing.bus    = bus;
   return data;
}

/* An instruction ends with the last of its bytes that is read */
#define FETCHED(a, size) \
   if ((a) + (size) - v60.last_pc > v60.timing.end - v60.last_pc) \
      v60.timing.end = (a) + (size)

static INLINE UINT8 OpRead8(UINT32 a)
{
   const UINT8 *p = find_program(a, 1);
   FETCHED(a, 1);
   return p ? p[0] : (UINT8)read_program(a, 1);
}

static INLINE UINT16 OpRead16(UINT32 a)
{
   const UINT8 *p = find_program(a, 2);
   FETCHED(a, 2);
   return p ? (UINT16)(p[0] | (p[1] << 8)) : (UINT16)read_program(a, 2);
}

static INLINE UINT32 OpRead32(UINT32 a)
{
   const UINT8 *p = find_program(a, 4);
   FETCHED(a, 4);
   return p ? (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24) : read_program(a, 4);
}

/*
 * Calculation
 */

static float u2f(UINT32 data)
{
   float f;
   memcpy(&f, &data, sizeof(f));
   return f;
}

static UINT32 f2u(float f)
{
   UINT32 data;
   memcpy(&data, &f, sizeof(data));
   return data;
}

/* Halves go away from 0 */
static float to_nearest(float f)
{
   return (float)(f < 0.0f ? ceil((double)f - 0.5) : floor((double)f + 0.5));
}

static INT64 mul_32x32(INT32 a, INT32 b)
{
   return (INT64)a * b;
}

static UINT64 mulu_32x32(UINT32 a, UINT32 b)
{
   return (UINT64)a * b;
}

static INT32 div_64x32_rem(INT64 a, INT32 b, INT32 *remainder)
{
   const INT32 result = (INT32)(a / b);
   *remainder         = (INT32)(a - (INT64)b * result);
   return result;
}

static UINT32 divu_64x32_rem(UINT64 a, UINT32 b, UINT32 *remainder)
{
   const UINT32 result = (UINT32)(a / b);
   *remainder          = (UINT32)(a - (UINT64)b * result);
   return result;
}

static UINT32 count_bits(UINT32 data)
{
   UINT32 count = 0;

   for (; data; data &= data - 1)
      count++;
   return count;
}

static UINT8 reverse_bits(UINT8 data)
{
   UINT8 result = 0;
   int i;

   for (i = 0; i < 8; i++)
      result |= ((data >> i) & 1) << (7 - i);
   return result;
}

static UINT32 swapendian_int32(UINT32 data)
{
   return (data << 24) | ((data << 8) & 0xFF0000) | ((data >> 8) & 0xFF00) | (data >> 24);
}

/* macros stolen from MAME for flags calc
 * note that these types are in x86 naming:
 * byte = 8 bit, word = 16 bit, long = 32 bit */

/* parameter x = result, y = source 1, z = source 2 */

#define SetOFL_Add(x, y,z)  (_OV = (((x) ^ (y)) & ((x) ^ (z)) & 0x80000000) ? 1: 0)
#define SetOFW_Add(x, y,z)  (_OV = (((x) ^ (y)) & ((x) ^ (z)) & 0x8000) ? 1 : 0)
#define SetOFB_Add(x, y,z)  (_OV = (((x) ^ (y)) & ((x) ^ (z)) & 0x80) ? 1 : 0)

#define SetOFL_Sub(x, y,z)  (_OV = (((z) ^ (y)) & ((z) ^ (x)) & 0x80000000) ? 1 : 0)
#define SetOFW_Sub(x, y,z)  (_OV = (((z) ^ (y)) & ((z) ^ (x)) & 0x8000) ? 1 : 0)
#define SetOFB_Sub(x, y,z)  (_OV = (((z) ^ (y)) & ((z) ^ (x)) & 0x80) ? 1 : 0)

#define SetCFB(x)           {_CY = ((x) & 0x100) ? 1 : 0; }
#define SetCFW(x)           {_CY = ((x) & 0x10000) ? 1 : 0; }
#define SetCFL(x)           {_CY = ((x) & (((UINT64)1) << 32)) ? 1 : 0; }

#define SetSF(x)            (_S = (x))
#define SetZF(x)            (_Z = (x))

#define SetSZPF_Byte(x)     {_Z = ((UINT8)(x) == 0);  _S = ((x)&0x80) ? 1 : 0; }
#define SetSZPF_Word(x)     {_Z = ((UINT16)(x) == 0);  _S = ((x)&0x8000) ? 1 : 0; }
#define SetSZPF_Long(x)     {_Z = ((UINT32)(x) == 0);  _S = ((x)&0x80000000) ? 1 : 0; }

#define ORB(dst, src)       { (dst) |= (src); _OV = 0; SetSZPF_Byte(dst); }
#define ORW(dst, src)       { (dst) |= (src); _OV = 0; SetSZPF_Word(dst); }
#define ORL(dst, src)       { (dst) |= (src); _OV = 0; SetSZPF_Long(dst); }

#define ANDB(dst, src)      { (dst) &= (src); _OV = 0; SetSZPF_Byte(dst); }
#define ANDW(dst, src)      { (dst) &= (src); _OV = 0; SetSZPF_Word(dst); }
#define ANDL(dst, src)      { (dst) &= (src); _OV = 0; SetSZPF_Long(dst); }

#define XORB(dst, src)      { (dst) ^= (src); _OV = 0; SetSZPF_Byte(dst); }
#define XORW(dst, src)      { (dst) ^= (src); _OV = 0; SetSZPF_Word(dst); }
#define XORL(dst, src)      { (dst) ^= (src); _OV = 0; SetSZPF_Long(dst); }

#define SUBB(dst, src, c)   { unsigned res = (dst) - (src) - (c); SetCFB(res); SetOFB_Sub(res, src, dst); SetSZPF_Byte(res); dst = (UINT8)res; }
#define SUBW(dst, src, c)   { unsigned res = (dst) - (src) - (c); SetCFW(res); SetOFW_Sub(res, src, dst); SetSZPF_Word(res); dst = (UINT16)res; }
#define SUBL(dst, src, c)   { UINT64 res = (UINT64)(dst) - (INT64)(src) - (c); SetCFL(res); SetOFL_Sub(res, src, dst); SetSZPF_Long(res); dst = (UINT32)res; }

#define ADDB(dst, src, c)   { unsigned res = (dst) + (src) + (c); SetCFB(res); SetOFB_Add(res, src, dst); SetSZPF_Byte(res); dst = (UINT8)res; }
#define ADDW(dst, src, c)   { unsigned res = (dst) + (src) + (c); SetCFW(res); SetOFW_Add(res, src, dst); SetSZPF_Word(res); dst = (UINT16)res; }
#define ADDL(dst, src, c)   { UINT64 res = (UINT64)(dst) + (UINT64)(src) + (c); SetCFL(res); SetOFL_Add(res, src, dst); SetSZPF_Long(res); dst = (UINT32)res; }

#define SETREG8(a, b)       (a) = ((a) & ~0xff) | ((b) & 0xff)
#define SETREG16(a, b)      (a) = ((a) & ~0xffff) | ((b) & 0xffff)

/*
 * Prevent warnings on NetBSD.  All identifiers beginning with an underscore
 * followed by an uppercase letter are reserved by the C standard (ISO / IEC
 * 9899:1999, 7.1.3) to be used by the implementation.  It'd be best to rename
 * all such instances, but this is less intrusive and error-prone.
 */
#undef _S

#define _CY     v60.flags.CY
#define _OV     v60.flags.OV
#define _S      v60.flags.S
#define _Z      v60.flags.Z

/* The registers */
#define R0      v60.reg[0]
#define R23     v60.reg[23]
#define R24     v60.reg[24]
#define R25     v60.reg[25]
#define R26     v60.reg[26]
#define R27     v60.reg[27]
#define R28     v60.reg[28]
#define AP      v60.reg[29]
#define FP      v60.reg[30]
#define SP      v60.reg[31]
#define PC      v60.reg[32]
#define PSW     v60.reg[33]
#define ISP     v60.reg[36]
#define L0SP     v60.reg[37]
#define L1SP     v60.reg[38]
#define L2SP     v60.reg[39]
#define L3SP     v60.reg[40]
#define SBR     v60.reg[41]
#define TR      v60.reg[42]
#define SYCW    v60.reg[43]
#define TKCW    v60.reg[44]
#define PSW2    v60.reg[51]

#define NORMALIZEFLAGS() \
{ \
   _S    = _S  ? 1 : 0; \
   _OV   = _OV ? 1 : 0; \
   _Z    = _Z  ? 1 : 0; \
   _CY   = _CY ? 1 : 0; \
}

/*
 * Stacks and exceptions
 */

static void v60SaveStack(void)
{
   if (PSW & 0x10000000)
      ISP = SP;
   else
      v60.reg[37 + ((PSW >> 24) & 3)] = SP;
}

static void v60ReloadStack(void)
{
   if (PSW & 0x10000000)
      SP = ISP;
   else
      SP = v60.reg[37 + ((PSW >> 24) & 3)];
}

static UINT32 v60ReadPSW(void)
{
   PSW &= 0xfffffff0;
   PSW |= (_Z?1:0) | (_S?2:0) | (_OV?4:0) | (_CY?8:0);
   return PSW;
}

static void v60WritePSW(UINT32 newval)
{
   /* determine if we need to save / restore the stacks */
   int updateStack = 0;

   /* if the interrupt state is changing, we definitely need to update */
   if ((newval ^ PSW) & 0x10000000)
      updateStack = 1;

   /* if we are not in interrupt mode and the level is changing, we also must update */
   else if (!(PSW & 0x10000000) && ((newval ^ PSW) & 0x03000000))
      updateStack = 1;

   /* save the previous stack value */
   if (updateStack)
      v60SaveStack();

   /* set the new value and update the flags */
   PSW = newval;
   _Z =  (UINT8)(PSW & 1);
   _S =  (UINT8)(PSW & 2);
   _OV = (UINT8)(PSW & 4);
   _CY = (UINT8)(PSW & 8);

   /* fetch the new stack value */
   if (updateStack)
      v60ReloadStack();
}

static UINT32 v60_update_psw_for_exception(int is_interrupt, int target_level)
{
   UINT32 oldPSW = v60ReadPSW();
   UINT32 newPSW = oldPSW;

   /* Change to interrupt context */
   newPSW &= ~(3 << 24);  /* PSW.EL = 0 */
   newPSW |= target_level << 24; /* set target level */
   newPSW &= ~(1 << 18);  /* PSW.IE = 0 */
   newPSW &= ~(1 << 16);  /* PSW.TE = 0 */
   newPSW &= ~(1 << 27);  /* PSW.TP = 0 */
   newPSW &= ~(1 << 17);  /* PSW.AE = 0 */
   newPSW &= ~(1 << 29);  /* PSW.EM = 0 */
   if (is_interrupt)
      newPSW |=  (1 << 28);/* PSW.IS = 1 */
   newPSW |=  (UINT32)1 << 31;  /* PSW.ASA = 1 */
   v60WritePSW(newPSW);

   return oldPSW;
}

#define GETINTVECT(nint)                    read_dword_unaligned(&v60.program, (SBR & ~0xfffu) + (nint) * 4)
#define EXCEPTION_CODE_AND_SIZE(code, size) (((code) << 16) | (size))

/* There is no going on after this: v60_run() stops, and nothing runs until there is a reset */
static void fatalerror(const char *format, UINT32 data)
{
   ErrorLog(format, data);
   v60.crashed = true;
   longjmp(v60_way_out, 1);
}

/*
 * Instructions
 */

static UINT32 am1Register(void);
static UINT32 am1RegisterIndirect(void);
static UINT32 bam1RegisterIndirect(void);
static UINT32 am1RegisterIndirectIndexed(void);
static UINT32 bam1RegisterIndirectIndexed(void);
static UINT32 am1Autoincrement(void);
static UINT32 bam1Autoincrement(void);
static UINT32 am1Autodecrement(void);
static UINT32 bam1Autodecrement(void);
static UINT32 am1Displacement8(void);
static UINT32 bam1Displacement8(void);
static UINT32 am1Displacement16(void);
static UINT32 bam1Displacement16(void);
static UINT32 am1Displacement32(void);
static UINT32 bam1Displacement32(void);
static UINT32 am1DisplacementIndexed8(void);
static UINT32 bam1DisplacementIndexed8(void);
static UINT32 am1DisplacementIndexed16(void);
static UINT32 bam1DisplacementIndexed16(void);
static UINT32 am1DisplacementIndexed32(void);
static UINT32 bam1DisplacementIndexed32(void);
static UINT32 am1PCDisplacement8(void);
static UINT32 bam1PCDisplacement8(void);
static UINT32 am1PCDisplacement16(void);
static UINT32 bam1PCDisplacement16(void);
static UINT32 am1PCDisplacement32(void);
static UINT32 bam1PCDisplacement32(void);
static UINT32 am1PCDisplacementIndexed8(void);
static UINT32 bam1PCDisplacementIndexed8(void);
static UINT32 am1PCDisplacementIndexed16(void);
static UINT32 bam1PCDisplacementIndexed16(void);
static UINT32 am1PCDisplacementIndexed32(void);
static UINT32 bam1PCDisplacementIndexed32(void);
static UINT32 am1DisplacementIndirect8(void);
static UINT32 bam1DisplacementIndirect8(void);
static UINT32 am1DisplacementIndirect16(void);
static UINT32 bam1DisplacementIndirect16(void);
static UINT32 am1DisplacementIndirect32(void);
static UINT32 bam1DisplacementIndirect32(void);
static UINT32 am1DisplacementIndirectIndexed8(void);
static UINT32 bam1DisplacementIndirectIndexed8(void);
static UINT32 am1DisplacementIndirectIndexed16(void);
static UINT32 bam1DisplacementIndirectIndexed16(void);
static UINT32 am1DisplacementIndirectIndexed32(void);
static UINT32 bam1DisplacementIndirectIndexed32(void);
static UINT32 am1PCDisplacementIndirect8(void);
static UINT32 bam1PCDisplacementIndirect8(void);
static UINT32 am1PCDisplacementIndirect16(void);
static UINT32 bam1PCDisplacementIndirect16(void);
static UINT32 am1PCDisplacementIndirect32(void);
static UINT32 bam1PCDisplacementIndirect32(void);
static UINT32 am1PCDisplacementIndirectIndexed8(void);
static UINT32 bam1PCDisplacementIndirectIndexed8(void);
static UINT32 am1PCDisplacementIndirectIndexed16(void);
static UINT32 bam1PCDisplacementIndirectIndexed16(void);
static UINT32 am1PCDisplacementIndirectIndexed32(void);
static UINT32 bam1PCDisplacementIndirectIndexed32(void);
static UINT32 am1DoubleDisplacement8(void);
static UINT32 bam1DoubleDisplacement8(void);
static UINT32 am1DoubleDisplacement16(void);
static UINT32 bam1DoubleDisplacement16(void);
static UINT32 am1DoubleDisplacement32(void);
static UINT32 bam1DoubleDisplacement32(void);
static UINT32 am1PCDoubleDisplacement8(void);
static UINT32 bam1PCDoubleDisplacement8(void);
static UINT32 am1PCDoubleDisplacement16(void);
static UINT32 bam1PCDoubleDisplacement16(void);
static UINT32 am1PCDoubleDisplacement32(void);
static UINT32 bam1PCDoubleDisplacement32(void);
static UINT32 am1DirectAddress(void);
static UINT32 bam1DirectAddress(void);
static UINT32 am1DirectAddressIndexed(void);
static UINT32 bam1DirectAddressIndexed(void);
static UINT32 am1DirectAddressDeferred(void);
static UINT32 bam1DirectAddressDeferred(void);
static UINT32 am1DirectAddressDeferredIndexed(void);
static UINT32 bam1DirectAddressDeferredIndexed(void);
static UINT32 am1Immediate(void);
static UINT32 am1ImmediateQuick(void);
static UINT32 am1Error1(void);
static UINT32 bam1Error1(void);
static UINT32 am1Error2(void);
static UINT32 bam1Error2(void);
static UINT32 am1Error4(void);
static UINT32 bam1Error4(void);
static UINT32 am1Error5(void);
static UINT32 bam1Error5(void);
static UINT32 bam1Error6(void);
static UINT32 am1Group7a(void);
static UINT32 bam1Group7a(void);
static UINT32 am1Group6(void);
static UINT32 bam1Group6(void);
static UINT32 am1Group7(void);
static UINT32 bam1Group7(void);
static UINT32 am2Register(void);
static UINT32 am2RegisterIndirect(void);
static UINT32 bam2RegisterIndirect(void);
static UINT32 am2RegisterIndirectIndexed(void);
static UINT32 bam2RegisterIndirectIndexed(void);
static UINT32 am2Autoincrement(void);
static UINT32 bam2Autoincrement(void);
static UINT32 am2Autodecrement(void);
static UINT32 bam2Autodecrement(void);
static UINT32 am2Displacement8(void);
static UINT32 bam2Displacement8(void);
static UINT32 am2Displacement16(void);
static UINT32 bam2Displacement16(void);
static UINT32 am2Displacement32(void);
static UINT32 bam2Displacement32(void);
static UINT32 am2DisplacementIndexed8(void);
static UINT32 bam2DisplacementIndexed8(void);
static UINT32 am2DisplacementIndexed16(void);
static UINT32 bam2DisplacementIndexed16(void);
static UINT32 am2DisplacementIndexed32(void);
static UINT32 bam2DisplacementIndexed32(void);
static UINT32 am2PCDisplacement8(void);
static UINT32 bam2PCDisplacement8(void);
static UINT32 am2PCDisplacement16(void);
static UINT32 bam2PCDisplacement16(void);
static UINT32 am2PCDisplacement32(void);
static UINT32 bam2PCDisplacement32(void);
static UINT32 am2PCDisplacementIndexed8(void);
static UINT32 bam2PCDisplacementIndexed8(void);
static UINT32 am2PCDisplacementIndexed16(void);
static UINT32 bam2PCDisplacementIndexed16(void);
static UINT32 am2PCDisplacementIndexed32(void);
static UINT32 bam2PCDisplacementIndexed32(void);
static UINT32 am2DisplacementIndirect8(void);
static UINT32 bam2DisplacementIndirect8(void);
static UINT32 am2DisplacementIndirect16(void);
static UINT32 bam2DisplacementIndirect16(void);
static UINT32 am2DisplacementIndirect32(void);
static UINT32 bam2DisplacementIndirect32(void);
static UINT32 am2DisplacementIndirectIndexed8(void);
static UINT32 bam2DisplacementIndirectIndexed8(void);
static UINT32 am2DisplacementIndirectIndexed16(void);
static UINT32 bam2DisplacementIndirectIndexed16(void);
static UINT32 am2DisplacementIndirectIndexed32(void);
static UINT32 bam2DisplacementIndirectIndexed32(void);
static UINT32 am2PCDisplacementIndirect8(void);
static UINT32 bam2PCDisplacementIndirect8(void);
static UINT32 am2PCDisplacementIndirect16(void);
static UINT32 bam2PCDisplacementIndirect16(void);
static UINT32 am2PCDisplacementIndirect32(void);
static UINT32 bam2PCDisplacementIndirect32(void);
static UINT32 am2PCDisplacementIndirectIndexed8(void);
static UINT32 bam2PCDisplacementIndirectIndexed8(void);
static UINT32 am2PCDisplacementIndirectIndexed16(void);
static UINT32 bam2PCDisplacementIndirectIndexed16(void);
static UINT32 am2PCDisplacementIndirectIndexed32(void);
static UINT32 bam2PCDisplacementIndirectIndexed32(void);
static UINT32 am2DoubleDisplacement8(void);
static UINT32 bam2DoubleDisplacement8(void);
static UINT32 am2DoubleDisplacement16(void);
static UINT32 bam2DoubleDisplacement16(void);
static UINT32 am2DoubleDisplacement32(void);
static UINT32 bam2DoubleDisplacement32(void);
static UINT32 am2PCDoubleDisplacement8(void);
static UINT32 bam2PCDoubleDisplacement8(void);
static UINT32 am2PCDoubleDisplacement16(void);
static UINT32 bam2PCDoubleDisplacement16(void);
static UINT32 am2PCDoubleDisplacement32(void);
static UINT32 bam2PCDoubleDisplacement32(void);
static UINT32 am2DirectAddress(void);
static UINT32 bam2DirectAddress(void);
static UINT32 am2DirectAddressIndexed(void);
static UINT32 bam2DirectAddressIndexed(void);
static UINT32 am2DirectAddressDeferred(void);
static UINT32 bam2DirectAddressDeferred(void);
static UINT32 am2DirectAddressDeferredIndexed(void);
static UINT32 bam2DirectAddressDeferredIndexed(void);
static UINT32 am2Immediate(void);
static UINT32 am2ImmediateQuick(void);
static UINT32 am2Error1(void);
static UINT32 am2Error2(void);
static UINT32 am2Error4(void);
static UINT32 am2Error5(void);
static UINT32 bam2Error1(void);
static UINT32 bam2Error2(void);
static UINT32 bam2Error4(void);
static UINT32 bam2Error5(void);
static UINT32 bam2Error6(void);
static UINT32 am2Group7a(void);
static UINT32 bam2Group7a(void);
static UINT32 am2Group6(void);
static UINT32 bam2Group6(void);
static UINT32 am2Group7(void);
static UINT32 bam2Group7(void);
static UINT32 am3Register(void);
static UINT32 am3RegisterIndirect(void);
static UINT32 am3RegisterIndirectIndexed(void);
static UINT32 am3Autoincrement(void);
static UINT32 am3Autodecrement(void);
static UINT32 am3Displacement8(void);
static UINT32 am3Displacement16(void);
static UINT32 am3Displacement32(void);
static UINT32 am3DisplacementIndexed8(void);
static UINT32 am3DisplacementIndexed16(void);
static UINT32 am3DisplacementIndexed32(void);
static UINT32 am3PCDisplacement8(void);
static UINT32 am3PCDisplacement16(void);
static UINT32 am3PCDisplacement32(void);
static UINT32 am3PCDisplacementIndexed8(void);
static UINT32 am3PCDisplacementIndexed16(void);
static UINT32 am3PCDisplacementIndexed32(void);
static UINT32 am3DisplacementIndirect8(void);
static UINT32 am3DisplacementIndirect16(void);
static UINT32 am3DisplacementIndirect32(void);
static UINT32 am3DisplacementIndirectIndexed8(void);
static UINT32 am3DisplacementIndirectIndexed16(void);
static UINT32 am3DisplacementIndirectIndexed32(void);
static UINT32 am3PCDisplacementIndirect8(void);
static UINT32 am3PCDisplacementIndirect16(void);
static UINT32 am3PCDisplacementIndirect32(void);
static UINT32 am3PCDisplacementIndirectIndexed8(void);
static UINT32 am3PCDisplacementIndirectIndexed16(void);
static UINT32 am3PCDisplacementIndirectIndexed32(void);
static UINT32 am3DoubleDisplacement8(void);
static UINT32 am3DoubleDisplacement16(void);
static UINT32 am3DoubleDisplacement32(void);
static UINT32 am3PCDoubleDisplacement8(void);
static UINT32 am3PCDoubleDisplacement16(void);
static UINT32 am3PCDoubleDisplacement32(void);
static UINT32 am3DirectAddress(void);
static UINT32 am3DirectAddressIndexed(void);
static UINT32 am3DirectAddressDeferred(void);
static UINT32 am3DirectAddressDeferredIndexed(void);
static UINT32 am3Immediate(void);
static UINT32 am3ImmediateQuick(void);
static UINT32 am3Error1(void);
static UINT32 am3Error2(void);
static UINT32 am3Error4(void);
static UINT32 am3Error5(void);
static UINT32 am3Group7a(void);
static UINT32 am3Group6(void);
static UINT32 am3Group7(void);
static UINT32 ReadAM(void);
static UINT32 BitReadAM(void);
static UINT32 ReadAMAddress(void);
static UINT32 BitReadAMAddress(void);
static UINT32 WriteAM(void);
static void F12DecodeFirstOperand(am_func DecodeOp1, UINT8 dim1);
static void F12WriteSecondOperand(UINT8 dim2);
static void F12DecodeOperands(am_func DecodeOp1, UINT8 dim1, am_func DecodeOp2, UINT8 dim2);
static UINT32 opADDB(void);
static UINT32 opADDH(void);
static UINT32 opADDW(void);
static UINT32 opADDCB(void);
static UINT32 opADDCH(void);
static UINT32 opADDCW(void);
static UINT32 opANDB(void);
static UINT32 opANDH(void);
static UINT32 opANDW(void);
static UINT32 opCALL(void);
static UINT32 opCHKAR(void);
static UINT32 opCHKAW(void);
static UINT32 opCHKAE(void);
static UINT32 opCHLVL(void);
static UINT32 opCLR1(void);
static UINT32 opCMPB(void);
static UINT32 opCMPH(void);
static UINT32 opCMPW(void);
static UINT32 opDIVB(void);
static UINT32 opDIVH(void);
static UINT32 opDIVW(void);
static UINT32 opDIVX(void);
static UINT32 opDIVUX(void);
static UINT32 opDIVUB(void);
static UINT32 opDIVUH(void);
static UINT32 opDIVUW(void);
static UINT32 opINB(void);
static UINT32 opINH(void);
static UINT32 opINW(void);
static UINT32 opLDPR(void);
static UINT32 opLDTASK(void);
static UINT32 opMOVD(void);
static UINT32 opMOVB(void);
static UINT32 opMOVH(void);
static UINT32 opMOVW(void);
static UINT32 opMOVEAB(void);
static UINT32 opMOVEAH(void);
static UINT32 opMOVEAW(void);
static UINT32 opMOVSBH(void);
static UINT32 opMOVSBW(void);
static UINT32 opMOVSHW(void);
static UINT32 opMOVTHB(void);
static UINT32 opMOVTWB(void);
static UINT32 opMOVTWH(void);
static UINT32 opMOVZBH(void);
static UINT32 opMOVZBW(void);
static UINT32 opMOVZHW(void);
static UINT32 opMULB(void);
static UINT32 opMULH(void);
static UINT32 opMULW(void);
static UINT32 opMULUB(void);
static UINT32 opMULUH(void);
static UINT32 opMULUW(void);
static UINT32 opNEGB(void);
static UINT32 opNEGH(void);
static UINT32 opNEGW(void);
static UINT32 opNOTB(void);
static UINT32 opNOTH(void);
static UINT32 opNOTW(void);
static UINT32 opNOT1(void);
static UINT32 opORB(void);
static UINT32 opORH(void);
static UINT32 opORW(void);
static UINT32 opOUTB(void);
static UINT32 opOUTH(void);
static UINT32 opOUTW(void);
static UINT32 opREMB(void);
static UINT32 opREMH(void);
static UINT32 opREMW(void);
static UINT32 opREMUB(void);
static UINT32 opREMUH(void);
static UINT32 opREMUW(void);
static UINT32 opROTB(void);
static UINT32 opROTH(void);
static UINT32 opROTW(void);
static UINT32 opROTCB(void);
static UINT32 opROTCH(void);
static UINT32 opROTCW(void);
static UINT32 opRVBIT(void);
static UINT32 opRVBYT(void);
static UINT32 opSET1(void);
static UINT32 opSETF(void);
static UINT32 opSHAB(void);
static UINT32 opSHAH(void);
static UINT32 opSHAW(void);
static UINT32 opSHLB(void);
static UINT32 opSHLH(void);
static UINT32 opSHLW(void);
static UINT32 opSTPR(void);
static UINT32 opSUBB(void);
static UINT32 opSUBH(void);
static UINT32 opSUBW(void);
static UINT32 opSUBCB(void);
static UINT32 opSUBCH(void);
static UINT32 opSUBCW(void);
static UINT32 opTEST1(void);
static UINT32 opUPDPSWW(void);
static UINT32 opUPDPSWH(void);
static UINT32 opXCHB(void);
static UINT32 opXCHH(void);
static UINT32 opXCHW(void);
static UINT32 opXORB(void);
static UINT32 opXORH(void);
static UINT32 opXORW(void);
static UINT32 opMULX(void);
static UINT32 opMULUX(void);
static void F2DecodeFirstOperand(am_func DecodeOp1, UINT8 dim1);
static void F2DecodeSecondOperand(am_func DecodeOp2, UINT8 dim2);
static void F2WriteSecondOperand(UINT8 dim2);
static UINT32 opCVTWS(void);
static UINT32 opCVTSW(void);
static UINT32 opMOVFS(void);
static UINT32 opNEGFS(void);
static UINT32 opABSFS(void);
static UINT32 opADDFS(void);
static UINT32 opSUBFS(void);
static UINT32 opMULFS(void);
static UINT32 opDIVFS(void);
static UINT32 opSCLFS(void);
static UINT32 opCMPF(void);
static UINT32 op5FUNHANDLED(void);
static UINT32 op5CUNHANDLED(void);
static UINT32 op5F(void);
static UINT32 op5C(void);
static UINT32 opINCB(void);
static UINT32 opINCH(void);
static UINT32 opINCW(void);
static UINT32 opDECB(void);
static UINT32 opDECH(void);
static UINT32 opDECW(void);
static UINT32 opJMP(void);
static UINT32 opJSR(void);
static UINT32 opPREPARE(void);
static UINT32 opRET(void);
static UINT32 opTRAP(void);
static UINT32 opRETIU(void);
static UINT32 opRETIS(void);
static UINT32 opSTTASK(void);
static UINT32 opGETPSW(void);
static UINT32 opTASI(void);
static UINT32 opCLRTLB(void);
static UINT32 opPOPM(void);
static UINT32 opPUSHM(void);
static UINT32 opTESTB(void);
static UINT32 opTESTH(void);
static UINT32 opTESTW(void);
static UINT32 opPUSH(void);
static UINT32 opPOP(void);
static UINT32 opBGT8(void);
static UINT32 opBGT16(void);
static UINT32 opBGE8(void);
static UINT32 opBGE16(void);
static UINT32 opBLT8(void);
static UINT32 opBLT16(void);
static UINT32 opBLE8(void);
static UINT32 opBLE16(void);
static UINT32 opBH8(void);
static UINT32 opBH16(void);
static UINT32 opBNH8(void);
static UINT32 opBNH16(void);
static UINT32 opBNL8(void);
static UINT32 opBNL16(void);
static UINT32 opBL8(void);
static UINT32 opBL16(void);
static UINT32 opBNE8(void);
static UINT32 opBNE16(void);
static UINT32 opBE8(void);
static UINT32 opBE16(void);
static UINT32 opBNV8(void);
static UINT32 opBNV16(void);
static UINT32 opBV8(void);
static UINT32 opBV16(void);
static UINT32 opBP8(void);
static UINT32 opBP16(void);
static UINT32 opBN8(void);
static UINT32 opBN16(void);
static UINT32 opBR8(void);
static UINT32 opBR16(void);
static UINT32 opBSR(void);
static UINT32 opBRK(void);
static UINT32 opBRKV(void);
static UINT32 opCLRTLBA(void);
static UINT32 opDISPOSE(void);
static UINT32 opHALT(void);
static UINT32 opNOP(void);
static UINT32 opRSR(void);
static UINT32 opTRAPFL(void);
static UINT32 opC6(void);
static UINT32 opC7(void);
static void F7aDecodeOperands(am_func DecodeOp1, UINT8 dim1, am_func DecodeOp2, UINT8 dim2);
static void F7bDecodeFirstOperand(am_func DecodeOp1, UINT8 dim1);
static void F7bWriteSecondOperand(UINT8 dim2);
static void F7bDecodeOperands(am_func DecodeOp1, UINT8 dim1, am_func DecodeOp2, UINT8 dim2);
static void F7cDecodeOperands(am_func DecodeOp1, UINT8 dim1, am_func DecodeOp2, UINT8 dim2);
static UINT32 opCMPSTRB(UINT8 bFill, UINT8 bStop);
static UINT32 opCMPSTRH(UINT8 bFill, UINT8 bStop);
static UINT32 opMOVSTRDB(UINT8 bFill, UINT8 bStop);
static UINT32 opMOVSTRDH(UINT8 bFill, UINT8 bStop);
static UINT32 opSEARCHUB(UINT8 bSearch);
static UINT32 opSEARCHUH(UINT8 bSearch);
static UINT32 opSEARCHDB(UINT8 bSearch);
static UINT32 opSEARCHDH(UINT8 bSearch);
static UINT32 opEXTBFZ(void);
static UINT32 opEXTBFS(void);
static UINT32 opEXTBFL(void);
static UINT32 opSCHBS(UINT32 bSearch1);
static UINT32 opINSBFR(void);
static UINT32 opINSBFL(void);
static UINT32 opMOVBSD(void);
static UINT32 opMOVBSU(void);
static UINT32 opADDDC(void);
static UINT32 opSUBDC(void);
static UINT32 opSUBRDC(void);
static UINT32 opCVTDPZ(void);
static UINT32 opCVTDZP(void);
static UINT32 op58UNHANDLED(void);
static UINT32 op5AUNHANDLED(void);
static UINT32 op5BUNHANDLED(void);
static UINT32 op5DUNHANDLED(void);
static UINT32 op59UNHANDLED(void);
static UINT32 op58(void);
static UINT32 op5A(void);
static UINT32 op5B(void);
static UINT32 op5D(void);
static UINT32 op59(void);

#include "V60Modes.h"
#include "V60Op12.h"
#include "V60Op2.h"
#include "V60Op3.h"
#include "V60Op4.h"
#include "V60Op5.h"
#include "V60Op6.h"
#include "V60Op7.h"

static UINT32 opUNHANDLED(void)
{
   fatalerror("V60: unknown instruction at %08x", PC);
   return 0;
}

#include "V60Table.h"

/*
 * Running
 */

static void take_irq(void)
{
   UINT32 old_psw;
   int vector;

   if (!v60.irq_line || !(PSW & (1 << 18)))
      return;
   vector  = (v60.irq_ack ? v60.irq_ack(v60.object) & 0xFF : 0) + 0x40;
   old_psw = v60_update_psw_for_exception(1, 0);
   SP     -= 4;
   write_dword_unaligned(&v60.program, SP, old_psw);
   SP     -= 4;
   write_dword_unaligned(&v60.program, SP, PC);
   PC      = GETINTVECT(vector);
}

/*
 * The time of an instruction is that of
 * - its bytes that it has to wait for. 16 of them can be read ahead, a word at a time, while the processor works.
 * - its work: what NEC gives for a V70 (Komoto, Saito and Mine, "Overview of 32-bit V-Series Microprocessor", Journal
 *   of Information Processing 13(2), 1990) without the bus, and 4 clocks for the others. A V60 of 16 MHz does 3.5
 *   million of them a second, which are 4.6 with the bus.
 * - its cycles of the bus, when nothing is read ahead.
 * An interrupt takes 155 clocks.
 */
#define WORK_OF_MOST     4
#define WORK_OF_IRQ      155
#define LONGEST          24
#define QUEUE_SIZE       16

static void add_time(INT32 length, INT32 work, bool jumped)
{
   timing_t *t       = &v60.timing;
   const INT32 cycle = t->table[v60.last_pc >> 20 & 15];

   v60.icount       -= work + t->bus;
   t->queue         -= length;
   if (t->queue < 0)
   {
      const INT32 words = (1 - t->queue) >> 1;

      v60.icount       -= words * cycle;
      t->queue         += words * 2;
   }
   if (jumped)
   {
      t->queue       = -(INT32)(PC & 1);
      t->idle        = 0;
      return;
   }
   t->idle          += work;
   if (cycle > 0 && t->idle >= cycle)
   {
      /* Mostly there is time for all that is missing, and nothing to divide */
      INT32 words    = (QUEUE_SIZE - t->queue) >> 1;

      if (t->idle < words * cycle)
         words       = t->idle / cycle;
      t->queue      += words * 2;
      t->idle       -= words * cycle;
   }
   if (t->queue >= QUEUE_SIZE - 1)
      t->idle        = 0;
}

static void take_timed_irq(void)
{
   const UINT32 pc = PC;

   v60.timing.bus  = 0;
   take_irq();
   if (PC != pc)
      add_time(0, WORK_OF_IRQ, true);
}

static INLINE void run_timed_instruction(void)
{
   timing_t *t = &v60.timing;
   INT32 length;

   v60.last_pc = PC;
   t->bus      = 0;
   t->work     = 0;
   t->end      = PC;
   t->instructions++;
   PC         += OpCodeTable[OpRead8(PC)]();
   length      = (INT32)(t->end - v60.last_pc);
   length      = MAX(1, MIN(length, LONGEST));
   add_time(length, t->work ? t->work : WORK_OF_MOST, PC != v60.last_pc + (UINT32)length);
   if (v60.irq_line)
      take_timed_irq();
}

static INLINE void run_instruction(void)
{
   v60.last_pc = PC;
   v60.icount -= 8;
   PC         += OpCodeTable[OpRead8(PC)]();
   if (v60.irq_line)
      take_irq();
}

/* The register that the loop which ends with this instruction only counts down, or -1: the instructions before do not
 * have it. Any that they name is in the lower 5 bits of a byte, or one of the last. */
static int find_counter(UINT32 start, UINT32 end)
{
   const UINT8 op = OpRead8(end);
   const int reg  = OpRead8(end + 1) & 0x1F;

   if ((op != 0xC6 && op != 0xC7) || reg >= 26)
      return -1;
   for (; start < end; start++)
      if ((OpRead8(start) & 0x1F) == (UINT32)reg)
         return -1;
   return reg;
}

/* Does a pass of a loop of so many instructions. False if it is not one after the other. */
static bool follow_pass(UINT32 start, UINT32 end, UINT32 instructions)
{
   while (v60.icount > 0)
   {
      if (v60.timing.on)
         run_timed_instruction();
      else
         run_instruction();
      if (!--instructions)
         return v60.last_pc == end && PC == start;
      if (PC <= v60.last_pc || PC > end)
         return false;
   }
   return false;
}

/* A loop that waits with a timeout: all of its passes are the same but for a register that each has one less of */
static bool skip_counted(void)
{
   idle_t *idle     = &v60.idle;
   const UINT32 end = v60.last_pc;
   const int length = idle->icount - v60.icount;
   const int reg    = find_counter(PC, end);
   const UINT32 count = v60.timing.on ? v60.timing.instructions - idle->instructions : (UINT32)length / 8;
   UINT32 passes;

   if (reg < 0)
      return false;
   idle->reg[reg]--;
   if (memcmp(idle->reg, v60.reg, sizeof(idle->reg)) || !follow_pass(PC, end, count) || idle->spoiled)
      return false;
   idle->reg[reg]--;
   if (memcmp(idle->reg, v60.reg, sizeof(idle->reg)) || memcmp(idle->flags, &v60.flags, sizeof(idle->flags)))
      return false;
   passes           = v60.icount > length ? (UINT32)((v60.icount - 1) / length) : 0;
   passes           = MIN(passes, v60.reg[reg] - 1);
   v60.reg[reg]    -= passes;
   v60.icount      -= (int)passes * length;
   return true;
}

/* Back at the start of a loop. One that is not idle is looked at less and less. */
static void check_idle(void)
{
   idle_t *idle = &v60.idle;

   if (idle->start != PC)
   {
      idle->start   = PC;
      idle->wait    = 2;
      idle->tries   = 0;
      idle->watched = false;
      idle->found   = false;
      return;
   }
   if (idle->wait)
   {
      idle->wait--;
      return;
   }
   if (idle->watched)
   {
      const bool same = !idle->spoiled && !memcmp(idle->flags, &v60.flags, sizeof(idle->flags));

      if (same && !memcmp(idle->reg, v60.reg, sizeof(idle->reg)))
      {
         const int length = idle->icount - v60.icount;

         idle->found = true;
         idle->tries = 0;
         if (v60.icount > length)
            v60.icount -= (v60.icount - 1) / length * length;
      }
      else if (same && skip_counted())
      {
         idle->found = true;
         idle->tries = 0;
      }
      else if (PC != idle->start)
      {
         idle->watched = false;
         return;
      }
      else if (++idle->tries >= 3)
      {
         idle->found   = false;
         idle->watched = false;
         idle->wait    = 1u << (2 * idle->tries < 24 ? 2 * idle->tries : 24);
         return;
      }
   }
   idle->watched = true;
   idle->spoiled = false;
   idle->icount  = v60.icount;
   idle->instructions = v60.timing.instructions;
   memcpy(idle->flags, &v60.flags, sizeof(idle->flags));
   memcpy(idle->reg, v60.reg, sizeof(idle->reg));
}

#define LONGEST_LOOP 0x100

static void run_instructions(void)
{
   /* What a pass read before can have changed since */
   v60.idle.watched = false;
   if (v60.idle.found)
      v60.idle.tries = 0;

   if (v60.timing.on)
   {
      if (v60.irq_line)
         take_timed_irq();
      while (v60.icount > 0)
      {
         run_timed_instruction();
         if (v60.last_pc - PC < LONGEST_LOOP && v60.steady)
            check_idle();
      }
      return;
   }
   take_irq();
   while (v60.icount > 0)
   {
      run_instruction();
      if (v60.last_pc - PC < LONGEST_LOOP && v60.steady)
         check_idle();
   }
}

int v60_run(int cycles)
{
   int i;

   if (v60.crashed)
      return cycles;
   v60.icount = cycles;
   v60.cycles = cycles;
   v60.runs   = true;
   if (!setjmp(v60_way_out))
      run_instructions();
   v60.runs = false;
   for (i = 0; i < v60.num_changes && !v60.crashed; i++)
   {
      v60.irq_line = v60.changes[i];
      take_irq();
   }
   v60.num_changes = 0;
   return v60.crashed ? cycles : v60.cycles - v60.icount;
}

int v60_cycles_run(void)
{
   return v60.runs ? v60.cycles - v60.icount : 0;
}

void v60_stop(void)
{
   if (!v60.runs)
      return;
   v60.cycles -= v60.icount;
   v60.icount  = 0;
}

void v60_stall(void)
{
   v60.stall_io = 1;
   v60_stop();
}

void v60_set_irq(bool on)
{
   if (v60.runs)
   {
      if (v60.num_changes == NUM_CHANGES)
         v60.num_changes--;
      v60.changes[v60.num_changes++] = on;
      v60_stop();
   }
   else
   {
      v60.irq_line = on;
      take_irq();
   }
}

void v60_reset(void)
{
   PSW          = 0x10000000;
   PC           = 0xFFFFFFF0;
   SBR          = 0;
   SYCW         = 0x70;
   TKCW         = 0xE000;
   PSW2         = 0xF002;
   memset(&v60.flags, 0, sizeof(v60.flags));
   v60.crashed  = false;
}

void v60_init(const bus_t *memory, const bus_t *io, v60_irq_ack_t irq_ack, void *object)
{
   memset(&v60, 0, sizeof(v60));
   v60.program.bus = memory;
   v60.io.bus      = io;
   v60.irq_ack     = irq_ack;
   v60.object      = object;
   v60.reg[45]     = 0x6000;        /* which processor it is */
}

void v60_set_v70(void)
{
   v60.reg[45]     = 0x7000;
}

void v60_set_bus_clocks(const UINT8 *clocks)
{
   memcpy(v60.timing.table, clocks, sizeof(v60.timing.table));
   v60.timing.on   = true;
}

size_t v60_get_size(void)
{
   return sizeof(v60);
}

void v60_exchange(void *other)
{
   UINT8 *mine      = (UINT8 *)&v60;
   UINT8 *theirs    = (UINT8 *)other;
   size_t left      = sizeof(v60);

   while (left)
   {
      UINT8 part[256];
      const size_t size = MIN(left, sizeof(part));

      memcpy(part, mine, size);
      memcpy(mine, theirs, size);
      memcpy(theirs, part, size);
      mine         += size;
      theirs       += size;
      left         -= size;
   }
}

void v60_skip_idle(bool (*steady)(void *object, UINT32 addr))
{
   v60.steady = steady;
}

void v60_set_fetch_region(UINT32 start, UINT32 size, const UINT8 *data)
{
   int i;

   v60.current.size = 0;
   for (i = 0; i < v60.num_regions && v60.regions[i].start != start; i++);
   if (i == v60.num_regions)
   {
      if (i == NUM_REGIONS)
         return;
      v60.num_regions++;
   }
   v60.regions[i].start = start;
   v60.regions[i].size  = data ? size : 0;
   v60.regions[i].data  = data;
}

UINT32 v60_get_pc(void)
{
   return PC;
}

UINT32 v60_get_register(unsigned n)
{
   if (n == 33)
      return v60ReadPSW();
   return n < NUM_REGISTERS ? v60.reg[n] : 0;
}

void v60_set_register(unsigned n, UINT32 data)
{
   if (n == 33)
      v60WritePSW(data);
   else if (n < NUM_REGISTERS)
      v60.reg[n] = data;
}

bool v60_has_crashed(void)
{
   return v60.crashed;
}

/*
 * Save states
 */

void v60_save_state(blockfile_t *file, const char *name)
{
   UINT8 lines[2];
   INT32 stall = v60.stall_io;

   lines[0] = v60.irq_line;
   lines[1] = v60.crashed;
   blockfile_new_block(file, name, "Src/CPU/V60/V60.cpp");
   blockfile_write(file, v60.reg, sizeof(v60.reg));
   blockfile_write(file, lines, sizeof(lines));
   blockfile_write(file, &v60.last_pc, sizeof(v60.last_pc));
   blockfile_write(file, &v60.flags, sizeof(v60.flags));
   blockfile_write(file, &stall, sizeof(stall));
   if (v60.timing.on)
   {
      blockfile_write(file, &v60.timing.queue, sizeof(v60.timing.queue));
      blockfile_write(file, &v60.timing.idle, sizeof(v60.timing.idle));
   }
}

void v60_load_state(blockfile_t *file, const char *name)
{
   UINT8 lines[2];
   INT32 stall;

   if (!blockfile_find_block(file, name))
   {
      ErrorLog("Unable to load V60 state. Save state file is corrupt.");
      return;
   }
   if (     !blockfile_read(file, v60.reg, sizeof(v60.reg)) || !blockfile_read(file, lines, sizeof(lines))
         || !blockfile_read(file, &v60.last_pc, sizeof(v60.last_pc))
         || !blockfile_read(file, &v60.flags, sizeof(v60.flags)) || !blockfile_read(file, &stall, sizeof(stall)))
      return;
   if (v60.timing.on && (!blockfile_read(file, &v60.timing.queue, sizeof(v60.timing.queue))
         || !blockfile_read(file, &v60.timing.idle, sizeof(v60.timing.idle))))
      v60.timing.queue = v60.timing.idle = 0;
   v60.timing.queue = MAX(-1, MIN(v60.timing.queue, QUEUE_SIZE));
   v60.timing.idle  = MAX(0, MIN(v60.timing.idle, 0x100));
   v60.irq_line = lines[0] != 0;
   v60.stall_io = stall;
   v60.crashed  = lines[1] != 0;
}
