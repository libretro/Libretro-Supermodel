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
 * R4650Jit.c
 *
 * A recompiler for the R4650, for x86 of 64 bits.
 *
 * It gives the interpreter's results exactly: after any number of cycles the registers, memory and cycles are what the
 * interpreter would have left, and the bus is asked for the same at the same time. What is not translated is done by the
 * interpreter, called from the block.
 *
 * A block is a run of instructions up to a jump that is always taken. It is entered only if all of it fits in
 * what is left of the time, so that only what calls out of it has to see whether it goes on. Branches leave it from the
 * side, with a copy of their delay slot. Blocks jump straight to each other where the target is known, and look
 * for it in a small table where it is not.
 *
 * rbx is the CPU (r4650_t + 128, for short offsets), ebp what was left of the time where the block began, and
 * r15 has which words of memory are in blocks. rax, rcx, rdx and r11 are scratch. The others have registers
 * of the CPU that the block has had to do with. What is written to one goes to memory at once, so that nothing is lost
 * where a block is left. After a function has been called those are gone that it need not keep.
 *
 * Code that rarely runs is kept apart: the bus, addresses that are not aligned, and the like.
 */

#include "R4650Jit.h"

#ifdef R4650_JIT

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include <retro_inline.h>

#include "OSD/Logger.h"

#define CODE_SIZE    (32 * 1024 * 1024)      /* of memory that is only used as far as there are blocks */
#define COLD_START   (CODE_SIZE / 2)
#define BLOCK_ROOM   (64 * 1024)             /* more than one can have */
#define MAX_BLOCKS   32768
#define MAX_LINKS    (MAX_BLOCKS * 4)
#define MAX_INSTS    64
#define HASH_SIZE    16384
#define TARGETS      4096
#define LINE_SHIFT   6                       /* a line has 16 words, each of them a bit */

#define HASH(key)    (((key) >> 2) & (HASH_SIZE - 1))
#define TARGET(key)  (((key) >> 2) & (TARGETS - 1))

/* Blocks are entered and call out with the convention of the system. The test can ask for the Windows one elsewhere. */
#if defined(JIT_TEST_WIN64_ABI) && !defined(_WIN32)
#define JIT_ABI __attribute__((ms_abi))
#define JIT_WIN64
#else
#define JIT_ABI
#ifdef _WIN32
#define JIT_WIN64
#endif
#endif

typedef void (JIT_ABI *enter_t)(r4650_t *c, const UINT8 *code, UINT16 *lines);
typedef void (*fn_t)(void);

/* What a block is of: its address, with the bits of Status that matter to the FPU in the two that are 0 */
#define KEY_CU1      1
#define KEY_FR       2

typedef struct
{
   UINT32 key;
   UINT32 count;                             /* of words */
   int cost;                                 /* cycles that have to be left to enter it */
   int next;                                 /* with the same hash, or -1 */
   const UINT8 *code;
} block_t;

/* A jump that is to go straight to the block of @key once there is one */
typedef struct
{
   UINT8 *site;
   UINT32 key;
   int next;
} link_t;

/* Where the block of an address is, for jumps to a register to find */
typedef struct
{
   UINT32 key;                               /* or ~0 */
   UINT32 code;                              /* from the start of the buffer */
} target_t;

typedef struct r4650_jit
{
   UINT8 *code;
   UINT8 *hot, *cold;                        /* where the next block goes */
   UINT8 *first;                             /* and the first one */
   const UINT8 *exit_cycles, *exit_pc, *exit_raw;
   enter_t enter;
   UINT16 *lines;
   int num_blocks, num_links;
   target_t targets[TARGETS];
   int block_of[HASH_SIZE];
   int links_of[HASH_SIZE];
   block_t blocks[MAX_BLOCKS];
   link_t links[MAX_LINKS];
} jit_t;

/******************************************************************************
 What Blocks Call
******************************************************************************/

enum { FN_STEP = 0, FN_STEP_IN_BLOCK, FN_LOOPED, FN_COMPUTE, FN_FLUSH32, FN_FLUSH64, FN_LOAD, FN_STORE, FN_WRITTEN, FN_COUNT };

static JIT_ABI void x_step(r4650_t *c)                              { r4650_step(c); }
static JIT_ABI UINT32 x_step_in_block(r4650_t *c, UINT32 pc)        { return r4650_step_in_block(c, pc); }
static JIT_ABI UINT32 x_looped(r4650_t *c)                          { return r4650_looped(c); }
static JIT_ABI void x_compute(r4650_t *c, UINT32 op)                { r4650_compute(c, op); }
static JIT_ABI UINT32 x_flush32(r4650_t *c, UINT32 v)               { return r4650_flush32(c, v); }
static JIT_ABI UINT64 x_flush64(r4650_t *c, UINT64 v)               { return r4650_flush64(c, v); }
static JIT_ABI UINT64 x_load(r4650_t *c, UINT32 addr, UINT32 op)    { return r4650_load(c, addr, op); }
static JIT_ABI void x_store(r4650_t *c, UINT32 addr, UINT64 v, UINT32 op) { r4650_store(c, addr, v, op); }
static JIT_ABI void x_written(r4650_t *c, UINT32 addr, UINT32 size) { r4650_jit_written(c, addr, size); }

/******************************************************************************
 The Emitter
******************************************************************************/

/* Registers */
enum { RAX = 0, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };
#ifdef JIT_WIN64
enum { ARG1 = RCX, ARG2 = RDX, ARG3 = R8, ARG4 = R9 };
#else
enum { ARG1 = RDI, ARG2 = RSI, ARG3 = RDX, ARG4 = RCX };
#endif

/* Those that have registers of the CPU. Functions leave the first ones alone. */
#define NUM_HOSTS    8
#define NUM_KEPT     3
static const UINT8 hosts[NUM_HOSTS] = { R12, R13, R14, RSI, RDI, R8, R9, R10 };

/* Conditions */
enum { CC_O = 0, CC_B = 2, CC_AE, CC_E, CC_NE, CC_BE, CC_A, CC_S, CC_NS, CC_P, CC_NP, CC_L, CC_GE, CC_LE, CC_G };

/* Operations, as their opcode with a register destination and as their number among those with an immediate */
enum { ADD = 0x03, OR = 0x0B, AND = 0x23, SUB = 0x2B, XOR = 0x33, CMP = 0x3B, MOV = 0x8B, MOVSXD = 0x63, STORE = 0x89 };
enum { I_ADD = 0, I_OR, I_ADC, I_SBB, I_AND, I_SUB, I_XOR, I_CMP };
enum { S_SHL = 4, S_SHR = 5, S_SAR = 7 };
/* With 0F in front of them */
enum { MOVZX8 = 0x1B6, MOVZX16 = 0x1B7, MOVSX8 = 0x1BE, MOVSX16 = 0x1BF, IMUL = 0x1AF };

#define BIAS         128
#define OFS(field)   ((int)offsetof(r4650_t, field) - BIAS)
#define GPR(n)       (OFS(r) + 8 * (int)(n))
#define FCR31        OFS(fcr31)

/* The block that is being compiled */
typedef struct
{
   r4650_t *cpu;
   jit_t *jit;
   UINT8 *p;                                 /* where code goes now */
   UINT8 *other;                             /* the place of the other kind, cold or hot */
   UINT32 mode;                              /* of the key */
   UINT32 pc;                                /* of the instruction */
   UINT32 op;
   int most;                                 /* cycles to any way out */
   bool done;

   /* What is another one after a branch than before it */
   struct
   {
      int cycles;                            /* before the instruction */
      int guest[NUM_HOSTS];                  /* that is in the host's register, or -1 */
      int used[NUM_HOSTS];                   /* when that was last */
      int now;
      bool spoiled;                          /* idle.spoiled is set */
      UINT32 known;                          /* registers whose value is known */
      INT32 value[32];
      bool slot;                             /* it is in a delay slot, */
      bool to_register;                      /* of a jump to cpu->jit_target, */
      UINT32 target;                         /* or to here */
   } s;
} cc_t;

#define E8(v)           (*cc->p++ = (UINT8)(v))
#define E2(a, b)        (E8(a), E8(b))
#define E3(a, b, c)     (E8(a), E8(b), E8(c))
#define E4(a, b, c, d)  (E8(a), E8(b), E8(c), E8(d))

static void e32(cc_t *cc, UINT32 v)
{
   memcpy(cc->p, &v, 4);
   cc->p += 4;
}

static void e64(cc_t *cc, UINT64 v)
{
   memcpy(cc->p, &v, 8);
   cc->p += 8;
}

/* @op: from 100 on with 0F in front. @wide: 64 bits. */
static void opcode(cc_t *cc, int wide, int op, int reg, int base)
{
   const int rex = wide << 3 | (reg >> 3) << 2 | base >> 3;

   if (rex)
      E8(0x40 | rex);
   if (op >= 0x100)
      E8(0x0F);
   E8(op);
}

