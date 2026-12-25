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
 * JitX64.c
 *
 * PowerPC to x86-64 recompiler.
 *
 * It gives the interpreter's results exactly: after any number of cycles the
 * registers, memory and cycle counter are what the interpreter would have left.
 * What is not translated here is done by the interpreter's own handlers, called
 * from the block.
 *
 * A block is a run of instructions up to an unconditional branch. It is
 * entered only if all of it fits in what is left of the time slice and the
 * decrementer does not run out within it. Conditional branches leave it from
 * the side. Blocks jump straight to each other where the target is known.
 *
 * In a block rbx is the registers (PPC_REGS + 128, for short offsets) and r12
 * the base of RAM. rax, rcx and rdx are scratch.
 */

#include "Jit.h"

#ifdef PPC_JIT_X64

#include <stddef.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include <retro_inline.h>

#include "OSD/Logger.h"

#define CODE_SIZE       (16 * 1024 * 1024)
#define TARGETS_START   4096                /* a page of its own, apart from any code */
#define COLD_START      (10 * 1024 * 1024)  /* code that rarely runs is kept apart */
#define HOT_MARGIN      1024                /* more than an instruction needs */
#define COLD_MARGIN     2048
#define MAX_INSTS       64
#define MAX_BLOCKS      65536
#define MAX_FIXUPS      (4 * MAX_BLOCKS)
#define HASH_SIZE       16384
#define HASH(pc)        (((pc) >> 2) & (HASH_SIZE - 1))

/* The functions blocks call, through a table at the start of the code */
enum
{
   FN_READ8 = 0,
   FN_READ16,
   FN_READ32,
   FN_READ64,
   FN_WRITE8,
   FN_WRITE16,
   FN_WRITE32,
   FN_WRITE64,
   FN_DISPATCH,
   FN_COUNT
};

/* Blocks are entered and call out with the convention of the system. The test
 * build can ask for the Windows one elsewhere. */
#if defined(JIT_TEST_WIN64_ABI) && !defined(_WIN32)
#define JIT_ABI __attribute__((ms_abi))
#define JIT_WIN64
#else
#define JIT_ABI
#ifdef _WIN32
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

/* What is loaded, or stored */
enum
{
   M_8 = 0,
   M_16,
   M_16S,       /* sign extended */
   M_16R,       /* bytes reversed */
   M_32,
   M_32R,
   M_F32,       /* a float, kept as a double */
   M_F64
};

typedef struct
{
   UINT8 *code;
   UINT32 pc;
   UINT32 next;         /* in its hash slot; 1 is the first block, 0 ends it */
   UINT16 len;          /* instructions */
} block_t;

/* A jump that is to go straight to the block of target once there is one */
typedef struct
{
   UINT8 *site;         /* its displacement */
   UINT32 target;
   UINT32 next;
} fixup_t;

/* The block that is being compiled */
typedef struct
{
   UINT8 *p;            /* where code goes now */
   UINT8 *other;        /* the place of the other kind, cold or hot */
   PPC_REGS *ppc;
   UINT32 pc;           /* of the instruction */
   UINT32 op;
   unsigned index;      /* of the instruction in the block */
   unsigned counted;    /* instructions icount has been told of */
   unsigned num_pending;
   int flags_crf;       /* the CR field the flags are of, or -1 */
   bool flags_unsigned;
   bool ca_dirty;       /* XER may not have the carry that xer_ca has */
   bool done;
   fixup_t pending[MAX_INSTS + 2];
} cc_t;

/* Where the block of an address is, for branches to LR and CTR to find. These are in
 * the buffer in front of the code, which has their address relative to itself. */
typedef struct
{
   UINT32 pc;           /* ~0 for nothing, as no address is odd */
   UINT32 code;         /* from the start of these */
} target_t;

#define TARGETS         2048
#define TARGET(pc)      (((pc) >> 2) & (TARGETS - 1))

typedef void (JIT_ABI *enter_t)(PPC_REGS *ppc, const UINT8 *code);

