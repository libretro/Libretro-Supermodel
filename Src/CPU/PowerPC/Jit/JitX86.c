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
 * of RAM, or ebx and esi. rax, rcx and rdx are scratch. The instructions are mostly the
 * same for both: only what has to do with 64-bit numbers, addresses and calls is not.
 *
 * xmm0 and xmm1 are scratch, and from xmm2 on are the floating point registers that the
 * block has had to do with. What is written to one goes to memory at once, so that nothing
 * is lost where a block is left. After a function has been called nothing is in them.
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
static JIT_ABI void x_dispatch(UINT32 opcode)         { ppc_dispatch_opcode(opcode); }
static JIT_ABI void x_fprf(UINT32 n)                  { jit_set_fprf(n); }

/* Registers */
enum { RAX = 0, RCX, RDX, RBX, RSP, RBP, RSI, RDI };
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

#define LD(reg, ofs)          (E8(0x8B), mem(cc, reg, ofs))              /* mov reg, [ofs] */
#define ST(ofs, reg)          (E8(0x89), mem(cc, reg, ofs))              /* mov [ofs], reg */
#define ST8(ofs, reg)         (E8(0x88), mem(cc, reg, ofs))
#define LD8(reg, ofs)         (E2(0x0F, 0xB6), mem(cc, reg, ofs))        /* movzx reg, byte [ofs] */
#define OPM(op, reg, ofs)     (E8(op), mem(cc, reg, ofs))                /* op reg, [ofs] */
#define OPR(op, dst, src)     E2(op, 0xC0 | ((dst) << 3) | (src))        /* op dst, src */
#define MOVR(dst, src)        OPR(0x8B, dst, src)
#define MOVI(reg, imm)        (E8(0xB8 | (reg)), e32(cc, imm))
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
   X_MOV = 0x10, X_STORE = 0x11, X_MOVAPS = 0x28, X_CVTT = 0x2C, X_UCOMI = 0x2E, X_SQRT = 0x51,
   X_AND = 0x54, X_ANDN = 0x55, X_OR = 0x56, X_XOR = 0x57, X_ADD = 0x58, X_MUL = 0x59, X_CVT = 0x5A,
   X_SUB = 0x5C, X_DIV = 0x5E, X_MOVD = 0x6E, X_SHUFFLE = 0x70, X_MOVD_FROM = 0x7E, X_CMP = 0xC2
};

static UINT8 xmm_of[32];                     /* ours that has it, or 0 */
static UINT8 fpr_in[NUM_XMMS];               /* which of the PowerPC's, from 1, or 0 */
static UINT32 xmm_used[NUM_XMMS];            /* when it was last */
static UINT32 xmm_uses;

static void forget(void)
{
   memset(xmm_of, 0, sizeof(xmm_of));
   memset(fpr_in, 0, sizeof(fpr_in));
   memset(xmm_used, 0, sizeof(xmm_used));
}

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

/* In code that called a function: what the rest of the block takes to be there */
static void reload(cc_t *cc)
{
   int i;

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
      opmi(cc, I_SUB, OFS(icount), n);
}

/* FPSCR[FPRF] as the interpreter would have it here, if it is not. The block goes on with
 * its registers if @go_on. */
static void sync_fprf(cc_t *cc, bool go_on)
{
   UINT8 *other, *done;

   if (cc->fprf < 0)
      return;
   /* A normalized number is 0x4000 shifted by its sign; the function does all others */
   LD(RAX, FPR(cc->fprf) + 4);
   MOVR(RCX, RAX);
   SHI(S_SHR, RCX, 20);
   E2(0xFF, 0xC9);                          /* dec ecx */
   opi(cc, I_AND, RCX, 0x7ff);
   opi(cc, I_CMP, RCX, 0x7fe);
   other = jcc8(cc, CC_AE);
   SHI(S_SHR, RAX, 31);
   SHI(S_SHL, RAX, 14);
   opi(cc, I_ADD, RAX, 0x4000);
   LD(RCX, OFS(fpscr));
   opi(cc, I_AND, RCX, ~0x0001F000u);
   OPR(OR, RCX, RAX);
   ST(OFS(fpscr), RCX);
   done = jmp(cc);
   PATCH8(other);
   arg_imm(cc, (UINT32)cc->fprf);
   call_fn(cc, FN_FPRF);
   if (go_on)
      reload(cc);
   patch(done, cc->p);
}

