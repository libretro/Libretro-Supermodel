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
 * JitArm32.c
 *
 * PowerPC to 32-bit ARM recompiler, for ARMv7 with VFP. JitBlocks.h has how it works.
 *
 * Blocks are ARM code, not Thumb. In a block these registers have a purpose, and what is
 * left is scratch:
 *
 *    r4   the lines of RAM that have blocks in them (jit_code_lines)
 *    r5   the addresses that have blocks (jit_targets)
 *    r6   the least icount a block may leave (jit_limit)
 *    r8   the base of RAM
 *    r9   icount. The one in memory is brought up to date for functions that are called.
 *    r10  the floating point registers of the PowerPC
 *    r11  its registers (PPC_REGS)
 */

#include "JitBlocks.h"

#ifdef PPC_JIT_ARM32

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

enum { R0 = 0, R1, R2, R3, LINES, TABLE, LIMIT, R7, RAM, ICOUNT, FPRS, PPC, IP, SP, LR, PC };

enum
{
   EQ = 0, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL
};

/* Data processing, by their number in the instruction. S is for those that set the flags. */
#define S               (1 << 20)
#define AND             (0x0 << 21)
#define EOR             (0x1 << 21)
#define SUB             (0x2 << 21)
#define RSB             (0x3 << 21)
#define ADD             (0x4 << 21)
#define ADC             (0x5 << 21)
#define SBC             (0x6 << 21)
#define RSC             (0x7 << 21)
#define TST             (0x8 << 21 | S)
#define CMP             (0xA << 21 | S)
#define CMN             (0xB << 21 | S)
#define ORR             (0xC << 21)
#define MOV             (0xD << 21)
#define BIC             (0xE << 21)
#define MVN             (0xF << 21)

enum { LSL = 0, LSR, ASR, ROR };

#define OFS(field)      ((unsigned)offsetof(PPC_REGS, field))
#define GPR(n)          (OFS(r) + 4 * (unsigned)(n))
#define FPR(n)          (8 * (unsigned)(n))              /* from FPRS */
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

#define OP(op)                emit(cc, (UINT32)AL << 28 | (op))
#define OPC(cond, op)         emit(cc, (UINT32)(cond) << 28 | (op))
/* op rd, rn, rm; and with rm shifted by a number, or by a register */
#define DP(op, rd, rn, rm)    OP((op) | (rn) << 16 | (rd) << 12 | (rm))
#define DPS(op, rd, rn, rm, kind, n)  OP((op) | (rn) << 16 | (rd) << 12 | (n) << 7 | (kind) << 5 | (rm))
#define SHIFT(kind, rd, rm, n)        DPS(MOV, rd, 0, rm, kind, n)
#define SHIFTR(kind, rd, rm, rs)      OP(MOV | (rd) << 12 | (rs) << 8 | (kind) << 5 | 0x10 | (rm))
#define MOVR(rd, rm)          DP(MOV, rd, 0, rm)
/* mov rd, imm under a condition; up to 255 */
#define MOVC(cond, rd, imm)   OPC(cond, 1 << 25 | MOV | (rd) << 12 | (imm))

#define LDR(rt, rn, ofs)      OP(0x05900000 | (rn) << 16 | (rt) << 12 | (ofs))
#define STR(rt, rn, ofs)      OP(0x05800000 | (rn) << 16 | (rt) << 12 | (ofs))
#define LDRB(rt, rn, ofs)     OP(0x05D00000 | (rn) << 16 | (rt) << 12 | (ofs))
#define STRB(rt, rn, ofs)     OP(0x05C00000 | (rn) << 16 | (rt) << 12 | (ofs))
#define LDRR(rt, rn, rm)      OP(0x07900000 | (rn) << 16 | (rt) << 12 | (rm))
#define STRR(rt, rn, rm)      OP(0x07800000 | (rn) << 16 | (rt) << 12 | (rm))
#define LDRBR(rt, rn, rm)     OP(0x07D00000 | (rn) << 16 | (rt) << 12 | (rm))
#define STRBR(rt, rn, rm)     OP(0x07C00000 | (rn) << 16 | (rt) << 12 | (rm))
#define LDRHR(rt, rn, rm)     OP(0x019000B0 | (rn) << 16 | (rt) << 12 | (rm))
#define STRHR(rt, rn, rm)     OP(0x018000B0 | (rn) << 16 | (rt) << 12 | (rm))
#define LDRSHR(rt, rn, rm)    OP(0x019000F0 | (rn) << 16 | (rt) << 12 | (rm))
/* Two registers, up to 255 away */
#define LDRD(rt, rn, ofs)     OP(0x01C000D0 | (rn) << 16 | (rt) << 12 | ((ofs) & 0xF0) << 4 | ((ofs) & 15))
#define STRD(rt, rn, ofs)     OP(0x01C000F0 | (rn) << 16 | (rt) << 12 | ((ofs) & 0xF0) << 4 | ((ofs) & 15))

#define LD(rt, ofs)           LDR(rt, PPC, ofs)
#define ST(ofs, rt)           STR(rt, PPC, ofs)
#define LD8(rt, ofs)          LDRB(rt, PPC, ofs)
#define ST8(ofs, rt)          STRB(rt, PPC, ofs)

