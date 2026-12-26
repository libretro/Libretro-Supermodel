/*
 * Checks the SCSP through its registers: what the 68K writes and reads, the samples that come
 * out and the interrupts. The sums in here are of when it made the same as Mednafen's, which
 * was compared to the hardware: samples, registers, RAM and interrupts.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "BlockFile.h"
#include "Sound/SCSP.h"
#include "OSD/Logger.h"

#define STATE_SIZE 0x4000
#define SCENES     24
#define ROUNDS     12
#define LONGEST    400

static int failures;
static UINT16 *ram;
static scsp_t chip;

#define CHECK(x) \
   do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

enum Result ErrorLog(const char *fmt, ...) { (void)fmt; failures++; return FAIL; }

static UINT32 seed;

static UINT32 rnd(UINT32 below)
{
   seed ^= seed << 13;
   seed ^= seed >> 17;
   seed ^= seed << 5;
   return (seed >> 3) % below;
}

static UINT32 sum(UINT32 hash, const void *data, size_t words)
{
   const UINT16 *w = (const UINT16 *)data;
   while (words--)
      hash = (hash ^ *w++) * 16777619u;
   return hash;
}

static void put(UINT32 addr, UINT32 data)
{
   scsp_write(&chip, addr, (UINT16)data, 0xFFFF);
}

static void init(void)
{
   memset(ram, 0, SCSP_RAM_SIZE);
   scsp_init(&chip, ram);
   put(0x400, 0x000F);
}

/* A slot without envelope, level or LFO, on the left at full level */
static void play(int slot, UINT32 control, UINT32 start, UINT32 loop_start, UINT32 loop_end, UINT32 pitch)
{
   const UINT32 base = (UINT32)slot * 0x20;

   put(base + 0x02, start);
   put(base + 0x04, loop_start);
   put(base + 0x06, loop_end);
   put(base + 0x08, 0x003F);
   put(base + 0x0A, 0x001F);
   put(base + 0x0C, 0x0300);
   put(base + 0x10, pitch);
   put(base + 0x16, 0xFF00);
   put(base, 0x1800 | control | start >> 16);
}

/* Slots, a DSP program and timers of any kind */
static void random_slot(int slot, bool modulated)
{
   const UINT32 base  = (UINT32)slot * 0x20;
   const UINT32 start = rnd(0x70000);
   const UINT32 from  = rnd(1000);

   put(base + 0x02, start);
   put(base + 0x04, from);
   put(base + 0x06, from + rnd(2000));
   put(base + 0x08, rnd(0x10000));
   put(base + 0x0A, rnd(0x4000));
   put(base + 0x0C, rnd(4) ? rnd(0x100) : rnd(0x1000));
   put(base + 0x0E, modulated && rnd(2) ? rnd(0x10000) : 0);
   put(base + 0x10, (rnd(4) + 14) % 16 << 11 | rnd(0x400));
   put(base + 0x12, rnd(2) ? 0 : rnd(0x10000));
   put(base + 0x14, rnd(0x80));
   put(base + 0x16, rnd(0x10000));
   put(base, 0x1000 | (rnd(4) ? 0x800 : 0) | (rnd(8) ? 0 : 0x80) | rnd(4) << 5 | rnd(2) << 4 | start >> 16);
}

/* Steps as games have them: products with coefficients, and one access to RAM at a time */
static void regular_program(void)
{
   UINT32 i;

   for (i = 0; i < 128; i++)
   {
      UINT32 access = rnd(3) || i == 127 ? 0 : 0x2000u << rnd(2);
      UINT32 read   = rnd(128);

      put(0x800 + i * 8, read << 8 | rnd(2) << 7 | (rnd(4) ? rnd(128) : read));
      put(0x802 + i * 8, rnd(2) << 15 | (rnd(4) ? 0x2000 : 0) | rnd(0x32) << 6 | rnd(64));
      put(0x804 + i * 8, rnd(2) << 15 | access | rnd(32) << 8 | rnd(4) << 4 | rnd(4));
      put(0x806 + i * 8, rnd(0x10000) & 0xFFFD);
   }
}