static struct
{
   UINT8 *code;
   UINT8 *hot;
   UINT8 *cold;
   UINT8 *exit_stub;
   target_t *targets;
   enter_t enter;
   UINT32 num_blocks;
   UINT32 num_fixups;
   bool init_attempted;
   UINT32 block_head[HASH_SIZE];
   UINT32 fixup_head[HASH_SIZE];
   block_t blocks[MAX_BLOCKS];
   fixup_t fixups[MAX_FIXUPS];
} jit;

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

static void patch(UINT8 *at, const UINT8 *target)
{
   INT32 rel = (INT32)(target - (at + 4));
   memcpy(at, &rel, 4);
}

#define PATCH8(at)      (*(at) = (UINT8)(cc->p - ((at) + 1)))
#define JMP_TO(target)  patch(jmp(cc), target)

static void call_fn(cc_t *cc, int fn)
{
   E2(0xFF, 0x15);      /* call [rip + ...] */
   e32(cc, (UINT32)(jit.code + 8 * fn - (cc->p + 4)));
}

#define SWAP_PLACE() \
   do { UINT8 *place = cc->p; cc->p = cc->other; cc->other = place; } while (0)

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

/* Leaves the block from the side with this instruction done. pc and npc are
 * in place. */
static void leave(cc_t *cc)
{
   count(cc, true);
   JMP_TO(jit.exit_stub);
}

/* A jump to the block at @target */
static void chain(cc_t *cc, UINT32 target)
{
   fixup_t *fixup = &cc->pending[cc->num_pending++];

   fixup->site   = jmp(cc);
   fixup->target = target;
   /* It goes here until there is such a block */
   STI(OFS(npc), target);
   JMP_TO(jit.exit_stub);
}

/* Goes on at @target with this instruction done */
static void branch(cc_t *cc, UINT32 target)
{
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
   E3(0x48, 0x8D, 0x15);                    /* lea rdx, [targets] */
   e32(cc, (UINT32)((UINT8 *)jit.targets - (cc->p + 4)));
   E3(0x3B, 0x04, 0x4A);                    /* cmp eax, [rdx + 2 * rcx] */
   patch(jcc(cc, CC_NE), jit.exit_stub);
   E4(0x8B, 0x4C, 0x4A, 4);                 /* mov ecx, [rdx + 2 * rcx + 4] */
   E3(0x48, 0x03, 0xCA);                    /* add rcx, rdx */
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
   STI(OFS(pc), cc->pc);
   STI(OFS(npc), cc->pc + 4);
   MOVI(ARG1, cc->op);
   call_fn(cc, FN_DISPATCH);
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

/* [r12 + rax] with @reg */
#define RAM(reg)        E2(0x04 | ((reg) << 3), 0x04)
#define RAM_DISP4(reg)  E3(0x44 | ((reg) << 3), 0x04, 0x04)

static const UINT32 ram_mask[] = {
   0xFF800000, 0xFF800001, 0xFF800001, 0xFF800001, 0xFF800003, 0xFF800003, 0xFF800003, 0xFF800007
};

/* What a load does with its value: eax, or rax for M_F64 */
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
         E4(0x66, 0x0F, 0x6E, 0xC0);        /* movd xmm0, eax */
         E4(0xF3, 0x0F, 0x5A, 0xC0);        /* cvtss2sd xmm0, xmm0 */
         E4(0xF2, 0x0F, 0x11, 0x83);        /* movsd [fpr], xmm0 */
         e32(cc, (UINT32)FPR(rt));
         return;
      case M_F64:
         E3(0x48, 0x89, 0x83);              /* mov [fpr], rax */
         e32(cc, (UINT32)FPR(rt));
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
         E3(0x41, 0x0F, 0xB6);              /* movzx eax, byte [r12 + rax] */
         RAM(RAX);
         break;
      case M_16:
      case M_16S:
      case M_16R:
         opi(cc, I_XOR, RAX, 2);
         E3(0x41, 0x0F, 0xB7);              /* movzx eax, word [r12 + rax] */
         RAM(RAX);
         break;
      case M_F64:
         E2(0x41, 0x8B);                    /* mov ecx, [r12 + rax + 4] */
         RAM_DISP4(RCX);
         E2(0x41, 0x8B);                    /* mov eax, [r12 + rax] */
         RAM(RAX);
         E4(0x48, 0xC1, 0xE0, 0x20);        /* shl rax, 32 */
         E3(0x48, 0x09, 0xC8);              /* or rax, rcx */
         break;
      default:
         E2(0x41, 0x8B);                    /* mov eax, [r12 + rax] */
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
   MOVR(ARG1, RAX);
   call_fn(cc, fn[kind]);
   if (n)
      opmi(cc, I_ADD, OFS(icount), n);
   load_tail(cc, kind, rt, keep);
   check_exit(cc, resume);
   SWAP_PLACE();
}

