/*
 * The i960 and the MB86233 of the Model 2: what their boards rely on.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "BlockFile.h"
#include "CPU/I960/I960.h"
#include "CPU/MB86233/MB86233.h"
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

static UINT8 state[16384];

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

static UINT32 rom[ROM_SIZE / 4], ram[RAM_SIZE / 4];
static i960_t cpu;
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

int main(void)
{
   test_i960_arithmetic();
   test_i960_extended();
   test_i960_calls();
   test_i960_fifo();
   test_i960_interrupts();
   test_i960_memory();
   test_tgp();
   printf("model2_cpu_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