/* Leaves the block from the side with this instruction done. pc and npc are
 * in place. */
static void leave(cc_t *cc)
{
   sync_fprf(cc, false);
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
   sync_fprf(cc, false);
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
   sync_fprf(cc, false);
   cc->fprf           = -1;
   cc->rounds_nearest = false;
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
   arg_imm(cc, cc->op);
   call_fn(cc, FN_DISPATCH);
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
   {
      LD(RAX, GPR(ra));
      if (imm)
         opi(cc, I_ADD, RAX, imm);
   }
}

/* eax = (rA|0) + rB */
static void ea_reg(cc_t *cc, unsigned ra, unsigned rb, bool update)
{
   LD(RAX, GPR(rb));
   if (ra != 0 || update)
      OPM(ADD, RAX, GPR(ra));
}

/* [r12 + rax] with @reg, after REX_RAM() and the opcode */
#ifdef JIT_X86_32
#define REX_RAM()       ((void)0)
#define RAM(reg)        E2(0x04 | ((reg) << 3), 0x06)
#else
#define REX_RAM()       E8(0x41)
#define RAM(reg)        E2(0x04 | ((reg) << 3), 0x04)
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
      ST(GPR(rt), RAX);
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
   if (n)
      opmi(cc, I_SUB, OFS(icount), n);
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
   args(cc, RAX);
   call_fn(cc, fn[kind]);
   if (n)
      opmi(cc, I_ADD, OFS(icount), n);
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

/* Stores edx, or for M_F64 the register of the instruction, at the address in eax. A store
 * to a line that has blocks in it is for the bus, which has them discarded. */
static void store(cc_t *cc, int kind)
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
         REX_RAM();                         /* mov [r12 + rax], dl */
         E8(0x88);
         RAM(RDX);
         break;
      case M_16:
         opi(cc, I_XOR, RAX, 2);
         E8(0x66);                          /* mov [r12 + rax], dx */
         REX_RAM();
         E8(0x89);
         RAM(RDX);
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
         REX_RAM();                         /* mov [r12 + rax], edx */
         E8(0x89);
         RAM(RDX);
         break;
   }
   resume = cc->p;

   SWAP_PLACE();
   patch(slow, cc->p);
   patch(slow2, cc->p);
   if (n)
      opmi(cc, I_SUB, OFS(icount), n);
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
#if defined(JIT_X86_32)
   args(cc, RAX);
   if (kind == M_F64)
   {
      LD(RDX, FPR(rt));
      LD(RCX, FPR(rt) + 4);
      E4(0x89, 0x4C, 0x24, 0x08);           /* mov [esp + 8], ecx */
   }
   E4(0x89, 0x54, 0x24, 0x04);              /* mov [esp + 4], edx */
#else
   if (kind == M_F64)
   {
      E8(0x48);                             /* mov rdx or rsi, [fpr] */
      LD(ARG2, FPR(rt));
   }
   else if (ARG2 != RDX)
      MOVR(ARG2, RDX);
   MOVR(ARG1, RAX);
