/*
 * 68KLoops.c
 *
 * See 68KLoops.h. An iteration is executed, and if it has gone all the way through a loop that
 * is known to do nothing else, then all of those after it do the same in the same time until
 * the run ends or the counter gets to where a comparison has another result.
 */

#include <string.h>
#include <boolean.h>

#include "68KLoops.h"
#include "m68kops.h"
#include "m68kcpu.h"
#include <retro_miscellaneous.h>

#define LOOPS             64     /* that are known, by the address of the branch: a power of two */
#define MAX_INSTRUCTIONS  10
#define MAX_ACCESSES      4

/* Where the condition codes that a branch looks at come from */
enum { FLAGS_UNKNOWN, FLAGS_MEMORY, FLAGS_BIT, FLAGS_COUNTER };

typedef struct access
{
   UINT32 addr;                  /* or what is added to the address register */
   UINT8 base;                   /* that one, 0 if there is none: a7 is not used */
   UINT8 size;
   bool writes;
} access_t;

typedef struct loop
{
   const bus_t *bus;             /* whose program it is in, NULL if none is known here */
   UINT32 head;
   UINT32 branch;                /* the address of its last instruction */
   UINT32 at[MAX_INSTRUCTIONS];
   access_t accesses[MAX_ACCESSES];
   UINT16 loaded;                /* data registers that get a value from memory, by bit */
   INT8 counter;                 /* the data register, -1 if there is none */
   INT8 step;                    /* what is added to it in each iteration */
   INT8 num_instructions;
   INT8 num_accesses;
   bool waits;                   /* false if it does something */
   bool is_long;                 /* the counter is a whole register, a word otherwise */
   bool is_dbf;                  /* it counts */
} loop_t;

static loop_t s_loops[LOOPS];

/******************************************************************************
 What a loop does
******************************************************************************/

/* The memory operand of an instruction, whose words end before @pc. Returns the address of the
 * next, 0 if it is of another kind. */
static UINT32 decode_operand(loop_t *loop, UINT32 op, UINT32 pc, int size, bool writes)
{
   access_t *access;

   if (loop->num_accesses == MAX_ACCESSES)
      return 0;
   access         = &loop->accesses[loop->num_accesses++];
   access->base   = 0;
   access->size   = (UINT8)size;
   access->writes = writes;
   access->addr   = 0;
   switch ((op >> 3) & 7)
   {
      case 5:                    /* (d16,An) */
         access->addr = (UINT32)(INT32)(INT16)M68KFetch16(pc);
         pc          += 2;
         /* fall through */
      case 2:                    /* (An) */
         access->base = (UINT8)(8 + (op & 7));
         return (op & 7) == 7 ? 0 : pc;
      case 7:
         if ((op & 7) == 0)
         {
            access->addr = (UINT32)(INT32)(INT16)M68KFetch16(pc);
            return pc + 2;
         }
         if ((op & 7) == 1)
         {
            access->addr = M68KFetch32(pc);
            return pc + 4;
         }
   }
   return 0;
}

static bool count(loop_t *loop, unsigned reg, int step, bool is_long)
{
   if (loop->counter >= 0)
      return false;
   loop->counter = (INT8)reg;
   loop->step    = (INT8)step;
   loop->is_long = is_long;
   return true;
}

/* False if it does something else than to wait and to count, or that is not known */
static bool decode(loop_t *loop)
{
   const UINT32 last   = loop->branch;
   UINT32 pc           = loop->head;
   int flags           = FLAGS_UNKNOWN;

   loop->is_long          = false;
   loop->is_dbf           = false;
   loop->counter          = -1;
   loop->step             = 0;
   loop->num_instructions = 0;
   loop->num_accesses     = 0;
   loop->loaded           = 0;
   /* It has to be in ROM */
   if (loop->head - m68ki_cpu.rom_start >= m68ki_cpu.rom_ends || last + 4 - m68ki_cpu.rom_start >= m68ki_cpu.rom_ends)
      return false;

   while (pc <= last)
   {
      const UINT32 at     = pc;
      const UINT32 op     = M68KFetch16(pc);
      const unsigned size = 1u << ((op >> 6) & 3);
      const unsigned reg  = op & 7;

      if (loop->num_instructions == MAX_INSTRUCTIONS)
         return false;
      loop->at[loop->num_instructions++] = pc;
      pc += 2;

      if ((op & 0xF000) == 0x6000)                                   /* bra, bcc */
      {
         const unsigned condition = (op >> 8) & 15;
         UINT32 to                = pc + (UINT32)(INT32)(INT8)op;

         if (condition == 1 || (op & 0xFF) == 0xFF)
            return false;
         if (!(op & 0xFF))
         {
            to   = pc + (UINT32)(INT32)(INT16)M68KFetch16(pc);
            pc  += 2;
         }
         if (condition && flags == FLAGS_UNKNOWN)
            return false;
         if (condition && flags == FLAGS_BIT && condition != 6 && condition != 7)
            return false;                                            /* it only sets z */
         if (at != last)
         {
            /* One on the way out that is not taken. If it was, that would show. */
            if (!condition || flags == FLAGS_COUNTER)
               return false;
            continue;
         }
         if (condition && flags == FLAGS_COUNTER)
         {
            /* bne, bpl, bge and bgt: down to 0 */
            if (loop->step >= 0 || !(condition == 6 || condition == 10 || condition == 12 || condition == 14))
               return false;
         }
         return to == loop->head;
      }
      if ((op & 0xFFF8) == 0x51C8)                                   /* dbf */
      {
         loop->is_dbf = true;
         return at == last && count(loop, reg, -1, false) && !(loop->loaded & 1u << reg)
            && pc + (UINT32)(INT32)(INT16)M68KFetch16(pc) == loop->head;
      }
      if ((op & 0xFFC0) == 0x50C0)                                   /* st */
         pc = decode_operand(loop, op, pc, 1, true);
      else if ((op & 0xF038) == 0x5000 && (size == 2 || size == 4))  /* addq, subq to Dn */
      {
         const int number = (int)((((op >> 9) & 7) - 1) & 7) + 1;

         if (!count(loop, reg, op & 0x0100 ? -number : number, size == 4) || (loop->loaded & 1u << reg))
            return false;
         flags = FLAGS_COUNTER;
      }
      else if ((op & 0xFF00) == 0x4A00 && size <= 4)                 /* tst */
      {
         pc    = decode_operand(loop, op, pc, (int)size, false);
         flags = FLAGS_MEMORY;
      }
      else if ((op & 0xFF00) == 0x0C00 && size <= 4)                 /* cmpi */
      {
         pc    = decode_operand(loop, op, pc + (size == 4 ? 4 : 2), (int)size, false);
         flags = FLAGS_MEMORY;
      }
      else if ((op & 0xFFC0) == 0x0800)                              /* btst #n */
      {
         pc    = decode_operand(loop, op, pc + 2, 1, false);
         flags = FLAGS_BIT;
      }
      else if ((op & 0xC1C0) == 0 && (op & 0x3000))                  /* move to Dn */
      {
         const unsigned to = (op >> 9) & 7;

         if (loop->counter == (INT8)to)
            return false;
         loop->loaded |= (UINT16)(1u << to);
         pc    = decode_operand(loop, op, pc, (op & 0x3000) == 0x1000 ? 1 : (op & 0x3000) == 0x3000 ? 2 : 4, false);
         flags = FLAGS_MEMORY;
      }
      else if (op != 0x4E71)                                         /* nop */
         return false;
      if (!pc)
         return false;
   }
   return false;
}