/* @bits bits of rm from @from on; and into rd */
#define UBFX(rd, rm, from, bits)  OP(0x07E00050 | ((bits) - 1) << 16 | (rd) << 12 | (from) << 7 | (rm))
#define BFI(rd, rm, to, bits) OP(0x07C00010 | ((to) + (bits) - 1) << 16 | (rd) << 12 | (to) << 7 | (rm))
#define SXTB(rd, rm)          OP(0x06AF0070 | (rd) << 12 | (rm))
#define SXTH(rd, rm)          OP(0x06BF0070 | (rd) << 12 | (rm))
#define REV(rd, rm)           OP(0x06BF0F30 | (rd) << 12 | (rm))
#define REV16(rd, rm)         OP(0x06BF0FB0 | (rd) << 12 | (rm))
#define CLZ(rd, rm)           OP(0x016F0F10 | (rd) << 12 | (rm))
#define MUL(rd, rn, rm)       OP(0x00000090 | (rd) << 16 | (rm) << 8 | (rn))
#define UMULL(lo, hi, rn, rm) OP(0x00800090 | (hi) << 16 | (lo) << 12 | (rm) << 8 | (rn))
#define SMULL(lo, hi, rn, rm) OP(0x00C00090 | (hi) << 16 | (lo) << 12 | (rm) << 8 | (rn))
#define BX(rm)                OP(0x012FFF10 | (rm))
#define BLX(rm)               OP(0x012FFF30 | (rm))

/* Double precision, d0 to d15 */
#define VLDR(d, rn, ofs)      OP(0x0D900B00 | (rn) << 16 | (d) << 12 | (ofs) / 4)
#define VSTR(d, rn, ofs)      OP(0x0D800B00 | (rn) << 16 | (d) << 12 | (ofs) / 4)
#define VOP(op, d, n, m)      OP((op) | (n) << 16 | (d) << 12 | (m))
#define VADD                  0x0E300B00
#define VSUB                  0x0E300B40
#define VMUL                  0x0E200B00
#define VDIV                  0x0E800B00
#define VCMP(d, m)            (OP(0x0EB40B40 | (d) << 12 | (m)), OP(0x0EF1FA10))    /* and vmrs */
#define VCMP0(d)              (OP(0x0EB50B40 | (d) << 12), OP(0x0EF1FA10))          /* with 0 */
#define VSQRT(d, m)           OP(0x0EB10BC0 | (d) << 12 | (m))
#define VMOV_1(d)             OP(0x0EB70B00 | (d) << 12)                            /* 1.0 */
#define VCVT_WS(d)            OP(0x0EBD0BC0 | (d))                                  /* a number without fraction in s0 from d */
#define VCVT_SD(d)            OP(0x0EB70BC0 | (d))                                  /* s0 from d */
#define VCVT_DS(d)            OP(0x0EB70AC0 | (d) << 12)                            /* d from s0 */
#define VMOV_S0(rt)           OP(0x0E000A10 | (rt) << 12)
#define VMOV_FROM_S0(rt)      OP(0x0E100A10 | (rt) << 12)
#define VMOV_FROM(lo, hi, d)  OP(0x0C500B10 | (hi) << 16 | (lo) << 12 | (d))

/* A number as an operand: 8 bits rotated to the right by twice a number. False if it can't be. */
static bool operand(UINT32 imm, UINT32 *encoded)
{
   unsigned i;

   for (i = 0; i < 16; i++)
   {
      const UINT32 rotated = i ? imm << (2 * i) | imm >> (32 - 2 * i) : imm;
      if (rotated < 256)
      {
         *encoded = 1 << 25 | i << 8 | rotated;
         return true;
      }
   }
   return false;
}

static void movi(cc_t *cc, unsigned rd, UINT32 imm)
{
   UINT32 op;

   if (operand(imm, &op))
      OP(MOV | rd << 12 | op);
   else if (operand(~imm, &op))
      OP(MVN | rd << 12 | op);
   else
   {
      OP(0x03000000 | (imm & 0xF000) << 4 | rd << 12 | (imm & 0xFFF));                       /* movw */
      if (imm >> 16)
         OP(0x03400000 | (imm >> 28) << 16 | rd << 12 | ((imm >> 16) & 0xFFF));              /* movt */
   }
}

/* op rd, rn, imm, by way of ip if there is no other */
static void opi(cc_t *cc, UINT32 op, unsigned rd, unsigned rn, UINT32 imm)
{
   UINT32 encoded, other = 0, other_imm = 0;

   switch (op & ~(UINT32)S)
   {
      case ADD:             other = SUB; other_imm = 0u - imm; break;
      case SUB:             other = ADD; other_imm = 0u - imm; break;
      case CMP & ~(UINT32)S: other = CMN; other_imm = 0u - imm; break;
      case AND:             other = BIC; other_imm = ~imm;     break;
      default:              break;
   }
   if (operand(imm, &encoded))
      OP(op | rn << 16 | rd << 12 | encoded);
   else if (other && operand(other_imm, &encoded))
      OP(other | (op & S) | rn << 16 | rd << 12 | encoded);
   else
   {
      movi(cc, IP, imm);
      DP(op, rd, rn, IP);
   }
}

#define CMPI(rn, imm)   opi(cc, CMP, 0, rn, imm)

static void sti(cc_t *cc, unsigned ofs, UINT32 imm)
{
   movi(cc, IP, imm);
   ST(ofs, IP);
}

/* Jumps give the place they are at, for jit_host_patch() to say where to */
static UINT8 *jump(cc_t *cc, unsigned cond)
{
   OPC(cond, 0x0A000000);
   return cc->p - 4;
}

void jit_host_patch(UINT8 *at, const UINT8 *target)
{
   UINT32 op;

   memcpy(&op, at, 4);
   op = (op & 0xFF000000u) | (((UINT32)(target - at - 8) >> 2) & 0x00FFFFFFu);
   memcpy(at, &op, 4);
}

#define JMP_TO(target)  jit_host_patch(jump(cc, AL), target)
#define HERE(at)        jit_host_patch(at, cc->p)