/* op reg, [rbx + ofs], or the other way round */
static void op_mem(cc_t *cc, int wide, int op, int reg, int ofs)
{
   opcode(cc, wide, op, reg, 0);
   reg &= 7;
   if (ofs >= -128 && ofs <= 127)
      E2(0x43 | reg << 3, ofs);
   else
   {
      E8(0x83 | reg << 3);
      e32(cc, (UINT32)ofs);
   }
}

/* op reg, src */
static void op_reg(cc_t *cc, int wide, int op, int reg, int src)
{
   opcode(cc, wide, op, reg, src);
   E8(0xC0 | (reg & 7) << 3 | (src & 7));
}

#define LD32(reg, ofs)        op_mem(cc, 0, MOV, reg, ofs)
#define LD64(reg, ofs)        op_mem(cc, 1, MOV, reg, ofs)
#define ST32(ofs, reg)        op_mem(cc, 0, STORE, reg, ofs)
#define ST64(ofs, reg)        op_mem(cc, 1, STORE, reg, ofs)
#define MOV32(dst, src)       op_reg(cc, 0, MOV, dst, src)
#define MOV64(dst, src)       op_reg(cc, 1, MOV, dst, src)
#define SHIFT_BY(wide, kind, reg, n) (opcode(cc, wide, 0xC1, 0, reg), E2(0xC0 | (kind) << 3 | ((reg) & 7), n))
#define SHIFT_CL(wide, kind, reg)    (opcode(cc, wide, 0xD3, 0, reg), E8(0xC0 | (kind) << 3 | ((reg) & 7)))
#define SETCC(cond, reg)      E3(0x0F, 0x90 | (cond), 0xC0 | (reg))            /* of rax to rdx */

/* op reg, imm */
static void op_imm(cc_t *cc, int wide, int kind, int reg, INT32 imm)
{
   const bool is_short = imm >= -128 && imm <= 127;

   opcode(cc, wide, is_short ? 0x83 : 0x81, 0, reg);
   E8(0xC0 | kind << 3 | (reg & 7));
   if (is_short)
      E8(imm);
   else
      e32(cc, (UINT32)imm);
}

/* op dword [rbx + ofs], imm */
static void op_mem_imm(cc_t *cc, int kind, int ofs, INT32 imm)
{
   const bool is_short = imm >= -128 && imm <= 127;

   op_mem(cc, 0, is_short ? 0x83 : 0x81, kind, ofs);
   if (is_short)
      E8(imm);
   else
      e32(cc, (UINT32)imm);
}

/* @wide: with its sign */
static void store_imm(cc_t *cc, int wide, int ofs, UINT32 imm)
{
   op_mem(cc, wide, 0xC7, 0, ofs);
   e32(cc, imm);
}

static void load_imm(cc_t *cc, int reg, UINT32 imm)
{
   opcode(cc, 0, 0xB8 | (reg & 7), 0, reg);
   e32(cc, imm);
}

