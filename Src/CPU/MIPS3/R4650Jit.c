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
 * The blocks of the R4650's recompilers: see R4650JitBlocks.h.
 */

#include "R4650JitBlocks.h"

#ifdef R4650_JIT

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__SWITCH__)
#include "CPU/PowerPC/Jit/switch_jit.h"
#else
#include <sys/mman.h>
#endif
#if defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>
#endif

#include "OSD/Logger.h"

#define BLOCK_ROOM   (64 * 1024)             /* more than one can have */
#define MAX_INSTS    64
#define MAX_COST     1024                    /* after this much no instruction is added */

#define HASH(key)    (((key) >> 2) & (HASH_SIZE - 1))

/******************************************************************************
 The CPU's Registers in the Host's
******************************************************************************/

void r4650_jit_forget(cc_t *cc, int first)
{
   int i;
   for (i = first; i < NUM_HOSTS; i++)
      cc->s.guest[i] = -1;
}

int r4650_jit_find(cc_t *cc, unsigned n)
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

int r4650_jit_take(cc_t *cc, unsigned n)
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

/******************************************************************************
 Instructions
******************************************************************************/

UINT32 r4650_jit_align(UINT32 kind)
{
   switch (kind)
   {
      case 0x20: case 0x24: case 0x28:             return 0;
      case 0x21: case 0x25: case 0x29:             return 1;
      case 0x35: case 0x37: case 0x3D: case 0x3F:  return 7;
      default:                                     return 3;
   }
}

bool r4650_jit_is_store(UINT32 kind)
{
   return kind == 0x28 || kind == 0x29 || kind == 0x2B || kind == 0x39 || kind == 0x3D || kind == 0x3F;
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

/******************************************************************************
 Ways Out
******************************************************************************/

static int find_block(const jit_t *j, UINT32 key)
{
   int i = j->block_of[HASH(key)];
   while (i >= 0 && j->blocks[i].key != key)
      i = j->blocks[i].next;
   return i;
}

static void go_to(cc_t *cc, UINT32 target)
{
   jit_t *j         = cc->jit;
   const UINT32 key = target | cc->mode;
   const int i      = find_block(j, key);
   UINT8 *site;

   if (cc->s.cycles > cc->most)
      cc->most = cc->s.cycles;
   r4650_host_count(cc);
   site = r4650_host_jump(cc);
   if (i >= 0)
      r4650_host_patch(site, j->blocks[i].code);
   else
   {
      link_t *link = &j->links[j->num_links];
      link->site   = site;
      link->key    = key;
      link->next   = j->links_of[HASH(key)];
      j->links_of[HASH(key)] = j->num_links++;
      swap(cc);
      r4650_host_patch(site, cc->p);
      r4650_host_leave_to(cc, target);
      swap(cc);
   }
}

/******************************************************************************
 Branches
******************************************************************************/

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
      r4650_host_step_out(cc);
      cc->done = true;
   }
   else
      r4650_host_instruction(cc);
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
      r4650_host_set_target(cc);
      if (cc->op & 1)
         r4650_host_put_imm(cc, RD, cc->pc + 8);
      cc->s.cycles++;
      cc->s.to_register = true;
      if (delay_slot(cc, slot))
         r4650_host_go_to_target(cc);
      cc->done = true;
      return;
   }
   if (kind == 0x02 || kind == 0x03)
   {
      cc->s.target = (cc->pc & 0xF0000000) | ((cc->op & 0x03FFFFFF) << 2);
      if (kind == 0x03)
         r4650_host_put_imm(cc, 31, cc->pc + 8);
      else if (cc->s.target <= cc->pc)
         r4650_host_check_loop(cc);
   }
   else
   {
      const UINT32 target  = cc->pc + 4 + ((UINT32)SIMM << 2);
      const unsigned which = RT;
      const bool likely    = kind == 0x01 || kind == 0x11 ? (which & 2) != 0 : kind >= 0x14;
      bool always          = false;
      int condition;

      switch (kind)
      {
         case 0x01:
            condition = which & 1 ? IF_NOT_NEGATIVE : IF_NEGATIVE;
            always    = (which & 1) && !RS;
            if (which & 0x10)
            {
               if (RS == 31)
               {
                  r4650_host_step_out(cc);
                  cc->done = true;
                  return;
               }
               r4650_host_put_imm(cc, 31, cc->pc + 8);
            }
            break;
         case 0x11:
            if (!(cc->mode & KEY_CU1))
            {
               r4650_host_step_out(cc);
               cc->done = true;
               return;
            }
            r4650_host_spoil(cc);
            condition = which & 1 ? IF_TRUE : IF_FALSE;
            break;
         case 0x04: case 0x05: case 0x14: case 0x15:
            condition = kind & 1 ? IF_NOT_EQUAL : IF_EQUAL;
            always    = !(kind & 1) && RS == RT;
            break;
         default:
            condition = kind & 1 ? IF_POSITIVE : IF_NOT_POSITIVE;
            always    = !(kind & 1) && !RS;
            break;
      }
      cc->s.target = target;
      if (!always)
      {
         UINT8 *not_taken = r4650_host_unless(cc, condition);
         cc_t before;

         before       = *cc;
         if (target <= cc->pc)
            r4650_host_check_loop(cc);
         cc->s.cycles++;
         if (delay_slot(cc, slot))
            go_to(cc, target);
         cc->s        = before.s;

         r4650_host_patch(not_taken, cc->p);
         cc->s.cycles++;
         if (likely)
         {
            if (cc->s.cycles > cc->most)
               cc->most = cc->s.cycles;
         }
         else
         {
            cc->s.target = cc->pc + 8;
            if (!delay_slot(cc, slot))
               cc->done  = true;
         }
         cc->pc += 8;
         return;
      }
      if (target <= cc->pc)
         r4650_host_check_loop(cc);
   }
   cc->s.cycles++;
   if (delay_slot(cc, slot))
      go_to(cc, cc->s.target);
   cc->done = true;
}