/* The function's address is in the table at the start of the buffer when this is made */
static void call_fn(cc_t *cc, int fn)
{
   UINT32 function;

   memcpy(&function, jit_code + 4 * fn, 4);
   movi(cc, IP, function);
   BLX(IP);
}

/*
 * Parts of instructions
 */

/* Tells icount of the instructions before this one, and of this one too if it is @done */
static void count(cc_t *cc, bool done)
{
   const unsigned n = cc->index + done - cc->counted;
   if (n)
      opi(cc, SUB, ICOUNT, ICOUNT, n);
}

/* FPSCR[FPRF] = r0 */
static void set_fprf(cc_t *cc)
{
   LD(R1, OFS(fpscr));
   opi(cc, BIC, R1, R1, 0x0001F000);
   DP(ORR, R1, R1, R0);
   ST(OFS(fpscr), R1);
}

/* FPSCR[FPRF] as the interpreter would have it here, if it is not. */
static void sync_fprf(cc_t *cc)
{
   UINT8 *other, *done;

   if (cc->fprf < 0)
      return;
   /* A normalized number is 0x4000 shifted by its sign; the function does all others */
   LDRD(R2, FPRS, FPR(cc->fprf));
   UBFX(R0, R3, 20, 11);
   opi(cc, SUB, R0, R0, 1);
   CMPI(R0, 0x7FE);
   other = jump(cc, CS);
   movi(cc, R0, 0x4000);
   CMPI(R3, 0);
   OPC(LT, 1 << 25 | MOV | R0 << 12 | 9 << 8 | 2);    /* movlt r0, 0x8000 */
   set_fprf(cc);
   done = jump(cc, AL);
   HERE(other);
   movi(cc, R0, (UINT32)cc->fprf);
   call_fn(cc, FN_FPRF);
   HERE(done);
}

/* Leaves the block from the side with this instruction done. pc and npc are in place. */
static void leave(cc_t *cc)
{
   sync_fprf(cc);
   count(cc, true);
   JMP_TO(jit_exit_stub);
}

void jit_host_branch(cc_t *cc, UINT32 target)
{
   fixup_t *fixup = &cc->pending[cc->num_pending++];

   sync_fprf(cc);
   count(cc, true);
   sti(cc, OFS(pc), cc->pc);
   fixup->site   = jump(cc, AL);
   fixup->target = target;
   /* It goes here until there is such a block */
   HERE(fixup->site);
   sti(cc, OFS(npc), target);
   JMP_TO(jit_exit_stub);
}

/* Goes on at the address in r0, which npc has too, with this instruction done */
static void branch_indirect(cc_t *cc)
{
   count(cc, true);
   UBFX(R1, R0, 2, TARGET_BITS);
   DPS(ADD, R1, TABLE, R1, LSL, 3);
   OP(0x08900000 | R1 << 16 | 1 << R2 | 1 << R3);     /* ldm r1, {r2, r3} */
   DP(CMP, 0, R2, R0);
   jit_host_patch(jump(cc, NE), jit_exit_stub);
   DP(ADD, R3, R3, TABLE);
   BX(R3);
}