static void load_pointer(cc_t *cc, int reg, const void *to)
{
   opcode(cc, 1, 0xB8 | (reg & 7), 0, reg);
   e64(cc, (UINT64)(size_t)to);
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

static void patch(UINT8 *at, const UINT8 *to)
{
   const INT32 distance = (INT32)(to - (at + 4));
   memcpy(at, &distance, 4);
}

static UINT8 *jcc8(cc_t *cc, int cond)
{
   E2(0x70 | cond, 0);
   return cc->p - 1;
}

#define HERE(at)        patch(at, cc->p)
#define HERE8(at)       (*(at) = (UINT8)(cc->p - ((at) + 1)))
#define JMP_TO(to)      patch(jmp(cc), to)

/* To the code that rarely runs, and back from it */
static void swap(cc_t *cc)
{
   UINT8 *p  = cc->p;
   cc->p     = cc->other;
   cc->other = p;
}

/* The arguments but the first are there */
static void call(cc_t *cc, int fn)
{
   E3(0x48, 0x8D, 0x43 | (ARG1 & 7) << 3);                          /* lea arg1, [rbx - BIAS] */
   E8(-BIAS);
   E2(0xFF, 0x15);                                                  /* call [rip + ...] */
   e32(cc, (UINT32)(cc->jit->code + sizeof(fn_t) * fn - (cc->p + 4)));
}

/******************************************************************************
 The CPU's Registers in Ours
******************************************************************************/

static void forget_all(cc_t *cc)
{
   int i;
   for (i = 0; i < NUM_HOSTS; i++)
      cc->s.guest[i] = -1;
}

/* After a call, for the code that goes on as if there had been none. @first: the first one that can be another. */
static void restore(cc_t *cc, int first)
{
   int i;
   for (i = first; i < NUM_HOSTS; i++)
      if (cc->s.guest[i] >= 0)
         LD64(hosts[i], GPR(cc->s.guest[i]));
}

/* After one that is always made */
static void forget_lost(cc_t *cc)
{
   int i;
   for (i = NUM_KEPT; i < NUM_HOSTS; i++)
      cc->s.guest[i] = -1;
}

static int find(cc_t *cc, unsigned n)
{
   int i;
   for (i = 0; i < NUM_HOSTS; i++)
      if (cc->s.guest[i] == (int)n)
      {
         cc->s.used[i] = ++cc->s.now;
         return i;
      }
   return -1;
}

static int take(cc_t *cc, unsigned n)
{
   int i, best = 0;

   for (i = 0; i < NUM_HOSTS; i++)
   {
      if (cc->s.guest[i] < 0)
      {
         best = i;
         break;
      }
      if (cc->s.used[i] < cc->s.used[best])
         best = i;
   }
   cc->s.guest[best] = (int)n;
   cc->s.used[best]  = ++cc->s.now;
   return best;
}

/* The register of ours that has r[n]. Two of them at a time stay. */
static int get(cc_t *cc, unsigned n)
{
   int i = find(cc, n);

   if (i < 0)
   {
      i = take(cc, n);
      LD64(hosts[i], GPR(n));
   }
   return hosts[i];
}

/* What an instruction gives: in @reg, of 32 bits that are to be extended or of 64 */
static void put(cc_t *cc, unsigned n, int reg, bool is_word)
{
   int i;

   if (!n)
      return;
   cc->s.known &= ~(1u << n);
   i = find(cc, n);
   if (i < 0)
      i = take(cc, n);
   op_reg(cc, 1, is_word ? MOVSXD : MOV, hosts[i], reg);
   ST64(GPR(n), hosts[i]);
}

/* Of 32 bits, extended */
static void put_imm(cc_t *cc, unsigned n, UINT32 v)
{
   int i;

   if (!n)
      return;
   i = find(cc, n);
   if (i >= 0)
      cc->s.guest[i] = -1;
   cc->s.known   |= 1u << n;
   cc->s.value[n] = (INT32)v;
   store_imm(cc, 1, GPR(n), v);
}

#define KNOWN(n)  (cc->s.known >> (n) & 1)
#define VALUE(n)  (cc->s.value[n])

/******************************************************************************
 Ways Out
******************************************************************************/

/* cpu->cycles as they are before the instruction. rax stays. */
static void store_cycles(cc_t *cc)
{
   E3(0x44, 0x8B, 0x9B);                                            /* mov r11d, [stop] */
   e32(cc, (UINT32)OFS(stop));
   E4(0x46, 0x8D, 0x9C, 0x1D);                                      /* lea r11d, [rbp + r11 - done] */
   e32(cc, (UINT32)-cc->s.cycles);
   ST32(OFS(cycles), R11);
}

static void spoil(cc_t *cc)
{
   if (!cc->s.spoiled)
      store_imm(cc, 0, OFS(idle.spoiled), 1);
   cc->s.spoiled = true;
}

/* Where it goes on after the instruction */
static void store_next_pc(cc_t *cc)
{
   if (!cc->s.slot)
      store_imm(cc, 0, OFS(pc), cc->pc + 4);
   else if (!cc->s.to_register)
      store_imm(cc, 0, OFS(pc), cc->s.target);
   else
   {
      LD32(RAX, OFS(jit_target));
      ST32(OFS(pc), RAX);
   }
}

/* After an instruction that was done by a function: the loop is left if something wants that. cpu->cycles is not
 * to change but for it. */
static UINT8 *stopped(cc_t *cc)
{
   op_mem_imm(cc, I_CMP, OFS(stop), R4650_LEAVE);
   return jcc(cc, CC_E);
}

static void leave_after(cc_t *cc)
{
   op_mem_imm(cc, I_SUB, OFS(cycles), 1);
   store_next_pc(cc);
   JMP_TO(cc->jit->exit_pc);
}

/* The interpreter does the instruction, and the block ends with it */
static void step_out(cc_t *cc)
{
   store_cycles(cc);
   if (cc->s.slot)
   {
      store_imm(cc, 0, OFS(pc), cc->pc);
      if (cc->s.to_register)
      {
         LD32(RAX, OFS(jit_target));
         ST32(OFS(next_pc), RAX);
      }
      else
         store_imm(cc, 0, OFS(next_pc), cc->s.target);
      op_mem(cc, 0, 0xC6, 0, OFS(in_delay));                        /* mov byte [...], 1 */
      E8(1);
      call(cc, FN_STEP);
   }
   else
   {
      load_imm(cc, ARG2, cc->pc);
      call(cc, FN_STEP_IN_BLOCK);
   }
   JMP_TO(cc->jit->exit_raw);
}

/* The interpreter does it, and the block goes on */
static void step_over(cc_t *cc)
{
   if (cc->s.slot)
   {
      step_out(cc);
      cc->done = true;
      return;
   }
   store_cycles(cc);
   load_imm(cc, ARG2, cc->pc);
   call(cc, FN_STEP_IN_BLOCK);
   E2(0x85, 0xC0);                                                  /* test eax, eax */
   patch(jcc(cc, CC_E), cc->jit->exit_raw);
   forget_all(cc);
   cc->s.known   = 1;
   cc->s.spoiled = false;
}

static int find_block(const jit_t *j, UINT32 key)
{
   int i = j->block_of[HASH(key)];
   while (i >= 0 && j->blocks[i].key != key)
      i = j->blocks[i].next;
   return i;
}

/* The cycles so far are those of the whole way */
static void count(cc_t *cc)
{
   if (cc->s.cycles > cc->most)
      cc->most = cc->s.cycles;
   op_imm(cc, 0, I_SUB, RBP, cc->s.cycles);
}

static void go_to(cc_t *cc, UINT32 target)
{
   jit_t *j         = cc->jit;
   const UINT32 key = target | cc->mode;
   const int i      = find_block(j, key);
   UINT8 *site;

   count(cc);
   site = jmp(cc);
   if (i >= 0)
      patch(site, j->blocks[i].code);
   else
   {
      link_t *link = &j->links[j->num_links];
      link->site   = site;
      link->key    = key;
      link->next   = j->links_of[HASH(key)];
      j->links_of[HASH(key)] = j->num_links++;
      swap(cc);
      HERE(site);
      store_imm(cc, 0, OFS(pc), target);
      JMP_TO(j->exit_cycles);
      swap(cc);
   }
}

static void go_to_register(cc_t *cc)
{
   jit_t *j = cc->jit;
   UINT8 *unaligned, *unknown;

   count(cc);
   LD32(RAX, OFS(jit_target));
   E2(0xA8, 3);                                                     /* test al, 3 */
   unaligned = jcc(cc, CC_NE);
   MOV32(RCX, RAX);
   SHIFT_BY(0, S_SHR, RCX, 2);
   op_imm(cc, 0, I_AND, RCX, TARGETS - 1);
   load_pointer(cc, RDX, j->targets);
   if (cc->mode)
      op_imm(cc, 0, I_OR, RAX, (INT32)cc->mode);
   E3(0x3B, 0x04, 0xCA);                                            /* cmp eax, [rdx + rcx * 8] */
   unknown = jcc(cc, CC_NE);
   E4(0x8B, 0x44, 0xCA, 4);                                         /* mov eax, [rdx + rcx * 8 + 4] */
   load_pointer(cc, RCX, j->code);
   op_reg(cc, 1, ADD, RAX, RCX);
   E2(0xFF, 0xE0);                                                  /* jmp rax */

   swap(cc);
   HERE(unaligned);
   HERE(unknown);
   LD32(RAX, OFS(jit_target));
   ST32(OFS(pc), RAX);
   JMP_TO(j->exit_cycles);
   swap(cc);
}

/******************************************************************************
 Memory
******************************************************************************/

#define RS     ((cc->op >> 21) & 31)
#define RT     ((cc->op >> 16) & 31)
#define RD     ((cc->op >> 11) & 31)
#define SHIFT  ((cc->op >> 6) & 31)
#define SIMM   ((INT32)(INT16)cc->op)
#define UIMM   (cc->op & 0xFFFF)

/* Where a number of the FPU is, and the half of it that a single is in */
#define FPR64(n)  (OFS(f) + 8 * (int)(cc->mode & KEY_FR ? (n) : (n) & ~1u))
#define FPR32(n)  (cc->mode & KEY_FR ? FPR64(n) : FPR64(n) + 4 * (int)((n) & 1))

static UINT32 mask_of(UINT32 kind)
{
   switch (kind)
   {
      case 0x20: case 0x24: case 0x28:             return 0;
      case 0x21: case 0x25: case 0x29:             return 1;
      case 0x35: case 0x37: case 0x3D: case 0x3F:  return 7;
      default:                                     return 3;
   }
}

static bool is_store(UINT32 kind)
{
   return kind == 0x28 || kind == 0x29 || kind == 0x2B || kind == 0x39 || kind == 0x3D || kind == 0x3F;
}

/* eax = the address, and rdx = its page */
static void find_page(cc_t *cc, int pages, UINT32 align, UINT8 **unaligned, UINT8 **outside)
{
   const int base = get(cc, RS);

   if (SIMM)
   {
      opcode(cc, 0, 0x8D, RAX, base);                               /* lea eax, [base + simm] */
      E8(0x80 | (base & 7));
      if ((base & 7) == RSP)
         E8(0x24);
      e32(cc, (UINT32)SIMM);
   }
   else
      MOV32(RAX, base);
   E8(0x25);                                                        /* and eax, mask */
   e32(cc, cc->cpu->mask);
   *unaligned = NULL;
   if (align)
   {
      E2(0xA8, align);                                              /* test al, align */
      *unaligned = jcc(cc, CC_NE);
   }
   MOV32(RDX, RAX);
   SHIFT_BY(0, S_SHR, RDX, 16);
   E4(0x48, 0x8B, 0x94, 0xD3);                                      /* mov rdx, [rbx + rdx * 8 + pages] */
   e32(cc, (UINT32)pages);
   E3(0x48, 0x85, 0xD2);                                            /* test rdx, rdx */
   *outside   = jcc(cc, CC_E);
}

/* The interpreter's function for a load, of the address in eax. rax is what the register is to have. */
static void load_outside(cc_t *cc)
{
   store_cycles(cc);
   MOV32(ARG2, RAX);
   load_imm(cc, ARG3, cc->op);
   call(cc, FN_LOAD);
}

/* Where the value of a load goes that is in rax, if the loop is left. Flags don't matter. */
static void leave_with_load(cc_t *cc)
{
   const UINT32 kind = cc->op >> 26;

   if (kind == 0x31)
      ST32(FPR32(RT), RAX);
   else if (kind == 0x35)
      ST64(FPR64(RT), RAX);
   else if (RT)
      ST64(GPR(RT), RAX);
   leave_after(cc);
}

/* mov, movzx or movsxd reg, [rdx + rax] */
static void load_at(cc_t *cc, int wide, int op)
{
   opcode(cc, wide, op, RAX, 0);
   E2(0x04, 0x02);
}

static void load(cc_t *cc)
{
   const UINT32 kind  = cc->op >> 26;
   const UINT32 align = mask_of(kind);
   const UINT32 addr  = ((UINT32)VALUE(RS) + (UINT32)SIMM) & cc->cpu->mask;
   UINT8 *unaligned   = NULL;
   UINT8 *outside     = NULL;
   UINT8 *stop;

   if (KNOWN(RS) && (addr & align))
   {
      step_over(cc);
      return;
   }
   if (KNOWN(RS) && !cc->cpu->read_page[addr >> 16])
   {
      load_imm(cc, RAX, addr);
      load_outside(cc);
      forget_lost(cc);
      stop = stopped(cc);
      swap(cc);
      HERE(stop);
      leave_with_load(cc);
      swap(cc);
   }
   else
   {
      if (KNOWN(RS))
      {
         load_imm(cc, RAX, addr & 0xFFFF);
         load_pointer(cc, RDX, cc->cpu->read_page[addr >> 16]);
      }
      else
      {
         find_page(cc, OFS(read_page), align, &unaligned, &outside);
         op_reg(cc, 0, MOVZX16, RAX, RAX);
      }
      if (align == 0)
         E2(0x34, 3);                                               /* xor al, 3 */
      else if (align == 1)
         E2(0x34, 2);
      switch (kind)
      {
         case 0x20: load_at(cc, 1, MOVSX8);  break;
         case 0x24: load_at(cc, 0, MOVZX8);  break;
         case 0x21: load_at(cc, 1, MOVSX16); break;
         case 0x25: load_at(cc, 0, MOVZX16); break;
         case 0x23: load_at(cc, 1, MOVSXD);  break;
         case 0x35: case 0x37:
            load_at(cc, 1, MOV);
            E4(0x48, 0xC1, 0xC0, 32);                               /* rol rax, 32 */
            break;
         default:   load_at(cc, 0, MOV);     break;
      }
      if (outside)
      {
         UINT8 *back = cc->p;

         swap(cc);
         HERE(outside);
         load_outside(cc);
         stop = stopped(cc);
         restore(cc, NUM_KEPT);
         JMP_TO(back);
         HERE(stop);
         leave_with_load(cc);
         if (unaligned)
         {
            HERE(unaligned);
            step_out(cc);
         }
         swap(cc);
      }
   }
   if (kind == 0x31)
      ST32(FPR32(RT), RAX);
   else if (kind == 0x35)
      ST64(FPR64(RT), RAX);
   else
      put(cc, RT, RAX, false);
}

/* The function for a store, of the address in eax and the value in @value */
static void store_outside(cc_t *cc, int value)
{
   store_cycles(cc);
   MOV64(ARG3, value);
   MOV32(ARG2, RAX);
   load_imm(cc, ARG4, cc->op);
   call(cc, FN_STORE);
}

/* op reg, [rdx + rcx], or the other way round. Registers of 8 bits need a prefix. */
static void store_at(cc_t *cc, int wide, int op, int reg)
{
   if (op == 0x88 || op == 0x1B6)
   {
      E8(0x40 | (reg >> 3) << 2);
      if (op >= 0x100)
         E8(0x0F);
      E8(op);
   }
   else
      opcode(cc, wide, op, reg, 0);
   E2(0x04 | (reg & 7) << 3, 0x0A);
}

static void store(cc_t *cc)
{
   const UINT32 kind  = cc->op >> 26;
   const UINT32 align = mask_of(kind);
   const UINT32 addr  = ((UINT32)VALUE(RS) + (UINT32)SIMM) & cc->cpu->mask;
   UINT8 *unaligned   = NULL;
   UINT8 *outside     = NULL;
   UINT8 *stop, *in_block;
   int value          = RCX;

   if (KNOWN(RS) && (addr & align))
   {
      step_over(cc);
      return;
   }
   /* The value of an FPU register is loaded where the page has been found */
   if (kind < 0x39 || kind == 0x3F)
      value = get(cc, RT);
   if (KNOWN(RS) && !cc->cpu->write_page[addr >> 16])
   {
      if (kind == 0x39)
         LD32(RCX, FPR32(RT));
      else if (kind == 0x3D)
         LD64(RCX, FPR64(RT));
      load_imm(cc, RAX, addr);
      store_outside(cc, value);
      forget_lost(cc);
      cc->s.spoiled = true;
      stop = stopped(cc);
      swap(cc);
      HERE(stop);
      leave_after(cc);
      swap(cc);
      return;
   }
   if (KNOWN(RS))
   {
      load_imm(cc, RAX, addr);
      load_pointer(cc, RDX, cc->cpu->write_page[addr >> 16]);
   }
   else
      find_page(cc, OFS(write_page), align, &unaligned, &outside);
   op_reg(cc, 0, MOVZX16, RCX, RAX);
   if (align == 0)
      E3(0x80, 0xF1, 3);                                            /* xor cl, 3 */
   else if (align == 1)
      E3(0x80, 0xF1, 2);
   if (align == 7)
   {
      if (kind == 0x3F)
         MOV64(R11, value);
      else
         LD64(R11, FPR64(RT));
      E4(0x49, 0xC1, 0xC3, 32);                                     /* rol r11, 32 */
      store_at(cc, 1, STORE, R11);
      if (!cc->s.spoiled)
         store_imm(cc, 0, OFS(idle.spoiled), 1);
   }
   else
   {
      const int source = kind == 0x39 ? R11 : value;

      if (kind == 0x39)
         LD32(R11, FPR32(RT));
      if (!cc->s.spoiled)
      {
         if (kind == 0x39)
         {
            /* What was there is the one that is lost: r11 = old ^ new, and then new again */
            store_at(cc, 0, XOR, R11);
            op_mem(cc, 0, 0x09, R11, OFS(idle.spoiled));            /* or [spoiled], r11d */
            LD32(R11, FPR32(RT));
         }
         else
         {
            store_at(cc, 0, align == 0 ? MOVZX8 : align == 1 ? MOVZX16 : MOV, R11);
            op_reg(cc, 0, XOR, R11, value);
            if (align == 0)
               E4(0x45, 0x0F, 0xB6, 0xDB);                          /* movzx r11d, r11b */
            else if (align == 1)
               E4(0x45, 0x0F, 0xB7, 0xDB);
            op_mem(cc, 0, 0x09, R11, OFS(idle.spoiled));
         }
      }
      if (align == 1)
         E8(0x66);
      store_at(cc, 0, align == 0 ? 0x88 : STORE, source);
   }
   /* Has it been a program? */
   MOV32(RCX, RAX);
   SHIFT_BY(0, S_SHR, RCX, LINE_SHIFT);
   E4(0x66, 0x41, 0x83, 0x3C);                                      /* cmp word [r15 + rcx * 2], 0 */
   E2(0x4F, 0);
   in_block = jcc(cc, CC_NE);
   {
      UINT8 *back = cc->p;

      swap(cc);
      HERE(in_block);
      store_cycles(cc);
      MOV32(ARG2, RAX);
      load_imm(cc, ARG3, align + 1);
      call(cc, FN_WRITTEN);
      stop = stopped(cc);
      restore(cc, NUM_KEPT);
      JMP_TO(back);
      if (outside)
      {
         UINT8 *stop2;
         HERE(outside);
         if (kind == 0x39)
            LD32(RCX, FPR32(RT));
         else if (kind == 0x3D)
            LD64(RCX, FPR64(RT));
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
         step_out(cc);
      }
      swap(cc);
   }
   if (align == 7)
      cc->s.spoiled = true;
}

/******************************************************************************
 The FPU
******************************************************************************/

enum
{
   X_LOAD = 0x10, X_STORE = 0x11, X_CVTI2 = 0x2A, X_CVTT = 0x2C, X_CVT2I = 0x2D, X_UCOMI = 0x2E, X_SQRT = 0x51, X_ADD = 0x58,
   X_MUL = 0x59, X_CVT = 0x5A, X_SUB = 0x5C, X_DIV = 0x5E, X_MOVD_FROM = 0x7E
};

/* op xmm, [rbx + ofs]. @prefix: F3 or F2, 66, or 0 */
static void x_mem(cc_t *cc, int prefix, int op, int reg, int ofs)
{
   if (prefix)
      E8(prefix);
   op_mem(cc, 0, 0x100 | op, reg, ofs);
}

static void x_reg(cc_t *cc, int prefix, int wide, int op, int reg, int src)
{
   if (prefix)
      E8(prefix);
   op_reg(cc, wide, 0x100 | op, reg, src);
}

/* A result in xmm0, that can be too small */
static void put_result(cc_t *cc, bool is_double, unsigned fd)
{
   UINT8 *tiny, *back, *zero;

   x_reg(cc, 0x66, is_double, X_MOVD_FROM, 0, RAX);                 /* movd eax or movq rax, xmm0 */
   if (is_double)
   {
      MOV64(RCX, RAX);
      SHIFT_BY(1, S_SHR, RCX, 52);
      E2(0xF7, 0xC1);                                               /* test ecx, 7FF */
      e32(cc, 0x7FF);
   }
   else
   {
      E8(0xA9);                                                     /* test eax, 7F800000 */
      e32(cc, 0x7F800000);
   }
   tiny = jcc(cc, CC_E);
   back  = cc->p;
   swap(cc);
   HERE(tiny);
   MOV64(RCX, RAX);
   op_reg(cc, is_double, ADD, RCX, RCX);
   zero  = jcc(cc, CC_E);
   MOV64(ARG2, RAX);
   call(cc, is_double ? FN_FLUSH64 : FN_FLUSH32);
   restore(cc, NUM_KEPT);
   HERE(zero);
   JMP_TO(back);
   swap(cc);
   if (is_double)
      ST64(FPR64(fd), RAX);
   else
      ST32(FPR32(fd), RAX);
}

static void compare(cc_t *cc, bool is_double)
{
   const unsigned condition = cc->op & 7;
   const bool swapped       = condition == 4 || condition == 6;
   const unsigned first     = swapped ? RT : RD;
   const unsigned second    = swapped ? RD : RT;

   if (!condition)
   {
      op_mem_imm(cc, I_AND, FCR31, ~0x800000);
      return;
   }
   if (is_double)
   {
      x_mem(cc, 0xF2, X_LOAD, 0, FPR64(first));
      x_mem(cc, 0x66, X_UCOMI, 0, FPR64(second));
   }
   else
   {
      x_mem(cc, 0xF3, X_LOAD, 0, FPR32(first));
      x_mem(cc, 0, X_UCOMI, 0, FPR32(second));
   }
   switch (condition)
   {
      case 1: SETCC(CC_P, RAX);  break;
      case 2:
         SETCC(CC_NP, RAX);
         SETCC(CC_E, RCX);
         E2(0x20, 0xC8);                                            /* and al, cl */
         break;
      case 3: SETCC(CC_E, RAX);  break;
      case 4: SETCC(CC_A, RAX);  break;                             /* of the swapped ones */
      case 5: SETCC(CC_B, RAX);  break;
      case 6: SETCC(CC_AE, RAX); break;
      default: SETCC(CC_BE, RAX); break;
   }
   op_reg(cc, 0, MOVZX8, RAX, RAX);
   SHIFT_BY(0, S_SHL, RAX, 23);
   LD32(RCX, FCR31);
   op_imm(cc, 0, I_AND, RCX, ~0x800000);
   op_reg(cc, 0, OR, RCX, RAX);
   ST32(FCR31, RCX);
}

/* By the interpreter's function, which can have any register of the FPU and RT as the result */
static void compute(cc_t *cc)
{
   load_imm(cc, ARG2, cc->op);
   call(cc, FN_COMPUTE);
}

/* To an integer, as Status says or to the nearest or towards 0 */
static void to_integer(cc_t *cc, bool is_double, bool is_long, unsigned mode, unsigned fd)
{
   UINT8 *other = NULL;

   if (mode == 4)
   {
      op_mem(cc, 0, 0xF7, 0, FCR31);                                /* test dword [fcr31], 3 */
      e32(cc, 3);
      other = jcc(cc, CC_NE);
   }
   E8(is_double ? 0xF2 : 0xF3);
   op_mem(cc, 1, 0x100 | (mode == 1 ? X_CVTT : X_CVT2I), RAX, is_double ? FPR64(RD) : FPR32(RD));
   if (is_long)
      ST64(FPR64(fd), RAX);
   else
      ST32(FPR32(fd), RAX);
   if (other)
   {
      UINT8 *back = cc->p;
      swap(cc);
      HERE(other);
      compute(cc);
      restore(cc, NUM_KEPT);
      JMP_TO(back);
      swap(cc);
   }
}

static void fpu(cc_t *cc)
{
   const unsigned fs       = RD;
   const unsigned fd       = SHIFT;
   const unsigned format   = RS;
   const unsigned function = cc->op & 0x3F;
   const bool is_double    = format == 0x11;
   int operation           = 0;

   if (!(cc->mode & KEY_CU1))
   {
      step_over(cc);
      return;
   }
   spoil(cc);
   switch (format)
   {
      case 0x00:                                                    /* MFC1 */
         LD32(RAX, FPR32(fs));
         put(cc, RT, RAX, true);
         return;
      case 0x01:                                                    /* DMFC1 */
         LD64(RAX, FPR64(fs));
         put(cc, RT, RAX, false);
         return;
      case 0x02:                                                    /* CFC1 */
         if (fs != 31)
            break;
         LD32(RAX, FCR31);
         put(cc, RT, RAX, true);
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
            compare(cc, is_double);
            return;
         }
         switch (function)
         {
            case 0x00: operation = X_ADD; break;
            case 0x01: operation = X_SUB; break;
            case 0x02: operation = X_MUL; break;
            case 0x03: operation = X_DIV; break;
         }
         if (operation)
         {
            const int prefix = is_double ? 0xF2 : 0xF3;

            x_mem(cc, prefix, X_LOAD, 0, is_double ? FPR64(fs) : FPR32(fs));
            x_mem(cc, prefix, operation, 0, is_double ? FPR64(RT) : FPR32(RT));
            put_result(cc, is_double, fd);
            return;
         }
         switch (function)
         {
            case 0x04:                                              /* SQRT */
               x_mem(cc, is_double ? 0xF2 : 0xF3, X_SQRT, 0, is_double ? FPR64(fs) : FPR32(fs));
               x_mem(cc, is_double ? 0xF2 : 0xF3, X_STORE, 0, is_double ? FPR64(fd) : FPR32(fd));
               return;
            case 0x05: case 0x07:                                   /* ABS, NEG */
               if (is_double)
               {
                  LD64(RAX, FPR64(fs));
                  E3(0x48, 0x0F, 0xBA);                             /* btr or btc rax, 63 */
                  E2(function == 0x05 ? 0xF0 : 0xF8, 63);
                  ST64(FPR64(fd), RAX);
               }
               else
               {
                  LD32(RAX, FPR32(fs));
                  E2(0x0F, 0xBA);
                  E2(function == 0x05 ? 0xF0 : 0xF8, 31);
                  ST32(FPR32(fd), RAX);
               }
               return;
            case 0x06:                                              /* MOV */
               if (is_double)
               {
                  LD64(RAX, FPR64(fs));
                  ST64(FPR64(fd), RAX);
               }
               else
               {
                  LD32(RAX, FPR32(fs));
                  ST32(FPR32(fd), RAX);
               }
               return;
            case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F:
               if ((function & 3) > 1)
               {
                  compute(cc);
                  forget_lost(cc);
               }
               else
                  to_integer(cc, is_double, function < 0x0C, function & 3, fd);
               return;
            case 0x20:
               if (!is_double)
                  break;
               x_mem(cc, 0xF2, X_CVT, 0, FPR64(fs));                /* CVT.S.D */
               put_result(cc, false, fd);
               return;
            case 0x21:
               if (is_double)
                  break;
               x_mem(cc, 0xF3, X_CVT, 0, FPR32(fs));                /* CVT.D.S */
               x_mem(cc, 0xF2, X_STORE, 0, FPR64(fd));
               return;
            case 0x24: case 0x25:                                   /* CVT.W, CVT.L */
               to_integer(cc, is_double, function == 0x25, 4, fd);
               return;
         }
         break;
      case 0x14: case 0x15:
         if (function != 0x20 && function != 0x21)
            break;
         E3(0x0F, 0x57, 0xC0);                                      /* xorps xmm0, xmm0 */
         E8(function == 0x21 ? 0xF2 : 0xF3);
         op_mem(cc, format == 0x15, 0x100 | X_CVTI2, 0, format == 0x15 ? FPR64(fs) : FPR32(fs));
         if (function == 0x21)
            x_mem(cc, 0xF2, X_STORE, 0, FPR64(fd));
         else
            x_mem(cc, 0xF3, X_STORE, 0, FPR32(fd));
         return;
   }
   step_over(cc);
}

