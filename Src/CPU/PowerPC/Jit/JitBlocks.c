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
 * JitBlocks.c
 *
 * The blocks of the recompilers.
 */

#include "JitBlocks.h"

#ifdef PPC_JIT

#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#elif defined(__SWITCH__)
#include "switch_jit.h"
#else
#include <sys/mman.h>
#endif
#if defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>
#endif

#include "OSD/Logger.h"

#define HOT_MARGIN      1024                /* more than an instruction needs */
#define COLD_MARGIN     2048
#define MAX_BLOCKS      65536
#define MAX_FIXUPS      (4 * MAX_BLOCKS)
#define RAM_SIZE        0x800000
#define MAX_EXITS       1024
#define HASH_SIZE       16384
#define HASH(pc)        (((pc) >> 2) & (HASH_SIZE - 1))

typedef struct
{
   UINT8 *code;
   UINT32 pc;
   UINT32 next;         /* in its hash slot; 1 is the first block, 0 ends it */
   UINT16 len;          /* instructions */
   UINT8 waits;         /* begins with a loop that waits, of kind WAITS_FOR_* */
   UINT8 turn;          /* its length */
   UINT8 has_exits;     /* loops come back here that may wait, see find_exits(), */
   UINT8 failures;      /* and did not, this often */
} block_t;

/* A jump to the start of a loop that may wait. It leaves the blocks, for jit_run() to see. */
typedef struct
{
   UINT8 *site;
   UINT32 target;
} exit_t;

UINT8    *jit_code;
ptrdiff_t jit_run_distance;
target_t *jit_targets;
UINT8    *jit_exit_stub;

#ifdef PPC_JIT_ARM64
static target_t targets[TARGETS];
#endif

/* The words of RAM that are in a block, by bit. jit_code_lines has the lines with any of them, for the
 * stores to look at. Compilers put variables right after functions, so that there are more in those. */
static UINT32 code_words[RAM_SIZE / 4 / 32];

static struct
{
   UINT8 *window;       /* the part of the buffer that is being filled */
   UINT8 *hot;
   UINT8 *cold;
   UINT32 num_blocks;
   UINT32 num_fixups;
   UINT32 num_exits;
   bool init_attempted;
   UINT32 block_head[HASH_SIZE];
   UINT32 fixup_head[HASH_SIZE];
   block_t blocks[MAX_BLOCKS];
   fixup_t fixups[MAX_FIXUPS];
   exit_t exits[MAX_EXITS];
} jit;

UINT32 jit_rotate_mask(unsigned mb, unsigned me)
{
   const UINT32 from = 0xFFFFFFFFu >> mb;
   const UINT32 to   = 0xFFFFFFFFu << (31 - me);
   return mb <= me ? from & to : from | to;
}

/*
 * The buffer
 */

/* A thread of an Apple of 64-bit ARM can either write to the buffer or run it */
static void set_writable(bool writable)
{
#if defined(__APPLE__) && defined(__aarch64__)
   if (__builtin_available(macOS 11.0, *))
      pthread_jit_write_protect_np(!writable);
#else
   (void)writable;
#endif
}