#endif
   call_fn(cc, fn[kind]);
   if (n)
      opmi(cc, I_ADD, OFS(icount), n);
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
            LD(RDX, GPR(rt));
            E4(0x66, 0xC1, 0xC2, 0x08);     /* rol dx, 8 */
            kind = M_16;
            break;
         case M_32R:
            LD(RDX, GPR(rt));
            BSWAP(RDX);
            kind = M_32;
            break;
         default:
            LD(RDX, GPR(rt));
            break;
      }
      if (update)
         ST(GPR(ra), RAX);
      store(cc, kind);
   }
   else
   {
      if (update)
         ST(GPR(ra), RAX);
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
   if (n)
      opmi(cc, I_SUB, OFS(icount), n);
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
   arg_imm(cc, cc->op);
   call_fn(cc, FN_DISPATCH);
   if (n)
      opmi(cc, I_ADD, OFS(icount), n);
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
         LD(RAX, GPR(ra));
         OPM(CMP, RAX, GPR(rb));
         if (op & 0x40)
            set_cr(cc, CC_B, CC_A, (op >> 23) & 7);
         else
            set_cr(cc, CC_L, CC_G, (op >> 23) & 7);
         return true;

      case 266:         /* add */
         LD(RAX, GPR(ra));
         OPM(ADD, RAX, GPR(rb));
         break;
      case 10:          /* addc */
         LD(RAX, GPR(ra));
         OPM(ADD, RAX, GPR(rb));
         STORE_CA(CC_B);
         break;
      case 138:         /* adde */
         LOAD_CA();
         LD(RAX, GPR(ra));
         OPM(ADC, RAX, GPR(rb));
         STORE_CA(CC_B);
         break;
      case 202:         /* addze */
      case 234:         /* addme */
         LOAD_CA();
         LD(RAX, GPR(ra));
         opi(cc, I_ADC, RAX, op & 0x40 ? 0xFFFFFFFFu : 0);
         STORE_CA(CC_B);
         break;
      case 40:          /* subf */
         LD(RAX, GPR(rb));
         OPM(SUB, RAX, GPR(ra));
         break;
      case 8:           /* subfc */
         LD(RAX, GPR(rb));
         OPM(SUB, RAX, GPR(ra));
         STORE_CA(CC_AE);
         break;
      case 136:         /* subfe */
         LOAD_CA();
         LD(RAX, GPR(ra));
         NOT(RAX);
         OPM(ADC, RAX, GPR(rb));
         STORE_CA(CC_B);
         break;
      case 200:         /* subfze */
      case 232:         /* subfme */
         LOAD_CA();
         LD(RAX, GPR(ra));
         NOT(RAX);
         opi(cc, I_ADC, RAX, op & 0x40 ? 0xFFFFFFFFu : 0);
         STORE_CA(CC_B);
         break;
      case 104:         /* neg */
         LD(RAX, GPR(ra));
         NEG(RAX);
         break;
      case 235:         /* mullw */
         LD(RAX, GPR(ra));
         E2(0x0F, 0xAF);                    /* imul eax, [rB] */
         mem(cc, RAX, GPR(rb));
         break;
      case 75:          /* mulhw */
      case 11:          /* mulhwu */
         LD(RAX, GPR(ra));
         E8(0xF7);                          /* imul or mul [rB] */
         mem(cc, op & 0x80 ? 5 : 4, GPR(rb));
         MOVR(RAX, RDX);
         break;
      case 491:         /* divw */
      {
         UINT8 *divide, *divide2, *done, *done2;

         LD(RAX, GPR(ra));
         LD(RCX, GPR(rb));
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
         LD(RAX, GPR(ra));
         LD(RCX, GPR(rb));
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
         LD(RAX, GPR(rt));
         OPM(AND, RAX, GPR(rb));
         goto logical;
      case 60:          /* andc */
         LD(RAX, GPR(rb));
         NOT(RAX);
         OPM(AND, RAX, GPR(rt));
         goto logical;
      case 444:         /* or */
         LD(RAX, GPR(rt));
         if (rt != rb)
            OPM(OR, RAX, GPR(rb));
         goto logical;
      case 412:         /* orc */
         LD(RAX, GPR(rb));
         NOT(RAX);
         OPM(OR, RAX, GPR(rt));
         goto logical;
      case 316:         /* xor */
         LD(RAX, GPR(rt));
         OPM(XOR, RAX, GPR(rb));
         goto logical;
      case 124:         /* nor */
         LD(RAX, GPR(rt));
         if (rt != rb)
            OPM(OR, RAX, GPR(rb));
         NOT(RAX);
         goto logical;
      case 476:         /* nand */
         LD(RAX, GPR(rt));
         OPM(AND, RAX, GPR(rb));
         NOT(RAX);
         goto logical;
      case 284:         /* eqv */
         LD(RAX, GPR(rt));
         OPM(XOR, RAX, GPR(rb));
         NOT(RAX);
         goto logical;
      case 24:          /* slw */
      case 536:         /* srw */
         LD(RCX, GPR(rb));
         LD(RAX, GPR(rt));
         OPR(XOR, RDX, RDX);
         SHCL(op & 0x400 ? S_SHR : S_SHL, RAX);
         E3(0xF6, 0xC1, 0x20);              /* test cl, 32 */
         CMOV(CC_NE, RAX, RDX);
         goto logical;
      case 824:         /* srawi */
      {
         const unsigned sh = rb;
         LD(RAX, GPR(rt));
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
         LD(RAX, GPR(rt));
         E3(0x0F, 0xBD, 0xC8);              /* bsr ecx, eax */
         MOVI(RAX, 63);
         CMOV(CC_E, RCX, RAX);
         opi(cc, I_XOR, RCX, 31);
         MOVR(RAX, RCX);
         goto logical;
      case 954:         /* extsb */
         E2(0x0F, 0xBE);                    /* movsx eax, byte [rS] */
         mem(cc, RAX, GPR(rt));
         goto logical;
      case 922:         /* extsh */
         E2(0x0F, 0xBF);                    /* movsx eax, word [rS] */
         mem(cc, RAX, GPR(rt));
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
            LD(RAX, GPR(rt));
            ST(spr == 8 ? OFS(lr) : OFS(ctr), RAX);
         }
         else
         {
            LD(RAX, spr == 8 ? OFS(lr) : OFS(ctr));
            ST(GPR(rt), RAX);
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
         ST(GPR(rt), RAX);
         return true;
      case 144:         /* mtcrf */
         LD(RAX, GPR(rt));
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
         ST(GPR(rt), RAX);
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
   ST(GPR(rt), RAX);
   set_cr0(cc, RAX, rc);
   return true;

logical:
   ST(GPR(ra), RAX);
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
         sync_fprf(cc, false);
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

/* Floating point: the arithmetic, when no operand is a NaN and rounding is to nearest. What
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
   if (xo == 24 || xo == 26)
   {
      fb = getf(cc, b);
      xmm_r(cc, 0x66, X_UCOMI, fb, fb);
      cold[num_cold++] = jcc(cc, CC_P);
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
         xmm_r(cc, 0x66, X_UCOMI, fa, fc);
         cold[num_cold++] = jcc(cc, CC_P);
         xmm_r(cc, 0, X_MOVAPS, 0, fa);
         xmm_r(cc, 0xF2, X_MUL, 0, fc);
      }
      if ((xo & 31) != 25)
      {
         /* A product that is a NaN came from no NaN, and goes through as it would
          * either way round */
         xmm_r(cc, 0x66, X_UCOMI, (xo & 31) > 25 ? fb : fa, fb);
         cold[num_cold++] = jcc(cc, CC_P);
         if ((xo & 31) < 25)
            xmm_r(cc, 0, X_MOVAPS, 0, fa);
         xmm_r(cc, 0xF2, code, 0, fb);
      }
   }
   if (single)
   {
      xmm_r(cc, 0xF2, X_CVT, 0, 0);         /* cvtsd2ss */
      xmm_r(cc, 0xF3, X_CVT, 0, 0);         /* cvtss2sd */
   }
   if ((xo & 31) >= 30 || xo == 26)
   {
      /* The sign that a NaN gets is up to the compiler or the library */
      xmm_r(cc, 0x66, X_UCOMI, 0, 0);
      cold[num_cold++] = jcc(cc, CC_P);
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
      sync_fprf(cc, true);
      cc->fprf = -1;
   }
   switch (op >> 26)
   {
      case 7:           /* mulli */
         E8(0x69);                          /* imul eax, [rA], imm */
         mem(cc, RAX, GPR(ra));
         e32(cc, simm);
         ST(GPR(rt), RAX);
         break;
      case 8:           /* subfic */
         MOVI(RAX, simm);
         OPM(SUB, RAX, GPR(ra));
         ST(GPR(rt), RAX);
         STORE_CA(CC_AE);
         break;
      case 10:          /* cmpli */
      case 11:          /* cmpi */
         LOAD_SO();
         LD(RAX, GPR(ra));
         opi(cc, I_CMP, RAX, op & 0x04000000 ? simm : uimm);
         if (op & 0x04000000)
            set_cr(cc, CC_L, CC_G, (op >> 23) & 7);
         else
            set_cr(cc, CC_B, CC_A, (op >> 23) & 7);
         break;
      case 12:          /* addic */
      case 13:          /* addic. */
         LD(RAX, GPR(ra));
         E8(0x05);                          /* add eax, imm: with a carry even for 0 */
         e32(cc, simm);
         ST(GPR(rt), RAX);
         STORE_CA(CC_B);
         set_cr0(cc, RAX, op & 0x04000000);
         break;
      case 14:          /* addi */
      case 15:          /* addis */
      {
         const UINT32 imm = op & 0x04000000 ? uimm << 16 : simm;
         if (ra == 0)
            STI(GPR(rt), imm);
         else
         {
            LD(RAX, GPR(ra));
            if (imm)
               opi(cc, I_ADD, RAX, imm);
            ST(GPR(rt), RAX);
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
            LD(RCX, GPR(sh));
         LD(RAX, GPR(rt));
         if ((op >> 26) == 23)
            SHCL(S_ROL, RAX);
         else if (sh)
            SHI(S_ROL, RAX, sh);
         if (mask != 0xFFFFFFFFu)
            opi(cc, I_AND, RAX, mask);
         if ((op >> 26) == 20)
         {
            LD(RCX, GPR(ra));
            opi(cc, I_AND, RCX, ~mask);
            OPR(OR, RAX, RCX);
         }
         ST(GPR(ra), RAX);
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
         LD(RAX, GPR(rt));
         if (kind == I_AND || imm)
            opi(cc, kind, RAX, imm);
         ST(GPR(ra), RAX);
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
   LD(RAX, OFS(icount));
   E2(0x81, 0xE8);                          /* sub eax, the number of instructions */
   cc->guard = cc->p;
   e32(cc, 0);
   OPM(CMP, RAX, OFS(jit_limit));
   exit = jcc(cc, CC_L);
   SWAP_PLACE();
   patch(exit, cc->p);
   STI(OFS(npc), start);
   JMP_TO(jit_exit_stub);
   SWAP_PLACE();
}

void jit_host_end(cc_t *cc, unsigned length)
{
   memcpy(cc->guard, &length, 4);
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
   0x83, 0xEC, 0x14,                         /* sub esp, 20 */
   0x8B, 0x44, 0x24, 0x20,                   /* mov eax, [esp + 32] */
   0x8D, 0x98, BIAS, 0, 0, 0,                /* lea ebx, [eax + BIAS] */
   0x8B, 0xB0                                /* mov esi, [eax + ram_ptr] */
#else
   0x53,                                     /* push rbx */
   0x41, 0x54,                               /* push r12 */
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
   0x83, 0xC4, 0x14,                         /* add esp, 20 */
   0x5E,                                     /* pop esi */
   0x5B,                                     /* pop ebx */
#else
   0x48, 0x83, 0xC4, 0x28,                   /* add rsp, 40 */
   0x41, 0x5C,                               /* pop r12 */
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
   UINT8 codes[4][2];                        /* where the instruction ends, what it does */
} unwind_t;

static unwind_t *unwind;

static void add_unwind_info(UINT8 *code, UINT8 *begin, UINT8 *at)
{
   static const UINT8 codes[4][2] =
   {
      { 7, (40 / 8 - 1) << 4 | 2 },          /* sub rsp, 40 */
      { 3, 12 << 4 },                        /* push r12 */
      { 1, 3 << 4 },                         /* push rbx */
      { 0, 0 }
   };

   unwind = (unwind_t *)at;
   unwind->version     = 1;
   unwind->prolog_size = 7;
   unwind->code_count  = 3;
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
   table[FN_FPRF]     = (fn_t)x_fprf;

   memcpy(&enter, &p, sizeof(p));
   memcpy(p, enter_code, sizeof(enter_code));
   p += sizeof(enter_code);
   memcpy(p, &ram_ptr, 4);
   p += 4;
   memcpy(p, enter_jump, sizeof(enter_jump));
   p += sizeof(enter_jump);
   jit_exit_stub = p;
   memcpy(p, exit_code, sizeof(exit_code));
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
