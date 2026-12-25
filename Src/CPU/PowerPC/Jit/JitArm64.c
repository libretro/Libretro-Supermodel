/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2026 The Supermodel Team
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
 * JitArm64.c
 *
 * PowerPC to 64-bit ARM recompiler. JitBlocks.h has how it works.
 *
 * In a block these registers have a purpose, and what is left is scratch:
 *
 *    x19  the registers of the PowerPC (PPC_REGS)
 *    x20  the base of RAM
 *    w21  icount. The one in memory is brought up to date for functions that are called.
 *    w22  the least icount a block may leave (jit_limit)
 *    x23  the lines of RAM that have blocks in them (jit_code_lines)
 *    x24  the addresses that have blocks (jit_targets)
 *    x25  the start of the buffer, where the addresses of the functions are
 *    w26 to w28  2, 4 and 8, the bits of a CR field
 *    w4 to w15   registers of the PowerPC that the block has had to do with
 *    d8 to d15   the same of its floating point registers
 *
 * What is written to a register of the PowerPC goes to memory at once, so that only what is
 * read has to be kept in mind: nothing is lost where a block is left, or the register is
 * needed for another. Of w4 to w15 nothing is left when a function has been called.
 */

#include "JitBlocks.h"

#ifdef PPC_JIT_ARM64

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

#ifdef __SWITCH__
#include "switch_jit.h"
#endif

enum
{
   R0 = 0, R1, R2, R3, IP = 16, IP2, PPC = 19, RAM, ICOUNT, LIMIT, LINES, TABLE, BASE,
   CR_EQ, CR_GT, CR_LT, FP = 29, LR, ZR, SP = 31
};

enum
{
   EQ = 0, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL
};

/* Data processing with registers. S is for those of the arithmetic that set the flags. */
#define X               0x80000000u          /* of 64 bits */
#define S               0x20000000u
#define ADD             0x0B000000u
#define SUB             0x4B000000u
#define ADC             0x1A000000u
#define SBC             0x5A000000u
#define AND             0x0A000000u
#define BIC             0x0A200000u
#define ORR             0x2A000000u
#define ORN             0x2A200000u
#define EOR             0x4A000000u
#define EON             0x4A200000u
#define ANDS            0x6A000000u
#define LSLV            0x1AC02000u
#define LSRV            0x1AC02400u
#define ASRV            0x1AC02800u
#define RORV            0x1AC02C00u
#define SDIV            0x1AC00C00u
#define UDIV            0x1AC00800u
#define MUL             0x1B007C00u
#define SMULL           0x9B207C00u
#define UMULL           0x9BA07C00u

enum { LSL = 0, LSR, ASR };

#define OFS(field)      ((unsigned)offsetof(PPC_REGS, field))
#define GPR(n)          (OFS(r) + 4 * (unsigned)(n))
#define FPR(n)          (OFS(fpr) + 8 * (unsigned)(n))
#define CRF(n)          (OFS(cr) + (unsigned)(n))

typedef void (*enter_t)(PPC_REGS *ppc, const UINT8 *code);

static enter_t enter;

/*
 * The emitter
 */

static void emit(cc_t *cc, UINT32 op)
{
   memcpy(cc->p, &op, 4);
   cc->p += 4;
}

#define OP(op)                emit(cc, (op))
/* op rd, rn, rm; and with rm shifted by a number */
#define DP(op, rd, rn, rm)    OP((op) | (UINT32)(rm) << 16 | (UINT32)(rn) << 5 | (UINT32)(rd))
#define DPS(op, rd, rn, rm, kind, n)  DP((op) | (UINT32)(kind) << 22 | (UINT32)(n) << 10, rd, rn, rm)
#define MOVR(rd, rm)          DP(ORR, rd, ZR, rm)
#define CMP(rn, rm)           DP(SUB | S, ZR, rn, rm)

/* Bits @from to @to of rn go to the bottom of rd, or with @from past @to up from the bottom */
#define UBFM(rd, rn, from, to)   DP(0x53000000u | (UINT32)(from) << 16 | (UINT32)(to) << 10, rd, rn, 0)
#define SBFM(rd, rn, from, to)   DP(0x13000000u | (UINT32)(from) << 16 | (UINT32)(to) << 10, rd, rn, 0)
#define SHLI(rd, rn, n)       UBFM(rd, rn, (32 - (n)) & 31, 31 - (n))
#define SHRI(rd, rn, n)       UBFM(rd, rn, n, 31)
#define SARI(rd, rn, n)       SBFM(rd, rn, n, 31)
#define ROTR(rd, rn, n)       DP(0x13800000u | (UINT32)(n) << 10, rd, rn, rn)
/* The low @bits bits of rn into rd from @low on */
#define BFI(rd, rn, low, bits)   DP(0x33000000u | (UINT32)((32 - (low)) & 31) << 16 | (UINT32)((bits) - 1) << 10, rd, rn, 0)
#define SXTB(rd, rn)          SBFM(rd, rn, 0, 7)
#define SXTH(rd, rn)          SBFM(rd, rn, 0, 15)
#define SXTW(rd, rn)          DP(0x93407C00u, rd, rn, 0)
#define SHRX(rd, rn, n)       DP(0xD340FC00u | (UINT32)(n) << 16, rd, rn, 0)
#define SWAPX(rd, rn)         DP(0x93C08000u, rd, rn, rn)      /* the two halves */
#define REV(rd, rn)           DP(0x5AC00800u, rd, rn, 0)
#define REV16(rd, rn)         DP(0x5AC00400u, rd, rn, 0)
#define CLZ(rd, rn)           DP(0x5AC01000u, rd, rn, 0)
#define CSEL(rd, rn, rm, cond)   DP(0x1A800000u | (UINT32)(cond) << 12, rd, rn, rm)
#define CSET(rd, cond)        DP(0x1A800400u | (UINT32)((cond) ^ 1) << 12, rd, ZR, ZR)

#define MEM(op, rt, rn, imm)  OP((op) | (UINT32)(imm) << 10 | (UINT32)(rn) << 5 | (UINT32)(rt))
#define LD(rt, ofs)           MEM(0xB9400000u, rt, PPC, (ofs) / 4)
#define ST(ofs, rt)           MEM(0xB9000000u, rt, PPC, (ofs) / 4)
#define LD8(rt, ofs)          MEM(0x39400000u, rt, PPC, ofs)
#define ST8(ofs, rt)          MEM(0x39000000u, rt, PPC, ofs)
#define LD16(rt, ofs)         MEM(0x79400000u, rt, PPC, (ofs) / 2)
#define LDX(rt, ofs)          MEM(0xF9400000u, rt, PPC, (ofs) / 8)
#define LDD(d, ofs)           MEM(0xFD400000u, d, PPC, (ofs) / 8)
#define STD(ofs, d)           MEM(0xFD000000u, d, PPC, (ofs) / 8)

/* rt and rn + rm, a W register that is taken for unsigned */
#define MEMR(op, rt, rn, rm)  DP((op), rt, rn, rm)
#define LDR8R                 0x38604800u
#define STR8R                 0x38204800u
#define LDR16R                0x78604800u
#define LDRS16R               0x78E04800u
#define STR16R                0x78204800u
#define LDR32R                0xB8604800u
#define STR32R                0xB8204800u
#define LDR64R                0xF8604800u
#define STR64R                0xF8204800u
#define LDRSR                 0xBC604800u       /* a float */

#define BR(rn)                OP(0xD61F0000u | (UINT32)(rn) << 5)
#define BLR(rn)               OP(0xD63F0000u | (UINT32)(rn) << 5)

/* Floating point, of double precision */
#define FADD                  0x1E602800u
#define FSUB                  0x1E603800u
#define FMUL                  0x1E600800u
#define FDIV                  0x1E601800u
#define FMADD                 0x1F400000u       /* rn * rm + ra */
#define FNMSUB                0x1F608000u       /* rn * rm - ra */
#define FCMP(n, m)            DP(0x1E602000u, 0, n, m)
#define FCVT_SD(d, n)         DP(0x1E624000u, d, n, 0)          /* a float from a double */
#define FCVT_DS(d, n)         DP(0x1E22C000u, d, n, 0)
#define FMOV(d, n)             DP(0x1E604000u, d, n, 0)
#define FSQRT(d, n)            DP(0x1E61C000u, d, n, 0)
#define FMOV_1(d)              OP(0x1E6E1000u | (d))       /* 1.0 */
#define FABS(d, n)             DP(0x1E60C000u, d, n, 0)
#define FNEG(d, n)             DP(0x1E614000u, d, n, 0)
#define FMOV_DX(d, rn)         DP(0x9E670000u, d, rn, 0)
#define FMOV_XD(rd, n)        DP(0x9E660000u, rd, n, 0)
#define FMOV_WS(rd, n)        DP(0x1E260000u, rd, n, 0)
#define FMOV_SW(d, rn)        DP(0x1E270000u, d, rn, 0)

