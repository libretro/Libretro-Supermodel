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
 * JitX86.c
 *
 * PowerPC to x86 recompiler, for 64 and for 32 bits. JitBlocks.h has how it works.
 *
 * In a block rbx is the registers (PPC_REGS + 128, for short offsets) and r12 the base
 * of RAM, or ebx and esi. ebp is how much icount is over jit_limit, and the icount in memory is
 * brought up to date for functions that are called. rax, rcx and rdx are scratch. The instructions are mostly the
 * same for both: only what has to do with 64-bit numbers, addresses and calls is not.
 *
 * xmm0 and xmm1 are scratch, and from xmm2 on are the floating point registers that the
 * block has had to do with. What is written to one goes to memory at once, so that nothing
 * is lost where a block is left. After a function has been called nothing is in them.
 *
 * For 64 bits the other registers have those of the PowerPC that the block will read again
 * soon. It is the same with them, but those that a function leaves alone stay as they are.
 */

#include "JitBlocks.h"

#ifdef PPC_JIT_X86

#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include <features/features_cpu.h>
#include <retro_inline.h>

#include "OSD/Logger.h"

#if !defined(__x86_64__) && !defined(_M_X64)
#define JIT_X86_32
#endif

/* The interpreter's arithmetic is the same as SSE2's if that is what it is compiled for,
 * and does not combine operations. Then it is done here, else by the interpreter. */
#if !defined(JIT_X86_32) || defined(__SSE2_MATH__) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define JIT_SSE2_MATH
#endif

/* Blocks are entered and call out with the convention of the system, or cdecl for 32
 * bits. The test build can ask for the Windows one elsewhere. */
#if defined(JIT_X86_32) && defined(_MSC_VER)
#define JIT_ABI __cdecl
#elif defined(JIT_TEST_WIN64_ABI) && !defined(_WIN32)
#define JIT_ABI __attribute__((ms_abi))
#define JIT_WIN64
#else
#define JIT_ABI
#if defined(_WIN32) && !defined(JIT_X86_32)
#define JIT_WIN64
#endif
#endif

static JIT_ABI UINT32 x_read8(UINT32 addr)            { return jit_read8(addr); }
static JIT_ABI UINT32 x_read16(UINT32 addr)           { return jit_read16(addr); }
static JIT_ABI UINT32 x_read32(UINT32 addr)           { return jit_read32(addr); }
static JIT_ABI UINT64 x_read64(UINT32 addr)           { return jit_read64(addr); }
static JIT_ABI void x_write8(UINT32 addr, UINT32 d)   { jit_write8(addr, d); }
static JIT_ABI void x_write16(UINT32 addr, UINT32 d)  { jit_write16(addr, d); }
static JIT_ABI void x_write32(UINT32 addr, UINT32 d)  { jit_write32(addr, d); }
static JIT_ABI void x_write64(UINT32 addr, UINT64 d)  { jit_write64(addr, d); }
static JIT_ABI void x_dispatch(UINT32 opcode)         { jit_dispatch(opcode); }

/* Registers */
enum { RAX = 0, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };
#define LEFT RBP                     /* icount - jit_limit */
#ifdef JIT_WIN64
#define ARG1 RCX
#define ARG2 RDX
#else
#define ARG1 RDI
#define ARG2 RSI
#endif

/* Conditions */
enum
{
   CC_B = 2, CC_AE, CC_E, CC_NE, CC_BE, CC_A, CC_S, CC_NS, CC_P = 10,
   CC_L = 12, CC_GE, CC_LE, CC_G
};

/* Operations, as their opcode with a register destination and as their
 * number among those with an immediate */
enum { ADD = 0x03, OR = 0x0B, ADC = 0x13, AND = 0x23, SUB = 0x2B, XOR = 0x33, CMP = 0x3B };
enum { I_ADD = 0, I_OR, I_ADC, I_SBB, I_AND, I_SUB, I_XOR, I_CMP };
enum { S_ROL = 0, S_SHL = 4, S_SHR = 5, S_SAR = 7 };

/* Offsets from rbx */
#define BIAS            128
#define OFS(field)      ((int)offsetof(PPC_REGS, field) - BIAS)
#define GPR(n)          (OFS(r) + 4 * (int)(n))
#define FPR(n)          (OFS(fpr) + 8 * (int)(n))
#define CR(n)           (OFS(cr) + (int)(n))

typedef void (JIT_ABI *enter_t)(PPC_REGS *ppc, const UINT8 *code);
typedef void (*fn_t)(void);

static enter_t enter;

/*
 * The emitter
 */

#define E8(v)           (*cc->p++ = (UINT8)(v))
#define E2(a, b)        (E8(a), E8(b))
#define E3(a, b, c)     (E8(a), E8(b), E8(c))
#define E4(a, b, c, d)  (E8(a), E8(b), E8(c), E8(d))

static void e32(cc_t *cc, UINT32 v)
{
   memcpy(cc->p, &v, 4);
   cc->p += 4;
}

/* ModRM for [rbx + ofs] */
static void mem(cc_t *cc, int reg, int ofs)
{
   if (ofs >= -128 && ofs <= 127)
      E2(0x43 | (reg << 3), ofs);
   else
   {
      E8(0x83 | (reg << 3));
      e32(cc, (UINT32)ofs);
   }
}

/* What an instruction with the registers from 8 on has in front */
static void rex(cc_t *cc, int reg, int base)
{
#ifdef JIT_X86_32
   (void)cc;
   (void)reg;
   (void)base;
#else
   if (reg >= 8 || base >= 8)
      E8(0x40 | (reg >> 3) << 2 | base >> 3);
#endif
}

static void op_mem(cc_t *cc, int op, int reg, int ofs)
{
   rex(cc, reg, 0);
   E8(op);
   mem(cc, reg & 7, ofs);
}

static void op_reg(cc_t *cc, int op, int dst, int src)
{
   rex(cc, dst, src);
   E2(op, 0xC0 | (dst & 7) << 3 | (src & 7));
}

#define LD(reg, ofs)          OPM(0x8B, reg, ofs)                        /* mov reg, [ofs] */
#define ST(ofs, reg)          OPM(0x89, reg, ofs)                        /* mov [ofs], reg */
#define ST8(ofs, reg)         (E8(0x88), mem(cc, reg, ofs))
#define LD8(reg, ofs)         (E2(0x0F, 0xB6), mem(cc, reg, ofs))        /* movzx reg, byte [ofs] */
#define OPM(op, reg, ofs)     op_mem(cc, op, reg, ofs)                   /* op reg, [ofs] */
#define OPR(op, dst, src)     op_reg(cc, op, dst, src)                   /* op dst, src */
#define MOVR(dst, src)        OPR(0x8B, dst, src)
#define MOVI(reg, imm)        (rex(cc, 0, reg), E8(0xB8 | ((reg) & 7)), e32(cc, imm))
#define STI(ofs, imm)         (E8(0xC7), mem(cc, 0, ofs), e32(cc, imm))  /* mov dword [ofs], imm */
#define SHI(kind, reg, n)     E3(0xC1, 0xC0 | ((kind) << 3) | (reg), n)
#define SHCL(kind, reg)       E2(0xD3, 0xC0 | ((kind) << 3) | (reg))
#define TESTR(a, b)           OPR(0x85, a, b)
#define SETCC(cond, reg)      E3(0x0F, 0x90 | (cond), 0xC0 | (reg))
#define SETCCM(cond, ofs)     (E2(0x0F, 0x90 | (cond)), mem(cc, 0, ofs))
#define MOVZX8(dst, src)      E3(0x0F, 0xB6, 0xC0 | ((dst) << 3) | (src))
#define CMOV(cond, dst, src)  E3(0x0F, 0x40 | (cond), 0xC0 | ((dst) << 3) | (src))
#define NOT(reg)              E2(0xF7, 0xD0 | (reg))
#define NEG(reg)              E2(0xF7, 0xD8 | (reg))
#define BSWAP(reg)            E2(0x0F, 0xC8 | (reg))

/* op reg, imm */
static void opi(cc_t *cc, int kind, int reg, UINT32 imm)
{
   rex(cc, 0, reg);
   reg &= 7;
   if ((INT32)imm >= -128 && (INT32)imm <= 127)
      E3(0x83, 0xC0 | (kind << 3) | reg, imm);
   else
   {
      E2(0x81, 0xC0 | (kind << 3) | reg);
      e32(cc, imm);
   }
}

/* op dword [ofs], imm */
static void opmi(cc_t *cc, int kind, int ofs, UINT32 imm)
{
   if ((INT32)imm >= -128 && (INT32)imm <= 127)
   {
      E8(0x83);
      mem(cc, kind, ofs);
      E8(imm);
   }
   else
   {
      E8(0x81);
      mem(cc, kind, ofs);
      e32(cc, imm);
   }
}

/* Jumps give the place of their displacement, to be set later */
#define patch jit_host_patch

static UINT8 *jcc(cc_t *cc, int cond)
{
   E2(0x0F, 0x80 | cond);
   e32(cc, 0);
   return cc->p - 4;
}

static UINT8 *jmp(cc_t *cc)
{
   E8(0xE9);
   e32(cc, 0);
   return cc->p - 4;
}