/******************************************************************************
 Integers
******************************************************************************/

/* rd = rs op rt */
static void arithmetic(cc_t *cc, int wide, int op)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);

   if (!RD)
      return;
   op_reg(cc, wide, MOV, RAX, a);
   op_reg(cc, wide, op, RAX, b);
   put(cc, RD, RAX, !wide);
}

/* The same, but the interpreter does it if it overflows */
static void checked(cc_t *cc, int wide, int op)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);
   UINT8 *over;

   op_reg(cc, wide, MOV, RAX, a);
   op_reg(cc, wide, op, RAX, b);
   over = jcc(cc, CC_O);
   swap(cc);
   HERE(over);
   step_out(cc);
   swap(cc);
   put(cc, RD, RAX, !wide);
}

static void shift(cc_t *cc, int wide, int kind, int n)
{
   const int b = get(cc, RT);

   if (!RD)
      return;
   op_reg(cc, wide, MOV, RAX, b);
   if (n)
      SHIFT_BY(wide, kind, RAX, n);
   put(cc, RD, RAX, !wide);
}

static void shift_by_register(cc_t *cc, int wide, int kind)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);

   MOV32(RCX, a);
   op_reg(cc, wide, MOV, RAX, b);
   SHIFT_CL(wide, kind, RAX);
   put(cc, RD, RAX, !wide);
}

