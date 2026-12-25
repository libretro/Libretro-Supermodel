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
#define HASH_SIZE       16384
#define HASH(pc)        (((pc) >> 2) & (HASH_SIZE - 1))

typedef struct
{
   UINT8 *code;
   UINT32 pc;
   UINT32 next;         /* in its hash slot; 1 is the first block, 0 ends it */
   UINT16 len;          /* instructions */
} block_t;

UINT8    *jit_code;
ptrdiff_t jit_run_distance;
target_t *jit_targets;
UINT8    *jit_exit_stub;

#ifdef PPC_JIT_ARM64
static target_t targets[TARGETS];
#endif

static struct
{
   UINT8 *window;       /* the part of the buffer that is being filled */
   UINT8 *hot;
   UINT8 *cold;
   UINT32 num_blocks;
   UINT32 num_fixups;
   bool init_attempted;
   UINT32 block_head[HASH_SIZE];
   UINT32 fixup_head[HASH_SIZE];
   block_t blocks[MAX_BLOCKS];
   fixup_t fixups[MAX_FIXUPS];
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
      case 63:          /* fctiwz, fneg, fmr, fnabs, fabs, fsel */
         return sub == 15 || sub == 40 || sub == 72 || sub == 136 || sub == 264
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
   /* The block that runs now was one of them */
   ppc->jit_exit = 1;
}

void jit_smc_write(UINT32 addr)
{
   if (addr < 0x800000 && ppc_get_state()->jit_code_lines[addr >> JIT_LINE_SHIFT])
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
   UINT8 *cold;
   UINT32 slot, line, *link;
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
   block->next = jit.block_head[slot];
   jit.block_head[slot] = ++jit.num_blocks;
   jit.hot  = cc->p;
   jit.cold = cc->other;

   if (start < 0x800000)
   {
      const UINT32 last = (start + 4 * cc->index - 1) >> JIT_LINE_SHIFT;
      for (line = start >> JIT_LINE_SHIFT; line <= last && line < sizeof(ppc->jit_code_lines); line++)
         ppc->jit_code_lines[line] = 1;
   }

   /* Its jumps wait for their targets, or go to them */
   for (i = 0; i < cc->num_pending; i++)
   {
      const block_t *target = find(cc->pending[i].target);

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

bool jit_run(PPC_REGS *ppc)
{
   bool ran = false;
   for (;;)
   {
      const int trigger = ppc->dec_trigger_cycle;
      const block_t *block = find(ppc->npc);
      target_t *target;

      if (!block)
      {
         set_writable(true);
         block = compile(ppc, ppc->npc);
         set_writable(false);
      }
      /* Not past the end of the slice, and not past the decrementer running out */
      ppc->jit_limit = trigger < ppc->icount && trigger >= 0 ? trigger + 1 : 0;
      if (!block || ppc->icount - (int)block->len < ppc->jit_limit)
         return ran;

      /* Next time a block goes there by itself */
      target       = &jit_targets[TARGET(block->pc)];
      target->pc   = block->pc;
      target->code = (UINT32)(block->code - TARGET_BASE);

      ran           = true;
      ppc->jit_exit = 0;
      jit_host_enter(ppc, block->code + jit_run_distance);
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