static UINT8 *jcc8(cc_t *cc, int cond)
{
   E2(0x70 | cond, 0);
   return cc->p - 1;
}

static UINT8 *jmp8(cc_t *cc)
{
   E2(0xEB, 0);
   return cc->p - 1;
}

void jit_host_patch(UINT8 *at, const UINT8 *target)
{
   INT32 rel = (INT32)(target - (at + 4));
   memcpy(at, &rel, 4);
}

/* add dst, src, of addresses */
#ifdef JIT_X86_32
#define ADDP(dst, src)  OPR(0x03, dst, src)
#else
#define ADDP(dst, src)  (E8(0x48), OPR(0x03, dst, src))
#endif

#define PATCH8(at)      (*(at) = (UINT8)(cc->p - ((at) + 1)))
#define JMP_TO(target)  patch(jmp(cc), target)

static void call_fn(cc_t *cc, int fn)
{
#ifdef JIT_X86_32
   const UINT8 *function;

   memcpy(&function, jit_code + sizeof(function) * fn, sizeof(function));
   E8(0xE8);            /* call */
   e32(cc, 0);
   patch(cc->p - 4, function);
#else
   E2(0xFF, 0x15);      /* call [rip + ...] */
   e32(cc, (UINT32)(jit_code + sizeof(fn_t) * fn - (cc->p + 4)));
#endif
}

/* The arguments of a function, which are on the stack for 32 bits. */
static void args(cc_t *cc, int reg)
{
#ifdef JIT_X86_32
   E3(0x89, 0x04 | (reg << 3), 0x24);         /* mov [esp], reg */
#else
   MOVR(ARG1, reg);
#endif
}

static void arg_imm(cc_t *cc, UINT32 imm)
{
#ifdef JIT_X86_32
   E3(0xC7, 0x04, 0x24);                      /* mov dword [esp], imm */
   e32(cc, imm);
#else
   MOVI(ARG1, imm);
#endif
}

/*
 * The PowerPC's floating point registers in ours
 */

#define FIRST_XMM       2
#if defined(JIT_X86_32)
#define NUM_XMMS        6
#elif defined(JIT_WIN64)
#define NUM_XMMS        4                    /* the others are not ours to change */
#else
#define NUM_XMMS        14
#endif

enum
{
   X_MOV = 0x10, X_STORE = 0x11, X_MOVAPS = 0x28, X_CVTT = 0x2C, X_CVTI = 0x2D, X_UCOMI = 0x2E, X_SQRT = 0x51,
   X_AND = 0x54, X_ANDN = 0x55, X_OR = 0x56, X_XOR = 0x57, X_ADD = 0x58, X_MUL = 0x59, X_CVT = 0x5A,
   X_SUB = 0x5C, X_DIV = 0x5E, X_MOVD = 0x6E, X_SHUFFLE = 0x70, X_MOVD_FROM = 0x7E, X_CMP = 0xC2
};

static UINT8 xmm_of[32];                     /* ours that has it, or 0 */
static UINT8 fpr_in[NUM_XMMS];               /* which of the PowerPC's, from 1, or 0 */
static UINT32 xmm_used[NUM_XMMS];            /* when it was last */
static UINT32 xmm_uses;

/* op dst, src; @prefix is 0 for none. Either can be a register of the other kind. */
static void xmm_r(cc_t *cc, int prefix, int code, int dst, int src)
{
   if (prefix)
      E8(prefix);
#ifndef JIT_X86_32
   if (dst >= 8 || src >= 8)
      E8(0x40 | (dst >> 3) << 2 | src >> 3);
#endif
   E3(0x0F, code, 0xC0 | (dst & 7) << 3 | (src & 7));
}

/* A double between one of ours and the memory of @n: X_MOV or X_STORE */
static void xmm_m(cc_t *cc, int code, int xmm, unsigned n)
{
   E8(0xF2);
#ifndef JIT_X86_32
   if (xmm >= 8)
      E8(0x44);
#endif
   E2(0x0F, code);
   mem(cc, xmm & 7, FPR(n));
}

/* Ours for register @n, the one that has not been used for longest if there is none yet */
static int find_xmm(unsigned n, bool *is_new)
{
   int i = xmm_of[n];

   *is_new = i == 0;
   if (i)
      i -= FIRST_XMM;
   else
   {
      int k;
      for (k = 1; k < NUM_XMMS; k++)
         if (xmm_used[k] < xmm_used[i])
            i = k;
      if (fpr_in[i])
         xmm_of[fpr_in[i] - 1] = 0;
      fpr_in[i] = (UINT8)(n + 1);
      xmm_of[n] = (UINT8)(FIRST_XMM + i);
   }
   xmm_used[i] = ++xmm_uses;
   return FIRST_XMM + i;
}

/* The register that has frN */
static int getf(cc_t *cc, unsigned n)
{
   bool is_new;
   const int xmm = find_xmm(n, &is_new);
   if (is_new)
      xmm_m(cc, X_MOV, xmm, n);
   return xmm;
}

/* frN = @from */
static void putf(cc_t *cc, unsigned n, int from)
{
   bool is_new;
   const int xmm = find_xmm(n, &is_new);
   if (xmm != from)
      xmm_r(cc, 0, X_MOVAPS, xmm, from);
   xmm_m(cc, X_STORE, from, n);
}

/*
 * The PowerPC's other registers in ours
 */

/* Those that a function leaves alone come first */
static const UINT8 gpr_regs[] =
{
#if defined(JIT_X86_32)
#define KEPT_GPRS       1
   RDI                                       /* one is too few: wanted() is never true */
#elif defined(JIT_WIN64)
#define KEPT_GPRS       5
   RSI, RDI, R13, R14, R15, R8, R9, R10, R11
#else
#define KEPT_GPRS       3
   R13, R14, R15, RSI, RDI, R8, R9, R10, R11
#endif
};

#define NUM_GPRS        (sizeof(gpr_regs) / sizeof(gpr_regs[0]))

static UINT8 gpr_at[32];                     /* its place in gpr_regs, from 1, or 0 */
static UINT8 gpr_in[NUM_GPRS];               /* which of the PowerPC's is there, from 1, or 0 */
static UINT32 gpr_used[NUM_GPRS];            /* when it was last */
static UINT32 gpr_uses;

#define BIT(n)          ((UINT32)1 << (n))

/* The registers that an instruction reads and those that it writes to, as far as it is worth
 * to have them in ours */
static void gpr_use(UINT32 op, UINT32 *reads, UINT32 *writes)
{
   const UINT32 t    = BIT((op >> 21) & 31);
   const UINT32 a    = BIT((op >> 16) & 31);
   const UINT32 b    = BIT((op >> 11) & 31);
   const UINT32 a0   = a & ~1u;              /* where 0 is no register */
   const unsigned xo = (op >> 1) & 0x3FF;

   *reads  = 0;
   *writes = 0;
   switch (op >> 26)
   {
      case 7: case 8: case 12: case 13:
         *reads  = a;
         *writes = t;
         break;
      case 10: case 11:
         *reads  = a;
         break;
      case 14: case 15:
         *reads  = a0;
         *writes = t;
         break;
      case 20:
         *reads  = t | a;
         *writes = a;
         break;
      case 21: case 24: case 25: case 26: case 27: case 28: case 29:
         *reads  = t;
         *writes = a;
         break;
      case 23:
         *reads  = t | b;
         *writes = a;
         break;
      case 32: case 34: case 40: case 42:
         *reads  = a0;
         *writes = t;
         break;
      case 33: case 35: case 41: case 43:
         *reads  = a;
         *writes = t | a;
         break;
      case 36: case 38: case 44:
         *reads  = t | a0;
         break;
      case 37: case 39: case 45:
         *reads  = t | a;
         *writes = a;
         break;
      case 46:
         *reads  = a0;
         *writes = 0u - t;
         break;
      case 47: case 48: case 50: case 52: case 54:
         *reads  = a0;
         break;
      case 49: case 51: case 53: case 55:
         *reads  = a;
         *writes = a;
         break;
      case 31:
         switch (xo & 31)
         {
            case 0:                          /* the comparisons */
               *reads = a | b;
               break;
            case 8: case 10: case 11:        /* the arithmetic */
               *reads  = a | b;
               *writes = t;
               break;
            case 24: case 26: case 28:       /* the logic */
               *reads  = t | b;
               *writes = a;
               break;
            case 22: case 23:                /* memory */
               *reads = a0 | b;
               if (xo == 151 || xo == 183 || xo == 215 || xo == 247 || xo == 407 || xo == 439 || xo == 662 || xo == 918)
                  *reads |= t;
               else if (xo < 535 || xo == 790)
                  *writes = t;
               break;
            case 16:                         /* mtcrf */
               *reads  = t;
               break;
            case 19:                         /* mfcr, mfmsr, mfspr, mtspr */
               if (xo == 467)
                  *reads  = t;
               else
                  *writes = t;
               break;
         }
         break;
   }
}

/* Whether the block will read what rN has after this instruction, before long */
static bool wanted(const cc_t *cc, unsigned n)
{
#ifndef JIT_X86_32
   UINT32 reads, writes;
   unsigned i;

   for (i = 1; i <= 24 && cc->index + i < MAX_INSTS; i++)
   {
      const UINT32 op = ppc_read_opcode_at(cc->pc + 4 * i);

      gpr_use(op, &reads, &writes);
      if (reads & BIT(n))
         return true;
      if ((writes & BIT(n)) || op >> 26 == 18 || (op & 0xFE8007FE) == 0x4E800020)       /* b, blr */
         return false;
   }
#else
   (void)cc;
   (void)n;
#endif
   return false;
}