/* HI and LO from rax */
static void put_product(cc_t *cc)
{
   op_reg(cc, 1, MOVSXD, RCX, RAX);
   SHIFT_BY(1, S_SAR, RAX, 32);
   ST64(OFS(lo), RCX);
   ST64(OFS(hi), RAX);
}

/* rax = rs * rt, of 32 bits each */
static void product(cc_t *cc, bool is_signed)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);

   op_reg(cc, is_signed, is_signed ? MOVSXD : MOV, RAX, a);
   op_reg(cc, is_signed, is_signed ? MOVSXD : MOV, RCX, b);
   op_reg(cc, 1, IMUL, RAX, RCX);
}

/* With numbers of 64 bits, for which the one that has no answer in 32 is not special */
static void divide(cc_t *cc, bool is_signed)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);
   UINT8 *by_zero;

   op_reg(cc, is_signed, is_signed ? MOVSXD : MOV, RCX, b);
   E2(0x85, 0xC9);                                                  /* test ecx, ecx */
   by_zero = jcc8(cc, CC_E);
   op_reg(cc, is_signed, is_signed ? MOVSXD : MOV, RAX, a);
   if (is_signed)
   {
      E2(0x48, 0x99);                                               /* cqo */
      E3(0x48, 0xF7, 0xF9);                                         /* idiv rcx */
   }
   else
   {
      E2(0x31, 0xD2);                                               /* xor edx, edx */
      E2(0xF7, 0xF1);                                               /* div ecx */
   }
   op_reg(cc, 1, MOVSXD, RAX, RAX);
   op_reg(cc, 1, MOVSXD, RDX, RDX);
   ST64(OFS(lo), RAX);
   ST64(OFS(hi), RDX);
   HERE8(by_zero);
}

/* rd = rs < rt */
static void set_if(cc_t *cc, int cond)
{
   const int a = get(cc, RS);
   const int b = get(cc, RT);

   op_reg(cc, 1, CMP, a, b);
   SETCC(cond, RAX);
   op_reg(cc, 0, MOVZX8, RAX, RAX);
   put(cc, RD, RAX, false);
}

