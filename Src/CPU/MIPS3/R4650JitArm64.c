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
 * R4650JitArm64.c
 *
 * R4650 to ARM of 64 bits. R4650JitBlocks.h has how it works.
 *
 * In a block these registers have a purpose:
 *
 *    x19  the CPU (r4650_t)
 *    w21  what was left of the time where the block began
 *    x22  which words of memory are in blocks
 *    x23  the start of the buffer, where the addresses of the functions are
 *    x24  the pages of memory for reading, x25 those for writing
 *    x26  the addresses that have blocks
 *    x20, x27, x28 and x4 to x15  registers of the CPU that the block has had to do with
 *
 * and x0 to x3, x16 and x17 are scratch.
 */

#include "R4650JitBlocks.h"

#ifdef R4650_JIT_ARM64

#include <string.h>

#ifdef __SWITCH__
#include "CPU/PowerPC/Jit/switch_jit.h"
#endif

enum
{
   R0 = 0, R1, R2, R3, R4, IP = 16, IP2, CPU = 19, KEPT, LEFT, LINES, BASE, READ_PAGES, WRITE_PAGES, TABLE, KEPT2, KEPT3,
   FP = 29, LR, ZR, SP = 31
};

static const UINT8 hosts[NUM_HOSTS] = { KEPT, KEPT2, KEPT3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

enum { EQ = 0, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };

/* Data processing with registers. S is for those of the arithmetic that set the flags. */
#define X               0x80000000u          /* of 64 bits */
#define S               0x20000000u
#define ADD             0x0B000000u
#define SUB             0x4B000000u
#define AND             0x0A000000u
#define ORR             0x2A000000u
#define ORN             0x2A200000u
#define EOR             0x4A000000u
#define ANDS            0x6A000000u
#define LSLV            0x1AC02000u
#define LSRV            0x1AC02400u
#define ASRV            0x1AC02800u
#define SDIV            0x1AC00C00u
#define UDIV            0x1AC00800u
#define MADD            0x1B000000u
#define MSUB            0x1B008000u
#define MUL             0x1B007C00u
#define SMULL           0x9B207C00u
#define UMULL           0x9BA07C00u
#define SMULH           0x9B407C00u
#define UMULH           0x9BC07C00u

#define OFS(field)      ((unsigned)offsetof(r4650_t, field))
#define GPR(n)          (OFS(r) + 8 * (unsigned)(n))
#define FCR31           OFS(fcr31)

/******************************************************************************
 The Emitter
******************************************************************************/

static void emit(cc_t *cc, UINT32 op)
{
   memcpy(cc->p, &op, 4);
   cc->p += 4;
}

#define OP(op)                emit(cc, (op))
/* op rd, rn, rm; and with rm shifted to the left */
#define DP(op, rd, rn, rm)    OP((op) | (UINT32)(rm) << 16 | (UINT32)(rn) << 5 | (UINT32)(rd))
#define DPL(op, rd, rn, rm, n)   DP((op) | (UINT32)(n) << 10, rd, rn, rm)
#define MOV32(rd, rm)         DP(ORR, rd, ZR, rm)
#define MOV64(rd, rm)         DP(ORR | X, rd, ZR, rm)

/* Bits @from to @to of rn go to the bottom of rd, or with @from past @to up from the bottom. @wide: X or 0. */
#define UBFM(wide, rd, rn, from, to)  DP((wide ? 0xD3400000u : 0x53000000u) | (UINT32)(from) << 16 | (UINT32)(to) << 10, rd, rn, 0)
#define SBFM(wide, rd, rn, from, to)  DP((wide ? 0x93400000u : 0x13000000u) | (UINT32)(from) << 16 | (UINT32)(to) << 10, rd, rn, 0)
#define BITS(rd, rn, low, count)      UBFM(0, rd, rn, low, (low) + (count) - 1)
#define SXTW(rd, rn)          DP(0x93407C00u, rd, rn, 0)
#define SWAP(rd, rn)          DP(0x93C08000u, rd, rn, rn)         /* the two halves */
#define CSET(rd, cond)        DP(0x1A800400u | (UINT32)((cond) ^ 1) << 12, rd, ZR, ZR)

/* Of the CPU */
#define MEM(op, rt, rn, imm)  OP((op) | (UINT32)(imm) << 10 | (UINT32)(rn) << 5 | (UINT32)(rt))
#define LD32(rt, ofs)         MEM(0xB9400000u, rt, CPU, (ofs) / 4)
#define ST32(ofs, rt)         MEM(0xB9000000u, rt, CPU, (ofs) / 4)
#define ST8(ofs, rt)          MEM(0x39000000u, rt, CPU, ofs)
#define LD64(rt, ofs)         MEM(0xF9400000u, rt, CPU, (ofs) / 8)
#define ST64(ofs, rt)         MEM(0xF9000000u, rt, CPU, (ofs) / 8)

/* rt and rn + rm, a W register that is taken for unsigned */
#define LDR8R                 0x38604800u
#define LDRS8R                0x38A04800u       /* with its sign, to 64 bits */
#define STR8R                 0x38204800u
#define LDR16R                0x78604800u
#define LDRS16R               0x78A04800u
#define STR16R                0x78204800u
#define LDR32R                0xB8604800u
#define LDRS32R               0xB8A04800u
#define STR32R                0xB8204800u
#define LDR64R                0xF8604800u
#define STR64R                0xF8204800u
#define SCALED                0x00001000u       /* rm is an index */

#define BR(rn)                OP(0xD61F0000u | (UINT32)(rn) << 5)
#define BLR(rn)               OP(0xD63F0000u | (UINT32)(rn) << 5)

/* Floating point */
#define DOUBLE                0x00400000u
#define FADD                  0x1E202800u
#define FSUB                  0x1E203800u
#define FMUL                  0x1E200800u
#define FDIV                  0x1E201800u
#define FCMP(type, n, m)      DP(0x1E202000u | (type), 0, n, m)
#define FABS(type, d, n)      DP(0x1E20C000u | (type), d, n, 0)
#define FSQRT(type, d, n)     DP(0x1E21C000u | (type), d, n, 0)
#define FCVT_SD(d, n)         DP(0x1E624000u, d, n, 0)          /* a float from a double */
#define FCVT_DS(d, n)         DP(0x1E22C000u, d, n, 0)
#define FMOV_DX(d, rn)        DP(0x9E670000u, d, rn, 0)
#define FMOV_XD(rd, n)        DP(0x9E660000u, rd, n, 0)
#define FMOV_WS(rd, n)        DP(0x1E260000u, rd, n, 0)
#define SCVTF(type, d, rn)    DP(0x1E220000u | (type), d, rn, 0)

/* Any 32 bits. They are extended with their sign if @is_signed, or else the upper half of rd is 0. */
static void movi(cc_t *cc, unsigned rd, UINT32 imm, bool is_signed)
{
   if (imm >> 31)
   {
      const UINT32 wide = is_signed ? X : 0;
      OP(0x12800000u | wide | (~imm & 0xFFFF) << 5 | rd);                     /* movn */
      if (imm >> 16 != 0xFFFF)
         OP(0x72A00000u | wide | (imm >> 16) << 5 | rd);                      /* movk */
   }
   else if (!(imm & 0xFFFF) && imm)
      OP(0x52A00000u | (imm >> 16) << 5 | rd);                                /* movz, to the upper half */
   else
   {
      OP(0x52800000u | (imm & 0xFFFF) << 5 | rd);
      if (imm >> 16)
         OP(0x72A00000u | (imm >> 16) << 5 | rd);
   }
}

static void movx(cc_t *cc, unsigned rd, UINT64 value)
{
   unsigned i;

   OP(0xD2800000u | (UINT32)(value & 0xFFFF) << 5 | rd);
   for (i = 1; i < 4; i++)
      OP(0xF2800000u | i << 21 | (UINT32)((value >> (16 * i)) & 0xFFFF) << 5 | rd);
}

/* op rd, rn, imm: ADD or SUB, with X and S or without. Neither rd without S nor rn can be ZR. */
static void addi(cc_t *cc, UINT32 op, unsigned rd, unsigned rn, INT32 imm)
{
   UINT32 n = (UINT32)imm;

   if (imm < 0 && imm > -0x1000)
   {
      n   = 0u - n;
      op ^= ADD ^ SUB;
   }
   if (n < 0x1000)
      OP((op & ~0x0F000000u) | 0x11000000u | n << 10 | rn << 5 | rd);
   else
   {
      movi(cc, IP, (UINT32)imm, true);
      DP(op, rd, rn, IP);
   }
}

#define CMPI(wide, rn, imm)   addi(cc, SUB | S | (wide), ZR, rn, imm)

/* @count ones from bit @low on, as what AND and TST take */
#define ONES(low, count)      (((32u - (low)) & 31) << 16 | ((count) - 1) << 10)
#define ANDI(rd, rn, low, count)  OP(0x12000000u | ONES(low, count) | (UINT32)(rn) << 5 | (UINT32)(rd))
#define ORRI(rd, rn, low, count)  OP(0x32000000u | ONES(low, count) | (UINT32)(rn) << 5 | (UINT32)(rd))
#define EORI(rd, rn, low, count)  OP(0x52000000u | ONES(low, count) | (UINT32)(rn) << 5 | (UINT32)(rd))
#define TST(rn, low, count)       OP(0x72000000u | ONES(low, count) | (UINT32)(rn) << 5 | ZR)

static void store_imm(cc_t *cc, unsigned ofs, UINT32 imm)
{
   if (imm)
      movi(cc, IP, imm, false);
   ST32(ofs, imm ? IP : ZR);
}

/* Jumps give the place they are at, for r4650_host_patch() to say where to. Those with a condition reach as far as the
 * cold code of the block. */
static UINT8 *jump(cc_t *cc, unsigned cond)
{
   OP(cond == AL ? 0x14000000u : 0x54000000u | cond);
   return cc->p - 4;
}

static UINT8 *jump_zero(cc_t *cc, UINT32 wide, unsigned reg)
{
   OP(0x34000000u | wide | reg);
   return cc->p - 4;
}

static UINT8 *jump_not_zero(cc_t *cc, UINT32 wide, unsigned reg)
{
   OP(0x35000000u | wide | reg);
   return cc->p - 4;
}

void r4650_host_patch(UINT8 *at, const UINT8 *target)
{
   const UINT32 distance = (UINT32)((target - at) >> 2);
   UINT32 op;

   memcpy(&op, at, 4);
   if ((op & 0xFC000000u) == 0x14000000u)
      op = (op & 0xFC000000u) | (distance & 0x03FFFFFFu);
   else
      op = (op & 0xFF00001Fu) | (distance & 0x7FFFFu) << 5;
   memcpy(at, &op, 4);
}

#define JMP_TO(target)  r4650_host_patch(jump(cc, AL), target)
#define HERE(at)        r4650_host_patch(at, cc->p)

/* The arguments but the first are there */
static void call(cc_t *cc, int fn)
{
   MEM(0xF9400000u, IP, BASE, fn);
   MOV64(R0, CPU);
   BLR(IP);
}

/******************************************************************************
 The CPU's Registers in Ours
******************************************************************************/

/* After a call, for the code that goes on as if there had been none. @first: the first one that can be another. */
static void restore(cc_t *cc, int first)
{
   int i;
   for (i = first; i < NUM_HOSTS; i++)
      if (cc->s.guest[i] >= 0)
         LD64(hosts[i], GPR(cc->s.guest[i]));
}

/* The register of ours that has r[n]. An instruction gets what it reads first, then what it sets. */
static unsigned get(cc_t *cc, unsigned n)
{
   int i;

   if (!n)
      return ZR;
   i = r4650_jit_find(cc, n);
   if (i < 0)
   {
      i = r4650_jit_take(cc, n);
      LD64(hosts[i], GPR(n));
   }
   return hosts[i];
}

/* The same, where ZR would be SP */
static unsigned get_base(cc_t *cc, unsigned n)
{
   if (n)
      return get(cc, n);
   movi(cc, R3, 0, false);
   return R3;
}

/* The register that r[n] is to be put into, which put() then writes to memory */
static unsigned set(cc_t *cc, unsigned n)
{
   int i;

   if (!n)
      return R3;
   cc->s.known &= ~((UINT32)1 << n);
   i = r4650_jit_find(cc, n);
   if (i < 0)
      i = r4650_jit_take(cc, n);
   return hosts[i];
}

static void put(cc_t *cc, unsigned n, unsigned reg)
{
   if (n)
      ST64(GPR(n), reg);
}

/* The lower half of @from, extended */
static void put_word(cc_t *cc, unsigned n, unsigned from)
{
   const unsigned d = set(cc, n);
   SXTW(d, from);
   put(cc, n, d);
}

void r4650_host_put_imm(cc_t *cc, unsigned n, UINT32 v)
{
   unsigned d;

   if (!n)
      return;
   d              = set(cc, n);
   cc->s.known   |= (UINT32)1 << n;
   cc->s.value[n] = (INT32)v;
   movi(cc, d, v, true);
   ST64(GPR(n), d);
}

/******************************************************************************
 Ways Out
******************************************************************************/

/* cpu->cycles as they are before the instruction. Only ip is changed. */
static void store_cycles(cc_t *cc)
{
   LD32(IP, OFS(stop));
   DP(ADD, IP, IP, LEFT);
   if (cc->s.cycles)
      OP(0x51000000u | (UINT32)cc->s.cycles << 10 | IP << 5 | IP);            /* sub */
   ST32(OFS(cycles), IP);
}

void r4650_host_spoil(cc_t *cc)
{
   if (!cc->s.spoiled)
      store_imm(cc, OFS(idle.spoiled), 1);
   cc->s.spoiled = true;
}

/* Where it goes on after the instruction */
static void store_next_pc(cc_t *cc)
{
   if (!cc->s.slot)
      store_imm(cc, OFS(pc), cc->pc + 4);
   else if (!cc->s.to_register)
      store_imm(cc, OFS(pc), cc->s.target);
   else
   {
      LD32(IP, OFS(jit_target));
      ST32(OFS(pc), IP);
   }
}

/* After an instruction that was done by a function: the loop is left if something wants that. cpu->cycles is not
 * to change but for it. */
static UINT8 *stopped(cc_t *cc)
{
   LD32(IP, OFS(stop));
   movi(cc, IP2, R4650_LEAVE, false);
   DP(SUB | S, ZR, IP, IP2);
   return jump(cc, EQ);
}

static void leave_after(cc_t *cc)
{
   LD32(IP, OFS(cycles));
   addi(cc, SUB, IP, IP, 1);
   ST32(OFS(cycles), IP);
   store_next_pc(cc);
   JMP_TO(cc->jit->exit_pc);
}

/* The CPU is at the delay slot @pc of a jump that is taken */
static void store_slot(cc_t *cc, UINT32 pc)
{
   store_imm(cc, OFS(pc), pc);
   if (cc->s.to_register)
   {
      LD32(IP, OFS(jit_target));
      ST32(OFS(next_pc), IP);
   }
   else
      store_imm(cc, OFS(next_pc), cc->s.target);
   movi(cc, IP, 1, false);
   ST8(OFS(in_delay), IP);
}

void r4650_host_step_out(cc_t *cc)
{
   store_cycles(cc);
   if (cc->s.slot)
   {
      store_slot(cc, cc->pc);
      call(cc, FN_STEP);
   }
   else
   {
      movi(cc, R1, cc->pc, false);
      call(cc, FN_STEP_IN_BLOCK);
   }
   JMP_TO(cc->jit->exit_raw);
}

/* The interpreter does it, and the block goes on */
static void step_over(cc_t *cc)
{
   UINT8 *on;

   if (cc->s.slot)
   {
      r4650_host_step_out(cc);
      cc->done = true;
      return;
   }
   store_cycles(cc);
   movi(cc, R1, cc->pc, false);
   call(cc, FN_STEP_IN_BLOCK);
   on = jump_not_zero(cc, 0, R0);
   JMP_TO(cc->jit->exit_raw);
   HERE(on);
   r4650_jit_forget(cc, 0);
   cc->s.known   = 1;
   cc->s.spoiled = false;
}

void r4650_host_count(cc_t *cc)
{
   addi(cc, SUB, LEFT, LEFT, cc->s.cycles);
}

UINT8 *r4650_host_jump(cc_t *cc)
{
   return jump(cc, AL);
}

void r4650_host_leave_to(cc_t *cc, UINT32 pc)
{
   store_imm(cc, OFS(pc), pc);
   JMP_TO(cc->jit->exit_cycles);
}

UINT8 *r4650_host_check_time(cc_t *cc)
{
   UINT8 *cost = cc->p;
   UINT8 *no_time;

   CMPI(0, LEFT, 0);
   no_time = jump(cc, LT);
   swap(cc);
   HERE(no_time);
   r4650_host_leave_to(cc, cc->pc);
   swap(cc);
   return cost;
}

/* It is less than 4096 */
void r4650_host_set_cost(UINT8 *at, int cost)
{
   UINT32 op;

   memcpy(&op, at, 4);
   op |= (UINT32)cost << 10;
   memcpy(at, &op, 4);
}

void r4650_host_set_target(cc_t *cc)
{
   ST32(OFS(jit_target), get(cc, RS));
}

void r4650_host_go_to_target(cc_t *cc)
{
   UINT8 *unaligned, *unknown;

   r4650_host_count(cc);
   LD32(R0, OFS(jit_target));
   TST(R0, 0, 2);
   unaligned = jump(cc, NE);
   BITS(R1, R0, 2, TARGET_BITS);
   DPL(ADD | X, R1, TABLE, R1, 3);
   OP(0x29400000u | R3 << 10 | R1 << 5 | R2);                       /* ldp w2, w3, [x1] */
   if (cc->mode)
   {
      movi(cc, IP, cc->mode, false);
      DP(ORR, R0, R0, IP);
   }
   DP(SUB | S, ZR, R0, R2);
   unknown   = jump(cc, NE);
   DP(ADD | X, R3, BASE, R3);
   BR(R3);

   swap(cc);
   HERE(unaligned);
   HERE(unknown);
   LD32(IP, OFS(jit_target));
   ST32(OFS(pc), IP);
   JMP_TO(cc->jit->exit_cycles);
   swap(cc);
}

/******************************************************************************
 Memory
******************************************************************************/

/* Where a number of the FPU is, and the half of it that a single is in */
#define FPR64(n)  (OFS(f) + 8 * (unsigned)(cc->mode & KEY_FR ? (n) : (n) & ~1u))
#define FPR32(n)  (cc->mode & KEY_FR ? FPR64(n) : FPR64(n) + 4 * (unsigned)((n) & 1))

#define LDF(type, d, n)   MEM((type) ? 0xFD400000u : 0xBD400000u, d, CPU, (type) ? FPR64(n) / 8 : FPR32(n) / 4)
#define STF(type, n, d)   MEM((type) ? 0xFD000000u : 0xBD000000u, d, CPU, (type) ? FPR64(n) / 8 : FPR32(n) / 4)

/* w0 = the address, still without the mask, x1 = its page, and w2 = where it is there */
static void find_page(cc_t *cc, int pages, UINT32 align, UINT8 **unaligned, UINT8 **outside)
{
   const unsigned bits = cc->cpu->mask >> 28 ? 13 : 12;

   *unaligned = NULL;
   *outside   = NULL;
   if (KNOWN(RS))
   {
      const UINT32 addr = ((UINT32)VALUE(RS) + (UINT32)SIMM) & cc->cpu->mask;
      movi(cc, R0, addr, false);
      movi(cc, R1, addr >> 16, false);
      DP(LDR64R | SCALED, R1, pages, R1);
   }
   else
   {
      addi(cc, ADD, R0, get(cc, RS), SIMM);
      if (align)
      {
         TST(R0, 0, align == 7 ? 3u : align == 3 ? 2u : 1u);
         *unaligned = jump(cc, NE);
      }
      BITS(R1, R0, 16, bits);
      DP(LDR64R | SCALED, R1, pages, R1);
      *outside = jump_zero(cc, X, R1);
   }
   BITS(R2, R0, 0, 16);
   if (align == 0)
      EORI(R2, R2, 0, 2u);
   else if (align == 1)
      EORI(R2, R2, 1, 1u);
}

/* The interpreter's function for a load, of the address in w0. x0 is what the register is to have. */
static void load_outside(cc_t *cc)
{
   store_cycles(cc);
   MOV32(R1, R0);
   movi(cc, R2, cc->op, false);
   call(cc, FN_LOAD);
}

/* What a load has given, in @reg */
static void store_loaded(cc_t *cc, unsigned reg)
{
   const UINT32 kind = cc->op >> 26;

   if (kind == 0x31)
      ST32(FPR32(RT), reg);
   else if (kind == 0x35)
      ST64(FPR64(RT), reg);
   else
      put(cc, RT, reg);
}

static void load(cc_t *cc)
{
   const UINT32 kind  = cc->op >> 26;
   const UINT32 align = r4650_jit_align(kind);
   const UINT32 addr  = ((UINT32)VALUE(RS) + (UINT32)SIMM) & cc->cpu->mask;
   const bool is_fpu  = kind == 0x31 || kind == 0x35;
   UINT8 *unaligned, *outside, *stop;
   unsigned d;

   if (KNOWN(RS) && (addr & align))
   {
      step_over(cc);
      return;
   }
   if (KNOWN(RS) && !cc->cpu->read_page[addr >> 16])
   {
      movi(cc, R0, addr, false);
      load_outside(cc);
      r4650_jit_forget(cc, NUM_KEPT);
      stop = stopped(cc);
      swap(cc);
      HERE(stop);
      store_loaded(cc, R0);
      leave_after(cc);
      swap(cc);
      if (!is_fpu && RT)
      {
         d = set(cc, RT);
         MOV64(d, R0);
         store_loaded(cc, d);
      }
      else
         store_loaded(cc, R0);
      return;
   }
   find_page(cc, READ_PAGES, align, &unaligned, &outside);
   if (outside)
   {
      swap(cc);
      HERE(outside);
      load_outside(cc);
      stop = stopped(cc);
      restore(cc, NUM_KEPT);
      outside = jump(cc, AL);
      HERE(stop);
      store_loaded(cc, R0);
      leave_after(cc);
      if (unaligned)
      {
         HERE(unaligned);
         r4650_host_step_out(cc);
      }
      swap(cc);
   }
   switch (kind)
   {
      case 0x20: DP(LDRS8R, R0, R1, R2);  break;
      case 0x24: DP(LDR8R, R0, R1, R2);   break;
      case 0x21: DP(LDRS16R, R0, R1, R2); break;
      case 0x25: DP(LDR16R, R0, R1, R2);  break;
      case 0x23: DP(LDRS32R, R0, R1, R2); break;
      case 0x35: case 0x37:
         DP(LDR64R, R0, R1, R2);
         SWAP(R0, R0);
         break;
      default:   DP(LDR32R, R0, R1, R2);  break;
   }
   if (outside)
      HERE(outside);
   if (!is_fpu && RT)
   {
      d = set(cc, RT);
      MOV64(d, R0);
      store_loaded(cc, d);
   }
   else
      store_loaded(cc, R0);
}

/* The function for a store, of the address in w0 */
static void store_outside(cc_t *cc, unsigned value)
{
   store_cycles(cc);
   MOV32(R1, R0);
   MOV64(R2, value);
   movi(cc, R3, cc->op, false);
   call(cc, FN_STORE);
}

static void store(cc_t *cc)
{
   const UINT32 kind  = cc->op >> 26;
   const UINT32 align = r4650_jit_align(kind);
   const UINT32 addr  = ((UINT32)VALUE(RS) + (UINT32)SIMM) & cc->cpu->mask;
   const unsigned bits = cc->cpu->mask >> 28 ? 23 : 22;             /* of a line's number */
   UINT8 *unaligned, *outside, *stop, *in_block, *back;
   unsigned value     = IP2;

   if (KNOWN(RS) && (addr & align))
   {
      step_over(cc);
      return;
   }
   if (kind == 0x39)
      LD32(IP2, FPR32(RT));
   else if (kind == 0x3D)
      LD64(IP2, FPR64(RT));
   else
   {
      if (!KNOWN(RS))
         get(cc, RS);
      value = get(cc, RT);
   }
   if (KNOWN(RS) && !cc->cpu->write_page[addr >> 16])
   {
      movi(cc, R0, addr, false);
      store_outside(cc, value);
      r4650_jit_forget(cc, NUM_KEPT);
      cc->s.spoiled = true;
      stop = stopped(cc);
      swap(cc);
      HERE(stop);
      leave_after(cc);
      swap(cc);
      return;
   }
   find_page(cc, WRITE_PAGES, align, &unaligned, &outside);
   if (align == 7)
   {
      SWAP(R3, value);
      DP(STR64R, R3, R1, R2);
      r4650_host_spoil(cc);
   }
   else
   {
      if (!cc->s.spoiled)
      {
         DP(align == 0 ? LDR8R : align == 1 ? LDR16R : LDR32R, R3, R1, R2);
         DP(EOR, R3, R3, value);
         if (align != 3)
            BITS(R3, R3, 0, align == 0 ? 8 : 16);
         LD32(IP, OFS(idle.spoiled));
         DP(ORR, IP, IP, R3);
         ST32(OFS(idle.spoiled), IP);
      }
      DP(align == 0 ? STR8R : align == 1 ? STR16R : STR32R, value, R1, R2);
   }
   /* Has it been a program? */
   BITS(R3, R0, LINE_SHIFT, bits);
   DP(LDR16R | SCALED, R3, LINES, R3);
   in_block = jump_not_zero(cc, 0, R3);
   back     = cc->p;

   swap(cc);
   HERE(in_block);
   store_cycles(cc);
   MOV32(R1, R0);
   movi(cc, R2, align + 1, false);
   call(cc, FN_WRITTEN);
   stop = stopped(cc);
   restore(cc, NUM_KEPT);
   JMP_TO(back);
   if (outside)
   {
      UINT8 *stop2;
      HERE(outside);
      store_outside(cc, value);
      stop2 = stopped(cc);
      restore(cc, NUM_KEPT);
      JMP_TO(back);
      HERE(stop2);
   }
   HERE(stop);
   leave_after(cc);
   if (unaligned)
   {
      HERE(unaligned);
      r4650_host_step_out(cc);
   }
   swap(cc);
}

/******************************************************************************
 The FPU
******************************************************************************/

/* A result in s0 or d0, that can be too small */
static void put_result(cc_t *cc, UINT32 type, unsigned fd)
{
   UINT8 *small_one, *back, *zero;

   if (type)
   {
      FMOV_XD(R0, 0);
      UBFM(X, R1, R0, 52, 62);
      small_one = jump_zero(cc, 0, R1);
   }
   else
   {
      FMOV_WS(R0, 0);
      TST(R0, 23, 8u);
      small_one = jump(cc, EQ);
   }
   back = cc->p;
   swap(cc);
   HERE(small_one);
   DP(ADD | (type ? X : 0), R1, R0, R0);
   zero = jump_zero(cc, type ? X : 0, R1);
   MOV64(R1, R0);
   call(cc, type ? FN_FLUSH64 : FN_FLUSH32);
   restore(cc, NUM_KEPT);
   HERE(zero);
   JMP_TO(back);
   swap(cc);
   if (type)
      ST64(FPR64(fd), R0);
   else
      ST32(FPR32(fd), R0);
}

static void compare(cc_t *cc, UINT32 type)
{
   /* What the flags are then. Those that are not equal nor ordered have C and V. */
   static const UINT8 conditions[8] = { AL, VS, EQ, EQ, MI, LT, LS, LE };
   const unsigned condition         = cc->op & 7;

   LD32(R1, FCR31);
   if (!condition)
      movi(cc, R0, 0, false);
   else
   {
      LDF(type, 0, RD);
      LDF(type, 1, RT);
      FCMP(type, 0, 1);
      CSET(R0, conditions[condition]);
      if (condition == 3)
         DP(0x1A800400u | VC << 12, R0, R0, ZR);                    /* csinc w0, w0, wzr, vc: or unordered */
   }
   OP(0x33000000u | 9 << 16 | 0 << 10 | R0 << 5 | R1);              /* bfi w1, w0, 23, 1 */
   ST32(FCR31, R1);
}

/* By the interpreter's function, for which all there is is in memory */
static void compute(cc_t *cc)
{
   movi(cc, R1, cc->op, false);
   call(cc, FN_COMPUTE);
}

/* To an integer: to the nearest, towards 0, up, down, or as FCR31 says, which is the nearest here. What does not fit is
 * another number than ARM's. */
static void to_integer(cc_t *cc, UINT32 type, bool is_long, unsigned mode, unsigned fd)
{
   static const UINT8 modes[5] = { 0, 3, 1, 2, 0 };
   UINT8 *too_large, *back;
   UINT8 *other = NULL;

   if (mode == 4)
   {
      LD32(R0, FCR31);
      TST(R0, 0, 2u);
      other = jump(cc, NE);
   }
   LDF(type, 0, RD);
   if (!type)
      FCVT_DS(0, 0);
   FABS(DOUBLE, 1, 0);
   OP(0xD2E00000u | 0x43E0 << 5 | R0);                              /* movz x0, 43E0, lsl 48: 2^63 */
   FMOV_DX(2, R0);
   FCMP(DOUBLE, 1, 2);
   too_large = jump(cc, PL);                                        /* or not a number */
   DP(0x9E600000u | (UINT32)modes[mode] << 19, R0, 0, 0);           /* fcvt.s x0, d0 */
   if (is_long)
      ST64(FPR64(fd), R0);
   else
      ST32(FPR32(fd), R0);
   back = cc->p;
   swap(cc);
   if (other)
      HERE(other);
   HERE(too_large);
   compute(cc);
   restore(cc, NUM_KEPT);
   JMP_TO(back);
   swap(cc);
}

static void fpu(cc_t *cc)
{
   const unsigned fs       = RD;
   const unsigned fd       = SHIFT;
   const unsigned format   = RS;
   const unsigned function = cc->op & 0x3F;
   const UINT32 type       = format == 0x11 ? DOUBLE : 0;
   unsigned d;

   if (!(cc->mode & KEY_CU1))
   {
      step_over(cc);
      return;
   }
   r4650_host_spoil(cc);
   switch (format)
   {
      case 0x00:                                                    /* MFC1 */
         LD32(R0, FPR32(fs));
         put_word(cc, RT, R0);
         return;
      case 0x01:                                                    /* DMFC1 */
         d = set(cc, RT);
         LD64(d, FPR64(fs));
         put(cc, RT, d);
         return;
      case 0x02:                                                    /* CFC1 */
         if (fs != 31)
            break;
         LD32(R0, FCR31);
         put_word(cc, RT, R0);
         return;
      case 0x04:                                                    /* MTC1 */
         ST32(FPR32(fs), get(cc, RT));
         return;
      case 0x05:                                                    /* DMTC1 */
         ST64(FPR64(fs), get(cc, RT));
         return;
      case 0x06:                                                    /* CTC1 */
         if (fs == 31)
            ST32(FCR31, get(cc, RT));
         return;
      case 0x10: case 0x11:
         if (function >= 0x30)
         {
            compare(cc, type);
            return;
         }
         switch (function)
         {
            case 0x00: case 0x01: case 0x02: case 0x03:             /* ADD, SUB, MUL, DIV */
            {
               static const UINT32 operations[4] = { FADD, FSUB, FMUL, FDIV };
               LDF(type, 0, fs);
               LDF(type, 1, RT);
               DP(operations[function] | type, 0, 0, 1);
               put_result(cc, type, fd);
               return;
            }
            case 0x04:                                              /* SQRT */
               LDF(type, 0, fs);
               FSQRT(type, 0, 0);
               STF(type, fd, 0);
               return;
            case 0x05: case 0x06: case 0x07:                        /* ABS, MOV, NEG */
               if (type)
                  LD64(R0, FPR64(fs));
               else
                  LD32(R0, FPR32(fs));
               if (function == 0x05)
               {
                  if (type)
                     UBFM(X, R0, R0, 0, 62);
                  else
                     BITS(R0, R0, 0, 31);
               }
               else if (function == 0x07)
               {
                  if (type)
                     OP(0xD2410000u | R0 << 5 | R0);                /* eor x0, x0, 1 << 63 */
                  else
                     EORI(R0, R0, 31, 1u);
               }
               if (type)
                  ST64(FPR64(fd), R0);
               else
                  ST32(FPR32(fd), R0);
               return;
            case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F:
               to_integer(cc, type, function < 0x0C, function & 3, fd);
               return;
            case 0x20:                                              /* CVT.S.D */
               if (!type)
                  break;
               LDF(type, 0, fs);
               FCVT_SD(0, 0);
               put_result(cc, 0, fd);
               return;
            case 0x21:                                              /* CVT.D.S */
               if (type)
                  break;
               LDF(type, 0, fs);
               FCVT_DS(0, 0);
               STF(DOUBLE, fd, 0);
               return;
            case 0x24: case 0x25:                                   /* CVT.W, CVT.L */
               to_integer(cc, type, function == 0x25, 4, fd);
               return;
         }
         break;
      case 0x14: case 0x15:                                         /* CVT.S and CVT.D from W and L */
      {
         const UINT32 to = function == 0x21 ? DOUBLE : 0;

         if (function != 0x20 && function != 0x21)
            break;
         if (format == 0x15)
            LD64(R0, FPR64(fs));
         else
            LD32(R0, FPR32(fs));
         SCVTF((format == 0x15 ? X : 0) | to, 0, R0);
         STF(to, fd, 0);
         return;
      }
   }
   step_over(cc);
}

/******************************************************************************
 Integers
******************************************************************************/

/* rd = rs op rt. @wide: X or 0. */
static void arithmetic(cc_t *cc, UINT32 wide, UINT32 op)
{
   unsigned a, b, d;

   if (!RD)
      return;
   a = get(cc, RS);
   b = get(cc, RT);
   d = set(cc, RD);
   DP(op | wide, d, a, b);
   if (!wide)
      SXTW(d, d);
   put(cc, RD, d);
}

/* What is in x0 is the result, but if it has overflown the interpreter does it */
static void put_checked(cc_t *cc, UINT32 wide, unsigned n)
{
   UINT8 *over = jump(cc, VS);
   unsigned d;

   swap(cc);
   HERE(over);
   r4650_host_step_out(cc);
   swap(cc);
   if (!n)
      return;
   d = set(cc, n);
   if (wide)
      MOV64(d, R0);
   else
      SXTW(d, R0);
   put(cc, n, d);
}

static void checked(cc_t *cc, UINT32 wide, UINT32 op)
{
   const unsigned a = get(cc, RS);
   const unsigned b = get(cc, RT);

   DP(op | S | wide, R0, a, b);
   put_checked(cc, wide, RD);
}

enum { LEFTWARDS = 0, RIGHTWARDS, WITH_SIGN };

static void shift(cc_t *cc, UINT32 wide, int kind, unsigned n)
{
   const unsigned top = wide ? 63 : 31;
   unsigned b, d;

   if (!RD)
      return;
   b = get(cc, RT);
   d = set(cc, RD);
   /* The 32 bits are extended at once but for the one that fills them up with zeros */
   if (kind == LEFTWARDS && !wide)
      SBFM(X, d, b, (64 - n) & 63, 31 - n);
   else if (kind == LEFTWARDS)
      UBFM(X, d, b, (64 - n) & 63, 63 - n);
   else if (kind == WITH_SIGN)
      SBFM(X, d, b, n, top);
   else
   {
      UBFM(wide, d, b, n, top);
      if (!wide && !n)
         SXTW(d, d);
   }
   put(cc, RD, d);
}

static void shift_by_register(cc_t *cc, UINT32 wide, UINT32 op)
{
   unsigned a, b, d;

   if (!RD)
      return;
   a = get(cc, RS);
   b = get(cc, RT);
   d = set(cc, RD);
   DP(op | wide, d, b, a);
   if (!wide)
      SXTW(d, d);
   put(cc, RD, d);
}

/* HI and LO from x0 */
static void put_product(cc_t *cc)
{
   SXTW(R1, R0);
   SBFM(X, R0, R0, 32, 63);
   ST64(OFS(lo), R1);
   ST64(OFS(hi), R0);
}

static void product(cc_t *cc, bool is_signed)
{
   const unsigned a = get(cc, RS);
   const unsigned b = get(cc, RT);

   DP(is_signed ? SMULL : UMULL, R0, a, b);
}

static void divide(cc_t *cc, UINT32 wide, bool is_signed)
{
   const unsigned a = get(cc, RS);
   const unsigned b = get(cc, RT);
   UINT8 *by_zero   = jump_zero(cc, wide, b);

   DP((is_signed ? SDIV : UDIV) | wide, R0, a, b);
   DP(MSUB | wide | a << 10, R1, R0, b);                            /* a - x0 * b */
   if (!wide)
   {
      SXTW(R0, R0);
      SXTW(R1, R1);
   }
   ST64(OFS(lo), R0);
   ST64(OFS(hi), R1);
   HERE(by_zero);
}

/* rd = rs < rt */
static void set_if(cc_t *cc, unsigned cond)
{
   const unsigned a = get(cc, RS);
   const unsigned b = get(cc, RT);
   unsigned d;

   DP(SUB | S | X, ZR, a, b);
   d = set(cc, RD);
   CSET(d, cond);
   put(cc, RD, d);
}

static void special(cc_t *cc)
{
   const unsigned function = cc->op & 0x3F;
   unsigned a, b, d;

   switch (function)
   {
      case 0x00: shift(cc, 0, LEFTWARDS, SHIFT);  break;            /* SLL, and NOP */
      case 0x02: shift(cc, 0, RIGHTWARDS, SHIFT); break;
      case 0x03: shift(cc, 0, WITH_SIGN, SHIFT);  break;
      case 0x04: shift_by_register(cc, 0, LSLV);  break;
      case 0x06: shift_by_register(cc, 0, LSRV);  break;
      case 0x07: shift_by_register(cc, 0, ASRV);  break;
      case 0x0F: break;                                             /* SYNC */
      case 0x10: case 0x12:                                         /* MFHI, MFLO */
         d = set(cc, RD);
         LD64(d, function == 0x10 ? OFS(hi) : OFS(lo));
         put(cc, RD, d);
         break;
      case 0x11: ST64(OFS(hi), get(cc, RS)); break;
      case 0x13: ST64(OFS(lo), get(cc, RS)); break;
      case 0x14: shift_by_register(cc, X, LSLV); break;
      case 0x16: shift_by_register(cc, X, LSRV); break;
      case 0x17: shift_by_register(cc, X, ASRV); break;
      case 0x18: case 0x19:                                         /* MULT, MULTU */
         product(cc, function == 0x18);
         put_product(cc);
         break;
      case 0x1A: case 0x1B: divide(cc, 0, function == 0x1A); break;
      case 0x1C: case 0x1D:                                         /* DMULT, DMULTU */
         a = get(cc, RS);
         b = get(cc, RT);
         DP(MUL | X, R0, a, b);
         DP(function == 0x1C ? SMULH : UMULH, R1, a, b);
         ST64(OFS(lo), R0);
         ST64(OFS(hi), R1);
         break;
      case 0x1E: case 0x1F: divide(cc, X, function == 0x1E); break;
      case 0x20: checked(cc, 0, ADD); break;
      case 0x21: arithmetic(cc, 0, ADD); break;
      case 0x22: checked(cc, 0, SUB); break;
      case 0x23: arithmetic(cc, 0, SUB); break;
      case 0x24: arithmetic(cc, X, AND); break;
      case 0x25: arithmetic(cc, X, ORR); break;
      case 0x26: arithmetic(cc, X, EOR); break;
      case 0x27:                                                    /* NOR */
         if (!RD)
            break;
         a = get(cc, RS);
         b = get(cc, RT);
         d = set(cc, RD);
         DP(ORR | X, d, a, b);
         DP(ORN | X, d, ZR, d);
         put(cc, RD, d);
         break;
      case 0x2A: set_if(cc, LT); break;
      case 0x2B: set_if(cc, CC); break;
      case 0x2C: checked(cc, X, ADD); break;
      case 0x2D: arithmetic(cc, X, ADD); break;
      case 0x2E: checked(cc, X, SUB); break;
      case 0x2F: arithmetic(cc, X, SUB); break;
      case 0x38: shift(cc, X, LEFTWARDS, SHIFT); break;
      case 0x3A: shift(cc, X, RIGHTWARDS, SHIFT); break;
      case 0x3B: shift(cc, X, WITH_SIGN, SHIFT); break;
      case 0x3C: shift(cc, X, LEFTWARDS, SHIFT + 32); break;
      case 0x3E: shift(cc, X, RIGHTWARDS, SHIFT + 32); break;
      case 0x3F: shift(cc, X, WITH_SIGN, SHIFT + 32); break;
      default: step_over(cc); break;                                /* traps, and what there is not */
   }
}

/* rt = rs op imm, of 16 bits without a sign */
static void logic(cc_t *cc, UINT32 op)
{
   unsigned a, d;

   if (!RT)
      return;
   a = get(cc, RS);
   movi(cc, IP, UIMM, false);
   d = set(cc, RT);
   DP(op | X, d, a, IP);
   put(cc, RT, d);
}

static void set_if_immediate(cc_t *cc, unsigned cond)
{
   unsigned d;

   CMPI(X, get_base(cc, RS), SIMM);
   d = set(cc, RT);
   CSET(d, cond);
   put(cc, RT, d);
}

void r4650_host_instruction(cc_t *cc)
{
   const UINT32 kind = cc->op >> 26;
   unsigned a, d;

   switch (kind)
   {
      case 0x00: special(cc); break;
      case 0x08: case 0x18:                                         /* ADDI, DADDI */
      {
         const UINT32 wide = kind == 0x18 ? X : 0;
         addi(cc, ADD | S | wide, R0, get_base(cc, RS), SIMM);
         put_checked(cc, wide, RT);
         break;
      }
      case 0x09: case 0x19:                                         /* ADDIU, DADDIU */
         if (!RT)
            break;
         if (!RS || (KNOWN(RS) && kind == 0x09))
         {
            r4650_host_put_imm(cc, RT, (UINT32)VALUE(RS) + (UINT32)SIMM);
            break;
         }
         a = get(cc, RS);
         d = set(cc, RT);
         addi(cc, ADD | (kind == 0x19 ? X : 0), d, a, SIMM);
         if (kind == 0x09)
            SXTW(d, d);
         put(cc, RT, d);
         break;
      case 0x0A: set_if_immediate(cc, LT); break;
      case 0x0B: set_if_immediate(cc, CC); break;
      case 0x0C: logic(cc, AND); break;
      case 0x0D:                                                    /* ORI */
         if (KNOWN(RS))
            r4650_host_put_imm(cc, RT, (UINT32)VALUE(RS) | UIMM);
         else
            logic(cc, ORR);
         break;
      case 0x0E: logic(cc, EOR); break;
      case 0x0F: r4650_host_put_imm(cc, RT, UIMM << 16); break;
      case 0x11: fpu(cc); break;
      case 0x1C:                                                    /* MAD, MADU, MUL */
         switch (cc->op & 0x1F)
         {
            case 0x00: case 0x01:
               LD64(R1, OFS(hi));
               LD32(R2, OFS(lo));
               OP(0xB3607C00u | R1 << 5 | R2);                      /* bfi x2, x1, 32, 32 */
               a = get(cc, RS);
               d = get(cc, RT);
               DP((cc->op & 1 ? 0x9BA00000u : 0x9B200000u) | R2 << 10, R0, a, d);          /* umaddl, smaddl */
               put_product(cc);
               break;
            case 0x02:
               a = get(cc, RS);
               d = get(cc, RT);
               DP(MUL, R0, a, d);
               if (RD)
                  put_word(cc, RD, R0);
               break;
            default: step_over(cc); break;
         }
         break;
      case 0x2F: case 0x33: break;                                  /* CACHE, PREF */
      case 0x31: case 0x35: case 0x39: case 0x3D:                   /* LWC1, LDC1, SWC1, SDC1 */
         if (!(cc->mode & KEY_CU1))
         {
            step_over(cc);
            break;
         }
         /* fall through */
      case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: case 0x27: case 0x37: case 0x28: case 0x29: case 0x2B: case 0x3F:
         if (r4650_jit_is_store(kind))
            store(cc);
         else
            load(cc);
         break;
      default: step_over(cc); break;
   }
}

/******************************************************************************
 Branches
******************************************************************************/

UINT8 *r4650_host_unless(cc_t *cc, int condition)
{
   static const UINT8 conditions[8] = { EQ, NE, LE, GT, LT, GE, EQ, NE };

   if (condition >= IF_FALSE)
   {
      LD32(R0, FCR31);
      TST(R0, 23, 1u);
   }
   else
   {
      const unsigned a = get(cc, RS);

      if (condition <= IF_NOT_EQUAL && !RT)
         return condition == IF_EQUAL ? jump_not_zero(cc, X, a) : jump_zero(cc, X, a);
      DP(SUB | S | X, ZR, a, condition <= IF_NOT_EQUAL ? get(cc, RT) : ZR);
   }
   return jump(cc, conditions[condition] ^ 1u);
}

void r4650_host_check_loop(cc_t *cc)
{
   UINT8 *another, *now, *no_time, *back;

   LD32(R0, OFS(idle.pc));
   movi(cc, R1, cc->pc, false);
   DP(SUB | S, ZR, R0, R1);
   another = jump(cc, NE);
   LD32(R0, OFS(idle.wait));
   now     = jump_zero(cc, 0, R0);
   addi(cc, SUB, R0, R0, 1);
   ST32(OFS(idle.wait), R0);
   back    = cc->p;
   swap(cc);
   HERE(another);
   HERE(now);
   store_cycles(cc);
   ST32(OFS(this_pc), R1);
   call(cc, FN_LOOPED);
   no_time = jump_zero(cc, 0, R0);
   restore(cc, 0);
   LD32(LEFT, OFS(cycles));
   LD32(IP, OFS(stop));
   DP(SUB, LEFT, LEFT, IP);
   addi(cc, ADD, LEFT, LEFT, cc->s.cycles);
   JMP_TO(back);
   HERE(no_time);
   store_slot(cc, cc->pc + 4);
   LD32(IP, OFS(cycles));
   addi(cc, SUB, IP, IP, 1);
   ST32(OFS(cycles), IP);
   JMP_TO(cc->jit->exit_raw);
   swap(cc);
   /* It can have changed them */
   cc->s.known   = 1;
   cc->s.spoiled = false;
}

/******************************************************************************
 The Way In and Out
******************************************************************************/

typedef void (*enter_t)(r4650_t *c, const UINT8 *code, UINT16 *lines, const target_t *targets);

/* stp and ldp of 64 bits, @n in 8 bytes from the stack pointer */
#define STP(a, b, n)    OP(0xA9000000u | (UINT32)(n) << 15 | (UINT32)(b) << 10 | SP << 5 | (UINT32)(a))
#define LDP(a, b, n)    OP(0xA9400000u | (UINT32)(n) << 15 | (UINT32)(b) << 10 | SP << 5 | (UINT32)(a))

/* What is above a bool in its register is not defined */
static UINT32 step_in_block(r4650_t *c, UINT32 pc) { return r4650_step_in_block(c, pc); }
static UINT32 looped(r4650_t *c)                   { return r4650_looped(c); }

void r4650_host_begin(jit_t *j)
{
   size_t table[FN_COUNT];
   cc_t here;
   cc_t *cc = &here;
   unsigned i;

   table[FN_STEP]          = (size_t)r4650_step;
   table[FN_STEP_IN_BLOCK] = (size_t)step_in_block;
   table[FN_LOOPED]        = (size_t)looped;
   table[FN_COMPUTE]       = (size_t)r4650_compute;
   table[FN_FLUSH32]       = (size_t)r4650_flush32;
   table[FN_FLUSH64]       = (size_t)r4650_flush64;
   table[FN_LOAD]          = (size_t)r4650_load;
   table[FN_STORE]         = (size_t)r4650_store;
   table[FN_WRITTEN]       = (size_t)r4650_jit_written;
   memcpy(j->code, table, sizeof(table));

   memset(cc, 0, sizeof(*cc));
   cc->jit  = j;
   cc->p    = j->code + sizeof(table);
   j->enter = cc->p + j->run_distance;
   OP(0xA9BA0000u | LR << 10 | SP << 5 | FP);                       /* stp fp, lr, [sp, #-96]! */
   OP(0x910003FDu);                                                 /* mov fp, sp */
   for (i = 0; i < 5; i++)
      STP(CPU + 2 * i, CPU + 2 * i + 1, 2 + 2 * i);
   MOV64(CPU, R0);
   MOV64(LINES, R2);
   MOV64(TABLE, R3);
   movx(cc, BASE, (UINT64)(size_t)(j->code + j->run_distance));
   movi(cc, IP, OFS(read_page), false);
   DP(ADD | X, READ_PAGES, CPU, IP);
   movi(cc, IP, OFS(write_page), false);
   DP(ADD | X, WRITE_PAGES, CPU, IP);
   LD32(LEFT, OFS(cycles));
   LD32(IP, OFS(stop));
   DP(SUB, LEFT, LEFT, IP);
   BR(R1);

   j->exit_cycles = cc->p;
   LD32(IP, OFS(stop));
   DP(ADD, IP, IP, LEFT);
   ST32(OFS(cycles), IP);
   j->exit_pc     = cc->p;
   LD32(IP, OFS(pc));
   addi(cc, ADD, IP, IP, 4);
   ST32(OFS(next_pc), IP);
   ST8(OFS(in_delay), ZR);
   j->exit_raw    = cc->p;
   for (i = 0; i < 5; i++)
      LDP(CPU + 2 * i, CPU + 2 * i + 1, 2 + 2 * i);
   OP(0xA8C60000u | LR << 10 | SP << 5 | FP);                       /* ldp fp, lr, [sp], #96 */
   OP(0xD65F03C0u);                                                 /* ret */
}

void r4650_host_end(jit_t *j)
{
   (void)j;
}

void r4650_host_enter(r4650_t *c, const UINT8 *code)
{
   enter_t enter;

   memcpy(&enter, &c->jit->enter, sizeof(enter));
   enter(c, code, c->jit->lines, c->jit->targets);
}

void r4650_host_publish(const jit_t *j, UINT8 *start, UINT8 *end)
{
#ifdef __SWITCH__
   switch_jit_publish(start + j->run_distance, end + j->run_distance);
#else
   (void)j;
   __builtin___clear_cache((char *)start, (char *)end);
#endif
}

bool r4650_host_supported(void)
{
   return true;
}

#endif  /* R4650_JIT_ARM64 */