/* Stores edx, or rdx for M_F64, at the address in eax. A store to a page
 * that has blocks in it is for the bus, which has them discarded. */
static void store(cc_t *cc, int kind)
{
   static const UINT8 fn[] = {
      FN_WRITE8, FN_WRITE16, FN_WRITE16, FN_WRITE16, FN_WRITE32, FN_WRITE32, FN_WRITE32, FN_WRITE64
   };
   UINT8 *slow, *slow2, *resume;
   const unsigned n = cc->index - cc->counted;

   E8(0xA9);                                /* test eax, ... */
   e32(cc, ram_mask[kind]);
   slow = jcc(cc, CC_NE);
   MOVR(RCX, RAX);
   SHI(S_SHR, RCX, 12);
   E3(0x80, 0xBC, 0x0B);                    /* cmp byte [rbx + rcx + pages], 0 */
   e32(cc, (UINT32)OFS(jit_code_pages));
   E8(0);
   slow2 = jcc(cc, CC_NE);
   switch (kind)
   {
      case M_8:
         opi(cc, I_XOR, RAX, 3);
         E2(0x41, 0x88);                    /* mov [r12 + rax], dl */
         RAM(RDX);
         break;
      case M_16:
         opi(cc, I_XOR, RAX, 2);
         E3(0x66, 0x41, 0x89);              /* mov [r12 + rax], dx */
         RAM(RDX);
         break;
      case M_F64:
         E3(0x48, 0x89, 0xD1);              /* mov rcx, rdx */
         E4(0x48, 0xC1, 0xE9, 0x20);        /* shr rcx, 32 */
         E2(0x41, 0x89);                    /* mov [r12 + rax], ecx */
         RAM(RCX);
         E2(0x41, 0x89);                    /* mov [r12 + rax + 4], edx */
         RAM_DISP4(RDX);
         break;
      default:
         E2(0x41, 0x89);                    /* mov [r12 + rax], edx */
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
#ifdef JIT_WIN64
   MOVR(RCX, RAX);
#else
   if (kind == M_F64)
      E3(0x48, 0x89, 0xD6);                 /* mov rsi, rdx */
   else
      MOVR(RSI, RDX);
   MOVR(RDI, RAX);
#endif
   call_fn(cc, fn[kind]);
   if (n)
      opmi(cc, I_ADD, OFS(icount), n);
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
            E4(0xF2, 0x0F, 0x10, 0x83);     /* movsd xmm0, [fpr] */
            e32(cc, (UINT32)FPR(rt));
            E4(0xF2, 0x0F, 0x5A, 0xC0);     /* cvtsd2ss xmm0, xmm0 */
            E4(0x66, 0x0F, 0x7E, 0xC2);     /* movd edx, xmm0 */
            kind = M_32;
            break;
         case M_F64:
            E3(0x48, 0x8B, 0x93);           /* mov rdx, [fpr] */
            e32(cc, (UINT32)FPR(rt));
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

/* The mask of the rotate instructions */
static UINT32 rotate_mask(unsigned mb, unsigned me)
{
   const UINT32 from = 0xFFFFFFFFu >> mb;
   const UINT32 to   = 0xFFFFFFFFu << (31 - me);
   return mb <= me ? from & to : from | to;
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


/* xmm from or with a register of the PowerPC */
#define XMM_M(prefix, code, xmm, n)  (E3(prefix, 0x0F, code), mem(cc, xmm, FPR(n)))
#define XMM_R(prefix, code, dst, src) E4(prefix, 0x0F, code, 0xC0 | ((dst) << 3) | (src))
enum { X_MOV = 0x10, X_UCOMI = 0x2E, X_ADD = 0x58, X_MUL = 0x59, X_CVT = 0x5A, X_SUB = 0x5C, X_DIV = 0x5E };

/* Floating point: the arithmetic, when no operand is a NaN, the result is an
 * ordinary number and rounding is to nearest. What else there is the
 * interpreter does, which for these instructions needs nothing brought up to
 * date and stops nothing. False for what is not compiled at all. */
static bool translate_fp(cc_t *cc)
{
   const UINT32 op    = cc->op;
   const unsigned t   = (op >> 21) & 31;
   const unsigned a   = (op >> 16) & 31;
   const unsigned b   = (op >> 11) & 31;
   const unsigned c   = (op >> 6) & 31;
   const unsigned xo  = (op >> 1) & 1023;
   const bool single  = (op >> 26) == 59;
   UINT8 *cold[5], *resume, *other = NULL;
   unsigned i, num_cold = 0;
   int code;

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
            E2(0x48, 0x8B);                  /* mov rax, [frB] */
            mem(cc, RAX, FPR(b));
            if (xo != 72)                    /* btc, bts, btr rax, 63 */
               E4(0x48, 0x0F, 0xBA, xo == 40 ? 0xF8 : xo == 136 ? 0xE8 : 0xF0), E8(63);
            E2(0x48, 0x89);                  /* mov [frD], rax */
            mem(cc, RAX, FPR(t));
            return true;
         case 0:        /* fcmpu */
         case 32:       /* fcmpo */
            XMM_M(0xF2, X_MOV, 0, a);
            XMM_M(0x66, X_UCOMI, 0, b);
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
            OPR(0x09, RAX, RCX);             /* or ecx, eax */
            ST(OFS(fpscr), RCX);
            goto finish;
         default:
            break;
      }
   }

   switch (xo & 31)
   {
      case 18: code = X_DIV; break;
      case 20: code = X_SUB; break;
      case 21: code = X_ADD; break;
      case 25: code = X_MUL; break;
#ifndef __FMA__         /* with it the interpreter's may be fused */
      case 28:
      case 30: code = X_SUB; break;
      case 29:
      case 31: code = X_ADD; break;
#endif
      default: return false;
   }
   if ((xo & 31) < 25 && xo >= 32)
      return false;

   E8(0xF6);                                /* test byte [fpscr], 3 */
   mem(cc, 0, OFS(fpscr));
   E8(3);
   cold[num_cold++] = jcc(cc, CC_NE);
   XMM_M(0xF2, X_MOV, 0, a);
   if ((xo & 31) >= 25)
   {
      XMM_M(0xF2, X_MOV, 1, c);
      XMM_R(0x66, X_UCOMI, 0, 1);
      cold[num_cold++] = jcc(cc, CC_P);
      XMM_R(0xF2, X_MUL, 0, 1);
   }
   if ((xo & 31) != 25)
   {
      /* A product that is a NaN came from no NaN, and goes through as it would
       * either way round */
      XMM_M(0xF2, X_MOV, 1, b);
      if ((xo & 31) >= 25)
         XMM_R(0x66, X_UCOMI, 1, 1);
      else
         XMM_R(0x66, X_UCOMI, 0, 1);
      cold[num_cold++] = jcc(cc, CC_P);
      XMM_R(0xF2, code, 0, 1);
   }
   if (single)
   {
      XMM_R(0xF2, X_CVT, 0, 0);             /* cvtsd2ss */
      XMM_R(0xF3, X_CVT, 0, 0);             /* cvtss2sd */
   }
   E4(0x66, 0x48, 0x0F, 0x7E), E8(0xC0);    /* movq rax, xmm0 */
   if ((xo & 31) >= 30)
      E4(0x48, 0x0F, 0xBA, 0xF8), E8(63);   /* btc rax, 63 */
   /* FPRF, of a normalized number */
   E3(0x48, 0x89, 0xC1);                    /* mov rcx, rax */
   E4(0x48, 0xC1, 0xE9, 52);                /* shr rcx, 52 */
   E2(0xFF, 0xC9);                          /* dec ecx */
   opi(cc, I_AND, RCX, 0x7ff);
   opi(cc, I_CMP, RCX, 0x7fe);
   other = jcc(cc, CC_AE);
   E2(0x48, 0x89);                          /* mov [frD], rax */
   mem(cc, RAX, FPR(t));
   E4(0x48, 0xC1, 0xE8, 63);                /* shr rax, 63 */
   SHI(S_SHL, RAX, 14);
   opi(cc, I_ADD, RAX, 0x4000);
   LD(RCX, OFS(fpscr));
   opi(cc, I_AND, RCX, ~0x0001F000u);
   OPR(0x09, RAX, RCX);                     /* or ecx, eax */
   ST(OFS(fpscr), RCX);

finish:
   resume = cc->p;
   SWAP_PLACE();
   if (other)
   {
      /* A zero is common enough */
      patch(other, cc->p);
      E3(0x48, 0x89, 0xC1);                 /* mov rcx, rax */
      E3(0x48, 0x01, 0xC9);                 /* add rcx, rcx */
      cold[num_cold++] = jcc(cc, CC_NE);
      E2(0x48, 0x89);                       /* mov [frD], rax */
      mem(cc, RAX, FPR(t));
      E4(0x48, 0xC1, 0xE8, 63);             /* shr rax, 63 */
      SHI(S_SHL, RAX, 16);
      opi(cc, I_OR, RAX, 0x2000);
      LD(RCX, OFS(fpscr));
      opi(cc, I_AND, RCX, ~0x0001F000u);
      OPR(0x09, RAX, RCX);                  /* or ecx, eax */
      ST(OFS(fpscr), RCX);
      patch(jmp(cc), resume);
   }
   for (i = 0; i < num_cold; i++)
      patch(cold[i], cc->p);
   MOVI(ARG1, op);
   call_fn(cc, FN_DISPATCH);
   patch(jmp(cc), resume);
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
      branch(cc, target);
      cc->done = true;
      return;
   }
   SWAP_PLACE();
   patch(taken, cc->p);
   branch(cc, target);
   SWAP_PLACE();
}