static void special(cc_t *cc)
{
   const unsigned function = cc->op & 0x3F;

   switch (function)
   {
      case 0x00: if (RD) shift(cc, 0, S_SHL, SHIFT); break;         /* SLL, and NOP */
      case 0x02: shift(cc, 0, S_SHR, SHIFT); break;
      case 0x03: shift(cc, 0, S_SAR, SHIFT); break;
      case 0x04: shift_by_register(cc, 0, S_SHL); break;
      case 0x06: shift_by_register(cc, 0, S_SHR); break;
      case 0x07: shift_by_register(cc, 0, S_SAR); break;
      case 0x0F: break;                                             /* SYNC */
      case 0x10:                                                    /* MFHI */
         LD64(RAX, OFS(hi));
         put(cc, RD, RAX, false);
         break;
      case 0x11: ST64(OFS(hi), get(cc, RS)); break;
      case 0x12:                                                    /* MFLO */
         LD64(RAX, OFS(lo));
         put(cc, RD, RAX, false);
         break;
      case 0x13: ST64(OFS(lo), get(cc, RS)); break;
      case 0x14: shift_by_register(cc, 1, S_SHL); break;
      case 0x16: shift_by_register(cc, 1, S_SHR); break;
      case 0x17: shift_by_register(cc, 1, S_SAR); break;
      case 0x18: case 0x19:                                         /* MULT, MULTU */
         product(cc, function == 0x18);
         put_product(cc);
         break;
      case 0x1A: case 0x1B:
         divide(cc, function == 0x1A);
         break;
      case 0x1C: case 0x1D:                                         /* DMULT, DMULTU */
         MOV64(RAX, get(cc, RS));
         op_mem(cc, 1, 0xF7, function == 0x1C ? 5 : 4, GPR(RT));
         ST64(OFS(lo), RAX);
         ST64(OFS(hi), RDX);
         break;
      case 0x20: checked(cc, 0, ADD); break;
      case 0x21: arithmetic(cc, 0, ADD); break;
      case 0x22: checked(cc, 0, SUB); break;
      case 0x23: arithmetic(cc, 0, SUB); break;
      case 0x24: arithmetic(cc, 1, AND); break;
      case 0x25: arithmetic(cc, 1, OR); break;
      case 0x26: arithmetic(cc, 1, XOR); break;
      case 0x27:                                                    /* NOR */
      {
         const int a = get(cc, RS);
         const int b = get(cc, RT);
         MOV64(RAX, a);
         op_reg(cc, 1, OR, RAX, b);
         E3(0x48, 0xF7, 0xD0);                                      /* not rax */
         put(cc, RD, RAX, false);
         break;
      }
      case 0x2A: set_if(cc, CC_L); break;
      case 0x2B: set_if(cc, CC_B); break;
      case 0x2C: checked(cc, 1, ADD); break;
      case 0x2D: arithmetic(cc, 1, ADD); break;
      case 0x2E: checked(cc, 1, SUB); break;
      case 0x2F: arithmetic(cc, 1, SUB); break;
      case 0x38: shift(cc, 1, S_SHL, SHIFT); break;
      case 0x3A: shift(cc, 1, S_SHR, SHIFT); break;
      case 0x3B: shift(cc, 1, S_SAR, SHIFT); break;
      case 0x3C: shift(cc, 1, S_SHL, SHIFT + 32); break;
      case 0x3E: shift(cc, 1, S_SHR, SHIFT + 32); break;
      case 0x3F: shift(cc, 1, S_SAR, SHIFT + 32); break;
      default: step_over(cc); break;                                /* traps, DDIV and what there is not */
   }
}

static void immediate(cc_t *cc, int wide, int kind, INT32 imm)
{
   const int a = get(cc, RS);

   if (!RT)
      return;
   op_reg(cc, wide, MOV, RAX, a);
   if (imm)
      op_imm(cc, wide, kind, RAX, imm);
   put(cc, RT, RAX, !wide);
}

static void set_if_immediate(cc_t *cc, int cond)
{
   op_imm(cc, 1, I_CMP, get(cc, RS), SIMM);
   SETCC(cond, RAX);
   op_reg(cc, 0, MOVZX8, RAX, RAX);
   put(cc, RT, RAX, false);
}