static void forget(void)
{
   memset(xmm_of, 0, sizeof(xmm_of));
   memset(fpr_in, 0, sizeof(fpr_in));
   memset(xmm_used, 0, sizeof(xmm_used));
   memset(gpr_at, 0, sizeof(gpr_at));
   memset(gpr_in, 0, sizeof(gpr_in));
   memset(gpr_used, 0, sizeof(gpr_used));
}

static void drop(unsigned n)
{
   if (gpr_at[n])
   {
      gpr_in[gpr_at[n] - 1]   = 0;
      gpr_used[gpr_at[n] - 1] = 0;
      gpr_at[n]               = 0;
   }
}

/* Ours for rN, the one that has not been used for longest if there is none yet */
static int find_gpr(unsigned n)
{
   unsigned i = gpr_at[n];

   if (!i)
   {
      unsigned k;
      for (k = 1; k < NUM_GPRS; k++)
         if (gpr_used[k] < gpr_used[i])
            i = k;
      if (gpr_in[i])
         gpr_at[gpr_in[i] - 1] = 0;
      gpr_in[i] = (UINT8)(n + 1);
      gpr_at[n] = (UINT8)++i;
   }
   gpr_used[i - 1] = ++gpr_uses;
   return gpr_regs[i - 1];
}

/* A register that has rN: one that is for it, or else @scratch */
static int get(cc_t *cc, unsigned n, int scratch)
{
   if (gpr_at[n])
      return find_gpr(n);
   if (wanted(cc, n))
      scratch = find_gpr(n);
   LD(scratch, GPR(n));
   return scratch;
}

/* @reg = rN */
static void copy(cc_t *cc, int reg, unsigned n)
{
   const int from = get(cc, n, reg);
   if (from != reg)
      MOVR(reg, from);
}

/* op reg, rN */
static void opg(cc_t *cc, int op, int reg, unsigned n)
{
   if (gpr_at[n] || wanted(cc, n))
      OPR(op, reg, get(cc, n, RAX));
   else
      OPM(op, reg, GPR(n));
}

/* rN = @from */
static void put(cc_t *cc, unsigned n, int from)
{
   ST(GPR(n), from);
   if (wanted(cc, n))
   {
      const int reg = find_gpr(n);
      if (reg != from)
         MOVR(reg, from);
   }
   else
      drop(n);
}

/* reg = @base + @imm */
static void lea(cc_t *cc, int reg, int base, UINT32 imm)
{
   const bool is_short = (INT32)imm >= -128 && (INT32)imm <= 127;

   if (!imm)
   {
      if (reg != base)
         MOVR(reg, base);
      return;
   }
   if (reg == base)
   {
      opi(cc, I_ADD, reg, imm);
      return;
   }
   rex(cc, reg, base);
   E2(0x8D, (is_short ? 0x40 : 0x80) | (reg & 7) << 3 | (base & 7));
   if (is_short)
      E8(imm);
   else
      e32(cc, imm);
}

/* In code that called a function: what the rest of the block takes to be there */
static void reload(cc_t *cc)
{
   int i;

   for (i = KEPT_GPRS; i < (int)NUM_GPRS; i++)
      if (gpr_in[i])
         LD(gpr_regs[i], GPR(gpr_in[i] - 1));
   for (i = 0; i < NUM_XMMS; i++)
      if (fpr_in[i])
         xmm_m(cc, X_MOV, FIRST_XMM + i, fpr_in[i] - 1);
}

/*
 * Parts of instructions
 */

/* Tells icount of the instructions before this one, and of this one too if it
 * is @done */
static void count(cc_t *cc, bool done)
{
   const unsigned n = cc->index + done - cc->counted;
   if (n)
      opi(cc, I_SUB, LEFT, n);
}

/* The icount in memory gets what it is after @n instructions more. Changes ecx. */
static void store_icount(cc_t *cc, unsigned n)
{
   lea(cc, RCX, LEFT, 0u - n);
   OPM(ADD, RCX, OFS(jit_limit));
   ST(OFS(icount), RCX);
}

static void load_icount(cc_t *cc, unsigned n)
{
   LD(LEFT, OFS(icount));
   OPM(SUB, LEFT, OFS(jit_limit));
   if (n)
      opi(cc, I_ADD, LEFT, n);
}

/* Puts aside what FPSCR[FPRF] is to be of, if it is not up to date */
static void sync_fprf(cc_t *cc)
{
   if (cc->fprf < 0)
      return;
   xmm_m(cc, X_MOV, 0, (unsigned)cc->fprf);
   E3(0xF2, 0x0F, X_STORE);                 /* movsd [fprf_value], xmm0 */
   mem(cc, 0, OFS(fprf_value));
   E8(0xC6);                                /* mov byte [fprf_pending], 1 */
   mem(cc, 0, OFS(fprf_pending));
   E8(1);
}

/* Leaves the block from the side with this instruction done. pc and npc are
 * in place. */
static void leave(cc_t *cc)
{
   sync_fprf(cc);
   count(cc, true);
   JMP_TO(jit_exit_stub);
}

/* A jump to the block at @target */
static void chain(cc_t *cc, UINT32 target)
{
   fixup_t *fixup = &cc->pending[cc->num_pending++];

   fixup->site   = jmp(cc);
   fixup->target = target;
   /* It goes here until there is such a block */
   STI(OFS(npc), target);
   JMP_TO(jit_exit_stub);
}

/* Goes on at @target with this instruction done */
void jit_host_branch(cc_t *cc, UINT32 target)
{
   sync_fprf(cc);
   count(cc, true);
   STI(OFS(pc), cc->pc);
   chain(cc, target);
}

/* Goes on at the address in eax, which npc has too, with this instruction done */
static void branch_indirect(cc_t *cc)
{
   count(cc, true);
   MOVR(RCX, RAX);
   opi(cc, I_AND, RCX, (TARGETS - 1) << 2);
#ifdef JIT_X86_32
   MOVI(RDX, (UINT32)(size_t)jit_targets);
#else
   E3(0x48, 0x8D, 0x15);                    /* lea rdx, [targets] */
   e32(cc, (UINT32)((UINT8 *)jit_targets - (cc->p + 4)));
#endif
   E3(0x3B, 0x04, 0x4A);                    /* cmp eax, [rdx + 2 * rcx] */
   patch(jcc(cc, CC_NE), jit_exit_stub);
   E4(0x8B, 0x4C, 0x4A, 4);                 /* mov ecx, [rdx + 2 * rcx + 4] */
   ADDP(RCX, RDX);
   E2(0xFF, 0xE1);                          /* jmp rcx */
}

/* XER gets the carry */
static void sync_xer(cc_t *cc)
{
   if (!cc->ca_dirty)
      return;
   cc->ca_dirty = false;
   LD8(RAX, OFS(xer_ca));
   SHI(S_SHL, RAX, 29);
   opmi(cc, I_AND, OFS(xer), ~0x20000000u);
   E8(0x09);            /* or [xer], eax */
   mem(cc, RAX, OFS(xer));
}

/* Leaves if a function that was called asks for it or has halted the CPU.
 * Cold code then jumps to @resume, other code goes on. */
static void check_exit(cc_t *cc, const UINT8 *resume)
{
   E2(0x66, 0x83);      /* cmp word [fatalError], 0 */
   mem(cc, I_CMP, -BIAS);
   E8(0);
   if (resume)
   {
      patch(jcc(cc, CC_E), resume);
      leave(cc);
   }
   else
   {
      UINT8 *exit = jcc(cc, CC_NE);
      SWAP_PLACE();
      patch(exit, cc->p);
      leave(cc);
      SWAP_PLACE();
   }
}

/* Has the interpreter do the instruction. It may halt the CPU or take an
 * exception, and the block ends if it may do more than that. */
static void fallback(cc_t *cc, bool end)
{
   count(cc, false);
   cc->counted = cc->index;
   sync_xer(cc);
   sync_fprf(cc);
   cc->fprf           = -1;
   cc->rounds_nearest = false;
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
   store_icount(cc, 0);
   arg_imm(cc, cc->op);
   call_fn(cc, FN_DISPATCH);
   load_icount(cc, 0);
   forget();
   if (end)
   {
      leave(cc);
      cc->done = true;
   }
   else
      check_exit(cc, NULL);
}

/* CR field @crf from the flags of a comparison, of which edx has XER[SO].
 * Leaves the flags as they are. */
static void set_cr(cc_t *cc, int lt, int gt, unsigned crf)
{
   SETCC(lt, RAX);
   SETCC(gt, RCX);
   MOVZX8(RAX, RAX);
   MOVZX8(RCX, RCX);
   E3(0x8D, 0x04, 0x40);        /* lea eax, [rax + rax*2] */
   E3(0x8D, 0x04, 0x08);        /* lea eax, [rax + rcx] */
   E4(0x8D, 0x44, 0x42, 0x02);  /* lea eax, [rdx + rax*2 + 2] */
   ST8(CR(crf), RAX);
   cc->flags_crf      = (int)crf;
   cc->flags_unsigned = lt == CC_B;
}