/* pc and npc are what they are for the interpreter */
static void set_pc(cc_t *cc)
{
   movi(cc, IP, cc->pc);
   ST(OFS(pc), IP);
   opi(cc, ADD, IP, IP, 4);
   ST(OFS(npc), IP);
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
   OP(0x01D000B0 | PPC << 16 | IP << 12);             /* ldrh ip, [fatalError] */
   CMPI(IP, 0);
   if (resume)
   {
      jit_host_patch(jump(cc, EQ), resume);
      leave(cc);
   }
   else
   {
      UINT8 *exit = jump(cc, NE);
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
   sync_fprf(cc);
   cc->fprf           = -1;
   cc->rounds_nearest = false;
   set_pc(cc);
   ST(OFS(icount), ICOUNT);
   movi(cc, R0, cc->op);
   call_fn(cc, FN_DISPATCH);
   LD(ICOUNT, OFS(icount));
   if (end)
   {
      leave(cc);
      cc->done = true;
   }
   else
      check_exit(cc, NULL);
}

/* r2 = XER[SO]. Leaves the flags. */
#define LOAD_SO() (LD8(R2, OFS(xer) + 3), SHIFT(LSR, R2, R2, 7))

/* CR field @crf from the flags of a comparison, of which r2 has XER[SO]. Leaves the flags
 * as they are. */
static void set_cr(cc_t *cc, bool is_unsigned, unsigned crf)
{
   OP(1 << 25 | MOV | R3 << 12 | 2);
   MOVC(is_unsigned ? CC : LT, R3, 8);
   MOVC(is_unsigned ? HI : GT, R3, 4);
   DP(ORR, R3, R3, R2);
   ST8(CRF(crf), R3);
   cc->flags_crf      = (int)crf;
   cc->flags_unsigned = is_unsigned;
}

/* CR0 from the result in @reg if the instruction has Rc */
static void set_cr0(cc_t *cc, unsigned reg, bool rc)
{
   if (!rc)
      return;
   LOAD_SO();
   CMPI(reg, 0);
   set_cr(cc, false, 0);
}

/* r0 = (rA|0) + @imm */
static void ea_imm(cc_t *cc, unsigned ra, UINT32 imm, bool update)
{
   if (ra == 0 && !update)
      movi(cc, R0, imm);
   else
   {
      LD(R0, GPR(ra));
      if (imm)
         opi(cc, ADD, R0, R0, imm);
   }
}

/* r0 = (rA|0) + rB */
static void ea_reg(cc_t *cc, unsigned ra, unsigned rb, bool update)
{
   LD(R0, GPR(rb));
   if (ra != 0 || update)
   {
      LD(R1, GPR(ra));
      DP(ADD, R0, R0, R1);
   }
}

/* Sets the flags for a branch if NE: the address in r0 is not in RAM, or not aligned */
static void check_address(cc_t *cc, int kind)
{
   static const UINT8 align[] = { 0, 1, 1, 1, 3, 3, 3, 7 };

   SHIFT(LSR, IP, R0, 23);
   if (align[kind])
      DPS(CMP, 0, IP, R0, LSL, align[kind] == 1 ? 31 : align[kind] == 3 ? 30 : 29);
   else
      CMPI(IP, 0);
}

/* What a load does with its value: r0, and r1 above it for M_F64 */
static void load_tail(cc_t *cc, int kind, unsigned rt, bool keep, bool called)
{
   switch (kind)
   {
      case M_16S:
         if (called)
            SXTH(R0, R0);
         break;
      case M_16R:
         REV16(R0, R0);
         break;
      case M_32R:
         REV(R0, R0);
         break;
      case M_F32:
         VMOV_S0(R0);
         VCVT_DS(0);
         VSTR(0, FPRS, FPR(rt));
         return;
      case M_F64:
         STRD(R0, FPRS, FPR(rt));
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
      opi(cc, SUB, ICOUNT, ICOUNT, n);
   ST(OFS(icount), ICOUNT);
}

static void after_call(cc_t *cc)
{
   const unsigned n = cc->index - cc->counted;

   LD(ICOUNT, OFS(icount));
   if (n)
      opi(cc, ADD, ICOUNT, ICOUNT, n);
}

/* Loads from the address in r0. RAM is read here, the rest by the bus. */
static void load(cc_t *cc, int kind, unsigned rt, bool keep)
{
   static const UINT8 fn[] = {
      FN_READ8, FN_READ16, FN_READ16, FN_READ16, FN_READ32, FN_READ32, FN_READ32, FN_READ64
   };
   UINT8 *slow, *resume;

   check_address(cc, kind);
   slow = jump(cc, NE);
   switch (kind)
   {
      case M_8:
         opi(cc, EOR, R0, R0, 3);
         LDRBR(R0, RAM, R0);
         break;
      case M_16:
      case M_16R:
         opi(cc, EOR, R0, R0, 2);
         LDRHR(R0, RAM, R0);
         break;
      case M_16S:
         opi(cc, EOR, R0, R0, 2);
         LDRSHR(R0, RAM, R0);
         break;
      case M_F64:
         DP(ADD, R2, RAM, R0);
         LDR(R1, R2, 0);
         LDR(R0, R2, 4);
         break;
      default:
         LDRR(R0, RAM, R0);
         break;
   }
   load_tail(cc, kind, rt, keep, false);
   resume = cc->p;

   SWAP_PLACE();
   HERE(slow);
   before_call(cc);
   call_fn(cc, fn[kind]);
   after_call(cc);
   load_tail(cc, kind, rt, keep, true);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* Stores r2, and r3 above it for M_F64, at the address in r0. A store to a line that has
 * blocks in it is for the bus, which has them discarded. */
static void store(cc_t *cc, int kind)
{
   static const UINT8 fn[] = {
      FN_WRITE8, FN_WRITE16, FN_WRITE16, FN_WRITE16, FN_WRITE32, FN_WRITE32, FN_WRITE32, FN_WRITE64
   };
   UINT8 *slow, *slow2, *resume;

   check_address(cc, kind);
   slow = jump(cc, NE);
   SHIFT(LSR, IP, R0, JIT_LINE_SHIFT);
   LDRBR(IP, LINES, IP);
   CMPI(IP, 0);
   slow2 = jump(cc, NE);
   switch (kind)
   {
      case M_8:
         opi(cc, EOR, R0, R0, 3);
         STRBR(R2, RAM, R0);
         break;
      case M_16:
         opi(cc, EOR, R0, R0, 2);
         STRHR(R2, RAM, R0);
         break;
      case M_F64:
         DP(ADD, R0, RAM, R0);
         STR(R3, R0, 0);
         STR(R2, R0, 4);
         break;
      default:
         STRR(R2, RAM, R0);
         break;
   }
   resume = cc->p;

   SWAP_PLACE();
   HERE(slow);
   HERE(slow2);
   before_call(cc);
   if (kind != M_F64)
      MOVR(R1, R2);
   call_fn(cc, fn[kind]);
   after_call(cc);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* A load or store with the address in r0: rA gets it first if the instruction updates. A
 * load's value then only counts if rT is not rA. */
static void access(cc_t *cc, int kind, bool is_store, bool update)
{
   const unsigned rt = (cc->op >> 21) & 31;
   const unsigned ra = (cc->op >> 16) & 31;

   if (is_store)
   {
      switch (kind)
      {
         case M_F32:
            VLDR(1, FPRS, FPR(rt));
            VCVT_SD(1);
            VMOV_FROM_S0(R2);
            kind = M_32;
            break;
         case M_F64:
            LDRD(R2, FPRS, FPR(rt));
            break;
         case M_16R:
            LD(R2, GPR(rt));
            REV16(R2, R2);
            kind = M_16;
            break;
         case M_32R:
            LD(R2, GPR(rt));
            REV(R2, R2);
            kind = M_32;
            break;
         default:
            LD(R2, GPR(rt));
            break;
      }
      if (update)
         ST(GPR(ra), R0);
      store(cc, kind);
   }
   else
   {
      if (update)
         ST(GPR(ra), R0);
      load(cc, kind, rt, !update || rt != ra || kind >= M_F32);
   }
}

/* lmw and stmw from the address in r0: all of it in RAM is copied here, the registers are
 * in memory after all. What else there is the interpreter does. */
static void multiple(cc_t *cc, unsigned rt, bool is_store)
{
   const unsigned last = 4 * (31 - rt);
   UINT8 *slow[5], *resume;
   unsigned i, num_slow = 0;

   check_address(cc, M_32);
   slow[num_slow++] = jump(cc, NE);
   CMPI(R0, 0x7FFFFCu - last);
   slow[num_slow++] = jump(cc, HI);
   if (is_store)
   {
      /* It is in up to three lines, none of which may have blocks in it */
      for (i = 0;; i = last - i > 64 ? i + 64 : last)
      {
         opi(cc, ADD, IP, R0, i);
         SHIFT(LSR, IP, IP, JIT_LINE_SHIFT);
         LDRBR(IP, LINES, IP);
         CMPI(IP, 0);
         slow[num_slow++] = jump(cc, NE);
         if (i == last)
            break;
      }
   }
   /* From r1 to r2 */
   opi(cc, ADD, is_store ? R1 : R2, PPC, GPR(rt));
   DP(ADD, is_store ? R2 : R1, RAM, R0);
   i = 32 - rt;
   if (i & 1)
   {
      OP(0x04900004 | R1 << 16 | R3 << 12);           /* ldr r3, [r1], #4 */
      OP(0x04800004 | R2 << 16 | R3 << 12);
      i--;
   }
   while (i)
   {
      const unsigned n = i > 16 ? 16 : i;
      OP(0x0CB00B00 | R1 << 16 | n);                  /* vldmia r1!, {d0 to d7 at most} */
      OP(0x0CA00B00 | R2 << 16 | n);
      i -= n;
   }
   resume = cc->p;

   SWAP_PLACE();
   for (i = 0; i < num_slow; i++)
      HERE(slow[i]);
   before_call(cc);
   movi(cc, R0, cc->op);
   call_fn(cc, FN_DISPATCH);
   after_call(cc);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* The carry is XER[CA] */
#define LOAD_CA() (LD8(R3, OFS(xer_ca)), CMPI(R3, 1))

/* XER[CA] is whether the condition is met. Leaves the flags. */
static void store_ca(cc_t *cc, unsigned cond)
{
   MOVC(cond, R3, 1);
   MOVC(cond ^ 1, R3, 0);
   ST8(OFS(xer_ca), R3);
   cc->ca_dirty = true;
}

/*
 * Instructions. False if the interpreter is to do it.
 */

/* Division, which not every ARMv7 has. What is not defined is what the interpreter has. */
static UINT32 divw(INT32 a, INT32 b)
{
   if (b == 0)
      return a < 0 ? 0xFFFFFFFFu : 0;
   if (b == -1 && a == (INT32)0x80000000)
      return 0xFFFFFFFFu;
   return (UINT32)(a / b);
}

static UINT32 divwu(UINT32 a, UINT32 b)
{
   return b ? a / b : 0;
}

static bool translate_31(cc_t *cc)
{
   const UINT32 op   = cc->op;
   const unsigned rt = (op >> 21) & 31;     /* or rS */
   const unsigned ra = (op >> 16) & 31;
   const unsigned rb = (op >> 11) & 31;
   const bool rc     = op & 1;
   unsigned i;

   switch ((op >> 1) & 0x3FF)
   {
      case 0:           /* cmp */
      case 32:          /* cmpl */
         LOAD_SO();
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         DP(CMP, 0, R0, R1);
         set_cr(cc, (op & 0x40) != 0, (op >> 23) & 7);
         return true;

      case 266:         /* add */
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         DP(ADD, R0, R0, R1);
         break;
      case 10:          /* addc */
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         DP(ADD | S, R0, R0, R1);
         store_ca(cc, CS);
         break;
      case 138:         /* adde */
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         LOAD_CA();
         DP(ADC | S, R0, R0, R1);
         store_ca(cc, CS);
         break;
      case 202:         /* addze */
      case 234:         /* addme */
         LD(R0, GPR(ra));
         LOAD_CA();
         opi(cc, (op & 0x40 ? SBC : ADC) | S, R0, R0, 0);
         store_ca(cc, CS);
         break;
      case 40:          /* subf */
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         DP(SUB, R0, R1, R0);
         break;
      case 8:           /* subfc */
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         DP(SUB | S, R0, R1, R0);
         store_ca(cc, CS);
         break;
      case 136:         /* subfe */
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         LOAD_CA();
         DP(SBC | S, R0, R1, R0);
         store_ca(cc, CS);
         break;
      case 200:         /* subfze */
         LD(R0, GPR(ra));
         LOAD_CA();
         opi(cc, RSC | S, R0, R0, 0);
         store_ca(cc, CS);
         break;
      case 232:         /* subfme */
         LD(R0, GPR(ra));
         LOAD_CA();
         movi(cc, R1, 0xFFFFFFFFu);
         DP(SBC | S, R0, R1, R0);
         store_ca(cc, CS);
         break;
      case 104:         /* neg */
         LD(R0, GPR(ra));
         opi(cc, RSB, R0, R0, 0);
         break;
      case 235:         /* mullw */
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         MUL(R0, R0, R1);
         break;
      case 75:          /* mulhw */
         LD(R2, GPR(ra));
         LD(R1, GPR(rb));
         SMULL(R3, R0, R2, R1);
         break;
      case 11:          /* mulhwu */
         LD(R2, GPR(ra));
         LD(R1, GPR(rb));
         UMULL(R3, R0, R2, R1);
         break;
      case 491:         /* divw */
      case 459:         /* divwu */
         LD(R0, GPR(ra));
         LD(R1, GPR(rb));
         movi(cc, IP, (UINT32)(op & 0x40 ? (size_t)divw : (size_t)divwu));
         BLX(IP);
         break;

      /* These have rS where the others have rT, and put the result in rA */
      case 28:          /* and */
         LD(R0, GPR(rt));
         LD(R1, GPR(rb));
         DP(AND, R0, R0, R1);
         goto logical;
      case 60:          /* andc */
         LD(R0, GPR(rt));
         LD(R1, GPR(rb));
         DP(BIC, R0, R0, R1);
         goto logical;
      case 444:         /* or */
         LD(R0, GPR(rt));
         if (rt != rb)
         {
            LD(R1, GPR(rb));
            DP(ORR, R0, R0, R1);
         }
         goto logical;
      case 412:         /* orc */
         LD(R0, GPR(rt));
         LD(R1, GPR(rb));
         DP(MVN, R1, 0, R1);
         DP(ORR, R0, R0, R1);
         goto logical;
      case 316:         /* xor */
         LD(R0, GPR(rt));
         LD(R1, GPR(rb));
         DP(EOR, R0, R0, R1);
         goto logical;
      case 124:         /* nor */
         LD(R0, GPR(rt));
         if (rt != rb)
         {
            LD(R1, GPR(rb));
            DP(ORR, R0, R0, R1);
         }
         DP(MVN, R0, 0, R0);
         goto logical;
      case 476:         /* nand */
         LD(R0, GPR(rt));
         LD(R1, GPR(rb));
         DP(AND, R0, R0, R1);
         DP(MVN, R0, 0, R0);
         goto logical;
      case 284:         /* eqv */
         LD(R0, GPR(rt));
         LD(R1, GPR(rb));
         DP(EOR, R0, R0, R1);
         DP(MVN, R0, 0, R0);
         goto logical;
      case 24:          /* slw */
      case 536:         /* srw */
         /* By 32 and more there is nothing left, on both */
         LD(R0, GPR(rt));
         LD(R1, GPR(rb));
         opi(cc, AND, R1, R1, 63);
         SHIFTR(op & 0x400 ? LSR : LSL, R0, R0, R1);
         goto logical;
      case 824:         /* srawi */
      {
         const unsigned sh = rb;

         LD(R0, GPR(rt));
         if (sh)
         {
            /* The carry is for numbers below 0 that lose something */
            DPS(AND, R1, R0, R0, ASR, 31);
            opi(cc, TST, 0, R1, (1u << sh) - 1);
            store_ca(cc, NE);
            SHIFT(ASR, R0, R0, sh);
         }
         else
         {
            movi(cc, R3, 0);
            ST8(OFS(xer_ca), R3);
            cc->ca_dirty = true;
         }
         goto logical;
      }
      case 26:          /* cntlzw */
         LD(R0, GPR(rt));
         CLZ(R0, R0);
         goto logical;
      case 954:         /* extsb */
         LD(R0, GPR(rt));
         SXTB(R0, R0);
         goto logical;
      case 922:         /* extsh */
         LD(R0, GPR(rt));
         SXTH(R0, R0);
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
            LD(R0, GPR(rt));
            ST(spr == 8 ? OFS(lr) : OFS(ctr), R0);
         }
         else
         {
            LD(R0, spr == 8 ? OFS(lr) : OFS(ctr));
            ST(GPR(rt), R0);
         }
         return true;
      }
      case 19:          /* mfcr */
         LD8(R0, CRF(0));
         for (i = 1; i < 8; i++)
         {
            LD8(R1, CRF(i));
            DPS(ORR, R0, R1, R0, LSL, 4);
         }
         ST(GPR(rt), R0);
         return true;
      case 144:         /* mtcrf */
         LD(R0, GPR(rt));
         for (i = 0; i < 8; i++)
         {
            if (!(op >> (19 - i) & 1))
               continue;
            UBFX(R1, R0, 28 - 4 * i, 4);
            ST8(CRF(i), R1);
         }
         return true;
      case 83:          /* mfmsr */
         LD(R0, OFS(msr));
         ST(GPR(rt), R0);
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
   ST(GPR(rt), R0);
   set_cr0(cc, R0, rc);
   return true;

logical:
   ST(GPR(ra), R0);
   set_cr0(cc, R0, rc);
   return true;
}

/* A bit of CR, in bit 0 of @reg, with others above it */
static void load_cr_bit(cc_t *cc, unsigned reg, unsigned bit)
{
   LD8(reg, CRF(bit >> 2));
   if ((bit & 3) != 3)
      SHIFT(LSR, reg, reg, 3 - (bit & 3));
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
      opi(cc, SUB | S, R1, R1, 1);
      ST(OFS(ctr), R1);
      if (bo & 16)
         return jump(cc, bo & 2 ? EQ : NE);
      not_taken = jump(cc, bo & 2 ? NE : EQ);
   }
   if (!(bo & 16))
   {
      /* The comparison before it may have left its flags */
      if (flags_crf == (int)(bi >> 2) && (bi & 3) != 3 && (bo & 4))
         taken = jump(cc, conds[flags_unsigned][bi & 3] ^ (bo & 8 ? 0 : 1));
      else
      {
         LD8(R1, CRF(bi >> 2));
         opi(cc, TST, 0, R1, 8 >> (bi & 3));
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
         if (xo == 129 || xo == 417)
            DP(MVN, R1, 0, R1);
         if (xo == 193 || xo == 289)
            DP(EOR, R0, R0, R1);
         else if (xo == 257 || xo == 225 || xo == 129)
            DP(AND, R0, R0, R1);
         else
            DP(ORR, R0, R0, R1);
         if (xo == 33 || xo == 225 || xo == 289)
            DP(MVN, R0, 0, R0);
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
         sync_fprf(cc);
         LD(R0, xo == 16 ? OFS(lr) : OFS(ctr));
         opi(cc, BIC, R0, R0, 3);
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
   UINT32 code;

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
            LDRD(R0, FPRS, FPR(b));
            if (xo != 72)
               opi(cc, xo == 40 ? EOR : xo == 136 ? ORR : BIC, R1, R1, 0x80000000u);
            STRD(R0, FPRS, FPR(t));
            return true;
         case 0:        /* fcmpu */
         case 32:       /* fcmpo */
            VLDR(0, FPRS, FPR(a));
            VLDR(1, FPRS, FPR(b));
            VCMP(0, 1);
            cold[num_cold++] = jump(cc, VS);
            OP(1 << 25 | MOV | R0 << 12 | 2);
            MOVC(MI, R0, 8);
            MOVC(GT, R0, 4);
            ST8(CRF(t >> 2), R0);
            SHIFT(LSL, R0, R0, 12);
            set_fprf(cc);
            cc->fprf = -1;
            goto finish;
         case 12:       /* frsp, which rounds to nearest whatever FPSCR says */
            VLDR(0, FPRS, FPR(b));
            VCMP(0, 0);
            cold[num_cold++] = jump(cc, VS);
            VCVT_SD(0);
            VCVT_DS(0);
            VSTR(0, FPRS, FPR(t));
            cc->fprf = (int)t;
            goto finish;
         case 15:       /* fctiwz */
            VLDR(1, FPRS, FPR(b));
            VCMP(1, 1);
            cold[num_cold++] = jump(cc, VS);
            VCVT_WS(1);
            VMOV_FROM_S0(R0);
            CMPI(R0, 0x80000000u);          /* this, or less */
            cold[num_cold++] = jump(cc, EQ);
            movi(cc, R1, 0);
            STRD(R0, FPRS, FPR(t));
            goto finish;
         default:
            break;
      }
      if ((xo & 31) == 23)                  /* fsel */
      {
         VLDR(0, FPRS, FPR(a));
         LDRD(R0, FPRS, FPR(c));
         LDRD(R2, FPRS, FPR(b));
         VCMP0(0);
         OPC(LT, MOV | R0 << 12 | R2);      /* less, or a NaN */
         OPC(LT, MOV | R1 << 12 | R3);
         STRD(R0, FPRS, FPR(t));
         return true;
      }
   }

   switch (xo & 31)
   {
      case 18: code = VDIV; break;
      case 20: code = VSUB; break;
      case 21: code = VADD; break;
      case 24:          /* fres: 1 / frB */
      case 26:          /* frsqrte: 1 / sqrt(frB) */
         if (xo != (single ? 24 : 26))
            return false;
         code = VDIV;
         break;
      case 25: code = VMUL; break;
#ifndef __ARM_FEATURE_FMA   /* with it the interpreter's may be fused */
      case 28:
      case 30: code = VSUB; break;
      case 29:
      case 31: code = VADD; break;
#endif
      default: return false;
   }
   if ((xo & 31) < 24 && xo >= 32)
      return false;

   /* Only an instruction that is the interpreter's changes how to round. If it is another
    * way, the block is left after this one: the others do not ask any more. */
   if (!cc->rounds_nearest)
   {
      LD(R0, OFS(fpscr));
      opi(cc, TST, 0, R0, 3);
      rounds = jump(cc, NE);
      cc->rounds_nearest = true;
   }
   if (xo == 24 || xo == 26)
   {
      VLDR(1, FPRS, FPR(b));
      VCMP(1, 1);
      cold[num_cold++] = jump(cc, VS);
      if (xo == 26)
         VSQRT(1, 1);
      VMOV_1(0);
      VOP(code, 0, 0, 1);
      if (xo == 26)
      {
         /* Of a number below 0 it is a NaN, with a sign that is up to the library */
         VCMP(0, 0);
         cold[num_cold++] = jump(cc, VS);
      }
      goto result;
   }
   VLDR(0, FPRS, FPR(a));
   if ((xo & 31) >= 25)
   {
      VLDR(1, FPRS, FPR(c));
      VCMP(0, 1);
      cold[num_cold++] = jump(cc, VS);
      VOP(VMUL, 0, 0, 1);
   }
   if ((xo & 31) != 25)
   {
      /* A product that is a NaN came from no NaN, and goes through as it would either way
       * round */
      VLDR(1, FPRS, FPR(b));
      if ((xo & 31) >= 25)
         VCMP(1, 1);
      else
         VCMP(0, 1);
      cold[num_cold++] = jump(cc, VS);
      VOP(code, 0, 0, 1);
   }
result:
   if (single)
   {
      VCVT_SD(0);
      VCVT_DS(0);
   }
   if ((xo & 31) >= 30)
   {
      /* Compilers differ in the sign that a NaN gets */
      VCMP(0, 0);
      cold[num_cold++] = jump(cc, VS);
      VMOV_FROM(R2, R3, 0);
      opi(cc, EOR, R3, R3, 0x80000000u);
      STRD(R2, FPRS, FPR(t));
   }
   else
      VSTR(0, FPRS, FPR(t));
   cc->fprf = (int)t;

finish:
   resume = cc->p;
   SWAP_PLACE();
   for (i = 0; i < num_cold; i++)
      HERE(cold[i]);
   movi(cc, R0, op);
   call_fn(cc, FN_DISPATCH);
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

/* rlwinm, whose usual forms are one or two instructions here. The result is in r0. */
static void rotate(cc_t *cc, unsigned rs, unsigned sh, unsigned mb, unsigned me)
{
   const UINT32 mask = jit_rotate_mask(mb, me);

   LD(R0, GPR(rs));
   if (mb == 0 && me == 31 - sh)                         /* slwi */
   {
      if (sh)
         SHIFT(LSL, R0, R0, sh);
   }
   else if (me == 31 && mb && ((32 - sh) & 31) + (32 - mb) <= 32)       /* srwi, extrwi, clrlwi */
      UBFX(R0, R0, (32 - sh) & 31, 32 - mb);
   else
   {
      if (sh)
         SHIFT(ROR, R0, R0, 32 - sh);
      if (mask != 0xFFFFFFFFu)
         opi(cc, AND, R0, R0, mask);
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

   if (cc->fprf >= 0 && jit_overwrites_fpr(op, cc->fprf))
   {
      sync_fprf(cc);
      cc->fprf = -1;
   }
   switch (op >> 26)
   {
      case 7:           /* mulli */
         LD(R0, GPR(ra));
         movi(cc, R1, simm);
         MUL(R0, R0, R1);
         ST(GPR(rt), R0);
         break;
      case 8:           /* subfic */
         LD(R0, GPR(ra));
         movi(cc, R1, simm);
         DP(SUB | S, R0, R1, R0);
         ST(GPR(rt), R0);
         store_ca(cc, CS);
         break;
      case 10:          /* cmpli */
      case 11:          /* cmpi */
         LOAD_SO();
         LD(R0, GPR(ra));
         CMPI(R0, op & 0x04000000 ? simm : uimm);
         set_cr(cc, !(op & 0x04000000), (op >> 23) & 7);
         break;
      case 12:          /* addic */
      case 13:          /* addic. */
         LD(R0, GPR(ra));
         opi(cc, ADD | S, R0, R0, simm);
         ST(GPR(rt), R0);
         store_ca(cc, CS);
         set_cr0(cc, R0, (op & 0x04000000) != 0);
         break;
      case 14:          /* addi */
      case 15:          /* addis */
         ea_imm(cc, ra, op & 0x04000000 ? uimm << 16 : simm, false);
         ST(GPR(rt), R0);
         break;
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

         LD(R0, GPR(rt));
         if (sh)
            SHIFT(ROR, R0, R0, 32 - sh);
         LD(R1, GPR(ra));
         if (((mask + (mask & (0u - mask))) & mask) == 0 && mask != 0xFFFFFFFFu)
         {
            /* The bits are next to each other: from me on, as many as there are */
            const unsigned low  = 31 - ((op >> 1) & 31);
            const unsigned bits = ((op >> 1) & 31) - ((op >> 6) & 31) + 1;

            if (low)
               SHIFT(LSR, R0, R0, low);
            BFI(R1, R0, low, bits);
            MOVR(R0, R1);
         }
         else
         {
            opi(cc, AND, R0, R0, mask);
            opi(cc, AND, R1, R1, ~mask);
            DP(ORR, R0, R0, R1);
         }
         ST(GPR(ra), R0);
         set_cr0(cc, R0, op & 1);
         break;
      }
      case 21:          /* rlwinm */
         rotate(cc, rt, (op >> 11) & 31, (op >> 6) & 31, (op >> 1) & 31);
         ST(GPR(ra), R0);
         set_cr0(cc, R0, op & 1);
         break;
      case 23:          /* rlwnm */
      {
         const UINT32 mask = jit_rotate_mask((op >> 6) & 31, (op >> 1) & 31);

         LD(R1, GPR((op >> 11) & 31));
         LD(R0, GPR(rt));
         opi(cc, RSB, R1, R1, 0);           /* to the left is to the right by what is left */
         SHIFTR(ROR, R0, R0, R1);
         if (mask != 0xFFFFFFFFu)
            opi(cc, AND, R0, R0, mask);
         ST(GPR(ra), R0);
         set_cr0(cc, R0, op & 1);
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
         LD(R0, GPR(rt));
         if (kind == AND || imm)
            opi(cc, kind, R0, R0, imm);
         ST(GPR(ra), R0);
         set_cr0(cc, R0, kind == AND);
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

   cc->guard = cc->p;
   OP(1 << 25 | SUB | ICOUNT << 16 | R0 << 12);       /* sub r0, icount, the number of instructions */
   DP(CMP, 0, R0, LIMIT);
   exit = jump(cc, LT);
   SWAP_PLACE();
   HERE(exit);
   sti(cc, OFS(npc), start);
   JMP_TO(jit_exit_stub);
   SWAP_PLACE();
}

void jit_host_end(cc_t *cc, unsigned length)
{
   *cc->guard = (UINT8)length;
}

void jit_host_publish(UINT8 *start, UINT8 *end)
{
   __builtin___clear_cache((char *)start, (char *)end);
}

void jit_host_enter(PPC_REGS *ppc, const UINT8 *code)
{
   enter(ppc, code);
}

bool jit_host_supported(void)
{
   return true;
}

void jit_host_start(UINT8 *code)
{
   size_t table[FN_COUNT];
   cc_t starting;
   cc_t *cc = &starting;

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
   memcpy(&enter, &cc->p, sizeof(enter));
   OP(0x092D4FF0);                                    /* push {r4-r11, lr} */
   opi(cc, SUB, SP, SP, 4);
   MOVR(PPC, R0);
   opi(cc, ADD, FPRS, PPC, OFS(fpr));
   opi(cc, ADD, LINES, PPC, OFS(jit_code_lines));
   movi(cc, TABLE, (UINT32)(size_t)jit_targets);
   LD(LIMIT, OFS(jit_limit));
   LD(RAM, OFS(ram_ptr));
   LD(ICOUNT, OFS(icount));
   BX(R1);

   /* The way out */
   jit_exit_stub = cc->p;
   ST(OFS(icount), ICOUNT);
   opi(cc, ADD, SP, SP, 4);
   OP(0x08BD8FF0);                                    /* pop {r4-r11, pc} */
}

void jit_host_stop(void)
{
}

#endif  /* PPC_JIT_ARM32 */