/* Whether the memory that it uses is such that nothing happens there until the end of the run */
static bool is_steady(const loop_t *loop)
{
   const bus_t *bus = loop->bus;
   int i, k;

   if (loop->num_accesses && !bus->steady)
      return false;
   for (i = 0; i < loop->num_accesses; i++)
   {
      const access_t *access = &loop->accesses[i];
      const UINT32 addr      = ADDRESS_68K(access->addr + (access->base ? REG_DA[access->base] : 0));

      for (k = 0; k < access->size; k += 2)
         if (!bus->steady(bus->object, addr + (UINT32)k, access->writes))
            return false;
   }
   return true;
}

/* How often it can do the same again. The carry and the overflow stay clear and the counter positive. */
static UINT32 iterations_left(const loop_t *loop)
{
   UINT32 value, highest, step;

   if (loop->counter < 0)
      return 0xFFFFFFFF;
   value   = REG_D[loop->counter];
   if (loop->is_dbf)
      return value & 0xFFFF;     /* it ends with what comes after 0 */
   highest = loop->is_long ? 0x7FFFFFFF : 0x7FFF;
   if (!loop->is_long)
      value &= 0xFFFF;
   step    = (UINT32)(loop->step < 0 ? -loop->step : loop->step);
   if (value > highest || !value)
      return 0;
   if (loop->step > 0)
      return value < step ? 0 : (highest - value) / step;
   /* It was negative before: that has set the overflow, which the next ones clear */
   if (value > highest - step)
      return 0;
   /* bne might miss the 0 */
   return (value - 1) / step;
}

void m68k_forget_loops(void)
{
   memset(s_loops, 0, sizeof(s_loops));
}

void m68k_follow_loop(void)
{
   loop_t *loop    = &s_loops[(REG_PPC >> 1) & (LOOPS - 1)];
   const int start = GET_CYCLES();
   UINT32 count;
   int cost, i;

   if (loop->branch != REG_PPC || loop->head != REG_PC || loop->bus != m68ki_cpu.bus)
   {
      loop->bus    = m68ki_cpu.bus;
      loop->branch = REG_PPC;
      loop->head   = REG_PC;
      loop->waits  = decode(loop);
   }
   if (!loop->waits || start <= 0 || !is_steady(loop))
      return;

   for (i = 0; i < loop->num_instructions; i++)
   {
      if (REG_PC != loop->at[i] || GET_CYCLES() <= 0)
         return;
      REG_PPC = REG_PC;
      REG_IR  = m68ki_read_imm_16();
      m68ki_instruction_jump_table[REG_IR]();
      USE_CYCLES(CYC_INSTRUCTION[REG_IR]);
   }
   cost            = start - GET_CYCLES();
   if (REG_PC != loop->head || GET_CYCLES() <= 1 || cost <= 0)
      return;

   count           = MIN(iterations_left(loop), (UINT32)(GET_CYCLES() - 1) / (UINT32)cost);
   USE_CYCLES((int)count * cost);
   if (loop->counter >= 0)
   {
      UINT32 *reg        = &REG_D[loop->counter];
      const UINT32 value = *reg + count * (UINT32)(INT32)loop->step;

      *reg         = loop->is_long ? value : (*reg & 0xFFFF0000) | (value & 0xFFFF);
   }
}