static UINT8 *allocate(void)
{
#if defined(_WIN32)
   return (UINT8 *)VirtualAlloc(NULL, CODE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#elif defined(__SWITCH__)
   if (!switch_jit_init(CODE_SIZE))
      return NULL;
   jit_run_distance = (UINT8 *)switch_jit_rx() - (UINT8 *)switch_jit_rw();
   return (UINT8 *)switch_jit_rw();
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

static void release(void)
{
#if defined(_WIN32)
   VirtualFree(jit_code, 0, MEM_RELEASE);
#elif defined(__SWITCH__)
   switch_jit_close();
#else
   munmap(jit_code, CODE_SIZE);
#endif
   jit_code = NULL;
}

/*
 * Blocks
 */

bool jit_overwrites_fpr(UINT32 op, int n)
{
   const UINT32 sub = (op >> 1) & 0x3FF;

   if ((int)((op >> 21) & 31) != n)
      return false;
   switch (op >> 26)
   {
      case 48:          /* lfs, lfsu, lfd, lfdu */
      case 49:
      case 50:
      case 51:
         return true;
      case 31:          /* lfsx, lfsux, lfdx, lfdux */
         return sub == 535 || sub == 567 || sub == 599 || sub == 631;
      case 63:          /* fctiw, fctiwz, fneg, fmr, fnabs, fabs, fsel */
         return sub == 14 || sub == 15 || sub == 40 || sub == 72 || sub == 136 || sub == 264
            || (sub & 31) == 23;
      default:
         return false;
   }
}

static void flush(void)
{
   jit.window     = jit_code;
#ifdef PPC_JIT_ARM64
   jit.hot        = jit_code + TARGETS_START;
#else
   jit.hot        = (UINT8 *)(jit_targets + TARGETS);
#endif
   jit.cold       = jit_code + COLD_START;
   jit.num_blocks = 0;
   jit.num_fixups = 0;
   jit.num_exits  = 0;
   memset(jit_targets, 0xFF, TARGETS * sizeof(*jit_targets));
   memset(jit.block_head, 0, sizeof(jit.block_head));
   memset(jit.fixup_head, 0, sizeof(jit.fixup_head));
}

void jit_flush(void)
{
   PPC_REGS *ppc = ppc_get_state();

   if (!jit_code || !jit.num_blocks)
      return;
   flush();
   memset(ppc->jit_code_lines, 0, sizeof(ppc->jit_code_lines));
   memset(code_words, 0, sizeof(code_words));
   /* The block that runs now was one of them */
   ppc->jit_exit = 1;
}

void jit_memory_written(UINT32 addr, UINT32 size)
{
   const UINT8 *lines = ppc_get_state()->jit_code_lines;
   UINT32 word, last;

   if (addr >= RAM_SIZE || !size)
      return;
   last = (size > RAM_SIZE - addr ? RAM_SIZE - 1 : addr + size - 1) >> 2;
   for (word = addr >> 2; word <= last; word++)
   {
      if (!lines[word >> (JIT_LINE_SHIFT - 2)])
         word |= (1u << (JIT_LINE_SHIFT - 2)) - 1;      /* on to the next line */
      else if (code_words[word >> 5] >> (word & 31) & 1)
      {
         jit_flush();
         return;
      }
   }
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

/*
 * Loops that wait
 *
 * Games wait for an interrupt to write to the RAM, for the decrementer or for some time to
 * pass, a fifth of the time and more. Such a loop is left after each turn. When a turn has
 * changed nothing the next ones do not either, up to where jit_run() has to stop: until then
 * nothing else writes to the RAM. They are counted as if they had run.
 */
enum
{
   WAITS_FOR_NOTHING = 0,
   WAITS_FOR_RAM,
   WAITS_FOR_DECREMENTER,     /* mfspr rD,DEC; cmpwi/cmpw rD,...; blt/bgt */
   WAITS_FOR_REGISTER,        /* addic. rD,rD,-1; bne */
   WAITS_FOR_CTR              /* bdnz */
};

#define MAX_TURN  8

typedef struct
{
   UINT32 r[32];
   UINT32 lr, ctr;
   UINT8 cr[8];
   UINT8 xer_ca;
   int icount;
} registers_t;

#define OP_RD(op)    (((op) >> 21) & 31)
#define OP_RA(op)    (((op) >> 16) & 31)
#define OP_RB(op)    (((op) >> 11) & 31)
#define OP_SIMM(op)  ((UINT32)(INT32)(INT16)(op))
#define OP_SUB(op)   (((op) >> 1) & 0x3FF)

static int find_wait(UINT32 start, int len, UINT8 *turn)
{
   UINT32 ops[MAX_TURN], loaded = 0;
   int i, loads = 0;

   for (i = 0; i < len && i < MAX_TURN; i++)
   {
      const UINT32 op = ops[i] = ppc_read_opcode_at(start + 4 * (UINT32)i);
      const int rd    = (int)OP_RD(op);
      const int ra    = (int)OP_RA(op);

      switch (op >> 26)
      {
         case 32:    /* lwz, lbz, lhz, lha */
         case 34:
         case 40:
         case 42:
            /* The address has to be known without having loaded it */
            if (ra && (loaded >> ra & 1))
               return WAITS_FOR_NOTHING;
            loaded |= (UINT32)1 << rd;
            loads++;
            break;
         case 14:    /* addi, addis */
         case 15:
            loaded &= ~((UINT32)1 << rd);
            if (ra && (loaded >> ra & 1))
               loaded |= (UINT32)1 << rd;
            break;
         case 21:    /* rlwinm, ori, andi.: not for an address */
         case 24:
         case 28:
            loaded |= (UINT32)1 << ra;
            break;
         case 10:    /* cmplwi, cmpwi */
         case 11:
            break;
         case 13:    /* addic. */
            if (i || rd != ra || OP_SIMM(op) != 0xFFFFFFFF)
               return WAITS_FOR_NOTHING;
            break;
         case 31:
            if (OP_SUB(op) == 339)     /* mfspr */
            {
               if (i || (op & 0x001FF800) != 0x00160000)
                  return WAITS_FOR_NOTHING;
            }
            else if (OP_SUB(op) != 0 && OP_SUB(op) != 32)      /* cmpw, cmplw */
               return WAITS_FOR_NOTHING;
            break;
         case 16:    /* bc back to the start */
         {
            const unsigned bo = OP_RD(op);

            if ((op & 3) || start + 4 * (UINT32)i + OP_SIMM(op & 0xFFFC) != start)
               return WAITS_FOR_NOTHING;
            *turn = (UINT8)(i + 1);
            if (i == 0)
               return (bo & 0x1E) == 0x10 ? WAITS_FOR_CTR : WAITS_FOR_NOTHING;
            if ((bo & 0x14) != 0x04)      /* a condition and nothing else */
               return WAITS_FOR_NOTHING;
            if ((ops[0] >> 26) == 13)
               return i == 1 && (bo & 0x1E) == 0x04 && OP_RA(op) == 2 ? WAITS_FOR_REGISTER : WAITS_FOR_NOTHING;
            if ((ops[0] >> 26) == 31 && OP_SUB(ops[0]) == 339)
            {
               const unsigned bit = OP_RA(op);

               if (     i != 2 || (bo & 0x1E) != 0x0C || (bit >> 2) != (ops[1] >> 23 & 7)
                     || OP_RA(ops[1]) != OP_RD(ops[0]))
                  return WAITS_FOR_NOTHING;
               if ((ops[1] >> 26) == 11 && (bit & 3) == 0 && !(ops[1] & 0xFFFF))
                  return WAITS_FOR_DECREMENTER;       /* while it is negative */
               if ((bit & 3) == 1 && ((ops[1] >> 26) == 11
                        || ((ops[1] >> 26) == 31 && OP_SUB(ops[1]) == 0 && OP_RB(ops[1]) != OP_RD(ops[0]))))
                  return WAITS_FOR_DECREMENTER;       /* while it is greater */
               return WAITS_FOR_NOTHING;
            }
            return loads ? WAITS_FOR_RAM : WAITS_FOR_NOTHING;
         }
         default:
            return WAITS_FOR_NOTHING;
      }
   }
   return WAITS_FOR_NOTHING;
}

static void get_registers(const PPC_REGS *ppc, registers_t *to)
{
   memcpy(to->r, ppc->r, sizeof(to->r));
   memcpy(to->cr, ppc->cr, sizeof(to->cr));
   to->lr     = ppc->lr;
   to->ctr    = ppc->ctr;
   to->xer_ca = ppc->xer_ca;
   to->icount = ppc->icount;
}

/* Whether all that the loop looks at is in the RAM: registers can change with the time */
static bool waits_for_ram(const registers_t *now, UINT32 start, int turn)
{
   UINT32 r[32];
   int i;

   memcpy(r, now->r, sizeof(r));
   for (i = 0; i < turn - 1; i++)
   {
      const UINT32 op   = ppc_read_opcode_at(start + 4 * (UINT32)i);
      const UINT32 base = OP_RA(op) ? r[OP_RA(op)] : 0;

      switch (op >> 26)
      {
         case 14:
            r[OP_RD(op)] = base + OP_SIMM(op);
            break;
         case 15:
            r[OP_RD(op)] = base + (op << 16);
            break;
         case 32:
         case 34:
         case 40:
         case 42:
            if (base + OP_SIMM(op) >= RAM_SIZE)
               return false;
            break;
         default:
            break;
      }
   }
   return true;
}

/* It has come back to the start of a loop after a turn from @before */
static void skip_turns(PPC_REGS *ppc, const block_t *block, registers_t *before)
{
   const int turn  = block->turn;
   /* What is left can run as a whole block once more */
   int turns       = (ppc->icount - ppc->jit_limit - (int)block->len) / turn;
   UINT32 *counter = NULL;
   registers_t now;

   if (turns <= 0)
      return;
   memset(&now, 0, sizeof(now));
   get_registers(ppc, &now);
   now.icount = before->icount;

   if (block->waits == WAITS_FOR_CTR)
      counter = &ppc->ctr;
   else if (block->waits != WAITS_FOR_RAM)
   {
      const UINT32 op = ppc_read_opcode_at(block->pc);
      const int rd    = (int)OP_RD(op);

      if (block->waits == WAITS_FOR_REGISTER)
         counter = &ppc->r[rd];
      else
      {
         /* It goes down by one every so many cycles */
         const UINT32 compare = ppc_read_opcode_at(block->pc + 4);
         const INT32 value    = (INT32)now.r[rd];
         INT64 room;

         if ((ppc_read_opcode_at(block->pc + 8) >> 16 & 3) == 0)
            room = (INT64)value + 0x7FFFFFFF + 1;     /* negative, until it wraps */
         else
            room = (INT64)value - ((compare >> 26) == 11 ? (INT32)OP_SIMM(compare) : (INT32)now.r[OP_RB(compare)]);
         room = (room - 2) * ppc->timer_ratio / turn - 2;
         if (room <= 0)
            return;
         if (room < turns)
            turns = (int)room;
         before->r[rd] = now.r[rd];
      }
   }
   if (counter)
   {
      /* The last ones are run */
      if ((INT32)*counter <= 1)
         return;
      if (turns > (INT32)*counter - 1)
         turns = (INT32)*counter - 1;
      if (counter == &ppc->ctr)
         before->ctr--;
      else
         before->r[counter - ppc->r]--;
   }
   if (memcmp(&now, before, sizeof(now)) || (block->waits == WAITS_FOR_RAM && !waits_for_ram(&now, block->pc, turn)))
      return;
   ppc->icount -= turns * turn;
   if (counter)
      *counter -= (UINT32)turns;
}

/*
 * Loops that wait and have calls in them, or other branches
 *
 * They are of more than one block. Those that look like it are left after each turn at first.
 * When the registers are the same after one, the interpreter does the next, and it is seen whether
 * that only looks at the RAM. If so nothing can change, as above. The others are joined after a
 * few turns.
 */
#define MAX_LOOP      16               /* instructions, without those of what is called */
#define MAX_LOOP_TURN 40               /* and with them */
#define MAX_FAILURES  8

/* Whether an instruction does nothing but calculate, compare, load and jump */
static bool only_looks(UINT32 op)
{
   const UINT32 spr = op >> 11 & 0x3FF;

   switch (op >> 26)
   {
      case 10:       /* cmplwi, cmpwi, addi, addis */
      case 11:
      case 14:
      case 15:
      case 18:       /* b */
      case 21:       /* rlwinm, ori, oris, andi., andis. */
      case 24:
      case 25:
      case 28:
      case 29:
      case 32:       /* lwz, lbz, lhz, lha */
      case 34:
      case 40:
      case 42:
         return true;
      case 16:       /* bc, bclr, bcctr, if they do not count */
         return (OP_RD(op) & 4) != 0;
      case 19:
         return (OP_SUB(op) == 16 || OP_SUB(op) == 528) && (OP_RD(op) & 4);
      case 31:
         switch (OP_SUB(op))
         {
            case 0:     /* cmpw, cmplw, and, or, extsh, extsb */
            case 32:
            case 28:
            case 444:
            case 922:
            case 954:
               return true;
            case 339:   /* mfspr, mtspr: LR and CTR */
            case 467:
               return spr == 0x100 || spr == 0x120;
            default:
               return false;
         }
      default:
         return false;
   }
}

#define IS_LOAD(op)  ((op) >> 26 == 32 || (op) >> 26 == 34 || (op) >> 26 == 40 || (op) >> 26 == 42)

/* Whether the block at @start has a branch back to @target at the end of a loop that may wait */
static bool may_wait(UINT32 start, unsigned len, UINT32 target)
{
   UINT32 pc, last = 0;
   unsigned i;
   bool loads = false;

   for (i = 0; i < len; i++)
   {
      const UINT32 op = ppc_read_opcode_at(start + 4 * i);

      if (     (op >> 26 == 16 && !(op & 3) && start + 4 * i + OP_SIMM(op & 0xFFFC) == target)
            || (op >> 26 == 18 && !(op & 3) && start + 4 * i + ((UINT32)((INT32)(op << 6) >> 6) & ~3u) == target))
         last = start + 4 * i;
   }
   if (!last || target > last || last - target >= 4 * MAX_LOOP)
      return false;
   for (pc = target; pc <= last; pc += 4)
   {
      const UINT32 op = ppc_read_opcode_at(pc);

      /* One that counts, or goes from one thing to the next, does not wait */
      if (!only_looks(op) || ((IS_LOAD(op) || op >> 26 == 14 || op >> 26 == 15) && OP_RD(op) == OP_RA(op)))
         return false;
      loads |= IS_LOAD(op);
   }
   return loads;
}

/* A turn of the loop at @start, by the interpreter. Gives how many instructions it has, or 0 if it is
 * not back there or does more than to look at the RAM. */
static int run_turn(PPC_REGS *ppc, UINT32 start)
{
   int count;

   for (count = 1; count <= MAX_LOOP_TURN; count++)
   {
      const UINT32 op = ppc_read_opcode_at(ppc->npc);

      if (!only_looks(op) || (IS_LOAD(op) && (OP_RA(op) ? ppc->r[OP_RA(op)] : 0) + OP_SIMM(op) >= RAM_SIZE))
         return 0;
      ppc->pc  = ppc->npc;
      ppc->npc = ppc->pc + 4;
      ppc_dispatch_opcode(op);
      ppc->icount--;
      if (ppc->npc == start)
         return count;
   }
   return 0;
}

/* The jumps to @block go there straight from now on */
static void join_exits(block_t *block)
{
   UINT32 i;

   set_writable(true);
   for (i = 0; i < jit.num_exits; i++)
      if (jit.exits[i].target == block->pc && jit.exits[i].site)
      {
         jit_host_patch(jit.exits[i].site, block->code);
         jit_host_publish(jit.exits[i].site, jit.exits[i].site + 4);
         jit.exits[i].site = NULL;
      }
   set_writable(false);
   block->has_exits = false;
}

/* The loop at @block has come back to its start twice, the first time with @before */
static void skip_loop(PPC_REGS *ppc, block_t *block, const registers_t *before)
{
   registers_t now;
   int turn;

   memset(&now, 0, sizeof(now));
   get_registers(ppc, &now);
   now.icount = before->icount;
   if (!memcmp(&now, before, sizeof(now)))
   {
      turn = run_turn(ppc, block->pc);
      if (turn)
      {
         get_registers(ppc, &now);
         now.icount = before->icount;
         if (!memcmp(&now, before, sizeof(now)))
         {
            const int turns = (ppc->icount - ppc->jit_limit - (int)block->len) / turn;

            if (turns > 0)
               ppc->icount -= turns * turn;
            block->failures = 0;
            return;
         }
      }
   }
   if (++block->failures == MAX_FAILURES)
      join_exits(block);
}

static block_t *compile(PPC_REGS *ppc, UINT32 start)
{
   cc_t compiling;
   cc_t *cc = &compiling;
   block_t *block;
   fixup_t *fixup;
   UINT8 *cold;
   UINT32 slot, *link;
   unsigned i;

   if (jit.num_blocks == MAX_BLOCKS || jit.num_fixups + MAX_INSTS + 2 > MAX_FIXUPS)
      jit_flush();
   jit_sync_fetch(start);

   cc->p           = jit.hot;
   cc->other       = cold = jit.cold;
   cc->counted     = 0;
   cc->num_pending = 0;
   cc->flags_crf   = -1;
   cc->ca_dirty    = true;
   cc->rounds_nearest = false;
   cc->fprf        = -1;
   cc->flags_unsigned = false;
   cc->done        = false;

   jit_host_begin(cc, start);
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
         jit_host_branch(cc, cc->pc + 4);
         cc->index++;
         break;
      }
      if (     cc->p + HOT_MARGIN > jit.window + COLD_START
            || cc->other + COLD_MARGIN > jit.window + WINDOW_SIZE)
      {
         /* Does not fit: once more, in the next part or with all the room there is */
         if (!jit.num_blocks)
            return NULL;
         if (jit.window + WINDOW_SIZE < jit_code + CODE_SIZE)
         {
            jit.window += WINDOW_SIZE;
            jit.hot     = jit.window;
            jit.cold    = jit.window + COLD_START;
         }
         else
            jit_flush();
         return compile(ppc, start);
      }
      cc->flags_crf = -1;
      jit_host_translate(cc, flags_crf, flags_unsigned);
   }
   jit_host_end(cc, cc->index);

   block       = &jit.blocks[jit.num_blocks];
   slot        = HASH(start);
   block->code = jit.hot;
   block->pc   = start;
   block->len  = (UINT16)cc->index;
   block->turn  = 0;
   block->waits = (UINT8)find_wait(start, cc->index, &block->turn);
   block->failures  = 0;
   block->has_exits = false;
   for (i = 0; i < jit.num_exits; i++)
      if (jit.exits[i].target == start && jit.exits[i].site)
         block->has_exits = true;
   block->next = jit.block_head[slot];
   jit.block_head[slot] = ++jit.num_blocks;
   jit.hot  = cc->p;
   jit.cold = cc->other;

   for (i = 0; i < cc->index && start + 4 * i < RAM_SIZE; i++)
   {
      const UINT32 word = (start >> 2) + i;

      code_words[word >> 5] |= 1u << (word & 31);
      ppc->jit_code_lines[word >> (JIT_LINE_SHIFT - 2)] = 1;
   }

   /* Its jumps wait for their targets, or go to them */
   for (i = 0; i < cc->num_pending; i++)
   {
      block_t *target = find(cc->pending[i].target);

      if (target == block && block->waits)
         continue;            /* stays a way out, to skip_turns() */
      if (     jit.num_exits < MAX_EXITS && !(target && target->failures >= MAX_FAILURES)
            && may_wait(start, cc->index, cc->pending[i].target))
      {
         jit.exits[jit.num_exits].site     = cc->pending[i].site;
         jit.exits[jit.num_exits++].target = cc->pending[i].target;
         if (target)
            target->has_exits = true;
         continue;            /* and so does this, to skip_loop() */
      }
      if (target)
      {
         jit_host_patch(cc->pending[i].site, target->code);
         continue;
      }
      fixup       = &jit.fixups[jit.num_fixups++];
      slot        = HASH(cc->pending[i].target);
      *fixup      = cc->pending[i];
      fixup->next = jit.fixup_head[slot];
      jit.fixup_head[slot] = jit.num_fixups;
   }
   jit_host_publish(block->code, jit.hot);
   jit_host_publish(cold, jit.cold);
   /* And those that waited for this block come to it */
   link = &jit.fixup_head[HASH(start)];
   while (*link)
   {
      fixup = &jit.fixups[*link - 1];
      if (fixup->target == start)
      {
         jit_host_patch(fixup->site, block->code);
         jit_host_publish(fixup->site, fixup->site + 4);
         *link = fixup->next;
      }
      else
         link = &fixup->next;
   }
   return block;
}

bool jit_run(PPC_REGS *ppc, bool arrived, bool *fits)
{
   registers_t before;                 /* a turn of the loop at @waits_at */
   UINT32 waits_at = 1;
   bool ran        = false;

   memset(&before, 0, sizeof(before)); /* the padding is compared as well */
   for (;;)
   {
      const int trigger = ppc->dec_trigger_cycle;
      block_t *block = find(ppc->npc);
      target_t *target;

      if (!block)
      {
         if (!arrived && !ran)
            return false;
         set_writable(true);
         block = compile(ppc, ppc->npc);
         set_writable(false);
      }
      /* Not past the end of the slice, and not past the decrementer running out */
      ppc->jit_limit = trigger < ppc->icount && trigger >= 0 ? trigger + 1 : 0;
      if (!block || ppc->icount - (int)block->len < ppc->jit_limit)
      {
         /* Others could be shorter, but to look for them takes longer than the few instructions
          * that are left */
         *fits = false;
         return ran;
      }
      if (block->waits)
      {
         if (waits_at == block->pc && before.icount - ppc->icount == block->turn)
            skip_turns(ppc, block, &before);
         get_registers(ppc, &before);
         waits_at = block->pc;
      }
      else if (block->has_exits)
      {
         if (waits_at == block->pc && ppc->icount - ppc->jit_limit > MAX_LOOP_TURN + (int)block->len)
         {
            skip_loop(ppc, block, &before);
            ran      = true;
            waits_at = 1;
            continue;
         }
         get_registers(ppc, &before);
         waits_at = block->pc;
      }
      else
         waits_at = 1;

      /* Next time a block goes there by itself */
      target       = &jit_targets[TARGET(block->pc)];
      target->pc   = block->pc;
      target->code = (UINT32)(block->code - TARGET_BASE);

      ran           = true;
      ppc->jit_exit = 0;
      jit_host_enter(ppc, block->code + jit_run_distance);
      jit_settle_fprf();
      ppc->xer = (ppc->xer & ~0x20000000u) | ((UINT32)ppc->xer_ca << 29);
      if (ppc->icount <= 0 || ppc->fatalError)
         return true;
   }
}

void jit_shutdown(void)
{
   if (jit_code)
   {
      jit_flush();
      jit_host_stop();
      release();
   }
   jit.init_attempted = false;
}

bool jit_init(void)
{
   if (jit_code)
      return true;
   if (jit.init_attempted)
      return false;
   jit.init_attempted = true;

   if (!jit_host_supported())
   {
      InfoLog("[JIT] Not for this processor; using the PowerPC interpreter.");
      return false;
   }
   jit_code = allocate();
   if (!jit_code)
   {
      ErrorLog("[JIT] No executable memory; using the PowerPC interpreter.");
      return false;
   }
   InfoLog("[JIT] PowerPC recompiler enabled (%d MB code cache).", CODE_SIZE >> 20);

#ifdef PPC_JIT_ARM64
   jit_targets = targets;
#else
   jit_targets = (target_t *)(jit_code + TARGETS_START);
#endif
   set_writable(true);
   jit_host_start(jit_code);
   jit_host_publish(jit_code, jit_code + TARGETS_START);
   flush();
   set_writable(false);
   return true;
}

#endif  /* PPC_JIT */