/* edx = XER[SO] */
#define LOAD_SO() (LD8(RDX, OFS(xer) + 3), SHI(S_SHR, RDX, 7))

/* CR0 from the result in @reg if the instruction has Rc */
static void set_cr0(cc_t *cc, int reg, bool rc)
{
   if (!rc)
      return;
   LOAD_SO();
   TESTR(reg, reg);
   set_cr(cc, CC_L, CC_G, 0);
}

/* eax = (rA|0) + @imm */
static void ea_imm(cc_t *cc, unsigned ra, UINT32 imm, bool update)
{
   if (ra == 0 && !update)
      MOVI(RAX, imm);
   else
      lea(cc, RAX, get(cc, ra, RAX), imm);
}

/* eax = (rA|0) + rB */
static void ea_reg(cc_t *cc, unsigned ra, unsigned rb, bool update)
{
   copy(cc, RAX, rb);
   if (ra != 0 || update)
      opg(cc, ADD, RAX, ra);
}

/* [r12 + rax] with @reg, after REX_RAM() and the opcode */
#ifdef JIT_X86_32
#define REX_RAM()       ((void)0)
#define REX_RAM_WITH(reg) ((void)0)
#define RAM(reg)        E2(0x04 | ((reg) << 3), 0x06)
#else
#define REX_RAM()       E8(0x41)
#define REX_RAM_WITH(reg) E8(0x41 | ((reg) >> 3) << 2)
#define RAM(reg)        E2(0x04 | ((reg) & 7) << 3, 0x04)
#endif

static const UINT32 ram_mask[] = {
   0xFF800000, 0xFF800001, 0xFF800001, 0xFF800001, 0xFF800003, 0xFF800003, 0xFF800003, 0xFF800007
};

/* What a load does with its value: eax, or xmm0 for M_F64 */
static void load_tail(cc_t *cc, int kind, unsigned rt, bool keep)
{
   switch (kind)
   {
      case M_16S:
         E3(0x0F, 0xBF, 0xC0);              /* movsx eax, ax */
         break;
      case M_16R:
         E4(0x66, 0xC1, 0xC0, 0x08);        /* rol ax, 8 */
         break;
      case M_32R:
         BSWAP(RAX);
         break;
      case M_F32:
         xmm_r(cc, 0x66, X_MOVD, 0, RAX);
         xmm_r(cc, 0xF3, X_CVT, 0, 0);      /* cvtss2sd */
         putf(cc, rt, 0);
         return;
      case M_F64:
         putf(cc, rt, 0);
         return;
   }
   if (keep)
      put(cc, rt, RAX);
}