static void random_scene(unsigned scene)
{
   const bool modulated = scene % 3 == 0;
   int i;

   seed = scene * 2654435761u + 1;
   init();
   for (i = 0; i < SCSP_RAM_SIZE / 4; i++)
      ram[i] = (UINT16)rnd(0x10000);
   put(0x402, rnd(4) << 7 | rnd(0x30));
   for (i = 0; i < 64; i++)
      put(0x700 + (UINT32)i * 2, rnd(0x10000));
   for (i = 0; i < 32; i++)
      put(0x780 + (UINT32)i * 2, rnd(0x10000));
   if (scene % 4)
      for (i = 0; i < 512; i++)
         put(0x800 + (UINT32)i * 2, rnd(0x10000) & rnd(0x10000));
   if (scene & 1)
      regular_program();
   for (i = 0; i < SCSP_SLOTS; i++)
      random_slot(i, modulated);
   put(0x41E, 0x3FF);
   put(0x424, rnd(256));
   put(0x426, rnd(256));
   put(0x428, rnd(256));
}

static void random_change(unsigned scene)
{
   switch (rnd(6))
   {
      case 0:  random_slot((int)rnd(SCSP_SLOTS), scene % 3 == 0); break;
      case 1:  put(rnd(SCSP_SLOTS) * 0x20 + 0x10, rnd(0x800));    break;
      case 2:  put(0x418 + rnd(3) * 2, rnd(0x800));               break;
      case 3:  put(0x422, rnd(0x400));                            break;
      case 4:  put(0x408, rnd(32) << 11);                         break;
      default: put(rnd(SCSP_SLOTS) * 0x20 + 0x16, rnd(0x10000));  break;
   }
}

static void run(INT16 *out, int count, int at_once)
{
   while (count > 0)
   {
      const int n = count < at_once ? count : at_once;
      scsp_run(&chip, out, n);
      out   += 2 * n;
      count -= n;
   }
}

/* The same comes out however the samples are cut into runs, and also with a state in between */
static void test_scenes(void)
{
   static const UINT32 expected[SCENES] =
   {
      0xd8440f96u, 0x85bb67a2u, 0xef039db8u, 0x3d3f23feu, 0x6b76914cu, 0x6ce53651u,
      0x5844cf03u, 0x97da2aa9u, 0x1142b456u, 0x299a715du, 0xe477adcdu, 0x42c40278u,
      0x7657c278u, 0x1538567du, 0x84a5f033u, 0x0db87620u, 0xc61c6b1eu, 0x6589a1f8u,
      0x8053b9d6u, 0x227f0d0du, 0xfb0a3c24u, 0x33327377u, 0x23211c58u, 0x39389bf6u
   };
   static UINT8 state[STATE_SIZE];
   static INT16 out[2 * LONGEST + 2];
   unsigned scene;
   int way;

   for (scene = 0; scene < SCENES; scene++)
      for (way = 0; way < 4; way++)
      {
         static const int at_once[4] = { LONGEST, 1, 7, LONGEST };
         UINT32 hash = 2166136261u;
         int i;

         random_scene(scene);
         for (i = 0; i < ROUNDS; i++)
         {
            const int count = 1 + (int)rnd(LONGEST);

            out[2 * count] = 0x1234;
            run(out, count, at_once[way]);
            CHECK(out[2 * count] == 0x1234);
            hash = sum(hash, out, 2 * (size_t)count);
            hash = (hash ^ (UINT32)chip.irq) * 16777619u;
            if (way == 3)
            {
               blockfile_t file;
               size_t size;

               blockfile_open_write(&file, state, STATE_SIZE);
               scsp_save_state(&chip, &file, "SCSP");
               size = file.offset;
               CHECK(blockfile_finish(&file));
               memset(&chip, 0x55, sizeof(chip));
               scsp_init(&chip, ram);
               blockfile_open_read(&file, state, size);
               CHECK(scsp_load_state(&chip, &file, "SCSP"));
            }
            random_change(scene);
         }
         hash = sum(hash, ram, SCSP_RAM_SIZE / 4);
         if (hash != expected[scene])
         {
            printf("scene %u, way %d: %08x\n", scene, way, hash);
            failures++;
         }
      }
}

/* Samples come out as they are in the RAM, with 8 and with 16 bits, at any address */
static void test_samples(void)
{
   INT16 out[2 * 16];
   int i;

   init();
   for (i = 0; i < 16; i++)
      ram[0x3FFF8 + i] = (UINT16)(1000 * i - 7000);
   play(0, 0, 0x7FFF0, 0, 8, 0);
   scsp_run(&chip, out, 8);
   for (i = 1; i < 6; i++)
      CHECK(out[2 * i] - out[2 * i - 2] == 1000 && out[2 * i + 1] == 0);

   init();
   for (i = 0; i < 16; i++)
      ram[0x100 + i] = (UINT16)((2 * i) << 8 | (2 * i + 1));
   play(5, 0x0010, 0x201, 0, 20, 0);
   scsp_run(&chip, out, 8);
   for (i = 1; i < 6; i++)
      CHECK(out[2 * i] - out[2 * i - 2] == 256);
}