static void translate(cc_t *cc, int flags_crf, bool flags_unsigned)
{
   const UINT32 op   = cc->op;
   const unsigned rt = (op >> 21) & 31;     /* or rS */
   const unsigned ra = (op >> 16) & 31;
   const UINT32 simm = (UINT32)(INT32)(INT16)op;
   const UINT32 uimm = op & 0xFFFF;
   bool native       = true;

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
         branch(cc, (op & 2 ? 0 : cc->pc) + (((op & 0x03FFFFFC) ^ 0x02000000) - 0x02000000));
         cc->done = true;
         break;
      case 19:
         native = translate_19(cc, flags_crf, flags_unsigned);
         break;
      case 20:          /* rlwimi */
      case 21:          /* rlwinm */
      case 23:          /* rlwnm */
      {
         const UINT32 mask = rotate_mask((op >> 6) & 31, (op >> 1) & 31);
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

static void flush(void)
{
   jit.hot        = (UINT8 *)(jit.targets + TARGETS);
   jit.cold       = jit.code + COLD_START;
   jit.num_blocks = 0;
   jit.num_fixups = 0;
   memset(jit.targets, 0xFF, TARGETS * sizeof(*jit.targets));
   memset(jit.block_head, 0, sizeof(jit.block_head));
   memset(jit.fixup_head, 0, sizeof(jit.fixup_head));
}

void jit_flush(void)
{
   PPC_REGS *ppc = ppc_get_state();

   if (!jit.code || !jit.num_blocks)
      return;
   flush();
   memset(ppc->jit_code_pages, 0, sizeof(ppc->jit_code_pages));
   /* The block that runs now was one of them */
   ppc->jit_exit = 1;
}

void jit_smc_write(UINT32 addr)
{
   if ((addr >> 24) == 0 && ppc_get_state()->jit_code_pages[addr >> 12])
      jit_flush();
}

static block_t *find(UINT32 pc)
{
   UINT32 i = jit.block_head[HASH(pc)];

   while (i)
   {
      block_t *block = &jit.blocks[i - 1];
      if (block->pc == pc)
         return block;
      i = block->next;
   }
   return NULL;
}

static block_t *compile(PPC_REGS *ppc, UINT32 start)
{
   cc_t compiling;
   cc_t *cc = &compiling;
   block_t *block;
   fixup_t *fixup;
   UINT8 *guard, *len;
   UINT32 slot, page, *link;
   unsigned i;

   if (jit.num_blocks == MAX_BLOCKS || jit.num_fixups + MAX_INSTS + 2 > MAX_FIXUPS)
      jit_flush();
   jit_sync_fetch(start);

   cc->p           = jit.hot;
   cc->other       = jit.cold;
   cc->ppc         = ppc;
   cc->counted     = 0;
   cc->num_pending = 0;
   cc->flags_crf   = -1;
   cc->ca_dirty    = true;
   cc->flags_unsigned = false;
   cc->done        = false;

   /* Whether all of it can run now */
   LD(RAX, OFS(icount));
   E2(0x81, 0xE8);                          /* sub eax, the number of instructions */
   len = cc->p;
   e32(cc, 0);
   OPM(CMP, RAX, OFS(jit_limit));
   guard = jcc(cc, CC_L);
   SWAP_PLACE();
   patch(guard, cc->p);
   STI(OFS(npc), start);
   JMP_TO(jit.exit_stub);
   SWAP_PLACE();

   for (cc->index = 0; !cc->done; cc->index++)
   {
      const int flags_crf       = cc->flags_crf;
      const bool flags_unsigned = cc->flags_unsigned;

      cc->pc = start + 4 * cc->index;
      cc->op = ppc_read_opcode_at(cc->pc);
      if (cc->op == 0 || cc->index == MAX_INSTS || !ppc_fetch_continues(cc->pc))
      {
         /* It goes on in another block, or with the interpreter: what is not an
          * instruction, and the last one of a region of memory, after which the
          * interpreter does not go where the program counter says */
         if (cc->index == 0)
            return NULL;
         cc->index--;
         cc->pc -= 4;
         branch(cc, cc->pc + 4);
         cc->index++;
         break;
      }
      if (cc->p + HOT_MARGIN > jit.code + COLD_START || cc->other + COLD_MARGIN > jit.code + CODE_SIZE)
      {
         /* Does not fit: once more, with all the room there is */
         if (!jit.num_blocks)
            return NULL;
         jit_flush();
         return compile(ppc, start);
      }
      cc->flags_crf = -1;
      translate(cc, flags_crf, flags_unsigned);
   }
   memcpy(len, &cc->index, 4);

   block       = &jit.blocks[jit.num_blocks];
   slot        = HASH(start);
   block->code = jit.hot;
   block->pc   = start;
   block->len  = (UINT16)cc->index;
   block->next = jit.block_head[slot];
   jit.block_head[slot] = ++jit.num_blocks;
   jit.hot  = cc->p;
   jit.cold = cc->other;

   if ((start >> 24) == 0)
      for (page = start >> 12; page <= (start + 4 * cc->index - 1) >> 12; page++)
         ppc->jit_code_pages[page & 4095] = 1;

   /* Its jumps wait for their targets, or go to them */
   for (i = 0; i < cc->num_pending; i++)
   {
      const block_t *target = find(cc->pending[i].target);

      if (target)
      {
         patch(cc->pending[i].site, target->code);
         continue;
      }
      fixup       = &jit.fixups[jit.num_fixups++];
      slot        = HASH(cc->pending[i].target);
      *fixup      = cc->pending[i];
      fixup->next = jit.fixup_head[slot];
      jit.fixup_head[slot] = jit.num_fixups;
   }
   /* And those that waited for this block come to it */
   link = &jit.fixup_head[HASH(start)];
   while (*link)
   {
      fixup = &jit.fixups[*link - 1];
      if (fixup->target == start)
      {
         patch(fixup->site, block->code);
         *link = fixup->next;
      }
      else
         link = &fixup->next;
   }
   return block;
}

bool jit_run(PPC_REGS *ppc)
{
   bool ran = false;
   for (;;)
   {
      const int trigger = ppc->dec_trigger_cycle;
      const block_t *block = find(ppc->npc);
      target_t *target;

      if (!block)
         block = compile(ppc, ppc->npc);
      /* Not past the end of the slice, and not past the decrementer running out */
      ppc->jit_limit = trigger < ppc->icount && trigger >= 0 ? trigger + 1 : 0;
      if (!block || ppc->icount - (int)block->len < ppc->jit_limit)
         return ran;

      /* Next time a block goes there by itself */
      target       = &jit.targets[TARGET(block->pc)];
      target->pc   = block->pc;
      target->code = (UINT32)(block->code - (UINT8 *)jit.targets);

      ran           = true;
      ppc->jit_exit = 0;
      jit.enter(ppc, block->code);
      ppc->xer = (ppc->xer & ~0x20000000u) | ((UINT32)ppc->xer_ca << 29);
      if (ppc->icount <= 0 || ppc->fatalError)
         return true;
   }
}

void jit_shutdown(void)
{
   if (jit.code)
   {
      jit_flush();
#ifdef _WIN32
      VirtualFree(jit.code, 0, MEM_RELEASE);
#else
      munmap(jit.code, CODE_SIZE);
#endif
      jit.code = NULL;
   }
   jit.init_attempted = false;
}

bool jit_init(void)
{
   typedef void (*fn_t)(void);
   static const UINT8 enter[] = {
      0x53,                                     /* push rbx */
      0x41, 0x54,                               /* push r12 */
      0x48, 0x83, 0xEC, 0x28,                   /* sub rsp, 40 */
#ifdef JIT_WIN64
      0x48, 0x8D, 0x99, BIAS, 0, 0, 0,          /* lea rbx, [rcx + BIAS] */
      0x4C, 0x8B, 0xA1,                         /* mov r12, [rcx + ram_ptr] */
#else
      0x48, 0x8D, 0x9F, BIAS, 0, 0, 0,          /* lea rbx, [rdi + BIAS] */
      0x4C, 0x8B, 0xA7,                         /* mov r12, [rdi + ram_ptr] */
#endif
   };
   static const UINT8 enter2[] = {
#ifdef JIT_WIN64
      0xFF, 0xE2,                               /* jmp rdx */
#else
      0xFF, 0xE6,                               /* jmp rsi */
#endif
      /* and the way out */
      0x48, 0x83, 0xC4, 0x28,                   /* add rsp, 40 */
      0x41, 0x5C,                               /* pop r12 */
      0x5B,                                     /* pop rbx */
      0xC3                                      /* ret */
   };
   const UINT32 ram_ptr = (UINT32)offsetof(PPC_REGS, ram_ptr);
   fn_t *table;
   UINT8 *p;

   if (jit.code)
      return true;
   if (jit.init_attempted)
      return false;
   jit.init_attempted = true;

#ifdef _WIN32
   jit.code = (UINT8 *)VirtualAlloc(NULL, CODE_SIZE, MEM_RESERVE | MEM_COMMIT,
         PAGE_EXECUTE_READWRITE);
#else
   {
      int flags = MAP_PRIVATE | MAP_ANONYMOUS;
      void *code;
#ifdef MAP_JIT
      flags |= MAP_JIT;
#endif
      code     = mmap(NULL, CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
      jit.code = code == MAP_FAILED ? NULL : (UINT8 *)code;
   }
#endif
   if (!jit.code)
   {
      ErrorLog("[JIT] No executable memory; using the PowerPC interpreter.\n");
      return false;
   }
   InfoLog("[JIT] PowerPC recompiler enabled (%d MB code cache).\n", CODE_SIZE >> 20);

   table              = (fn_t *)jit.code;
   table[FN_READ8]    = (fn_t)x_read8;
   table[FN_READ16]   = (fn_t)x_read16;
   table[FN_READ32]   = (fn_t)x_read32;
   table[FN_READ64]   = (fn_t)x_read64;
   table[FN_WRITE8]   = (fn_t)x_write8;
   table[FN_WRITE16]  = (fn_t)x_write16;
   table[FN_WRITE32]  = (fn_t)x_write32;
   table[FN_WRITE64]  = (fn_t)x_write64;
   table[FN_DISPATCH] = (fn_t)x_dispatch;

   p = jit.code + 8 * FN_COUNT;
   memcpy(&jit.enter, &p, sizeof(p));
   memcpy(p, enter, sizeof(enter));
   p += sizeof(enter);
   memcpy(p, &ram_ptr, 4);
   p += 4;
   memcpy(p, enter2, sizeof(enter2));
   jit.exit_stub = p + 2;
   jit.targets   = (target_t *)(jit.code + TARGETS_START);
   flush();
   return true;
}

#endif  /* PPC_JIT_X64 */