/* Loads from the address in eax. RAM is read here, the rest by the bus. */
static void load(cc_t *cc, int kind, unsigned rt, bool keep)
{
   static const UINT8 fn[] = {
      FN_READ8, FN_READ16, FN_READ16, FN_READ16, FN_READ32, FN_READ32, FN_READ32, FN_READ64
   };
   UINT8 *slow, *resume;
   const unsigned n = cc->index - cc->counted;

   E8(0xA9);                                /* test eax, ... */
   e32(cc, ram_mask[kind]);
   slow = jcc(cc, CC_NE);
   switch (kind)
   {
      case M_8:
         opi(cc, I_XOR, RAX, 3);
         REX_RAM();                         /* movzx eax, byte [r12 + rax] */
         E2(0x0F, 0xB6);
         RAM(RAX);
         break;
      case M_16:
      case M_16S:
      case M_16R:
         opi(cc, I_XOR, RAX, 2);
         REX_RAM();                         /* movzx eax, word [r12 + rax] */
         E2(0x0F, 0xB7);
         RAM(RAX);
         break;
      case M_F64:
         E8(0xF3);                          /* movq xmm0, [r12 + rax] */
         REX_RAM();
         E2(0x0F, 0x7E);
         RAM(0);
         xmm_r(cc, 0x66, X_SHUFFLE, 0, 0);  /* pshufd: the two halves change places */
         E8(0xE1);
         break;
      default:
         REX_RAM();                         /* mov eax, [r12 + rax] */
         E8(0x8B);
         RAM(RAX);
         break;
   }
   load_tail(cc, kind, rt, keep);
   resume = cc->p;

   SWAP_PLACE();
   patch(slow, cc->p);
   store_icount(cc, n);
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
   args(cc, RAX);
   call_fn(cc, fn[kind]);
   load_icount(cc, n);
   if (kind == M_F64)
   {
#ifdef JIT_X86_32
      ST(FPR(rt), RAX);
      ST(FPR(rt) + 4, RDX);
      xmm_m(cc, X_MOV, 0, rt);
#else
      E4(0x66, 0x48, 0x0F, 0x6E), E8(0xC0); /* movq xmm0, rax */
#endif
   }
   load_tail(cc, kind, rt, keep);
   reload(cc);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* Stores @from, or for M_F64 the register of the instruction, at the address in eax. A store
 * to a line that has blocks in it is for the bus, which has them discarded. */
static void store(cc_t *cc, int kind, int from)
{
   static const UINT8 fn[] = {
      FN_WRITE8, FN_WRITE16, FN_WRITE16, FN_WRITE16, FN_WRITE32, FN_WRITE32, FN_WRITE32, FN_WRITE64
   };
   UINT8 *slow, *slow2, *resume;
   const unsigned n  = cc->index - cc->counted;
   const unsigned rt = (cc->op >> 21) & 31;

   E8(0xA9);                                /* test eax, ... */
   e32(cc, ram_mask[kind]);
   slow = jcc(cc, CC_NE);
   MOVR(RCX, RAX);
   SHI(S_SHR, RCX, JIT_LINE_SHIFT);
   E3(0x80, 0xBC, 0x0B);                    /* cmp byte [rbx + rcx + lines], 0 */
   e32(cc, (UINT32)OFS(jit_code_lines));
   E8(0);
   slow2 = jcc(cc, CC_NE);
   switch (kind)
   {
      case M_8:
         opi(cc, I_XOR, RAX, 3);
         REX_RAM_WITH(from);                /* mov [r12 + rax], dl */
         E8(0x88);
         RAM(from);
         break;
      case M_16:
         opi(cc, I_XOR, RAX, 2);
         E8(0x66);                          /* mov [r12 + rax], dx */
         REX_RAM_WITH(from);
         E8(0x89);
         RAM(from);
         break;
      case M_F64:
         xmm_r(cc, 0x66, X_SHUFFLE, 0, getf(cc, rt));
         E8(0xE1);
         E8(0x66);                          /* movq [r12 + rax], xmm0 */
         REX_RAM();
         E2(0x0F, 0xD6);
         RAM(0);
         break;
      default:
         REX_RAM_WITH(from);                /* mov [r12 + rax], edx */
         E8(0x89);
         RAM(from);
         break;
   }
   resume = cc->p;

   SWAP_PLACE();
   patch(slow, cc->p);
   patch(slow2, cc->p);
   store_icount(cc, n);
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
#if defined(JIT_X86_32)
   args(cc, RAX);
   if (kind == M_F64)
   {
      LD(RDX, FPR(rt));
      LD(RCX, FPR(rt) + 4);
      E4(0x89, 0x54, 0x24, 0x04);           /* mov [esp + 4], edx */
      E4(0x89, 0x4C, 0x24, 0x08);           /* mov [esp + 8], ecx */
   }
   else
      E4(0x89, 0x44 | from << 3, 0x24, 0x04);       /* mov [esp + 4], from */
#else
   if (kind == M_F64)
   {
      E8(0x48);                             /* mov rdx or rsi, [fpr] */
      LD(ARG2, FPR(rt));
   }
   else if (from != ARG2)
      MOVR(ARG2, from);
   MOVR(ARG1, RAX);
#endif
   call_fn(cc, fn[kind]);
   load_icount(cc, n);
   reload(cc);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* A load or store with the address in eax: rA gets it first if the
 * instruction updates. A load's value then only counts if rT is not rA. */
static void access(cc_t *cc, int kind, bool is_store, bool update)
{
   const unsigned rt = (cc->op >> 21) & 31;
   const unsigned ra = (cc->op >> 16) & 31;
   int from          = RDX;

   if (is_store)
   {
      switch (kind)
      {
         case M_F32:
            xmm_r(cc, 0, X_MOVAPS, 0, getf(cc, rt));
            xmm_r(cc, 0xF2, X_CVT, 0, 0);   /* cvtsd2ss */
            xmm_r(cc, 0x66, X_MOVD_FROM, 0, RDX);
            kind = M_32;
            break;
         case M_F64:
            break;
         case M_16R:
            copy(cc, RDX, rt);
            E4(0x66, 0xC1, 0xC2, 0x08);     /* rol dx, 8 */
            kind = M_16;
            break;
         case M_32R:
            copy(cc, RDX, rt);
            BSWAP(RDX);
            kind = M_32;
            break;
         default:
            from = get(cc, rt, RDX);
            if (from != RDX && update && rt == ra)
            {
               MOVR(RDX, from);
               from = RDX;
            }
            break;
      }
      if (update)
         put(cc, ra, RAX);
      store(cc, kind, from);
   }
   else
   {
      if (update)
         put(cc, ra, RAX);
      load(cc, kind, rt, !update || rt != ra || kind >= M_F32);
   }
}

/* lmw and stmw from the address in eax: all of it in RAM is copied here, the registers are
 * in memory after all. What else there is the interpreter does. */
static void multiple(cc_t *cc, unsigned rt, bool is_store)
{
   const unsigned last = 4 * (31 - rt);
   UINT8 *slow[5], *resume;
   unsigned i, num_slow = 0;
   const unsigned n = cc->index - cc->counted;

   E8(0xA9);                                /* test eax, ... */
   e32(cc, ram_mask[M_32]);
   slow[num_slow++] = jcc(cc, CC_NE);
   opi(cc, I_CMP, RAX, 0x7FFFFCu - last);
   slow[num_slow++] = jcc(cc, CC_A);
   if (is_store)
   {
      /* It is in up to three lines, none of which may have blocks in it */
      for (i = 0;; i = last - i > 64 ? i + 64 : last)
      {
         MOVR(RCX, RAX);
         if (i)
            opi(cc, I_ADD, RCX, i);
         SHI(S_SHR, RCX, JIT_LINE_SHIFT);
         E3(0x80, 0xBC, 0x0B);              /* cmp byte [rbx + rcx + lines], 0 */
         e32(cc, (UINT32)OFS(jit_code_lines));
         E8(0);
         slow[num_slow++] = jcc(cc, CC_NE);
         if (i == last)
            break;
      }
   }
   if (!is_store)
      for (i = rt; i < 32; i++)
         drop(i);
   for (i = 0; i <= last; )
   {
      const unsigned size = last + 4 - i >= 16 ? 16 : last + 4 - i >= 8 ? 8 : 4;
      unsigned k;

      /* movups, movsd or movss, from one and to the other */
      for (k = 0; k < 2; k++)
      {
         if (size != 16)
            E8(size == 8 ? 0xF2 : 0xF3);
         if ((k == 1) == is_store)
         {
            REX_RAM();
            E2(0x0F, 0x10 | k);
#ifdef JIT_X86_32
            E3(0x44, 0x06, i);              /* [esi + eax + i] */
#else
            E3(0x44, 0x04, i);              /* [r12 + rax + i] */
#endif
         }
         else
         {
            E2(0x0F, 0x10 | k);
            mem(cc, 0, GPR(rt) + (int)i);
         }
      }
      i += size;
   }
   resume = cc->p;

   SWAP_PLACE();
   for (i = 0; i < num_slow; i++)
      patch(slow[i], cc->p);
   store_icount(cc, n);
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
   arg_imm(cc, cc->op);
   call_fn(cc, FN_DISPATCH);
   load_icount(cc, n);
   reload(cc);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* Sets the host's carry to XER[CA] */
#define LOAD_CA() (LD8(RCX, OFS(xer_ca)), opi(cc, I_ADD, RCX, 0xFFFFFFFFu))
#define STORE_CA(cond) (SETCCM(cond, OFS(xer_ca)), cc->ca_dirty = true)

/*
 * Instructions. False if the interpreter is to do it.
 */

static bool translate_31(cc_t *cc)
{
   const UINT32 op   = cc->op;
   const unsigned rt = (op >> 21) & 31;     /* or rS */
   const unsigned ra = (op >> 16) & 31;
   const unsigned rb = (op >> 11) & 31;
   const bool rc     = op & 1;
   UINT8 *skip, *skip2;
   unsigned i;

   switch ((op >> 1) & 0x3FF)
   {
      case 0:           /* cmp */
      case 32:          /* cmpl */
         LOAD_SO();
         opg(cc, CMP, get(cc, ra, RAX), rb);
         if (op & 0x40)
            set_cr(cc, CC_B, CC_A, (op >> 23) & 7);
         else
            set_cr(cc, CC_L, CC_G, (op >> 23) & 7);
         return true;

      case 266:         /* add */
         copy(cc, RAX, ra);
         opg(cc, ADD, RAX, rb);
         break;
      case 10:          /* addc */
         copy(cc, RAX, ra);
         opg(cc, ADD, RAX, rb);
         STORE_CA(CC_B);
         break;
      case 138:         /* adde */
         LOAD_CA();
         copy(cc, RAX, ra);
         opg(cc, ADC, RAX, rb);
         STORE_CA(CC_B);
         break;
      case 202:         /* addze */
      case 234:         /* addme */
         LOAD_CA();
         copy(cc, RAX, ra);
         opi(cc, I_ADC, RAX, op & 0x40 ? 0xFFFFFFFFu : 0);
         STORE_CA(CC_B);
         break;
      case 40:          /* subf */
         copy(cc, RAX, rb);
         opg(cc, SUB, RAX, ra);
         break;
      case 8:           /* subfc */
         copy(cc, RAX, rb);
         opg(cc, SUB, RAX, ra);
         STORE_CA(CC_AE);
         break;
      case 136:         /* subfe */
         LOAD_CA();
         copy(cc, RAX, ra);
         NOT(RAX);
         opg(cc, ADC, RAX, rb);
         STORE_CA(CC_B);
         break;
      case 200:         /* subfze */
      case 232:         /* subfme */
         LOAD_CA();
         copy(cc, RAX, ra);
         NOT(RAX);
         opi(cc, I_ADC, RAX, op & 0x40 ? 0xFFFFFFFFu : 0);
         STORE_CA(CC_B);
         break;
      case 104:         /* neg */
         copy(cc, RAX, ra);
         NEG(RAX);
         break;
      case 235:         /* mullw */
         copy(cc, RAX, ra);
         copy(cc, RCX, rb);
         E3(0x0F, 0xAF, 0xC1);              /* imul eax, ecx */
         break;
      case 75:          /* mulhw */
      case 11:          /* mulhwu */
         copy(cc, RAX, ra);
         copy(cc, RCX, rb);
         E2(0xF7, op & 0x80 ? 0xE9 : 0xE1); /* imul or mul ecx */
         MOVR(RAX, RDX);
         break;
      case 491:         /* divw */
      {
         UINT8 *divide, *divide2, *done, *done2;

         copy(cc, RAX, ra);
         copy(cc, RCX, rb);
         TESTR(RCX, RCX);
         divide = jcc8(cc, CC_NE);
         SHI(S_SAR, RAX, 31);               /* by 0: 0, or -1 for less than 0 */
         done = jmp8(cc);
         PATCH8(divide);
         opi(cc, I_CMP, RCX, 0xFFFFFFFFu);
         divide = jcc8(cc, CC_NE);
         opi(cc, I_CMP, RAX, 0x80000000u);
         divide2 = jcc8(cc, CC_NE);
         MOVI(RAX, 0xFFFFFFFFu);            /* too large */
         done2 = jmp8(cc);
         PATCH8(divide);
         PATCH8(divide2);
         E8(0x99);                          /* cdq */
         E2(0xF7, 0xF9);                    /* idiv ecx */
         PATCH8(done);
         PATCH8(done2);
         break;
      }
      case 459:         /* divwu */
         copy(cc, RAX, ra);
         copy(cc, RCX, rb);
         OPR(XOR, RDX, RDX);
         TESTR(RCX, RCX);
         skip = jcc8(cc, CC_NE);
         OPR(XOR, RAX, RAX);
         skip2 = jmp8(cc);
         PATCH8(skip);
         E2(0xF7, 0xF1);                    /* div ecx */
         PATCH8(skip2);
         break;

      /* These have rS where the others have rT, and put the result in rA */
      case 28:          /* and */
         copy(cc, RAX, rt);
         opg(cc, AND, RAX, rb);
         goto logical;
      case 60:          /* andc */
         copy(cc, RAX, rb);
         NOT(RAX);
         opg(cc, AND, RAX, rt);
         goto logical;
      case 444:         /* or */
         if (rt == rb && !rc)               /* mr */
         {
            put(cc, ra, get(cc, rt, RAX));
            return true;
         }
         copy(cc, RAX, rt);
         if (rt != rb)
            opg(cc, OR, RAX, rb);
         goto logical;
      case 412:         /* orc */
         copy(cc, RAX, rb);
         NOT(RAX);
         opg(cc, OR, RAX, rt);
         goto logical;
      case 316:         /* xor */
         copy(cc, RAX, rt);
         opg(cc, XOR, RAX, rb);
         goto logical;
      case 124:         /* nor */
         copy(cc, RAX, rt);
         if (rt != rb)
            opg(cc, OR, RAX, rb);
         NOT(RAX);
         goto logical;
      case 476:         /* nand */
         copy(cc, RAX, rt);
         opg(cc, AND, RAX, rb);
         NOT(RAX);
         goto logical;
      case 284:         /* eqv */
         copy(cc, RAX, rt);
         opg(cc, XOR, RAX, rb);
         NOT(RAX);
         goto logical;
      case 24:          /* slw */
      case 536:         /* srw */
         copy(cc, RCX, rb);
         copy(cc, RAX, rt);
         OPR(XOR, RDX, RDX);
         SHCL(op & 0x400 ? S_SHR : S_SHL, RAX);
         E3(0xF6, 0xC1, 0x20);              /* test cl, 32 */
         CMOV(CC_NE, RAX, RDX);
         goto logical;
      case 824:         /* srawi */
      {
         const unsigned sh = rb;
         copy(cc, RAX, rt);
         if (sh)
         {
            MOVR(RCX, RAX);
            SHI(S_SAR, RCX, 31);
            OPR(AND, RCX, RAX);
            E2(0xF7, 0xC1);                 /* test ecx, the bits that go */
            e32(cc, (1u << sh) - 1);
            STORE_CA(CC_NE);
            SHI(S_SAR, RAX, sh);
         }
         else
         {
            E8(0xC6);                       /* mov byte [xer_ca], 0 */
            mem(cc, 0, OFS(xer_ca));
            E8(0);
            cc->ca_dirty = true;
         }
         goto logical;
      }
      case 26:          /* cntlzw */
         copy(cc, RAX, rt);
         E3(0x0F, 0xBD, 0xC8);              /* bsr ecx, eax */
         MOVI(RAX, 63);
         CMOV(CC_E, RCX, RAX);
         opi(cc, I_XOR, RCX, 31);
         MOVR(RAX, RCX);
         goto logical;
      case 954:         /* extsb */
         copy(cc, RAX, rt);
         E3(0x0F, 0xBE, 0xC0);              /* movsx eax, al */
         goto logical;
      case 922:         /* extsh */
         copy(cc, RAX, rt);
         E3(0x0F, 0xBF, 0xC0);              /* movsx eax, ax */
         goto logical;

      case 339:         /* mfspr */
      case 467:         /* mtspr */
      {
         const unsigned spr = ra | (rb << 5);
         if (spr != 8 && spr != 9)
         {
            /* Setting others may change what comes next */
            if (op & 0x100)
               fallback(cc, true);
            else
               return false;
            return true;
         }
         if (op & 0x100)
         {
            copy(cc, RAX, rt);
            ST(spr == 8 ? OFS(lr) : OFS(ctr), RAX);
         }
         else
         {
            LD(RAX, spr == 8 ? OFS(lr) : OFS(ctr));
            put(cc, rt, RAX);
         }
         return true;
      }
      case 19:          /* mfcr */
         LD8(RAX, CR(0));
         for (i = 1; i < 8; i++)
         {
            SHI(S_SHL, RAX, 4);
            OPM(0x0A, RAX, CR(i));          /* or al, [cr] */
         }
         put(cc, rt, RAX);
         return true;
      case 144:         /* mtcrf */
         copy(cc, RAX, rt);
         for (i = 0; i < 8; i++)
         {
            if (!(op >> (19 - i) & 1))
               continue;
            MOVR(RCX, RAX);
            if (i < 7)
               SHI(S_SHR, RCX, 28 - 4 * i);
            opi(cc, I_AND, RCX, 15);
            ST8(CR(i), RCX);
         }
         return true;
      case 83:          /* mfmsr */
         LD(RAX, OFS(msr));
         put(cc, rt, RAX);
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
      case 983:  ea_reg(cc, ra, rb, false); LD(RDX, FPR(rt)); store(cc, M_32, RDX); return true;  /* stfiwx */
      case 918:  ea_reg(cc, ra, rb, false); access(cc, M_16R, true, false);  return true;  /* sthbrx */

      default:
         return false;
   }

   /* The arithmetic ones, without overflow: with it they are the interpreter's */
   put(cc, rt, RAX);
   set_cr0(cc, RAX, rc);
   return true;

logical:
   put(cc, ra, RAX);
   set_cr0(cc, RAX, rc);
   return true;
}

/* A bit of CR, in bit 0 of @reg */
static void load_cr_bit(cc_t *cc, int reg, unsigned bit)
{
   LD8(reg, CR(bit >> 2));
   if ((bit & 3) != 3)
      SHI(S_SHR, reg, 3 - (bit & 3));
}

/* The condition of a branch. Gives the jump that is made if the branch is
 * taken, or NULL if it always is. */
static UINT8 *branch_taken(cc_t *cc, int flags_crf, bool flags_unsigned)
{
   static const UINT8 conds[2][3] = { { CC_L, CC_G, CC_E }, { CC_B, CC_A, CC_E } };
   const unsigned bo = (cc->op >> 21) & 31;
   const unsigned bi = (cc->op >> 16) & 31;
   UINT8 *taken      = NULL;
   UINT8 *not_taken  = NULL;

   if (!(bo & 4))
   {
      opmi(cc, I_SUB, OFS(ctr), 1);
      if (bo & 16)
         return jcc(cc, bo & 2 ? CC_E : CC_NE);
      not_taken = jcc8(cc, bo & 2 ? CC_NE : CC_E);
   }
   if (!(bo & 16))
   {
      /* The comparison before it may have left its flags */
      if (flags_crf == (int)(bi >> 2) && (bi & 3) != 3 && (bo & 4))
         taken = jcc(cc, conds[flags_unsigned][bi & 3] ^ (bo & 8 ? 0 : 1));
      else
      {
         E8(0xF6);                          /* test byte [cr], bit */
         mem(cc, 0, CR(bi >> 2));
         E8(8 >> (bi & 3));
         taken = jcc(cc, bo & 8 ? CC_NE : CC_E);
      }
   }
   if (not_taken)
      PATCH8(not_taken);
   return taken;
}

static bool translate_19(cc_t *cc, int flags_crf, bool flags_unsigned)
{
   const UINT32 op    = cc->op;
   const unsigned bo  = (op >> 21) & 31;
   const unsigned bi  = (op >> 16) & 31;
   const unsigned xo  = (op >> 1) & 0x3FF;
   const unsigned pos = 3 - (bo & 3);
   UINT8 *taken;

   switch (xo)
   {
      case 0:           /* mcrf */
         LD8(RAX, CR((op >> 18) & 7));
         ST8(CR((op >> 23) & 7), RAX);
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
         load_cr_bit(cc, RAX, bi);
         load_cr_bit(cc, RCX, (op >> 11) & 31);
         if (xo == 129 || xo == 417)
            NOT(RCX);
         OPR(xo == 193 || xo == 289 ? XOR : xo == 257 || xo == 225 || xo == 129 ? AND : OR, RAX, RCX);
         if (xo == 33 || xo == 225 || xo == 289)
            NOT(RAX);
         opi(cc, I_AND, RAX, 1);
         if (pos)
            SHI(S_SHL, RAX, pos);
         LD8(RCX, CR(bo >> 2));
         opi(cc, I_AND, RCX, ~(1u << pos));
         OPR(OR, RAX, RCX);
         ST8(CR(bo >> 2), RAX);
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
            patch(taken, cc->p);
         }
         sync_fprf(cc);
         LD(RAX, xo == 16 ? OFS(lr) : OFS(ctr));
         opi(cc, I_AND, RAX, ~3u);
         ST(OFS(npc), RAX);
         if (op & 1)
            STI(OFS(lr), cc->pc + 4);
         STI(OFS(pc), cc->pc);
         branch_indirect(cc);
         if (taken)
         {
            SWAP_PLACE();
            if (op & 1)
               STI(OFS(lr), cc->pc + 4);
         }
         else
            cc->done = true;
         return true;

      default:
         return false;
   }
}


/* xmm1 has only the sign bit */
static void sign_bit(cc_t *cc)
{
   xmm_r(cc, 0x66, 0x76, 1, 1);             /* pcmpeqd xmm1, xmm1 */
   E4(0x66, 0x0F, 0x73, 0xF1), E8(63);      /* psllq xmm1, 63 */
}

/* Floating point: the arithmetic, when nothing is a NaN and rounding is to nearest. What
 * else there is the interpreter does, which for these instructions needs nothing brought up
 * to date and stops nothing. False for what is not compiled at all. */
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
   int code, fa, fb, fc;

   if (op & 1)          /* CR1 too */
      return false;

   if (!single)
   {
      switch (xo)
      {
         case 72:       /* fmr */
            putf(cc, t, getf(cc, b));
            return true;
         case 40:       /* fneg */
         case 136:      /* fnabs */
         case 264:      /* fabs */
            fb = getf(cc, b);
            sign_bit(cc);
            xmm_r(cc, 0, xo == 40 ? X_XOR : xo == 136 ? X_OR : X_ANDN, 1, fb);
            putf(cc, t, 1);
            return true;
         case 0:        /* fcmpu */
         case 32:       /* fcmpo */
            fa = getf(cc, a);
            fb = getf(cc, b);
            xmm_r(cc, 0x66, X_UCOMI, fa, fb);
            cold[num_cold++] = jcc(cc, CC_P);
            MOVI(RAX, 2);
            MOVI(RCX, 8);
            CMOV(CC_B, RAX, RCX);
            MOVI(RCX, 4);
            CMOV(CC_A, RAX, RCX);
            ST8(OFS(cr) + (int)(t >> 2), RAX);
            SHI(S_SHL, RAX, 12);
            LD(RCX, OFS(fpscr));
            opi(cc, I_AND, RCX, ~0x0001F000u);
            OPR(OR, RCX, RAX);
            ST(OFS(fpscr), RCX);
            E8(0xC6);                       /* mov byte [fprf_pending], 0 */
            mem(cc, 0, OFS(fprf_pending));
            E8(0);
            cc->fprf = -1;
            goto finish;
         case 12:       /* frsp, which rounds to nearest whatever FPSCR says */
            fb = getf(cc, b);
            xmm_r(cc, 0x66, X_UCOMI, fb, fb);
            cold[num_cold++] = jcc(cc, CC_P);
            xmm_r(cc, 0, X_MOVAPS, 0, fb);
            xmm_r(cc, 0xF2, X_CVT, 0, 0);   /* cvtsd2ss */
            xmm_r(cc, 0xF3, X_CVT, 0, 0);   /* cvtss2sd */
            putf(cc, t, 0);
            cc->fprf = (int)t;
            goto finish;
         case 15:       /* fctiwz */
            xmm_r(cc, 0xF2, X_CVTT, RAX, getf(cc, b));
            opi(cc, I_CMP, RAX, 0x80000000u);     /* this, or too large, or a NaN */
            cold[num_cold++] = jcc(cc, CC_E);
            xmm_r(cc, 0x66, X_MOVD, 0, RAX);
            putf(cc, t, 0);
            goto finish;
         default:
            break;
      }
      if ((xo & 31) == 23)                   /* fsel */
      {
         fa = getf(cc, a);
         fb = getf(cc, b);
         fc = getf(cc, c);
         xmm_r(cc, 0, X_XOR, 0, 0);
         xmm_r(cc, 0xF2, X_CMP, 0, fa);      /* cmplesd: all bits if 0 <= frA, none if less or a NaN */
         E8(2);
         xmm_r(cc, 0, X_MOVAPS, 1, 0);
         xmm_r(cc, 0, X_AND, 0, fc);
         xmm_r(cc, 0, X_ANDN, 1, fb);
         xmm_r(cc, 0, X_OR, 0, 1);
         putf(cc, t, 0);
         return true;
      }
   }

#ifndef JIT_SSE2_MATH
   return false;
#endif
   switch (xo & 31)
   {
      case 14:          /* fctiw */
         if (single || xo != 14)
            return false;
         code = X_CVTI;
         break;
      case 18: code = X_DIV; break;
      case 20: code = X_SUB; break;
      case 21: code = X_ADD; break;
      case 24:          /* fres: 1 / frB */
      case 26:          /* frsqrte: 1 / sqrt(frB) */
         if (xo != (single ? 24 : 26))
            return false;
         code = X_DIV;
         break;
      case 25: code = X_MUL; break;
#ifndef __FMA__         /* with it the interpreter's may be fused */
      case 28:
      case 30: code = X_SUB; break;
      case 29:
      case 31: code = X_ADD; break;
#endif
      default: return false;
   }
   if ((xo & 31) < 24 && xo >= 32)
      return false;

   /* Only an instruction that is the interpreter's changes how to round. If it is another
    * way, the block is left after this one: the others do not ask any more. */
   if (!cc->rounds_nearest)
   {
      E8(0xF6);                             /* test byte [fpscr], 3 */
      mem(cc, 0, OFS(fpscr));
      E8(3);
      rounds = jcc(cc, CC_NE);
      cc->rounds_nearest = true;
   }
   if (code == X_CVTI)
   {
      xmm_r(cc, 0xF2, X_CVTI, RAX, getf(cc, b));
      opi(cc, I_CMP, RAX, 0x80000000u);     /* this, or too large, or a NaN */
      cold[num_cold++] = jcc(cc, CC_E);
      xmm_r(cc, 0x66, X_MOVD, 0, RAX);
      putf(cc, t, 0);
      goto finish;
   }
   if (xo == 24 || xo == 26)
   {
      fb = getf(cc, b);
      if (xo == 26)
      {
         xmm_r(cc, 0, X_MOVAPS, 1, fb);
         xmm_r(cc, 0xF2, X_SQRT, 1, 1);
         fb = 1;
      }
      MOVI(RAX, 0x3FF00000);                /* 1.0 */
      xmm_r(cc, 0x66, X_MOVD, 0, RAX);
      E4(0x66, 0x0F, 0x73, 0xF0), E8(32);   /* psllq xmm0, 32 */
      xmm_r(cc, 0xF2, code, 0, fb);
   }
   else
   {
      fa = getf(cc, a);
      fb = (xo & 31) == 25 ? 0 : getf(cc, b);
      if ((xo & 31) >= 25)
      {
         fc = getf(cc, c);
         xmm_r(cc, 0, X_MOVAPS, 0, fa);
         xmm_r(cc, 0xF2, X_MUL, 0, fc);
      }
      if ((xo & 31) != 25)
      {
         if ((xo & 31) < 25)
            xmm_r(cc, 0, X_MOVAPS, 0, fa);
         xmm_r(cc, 0xF2, code, 0, fb);
      }
   }
   /* If there is a NaN in it, or made by it, this is one. Which and with what sign is up to the
    * compiler or the library. */
   xmm_r(cc, 0x66, X_UCOMI, 0, 0);
   cold[num_cold++] = jcc(cc, CC_P);
   if (single)
   {
      xmm_r(cc, 0xF2, X_CVT, 0, 0);         /* cvtsd2ss */
      xmm_r(cc, 0xF3, X_CVT, 0, 0);         /* cvtss2sd */
   }
   if ((xo & 31) >= 30)
   {
      sign_bit(cc);
      xmm_r(cc, 0, X_XOR, 0, 1);
   }
   putf(cc, t, 0);
   cc->fprf = (int)t;

finish:
   resume = cc->p;
   SWAP_PLACE();
   for (i = 0; i < num_cold; i++)
      patch(cold[i], cc->p);
   if (num_cold)
   {
      arg_imm(cc, op);
      call_fn(cc, FN_DISPATCH);
      reload(cc);
      patch(jmp(cc), resume);
   }
   if (rounds)
   {
      patch(rounds, cc->p);
      arg_imm(cc, op);
      call_fn(cc, FN_DISPATCH);
      STI(OFS(pc), cc->pc);
      STI(OFS(npc), cc->pc + 4);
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
      STI(OFS(lr), cc->pc + 4);
   taken = branch_taken(cc, flags_crf, flags_unsigned);
   if (!taken)
   {
      jit_host_branch(cc, target);
      cc->done = true;
      return;
   }
   SWAP_PLACE();
   patch(taken, cc->p);
   jit_host_branch(cc, target);
   SWAP_PLACE();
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
         opg(cc, 0x69, RAX, ra);            /* imul eax, rA, imm */
         e32(cc, simm);
         put(cc, rt, RAX);
         break;
      case 8:           /* subfic */
         MOVI(RAX, simm);
         opg(cc, SUB, RAX, ra);
         put(cc, rt, RAX);
         STORE_CA(CC_AE);
         break;
      case 10:          /* cmpli */
      case 11:          /* cmpi */
         LOAD_SO();
         if (gpr_at[ra] || wanted(cc, ra))
            opi(cc, I_CMP, get(cc, ra, RAX), op & 0x04000000 ? simm : uimm);
         else
            opmi(cc, I_CMP, GPR(ra), op & 0x04000000 ? simm : uimm);
         if (op & 0x04000000)
            set_cr(cc, CC_L, CC_G, (op >> 23) & 7);
         else
            set_cr(cc, CC_B, CC_A, (op >> 23) & 7);
         break;
      case 12:          /* addic */
      case 13:          /* addic. */
         copy(cc, RAX, ra);
         E8(0x05);                          /* add eax, imm: with a carry even for 0 */
         e32(cc, simm);
         put(cc, rt, RAX);
         STORE_CA(CC_B);
         set_cr0(cc, RAX, op & 0x04000000);
         break;
      case 14:          /* addi */
      case 15:          /* addis */
      {
         const UINT32 imm = op & 0x04000000 ? uimm << 16 : simm;
         if (ra == 0)
         {
            STI(GPR(rt), imm);
            if (wanted(cc, rt))
               MOVI(find_gpr(rt), imm);
            else
               drop(rt);
         }
         else if (rt == ra && !gpr_at[ra] && !wanted(cc, ra))
            opmi(cc, I_ADD, GPR(ra), imm);
         else
         {
            const int from = get(cc, ra, RAX);
            const int to   = wanted(cc, rt) ? find_gpr(rt) : RAX;

            lea(cc, to, from, imm);
            ST(GPR(rt), to);
            if (to == RAX)
               drop(rt);
         }
         break;
      }
      case 16:
         translate_bc(cc, flags_crf, flags_unsigned);
         break;
      case 18:          /* b */
         if (op & 1)
            STI(OFS(lr), cc->pc + 4);
         jit_host_branch(cc, (op & 2 ? 0 : cc->pc) + (((op & 0x03FFFFFC) ^ 0x02000000) - 0x02000000));
         cc->done = true;
         break;
      case 19:
         native = translate_19(cc, flags_crf, flags_unsigned);
         break;
      case 20:          /* rlwimi */
      case 21:          /* rlwinm */
      case 23:          /* rlwnm */
      {
         const UINT32 mask = jit_rotate_mask((op >> 6) & 31, (op >> 1) & 31);
         const unsigned sh = (op >> 11) & 31;

         if ((op >> 26) == 23)
            copy(cc, RCX, sh);
         copy(cc, RAX, rt);
         if ((op >> 26) == 23)
            SHCL(S_ROL, RAX);
         else if (sh)
            SHI(S_ROL, RAX, sh);
         if (mask != 0xFFFFFFFFu)
            opi(cc, I_AND, RAX, mask);
         if ((op >> 26) == 20)
         {
            copy(cc, RCX, ra);
            opi(cc, I_AND, RCX, ~mask);
            OPR(OR, RAX, RCX);
         }
         put(cc, ra, RAX);
         set_cr0(cc, RAX, op & 1);
         break;
      }
      case 24:          /* ori */
      case 25:          /* oris */
      case 26:          /* xori */
      case 27:          /* xoris */
      case 28:          /* andi. */
      case 29:          /* andis. */
      {
         const UINT32 imm = op & 0x04000000 ? uimm << 16 : uimm;
         const int kind   = (op >> 26) >= 28 ? I_AND : (op >> 26) >= 26 ? I_XOR : I_OR;

         if (kind != I_AND && imm == 0 && rt == ra)
            break;                          /* nop */
         copy(cc, RAX, rt);
         if (kind == I_AND || imm)
            opi(cc, kind, RAX, imm);
         put(cc, ra, RAX);
         set_cr0(cc, RAX, kind == I_AND);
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

      case 17:          /* sc */
         fallback(cc, true);
         break;
      case 59:          /* floating point */
      case 63:
         native = translate_fp(cc);
         break;
      case 49:  ea_imm(cc, ra, simm, true);  access(cc, M_F32, false, true);  break;  /* lfsu */
      case 51:  ea_imm(cc, ra, simm, true);  access(cc, M_F64, false, true);  break;  /* lfdu */
      case 53:  ea_imm(cc, ra, simm, true);  access(cc, M_F32, true, true);   break;  /* stfsu */
      case 55:  ea_imm(cc, ra, simm, true);  access(cc, M_F64, true, true);   break;  /* stfdu */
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

   forget();
   E3(0x83, 0xC0 | I_CMP << 3 | LEFT, 0);   /* cmp ebp, the number of instructions */
   cc->guard = cc->p - 1;
   exit = jcc(cc, CC_L);
   SWAP_PLACE();
   patch(exit, cc->p);
   STI(OFS(npc), start);
   JMP_TO(jit_exit_stub);
   SWAP_PLACE();
}

void jit_host_end(cc_t *cc, unsigned length)
{
   *cc->guard = (UINT8)length;              /* up to MAX_INSTS */
}

void jit_host_publish(UINT8 *start, UINT8 *end)
{
   /* x86 sees what is written */
   (void)start;
   (void)end;
}

void jit_host_enter(PPC_REGS *ppc, const UINT8 *code)
{
   enter(ppc, code);
}

bool jit_host_supported(void)
{
#ifdef JIT_X86_32
   return (cpu_features_get() & RETRO_SIMD_SSE2) != 0;
#else
   return true;
#endif
}

/* The way in: the arguments are the registers of the PowerPC and the code to go to */
static const UINT8 enter_code[] =
{
#if defined(JIT_X86_32)
   0x53,                                     /* push ebx */
   0x56,                                     /* push esi */
   0x55,                                     /* push ebp */
   0x83, 0xEC, 0x10,                         /* sub esp, 16 */
   0x8B, 0x44, 0x24, 0x20,                   /* mov eax, [esp + 32] */
   0x8D, 0x98, BIAS, 0, 0, 0,                /* lea ebx, [eax + BIAS] */
   0x8B, 0xB0                                /* mov esi, [eax + ram_ptr] */
#else
   0x53,                                     /* push rbx */
   0x55,                                     /* push rbp */
#ifdef JIT_WIN64
   0x56,                                     /* push rsi */
   0x57,                                     /* push rdi */
#endif
   0x41, 0x54,                               /* push r12 */
   0x41, 0x55,                               /* push r13 */
   0x41, 0x56,                               /* push r14 */
   0x41, 0x57,                               /* push r15 */
   0x48, 0x83, 0xEC, 0x28,                   /* sub rsp, 40 */
#ifdef JIT_WIN64
   0x48, 0x8D, 0x99, BIAS, 0, 0, 0,          /* lea rbx, [rcx + BIAS] */
   0x4C, 0x8B, 0xA1                          /* mov r12, [rcx + ram_ptr] */
#else
   0x48, 0x8D, 0x9F, BIAS, 0, 0, 0,          /* lea rbx, [rdi + BIAS] */
   0x4C, 0x8B, 0xA7                          /* mov r12, [rdi + ram_ptr] */
#endif
#endif
};

static const UINT8 enter_jump[] =
{
#if defined(JIT_X86_32)
   0xFF, 0x64, 0x24, 0x24                    /* jmp [esp + 36] */
#elif defined(JIT_WIN64)
   0xFF, 0xE2                                /* jmp rdx */
#else
   0xFF, 0xE6                                /* jmp rsi */
#endif
};

static const UINT8 exit_code[] =
{
#if defined(JIT_X86_32)
   0x83, 0xC4, 0x10,                         /* add esp, 16 */
   0x5D,                                     /* pop ebp */
   0x5E,                                     /* pop esi */
   0x5B,                                     /* pop ebx */
#else
   0x48, 0x83, 0xC4, 0x28,                   /* add rsp, 40 */
   0x41, 0x5F,                               /* pop r15 */
   0x41, 0x5E,                               /* pop r14 */
   0x41, 0x5D,                               /* pop r13 */
   0x41, 0x5C,                               /* pop r12 */
#ifdef JIT_WIN64
   0x5F,                                     /* pop rdi */
   0x5E,                                     /* pop rsi */
#endif
   0x5D,                                     /* pop rbp */
   0x5B,                                     /* pop rbx */
#endif
   0xC3                                      /* ret */
};

#if defined(_WIN32) && !defined(JIT_X86_32)
/*
 * What Windows has to know to get from any place in the buffer to the function that
 * entered it: all of the code has the stack as the way in leaves it. The debugger, crash
 * dumps and exceptions go by this.
 */
typedef struct
{
   RUNTIME_FUNCTION function;
   UINT8 version;
   UINT8 prolog_size;
   UINT8 code_count;
   UINT8 frame;
   UINT8 codes[10][2];                       /* where the instruction ends, what it does */
} unwind_t;

static unwind_t *unwind;

static void add_unwind_info(UINT8 *code, UINT8 *begin, UINT8 *at)
{
   static const UINT8 codes[10][2] =
   {
      { 16, (40 / 8 - 1) << 4 | 2 },         /* sub rsp, 40 */
      { 12, 15 << 4 },                       /* push r15 */
      { 10, 14 << 4 },                       /* push r14 */
      { 8, 13 << 4 },                        /* push r13 */
      { 6, 12 << 4 },                        /* push r12 */
      { 4, 7 << 4 },                         /* push rdi */
      { 3, 6 << 4 },                         /* push rsi */
      { 2, 5 << 4 },                         /* push rbp */
      { 1, 3 << 4 },                         /* push rbx */
      { 0, 0 }
   };

   unwind = (unwind_t *)at;
   unwind->version     = 1;
   unwind->prolog_size = 16;
   unwind->code_count  = 9;
   unwind->frame       = 0;
   memcpy(unwind->codes, codes, sizeof(codes));
   unwind->function.BeginAddress = (DWORD)(begin - code);
   unwind->function.EndAddress   = CODE_SIZE;
   unwind->function.UnwindData   = (DWORD)(&unwind->version - code);
   if (!RtlAddFunctionTable(&unwind->function, 1, (DWORD64)(size_t)code))
      unwind = NULL;
}
#endif

void jit_host_start(UINT8 *code)
{
   const UINT32 ram_ptr = (UINT32)offsetof(PPC_REGS, ram_ptr);
   fn_t *table = (fn_t *)code;
   cc_t here;
   cc_t *cc    = &here;
   UINT8 *p    = code + sizeof(fn_t) * FN_COUNT;

   table[FN_READ8]    = (fn_t)x_read8;
   table[FN_READ16]   = (fn_t)x_read16;
   table[FN_READ32]   = (fn_t)x_read32;
   table[FN_READ64]   = (fn_t)x_read64;
   table[FN_WRITE8]   = (fn_t)x_write8;
   table[FN_WRITE16]  = (fn_t)x_write16;
   table[FN_WRITE32]  = (fn_t)x_write32;
   table[FN_WRITE64]  = (fn_t)x_write64;
   table[FN_DISPATCH] = (fn_t)x_dispatch;

   memcpy(&enter, &p, sizeof(p));
   memcpy(p, enter_code, sizeof(enter_code));
   p += sizeof(enter_code);
   memcpy(p, &ram_ptr, 4);
   cc->p = p + 4;
   load_icount(cc, 0);
   memcpy(cc->p, enter_jump, sizeof(enter_jump));
   cc->p += sizeof(enter_jump);
   jit_exit_stub = cc->p;
   store_icount(cc, 0);
   memcpy(cc->p, exit_code, sizeof(exit_code));
#if defined(_WIN32) && !defined(JIT_X86_32)
   add_unwind_info(code, code + sizeof(fn_t) * FN_COUNT, code + 1024);
#endif
}

void jit_host_stop(void)
{
#if defined(_WIN32) && !defined(JIT_X86_32)
   if (unwind)
      RtlDeleteFunctionTable(&unwind->function);
   unwind = NULL;
#endif
}

#endif  /* PPC_JIT_X86 */
