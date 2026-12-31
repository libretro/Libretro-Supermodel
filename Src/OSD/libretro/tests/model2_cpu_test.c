/*
 * The i960, the MB86233, the SHARC and the MB86235 of the Model 2: what their boards rely on.
 */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "BlockFile.h"
#include "CPU/I960/I960.h"
#include "CPU/MB86233/MB86233.h"
#include "CPU/MB86235/MB86235.h"
#include "CPU/SHARC/SHARC.h"
#include "OSD/Logger.h"

static unsigned failures;

#define CHECK(condition) \
   do { if (!(condition)) { printf("model2_cpu_test.c:%d: %s\n", __LINE__, #condition); failures++; } } while (0)

enum Result ErrorLog(const char *fmt, ...)
{
   (void)fmt;
   return FAIL;
}

void DebugLogMessage(const char *fmt, ...)
{
   (void)fmt;
}

static UINT8 state[300 * 1024];

/******************************************************************************
 i960
******************************************************************************/

#define ROM_SIZE  0x100000
#define RAM_SIZE  0x40000
#define RAM       0x200000
#define FIFO      0x884000
#define PRCB      0x100
#define IRQ_TABLE (RAM + 0x1000)
#define STACK     (RAM + 0x2000)
#define CODE      0x1000

/* What is on the stack after calls, and how long they took */
#define I960_FLUSHED 0x25279C1Eu
#define I960_FRAMES  0x8647C441u

static UINT32 rom[ROM_SIZE / 4], ram[RAM_SIZE / 4];
static i960_t cpu, slow_cpu;
static bus_t bus;
static UINT32 fifo[16];
static unsigned fifo_count, fifo_reads, delayed_calls, bus_accesses;

static UINT32 bus_get(void *object, UINT32 addr)
{
   UINT32 data = 0;

   (void)object;
   bus_accesses++;
   if (addr != FIFO)
      return 0;
   if (!fifo_count)
   {
      i960_stall(&cpu);
      return 0;
   }
   data = fifo[0];
   memmove(fifo, fifo + 1, sizeof(fifo) - sizeof(fifo[0]));
   fifo_count--;
   fifo_reads++;
   return data;
}

static bool steps(void *object, UINT32 addr)
{
   (void)object;
   return addr != FIFO;
}

static void delayed(void *object)
{
   (void)object;
   delayed_calls++;
}

static void start_i960(const UINT32 *code, size_t size)
{
   int i;

   memset(rom, 0, sizeof(rom));
   memset(ram, 0, sizeof(ram));
   rom[1]                = PRCB;
   rom[3]                = CODE;
   rom[(PRCB + 20) / 4]  = IRQ_TABLE;
   rom[(PRCB + 24) / 4]  = STACK;
   memcpy(&rom[CODE / 4], code, size);
   for (i = 0; i < 248; i++)
      ram[(IRQ_TABLE - RAM + 36) / 4 + i] = 0x4000;     /* one handler for all */
   rom[0x4000 / 4]       = 0x59840801 | (16u << 14);   /* addo 1, g0, g0 */
   rom[0x4004 / 4]       = 0x0A000000;                 /* ret */

   bus_init(&bus, NULL);
   bus.read32 = bus_get;
   i960_init(&cpu, &bus, steps);
   i960_map(&cpu, 0, ROM_SIZE, ~0u, rom, NULL);
   i960_map(&cpu, RAM, RAM_SIZE, ~0u, ram, ram);
   i960_reset(&cpu);
   fifo_count    = 0;
   fifo_reads    = 0;
   delayed_calls = 0;
   bus_accesses  = 0;
}

static void save_and_load_i960(void)
{
   blockfile_t file;
   const i960_t before = cpu;

   blockfile_open_write(&file, state, sizeof(state));
   i960_save_state(&cpu, &file, "cpu");
   CHECK(blockfile_finish(&file));
   memset(cpu.r, 0xAA, sizeof(cpu.r));
   memset(cpu.fp, 0xAA, sizeof(cpu.fp));
   memset(cpu.frames, 0xAA, sizeof(cpu.frames));
   cpu.ip       = 0;
   cpu.depth    = 99;
   cpu.in_burst = !cpu.in_burst;
   blockfile_open_read(&file, state, sizeof(state));
   i960_load_state(&cpu, &file, "cpu");
   CHECK(!memcmp(cpu.r, before.r, sizeof(cpu.r)) && !memcmp(cpu.fp, before.fp, sizeof(cpu.fp))
         && !memcmp(cpu.frames, before.frames, sizeof(cpu.frames)));
   CHECK(cpu.ip == before.ip && cpu.depth == before.depth && cpu.in_burst == before.in_burst);
}

/* An instruction on registers: src1 r4, src2 r5, to r6 */
#define REG(opcode, function)  (((UINT32)(opcode) << 24) | (6u << 19) | (5u << 14) | ((UINT32)(function) << 7) | 4)

static UINT32 result_of(UINT32 op, UINT32 a, UINT32 b)
{
   start_i960(&op, sizeof(op));
   cpu.r[4] = a;
   cpu.r[5] = b;
   cpu.r[6] = 0x12345678;
   i960_run(&cpu, 1);
   return cpu.r[6];
}

static void test_i960_arithmetic(void)
{
   CHECK(result_of(REG(0x59, 0x0), 7, 5) == 12);
   CHECK(result_of(REG(0x59, 0x2), 7, 5) == (UINT32)-2);
   CHECK(result_of(REG(0x59, 0xC), 32, 1) == 0);                    /* shlo */
   CHECK(result_of(REG(0x59, 0xB), 40, 0x80000000) == ~0u);         /* shri */
   CHECK(result_of(REG(0x59, 0xA), 1, (UINT32)-3) == (UINT32)-1);   /* shrdi */
   CHECK(result_of(REG(0x59, 0xD), 0, 0x80000001) == 0x80000001);   /* rotate */
   CHECK(result_of(REG(0x59, 0xD), 4, 0x80000001) == 0x18);

   /* Divisions that hosts trap on */
   CHECK(result_of(REG(0x70, 0xB), 0, 5) == 0);
   CHECK(result_of(REG(0x70, 0x8), 0, 5) == 0x12345678);
   CHECK(result_of(REG(0x74, 0xB), 0, 5) == 0x12345678);
   CHECK(result_of(REG(0x74, 0xB), ~0u, 0x80000000) == 0x80000000);
   CHECK(result_of(REG(0x74, 0x8), ~0u, 0x80000000) == 0);
   CHECK(result_of(REG(0x74, 0x9), 3, (UINT32)-1) == 2);            /* modi */
   CHECK(result_of(REG(0x74, 0x8), 3, (UINT32)-1) == (UINT32)-1);   /* remi */

   /* The carry goes where "equal" is */
   CHECK(result_of(REG(0x5B, 0x0), 1, ~0u) == 0 && (cpu.ac & 7) == 2);
   CHECK(result_of(REG(0x5B, 0x0), 1, 0x7FFFFFFF) == 0x80000000 && (cpu.ac & 7) == 1);
   CHECK(result_of(REG(0x5B, 0x2), 0, 5) == 4 && (cpu.ac & 7) == 2);

   CHECK(result_of(REG(0x64, 0x1), 0x00800001, 0) == 23 && (cpu.ac & 7) == 2);
   CHECK(result_of(REG(0x64, 0x1), 0, 0) == ~0u && (cpu.ac & 7) == 0);

   /* Conversions of what does not fit: 1e20, NaN, and halves to the even one */
   CHECK(result_of(REG(0x6C, 0x2), 0x60AD78EC, 0) == 0x7FFFFFFF);
   CHECK(result_of(REG(0x6C, 0x2), 0x7FC00000, 0) == 0x80000000);
   CHECK(result_of(REG(0x6C, 0x0), 0x40200000, 0) == 2);
   CHECK(result_of(REG(0x6C, 0x0), 0x40600000, 0) == 4);
}

/* Extended reals have to survive a trip through three registers */
static void test_i960_extended(void)
{
   static const double values[] = { 0.0, 1.0, -1.5, 3.1415926535897931, 1e300, -1e-300, 4.9e-324 };
   static const UINT32 code[] =
   {
      0x6E000000 | (8u << 19) | (9u << 7) | 0x800,              /* movre fp0, r8 */
      0x6E000000 | (1u << 19) | 0x2000 | (9u << 7) | 8          /* movre r8, fp1 */
   };
   unsigned i;

   for (i = 0; i < sizeof(values) / sizeof(values[0]); i++)
   {
      start_i960(code, sizeof(code));
      cpu.fp[0] = values[i];
      i960_run(&cpu, 16);
      CHECK(!memcmp(&cpu.fp[1], &values[i], sizeof(double)));
   }
   CHECK(cpu.r[10] == 16383 - 1074 && cpu.r[9] == 0x80000000 && !cpu.r[8]);
}

/* More calls than there are register sets in the chip */
static void test_i960_calls(void)
{
   static const UINT32 code[] =
   {
      0x59200000 | 0x1000 | (0u << 14) | 0x800 | 7,             /* addo 7, 0, r4 */
      0x09000008,                                               /* call .+8 */
      0x08000000,                                               /* b . */
      0x59840801 | (16u << 14),                                 /* addo 1, g0, g0 */
      0x3A000000 | (10u << 19) | 0x2000 | (16u << 14) | 8,      /* cmpibe 10, g0, .+8 */
      0x09FFFFF8,                                               /* call .-8 */
      0x0A000000                                                /* ret */
   };
   int i;

   start_i960(code, sizeof(code));
   for (i = 0; i < 40; i++)
   {
      i960_run(&cpu, 10);
      save_and_load_i960();
   }
   CHECK(cpu.r[16] == 10);
   CHECK(cpu.r[4] == 7);
   CHECK(cpu.ip == CODE + 8);
   CHECK(cpu.depth == 0 && cpu.r[I960_FP] == STACK);
}

/* A load of four words from a FIFO that has not got them all yet */
/* More calls than the chip has registers for: the others are on the stack */
static void test_i960_frames(void)
{
   static const UINT32 code[] =
   {
      0x09000008,                                               /* call .+8 */
      0x08000000,                                               /* b . */
      0x59840801 | (16u << 14),                                 /* addo 1, g0, g0 */
      0x59000000 | (5u << 19) | 0x800 | (16u << 14),            /* addo 0, g0, r5 */
      0x59000000 | (14u << 19) | 0x800 | (16u << 14) | 2,       /* addo 2, g0, r14 */
      0x59000000 | (15u << 19) | 0x800 | (16u << 14) | 3,       /* addo 3, g0, r15 */
      0x3A000000 | (12u << 19) | 0x2000 | (16u << 14) | 8,      /* cmpibe 12, g0, .+8 */
      0x09FFFFEC,                                               /* call .-20 */
      0x66000680,                                               /* flushreg */
      0x59000000 | (17u << 19) | (17u << 14) | 5,               /* addo r5, g1, g1 */
      0x59000000 | (18u << 19) | (18u << 14) | 15,              /* addo r15, g2, g2 */
      0x0A000000                                                /* ret */
   };
   UINT32 results[2];
   UINT32 hash;
   int run, i;

   for (run = 0; run < 2; run++)
   {
      int cycles = 0;

      start_i960(code, sizeof(code));
      if (run)                                                  /* no flushreg */
         rom[CODE / 4 + 8] = 0x59000000 | (6u << 19) | 0x800 | (5u << 14) | 1;
      i960_set_waits(&cpu, RAM, RAM_SIZE, 3);
      for (i = 0; i < 2000 && cpu.ip != CODE + 4; i++)
         cycles += i960_run(&cpu, 1);
      CHECK(cpu.r[16] == 12 && cpu.r[17] == 78 && cpu.r[18] == 78 + 12 * 3 && cpu.ip == CODE + 4 && !bus_accesses);
      CHECK(cpu.depth == 0 && cpu.r[I960_FP] == STACK);
      hash = 2166136261u;
      for (i = 0; i < 0x1000 / 4; i++)
         hash = (hash ^ ram[(STACK - RAM) / 4 + i]) * 16777619u;
      results[run] = hash ^ (UINT32)cycles;
   }
   if (results[0] != I960_FLUSHED || results[1] != I960_FRAMES)
      printf("model2_cpu_test: i960 %08lX, %08lX\n", (unsigned long)results[0], (unsigned long)results[1]);
   CHECK(results[0] == I960_FLUSHED && results[1] == I960_FRAMES);

   /* A frame that is in memory only in part, and one where nothing can be written */
   start_i960(code, sizeof(code));
   i960_map(&cpu, RAM, 0x3000 + 32, ~0u, ram, ram);
   for (i = 0; i < 16; i++)
      ram[0x3000 / 4 + i] = 99;
   cpu.depth       = 99;
   cpu.r[I960_FP]  = RAM + 0x3000;
   cpu.r[5]        = 55;
   cpu.r[15]       = 1515;
   i960_run(&cpu, 1);
   CHECK(cpu.ip == CODE + 8 && cpu.depth == 100 && ram[0x3000 / 4 + 5] == 55 && ram[0x3000 / 4 + 15] == 99);
   start_i960(code, sizeof(code));
   cpu.depth       = 99;
   cpu.r[I960_FP]  = 0x8000;
   cpu.r[5]        = 55;
   i960_run(&cpu, 1);
   CHECK(cpu.depth == 100 && !rom[0x8000 / 4 + 5]);
}

/* Loops that count down, in a register and in memory: whether they are skipped, which takes a longer run than of an
 * instruction, makes no difference */
static void test_i960_counting(void)
{
   static const UINT32 code[][9] =
   {
      {
         0x5CA01E05,                  /* mov 5,g4 */
         0x59A50901, 0x3DA55FFC,      /* subo 1,g4,g4; cmpibne g4,g5 to it */
         0x90A7E040, 0x59A50901, 0x92A7E040, 0x90A7E040, 0x3D053FF0,   /* the same with 40(fp), to 0 */
         0x08FFFFE0                   /* and again */
      },
      /* One that takes less time from the tenth iteration on */
      {
         0x59A50801, 0x34552010,      /* addo 1,g4,g4; cmpobl 10,g4 over */
         0x5CB01E05, 0x5CB01E05, 0x5CB01E05,   /* mov 5,g6 */
         0x35FD3FEC,                  /* cmpobne 31,g4 to it */
         0x5CA01E00, 0x08FFFFE4       /* mov 0,g4; and again */
      },
      /* One that calls a function */
      {
         0x09000010, 0x35053FFC,      /* call; cmpobne 0,g4 to it */
         0x5CA01E1F, 0x08FFFFF4,      /* mov 31,g4; and again */
         0x59A50901, 0x5C281614, 0x0A000000    /* subo 1,g4,g4; mov g4,r5; ret */
      }
   };
   static UINT32 seen[2][300][51];
   static UINT8 memory[2][RAM_SIZE];
   int test, pass, i, k;

   for (test = 0; test < 3; test++)
   {
      for (pass = 0; pass < 2; pass++)
      {
         start_i960(code[test], sizeof(code[test]));
         cpu.r[21]        = ~(UINT32)0;
         cpu.r[I960_FP]   = RAM;
         cpu.r[I960_SP]   = RAM + 64;
         for (i = 0; i < 300; i++)
         {
            const int cycles = 1 + i * 37 % 900;
            int used         = 0;

            while (used < cycles)
               used         += i960_run(&cpu, pass ? cycles - used : 1);
            memcpy(seen[pass][i], cpu.r, 32 * sizeof(UINT32));
            seen[pass][i][32] = cpu.ac;
            seen[pass][i][33] = cpu.ip;
            seen[pass][i][34] = (UINT32)used;
            memcpy(&seen[pass][i][35], cpu.frames, 16 * sizeof(UINT32));
            if (i % 50 == 49)
               for (k = 0; k < 4; k++)
                  ((UINT8 *)ram)[0x40 + k] = (UINT8)(k < 2 ? i : 0);
         }
         memcpy(memory[pass], ram, RAM_SIZE);
      }
      CHECK(!memcmp(seen[0], seen[1], sizeof(seen[0])));
      CHECK(!memcmp(memory[0], memory[1], RAM_SIZE));
   }
}

static void test_i960_fifo(void)
{
   static const UINT32 code[] =
   {
      0xB0800000 | 0x3000 | (0u << 14), FIFO,                   /* ldq FIFO, g0 */
      0x59A00000 | 0x1000 | 0x800 | 1,                          /* addo 1, 0, g4 */
      0x08000000
   };
   int used;

   start_i960(code, sizeof(code));
   fifo[0]    = 11;
   fifo[1]    = 22;
   fifo_count = 2;
   used       = i960_run(&cpu, 100);
   CHECK(used < 20);                    /* the rest of the run is given up */
   CHECK(cpu.r[16] == 11 && cpu.r[17] == 22 && cpu.in_burst);
   save_and_load_i960();
   i960_run(&cpu, 100);
   CHECK(cpu.in_burst && fifo_reads == 2);
   fifo[0]    = 33;
   fifo[1]    = 44;
   fifo_count = 2;
   i960_run(&cpu, 20);
   CHECK(cpu.r[18] == 33 && cpu.r[19] == 44 && cpu.r[20] == 1 && fifo_reads == 4);
}

/* A line stays held until the priority allows the interrupt, which is then
 * taken before the next instruction */
static void test_i960_interrupts(void)
{
   static const UINT32 code[] =
   {
      0x59200000 | (4u << 14) | 0x800 | 1,                      /* addo 1, r4, r4 */
      0x08FFFFFC                                                /* b .-4 */
   };
   UINT32 count;

   start_i960(code, sizeof(code));
   cpu.icr = 0x000000A0;                /* line 0: vector A0, of priority 20 */
   cpu.pc  = 0x00142002;                /* the CPU has the same */
   i960_set_irq(&cpu, 0, true);
   i960_run(&cpu, 50);
   CHECK(cpu.r[16] == 0);
   save_and_load_i960();
   cpu.pc  = 0x00132002;
   i960_run(&cpu, 50);
   CHECK(cpu.r[16] == 1);
   i960_run(&cpu, 50);
   CHECK(cpu.r[16] == 1);               /* once for each time it is asserted */
   count   = cpu.r[4];
   CHECK(count > 10 && PRCB == cpu.prcb);
   i960_set_irq(&cpu, 0, false);
   i960_set_irq(&cpu, 0, true);
   i960_run(&cpu, 50);
   CHECK(cpu.r[16] == 2 && cpu.r[4] > count);
   CHECK(cpu.pc == 0x00132002);

   for (count = 0; count < 8; count++)
   {
      /* It is taken right after the instruction that lowers the priority, on whichever line it is,
       * and whether it could have been taken before or not */
      static const UINT32 lowers[] =
      {
         0x59200000 | (4u << 14) | 0x800 | 1,
         0x65000000 | (5u << 19) | (6u << 14) | (5u << 7),      /* modpc r6, r5 */
         0x59380000 | (7u << 14) | 0x800 | 1                    /* addo 1, r7, r7 */
      };

      start_i960(lowers, sizeof(lowers));
      cpu.icr  = 0xA0u << (8 * (count & 3));
      cpu.pc   = count & 4 ? 0x00132002 : 0x00142002;
      i960_set_irq(&cpu, (int)(count & 3), true);
      cpu.pc   = 0x00142002;
      cpu.r[5] = 0x00130000;
      cpu.r[6] = 0x001F0000;
      i960_run(&cpu, 12);
      CHECK(cpu.ip == 0x4000 && !cpu.r[16]);
   }

   start_i960(code, sizeof(code));
   cpu.pc = 0x00132002;
   i960_call_after(&cpu, 5, delayed);
   i960_run(&cpu, 3);
   CHECK(delayed_calls == 0);
   i960_run(&cpu, 6);
   CHECK(delayed_calls == 1);
}

/* Memory that is mapped is not looked for on the bus, and takes what it is said to */
static void test_i960_memory(void)
{
   static const UINT32 code[] =
   {
      0x90200000 | 0x3000 | (0u << 14), RAM + 0x101,            /* ld, not aligned */
      0x8A200000 | 0x3000 | (0u << 14), RAM + 0x20A,            /* stos r4 */
      0x82200000 | 0x3000 | (0u << 14), 0x100,                  /* stob r4, to the ROM */
      0x08000000
   };
   int fast;

   start_i960(code, sizeof(code));
   ram[0x100 / 4] = 0x33221100;
   ram[0x104 / 4] = 0x77665544;
   fast = i960_run(&cpu, 5);
   CHECK(cpu.r[4] == 0x44332211 && !bus_accesses && fast == 6);
   i960_run(&cpu, 5);
   CHECK(ram[0x208 / 4] == 0x22110000);
   i960_run(&cpu, 5);
   CHECK(rom[PRCB / 4] == 0);

   start_i960(code, sizeof(code));
   i960_set_waits(&cpu, RAM, RAM_SIZE, 3);
   CHECK(i960_run(&cpu, 5) == 4 + 4 * 3);
}

#define STATUS    0x98000C          /* on the bus. The rest of it counts the accesses. */

static UINT32 status_get(void *object, UINT32 addr)
{
   (void)object;
   i960_wait(&cpu, 2);
   return addr == STATUS ? 4 : ++bus_accesses;
}

static bool is_steady(void *object, UINT32 addr)
{
   (void)object;
   return addr == STATUS;
}

static UINT32 next_random(UINT32 *number)
{
   *number = *number * 1664525 + 1013904223;
   return *number >> 8;
}

/* Runs a loop in turns of all lengths. With @skips off, all of its iterations. The hash is
 * of all that the CPU has after each. */
static UINT32 run_loop(const UINT32 *code, size_t size, bool skips, UINT32 number)
{
   UINT32 hash = 2166136261u;
   int i, k;

   start_i960(code, size);
   bus.read32 = status_get;
   cpu.steady = is_steady;
   cpu.in_loop = !skips;            /* it does not look at loops within one */
   ram[0]     = 4;
   ram[1]     = 0x01020304;
   for (i = 0; i < 32; i++)
      if (i != I960_FP && i != I960_SP)
         cpu.r[i] = next_random(&number) & 7;
   for (i = 0; i < 12; i++)
   {
      hash    = (hash ^ (UINT32)i960_run(&cpu, (int)(next_random(&number) % 300) + 1)) * 16777619u;
      for (k = 0; k < 32; k++)
         hash = (hash ^ cpu.r[k]) * 16777619u;
      hash    = (hash ^ cpu.ip) * 16777619u;
      hash    = (hash ^ cpu.pip) * 16777619u;
      hash    = (hash ^ cpu.ac) * 16777619u;
      hash    = (hash ^ bus_accesses) * 16777619u;
      if (i == 5)                   /* the code is another */
         rom[CODE / 4] = 0x59281803;   /* r5 is 3 */
      if (i == 8)                   /* what it waits for */
         ram[0] = 0;
   }
   return hash;
}

/* Loops that wait are not run for all of their iterations, which nothing may show. Of
 * loops made up of anything, some wait and some do not. */
static void test_i960_loops(void)
{
   static const UINT8 functions[] = { 0x00, 0x00, 0x02, 0x08, 0x0B };
   UINT32 number  = 1;
   unsigned wrong = 0, waited = 0;
   unsigned i;

   for (i = 0; i < 5000; i++)
   {
      const unsigned length = 1 + next_random(&number) % 5;
      const bool inner      = next_random(&number) % 8 == 0;
      UINT32 code[16];
      unsigned words = 0, k;

      memset(code, 0, sizeof(code));
      for (k = 0; k < length; k++)
      {
         const UINT32 dst  = (4 + next_random(&number) % 5) << 19;
         const UINT32 src1 = 4 + next_random(&number) % 5;
         const UINT32 src2 = (4 + next_random(&number) % 5) << 14;

         switch (next_random(&number) % 8)
         {
            case 0:                 /* ld, from memory and the bus */
            case 1:
               code[words++] = 0x90003000 | dst;
               code[words++] = next_random(&number) % 2 ? STATUS : next_random(&number) % 8 ? RAM : STATUS + 4;
               break;
            case 2:                 /* ldob, by a register */
               code[words++] = 0x80003400 | dst | src2;
               code[words++] = RAM;
               break;
            case 3:                 /* addo, a counter */
               code[words++] = next_random(&number) % 2 ? 0x59000800 | dst | dst >> 5 | (src1 & 3)
                  : 0x59001000 | dst | src2 % 0x10000 | dst >> 19;
               break;
            case 4:                 /* add, subtract, shift */
               code[words++] = 0x59000000 | dst | src2 | (UINT32)functions[next_random(&number) % sizeof(functions)] << 7 | src1;
               break;
            case 5:                 /* and */
               code[words++] = 0x58000880 | dst | src2 | (src1 & 5);
               break;
            case 6:                 /* mov, cmpi */
               code[words++] = next_random(&number) % 2 ? 0x5C000600 | dst | src1 : 0x5A000080 | src2 | src1;
               break;
            default:                /* a branch out of it, or within */
               code[words]   = 0x3D000000 | dst | src2 | (inner ? 8 : (12 - words) * 4);
               words++;
               break;
         }
      }
      switch (next_random(&number) % 3)
      {
         case 0:                    /* cmpibe, cmpible */
            code[words] = (next_random(&number) % 2 ? 0x3A000000 : 0x3E000000) | (4 + next_random(&number) % 5) << 19
               | (4 + next_random(&number) % 5) << 14 | ((0u - words * 4) & 0x1FFC);
            break;
         case 1:                    /* be */
            code[words] = 0x12000000 | ((0u - words * 4) & 0xFFFFFC);
            break;
         default:                   /* b */
            code[words] = 0x08000000 | ((0u - words * 4) & 0xFFFFFC);
            break;
      }
      for (k = words + 1; k < 16; k++)
         code[k]     = 0x08000000;  /* b to itself */
      if (run_loop(code, sizeof(code), true, number) != run_loop(code, sizeof(code), false, number))
         wrong++;
      run_loop(code, sizeof(code), true, number);
      for (k = 0; k < I960_LOOPS; k++)
         waited     += cpu.loops[k].branch && cpu.loops[k].head == CODE;
   }
   CHECK(!wrong);
   CHECK(waited > 250 && waited < 4000);
   if (wrong)
      printf("model2_cpu_test: %u loops of the i960 went wrong\n", wrong);
}

/* Whether a loop is known to do nothing until something outside of the CPU changes */
static bool waits_on(UINT32 addr, bool is_shared)
{
   UINT32 code[4];

   code[0] = 0x90A03000;                                        /* ld addr, r20 */
   code[1] = addr;
   code[2] = 0x3A000000 | (0u << 19) | 0x2000 | (20u << 14) | 0x1FF8;   /* cmpibe 0, r20, .-8 */
   code[3] = 0x08000000;
   start_i960(code, sizeof(code));
   cpu.steady = is_steady;
   if (is_shared)
   {
      i960_map(&cpu, STATUS & ~0xFFFFFu, 0x1000, 0xFFF, ram, ram);
      i960_share(&cpu, STATUS);                                 /* that is not memory itself */
      i960_share(&cpu, RAM);
   }
   i960_run(&cpu, 200);
   return cpu.waits != 0;
}

static void test_i960_waits(void)
{
   CHECK(waits_on(RAM + 0x3000, false));
   CHECK(!waits_on(RAM + 0x3000, true));
   CHECK(waits_on(STATUS, false));
   CHECK(waits_on(STATUS, true));
   CHECK(!waits_on(0x700000, false));
   /* That is of the last run */
   CHECK(waits_on(RAM + 0x3000, false));
   ram[0x3000 / 4] = 1;
   while (cpu.ip != CODE + 12)
      i960_run(&cpu, 1);
   CHECK(!cpu.waits);
}

/* One that counts is one that waits too, for as long as it goes on */
static void test_i960_counts_on(void)
{
   static const UINT32 code[] = { 0x59A50901, 0x3D053FFC, 0x90B83000, 0x700000 };   /* subo 1,g4,g4; cmpibne 0,g4; ld */
   int longest = 0;
   int waits, i;

   for (i = 0; i < 400; i++)
   {
      start_i960(code, sizeof(code));
      cpu.r[20] = 300;
      i960_run(&cpu, 1 + i * 5);
      waits     = cpu.waits;
      if (waits > longest)
         longest = waits;
      if (waits)
      {
         i960_run(&cpu, waits);
         CHECK(cpu.ip < CODE + 8);
      }
   }
   CHECK(longest > 600 && longest < 0x10000);
}

static UINT32 random_word(UINT32 *number)
{
   const UINT32 upper = next_random(number);

   return upper << 16 ^ next_random(number);
}

/* Many instructions have functions of their own. They have to do the same as the one for all. */
static void test_i960_kinds(void)
{
   enum { WINDOW = 0x4000 };
   static UINT32 memory[2][WINDOW / 4];
   static i960_t start, first;
   static const UINT32 nothing = 0x08000000;
   UINT32 kind, op, special = 0;
   UINT32 seed = 1;
   int round, i;

   start_i960(&nothing, sizeof(nothing));
   start = cpu;
   for (kind = 0; kind < I960_KINDS; kind++)
   {
      const bool is_special = start.kinds[kind] != start.kinds[0];

      /* A few of the others are enough */
      special += is_special;
      if (!is_special && kind % 97)
         continue;
      for (round = 0; round < 4; round++)
      {
         int ran;

         op              = random_word(&seed);
         op              = (op & 0x00FFC07F) | kind >> 7 << 24 | (kind & 0x7F) << 7;
         rom[CODE / 4]     = op;
         rom[CODE / 4 + 1] = round & 1 ? RAM + (random_word(&seed) & 0xFFF) : random_word(&seed);
         memcpy(&cpu, &start, offsetof(i960_t, loops));
         cpu.ip          = CODE;
         cpu.ac          = random_word(&seed) & 0xC0000007;
         for (i = 0; i < 32; i++)
         {
            const UINT32 number = random_word(&seed);

            cpu.r[i]     = number & 0x100 ? RAM + 0x1000 + (number & 0xFFF & (round & 2 ? ~0u : ~3u)) : number & 0x200 ? number >> 27
               : number & 0x400 ? (number & 0x807FFFFF) | (120 + (number >> 11 & 15)) << 23 : number;
         }
         for (i = 0; i < 4; i++)
            cpu.fp[i]    = (double)(INT32)random_word(&seed) / 1024.0;
         cpu.r[I960_FP] &= ~63u;
         fifo_count      = 0;
         for (i = 0; i < WINDOW / 4; i += 7)
            ram[i]       = random_word(&seed);
         memcpy(memory[0], ram, WINDOW);
         memcpy(&first, &cpu, offsetof(i960_t, loops));

         ran             = i960_run(&cpu, 1);
         memcpy(memory[1], ram, WINDOW);
         memcpy(&slow_cpu, &cpu, offsetof(i960_t, loops));
         memcpy(&cpu, &first, offsetof(i960_t, loops));
         memset(&cpu.kinds[kind], start.kinds[0], 1);
         memcpy(ram, memory[0], WINDOW);
         if (     i960_run(&cpu, 1) != ran || memcmp(ram, memory[1], WINDOW) || cpu.ip != slow_cpu.ip || cpu.ac != slow_cpu.ac
               || cpu.pc != slow_cpu.pc || cpu.fatal != slow_cpu.fatal || cpu.depth != slow_cpu.depth
               || cpu.in_burst != slow_cpu.in_burst || memcmp(cpu.r, slow_cpu.r, sizeof(cpu.r)) || memcmp(cpu.fp, slow_cpu.fp, sizeof(cpu.fp)))
         {
            CHECK(!"all functions of an instruction do the same");
            printf("model2_cpu_test: i960 %08lX\n", (unsigned long)op);
            return;
         }
         cpu.kinds[kind] = start.kinds[kind];
      }
   }
   CHECK(special > 300);
}

/******************************************************************************
 MB86233
******************************************************************************/

static UINT32 program[0x1000];
static mb86233_t tgp;
static mb86233_ports_t ports;
static UINT32 input, output;
static bool has_input;

static UINT32 read_io(void *object, UINT32 addr)
{
   (void)object;
   return addr * 2;
}

static void write_io(void *object, UINT32 addr, UINT32 data)
{
   (void)object;
   (void)addr;
   (void)data;
}

static UINT32 read_port(void *object, UINT32 port)
{
   (void)object;
   if (port != 1)
      return 0;
   if (!has_input)
      mb86233_stall(&tgp);
   has_input = false;
   return input;
}

static void write_port(void *object, UINT32 port, UINT32 data)
{
   (void)object;
   if (port == 2)
      output = data;
}

#define TGP_LOAD(reg, value)       (0x40000000u | ((UINT32)(reg) << 24) | ((value) & 0xFFFFFF))
#define TGP_MOVE(alu, from, to)    (0x1C000000u | ((UINT32)(alu) << 21) | (7u << 18) | (6u << 15) | ((UINT32)(to) << 9) | (from))
#define TGP_REPEAT(count)          (0x3C000000u | (2u << 17) | (count))
#define TGP_BRANCH(condition, to)  (0xBC000000u | ((UINT32)(condition) << 20) | (to))
#define TGP_A 0x10
#define TGP_B 0x13
#define TGP_D 0x19
#define TGP_P 0x1C

static void start_tgp(void)
{
   memset(program, 0, sizeof(program));
   ports.object     = NULL;
   ports.read_io    = read_io;
   ports.write_io   = write_io;
   ports.read_port  = read_port;
   ports.write_port = write_port;
   mb86233_init(&tgp, &ports, program, 0x1000);
   has_input        = false;
   output           = 0;
}

static void test_tgp(void)
{
   blockfile_t file;
   mb86233_t before;

   /* A float operation sees the registers as they were, and gets there after the move */
   start_tgp();
   program[0] = TGP_MOVE(0x06, TGP_P, TGP_D);
   tgp.a      = 0x3F800000;
   tgp.d      = 0x40000000;
   tgp.p      = 0x12345678;
   CHECK(mb86233_run(&tgp, 1) == 2 && tgp.d == 0x40400000);
   /* An integer one gets there first */
   start_tgp();
   program[0] = TGP_MOVE(0x1A, TGP_P, TGP_D);
   tgp.a      = 1;
   tgp.d      = 2;
   tgp.p      = 0x12345678;
   CHECK(mb86233_run(&tgp, 1) == 1 && tgp.d == 0x12345678);

   /* There are no infinities and no NaNs */
   start_tgp();
   program[0] = TGP_MOVE(0x10, TGP_A, TGP_A);
   tgp.d      = 0x3F800000;
   mb86233_run(&tgp, 1);
   CHECK(tgp.d == 0x7F7FFFFF);
   start_tgp();
   program[0] = TGP_MOVE(0x10, TGP_A, TGP_A);
   mb86233_run(&tgp, 1);
   CHECK(tgp.d == 0);
   start_tgp();
   program[0] = TGP_MOVE(0x07, TGP_A, TGP_A);
   tgp.a      = ~0u;
   mb86233_run(&tgp, 1);
   CHECK(tgp.d == 0x7F7FFFFF);

   /* A loop, and an instruction that is repeated */
   start_tgp();
   program[0] = TGP_LOAD(0x0C, 5);
   program[1] = TGP_MOVE(0x1A, TGP_B, TGP_B);
   program[2] = TGP_BRANCH(0x10, 1);
   program[3] = TGP_REPEAT(4);
   program[4] = TGP_MOVE(0x1A, TGP_B, TGP_B);
   tgp.a      = 1;
   CHECK(mb86233_run(&tgp, 1 + 2 * 5 + 1 + 4) == 16);
   CHECK(tgp.d == 9 && tgp.pc == 5 && tgp.c0 == 1);

   /* An empty FIFO: nothing has happened until there is something */
   start_tgp();
   program[0] = TGP_MOVE(0x1A, 0x21, 0x22);
   tgp.a      = 1;
   CHECK(mb86233_run(&tgp, 100) == 1);
   CHECK(tgp.pc == 0 && tgp.d == 0);
   before     = tgp;
   blockfile_open_write(&file, state, sizeof(state));
   mb86233_save_state(&tgp, &file, "tgp");
   CHECK(blockfile_finish(&file));
   tgp.a      = 77;
   tgp.pc     = 66;
   tgp.ram[5] = 55;
   blockfile_open_read(&file, state, sizeof(state));
   mb86233_load_state(&tgp, &file, "tgp");
   CHECK(tgp.a == before.a && tgp.pc == before.pc && tgp.ram[5] == before.ram[5]);
   input      = 0xCAFE;
   has_input  = true;
   mb86233_run(&tgp, 1);
   CHECK(output == 0xCAFE && tgp.pc == 1 && tgp.d == 1);
}

static mb86233_t tgps[2];
static mb86233_ports_t tgp_hash_ports;
static UINT32 tgp_hash;

static UINT32 hash_access(UINT32 what, UINT32 addr, UINT32 data)
{
   tgp_hash = ((tgp_hash ^ what ^ addr) * 16777619u ^ data) * 16777619u;
   return tgp_hash ^ tgp_hash >> 13;
}

static UINT32 hash_read_io(void *object, UINT32 addr)
{
   const UINT32 data = hash_access(0x10000, addr, 0);

   if (!(data & 7))
      mb86233_stall((mb86233_t*)object);
   return data;
}

static UINT32 hash_read_port(void *object, UINT32 port)
{
   const UINT32 data = hash_access(0x20000, port, 0);

   if (!(data & 7))
      mb86233_stall((mb86233_t*)object);
   return data;
}

static void hash_write_io(void *object, UINT32 addr, UINT32 data)
{
   (void)object;
   hash_access(0x30000, addr, data);
}

static void hash_write_port(void *object, UINT32 port, UINT32 data)
{
   if (!(hash_access(0x40000, port, data) & 3))
      mb86233_end_run((mb86233_t*)object);
}

/* Here, too, the functions that are made for some instructions have to do the same as the one for all */
static void test_tgp_kinds(void)
{
   static UINT32 program[4];
   static mb86233_ports_t ports[2];
   const UINT32 opcodes = 15;                                   /* the bits above say what an instruction does */
   UINT32 seed          = 7;
   UINT32 kind, special = 0;
   UINT8 any;
   int round, i, k;

   for (i = 0; i < 2; i++)
   {
      ports[i]            = tgp_hash_ports;
      ports[i].object     = &tgps[i];
      ports[i].read_io    = hash_read_io;
      ports[i].write_io   = hash_write_io;
      ports[i].read_port  = hash_read_port;
      ports[i].write_port = hash_write_port;
      mb86233_init(&tgps[i], &ports[i], program, 4);
   }
   program[0] = 0x04000000;                                     /* that there is not */
   mb86233_run(&tgps[0], 1);
   any = tgps[0].kinds[0];
   for (kind = 0; kind < 1u << (32 - opcodes); kind++)
   {
      program[0] = kind << opcodes;
      mb86233_reset(&tgps[0]);
      mb86233_run(&tgps[0], 1);
      if (tgps[0].kinds[0] != any)
         special++;
      if (tgps[0].kinds[0] == any ? kind % 211 != 0 : kind % 64 > 15 && kind % 7)
         continue;
      for (round = 0; round < 6; round++)
      {
         mb86233_t *tgp = &tgps[0];
         UINT32 hash;
         int ran;

         program[0]     = kind << opcodes | (random_word(&seed) & ((1u << opcodes) - 1));
         mb86233_reset(tgp);
         tgp->a         = random_word(&seed);
         tgp->b         = random_word(&seed);
         tgp->d         = round & 1 ? random_word(&seed) : tgp->a ^ (random_word(&seed) & 0x80000001);
         tgp->p         = random_word(&seed);
         tgp->st        = random_word(&seed);
         tgp->b0        = (UINT16)(random_word(&seed) & 0x3FF);
         tgp->b1        = (UINT16)(random_word(&seed) & 0x3FF);
         tgp->x0        = (UINT16)(random_word(&seed) & 0x3F);
         tgp->x1        = (UINT16)(random_word(&seed) & 0x3F);
         tgp->i0        = (UINT16)(random_word(&seed) & 3);
         tgp->i1        = (UINT16)(random_word(&seed) & 3);
         tgp->shift     = (UINT8)(random_word(&seed) & 31);
         tgp->mode      = (UINT16)(random_word(&seed) & 7);
         tgp->c0        = (UINT8)(1 + (random_word(&seed) & 3));
         tgp->repeat    = (UINT8)(1 + (random_word(&seed) & 1));
         for (i = 0; i < MB86233_RAM_WORDS; i++)
            tgp->ram[i] = random_word(&seed);
         memcpy(&tgps[1].st, &tgp->st, offsetof(mb86233_t, kinds) - offsetof(mb86233_t, st));
         memset(tgps[1].kinds, any, sizeof(tgps[1].kinds));

         k              = 2 + (round & 1);
         hash           = tgp_hash;
         ran            = mb86233_run(tgp, k);
         i              = (int)tgp_hash;
         tgp_hash       = hash;
         if (     mb86233_run(&tgps[1], k) != ran || tgp_hash != (UINT32)i
               || memcmp(&tgps[1].st, &tgp->st, offsetof(mb86233_t, kinds) - offsetof(mb86233_t, st)))
         {
            CHECK(!"all functions of an instruction do the same");
            printf("model2_cpu_test: MB86233 %08lX\n", (unsigned long)program[0]);
            return;
         }
      }
   }
   CHECK(special > 0x8000);
}

/******************************************************************************
 SHARC
******************************************************************************/

/* What all machines have to calculate: rounded towards zero, and to the nearest */
#define SHARC_TRUNCATED 0xDB323243u
#define SHARC_NEAREST   0x9C52AFF9u
#define SHARC_ALL       0xC0041CD2u   /* with numbers of all sizes, 0 and those that are none */

static sharc_t sharc, slow;
static sharc_ports_t sharc_ports;
static UINT32 from_host, to_host, num_written;

static UINT32 sharc_random(void)
{
   static UINT32 number = 1;

   number ^= number << 13;
   number ^= number >> 17;
   number ^= number << 5;
   return number;
}

static UINT32 sharc_read(void *object, UINT32 addr)
{
   (void)object;
   if (addr != 0x400000)
      return 0;
   sharc_set_flag(&sharc, 0, true);
   return from_host;
}

static void sharc_write(void *object, UINT32 addr, UINT32 data)
{
   (void)object;
   if (addr == 0xC00000)
   {
      to_host = data;
      num_written++;
   }
}

/* The host writes instructions as three words of 16 bits, the lowest one first */
static void start_sharc(const UINT16 (*instructions)[3], unsigned count)
{
   unsigned i;

   sharc_ports.read  = sharc_read;
   sharc_ports.write = sharc_write;
   sharc_init(&sharc, &sharc_ports);
   sharc_set_halt(&sharc, true);
   for (i = 0; i < 3 * (5 + count); i++)
      sharc_write_host_dma(&sharc, i, i < 15 ? 0 : instructions[i / 3 - 5][2 - i % 3]);
   CHECK(sharc_run(&sharc, 100) == 100 && sharc.state.pc == 0x20004);
   sharc_set_halt(&sharc, false);
}

/* Until there is something it does nothing else than look, which is not done one by one */
static void test_sharc_waits(void)
{
   static const UINT16 instructions[][3] =
   {
      { 0x0F10, 0x0040, 0x0000 },     /* I0 = 0x400000 */
      { 0x0F11, 0x00C0, 0x0000 },     /* I1 = 0xC00000 */
      { 0x0F20, 0x0000, 0x0000 },     /* M0 = 0 */
      { 0x0E32, 0x0000, 0x0001 },     /* DO the next one UNTIL NOT FLAG0 */
      { 0x0000, 0x0000, 0x0000 },
      { 0x403E, 0x0000, 0x0000 },     /* R0 = DM(M0, I0) */
      { 0x013E, 0x0002, 0x9000 },     /* R0 = R0 + 1 */
      { 0x423E, 0x8000, 0x0000 },     /* DM(M0, I1) = R0 */
      { 0x0612, 0x0002, 0x000D },     /* IF FLAG0 JUMP to this one */
      { 0x063E, 0x0002, 0x0008 }      /* JUMP to the loop */
   };
   blockfile_t file;
   int i;

   start_sharc(instructions, 10);
   sharc_set_flag(&sharc, 0, true);
   slow = sharc;
   CHECK(sharc_run(&sharc, 1000) == 1000);
   for (i = 0; i < 1000; i++)
      CHECK(sharc_run(&slow, 1) == 1);
   CHECK(!memcmp(&sharc.state, &slow.state, sizeof(sharc.state)));
   CHECK(sharc.waited > 980 && !slow.waited);
   CHECK(sharc.state.pc == 0x20009 && !num_written);

   blockfile_open_write(&file, state, sizeof(state));
   sharc_save_state(&sharc, &file, "sharc");
   CHECK(blockfile_finish(&file));
   sharc_reset(&sharc);
   blockfile_open_read(&file, state, sizeof(state));
   sharc_load_state(&sharc, &file, "sharc");
   CHECK(!memcmp(&sharc.state, &slow.state, sizeof(sharc.state)));

   from_host = 41;
   sharc_set_flag(&sharc, 0, false);
   CHECK(sharc_run(&sharc, 5) == 5 && num_written == 1 && to_host == 42);
   slow = sharc;
   CHECK(sharc_run(&sharc, 500) == 500 && sharc.state.pc == 0x2000D);
   for (i = 0; i < 500; i++)
      sharc_run(&slow, 1);
   CHECK(!memcmp(&sharc.state, &slow.state, sizeof(sharc.state)));
}

/* A NOP at the end of an endless loop is no wait */
static void test_sharc_loops(void)
{
   static const UINT16 endless[][3] =
   {
      { 0x0E3E, 0x0000, 0x0002 },     /* DO the next two UNTIL FOREVER */
      { 0x013E, 0x0002, 0x9000 },
      { 0x0000, 0x0000, 0x0000 }
   };
   static const UINT16 counted[][3] =
   {
      { 0x0C00, 0x0700, 0x0004 },     /* LCNTR = 7, DO the next four UNTIL LCE */
      { 0x0C00, 0x0300, 0x0001 },     /* LCNTR = 3, DO the next one UNTIL LCE */
      { 0x013E, 0x0002, 0x9000 },
      { 0x013E, 0x0002, 0x9110 },     /* R1 = R1 + 1 */
      { 0x013E, 0x0002, 0x9220 },
      { 0x063E, 0x0402, 0x0100 },     /* JUMP after two more */
      { 0x013E, 0x0002, 0x9330 },
      { 0x013E, 0x0002, 0x9330 },
      { 0x013E, 0x0002, 0x9330 }
   };

   start_sharc(endless, 3);
   CHECK(sharc_run(&sharc, 1 + 2 * 100) == 201 && sharc.state.r[0] == 100);
   start_sharc(counted, 9);
   CHECK(sharc_run(&sharc, 1 + 7 * 6 + 3) == 46);
   CHECK(sharc.state.r[0] == 21 && sharc.state.r[1] == 7 && sharc.state.r[2] == 7 && sharc.state.r[3] == 2);
   CHECK(!sharc.state.lstkp && !sharc.state.pcstkp && sharc.state.daddr == 0x20100);
}

static UINT32 sharc_compute(UINT32 operation, UINT32 x, UINT32 y, UINT32 mode)
{
   UINT16 instruction[1][3];

   instruction[0][0]    = 0x013E;
   instruction[0][1]    = (UINT16)(operation >> 16);
   instruction[0][2]    = (UINT16)(operation | 0x012);
   start_sharc((const UINT16 (*)[3])instruction, 1);
   sharc.state.mode1    = mode;
   sharc.state.r[1]     = x;
   sharc.state.r[2]     = y;
   sharc_run(&sharc, 1);
   return sharc.state.r[0];
}

#define FLOAT_ADD      0x081000
#define FLOAT_SUBTRACT 0x082000
#define FLOAT_AVERAGE  0x089000
#define FLOAT_FIX      0x0C9000
#define FLOAT_FLOAT    0x0CA000
#define FLOAT_MULTIPLY 0x130000
#define TRUNCATE       0x8000

static void test_sharc_floats(void)
{
   static const UINT32 operations[] = { FLOAT_ADD, FLOAT_SUBTRACT, FLOAT_AVERAGE, FLOAT_MULTIPLY, FLOAT_FIX, FLOAT_FLOAT, 0x0D9000, 0x0DA000 };
   UINT32 hashes[2];
   UINT32 number = 1;
   int i, k, mode;

   CHECK(sharc_compute(FLOAT_ADD, 0x3F800000, 0x33FFFFFF, TRUNCATE) == 0x3F800000);
   CHECK(sharc_compute(FLOAT_ADD, 0x3F800000, 0x33FFFFFF, 0) == 0x3F800001);
   CHECK(sharc_compute(FLOAT_SUBTRACT, 0x3F800000, 0x00800000, TRUNCATE) == 0x3F7FFFFF);
   CHECK(sharc_compute(FLOAT_SUBTRACT, 0x3F800000, 0x3F800000, TRUNCATE) == 0);
   CHECK(sharc_compute(FLOAT_MULTIPLY, 0x7F000000, 0x40000000, TRUNCATE) == 0x7F7FFFFF);
   CHECK(sharc_compute(FLOAT_MULTIPLY, 0x7F000000, 0x40000000, 0) == 0x7F800000);
   CHECK(sharc_compute(FLOAT_MULTIPLY, 0x00800000, 0xBF000000, 0) == 0x80000000);
   /* Integers are rounded down then, not towards zero */
   CHECK(sharc_compute(FLOAT_FIX, 0xBF800001, 0, TRUNCATE) == 0xFFFFFFFE);
   CHECK(sharc_compute(FLOAT_FIX, 0x40200000, 0, 0) == 2);
   CHECK(sharc_compute(FLOAT_FLOAT, 0x01000003, 0, TRUNCATE) == 0x4B800001);

   for (mode = 0; mode < 2; mode++)
   {
      hashes[mode] = 2166136261u;
      for (i = 0; i < 600; i++)
         for (k = 0; k < 8; k++)
         {
            UINT32 x, y;

            number        = number * 1664525 + 1013904223;
            x             = (number & 0x807FFFFF) | (112 + (number >> 25 & 31)) << 23;
            number        = number * 1664525 + 1013904223;
            y             = k >= 6 ? number >> 28 : (number & 0x807FFFFF) | (112 + (number >> 25 & 31)) << 23;
            hashes[mode]  = (hashes[mode] ^ sharc_compute(operations[k], x, y, mode ? 0 : TRUNCATE)) * 16777619u;
            hashes[mode]  = (hashes[mode] ^ sharc.state.astat) * 16777619u;
         }
   }
   CHECK(hashes[0] == SHARC_TRUNCATED);
   CHECK(hashes[1] == SHARC_NEAREST);
   if (failures)
      printf("model2_cpu_test: SHARC %08lX, %08lX\n", (unsigned long)hashes[0], (unsigned long)hashes[1]);

   hashes[0] = 2166136261u;
   for (i = 0; i < 6000; i++)
      for (k = 0; k < 8; k++)
      {
         static const UINT32 exponents[8] = { 0, 1, 2, 126, 127, 253, 254, 255 };
         UINT32 x, y;

         x         = sharc_random();
         y         = sharc_random();
         if (i & 1)
            x      = (x & 0x807FFFFF) | exponents[sharc_random() & 7] << 23;
         if (i & 2)                   /* nearby, where most of a difference is gone */
            y      = (y & 0x807FFFFF) | ((((x >> 23) & 255) + (sharc_random() & 3)) & 255) << 23;
         if (i & 4)                   /* and few bits, so that there are halves */
         {
            x     &= 0xFFFC0001;
            y     &= 0xFFFC0001;
         }
         hashes[0] = (hashes[0] ^ sharc_compute(operations[k & 3], x, y, k & 4 ? 0 : TRUNCATE)) * 16777619u;
         hashes[0] = (hashes[0] ^ sharc.state.astat) * 16777619u;
         hashes[0] = (hashes[0] ^ sharc.state.stky) * 16777619u;
      }
   CHECK(hashes[0] == SHARC_ALL);
   if (hashes[0] != SHARC_ALL)
      printf("model2_cpu_test: SHARC %08lX\n", (unsigned long)hashes[0]);
}

/* An instruction, of what does not stop the chip */
static void random_instruction(UINT32 *hi, UINT32 *lo)
{
   static const UINT16 calculations[] =
   {
      0x001, 0x002, 0x005, 0x00A, 0x021, 0x022, 0x029, 0x02A, 0x030, 0x040, 0x041, 0x042, 0x061, 0x074, 0x081, 0x082, 0x089,
      0x08A, 0x091, 0x0A1, 0x0A2, 0x0B0, 0x0C4, 0x0C5, 0x0C9, 0x0CA, 0x0E1, 0x0F3, 0x130, 0x140, 0x170, 0x1B0
   };
   static const UINT8 with_multiplier[] = { 0x04, 0x05, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x30, 0x35, 0x3F };
   static const UINT8 bits[]            = { 0x0, 0x1, 0xC, 0xE };
   static const UINT8 changes[]         = { 0x00, 0x20, 0x40, 0x80 };
   const UINT32 number = sharc_random();
   const UINT32 what   = sharc_random();
   const UINT32 always = number & 0x70000 ? 0x3E : number >> 20 & 0x3E;
   UINT32 calculation  = number & 0xFFF;

   if (what & 0x100)
      calculation     |= (UINT32)calculations[what >> 9 & 31] << 12;
   else
      calculation      = (number & 0xFFFF) | 0x400000 | (UINT32)with_multiplier[(what >> 9) % 12] << 16;
   if (what & 0xC0)
      *lo              = calculation;
   else
      *lo              = 0;
   *lo                |= what & 0x78000000;
   switch (what & 15)
   {
      case 0:
         *hi           = 0;
         *lo           = 0;
         break;
      case 1:
      case 2:
         *hi           = 0x0100 | always;
         break;
      case 3:
         *hi           = 0x2000 | (what >> 14 & 0x1FFF);
         *lo           = (*lo & 0x7FFFFF) | (sharc_random() & 0xFF800000);
         break;
      case 4:
      case 5:
         *hi           = 0x4000 | always | (what >> 14 & 0x1FC1);
         *lo           = (*lo & 0x7FFFFF) | (number & 0x87800000);
         break;
      case 6:
      case 7:
         *hi           = 0x6000 | always | (what >> 14 & 0x0FC1);
         *lo           = (*lo & 0x7FFFFF) | (number & 0xFF800000);
         break;
      case 8:                         /* a register gets a number, or an address */
         *hi           = 0x0F00 | (what >> 16 & (what & 0x20 ? 0x1F : 0x0F));
         *lo           = *hi & 0x10 ? 0x30000 | (number & 0xFFF) : number;
         break;
      case 9:                         /* other registers are selected, and other ways to round */
         *hi           = 0x0F7B;
         *lo           = number & 0xE4F8;
         break;
      case 10:
         *hi           = 0xA000 | (what >> 14 & 0x1F0F);
         *lo           = number & 63;
         break;
      case 11:
         *hi           = 0x9000 | (what >> 14 & 0x0FE0);
         *lo           = number;
         break;
      case 12:
         *hi           = 0x1400 | changes[what >> 14 & 3] | bits[what >> 16 & 3];
         *lo           = number & 0x3FFF;
         break;
      case 13:                        /* to and from I and M, now and then */
         *hi           = 0x7000 | (what >> 14 & (what & 0x20 ? 0x2F0 : 0x0F0)) | 0xF;
         *lo           = (*lo & 0x7FFFFF) | 0x80000000 | (number >> 8 & 0x07800000);
         break;
      case 14:
         *hi           = 0x0200 | always;
         *lo           = (number & 0x0100FFFF) | (UINT32)(what & 0x20 ? 0x08 : what & 0x40 ? 0x10 : 0x31) << 16;
         break;
      default:                        /* 0x1D starts a DMA, if the number is odd */
         *hi           = 0x1100 | (what >> 16 & 15);
         *lo           = 0x1D;
         if (what & 0xE0)
         {
            *hi        = 0x1000 | (what >> 16 & 0x30F);
            *lo        = 0x30000 | (number & 0x1FFF);
         }
         break;
   }
}

/* Most is executed without the whole pipeline, and with functions that are made for some instructions.
 * That has to do the same as with it, which is what it needs if there is an interrupt, even one that
 * is masked, and as with the functions that are for all. */
static void test_sharc_programs(void)
{
   /* IF NOT AC R0 = R0 * R0 + MRF, of which there are not many */
   static const UINT16 rare[1][3] = { { 0x0126, 0x001B, 0x0000 } };
   static sharc_op_t ops[60];
   const UINT32 masked = 0x80000000;
   UINT32 executed     = 0;
   sharc_op_t any;
   int program, i, k;

   start_sharc(rare, 1);
   sharc_run(&sharc, 1);
   any = sharc.ops[5];
   CHECK(any.hi == 0x0126 && any.execute && any.calculate);
   for (program = 0; program < 1500; program++)
   {
      /* Some are at the end of a column of the memory */
      const UINT32 start = 0x20000 + (sharc_random() & 3 ? 0x100 : 0xFE0) + (sharc_random() & 15);
      UINT32 words       = 0;
      UINT32 in_loop     = 0;

      start_sharc(NULL, 0);
      sharc.state.dma[0].int_index = start;
      for (i = 0; i < 60; i++)
      {
         const UINT32 number = sharc_random();
         UINT32 hi, lo;

         random_instruction(&hi, &lo);
         ops[i]              = any;
         ops[i].hi           = hi;
         ops[i].lo           = lo;
         if (in_loop)
            in_loop--;
         else if (!(number & 7) && i < 50)
         {
            in_loop          = 1 + (number >> 8) % 6;
            hi               = 0x0C00;
            lo               = (1 + (number >> 16 & 3)) << 24 | in_loop;
            if ((number & 0x70) == 0x10)
            {
               hi            = 0x0E00 | (number >> 20 & 15) << 1;
               lo            = in_loop;
            }
         }
         else if ((number & 7) == 1 && i < 50)
         {
            hi               = 0x0600 | (number >> 8 & 0x3E);
            lo               = (start + i + 1 + (number >> 16 & 3)) | (number & 0x800 ? 0x04000000 : 0);
         }
         if (i == 59)
         {
            hi               = 0x063E;
            lo               = start;
         }
         if (hi != ops[i].hi || lo != ops[i].lo)
            ops[i].hi        = 0xFFFFFFFF;
         sharc_write_host_dma(&sharc, words++, lo & 0xFFFF);
         sharc_write_host_dma(&sharc, words++, lo >> 16);
         sharc_write_host_dma(&sharc, words++, hi);
      }
      sharc.state.daddr      = start;
      sharc.state.faddr      = start + 1;
      sharc.state.nfaddr     = start + 2;
      for (k = 0; k < 2; k++)
         for (i = 0; i < 8; i++)
         {
            sharc.state.dag[k].i[i] = sharc.state.other_dag[k].i[i] = 0x30000 + (sharc_random() & 0xFFF);
            sharc.state.dag[k].m[i] = sharc.state.other_dag[k].m[i] = (sharc_random() & 7) - 3;
            if (!(sharc_random() & 3))
            {
               sharc.state.dag[k].b[i] = sharc.state.dag[k].i[i];
               sharc.state.dag[k].l[i] = 1 + (sharc_random() & 15);
            }
         }
      /* Now and then the program is written over, with itself or with something else */
      sharc.state.dag[1].i[program & 7] = start + (sharc_random() & 63);
      for (i = 0; i < 0x5000; i++)
         sharc.state.ram[1][i]       = (sharc_random() & 0x807FFFFF) | 0x3F000000;
      for (i = 0; i < 4; i++)
         sharc.state.flags[i]        = 1;
      sharc.state.dma[1].int_index    = 0x30000;
      sharc.state.dma[1].int_modifier = 1;
      sharc.state.dma[1].int_count    = 5;
      sharc.state.dma[1].ext_index    = 0x30800;
      sharc.state.dma[1].ext_modifier = 1;
      sharc.state.dma[1].ext_count    = 5;
      slow                            = sharc;
      slow.state.irqs                 = masked;
      for (i = 0; i < 60; i++)
         slow.ops[(start + i) & (SHARC_OPS - 1)] = ops[i];
      for (i = 0; i < 40 && !sharc.state.failed && !sharc.state.idle; i++)
      {
         const int cycles = 1 + (int)(sharc_random() & (i & 1 ? 7 : 127));
         const int ran    = sharc_run(&sharc, cycles);

         CHECK(sharc_run(&slow, cycles) == ran);
         executed        += ran;
         slow.state.irqs &= ~masked;
         if (memcmp(&sharc.state, &slow.state, sizeof(sharc.state)))
         {
            CHECK(!"a program does the same with the whole pipeline");
            printf("model2_cpu_test: program %d after %d runs, at %05lX\n", program, i, (unsigned long)sharc.state.pc);
            return;
         }
         slow.state.irqs |= masked;
      }
   }
   CHECK(executed > 500000);
}

/* An instruction may be another one the next time */
static void test_sharc_overwritten(void)
{
   static const UINT16 instructions[][3] =
   {
      { 0x013E, 0x0002, 0x9000 },     /* R0 = R0 + 1 */
      { 0x063E, 0x0002, 0x0005 }
   };
   static const UINT16 other[3] = { 0xA110, 0x0002, 0x013E };
   int i;

   start_sharc(instructions, 2);
   CHECK(sharc_run(&sharc, 2 * 10) == 20 && sharc.state.r[0] == 10);
   sharc.state.dma[0].int_index = 0x20005;
   for (i = 0; i < 3; i++)            /* R1 = R1 - 1 */
      sharc_write_host_dma(&sharc, i, other[i]);
   CHECK(sharc_run(&sharc, 2 * 10) == 20 && sharc.state.r[0] == 10 && sharc.state.r[1] == 0xFFFFFFF6u);
}

/******************************************************************************
 MB86235
******************************************************************************/

#define TGPX4_HASH 0x12740341u

static mb86235_t tgpx4;
static mb86235_ports_t tgpx4_ports;
static UINT32 tgpx4_in[4], tgpx4_out[4];
static int tgpx4_num_in, tgpx4_num_out;

static UINT32 tgpx4_read(void *object, UINT32 addr)
{
   (void)object;
   return addr;
}

static void tgpx4_write(void *object, UINT32 addr, UINT32 data)
{
   (void)object;
   (void)addr;
   (void)data;
}

static UINT32 tgpx4_read_fifo(void *object)
{
   (void)object;
   if (!tgpx4_num_in)
   {
      mb86235_stall(&tgpx4);
      return 0;
   }
   return tgpx4_in[--tgpx4_num_in];
}

static void tgpx4_write_fifo(void *object, UINT32 data)
{
   (void)object;
   tgpx4_out[tgpx4_num_out++ & 3] = data;
}

static UINT32 tgpx4_test_fifos(void *object)
{
   (void)object;
   return 0;
}

static void tgpx4_clear_fifos(void *object, bool input, bool output)
{
   (void)object;
   (void)input;
   (void)output;
}

static void start_tgpx4(const UINT32 *program, unsigned words)
{
   tgpx4_ports.read        = tgpx4_read;
   tgpx4_ports.write       = tgpx4_write;
   tgpx4_ports.read_fifo   = tgpx4_read_fifo;
   tgpx4_ports.write_fifo  = tgpx4_write_fifo;
   tgpx4_ports.test_fifos  = tgpx4_test_fifos;
   tgpx4_ports.clear_fifos = tgpx4_clear_fifos;
   mb86235_init(&tgpx4, &tgpx4_ports);
   memcpy(tgpx4.state.program, program, words * sizeof(program[0]));
}

/* The distance of two angles, as Top Skater has it */
static void test_tgpx4_fifos(void)
{
   static const UINT32 program[] =
   {
      0x88000000, 0xA7000218,         /* AA0 = FI */
      0x89000000, 0xA7000218,         /* AA1 = FI */
      0x00000000, 0xD200CE00,         /* AA3 = AA1 - AA0 */
      0x00000000, 0xD5304E00,         /* AA3 = ABS AA3 */
      0xB2000000, 0xA7000205,         /* FO = AA3 */
      0x04800000, 0xC7000200,         /* jump to the start, after one more */
      0x00000000, 0xC7000200
   };
   blockfile_t file;

   start_tgpx4(program, 14);
   CHECK(mb86235_run(&tgpx4, 100) == 1 && tgpx4.state.pc == 0);
   tgpx4_in[0]  = 0xFB2F;
   tgpx4_num_in = 1;
   CHECK(mb86235_run(&tgpx4, 100) == 2 && tgpx4.state.pc == 1);

   blockfile_open_write(&file, state, sizeof(state));
   mb86235_save_state(&tgpx4, &file, "tgpx4");
   CHECK(blockfile_finish(&file));
   mb86235_init(&tgpx4, &tgpx4_ports);
   blockfile_open_read(&file, state, sizeof(state));
   mb86235_load_state(&tgpx4, &file, "tgpx4");

   tgpx4_in[0]  = 0xF56A;
   tgpx4_num_in = 1;
   CHECK(mb86235_run(&tgpx4, 100) == 8 && tgpx4.state.pc == 0);
   CHECK(tgpx4_num_out == 1 && tgpx4_out[0] == 0x5C5);
   tgpx4_in[0]  = 0xFB2F;
   tgpx4_in[1]  = 0xF56A;
   tgpx4_num_in = 2;
   CHECK(mb86235_run(&tgpx4, 100) == 9 && tgpx4_num_out == 2 && tgpx4_out[1] == 0x5C5);
}

static void test_tgpx4_floats(void)
{
   static const UINT32 nothing = 0;
   UINT32 hash                 = 2166136261u;
   UINT32 number               = 1;
   int i, operation;

   start_tgpx4(&nothing, 1);
   for (i = 0; i < 600; i++)
      for (operation = 0; operation < 0x20; operation++)
      {
         /* Not FLOG, which no game uses */
         if (operation == 0x0C)
            continue;
         number                    = number * 1664525 + 1013904223;
         tgpx4.state.inputs[0][0]  = (number & 0x807FFFFF) | (112 + (number >> 25 & 31)) << 23;
         number                    = number * 1664525 + 1013904223;
         tgpx4.state.inputs[0][1]  = (number & 0x807FFFFF) | (112 + (number >> 25 & 31)) << 23;
         tgpx4.state.pc            = 0;
         tgpx4.state.program[1]    = 0xC000CE00u | (UINT32)operation << 24;
         CHECK(mb86235_run(&tgpx4, 1) == 1 && !tgpx4.state.failed);
         hash                      = (hash ^ tgpx4.state.inputs[0][3]) * 16777619u;
         hash                      = (hash ^ tgpx4.state.st) * 16777619u;
      }
   CHECK(hash == TGPX4_HASH);
   if (failures)
      printf("model2_cpu_test: MB86235 %08lX\n", (unsigned long)hash);
}

typedef struct tgpx4_world
{
   mb86235_t chip;
   mb86235_ports_t ports;
   UINT32 accesses, hash;
} tgpx4_world_t;

static tgpx4_world_t worlds[2];

static UINT32 world_access(tgpx4_world_t *world, UINT32 what, UINT32 value)
{
   world->hash = ((world->hash ^ what) * 16777619u ^ value) * 16777619u;
   world->hash = (world->hash ^ (UINT32)mb86235_ran(&world->chip)) * 16777619u;
   world->accesses++;
   return world->hash ^ world->hash >> 15;
}

static UINT32 world_read(void *object, UINT32 addr)
{
   return world_access((tgpx4_world_t*)object, 1, addr);
}

static void world_write(void *object, UINT32 addr, UINT32 data)
{
   world_access((tgpx4_world_t*)object, addr, data);
}

static UINT32 world_read_fifo(void *object)
{
   tgpx4_world_t *world = (tgpx4_world_t*)object;
   const UINT32 word    = world_access(world, 2, 0);

   if (!(word & 3))
      mb86235_stall(&world->chip);
   return word;
}

static void world_write_fifo(void *object, UINT32 data)
{
   tgpx4_world_t *world = (tgpx4_world_t*)object;

   if (!(world_access(world, 3, data) & 7))
      mb86235_end_run(&world->chip);
}

static UINT32 world_test_fifos(void *object)
{
   return world_access((tgpx4_world_t*)object, 4, 0);
}

static void world_clear_fifos(void *object, bool input, bool output)
{
   world_access((tgpx4_world_t*)object, 5, input * 2 + output);
}

/* Some instructions have functions of their own. Those that are for all have to do the same. */
static void test_tgpx4_programs(void)
{
   /* A move of two words, and an absolute value */
   static const UINT32 rare[2] = { 0, 0x85000200 };
   mb86235_op_t any;
   int program, i, k;

   start_tgpx4(rare, 2);
   mb86235_run(&tgpx4, 1);
   any = tgpx4.ops[0];
   CHECK(any.hi == rare[1] && any.execute && any.compute);
   for (i = 0; i < 2; i++)
   {
      worlds[i].ports.object      = &worlds[i];
      worlds[i].ports.read        = world_read;
      worlds[i].ports.write       = world_write;
      worlds[i].ports.read_fifo   = world_read_fifo;
      worlds[i].ports.write_fifo  = world_write_fifo;
      worlds[i].ports.test_fifos  = world_test_fifos;
      worlds[i].ports.clear_fifos = world_clear_fifos;
   }
   for (program = 0; program < 60; program++)
   {
      mb86235_t *chip = &worlds[0].chip;

      mb86235_init(chip, &worlds[0].ports);
      for (i = 0; i < MB86235_PROGRAM_WORDS; i += 2)
      {
         const UINT32 what = sharc_random();
         UINT32 lo         = sharc_random();
         UINT32 hi         = sharc_random();

         /* Mostly from and to registers and memory that there are, and nothing else at the same time */
         if (what & 1)
            hi            &= ~0x40u;
         if ((what & 6) && hi >> 30 & 1 && hi >> 29 != 7)
            lo            &= what & 8 ? ~0x07C00000u : ~0x05800000u;
         if (what & 0x10)
            hi             = (hi & ~0x01000000u) | 0x200;
         chip->state.program[i]     = lo;
         chip->state.program[i + 1] = hi;
      }
      for (i = 0; i < MB86235_RAM_WORDS; i++)
      {
         chip->state.ram[0][i]      = (sharc_random() & 0x807FFFFF) | (120 + (sharc_random() & 15)) << 23;
         chip->state.ram[1][i]      = sharc_random();
      }
      for (i = 0; i < 8; i++)
         for (k = 0; k < 2; k++)
         {
            chip->state.inputs[k][i]  = (sharc_random() & 0x807FFFFF) | (120 + (sharc_random() & 15)) << 23;
            chip->state.factors[k][i] = (sharc_random() & 0x807FFFFF) | (120 + (sharc_random() & 15)) << 23;
         }
      worlds[1].chip        = *chip;
      worlds[1].chip.ports  = &worlds[1].ports;
      for (i = 0; i < MB86235_PROGRAM_WORDS / 2; i++)
      {
         worlds[1].chip.ops[i]    = any;
         worlds[1].chip.ops[i].lo = chip->state.program[i * 2];
         worlds[1].chip.ops[i].hi = chip->state.program[i * 2 + 1];
      }
      for (i = 0; i < 5000; i++)
      {
         const int cycles = 1 + (int)(sharc_random() & 7);
         const int ran    = mb86235_run(chip, cycles);

         CHECK(mb86235_run(&worlds[1].chip, cycles) == ran);
         if (     worlds[0].hash != worlds[1].hash || worlds[0].accesses != worlds[1].accesses
               || memcmp(&chip->state, &worlds[1].chip.state, 512))
            break;
         /* What stops it is no reason to stop here */
         chip->state.failed         = worlds[1].chip.state.failed = false;
      }
      if (i < 5000 || memcmp(&chip->state, &worlds[1].chip.state, sizeof(chip->state)))
      {
         CHECK(!"all functions of an instruction do the same");
         printf("model2_cpu_test: program %d after %d runs, %08lX %08lX\n", program, i,
               (unsigned long)chip->ops[chip->at].hi, (unsigned long)chip->ops[chip->at].lo);
         return;
      }
   }
   CHECK(worlds[0].accesses > 10000);

   /* The host writes another program */
   tgpx4.state.pc         = 0;
   tgpx4.state.program[0] = 0x00000000;
   tgpx4.state.program[1] = 0xD0004A00;                         /* AA2 = AA0 + AA0, of integers */
   tgpx4.state.inputs[0][0] = 21;
   CHECK(mb86235_run(&tgpx4, 1) == 1 && tgpx4.state.inputs[0][2] == 42);
   tgpx4.state.pc         = 0;
   tgpx4.state.program[1] = 0xE0000000;                         /* a number goes to AA0, and then another one */
   tgpx4.state.program[0] = 0x08400000;
   CHECK(mb86235_run(&tgpx4, 1) == 1 && tgpx4.state.inputs[0][0] == 1);
   tgpx4.state.pc         = 0;
   tgpx4.state.program[0] = 0x10400000;
   CHECK(mb86235_run(&tgpx4, 1) == 1 && tgpx4.state.inputs[0][0] == 2);
}

int main(void)
{
   test_i960_arithmetic();
   test_i960_extended();
   test_i960_calls();
   test_i960_frames();
   test_i960_fifo();
   test_i960_counting();
   test_i960_counts_on();
   test_i960_interrupts();
   test_i960_memory();
   test_i960_loops();
   test_i960_waits();
   test_i960_kinds();
   test_tgp();
   test_tgp_kinds();
   test_sharc_waits();
   test_sharc_loops();
   test_sharc_floats();
   test_sharc_programs();
   test_sharc_overwritten();
   test_tgpx4_fifos();
   test_tgpx4_floats();
   test_tgpx4_programs();
   printf("model2_cpu_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