static void movi(cc_t *cc, unsigned rd, UINT32 imm)
{
   if (imm <= 0xFFFF)
      OP(0x52800000u | imm << 5 | rd);                         /* movz */
   else if (!(imm & 0xFFFF))
      OP(0x52A00000u | (imm >> 16) << 5 | rd);                 /* movz, to the upper half */
   else if (~imm <= 0xFFFF)
      OP(0x12800000u | ~imm << 5 | rd);                        /* movn */
   else
   {
      OP(0x52800000u | (imm & 0xFFFF) << 5 | rd);
      OP(0x72A00000u | (imm >> 16) << 5 | rd);                 /* movk */
   }
}

/* op rd, rn, imm, by way of ip if there is no other: ADD or SUB, with S or without */
static void addi(cc_t *cc, UINT32 op, unsigned rd, unsigned rn, UINT32 imm)
{
   unsigned i;

   for (i = 0; i < 2; i++)
   {
      const UINT32 n = i ? 0u - imm : imm;
      const UINT32 code = (op ^ (i ? ADD ^ SUB : 0)) | 0x10000000u;

      /* Less 0 is not the same as plus 0 to the carry */
      if (n < 0x1000 && (n || !i))
      {
         OP((code & ~0x0F000000u) | 0x11000000u | n << 10 | rn << 5 | rd);
         return;
      }
      if (n && !(n & 0xFFF) && n < 0x1000000)
      {
         OP((code & ~0x0F000000u) | 0x11400000u | (n >> 12) << 10 | rn << 5 | rd);
         return;
      }
   }
   movi(cc, IP, imm);
   DP(op, rd, rn, IP);
}

#define CMPI(rn, imm)   addi(cc, SUB | S, ZR, rn, imm)

/* A mask as an operand: ones next to each other, turned around, repeated in every 2, 4, 8,
 * 16 or 32 bits. False if it can't be. */
static bool mask_operand(UINT32 mask, UINT32 *encoded)
{
   unsigned size = 32, ones = 0, turn = 0;
   UINT32 all;

   if (!mask || mask == 0xFFFFFFFFu)
      return false;
   while (size > 2)
   {
      const unsigned half = size / 2;
      if (((mask >> half) ^ mask) & ((1u << half) - 1))
         break;
      size = half;
   }
   all   = size == 32 ? 0xFFFFFFFFu : (1u << size) - 1;
   mask &= all;
   /* To where the ones start at the bottom */
   while (!(mask & 1) || mask >> (size - 1))
   {
      mask = ((mask << 1) | mask >> (size - 1)) & all;
      turn++;
   }
   while (mask & 1)
   {
      mask >>= 1;
      ones++;
   }
   if (mask)
      return false;
   *encoded = turn << 16 | (((0u - 2 * size) & 0x3F) | (ones - 1)) << 10;
   return true;
}

/* The same for AND, ORR, EOR and ANDS */
static void logi(cc_t *cc, UINT32 op, unsigned rd, unsigned rn, UINT32 imm)
{
   UINT32 encoded;

   if (mask_operand(imm, &encoded))
      OP((op & 0x60000000u) | 0x12000000u | encoded | rn << 5 | rd);
   else
   {
      movi(cc, IP, imm);
      DP(op, rd, rn, IP);
   }
}

static void sti(cc_t *cc, unsigned ofs, UINT32 imm)
{
   if (!imm)
      ST(ofs, ZR);
   else
   {
      movi(cc, IP, imm);
      ST(ofs, IP);
   }
}

/* Jumps give the place they are at, for jit_host_patch() to say where to. Those with a
 * condition reach as far as the cold code of the block. */
static UINT8 *jump(cc_t *cc, unsigned cond)
{
   OP(cond == AL ? 0x14000000u : 0x54000000u | cond);
   return cc->p - 4;
}

static UINT8 *jump_zero(cc_t *cc, unsigned reg)
{
   OP(0x34000000u | reg);
   return cc->p - 4;
}

static UINT8 *jump_not_zero(cc_t *cc, unsigned reg)
{
   OP(0x35000000u | reg);
   return cc->p - 4;
}

void jit_host_patch(UINT8 *at, const UINT8 *target)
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

#define JMP_TO(target)  jit_host_patch(jump(cc, AL), target)
#define HERE(at)        jit_host_patch(at, cc->p)

static void call_fn(cc_t *cc, int fn)
{
   MEM(0xF9400000u, IP, BASE, fn);
   BLR(IP);
}

/*
 * The PowerPC's registers in ours
 */

#define FIRST_GPR       4
#define NUM_GPRS        12
#define FIRST_FPR       8
#define NUM_FPRS        8

typedef struct
{
   UINT8 first;                  /* ours */
   UINT8 count;
   UINT8 where[32];              /* the number of ours that has it, from 1, or 0 */
   UINT8 what[NUM_GPRS];         /* which of the PowerPC's, from 1, or 0 */
   UINT32 used[NUM_GPRS];        /* when it was last */
} cache_t;

static cache_t gprs = { FIRST_GPR, NUM_GPRS, { 0 }, { 0 }, { 0 } };
static cache_t fprs = { FIRST_FPR, NUM_FPRS, { 0 }, { 0 }, { 0 } };
static UINT32 uses;

static void forget(cache_t *cache)
{
   memset(cache->where, 0, sizeof(cache->where));
   memset(cache->what, 0, sizeof(cache->what));
   memset(cache->used, 0, sizeof(cache->used));
}

/* Ours for register @n, the one that has not been used for longest if there is none yet.
 * What is in it is only what is in the PowerPC's if @is_new is false. */
static unsigned find_register(cache_t *cache, unsigned n, bool *is_new)
{
   unsigned i = cache->where[n];

   *is_new = i == 0;
   if (!i)
   {
      unsigned k;
      for (k = 1; k < cache->count; k++)
         if (cache->used[k] < cache->used[i])
            i = k;
      if (cache->what[i])
         cache->where[cache->what[i] - 1] = 0;
      cache->what[i]  = (UINT8)(n + 1);
      cache->where[n] = (UINT8)++i;
   }
   cache->used[i - 1] = ++uses;
   return cache->first + i - 1;
}

/* The register that has rN. An instruction gets what it reads first, then what it sets. */
static unsigned get(cc_t *cc, unsigned n)
{
   bool is_new;
   const unsigned reg = find_register(&gprs, n, &is_new);
   if (is_new)
      LD(reg, GPR(n));
   return reg;
}

static unsigned getf(cc_t *cc, unsigned n)
{
   bool is_new;
   const unsigned reg = find_register(&fprs, n, &is_new);
   if (is_new)
      LDD(reg, FPR(n));
   return reg;
}

/* The register that rN is to be put into, which put() then writes to memory */
static unsigned set(unsigned n)
{
   bool is_new;
   return find_register(&gprs, n, &is_new);
}

static unsigned setf(unsigned n)
{
   bool is_new;
   return find_register(&fprs, n, &is_new);
}

static void put(cc_t *cc, unsigned n)
{
   ST(GPR(n), gprs.first + gprs.where[n] - 1);
}

static void putf(cc_t *cc, unsigned n)
{
   STD(FPR(n), fprs.first + fprs.where[n] - 1);
}

/* In cold code that called a function: what the rest of the block takes to be there */
static void reload(cc_t *cc)
{
   unsigned i;

   for (i = 0; i < gprs.count; i++)
      if (gprs.what[i])
         LD(gprs.first + i, GPR(gprs.what[i] - 1));
}

/*
 * Parts of instructions
 */

/* Tells icount of the instructions before this one, and of this one too if it is @done */
static void count(cc_t *cc, bool done)
{
   const unsigned n = cc->index + done - cc->counted;
   if (n)
      addi(cc, SUB, ICOUNT, ICOUNT, n);
}

/* FPSCR[FPRF] = w0 */
static void set_fprf(cc_t *cc)
{
   LD(R1, OFS(fpscr));
   logi(cc, AND, R1, R1, ~0x0001F000u);
   DP(ORR, R1, R1, R0);
   ST(OFS(fpscr), R1);
}

/* FPSCR[FPRF] as the interpreter would have it here, if it is not. The block goes on with
 * its registers if @go_on. */