/* The output ends at 16 bits, goes by the main volume and does not get louder with the 18 bit DAC */
static void test_output(void)
{
   INT16 out[2], again[2];
   int i, volume, last = 0;

   init();
   ram[0x100] = ram[0x101] = 0x7000;
   for (i = 0; i < 4; i++)
      play(i, 0x20, 0x200, 0, 1, 0);
   scsp_run(&chip, out, 1);
   scsp_run(&chip, out, 1);
   CHECK(out[0] == 32767 && out[1] == 0);

   init();
   ram[0x100] = ram[0x101] = 0x4000;
   play(0, 0x20, 0x200, 0, 1, 0);
   for (volume = 0; volume < 16; volume++)
   {
      put(0x400, (UINT32)volume);
      scsp_run(&chip, out, 1);
      scsp_run(&chip, out, 1);
      put(0x400, 0x100 | (UINT32)volume);
      scsp_run(&chip, again, 1);
      CHECK(again[0] == out[0]);
      CHECK(volume ? out[0] > last : out[0] == 0);
      last = out[0];
   }
}

/* A long word past the registers changes nothing */
static void test_bounds(void)
{
   static scsp_t before;
   UINT32 addr;

   init();
   scsp_run(&chip, (INT16 *)before.slots, 1);
   before = chip;
   for (addr = 0x430; addr < 0x600; addr += 2)
   {
      put(addr, 0xA5A5);
      CHECK(scsp_read(&chip, addr, 0xFFFF) == 0);
   }
   for (addr = 0x7C0; addr < 0x800; addr += 2)
      put(addr, 0xA5A5);
   for (addr = 0xEE4; addr < 0x1000; addr += 2)
      put(addr, 0xA5A5);
   CHECK(!memcmp(&before, &chip, sizeof(chip)));

   /* each byte of a word on its own */
   scsp_write(&chip, 0x780, 0x1200, 0xFF00);
   scsp_write(&chip, 0x780, 0x0034, 0x00FF);
   CHECK(scsp_read(&chip, 0x780, 0xFFFF) == 0x1234);
}

/* Four bytes wait, the next one has to try again, and they come out in order */
static void test_midi(void)
{
   int i;

   init();
   put(0x41E, 0x008);
   put(0x424, 0x008);
   for (i = 0; i < 4; i++)
      CHECK(scsp_midi_in(&chip, (UINT8)(0x90 + i)));
   CHECK(!scsp_midi_in(&chip, 0xFF));
   CHECK(chip.irq == 1);
   for (i = 0; i < 4; i++)
      CHECK((scsp_read(&chip, 0x404, 0xFFFF) & 0xFF) == (UINT16)(0x90 + i));
   CHECK(chip.irq == 0);
   CHECK(scsp_midi_in(&chip, 0x12));
   CHECK((scsp_read(&chip, 0x404, 0xFFFF) & 0xFF) == 0x12);
}

/* An interrupt never comes before the chip says that it may */
static void test_until_irq(void)
{
   INT16 out[2];
   unsigned scene;
   int came = 0;

   for (scene = 0; scene < 200; scene++)
   {
      int i, until, before;

      seed = scene * 2654435761u + 5;
      init();
      put(0x41E, 0x1C0 & rnd(0x400));
      put(0x424, 0x40);
      put(0x426, 0x80);
      put(0x418 + rnd(3) * 2, rnd(0x800));
      put(0x418 + rnd(3) * 2, rnd(0x800));
      for (i = 0; i < 40; i++)
      {
         before = chip.irq;
         until  = scsp_until_irq(&chip, 600);
         CHECK(until >= 1 && until <= 600);
         while (until-- > 1)
         {
            scsp_run(&chip, out, 1);
            CHECK(chip.irq == before);
         }
         scsp_run(&chip, out, 1);
         came += chip.irq != before;
         put(0x422, 0x7FF);
      }
   }
   CHECK(came > 200);
}

int main(void)
{
   ram = (UINT16 *)malloc(SCSP_RAM_SIZE);
   if (!ram)
      return 1;

   test_scenes();
   test_samples();
   test_output();
   test_bounds();
   test_midi();
   test_until_irq();

   free(ram);
   if (failures)
      printf("scsp_test: %d failure(s)\n", failures);
   return failures != 0;
}
