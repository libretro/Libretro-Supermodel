/* Checks the SCSPs through their registers: what the 68K writes and reads, and
 * the samples that come out. The 68K itself is not there. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "BlockFile.h"
#include "Sound/SCSP.h"
#include "CPU/68K/68K.h"
#include "OSD/Logger.h"

#define RAM_SIZE   0x100000
#define STATE_SIZE 0x10000

static int failures;
static UINT8 *ram;              /* of both chips, and a guard after each */
static int irq_level;

#define CHECK(x) \
   do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

/* What the SCSP needs of the rest of the machine */
int M68KRun(int cycles) { return cycles; }
void M68KSetIRQ(int level) { irq_level = level; }
enum Result ErrorLog(const char *fmt, ...) { (void)fmt; failures++; return FAIL; }

static void init(bool legacy_dsp)
{
   memset(ram, 0, 4 * RAM_SIZE);
   memset(ram + RAM_SIZE, 0x55, RAM_SIZE);
   memset(ram + 3 * RAM_SIZE, 0x55, RAM_SIZE);
   SCSP_Init(ram, ram + 2 * RAM_SIZE, 0.0f, legacy_dsp);
}

static size_t save(UINT8 *state)
{
   blockfile_t file;

   blockfile_open_write(&file, state, STATE_SIZE);
   SCSP_SaveState(&file);
   return blockfile_finish(&file) ? file.offset : 0;
}

/* Accesses that hit no register change nothing and read as 0 */
static void test_register_bounds(void)
{
   static UINT8 before[STATE_SIZE], after[STATE_SIZE];
   size_t size;
   UINT32 addr;
   int chip;

   init(false);
   for (chip = 0; chip < 2; chip++)
      for (addr = 0; addr < 0x430; addr += 2)   /* nothing keys on */
         SCSP_w16(chip, addr, (UINT16)(addr == 0x422 ? 0 : (0x0100 + addr) & 0xe7ff));
   size = save(before);
   CHECK(size != 0);

   for (chip = 0; chip < 2; chip++)
   {
      /* past the common registers */
      for (addr = 0x430; addr < 0x600; addr++)
      {
         SCSP_w8(chip, addr, 0xa5);
         CHECK(SCSP_r8(chip, addr) == 0);
      }
      for (addr = 0x430; addr < 0x600; addr += 2)
      {
         SCSP_w16(chip, addr, 0xa5a5);
         if (addr + 2 < 0x600)
            SCSP_w32(chip, addr, 0xa5a5a5a5);
         CHECK(SCSP_r16(chip, addr) == 0);
      }
      /* past the 64 words of the sound stack */
      for (addr = 0x680; addr < 0x700; addr += 2)
      {
         SCSP_w8(chip, addr, 0xa5);
         SCSP_w16(chip, addr, 0xa5a5);
         if (addr + 2 < 0x700)
            SCSP_w32(chip, addr, 0xa5a5a5a5);
         CHECK(SCSP_r16(chip, addr) == 0);
      }
      /* past the 32 words of MADRS */
      for (addr = 0x7c0; addr < 0x800; addr += 2)
      {
         SCSP_w8(chip, addr, 0xa5);
         SCSP_w16(chip, addr, 0xa5a5);
         CHECK(SCSP_r16(chip, addr) == 0);
      }
   }
   CHECK(save(after) == size);
   CHECK(!memcmp(before, after, size));
}

/* A long word is two words, the high one at the lower address, wherever it is */
static void test_long_writes(void)
{
   init(false);

   /* the last register of a slot and the first of the next */
   SCSP_w32(0, 0x01e, 0x12340020);
   CHECK(SCSP_r16(0, 0x01e) == 0x1234);
   CHECK(SCSP_r16(0, 0x020) == 0x0020);

   /* the last common register and what follows */
   SCSP_w32(0, 0x42e, 0x0000a5a5);
   CHECK(SCSP_r16(0, 0x430) == 0);

   /* the end of COEF and the start of MADRS */
   SCSP_w32(1, 0x77e, 0x11112222);
   CHECK(SCSP_r16(1, 0x77e) == 0x1111);
   CHECK(SCSP_r16(1, 0x780) == 0x2222);

   /* the sound stack */
   SCSP_w32(1, 0x67e, 0x33334444);
   CHECK(SCSP_r16(1, 0x67e) == 0x3333);
   CHECK(SCSP_r16(1, 0x680) == 0);
}

/* MADRS is 32 words at 780h: clearing 7C0h-7FFh leaves it alone, with either DSP */
static void test_madrs(void)
{
   UINT32 addr;
   int legacy;

   for (legacy = 0; legacy < 2; legacy++)
   {
      init(legacy != 0);
      for (addr = 0x780; addr < 0x7c0; addr += 2)
         SCSP_w16(0, addr, (UINT16)(0x4000 + addr));
      SCSP_w16(0, 0x800, 0x1357);   /* first word of the program */
      for (addr = 0x7c0; addr < 0x800; addr += 2)
         SCSP_w16(0, addr, 0);
      for (addr = 0x780; addr < 0x7c0; addr += 2)
         CHECK(SCSP_r16(0, addr) == 0x4000 + addr);
      CHECK(SCSP_r16(0, 0x800) == 0x1357);
   }
}

int main(void)
{
   ram = (UINT8 *)malloc(4 * RAM_SIZE);
   if (!ram)
      return 1;

   test_register_bounds();
   test_long_writes();
   test_madrs();

   free(ram);
   if (failures)
      printf("scsp_test: %d failure(s)\n", failures);
   return failures != 0;
}