static void sync_fprf(cc_t *cc, bool go_on)
{
   UINT8 *other, *done;

   if (cc->fprf < 0)
      return;
   /* A normalized number is 0x4000 shifted by its sign; the function does all others */
   LD(R2, FPR(cc->fprf) + 4);
   UBFM(R0, R2, 20, 30);
   addi(cc, SUB, R0, R0, 1);
   CMPI(R0, 0x7FE);
   other = jump(cc, CS);
   SHRI(R1, R2, 31);
   movi(cc, R0, 0x4000);
   DP(LSLV, R0, R0, R1);
   set_fprf(cc);
   done = jump(cc, AL);
   HERE(other);
   movi(cc, R0, (UINT32)cc->fprf);
   call_fn(cc, FN_FPRF);
   if (go_on)
      reload(cc);
   HERE(done);
}

/* Leaves the block from the side with this instruction done. pc and npc are in place. */
static void leave(cc_t *cc)
{
   sync_fprf(cc, false);
   count(cc, true);
   JMP_TO(jit_exit_stub);
}

void jit_host_branch(cc_t *cc, UINT32 target)
{
   fixup_t *fixup = &cc->pending[cc->num_pending++];

   sync_fprf(cc, false);
   count(cc, true);
   sti(cc, OFS(pc), cc->pc);
   fixup->site   = jump(cc, AL);
   fixup->target = target;
   /* It goes here until there is such a block */
   HERE(fixup->site);
   sti(cc, OFS(npc), target);
   JMP_TO(jit_exit_stub);
}

/* Goes on at the address in w0, which npc has too, with this instruction done */
static void branch_indirect(cc_t *cc)
{
   UINT8 *found;

   count(cc, true);
   UBFM(R1, R0, 2, 2 + TARGET_BITS - 1);
   MEMR(LDR64R | 1u << 12, R1, TABLE, R1);            /* ldr x1, [table, w1, uxtw #3] */
   CMP(R0, R1);
   found = jump(cc, EQ);
   JMP_TO(jit_exit_stub);
   HERE(found);
   DPS(ADD | X, R1, BASE, R1, LSR, 32);
   BR(R1);
}

/* pc and npc are what they are for the interpreter */
static void set_pc(cc_t *cc)
{
   movi(cc, IP, cc->pc);
   addi(cc, ADD, IP2, IP, 4);
   OP(0x29000000u | OFS(pc) / 4 << 15 | IP2 << 10 | PPC << 5 | IP);      /* stp */
}

/* XER gets the carry */
static void sync_xer(cc_t *cc)
{
   if (!cc->ca_dirty)
      return;
   cc->ca_dirty = false;
   LD8(R0, OFS(xer_ca));
   LD(R1, OFS(xer));
   BFI(R1, R0, 29, 1);
   ST(OFS(xer), R1);
}

/* Leaves if a function that was called asks for it or has halted the CPU. Cold code then
 * jumps to @resume, other code goes on. */
static void check_exit(cc_t *cc, const UINT8 *resume)
{
   LD16(IP, OFS(fatalError));                         /* and jit_exit */
   if (resume)
   {
      jit_host_patch(jump_zero(cc, IP), resume);
      leave(cc);
   }
   else
   {
      UINT8 *exit = jump_not_zero(cc, IP);
      SWAP_PLACE();
      HERE(exit);
      leave(cc);
      SWAP_PLACE();
   }
}

/* Has the interpreter do the instruction. It may halt the CPU or take an exception, and
 * the block ends if it may do more than that. */
static void fallback(cc_t *cc, bool end)
{
   count(cc, false);
   cc->counted = cc->index;
   sync_xer(cc);
   sync_fprf(cc, false);
   cc->fprf           = -1;
   cc->rounds_nearest = false;
   set_pc(cc);
   ST(OFS(icount), ICOUNT);
   movi(cc, R0, cc->op);
   call_fn(cc, FN_DISPATCH);
   LD(ICOUNT, OFS(icount));
   forget(&gprs);
   forget(&fprs);
   if (end)
   {
      leave(cc);
      cc->done = true;
   }
   else
      check_exit(cc, NULL);
}

/* CR field @crf from the flags of a comparison. Leaves the flags as they are. */
static void set_cr(cc_t *cc, bool is_unsigned, unsigned crf)
{
   LD8(R2, OFS(xer) + 3);                             /* its top bit is SO */
   CSEL(R3, CR_EQ, CR_GT, EQ);
   CSEL(R3, CR_LT, R3, is_unsigned ? CC : LT);
   DPS(ORR, R3, R3, R2, LSR, 7);
   ST8(CRF(crf), R3);
   cc->flags_crf      = (int)crf;
   cc->flags_unsigned = is_unsigned;
}

/* CR0 from the result in @reg if the instruction has Rc */
static void set_cr0(cc_t *cc, unsigned reg, bool rc)
{
   if (!rc)
      return;
   CMPI(reg, 0);
   set_cr(cc, false, 0);
}

/* w0 = (rA|0) + @imm */
static void ea_imm(cc_t *cc, unsigned ra, UINT32 imm, bool update)
{
   if (ra == 0 && !update)
      movi(cc, R0, imm);
   else
      addi(cc, ADD, R0, get(cc, ra), imm);
}

/* w0 = (rA|0) + rB */
static void ea_reg(cc_t *cc, unsigned ra, unsigned rb, bool update)
{
   const unsigned b = get(cc, rb);
   if (ra != 0 || update)
      DP(ADD, R0, get(cc, ra), b);
   else
      MOVR(R0, b);
}

/* Jumps if the address in w0 is not in RAM, or not aligned */
static UINT8 *check_address(cc_t *cc, int kind)
{
   static const UINT8 align[] = { 0, 1, 1, 1, 3, 3, 3, 7 };

   logi(cc, ANDS, ZR, R0, 0xFF800000u | align[kind]);
   return jump(cc, NE);
}

/* What a load that called a function does with its value, which is in x0 */
static void load_tail(cc_t *cc, int kind, unsigned rt, bool keep)
{
   switch (kind)
   {
      case M_16S:
         SXTH(R0, R0);
         break;
      case M_16R:
         REV16(R0, R0);
         break;
      case M_32R:
         REV(R0, R0);
         break;
      case M_F32:
         FMOV_SW(0, R0);
         FCVT_DS(setf(rt), 0);
         putf(cc, rt);
         return;
      case M_F64:
         FMOV_DX(setf(rt), R0);
         putf(cc, rt);
         return;
      default:
         break;
   }
   if (keep)
      ST(GPR(rt), R0);
}

/* Before and after a function that reads or writes memory: the interpreter's icount does
 * not have the instructions before this one yet, unlike the block's */
static void before_call(cc_t *cc)
{
   const unsigned n = cc->index - cc->counted;

   set_pc(cc);
   if (n)
      addi(cc, SUB, ICOUNT, ICOUNT, n);
   ST(OFS(icount), ICOUNT);
}

static void after_call(cc_t *cc)
{
   const unsigned n = cc->index - cc->counted;

   LD(ICOUNT, OFS(icount));
   if (n)
      addi(cc, ADD, ICOUNT, ICOUNT, n);
}