/* All but those that jump */
static void instruction(cc_t *cc)
{
   const UINT32 kind = cc->op >> 26;

   switch (kind)
   {
      case 0x00: special(cc); break;
      case 0x08: case 0x18:                                         /* ADDI, DADDI */
      {
         UINT8 *over;
         op_reg(cc, kind == 0x18, MOV, RAX, get(cc, RS));
         op_imm(cc, kind == 0x18, I_ADD, RAX, SIMM);
         over = jcc(cc, CC_O);
         swap(cc);
         HERE(over);
         step_out(cc);
         swap(cc);
         put(cc, RT, RAX, kind == 0x08);
         break;
      }
      case 0x09:                                                    /* ADDIU */
         if (KNOWN(RS))
            put_imm(cc, RT, (UINT32)VALUE(RS) + (UINT32)SIMM);
         else
            immediate(cc, 0, I_ADD, SIMM);
         break;
      case 0x0A: set_if_immediate(cc, CC_L); break;
      case 0x0B: set_if_immediate(cc, CC_B); break;
      case 0x0C:                                                    /* ANDI */
         MOV32(RAX, get(cc, RS));
         op_imm(cc, 0, I_AND, RAX, (INT32)UIMM);
         put(cc, RT, RAX, false);
         break;
      case 0x0D:                                                    /* ORI */
         if (KNOWN(RS))
            put_imm(cc, RT, (UINT32)VALUE(RS) | UIMM);
         else
            immediate(cc, 1, I_OR, (INT32)UIMM);
         break;
      case 0x0E: immediate(cc, 1, I_XOR, (INT32)UIMM); break;
      case 0x0F: put_imm(cc, RT, UIMM << 16); break;
      case 0x11: fpu(cc); break;
      case 0x19:                                                    /* DADDIU */
         immediate(cc, 1, I_ADD, SIMM);
         break;
      case 0x1C:                                                    /* MAD, MADU, MUL */
         switch (cc->op & 0x1F)
         {
            case 0x00: case 0x01:
               product(cc, !(cc->op & 1));
               LD64(RCX, OFS(hi));
               SHIFT_BY(1, S_SHL, RCX, 32);
               LD32(RDX, OFS(lo));
               op_reg(cc, 1, OR, RCX, RDX);
               op_reg(cc, 1, ADD, RAX, RCX);
               put_product(cc);
               break;
            case 0x02:
               product(cc, false);
               put(cc, RD, RAX, true);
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
         if (is_store(kind))
            store(cc);
         else
            load(cc);
         break;
      default: step_over(cc); break;
   }
}

/* Cycles of an instruction */
static int cost_of(UINT32 op)
{
   if (!(op >> 26))
      switch (op & 0x3F)
      {
         case 0x18: case 0x19: return 4;
         case 0x1A: case 0x1B: return 36;
         case 0x1C: case 0x1D: return 8;
         case 0x1E: case 0x1F: return 68;
      }
   else if (op >> 26 == 0x1C && (op & 0x1F) < 3)
      return 4;
   return 1;
}

/******************************************************************************
 Branches
******************************************************************************/

static bool is_jump(UINT32 op)
{
   const UINT32 kind = op >> 26;

   if (!kind)
      return (op & 0x3F) == 0x08 || (op & 0x3F) == 0x09;
   if (kind == 0x01)
      return (op >> 16 & 31) < 4 || ((op >> 16 & 31) >= 0x10 && (op >> 16 & 31) < 0x14);
   if (kind == 0x11)
      return (op >> 21 & 31) == 0x08;
   return (kind >= 0x02 && kind <= 0x07) || (kind >= 0x14 && kind <= 0x17);
}

/* A taken branch back. The interpreter looks at some of them, to see if it is a loop that waits. */
static void check_loop(cc_t *cc)
{
   UINT8 *another, *now, *no_time, *back;

   op_mem_imm(cc, I_CMP, OFS(idle.pc), (INT32)cc->pc);
   another = jcc(cc, CC_NE);
   LD32(RAX, OFS(idle.wait));
   op_imm(cc, 0, I_SUB, RAX, 1);
   now     = jcc(cc, CC_B);
   ST32(OFS(idle.wait), RAX);
   back    = cc->p;
   swap(cc);
   HERE(another);
   HERE(now);
   store_cycles(cc);
   store_imm(cc, 0, OFS(this_pc), cc->pc);
   call(cc, FN_LOOPED);
   E2(0x85, 0xC0);                                                  /* test eax, eax */
   no_time = jcc(cc, CC_E);
   restore(cc, 0);
   LD32(RBP, OFS(cycles));
   op_mem(cc, 0, SUB, RBP, OFS(stop));
   op_imm(cc, 0, I_ADD, RBP, cc->s.cycles);
   JMP_TO(back);
   HERE(no_time);
   store_imm(cc, 0, OFS(pc), cc->pc + 4);
   store_imm(cc, 0, OFS(next_pc), cc->s.target);
   op_mem(cc, 0, 0xC6, 0, OFS(in_delay));
   E8(1);
   op_mem_imm(cc, I_SUB, OFS(cycles), 1);
   JMP_TO(cc->jit->exit_raw);
   swap(cc);
   /* It can have changed them */
   cc->s.known   = 1;
   cc->s.spoiled = false;
}

/* The instruction after the one that jumps. False if the block is left in it. */
static bool delay_slot(cc_t *cc, UINT32 slot)
{
   const UINT32 pc = cc->pc;
   const UINT32 op = cc->op;
   bool goes_on;

   cc->pc     = pc + 4;
   cc->op     = slot;
   cc->s.slot = true;
   if (is_jump(slot))
   {
      step_out(cc);
      cc->done = true;
   }
   else
      instruction(cc);
   goes_on    = !cc->done;
   cc->s.cycles += cost_of(slot);
   if (cc->s.cycles > cc->most)
      cc->most = cc->s.cycles;
   cc->done   = false;
   cc->s.slot = false;
   cc->pc     = pc;
   cc->op     = op;
   return goes_on;
}

/* @slot: the next instruction */
static void jump(cc_t *cc, UINT32 slot)
{
   const UINT32 kind = cc->op >> 26;

   if (!kind)                                                       /* JR, JALR */
   {
      ST32(OFS(jit_target), get(cc, RS));
      if (cc->op & 1)
         put_imm(cc, RD, cc->pc + 8);
      cc->s.cycles++;
      cc->s.to_register = true;
      if (delay_slot(cc, slot))
         go_to_register(cc);
      cc->done = true;
      return;
   }
   if (kind == 0x02 || kind == 0x03)
   {
      cc->s.target = (cc->pc & 0xF0000000) | ((cc->op & 0x03FFFFFF) << 2);
      if (kind == 0x03)
         put_imm(cc, 31, cc->pc + 8);
      else if (cc->s.target <= cc->pc)
         check_loop(cc);
   }
   else
   {
      const UINT32 target  = cc->pc + 4 + ((UINT32)SIMM << 2);
      const unsigned which = RT;
      const bool likely    = kind == 0x01 || kind == 0x11 ? (which & 2) != 0 : kind >= 0x14;
      bool always          = false;
      int cond             = CC_E;             /* to take it */
      UINT8 *not_taken     = NULL;

      switch (kind)
      {
         case 0x01:
            always = (which & 1) && !RS;
            if (!always)
            {
               const int a = get(cc, RS);
               op_reg(cc, 1, 0x85, a, a);      /* test */
            }
            cond   = which & 1 ? CC_NS : CC_S;
            if (which & 0x10)
            {
               /* mov leaves the flags alone */
               put_imm(cc, 31, cc->pc + 8);
            }
            break;
         case 0x11:
            if (!(cc->mode & KEY_CU1))
            {
               step_out(cc);
               cc->done = true;
               return;
            }
            spoil(cc);
            op_mem(cc, 0, 0xF7, 0, FCR31);     /* test dword [fcr31], 800000 */
            e32(cc, 0x800000);
            cond = which & 1 ? CC_NE : CC_E;
            break;
         case 0x04: case 0x05: case 0x14: case 0x15:
            always = !(kind & 1) && RS == RT;
            if (!always)
            {
               const int a = get(cc, RS);
               if (RT)
                  op_reg(cc, 1, CMP, a, get(cc, RT));
               else
                  op_reg(cc, 1, 0x85, a, a);
            }
            cond   = kind & 1 ? CC_NE : CC_E;
            break;
         default:
         {
            const int a = get(cc, RS);
            always = !(kind & 1) && !RS;
            op_reg(cc, 1, 0x85, a, a);
            cond = kind & 1 ? CC_G : CC_LE;
            break;
         }
      }
      cc->s.target = target;
      if (!always)
      {
         cc_t before;

         not_taken    = jcc(cc, cond ^ 1);
         before       = *cc;
         if (target <= cc->pc)
            check_loop(cc);
         cc->s.cycles++;
         if (delay_slot(cc, slot))
            go_to(cc, target);
         cc->s        = before.s;

         HERE(not_taken);
         cc->s.cycles++;
         if (likely)
         {
            if (cc->s.cycles > cc->most)
               cc->most = cc->s.cycles;
            cc->pc += 8;
            return;
         }
         cc->s.target = cc->pc + 8;
         if (!delay_slot(cc, slot))
            cc->done = true;
         cc->pc      += 8;
         return;
      }
      if (target <= cc->pc)
         check_loop(cc);
   }
   cc->s.cycles++;
   if (delay_slot(cc, slot))
      go_to(cc, cc->s.target);
   cc->done = true;
}

/******************************************************************************
 Blocks
******************************************************************************/

static UINT8 *allocate(void)
{
#ifdef _WIN32
   return (UINT8 *)VirtualAlloc(NULL, CODE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#else
   int flags = MAP_PRIVATE | MAP_ANONYMOUS;
   void *code;
#ifdef MAP_JIT
   flags |= MAP_JIT;
#endif
   code = mmap(NULL, CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
   return code == MAP_FAILED ? NULL : (UINT8 *)code;
#endif
}

static void release(UINT8 *code)
{
#ifdef _WIN32
   VirtualFree(code, 0, MEM_RELEASE);
#else
   munmap(code, CODE_SIZE);
#endif
}

static void mark(jit_t *j, UINT32 mask, const block_t *b, bool on)
{
   UINT32 i;

   for (i = 0; i < b->count; i++)
   {
      const UINT32 word = (((b->key & ~3u) + 4 * i) & mask) >> 2;
      if (on)
         j->lines[word >> (LINE_SHIFT - 2)] |= (UINT16)(1 << (word & 15));
      else
         j->lines[word >> (LINE_SHIFT - 2)]  = 0;
   }
}

static void forget(r4650_t *c)
{
   jit_t *j = c->jit;
   int i;

   for (i = 0; i < j->num_blocks; i++)
      mark(j, c->mask, &j->blocks[i], false);
   for (i = 0; i < HASH_SIZE; i++)
      j->block_of[i] = j->links_of[i] = -1;
   for (i = 0; i < TARGETS; i++)
      j->targets[i].key = ~(UINT32)0;
   j->num_blocks = 0;
   j->num_links  = 0;
   j->hot        = j->first;
   j->cold       = j->code + COLD_START;
}

/* NULL if there can't be one */
static const block_t *compile(r4650_t *c, UINT32 key)
{
   const UINT32 start  = key & ~3u;
   const UINT32 *words = c->read_page[(start & c->mask) >> 16];
   jit_t *j            = c->jit;
   block_t *b;
   cc_t here;
   cc_t *cc            = &here;
   UINT8 *cost, *no_time;
   int i, n, index;

   if (!words)
      return NULL;
   if (     j->num_blocks >= MAX_BLOCKS || j->num_links > MAX_LINKS - 4 * MAX_INSTS
         || j->hot > j->code + COLD_START - BLOCK_ROOM || j->cold > j->code + CODE_SIZE - BLOCK_ROOM)
      forget(c);

   index      = j->num_blocks++;
   b          = &j->blocks[index];
   b->key     = key;
   b->code    = j->hot;
   b->next    = j->block_of[HASH(key)];
   j->block_of[HASH(key)]   = index;
   j->targets[TARGET(key)].key  = key;
   j->targets[TARGET(key)].code = (UINT32)(j->hot - j->code);

   memset(cc, 0, sizeof(*cc));
   cc->cpu     = c;
   cc->jit     = j;
   cc->p       = j->hot;
   cc->other   = j->cold;
   cc->mode    = key & 3;
   cc->pc      = start;
   cc->s.known = 1;                          /* r0 is 0 */
   forget_all(cc);

   E2(0x81, 0xFD);                           /* cmp ebp, cost */
   cost        = cc->p;
   e32(cc, 0);
   no_time     = jcc(cc, CC_L);
   swap(cc);
   HERE(no_time);
   store_imm(cc, 0, OFS(pc), start);
   JMP_TO(j->exit_cycles);
   swap(cc);

   for (n = 0; !cc->done; n++)
   {
      const UINT32 at = (cc->pc & 0xFFFF) >> 2;

      if (n >= MAX_INSTS || (n && !at))
      {
         go_to(cc, cc->pc);
         break;
      }
      cc->op = words[at];
      if (!is_jump(cc->op))
      {
         instruction(cc);
         cc->s.cycles += cost_of(cc->op);
         cc->pc       += 4;
      }
      else if (at == 0x3FFF)                 /* its delay slot can be anywhere */
      {
         step_out(cc);
         cc->pc       += 4;
         break;
      }
      else
      {
         const bool ended = cc->pc + 8 == (start & 0xFFFF0000) + 0x10000;
         const UINT32 pc  = cc->pc;
         jump(cc, words[at + 1]);
         if (cc->done)
            cc->pc = pc + 8;
         else if (ended)
         {
            go_to(cc, cc->pc);
            break;
         }
      }
   }
   if (cc->s.cycles > cc->most)
      cc->most = cc->s.cycles;
   memcpy(cost, &cc->most, 4);
   b->cost  = cc->most;
   b->count = (cc->pc - start) >> 2;
   mark(j, c->mask, b, true);
   j->hot   = cc->p;
   j->cold  = cc->other;

   /* Those that want to come here. The list is of a hash, so that others stay in it. */
   {
      int *link = &j->links_of[HASH(key)];
      while ((i = *link) >= 0)
      {
         if (j->links[i].key == key)
         {
            patch(j->links[i].site, b->code);
            *link = j->links[i].next;
         }
         else
            link = &j->links[i].next;
      }
   }
   return b;
}

/******************************************************************************
 Interface
******************************************************************************/

#ifdef _WIN32
/* What Windows has to know to get from any place in the buffer to the function that entered it: all of the code has the
 * stack as the way in leaves it. The debugger, crash dumps and exceptions go by this. */
typedef struct
{
   RUNTIME_FUNCTION function;
   UINT8 version;
   UINT8 prolog_size;
   UINT8 code_count;
   UINT8 frame;
   UINT8 codes[10][2];                       /* where the instruction ends, what it does */
} unwind_t;
#endif

#define UNWIND_AT    1024                    /* in the buffer, */
#define FIRST_BLOCK  4096                    /* and what comes after all that is not blocks */

static void begin(jit_t *j)
{
   static const UINT8 enter_code[] =
   {
      0x53,                                  /* push rbx */
      0x55,                                  /* push rbp */
      0x56,                                  /* push rsi */
      0x57,                                  /* push rdi */
      0x41, 0x54,                            /* push r12 */
      0x41, 0x55,                            /* push r13 */
      0x41, 0x56,                            /* push r14 */
      0x41, 0x57,                            /* push r15 */
      0x48, 0x83, 0xEC, 0x28,                /* sub rsp, 40 */
#ifdef JIT_WIN64
      0x48, 0x8D, 0x99, BIAS, 0, 0, 0,       /* lea rbx, [rcx + BIAS] */
      0x48, 0x89, 0xD0,                      /* mov rax, rdx */
      0x4D, 0x89, 0xC7                       /* mov r15, r8 */
#else
      0x48, 0x8D, 0x9F, BIAS, 0, 0, 0,       /* lea rbx, [rdi + BIAS] */
      0x48, 0x89, 0xF0,                      /* mov rax, rsi */
      0x49, 0x89, 0xD7                       /* mov r15, rdx */
#endif
   };
   static const UINT8 exit_code[] =
   {
      0x48, 0x83, 0xC4, 0x28,                /* add rsp, 40 */
      0x41, 0x5F,                            /* pop r15 */
      0x41, 0x5E,                            /* pop r14 */
      0x41, 0x5D,                            /* pop r13 */
      0x41, 0x5C,                            /* pop r12 */
      0x5F,                                  /* pop rdi */
      0x5E,                                  /* pop rsi */
      0x5D,                                  /* pop rbp */
      0x5B,                                  /* pop rbx */
      0xC3                                   /* ret */
   };
   fn_t *table = (fn_t *)j->code;
   cc_t here;
   cc_t *cc    = &here;

   memset(cc, 0, sizeof(*cc));
   table[FN_STEP]          = (fn_t)x_step;
   table[FN_STEP_IN_BLOCK] = (fn_t)x_step_in_block;
   table[FN_LOOPED]        = (fn_t)x_looped;
   table[FN_COMPUTE]       = (fn_t)x_compute;
   table[FN_FLUSH32]       = (fn_t)x_flush32;
   table[FN_FLUSH64]       = (fn_t)x_flush64;
   table[FN_LOAD]          = (fn_t)x_load;
   table[FN_STORE]         = (fn_t)x_store;
   table[FN_WRITTEN]       = (fn_t)x_written;

   cc->jit = j;
   cc->p   = j->code + sizeof(fn_t) * FN_COUNT;
#ifdef _WIN32
   {
      static const UINT8 codes[10][2] =
      {
         { 16, (40 / 8 - 1) << 4 | 2 },      /* sub rsp, 40 */
         { 12, 15 << 4 },                    /* push r15 */
         { 10, 14 << 4 },                    /* push r14 */
         { 8, 13 << 4 },                     /* push r13 */
         { 6, 12 << 4 },                     /* push r12 */
         { 4, 7 << 4 },                      /* push rdi */
         { 3, 6 << 4 },                      /* push rsi */
         { 2, 5 << 4 },                      /* push rbp */
         { 1, 3 << 4 },                      /* push rbx */
         { 0, 0 }
      };
      unwind_t *unwind = (unwind_t *)(j->code + UNWIND_AT);

      unwind->version     = 1;
      unwind->prolog_size = 16;
      unwind->code_count  = 9;
      unwind->frame       = 0;
      memcpy(unwind->codes, codes, sizeof(codes));
      unwind->function.BeginAddress = (DWORD)(cc->p - j->code);
      unwind->function.EndAddress   = CODE_SIZE;
      unwind->function.UnwindData   = (DWORD)(&unwind->version - j->code);
      RtlAddFunctionTable(&unwind->function, 1, (DWORD64)(size_t)j->code);
   }
#endif
   memcpy(&j->enter, &cc->p, sizeof(cc->p));
   memcpy(cc->p, enter_code, sizeof(enter_code));
   cc->p += sizeof(enter_code);
   LD32(RBP, OFS(cycles));
   op_mem(cc, 0, SUB, RBP, OFS(stop));
   E2(0xFF, 0xE0);                           /* jmp rax */

   j->exit_cycles = cc->p;
   op_mem(cc, 0, ADD, RBP, OFS(stop));
   ST32(OFS(cycles), RBP);
   j->exit_pc     = cc->p;
   LD32(RAX, OFS(pc));
   op_imm(cc, 0, I_ADD, RAX, 4);
   ST32(OFS(next_pc), RAX);
   op_mem(cc, 0, 0xC6, 0, OFS(in_delay));    /* mov byte [...], 0 */
   E8(0);
   j->exit_raw    = cc->p;
   memcpy(cc->p, exit_code, sizeof(exit_code));
   j->first       = j->code + FIRST_BLOCK;
}

bool r4650_jit_create(r4650_t *c)
{
   jit_t *j = (jit_t *)calloc(1, sizeof(*j));

   if (!j)
      return false;
   /* As much of it is memory as there are programs */
   j->lines = (UINT16 *)calloc(((size_t)c->mask + 1) >> LINE_SHIFT, sizeof(*j->lines));
   j->code  = allocate();
   if (!j->lines || !j->code)
   {
      if (j->code)
         release(j->code);
      free(j->lines);
      free(j);
      ErrorLog("There is no memory for the R4650's recompiler. The interpreter is used.");
      return false;
   }
   begin(j);
   c->jit = j;
   forget(c);
   return true;
}

void r4650_jit_free(r4650_t *c)
{
   jit_t *j = c->jit;

#ifdef _WIN32
   RtlDeleteFunctionTable(&((unwind_t *)(j->code + UNWIND_AT))->function);
#endif
   release(j->code);
   free(j->lines);
   free(j);
   c->jit = NULL;
}

/* A block that is running is left at once */
void r4650_jit_flush(r4650_t *c)
{
   if (!c->jit)
      return;
   forget(c);
   c->stop = R4650_LEAVE;
}

void r4650_jit_written(r4650_t *c, UINT32 addr, UINT32 size)
{
   const UINT32 word  = (addr & c->mask) >> 2;
   const UINT32 words = size == 8 ? 3 : 1;

   if (c->jit->lines[word >> (LINE_SHIFT - 2)] & (words << (word & 15)))
      r4650_jit_flush(c);
}

void r4650_jit_run(r4650_t *c)
{
   jit_t *j = c->jit;

   do
   {
      const block_t *b;
      UINT32 key;
      int i;

      if (c->in_delay || (c->pc & 3) || c->next_pc != c->pc + 4)
      {
         r4650_step(c);
         continue;
      }
      key = c->pc;
      if (c->cp0[R4650_SR] & R4650_CU1)
         key |= KEY_CU1;
      if (c->cp0[R4650_SR] & R4650_FR)
         key |= KEY_FR;
      i   = find_block(j, key);
      b   = i >= 0 ? &j->blocks[i] : compile(c, key);
      if (!b)
      {
         r4650_step(c);
         continue;
      }
      if (c->cycles - c->stop < b->cost)
      {
         r4650_interpret(c);
         return;
      }
      j->targets[TARGET(key)].key  = key;
      j->targets[TARGET(key)].code = (UINT32)(b->code - j->code);
      j->enter(c, b->code, j->lines);
   } while (c->cycles > c->stop);
}

#endif  /* R4650_JIT */
