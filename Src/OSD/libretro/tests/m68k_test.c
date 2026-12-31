/*
 * m68k_test.c
 *
 * The 68K skips loops that only wait or count: whether it gets to where it does one instruction
 * at a time.
 */

#include <stdio.h>
#include <string.h>

#include "CPU/68K/68K.h"
#include "OSD/Logger.h"

#define RAM       0x100000
#define DEVICE    0x200000
#define WATCHDOG  0x300000
#define SAMPLES   400

static UINT16 rom[0x800];
static UINT16 ram[0x800];
static unsigned device_reads;
static bus_t bus;
static int failures;

#define CHECK(condition) do { if (!(condition)) { printf("m68k_test.c:%d: %s\n", __LINE__, #condition); failures++; } } while (0)

enum Result ErrorLog(const char *format, ...) { (void)format; return FAIL; }
void DebugLogMessage(const char *format, ...) { (void)format; }
void InfoLog(const char *format, ...)  { (void)format; }

static UINT16 read16(void *object, UINT32 addr)
{
   (void)object;
   if (addr < sizeof(rom))
      return rom[addr / 2];
   if (addr >= RAM && addr < RAM + sizeof(ram))
      return ram[(addr - RAM) / 2];
   if ((addr & ~15u) == DEVICE)
      return (UINT16)(++device_reads % 7 ? 0 : 1);
   return 0;
}

static UINT8 read8(void *object, UINT32 addr)
{
   return (UINT8)(read16(object, addr & ~1u) >> (addr & 1 ? 0 : 8));
}

static UINT32 read32(void *object, UINT32 addr)
{
   const UINT32 high = read16(object, addr);

   return high << 16 | read16(object, addr + 2);
}

static void write16(void *object, UINT32 addr, UINT16 data)
{
   (void)object;
   if (addr >= RAM && addr < RAM + sizeof(ram))
      ram[(addr - RAM) / 2] = data;
}

static void write32(void *object, UINT32 addr, UINT32 data)
{
   write16(object, addr, (UINT16)(data >> 16));
   write16(object, addr + 2, (UINT16)data);
}

static bool is_steady(void *object, UINT32 addr, bool writes)
{
   (void)object;
   return writes ? addr == WATCHDOG : addr >= RAM && addr < RAM + sizeof(ram);
}

static int acknowledge(int level)
{
   (void)level;
   M68KSetIRQ(0);
   return M68K_IRQ_AUTOVECTOR;
}

/* Each goes around by itself */
static const UINT16 programs[][16] =
{
   { 0x303C, 0x00C8, 0x51C8, 0xFFFE, 0x5241, 0x60F4 },               /* move.w #200,d0; dbf d0 to it; addq.w #1,d1 */
   { 0x4A6E, 0x0010, 0x67FA, 0x5241, 0x60F6 },                       /* tst.w 16(a6); beq */
   { 0x5280, 0x4A6E, 0x0010, 0x67F8, 0x5241, 0x60F4 },               /* addq.l #1,d0; the same */
   { 0x50F9, 0x0030, 0x0000, 0x4A6E, 0x0010, 0x67F4, 0x5241, 0x60F0 },   /* st WATCHDOG; the same */
   { 0x7078, 0x4A79, 0x0020, 0x0000, 0x5380, 0x6EF6, 0x5241, 0x60F0 },   /* moveq #120,d0; tst.w DEVICE; subq.l #1,d0; bgt */
   { 0x7078, 0x4A6E, 0x0010, 0x6604, 0x5740, 0x6AF6, 0x5241, 0x60F0 },   /* moveq #120,d0; tst.w 16(a6); bne out; subq.w #3,d0; bpl */
   { 0x4A79, 0x0020, 0x0000, 0x67F8, 0x5241, 0x60F4 },               /* tst.w DEVICE; beq */
   /* move.w #$8001,d0; nop; tst.w 16(a6); bne out; subq.w #1,d0; bne: the second one overflows */
   { 0x303C, 0x8001, 0x4E71, 0x4A6E, 0x0010, 0x6604, 0x5340, 0x66F4, 0x5241, 0x60EC },
   { 0x0C2E, 0x0002, 0x0011, 0x66F8, 0x5241, 0x60F4 },               /* cmpi.b #2,17(a6); bne */
   { 0x082E, 0x0001, 0x0011, 0x67F8, 0x5241, 0x60F4 }                /* btst #1,17(a6); beq */
};

static void start(const UINT16 *program, unsigned type)
{
   static const UINT16 handler[] = { 0x526E, 0x0010, 0x026E, 0x0003, 0x0010, 0x4E73 };  /* addq.w #1,16(a6); andi.w #3,16(a6); rte */
   int i;

   memset(rom, 0, sizeof(rom));
   memset(ram, 0, sizeof(ram));
   device_reads = 0;
   rom[0]       = RAM >> 16;
   rom[1]       = 0x800;
   rom[3]       = 0x400;
   for (i = 25; i < 32; i++)
      rom[i * 2 + 1] = 0x300;
   memcpy(&rom[0x300 / 2], handler, sizeof(handler));
   memcpy(&rom[0x400 / 2], program, sizeof(programs[0]));
   M68KInit(&bus, acknowledge);
   M68KSetCPUType(type);
   M68KReset();
   m68k_set_reg(M68K_REG_A6, RAM);
   m68k_set_reg(M68K_REG_SR, 0x2000);
}

static void test_loops(unsigned type)
{
   static UINT32 seen[2][SAMPLES][21];
   unsigned program, i, k;
   int pass;

   for (program = 0; program < sizeof(programs) / sizeof(programs[0]); program++)
   {
      for (pass = 0; pass < 2; pass++)
      {
         start(programs[program], type);
         for (i = 0; i < SAMPLES; i++)
         {
            const int cycles = 1 + (int)(i * 37 % 1500);
            int used         = 0;

            if (i % 5 == 4)
               M68KSetIRQ(1 + (int)(i % 6));
            while (used < cycles)
               used         += M68KRun(pass ? cycles - used : 1);
            for (k = 0; k < 18; k++)
               seen[pass][i][k]  = m68k_get_reg(NULL, (m68k_register_t)(M68K_REG_D0 + k));
            seen[pass][i][18]    = (UINT32)used;
            seen[pass][i][19]    = device_reads;
            seen[pass][i][20]    = ram[8];
         }
      }
      CHECK(!memcmp(seen[0], seen[1], sizeof(seen[0])));
      CHECK(seen[1][SAMPLES - 1][1] > 0);
   }
}

int main(void)
{
   bus_init(&bus, NULL);
   bus.read8    = read8;
   bus.read16   = read16;
   bus.read32   = read32;
   bus.write16  = write16;
   bus.write32  = write32;
   bus.rom      = (const UINT8 *)rom;
   bus.rom_size = sizeof(rom);
   bus.steady   = is_steady;
   test_loops(M68K_CPU_TYPE_68000);
   test_loops(M68K_CPU_TYPE_68020);
   printf("m68k_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