/* Loads from the address in w0. RAM is read here, the rest by the bus. */
static void load(cc_t *cc, int kind, unsigned rt, bool keep)
{
   static const UINT8 fn[] = {
      FN_READ8, FN_READ16, FN_READ16, FN_READ16, FN_READ32, FN_READ32, FN_READ32, FN_READ64
   };
   static const UINT32 ops[] = {
      LDR8R, LDR16R, LDRS16R, LDR16R, LDR32R, LDR32R, LDRSR, LDR64R
   };
   UINT8 *slow, *resume;
   unsigned to = R0;

   slow = check_address(cc, kind);
   if (kind <= M_16R)
      logi(cc, EOR, R0, R0, kind == M_8 ? 3 : 2);
   if (kind == M_F32)
   {
      MEMR(LDRSR, 0, RAM, R0);
      FCVT_DS(setf(rt), 0);
      putf(cc, rt);
   }
   else if (kind == M_F64)
   {
      MEMR(LDR64R, R0, RAM, R0);
      SWAPX(R0, R0);
      FMOV_DX(setf(rt), R0);
      putf(cc, rt);
   }
   else
   {
      if (keep)
         to = set(rt);
      MEMR(ops[kind], to, RAM, R0);
      if (kind == M_16R)
         REV16(to, to);
      else if (kind == M_32R)
         REV(to, to);
      if (keep)
         put(cc, rt);
   }
   resume = cc->p;

   SWAP_PLACE();
   HERE(slow);
   before_call(cc);
   call_fn(cc, fn[kind]);
   after_call(cc);
   load_tail(cc, kind, rt, keep);
   reload(cc);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* Stores @from at the address in w0. A store to a line that has blocks in it is for the bus,
 * which has them discarded. */
static void store(cc_t *cc, int kind, unsigned from)
{
   static const UINT8 fn[] = {
      FN_WRITE8, FN_WRITE16, FN_WRITE16, FN_WRITE16, FN_WRITE32, FN_WRITE32, FN_WRITE32, FN_WRITE64
   };
   UINT8 *slow, *slow2, *resume;

   slow = check_address(cc, kind);
   SHRI(IP, R0, JIT_LINE_SHIFT);
   MEMR(LDR8R, IP, LINES, IP);
   slow2 = jump_not_zero(cc, IP);
   switch (kind)
   {
      case M_8:
         logi(cc, EOR, R0, R0, 3);
         MEMR(STR8R, from, RAM, R0);
         break;
      case M_16:
         logi(cc, EOR, R0, R0, 2);
         MEMR(STR16R, from, RAM, R0);
         break;
      case M_F64:
         SWAPX(R1, from);
         MEMR(STR64R, R1, RAM, R0);
         break;
      default:
         MEMR(STR32R, from, RAM, R0);
         break;
   }
   resume = cc->p;

   SWAP_PLACE();
   HERE(slow);
   HERE(slow2);
   before_call(cc);
   DP(ORR | X, R1, ZR, from);
   call_fn(cc, fn[kind]);
   after_call(cc);
   reload(cc);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* A load or store with the address in w0: rA gets it first if the instruction updates. A
 * load's value then only counts if rT is not rA. */
static void access(cc_t *cc, int kind, bool is_store, bool update)
{
   const unsigned rt = (cc->op >> 21) & 31;
   const unsigned ra = (cc->op >> 16) & 31;
   unsigned from     = R2;

   if (is_store)
   {
      switch (kind)
      {
         case M_F32:
            FCVT_SD(0, getf(cc, rt));
            FMOV_WS(R2, 0);
            kind = M_32;
            break;
         case M_F64:
            FMOV_XD(R2, getf(cc, rt));
            break;
         case M_16R:
            REV16(R2, get(cc, rt));
            kind = M_16;
            break;
         case M_32R:
            REV(R2, get(cc, rt));
            kind = M_32;
            break;
         default:
            from = get(cc, rt);
            if (update && rt == ra)
            {
               MOVR(R2, from);
               from = R2;
            }
            break;
      }
   }
   if (update)
   {
      MOVR(set(ra), R0);
      put(cc, ra);
   }
   if (is_store)
      store(cc, kind, from);
   else
      load(cc, kind, rt, !update || rt != ra || kind >= M_F32);
}

/* lmw and stmw from the address in w0: all of it in RAM is copied here, the registers are
 * in memory after all. What else there is the interpreter does. */
static void multiple(cc_t *cc, unsigned rt, bool is_store)
{
   const unsigned last = 4 * (31 - rt);
   UINT8 *slow[5], *resume;
   unsigned i, num_slow = 0;

   slow[num_slow++] = check_address(cc, M_32);
   CMPI(R0, 0x7FFFFCu - last);
   slow[num_slow++] = jump(cc, HI);
   if (is_store)
   {
      /* It is in up to three lines, none of which may have blocks in it */
      for (i = 0;; i = last - i > 64 ? i + 64 : last)
      {
         addi(cc, ADD, IP, R0, i);
         SHRI(IP, IP, JIT_LINE_SHIFT);
         MEMR(LDR8R, IP, LINES, IP);
         slow[num_slow++] = jump_not_zero(cc, IP);
         if (i == last)
            break;
      }
   }
   OP(0x91000000u | GPR(rt) << 10 | PPC << 5 | (is_store ? R1 : R2));   /* the registers */
   DP(ADD | X, is_store ? R2 : R1, RAM, R0);
   /* From x1 to x2 */
   for (i = 0; i <= last; )
   {
      const unsigned left = last + 4 - i;
      if (left >= 32)
      {
         OP(0xAD400000u | (i / 16) << 15 | 1 << 10 | R1 << 5);     /* ldp q0, q1 */
         OP(0xAD000000u | (i / 16) << 15 | 1 << 10 | R2 << 5);
         i += 32;
      }
      else if (left >= 16)
      {
         MEM(0x3DC00000u, 0, R1, i / 16);             /* ldr q0 */
         MEM(0x3D800000u, 0, R2, i / 16);
         i += 16;
      }
      else if (left >= 8)
      {
         MEM(0xFD400000u, 0, R1, i / 8);              /* ldr d0 */
         MEM(0xFD000000u, 0, R2, i / 8);
         i += 8;
      }
      else
      {
         MEM(0xBD400000u, 0, R1, i / 4);              /* ldr s0 */
         MEM(0xBD000000u, 0, R2, i / 4);
         i += 4;
      }
   }
   resume = cc->p;

   /* What is in ours of the registers that were loaded is old */
   for (i = rt; i < 32 && !is_store; i++)
   {
      const unsigned at = gprs.where[i];
      if (!at)
         continue;
      gprs.where[i]     = 0;
      gprs.what[at - 1] = 0;
      gprs.used[at - 1] = 0;
   }

   SWAP_PLACE();
   for (i = 0; i < num_slow; i++)
      HERE(slow[i]);
   before_call(cc);
   movi(cc, R0, cc->op);
   call_fn(cc, FN_DISPATCH);
   after_call(cc);
   reload(cc);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* The carry is XER[CA] */
#define LOAD_CA() (LD8(R3, OFS(xer_ca)), CMPI(R3, 1))

/* XER[CA] is whether the condition is met. Leaves the flags. */
static void store_ca(cc_t *cc, unsigned cond)
{
   CSET(R3, cond);
   ST8(OFS(xer_ca), R3);
   cc->ca_dirty = true;
}

/*
 * Instructions. False if the interpreter is to do it.
 */

/* to = a / b, signed. What is not defined is what the interpreter has. */
static void divw(cc_t *cc, unsigned to, unsigned a, unsigned b)
{
   UINT8 *odd, *by_zero, *resume;

   addi(cc, ADD, R2, b, 1);
   CMPI(R2, 1);
   odd = jump(cc, LS);                                /* by 0 or -1 */
   DP(SDIV, to, a, b);
   resume = cc->p;
   SWAP_PLACE();
   HERE(odd);
   by_zero = jump_zero(cc, b);
   DP(SUB | S, R0, ZR, a);                            /* csinv: -1 for the one that is too large */
   DP(0x5A800000u | VC << 12, to, R0, ZR);
   JMP_TO(resume);
   HERE(by_zero);
   SARI(to, a, 31);
   JMP_TO(resume);
   SWAP_PLACE();
}

static bool translate_31(cc_t *cc)
{
   const UINT32 op   = cc->op;
   const unsigned rt = (op >> 21) & 31;     /* or rS */
   const unsigned ra = (op >> 16) & 31;
   const unsigned rb = (op >> 11) & 31;
   const bool rc     = op & 1;
   const unsigned xo = (op >> 1) & 0x3FF;
   unsigned a, b, to;

   switch (xo)
   {
      case 0:           /* cmp */
      case 32:          /* cmpl */
         a = get(cc, ra);
         b = get(cc, rb);
         CMP(a, b);
         set_cr(cc, xo == 32, (op >> 23) & 7);
         return true;

      case 266:         /* add */
      case 10:          /* addc */
      case 138:         /* adde */
      case 40:          /* subf */
      case 8:           /* subfc */
      case 136:         /* subfe */
      case 235:         /* mullw */
         a  = get(cc, ra);
         b  = get(cc, rb);
         to = set(rt);
         if (xo == 138 || xo == 136)
            LOAD_CA();
         switch (xo)
         {
            case 266: DP(ADD, to, a, b);     break;
            case 10:  DP(ADD | S, to, a, b); break;
            case 138: DP(ADC | S, to, a, b); break;
            case 40:  DP(SUB, to, b, a);     break;
            case 8:   DP(SUB | S, to, b, a); break;
            case 136: DP(SBC | S, to, b, a); break;
            default:  DP(MUL, to, a, b);     break;
         }
         if (xo != 266 && xo != 40 && xo != 235)
            store_ca(cc, CS);
         break;
      case 202:         /* addze */
      case 234:         /* addme */
      case 200:         /* subfze */
      case 232:         /* subfme */
         a  = get(cc, ra);
         to = set(rt);
         LOAD_CA();
         if (xo == 232)
         {
            DP(ORN, R0, ZR, a);
            DP(SBC | S, to, R0, ZR);
         }
         else if (xo == 200)
            DP(SBC | S, to, ZR, a);
         else
            DP((xo == 202 ? ADC : SBC) | S, to, a, ZR);
         store_ca(cc, CS);
         break;
      case 104:         /* neg */
         a  = get(cc, ra);
         to = set(rt);
         DP(SUB, to, ZR, a);
         break;
      case 75:          /* mulhw */
      case 11:          /* mulhwu */
         a  = get(cc, ra);
         b  = get(cc, rb);
         to = set(rt);
         DP(xo == 75 ? SMULL : UMULL, to, a, b);
         SHRX(to, to, 32);
         break;
      case 491:         /* divw */
      case 459:         /* divwu */
         a  = get(cc, ra);
         b  = get(cc, rb);
         to = set(rt);
         if (xo == 459)
            DP(UDIV, to, a, b);
         else if (to == a || to == b)
         {
            divw(cc, R3, a, b);
            MOVR(to, R3);
         }
         else
            divw(cc, to, a, b);
         break;

      /* These have rS where the others have rT, and put the result in rA */
      case 28:          /* and */
      case 60:          /* andc */
      case 444:         /* or */
      case 412:         /* orc */
      case 316:         /* xor */
      case 124:         /* nor */
      case 476:         /* nand */
      case 284:         /* eqv */
      {
         UINT32 kind;

         a  = get(cc, rt);
         b  = get(cc, rb);
         to = set(ra);
         switch (xo)
         {
            case 28:  kind = AND; break;
            case 60:  kind = BIC; break;
            case 412: kind = ORN; break;
            case 316: kind = EOR; break;
            case 284: kind = EON; break;
            case 476: kind = AND; break;
            default:  kind = ORR; break;
         }
         if (xo == 124 || xo == 476)
         {
            DP(kind, R0, a, b);
            DP(ORN, to, ZR, R0);
         }
         else
            DP(kind, to, a, b);
         goto logical;
      }
      case 24:          /* slw */
      case 536:         /* srw */
         /* Of 64 bits, so that by 32 and more there is nothing left */
         a  = get(cc, rt);
         b  = get(cc, rb);
         to = set(ra);
         DP((xo == 24 ? LSLV : LSRV) | X, R0, a, b);
         MOVR(to, R0);
         goto logical;
      case 792:         /* sraw */
         a  = get(cc, rt);
         b  = get(cc, rb);
         to = set(ra);
         SXTW(R2, a);
         DP(ASRV | X, R0, R2, b);
         /* The carry is for numbers below 0 that lose something */
         DP(LSLV | X, R1, R0, b);
         DP(EOR | X, R1, R1, R2);
         DP(0xEA000000u, ZR, R1, R1);                 /* tst */
         CSET(R3, NE);
         DPS(AND, R3, R3, R2, LSR, 31);
         ST8(OFS(xer_ca), R3);
         cc->ca_dirty = true;
         MOVR(to, R0);
         goto logical;
      case 824:         /* srawi */
         a  = get(cc, rt);
         to = set(ra);
         if (rb)
         {
            DPS(AND, R1, a, a, ASR, 31);
            logi(cc, ANDS, ZR, R1, (1u << rb) - 1);
            store_ca(cc, NE);
            SARI(to, a, rb);
         }
         else
         {
            ST8(OFS(xer_ca), ZR);
            cc->ca_dirty = true;
            MOVR(to, a);
         }
         goto logical;
      case 26:          /* cntlzw */
      case 954:         /* extsb */
      case 922:         /* extsh */
         a  = get(cc, rt);
         to = set(ra);
         if (xo == 26)
            CLZ(to, a);
         else if (xo == 954)
            SXTB(to, a);
         else
            SXTH(to, a);
         goto logical;

      case 339:         /* mfspr */
      case 467:         /* mtspr */
      {
         const unsigned spr = ra | (rb << 5);
         if (spr != 8 && spr != 9)
         {
            /* Setting others may change what comes next */
            if (!(op & 0x100))
               return false;
            fallback(cc, true);
            return true;
         }
         if (op & 0x100)
         {
            a = get(cc, rt);
            ST(spr == 8 ? OFS(lr) : OFS(ctr), a);
         }
         else
         {
            to = set(rt);
            LD(to, spr == 8 ? OFS(lr) : OFS(ctr));
            put(cc, rt);
         }
         return true;
      }
      case 19:          /* mfcr */
      {
         unsigned i;
         LD8(R0, CRF(0));
         for (i = 1; i < 8; i++)
         {
            LD8(R1, CRF(i));
            DPS(ORR, R0, R1, R0, LSL, 4);
         }
         MOVR(set(rt), R0);
         put(cc, rt);
         return true;
      }
      case 144:         /* mtcrf */
      {
         const unsigned from = get(cc, rt);
         unsigned i;
         for (i = 0; i < 8; i++)
         {
            if (!(op >> (19 - i) & 1))
               continue;
            UBFM(R0, from, 28 - 4 * i, 31 - 4 * i);
            ST8(CRF(i), R0);
         }
         return true;
      }
      case 83:          /* mfmsr */
         to = set(rt);
         LD(to, OFS(msr));
         put(cc, rt);
         return true;
      case 146:         /* mtmsr */
      case 210:         /* mtsr */
      case 242:         /* mtsrin */
      case 306:         /* tlbie */
      case 370:         /* tlbia */
      case 566:         /* tlbsync */
      case 978:         /* tlbld */
      case 1010:        /* tlbli */
         fallback(cc, true);
         return true;

      case 54:          /* dcbst */
      case 86:          /* dcbf */
      case 246:         /* dcbtst */
      case 278:         /* dcbt */
      case 470:         /* dcbi */
      case 598:         /* sync */
      case 854:         /* eieio */
      case 982:         /* icbi */
      case 1014:        /* dcbz, which does nothing here */
         return true;

      case 535:  ea_reg(cc, ra, rb, false); access(cc, M_F32, false, false); return true;  /* lfsx */
      case 567:  ea_reg(cc, ra, rb, true);  access(cc, M_F32, false, true);  return true;  /* lfsux */
      case 599:  ea_reg(cc, ra, rb, false); access(cc, M_F64, false, false); return true;  /* lfdx */
      case 631:  ea_reg(cc, ra, rb, true);  access(cc, M_F64, false, true);  return true;  /* lfdux */
      case 663:  ea_reg(cc, ra, rb, false); access(cc, M_F32, true, false);  return true;  /* stfsx */
      case 695:  ea_reg(cc, ra, rb, true);  access(cc, M_F32, true, true);   return true;  /* stfsux */
      case 727:  ea_reg(cc, ra, rb, false); access(cc, M_F64, true, false);  return true;  /* stfdx */
      case 759:  ea_reg(cc, ra, rb, true);  access(cc, M_F64, true, true);   return true;  /* stfdux */
      case 23:   ea_reg(cc, ra, rb, false); access(cc, M_32, false, false);  return true;  /* lwzx */
      case 55:   ea_reg(cc, ra, rb, true);  access(cc, M_32, false, true);   return true;  /* lwzux */
      case 87:   ea_reg(cc, ra, rb, false); access(cc, M_8, false, false);   return true;  /* lbzx */
      case 119:  ea_reg(cc, ra, rb, true);  access(cc, M_8, false, true);    return true;  /* lbzux */
      case 279:  ea_reg(cc, ra, rb, false); access(cc, M_16, false, false);  return true;  /* lhzx */
      case 311:  ea_reg(cc, ra, rb, true);  access(cc, M_16, false, true);   return true;  /* lhzux */
      case 343:  ea_reg(cc, ra, rb, false); access(cc, M_16S, false, false); return true;  /* lhax */
      case 375:  ea_reg(cc, ra, rb, true);  access(cc, M_16S, false, true);  return true;  /* lhaux */
      case 534:  ea_reg(cc, ra, rb, false); access(cc, M_32R, false, false); return true;  /* lwbrx */
      case 790:  ea_reg(cc, ra, rb, false); access(cc, M_16R, false, false); return true;  /* lhbrx */
      case 151:  ea_reg(cc, ra, rb, false); access(cc, M_32, true, false);   return true;  /* stwx */
      case 183:  ea_reg(cc, ra, rb, true);  access(cc, M_32, true, true);    return true;  /* stwux */
      case 215:  ea_reg(cc, ra, rb, false); access(cc, M_8, true, false);    return true;  /* stbx */
      case 247:  ea_reg(cc, ra, rb, true);  access(cc, M_8, true, true);     return true;  /* stbux */
      case 407:  ea_reg(cc, ra, rb, false); access(cc, M_16, true, false);   return true;  /* sthx */
      case 439:  ea_reg(cc, ra, rb, true);  access(cc, M_16, true, true);    return true;  /* sthux */
      case 662:  ea_reg(cc, ra, rb, false); access(cc, M_32R, true, false);  return true;  /* stwbrx */
      case 918:  ea_reg(cc, ra, rb, false); access(cc, M_16R, true, false);  return true;  /* sthbrx */

      default:
         return false;
   }

   /* The arithmetic ones, without overflow: with it they are the interpreter's */
   put(cc, rt);
   set_cr0(cc, to, rc);
   return true;

logical:
   put(cc, ra);
   set_cr0(cc, to, rc);
   return true;
}

/* A bit of CR, in bit 0 of @reg, with others above it */
static void load_cr_bit(cc_t *cc, unsigned reg, unsigned bit)
{
   LD8(reg, CRF(bit >> 2));
   if ((bit & 3) != 3)
      SHRI(reg, reg, 3 - (bit & 3));
}

/* The condition of a branch. Gives the jump that is made if the branch is taken, or NULL
 * if it always is. */
static UINT8 *branch_taken(cc_t *cc, int flags_crf, bool flags_unsigned)
{
   static const UINT8 conds[2][3] = { { LT, GT, EQ }, { CC, HI, EQ } };
   const unsigned bo = (cc->op >> 21) & 31;
   const unsigned bi = (cc->op >> 16) & 31;
   UINT8 *taken      = NULL;
   UINT8 *not_taken  = NULL;

   if (!(bo & 4))
   {
      LD(R1, OFS(ctr));
      addi(cc, SUB, R1, R1, 1);
      ST(OFS(ctr), R1);
      if (bo & 16)
         return bo & 2 ? jump_zero(cc, R1) : jump_not_zero(cc, R1);
      not_taken = bo & 2 ? jump_not_zero(cc, R1) : jump_zero(cc, R1);
   }
   if (!(bo & 16))
   {
      /* The comparison before it may have left its flags */
      if (flags_crf == (int)(bi >> 2) && (bi & 3) != 3 && (bo & 4))
         taken = jump(cc, conds[flags_unsigned][bi & 3] ^ (bo & 8 ? 0 : 1));
      else
      {
         LD8(R1, CRF(bi >> 2));
         logi(cc, ANDS, ZR, R1, 8u >> (bi & 3));
         taken = jump(cc, bo & 8 ? NE : EQ);
      }
   }
   if (not_taken)
      HERE(not_taken);
   return taken;
}

static bool translate_19(cc_t *cc, int flags_crf, bool flags_unsigned)
{
   const UINT32 op    = cc->op;
   const unsigned bo  = (op >> 21) & 31;
   const unsigned bi  = (op >> 16) & 31;
   const unsigned xo  = (op >> 1) & 0x3FF;
   UINT8 *taken;

   switch (xo)
   {
      case 0:           /* mcrf */
         LD8(R0, CRF((op >> 18) & 7));
         ST8(CRF((op >> 23) & 7), R0);
         return true;
      case 150:         /* isync */
         return true;
      case 50:          /* rfi */
         fallback(cc, true);
         return true;

      case 33:          /* crnor */
      case 129:         /* crandc */
      case 193:         /* crxor */
      case 225:         /* crnand */
      case 257:         /* crand */
      case 289:         /* creqv */
      case 417:         /* crorc */
      case 449:         /* cror */
         load_cr_bit(cc, R0, bi);
         load_cr_bit(cc, R1, (op >> 11) & 31);
         switch (xo)
         {
            case 129: DP(BIC, R0, R0, R1); break;
            case 193: DP(EOR, R0, R0, R1); break;
            case 289: DP(EON, R0, R0, R1); break;
            case 225:
            case 257: DP(AND, R0, R0, R1); break;
            case 417: DP(ORN, R0, R0, R1); break;
            default:  DP(ORR, R0, R0, R1); break;
         }
         if (xo == 33 || xo == 225)
            DP(ORN, R0, ZR, R0);
         LD8(R1, CRF(bo >> 2));
         BFI(R1, R0, 3 - (bo & 3), 1);
         ST8(CRF(bo >> 2), R1);
         return true;

      case 16:          /* bclr */
      case 528:         /* bcctr */
         /* Counting down on the way to CTR is not for here */
         if (!(bo & 4) && xo == 528)
         {
            fallback(cc, true);
            return true;
         }
         taken = branch_taken(cc, flags_crf, flags_unsigned);
         if (taken)
         {
            SWAP_PLACE();
            HERE(taken);
         }
         sync_fprf(cc, false);
         LD(R0, xo == 16 ? OFS(lr) : OFS(ctr));
         logi(cc, AND, R0, R0, ~3u);
         ST(OFS(npc), R0);
         if (op & 1)
            sti(cc, OFS(lr), cc->pc + 4);
         sti(cc, OFS(pc), cc->pc);
         branch_indirect(cc);
         if (taken)
         {
            SWAP_PLACE();
            if (op & 1)
               sti(cc, OFS(lr), cc->pc + 4);
         }
         else
            cc->done = true;
         return true;

      default:
         return false;
   }
}

/* Floating point: the arithmetic, when no operand is a NaN, the result is an ordinary
 * number and rounding is to nearest. What else there is the interpreter does, which for
 * these instructions needs nothing brought up to date and stops nothing. False for what is
 * not compiled at all. */
static bool translate_fp(cc_t *cc)
{
   const UINT32 op    = cc->op;
   const unsigned t   = (op >> 21) & 31;
   const unsigned a   = (op >> 16) & 31;
   const unsigned b   = (op >> 11) & 31;
   const unsigned c   = (op >> 6) & 31;
   const unsigned xo  = (op >> 1) & 1023;
   const bool single  = (op >> 26) == 59;
   UINT8 *cold[4], *resume, *rounds = NULL;
   unsigned i, num_cold = 0;
   unsigned fa, fb, fc = 0;

   if (op & 1)          /* CR1 too */
      return false;

   if (!single)
   {
      switch (xo)
      {
         case 72:       /* fmr */
         case 40:       /* fneg */
         case 136:      /* fnabs */
         case 264:      /* fabs */
         {
            const unsigned from = getf(cc, b);
            const unsigned to   = setf(t);
            if (xo == 72)
               FMOV(to, from);
            else if (xo == 40)
               FNEG(to, from);
            else
               FABS(to, from);
            if (xo == 136)
               FNEG(to, to);
            putf(cc, t);
            return true;
         }
         case 0:        /* fcmpu */
         case 32:       /* fcmpo */
            fa = getf(cc, a);
            fb = getf(cc, b);
            FCMP(fa, fb);
            cold[num_cold++] = jump(cc, VS);
            CSEL(R0, CR_EQ, CR_GT, EQ);
            CSEL(R0, CR_LT, R0, MI);
            ST8(CRF(t >> 2), R0);
            SHLI(R0, R0, 12);
            set_fprf(cc);
            cc->fprf = -1;
            goto finish;
         case 15:       /* fctiwz */
            fb = getf(cc, b);
            FCMP(fb, fb);
            cold[num_cold++] = jump(cc, VS);
            DP(0x9E780000u, R0, fb, 0);               /* fcvtzs x0, dN */
            DP(0xEB20C000u, ZR, R0, R0);              /* cmp x0, w0, sxtw */
            cold[num_cold++] = jump(cc, NE);
            MOVR(R0, R0);
            FMOV_DX(setf(t), R0);
            putf(cc, t);
            goto finish;
         default:
            break;
      }
      if ((xo & 31) == 23)                            /* fsel */
      {
         fa = getf(cc, a);
         fb = getf(cc, b);
         fc = getf(cc, c);
         OP(0x1E602008u | fa << 5);                   /* fcmp dN, #0.0 */
         DP(0x1E600C00u | LT << 12, setf(t), fb, fc); /* less, or a NaN: fcsel */
         putf(cc, t);
         return true;
      }
   }

   switch (single ? (xo & 31) | 0x20 : xo & 31)
   {
      case 12:          /* frsp, which rounds to nearest whatever FPSCR says */
         if (xo != 12)
            return false;
         fb = getf(cc, b);
         FCMP(fb, fb);
         cold[num_cold++] = jump(cc, VS);
         FMOV(0, fb);
         goto round;
      case 18: case 18 | 0x20:
      case 20: case 20 | 0x20:
      case 21: case 21 | 0x20:
         if (xo >= 32)
            return false;
         break;
      case 24 | 0x20:   /* fres: 1 / frB */
      case 26:          /* frsqrte: 1 / sqrt(frB) */
         if (xo != (single ? 24 : 26))
            return false;
         break;
      case 25: case 25 | 0x20:
      case 28: case 28 | 0x20:
      case 29: case 29 | 0x20:
      case 30: case 30 | 0x20:
      case 31: case 31 | 0x20:
         break;
      default:
         return false;
   }

   if (xo == 24 || xo == 26)
      fa = fb = getf(cc, b);
   else
   {
      fa = getf(cc, a);
      fb = getf(cc, (xo & 31) >= 25 ? c : b);
   }
   if ((xo & 31) > 26)
      fc = getf(cc, b);
   /* From here on it may be the interpreter's: all that is read is there by now.
    * Only an instruction that is the interpreter's changes how to round. If it is another
    * way, the block is left after this one: the others do not ask any more. */
   if (!cc->rounds_nearest)
   {
      LD(R0, OFS(fpscr));
      logi(cc, ANDS, ZR, R0, 3);
      rounds = jump(cc, NE);
      cc->rounds_nearest = true;
   }
   FCMP(fa, fb);
   cold[num_cold++] = jump(cc, VS);
   if (xo == 24 || xo == 26)
   {
      if (xo == 26)
      {
         FSQRT(1, fb);
         fb = 1;
      }
      FMOV_1(0);
      DP(FDIV, 0, 0, fb);
      if (xo == 26)
      {
         /* Of a number below 0 it is a NaN, with a sign that is up to the library */
         FCMP(0, 0);
         cold[num_cold++] = jump(cc, VS);
      }
   }
   else if ((xo & 31) > 25)
   {
      FCMP(fc, fc);
      cold[num_cold++] = jump(cc, VS);
      DP((xo & 1 ? FMADD : FNMSUB) | fc << 10, 0, fa, fb);
   }
   else
      DP((xo & 31) == 18 ? FDIV : (xo & 31) == 20 ? FSUB : (xo & 31) == 21 ? FADD : FMUL, 0, fa, fb);

   if (single)
   {
round:
      FCVT_SD(0, 0);
      FCVT_DS(0, 0);
   }
   if ((xo & 31) >= 30)
   {
      /* Compilers differ in the sign that a NaN gets */
      FCMP(0, 0);
      cold[num_cold++] = jump(cc, VS);
      FNEG(setf(t), 0);
   }
   else
      FMOV(setf(t), 0);
   putf(cc, t);
   cc->fprf = (int)t;

finish:
   resume = cc->p;
   SWAP_PLACE();
   for (i = 0; i < num_cold; i++)
      HERE(cold[i]);
   movi(cc, R0, op);
   call_fn(cc, FN_DISPATCH);
   if (fprs.where[t])
      LDD(fprs.first + fprs.where[t] - 1, FPR(t));
   reload(cc);
   JMP_TO(resume);
   if (rounds)
   {
      HERE(rounds);
      movi(cc, R0, op);
      call_fn(cc, FN_DISPATCH);
      set_pc(cc);
      leave(cc);
   }
   SWAP_PLACE();
   return true;
}

/* bc */
static void translate_bc(cc_t *cc, int flags_crf, bool flags_unsigned)
{
   const UINT32 op     = cc->op;
   const UINT32 target = (op & 2 ? 0 : cc->pc) + ((UINT32)(INT32)(INT16)op & ~3u);
   UINT8 *taken;

   if (op & 1)
      sti(cc, OFS(lr), cc->pc + 4);
   taken = branch_taken(cc, flags_crf, flags_unsigned);
   if (!taken)
   {
      jit_host_branch(cc, target);
      cc->done = true;
      return;
   }
   SWAP_PLACE();
   HERE(taken);
   jit_host_branch(cc, target);
   SWAP_PLACE();
}

/* rlwinm, whose usual forms are one instruction here. */
static void rotate(cc_t *cc, unsigned to, unsigned rs, unsigned sh, unsigned mb, unsigned me)
{
   const unsigned low  = 31 - me;            /* where the bits go to */
   const unsigned from = (low - sh) & 31;    /* and come from */

   if (mb <= me && from == 0)
      UBFM(to, rs, (32 - low) & 31, me - mb);
   else if (mb <= me && low == 0 && from + me - mb < 32)
      UBFM(to, rs, from, from + me - mb);
   else
   {
      const UINT32 mask = jit_rotate_mask(mb, me);

      if (sh)
      {
         ROTR(to, rs, 32 - sh);
         rs = to;
      }
      if (mask != 0xFFFFFFFFu)
         logi(cc, AND, to, rs, mask);
      else if (rs != to)
         MOVR(to, rs);
   }
}

void jit_host_translate(cc_t *cc, int flags_crf, bool flags_unsigned)
{
   const UINT32 op   = cc->op;
   const unsigned rt = (op >> 21) & 31;     /* or rS */
   const unsigned ra = (op >> 16) & 31;
   const UINT32 simm = (UINT32)(INT32)(INT16)op;
   const UINT32 uimm = op & 0xFFFF;
   bool native       = true;
   unsigned a, b, to;

   if (cc->fprf >= 0 && jit_overwrites_fpr(op, cc->fprf))
   {
      sync_fprf(cc, true);
      cc->fprf = -1;
   }
   switch (op >> 26)
   {
      case 7:           /* mulli */
         a  = get(cc, ra);
         to = set(rt);
         movi(cc, R1, simm);
         DP(MUL, to, a, R1);
         put(cc, rt);
         break;
      case 8:           /* subfic */
         a  = get(cc, ra);
         to = set(rt);
         movi(cc, R1, simm);
         DP(SUB | S, to, R1, a);
         put(cc, rt);
         store_ca(cc, CS);
         break;
      case 10:          /* cmpli */
      case 11:          /* cmpi */
         a = get(cc, ra);
         CMPI(a, op & 0x04000000 ? simm : uimm);
         set_cr(cc, !(op & 0x04000000), (op >> 23) & 7);
         break;
      case 12:          /* addic */
      case 13:          /* addic. */
         a  = get(cc, ra);
         to = set(rt);
         addi(cc, ADD | S, to, a, simm);
         put(cc, rt);
         store_ca(cc, CS);
         set_cr0(cc, to, (op & 0x04000000) != 0);
         break;
      case 14:          /* addi */
      case 15:          /* addis */
      {
         const UINT32 imm = op & 0x04000000 ? uimm << 16 : simm;

         a  = ra ? get(cc, ra) : ZR;
         to = set(rt);
         if (ra)
            addi(cc, ADD, to, a, imm);
         else
            movi(cc, to, imm);
         put(cc, rt);
         break;
      }
      case 16:
         translate_bc(cc, flags_crf, flags_unsigned);
         break;
      case 18:          /* b */
         if (op & 1)
            sti(cc, OFS(lr), cc->pc + 4);
         jit_host_branch(cc, (op & 2 ? 0 : cc->pc) + (((op & 0x03FFFFFC) ^ 0x02000000) - 0x02000000));
         cc->done = true;
         break;
      case 19:
         native = translate_19(cc, flags_crf, flags_unsigned);
         break;
      case 20:          /* rlwimi */
      {
         const UINT32 mask = jit_rotate_mask((op >> 6) & 31, (op >> 1) & 31);
         const unsigned sh = (op >> 11) & 31;

         b  = get(cc, rt);
         to = get(cc, ra);
         if (((op >> 6) & 31) <= ((op >> 1) & 31))
         {
            /* The bits are next to each other: from me on, as many as there are */
            const unsigned low  = 31 - ((op >> 1) & 31);
            const unsigned bits = ((op >> 1) & 31) - ((op >> 6) & 31) + 1;

            if (low != sh)
            {
               ROTR(R0, b, (low - sh) & 31);
               b = R0;
            }
            BFI(to, b, low, bits);
         }
         else
         {
            if (sh)
               ROTR(R0, b, 32 - sh);
            else
               MOVR(R0, b);
            if (mask != 0xFFFFFFFFu)
            {
               logi(cc, AND, R0, R0, mask);
               logi(cc, AND, R1, to, ~mask);
               DP(ORR, to, R0, R1);
            }
            else
               MOVR(to, R0);
         }
         put(cc, ra);
         set_cr0(cc, to, op & 1);
         break;
      }
      case 21:          /* rlwinm */
         a  = get(cc, rt);
         to = set(ra);
         rotate(cc, to, a, (op >> 11) & 31, (op >> 6) & 31, (op >> 1) & 31);
         put(cc, ra);
         set_cr0(cc, to, op & 1);
         break;
      case 23:          /* rlwnm */
      {
         const UINT32 mask = jit_rotate_mask((op >> 6) & 31, (op >> 1) & 31);

         b  = get(cc, (op >> 11) & 31);
         a  = get(cc, rt);
         to = set(ra);
         DP(SUB, R1, ZR, b);                /* to the left is to the right by what is left */
         DP(RORV, to, a, R1);
         if (mask != 0xFFFFFFFFu)
            logi(cc, AND, to, to, mask);
         put(cc, ra);
         set_cr0(cc, to, op & 1);
         break;
      }
      case 24:          /* ori */
      case 25:          /* oris */
      case 26:          /* xori */
      case 27:          /* xoris */
      case 28:          /* andi. */
      case 29:          /* andis. */
      {
         const UINT32 imm  = op & 0x04000000 ? uimm << 16 : uimm;
         const UINT32 kind = (op >> 26) >= 28 ? AND : (op >> 26) >= 26 ? EOR : ORR;

         if (kind != AND && imm == 0 && rt == ra)
            break;                          /* nop */
         a  = get(cc, rt);
         to = set(ra);
         if (kind == AND || imm)
            logi(cc, kind, to, a, imm);
         else
            MOVR(to, a);
         put(cc, ra);
         set_cr0(cc, to, kind == AND);
         break;
      }
      case 31:
         native = translate_31(cc);
         break;

      case 32:  ea_imm(cc, ra, simm, false); access(cc, M_32, false, false);  break;  /* lwz */
      case 33:  ea_imm(cc, ra, simm, true);  access(cc, M_32, false, true);   break;  /* lwzu */
      case 34:  ea_imm(cc, ra, simm, false); access(cc, M_8, false, false);   break;  /* lbz */
      case 35:  ea_imm(cc, ra, simm, true);  access(cc, M_8, false, true);    break;  /* lbzu */
      case 36:  ea_imm(cc, ra, simm, false); access(cc, M_32, true, false);   break;  /* stw */
      case 37:  ea_imm(cc, ra, simm, true);  access(cc, M_32, true, true);    break;  /* stwu */
      case 38:  ea_imm(cc, ra, simm, false); access(cc, M_8, true, false);    break;  /* stb */
      case 39:  ea_imm(cc, ra, simm, true);  access(cc, M_8, true, true);     break;  /* stbu */
      case 40:  ea_imm(cc, ra, simm, false); access(cc, M_16, false, false);  break;  /* lhz */
      case 41:  ea_imm(cc, ra, simm, true);  access(cc, M_16, false, true);   break;  /* lhzu */
      case 42:  ea_imm(cc, ra, simm, false); access(cc, M_16S, false, false); break;  /* lha */
      case 43:  ea_imm(cc, ra, simm, true);  access(cc, M_16S, false, true);  break;  /* lhau */
      case 44:  ea_imm(cc, ra, simm, false); access(cc, M_16, true, false);   break;  /* sth */
      case 45:  ea_imm(cc, ra, simm, true);  access(cc, M_16, true, true);    break;  /* sthu */
      case 48:  ea_imm(cc, ra, simm, false); access(cc, M_F32, false, false); break;  /* lfs */
      case 50:  ea_imm(cc, ra, simm, false); access(cc, M_F64, false, false); break;  /* lfd */
      case 52:  ea_imm(cc, ra, simm, false); access(cc, M_F32, true, false);  break;  /* stfs */
      case 54:  ea_imm(cc, ra, simm, false); access(cc, M_F64, true, false);  break;  /* stfd */
      case 49:  ea_imm(cc, ra, simm, true);  access(cc, M_F32, false, true);  break;  /* lfsu */
      case 51:  ea_imm(cc, ra, simm, true);  access(cc, M_F64, false, true);  break;  /* lfdu */
      case 53:  ea_imm(cc, ra, simm, true);  access(cc, M_F32, true, true);   break;  /* stfsu */
      case 55:  ea_imm(cc, ra, simm, true);  access(cc, M_F64, true, true);   break;  /* stfdu */

      case 17:          /* sc */
         fallback(cc, true);
         break;
      case 59:          /* floating point */
      case 63:
         native = translate_fp(cc);
         break;
      case 46:          /* lmw */
      case 47:          /* stmw */
         ea_imm(cc, ra, simm, false);
         multiple(cc, rt, (op >> 26) == 47);
         break;
      case 3:           /* twi */
         native = false;
         break;
      default:          /* nothing the interpreter knows either */
         fallback(cc, true);
         break;
   }
   if (!native)
      fallback(cc, false);
}

/*
 * Blocks
 */

void jit_host_begin(cc_t *cc, UINT32 start)
{
   UINT8 *exit;

   forget(&gprs);
   forget(&fprs);
   cc->guard = cc->p;
   OP(0x51000000u | ICOUNT << 5 | R0);                /* sub w0, icount, the number of instructions */
   CMP(R0, LIMIT);
   exit = jump(cc, LT);
   SWAP_PLACE();
   HERE(exit);
   sti(cc, OFS(npc), start);
   JMP_TO(jit_exit_stub);
   SWAP_PLACE();
}

void jit_host_end(cc_t *cc, unsigned length)
{
   UINT32 op;

   memcpy(&op, cc->guard, 4);
   op |= (UINT32)length << 10;
   memcpy(cc->guard, &op, 4);
}

void jit_host_publish(UINT8 *start, UINT8 *end)
{
#ifdef __SWITCH__
   switch_jit_publish(start + jit_run_distance, end + jit_run_distance);
#else
   __builtin___clear_cache((char *)start, (char *)end);
#endif
}

void jit_host_enter(PPC_REGS *ppc, const UINT8 *code)
{
   enter(ppc, code);
}

bool jit_host_supported(void)
{
   return true;
}

/* stp and ldp of 64 bits, @n in 8 bytes from the stack pointer */
#define STP(a, b, n)    OP(0xA9000000u | (UINT32)(n) << 15 | (UINT32)(b) << 10 | SP << 5 | (UINT32)(a))
#define LDP(a, b, n)    OP(0xA9400000u | (UINT32)(n) << 15 | (UINT32)(b) << 10 | SP << 5 | (UINT32)(a))

#define STPD(a, b, n)   OP(0x6D000000u | (UINT32)(n) << 15 | (UINT32)(b) << 10 | SP << 5 | (UINT32)(a))
#define LDPD(a, b, n)   OP(0x6D400000u | (UINT32)(n) << 15 | (UINT32)(b) << 10 | SP << 5 | (UINT32)(a))

/* The address of a field: they can be past what fits in an instruction */
static void field(cc_t *cc, unsigned rd, unsigned ofs)
{
   OP(0x91400000u | (ofs >> 12) << 10 | PPC << 5 | rd);
   OP(0x91000000u | (ofs & 0xFFF) << 10 | rd << 5 | rd);
}

static void movx(cc_t *cc, unsigned rd, size_t value)
{
   unsigned i;

   OP(0xD2800000u | (UINT32)(value & 0xFFFF) << 5 | rd);
   for (i = 1; i < 4; i++)
      OP(0xF2800000u | i << 21 | (UINT32)((value >> (16 * i)) & 0xFFFF) << 5 | rd);
}

void jit_host_start(UINT8 *code)
{
   const UINT8 *start;
   size_t table[FN_COUNT];
   cc_t starting;
   cc_t *cc = &starting;
   unsigned i;

   table[FN_READ8]    = (size_t)jit_read8;
   table[FN_READ16]   = (size_t)jit_read16;
   table[FN_READ32]   = (size_t)jit_read32;
   table[FN_READ64]   = (size_t)jit_read64;
   table[FN_WRITE8]   = (size_t)jit_write8;
   table[FN_WRITE16]  = (size_t)jit_write16;
   table[FN_WRITE32]  = (size_t)jit_write32;
   table[FN_WRITE64]  = (size_t)jit_write64;
   table[FN_DISPATCH] = (size_t)ppc_dispatch_opcode;
   table[FN_FPRF]     = (size_t)jit_set_fprf;
   memcpy(code, table, sizeof(table));

   /* The way in: the arguments are the registers of the PowerPC and the code to go to */
   cc->p = code + sizeof(table);
   start = cc->p + jit_run_distance;
   memcpy(&enter, &start, sizeof(enter));
   OP(0xA9B60000u | LR << 10 | SP << 5 | FP);         /* stp fp, lr, [sp, #-160]! */
   OP(0x910003FDu);                                   /* mov fp, sp */
   for (i = 0; i < 5; i++)
      STP(PPC + 2 * i, PPC + 2 * i + 1, 2 + 2 * i);
   for (i = 0; i < 4; i++)
      STPD(FIRST_FPR + 2 * i, FIRST_FPR + 2 * i + 1, 12 + 2 * i);
   DP(ORR | X, PPC, ZR, R0);
   field(cc, LINES, OFS(jit_code_lines));
   movx(cc, TABLE, (size_t)jit_targets);
   movx(cc, BASE, (size_t)(code + jit_run_distance));
   movi(cc, CR_EQ, 2);
   movi(cc, CR_GT, 4);
   movi(cc, CR_LT, 8);
   LD(LIMIT, OFS(jit_limit));
   LDX(RAM, OFS(ram_ptr));
   LD(ICOUNT, OFS(icount));
   BR(R1);

   /* The way out */
   jit_exit_stub = cc->p;
   ST(OFS(icount), ICOUNT);
   for (i = 0; i < 5; i++)
      LDP(PPC + 2 * i, PPC + 2 * i + 1, 2 + 2 * i);
   for (i = 0; i < 4; i++)
      LDPD(FIRST_FPR + 2 * i, FIRST_FPR + 2 * i + 1, 12 + 2 * i);
   OP(0xA8CA0000u | LR << 10 | SP << 5 | FP);         /* ldp fp, lr, [sp], #160 */
   OP(0xD65F03C0u);                                   /* ret */
}

void jit_host_stop(void)
{
}

#endif  /* PPC_JIT_ARM64 */