/******************************************************************************
 Blocks
******************************************************************************/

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

static bool allocate(jit_t *j)
{
#if defined(_WIN32)
   j->code         = (UINT8 *)VirtualAlloc(NULL, CODE_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
   return j->code != NULL;
#elif defined(__SWITCH__)
   if (!switch_jit_init(CODE_SIZE))
      return false;
   j->code         = (UINT8 *)switch_jit_rw();
   j->run_distance = (UINT8 *)switch_jit_rx() - j->code;
   return true;
#else
   int flags = MAP_PRIVATE | MAP_ANONYMOUS;
   void *code;
#ifdef MAP_JIT
   flags |= MAP_JIT;
#endif
   code = mmap(NULL, CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
   if (code == MAP_FAILED)
      return false;
   j->code = (UINT8 *)code;
   return true;
#endif
}

static void release(jit_t *j)
{
#if defined(_WIN32)
   VirtualFree(j->code, 0, MEM_RELEASE);
#elif defined(__SWITCH__)
   (void)j;
   switch_jit_close();
#else
   munmap(j->code, CODE_SIZE);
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
   j->window     = j->code;
   j->hot        = j->code + FIRST_BLOCK;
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
   UINT8 *cost, *hot, *cold;
   int i, n, index;

   if (!words)
      return NULL;
   if (j->hot > j->window + COLD_START - BLOCK_ROOM || j->cold > j->window + WINDOW_SIZE - BLOCK_ROOM)
   {
      j->window += WINDOW_SIZE;
      j->hot     = j->window;
      j->cold    = j->window + COLD_START;
   }
   if (j->num_blocks >= MAX_BLOCKS || j->num_links > MAX_LINKS - 4 * MAX_INSTS || j->window >= j->code + CODE_SIZE)
      forget(c);
   set_writable(true);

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
   cc->s.words = 1;
   r4650_jit_forget(cc, 0);

   hot  = cc->p;
   cold = cc->other;
   cost = r4650_host_check_time(cc);
   for (n = 0; !cc->done; n++)
   {
      const UINT32 at = (cc->pc & 0xFFFF) >> 2;

      if (n >= MAX_INSTS || cc->s.cycles >= MAX_COST || (n && !at))
      {
         go_to(cc, cc->pc);
         break;
      }
      cc->op = words[at];
      if (!is_jump(cc->op))
      {
         r4650_host_instruction(cc);
         cc->s.cycles += cost_of(cc->op);
         cc->pc       += 4;
      }
      else if (at == 0x3FFF)                 /* its delay slot can be anywhere */
      {
         r4650_host_step_out(cc);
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
   r4650_host_set_cost(cost, cc->most);
   b->cost  = cc->most;
   b->count = (cc->pc - start) >> 2;
   mark(j, c->mask, b, true);
   j->hot   = cc->p;
   j->cold  = cc->other;
   r4650_host_publish(j, hot, j->hot);
   r4650_host_publish(j, cold, j->cold);

   /* Those that want to come here. The list is of a hash, so that others stay in it. */
   {
      int *link = &j->links_of[HASH(key)];
      while ((i = *link) >= 0)
      {
         if (j->links[i].key == key)
         {
            r4650_host_patch(j->links[i].site, b->code);
            r4650_host_publish(j, j->links[i].site, j->links[i].site + 4);
            *link = j->links[i].next;
         }
         else
            link = &j->links[i].next;
      }
   }
   set_writable(false);
   return b;
}

/******************************************************************************
 Interface
******************************************************************************/

bool r4650_jit_create(r4650_t *c)
{
   jit_t *j;

   if (!r4650_host_supported() || !(j = (jit_t *)calloc(1, sizeof(*j))))
      return false;
   /* As much of it is memory as there are programs */
   j->lines = (UINT16 *)calloc(((size_t)c->mask + 1) >> LINE_SHIFT, sizeof(*j->lines));
   if (!j->lines || !allocate(j))
   {
      free(j->lines);
      free(j);
      ErrorLog("There is no memory for the R4650's recompiler. The interpreter is used.");
      return false;
   }
   set_writable(true);
   r4650_host_begin(j);
   r4650_host_publish(j, j->code, j->code + FIRST_BLOCK);
   set_writable(false);
   c->jit = j;
   forget(c);
   return true;
}

void r4650_jit_free(r4650_t *c)
{
   jit_t *j = c->jit;

   r4650_host_end(j);
   release(j);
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
      r4650_host_enter(c, b->code + j->run_distance);
   } while (c->cycles > c->stop);
}

#endif  /* R4650_JIT */
