/*
 * Checks the SCSP through its registers: what the 68K writes and reads, the samples that come
 * out and the interrupts. The sums in here are of when it made the same as Mednafen's, which
 * was compared to the hardware: samples, registers, RAM and interrupts.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libretro.h>
#include <features/features_cpu.h>

#include "BlockFile.h"
#include "Sound/SCSP.h"
#include "OSD/Logger.h"

#define STATE_SIZE 0x4000
#define SCENES     32
#define EFFECT_SCENES 8    /* the last of them have an effect as games do */
#define ROUNDS     12
#define LONGEST    400

static int failures;
static UINT16 *ram;
static scsp_t chip;

#define CHECK(x) \
   do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

enum Result ErrorLog(const char *fmt, ...) { (void)fmt; failures++; return FAIL; }

static UINT32 seed;

/* Not more than one in an expression: the order would be up to the compiler */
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
   const UINT32 pitch = rnd(0x1000);
   const UINT32 kind  = rnd(0x1000);

   put(base + 0x02, start);
   put(base + 0x04, from);
   put(base + 0x06, from + rnd(2000));
   put(base + 0x08, rnd(0x10000));
   put(base + 0x0A, rnd(0x4000));
   put(base + 0x0C, rnd(4) ? rnd(0x100) : rnd(0x1000));
   put(base + 0x0E, modulated && rnd(2) ? rnd(0x10000) : 0);
   put(base + 0x10, ((pitch >> 10) + 14) % 16 << 11 | (pitch & 0x3FF));
   put(base + 0x12, rnd(2) ? 0 : rnd(0x10000));
   put(base + 0x14, rnd(0x80));
   put(base + 0x16, rnd(0x10000));
   put(base, 0x1000 | (kind & 0xC00 ? 0x800 : 0) | (kind & 0x380 ? 0 : 0x80) | (kind & 0x70) | start >> 16);
}

/* Steps as games have them: products with coefficients, and one access to RAM at a time */
static void regular_program(void)
{
   UINT32 i;

   for (i = 0; i < 128; i++)
   {
      UINT32 access = rnd(3) || i == 127 ? 0 : 0x2000u << rnd(2);
      UINT32 read   = rnd(128);
      UINT32 a      = rnd(0x10000);
      UINT32 b      = rnd(0x10000);
      UINT32 c      = rnd(0x10000);
      UINT32 input  = rnd(0x32);

      put(0x800 + i * 8, read << 8 | (a & 0x80) | (a & 0x300 ? a & 127 : read));
      put(0x802 + i * 8, (b & 0x8000) | (b & 0x300 ? 0x2000 : 0) | input << 6 | (b & 63));
      put(0x804 + i * 8, (c & 0x9F33) | access);
      put(0x806 + i * 8, rnd(0x10000) & 0xFFFD);
   }
}

/*
 * An effect: for each of two channels a filter, a delay line in the RAM that is read in some
 * places, one of a few samples that gets its own output, and another filter.
 */
static UINT32 program_step;

static void step(UINT32 word0, UINT32 word1, UINT32 word2, UINT32 word3)
{
   put(0x800 + program_step * 8, word0);
   put(0x802 + program_step * 8, word1);
   put(0x804 + program_step * 8, word2);
   put(0x806 + program_step * 8, word3);
   program_step++;
}

#define TRA(n)    ((UINT32)(n) << 8)
#define TWT(n)    (0x80 | (UINT32)(n))
#define COEF      0x2000
#define INPUT(n)  (0x8000 | (UINT32)(n) << 6)
#define IWT(n)    (0x20 | (UINT32)(n))
#define MWT       0x4000
#define MRT       0x2000
#define EWT(n)    (0x1000 | (UINT32)(n) << 8)
#define DOUBLE    0x10
#define ZERO      0x02
#define ADD_SUM   0x01
#define CRA(n)    ((UINT32)(n) << 9)
#define MASA(n)   ((UINT32)(n) << 2)
#define NOFL      0x100

/* Has what TEMP has at @at now and one and two samples ago filtered to @to */
static void filter_steps(UINT32 at, UINT32 to, UINT32 coef, UINT32 shift)
{
   step(TRA(at),     COEF, ZERO,    CRA(coef));
   step(TRA(at + 1), COEF, ADD_SUM, CRA(coef + 1));
   step(TRA(at + 2), COEF, ADD_SUM, CRA(coef + 2));
   step(TRA(to + 1), COEF, ADD_SUM, CRA(coef + 3));
   step(TRA(to + 2), COEF, ADD_SUM, CRA(coef + 4));
   step(TWT(to), 0, shift, 0);
}

static void effect_scene(unsigned scene)
{
   UINT32 channel, i;

   program_step = 0;
   for (i = 0; i < 512; i++)
      put(0x800 + i * 2, 0);
   for (i = 0; i < 64; i++)     /* the filters do not run away */
      put(0x700 + i * 2, (rnd(0x3800) - 0x1C00) & 0xFFF8);
   for (channel = 0; channel < 2; channel++)
   {
      const UINT32 c = channel * 32, t = channel * 48, m = channel * 16, a = channel * 8;
      const UINT32 at = channel * 0x3000;

      put(0x780 + a * 2, at);
      for (i = 1; i < 4; i++)
         put(0x780 + (a + i) * 2, at + 200 + rnd(0x2000));
      put(0x780 + (a + 4) * 2, at + 0x2800);
      put(0x780 + (a + 5) * 2, at + 0x2800 + 3 + rnd(scene & 2 ? 20 : 200));

      step(0, COEF | INPUT(0x20 + channel), ZERO, CRA(c));
      step(TWT(t + 40), COEF | INPUT(0x22 + channel), ZERO, CRA(c + 1));
      step(TWT(t + 36), 0, 0, 0);
      filter_steps(t + 40, t + 32, c + 2, scene & 1 ? DOUBLE : 0);
      step(TRA(t + 32), COEF, ZERO, CRA(c + 7));
      step(TRA(t + 36), COEF, ADD_SUM, CRA(c + 8));
      if (!(program_step & 1))
         step(0, 0, ADD_SUM, 0);
      step(0, 0, MWT | ZERO, MASA(a) | (scene & 4 ? NOFL : 0));
      for (i = 1; i < 4; i++)
      {
         step(0, 0, ZERO, 0);
         step(0, i > 1 ? IWT(m + i - 1) : 0, MRT | ZERO, MASA(a + i) | (scene & 4 ? NOFL : 0));
      }
      step(0, 0, ZERO, 0);
      step(0, IWT(m + 3), MRT | ZERO, MASA(a + 5));
      step(0, COEF | INPUT(m + 1), ZERO, CRA(c + 9));
      step(0, COEF | INPUT(m + 2) | IWT(m + 4), ADD_SUM, CRA(c + 10));
      step(0, COEF | INPUT(m + 3), ADD_SUM, CRA(c + 11));
      step(0, COEF | INPUT(m + 4), ADD_SUM, CRA(c + 12));
      if (!(program_step & 1))
         step(0, 0, ADD_SUM, 0);
      step(TWT(t + 28), 0, MWT | ZERO, MASA(a + 4));
      filter_steps(t + 28, t + 20, c + 13, 0);
      step(TRA(t + 20), COEF, ZERO, CRA(c + 18));
      step(0, 0, EWT(channel) | ZERO, 0);
      step(TRA(t + 28), COEF, ZERO, CRA(c + 19));
      step(0, 0, EWT(2 + channel) | ZERO, 0);
   }
   /* not from where the ring buffer is */
   put(0x402, 1 << 7 | 0x30);
   for (i = 0; i < SCSP_SLOTS; i++)
   {
      put(i * 0x20 + 0x02, rnd(0x10000));
      put(i * 0x20, 0x1000 | (i % 3 ? 0 : 0x800) | 0x20 | rnd(4));
      put(i * 0x20 + 0x0E, 0);
      put(i * 0x20 + 0x14, (i & 3) << 3 | 7);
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
   i = (int)rnd(4) << 7;
   put(0x402, (UINT32)i | rnd(0x30));
   for (i = 0; i < 64; i++)
      put(0x700 + (UINT32)i * 2, rnd(0x10000));
   for (i = 0; i < 32; i++)
      put(0x780 + (UINT32)i * 2, rnd(0x10000));
   if (scene % 4)
      for (i = 0; i < 512; i++)
      {
         const UINT32 word = rnd(0x10000);
         put(0x800 + (UINT32)i * 2, word & rnd(0x10000));
      }
   if (scene & 1)
      regular_program();
   for (i = 0; i < SCSP_SLOTS; i++)
      random_slot(i, modulated);
   put(0x41E, 0x3FF);
   put(0x424, rnd(256));
   put(0x426, rnd(256));
   put(0x428, rnd(256));
   if (scene >= SCENES - EFFECT_SCENES)
      effect_scene(scene);
}

static void random_change(unsigned scene)
{
   UINT32 which, value;

   if (scene >= SCENES - EFFECT_SCENES)
   {
      const UINT32 slot  = rnd(SCSP_SLOTS) * 0x20;
      const UINT32 value = (rnd(0x3000) - 0x1800) & 0xFFF8;

      if (rnd(4))
         put(slot, 0x1000 | (chip.slots[slot >> 5].regs[0] ^ 0x800));
      else
         put(0x700 + rnd(64) * 2, value);
      return;
   }
   which = rnd(SCSP_SLOTS) * 0x20;
   value = rnd(0x10000);
   switch (rnd(6))
   {
      case 0:  random_slot((int)rnd(SCSP_SLOTS), scene % 3 == 0); break;
      case 1:  put(which + 0x10, value & 0x7FF);                   break;
      case 2:  put(0x418 + rnd(3) * 2, value & 0x7FF);             break;
      case 3:  put(0x422, rnd(0x400));                            break;
      case 4:  put(0x408, rnd(32) << 11);                         break;
      default: put(which + 0x16, value);                           break;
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
   scsp_flush(&chip);
}

/* The same comes out however the samples are cut into runs, and also with a state in between */
static void test_scenes(void)
{
   static const UINT32 expected[SCENES] =
   {
      0x63249a30u, 0xfd45798eu, 0x7e68f769u, 0xc74330b1u, 0xebbd73edu, 0x7772327au,
      0xeb0dcf39u, 0x6e9339e6u, 0xe8bb6da5u, 0xd4738312u, 0x417b993au, 0x3fe9f2b4u,
      0xd47ad304u, 0x9dbeac08u, 0x46a9a230u, 0xcbd9dd0cu, 0x9d21f849u, 0xbea766ccu,
      0x195517acu, 0xfed60540u, 0xeb6e63c6u, 0xdaec48c7u, 0xff2c721eu, 0xe9d34bc0u,
      0x6261bfe6u, 0xded946e9u, 0xda38fcafu, 0x9ad396acu, 0xadb55307u, 0xd0e18096u,
      0x938eca29u, 0x7ab7fa65u
   };
   /* The vectors of the CPU, and those that it has of older ones */
   static const UINT64 vectors[4] = { ~(UINT64)0, 0, RETRO_SIMD_SSE2, RETRO_SIMD_SSE4 };
   static UINT8 state[STATE_SIZE];
   static INT16 out[2 * LONGEST + 2];
   unsigned scene;
   int way;

   for (scene = 0; scene < SCENES; scene++)
      for (way = 0; way < 7; way++)
      {
         static const int at_once[7] = { LONGEST, 1, 7, LONGEST, LONGEST, LONGEST, LONGEST };
         const scsp_kernels_t *kernels = scsp_kernels(cpu_features_get() & vectors[way > 3 ? way - 3 : 0]);
         UINT32 hash = 2166136261u;
         int i;

         random_scene(scene);
         chip.kernels = kernels;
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
               chip.kernels = kernels;
               blockfile_open_read(&file, state, size);
               CHECK(scsp_load_state(&chip, &file, "SCSP"));
            }
            random_change(scene);
         }
         hash = sum(hash, ram, SCSP_RAM_SIZE / 4);
         /* These are run by a plan, but for a while after a state */
         CHECK(scene < SCENES - EFFECT_SCENES || way == 3 || chip.dsp.plan == 2);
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
   run(out, 8, 1);
   for (i = 1; i < 6; i++)
      CHECK(out[2 * i] - out[2 * i - 2] == 1000 && out[2 * i + 1] == 0);

   init();
   for (i = 0; i < 16; i++)
      ram[0x100 + i] = (UINT16)((2 * i) << 8 | (2 * i + 1));
   play(5, 0x0010, 0x201, 0, 20, 0);
   run(out, 8, 1);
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
   run(out, 1, 1);
   run(out, 1, 1);
   CHECK(out[0] == 32767 && out[1] == 0);

   init();
   ram[0x100] = ram[0x101] = 0x4000;
   play(0, 0x20, 0x200, 0, 1, 0);
   for (volume = 0; volume < 16; volume++)
   {
      put(0x400, (UINT32)volume);
      run(out, 1, 1);
      run(out, 1, 1);
      put(0x400, 0x100 | (UINT32)volume);
      run(again, 1, 1);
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
   run((INT16 *)before.slots, 1, 1);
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
      for (i = 0; i < 2; i++)
      {
         const UINT32 timer = rnd(3) * 2;
         put(0x418 + timer, rnd(0x800));
      }
      for (i = 0; i < 40; i++)
      {
         before = chip.irq;
         until  = scsp_until_irq(&chip, 600);
         CHECK(until >= 1 && until <= 600);
         while (until-- > 1)
         {
            run(out, 1, 1);
            CHECK(chip.irq == before);
         }
         run(out, 1, 1);
         came += chip.irq != before;
         put(0x422, 0x7FF);
      }
   }
   CHECK(came > 200);
}

static scsp_t before;

/* As games have it: samples of some length, no noise, and seldom one slot that modulates another or
 * plays backward */
static void calm_slot(int slot)
{
   const UINT32 base = (UINT32)slot * 0x20;

   random_slot(slot, !rnd(5));
   put(base + 0x06, chip.slots[slot].loop_start + 2000 + rnd(20000));
   put(base + 0x12, chip.slots[slot].regs[9] & 0xFCE7);
   put(base, (chip.slots[slot].regs[0] & (rnd(4) ? 0xFE3F : 0xFE7F)) | 0x1000);
}

static void calm_scene(unsigned scene)
{
   int i;

   random_scene(scene);
   for (i = 0; i < SCSP_SLOTS; i++)
      calm_slot(i);
}

static size_t state_of(UINT8 *state)
{
   blockfile_t file;

   blockfile_open_write(&file, state, STATE_SIZE);
   scsp_save_state(&chip, &file, "scsp");
   blockfile_finish(&file);
   return file.offset;
}

/* What a slot will show is known without running the others, and nothing has changed after that */
static void test_look_ahead(void)
{
   static UINT8 states[2][STATE_SIZE];
   static INT16 out[2 * SCSP_MAX_BLOCK];
   unsigned known = 0;
   unsigned scene;
   int round;

   for (scene = 0; scene < SCENES; scene++)
   {
      seed = scene * 7919 + 3;
      init();
      calm_scene(scene);
      for (round = 0; round < 60; round++)
      {
         const int count     = 1 + (int)rnd(SCSP_MAX_BLOCK);
         const UINT32 number = rnd(SCSP_SLOTS);
         UINT16 monitor;
         size_t size;

         scsp_flush(&chip);
         size = state_of(states[0]);
         if (scsp_look_ahead(&chip, number, count, &monitor))
         {
            CHECK(state_of(states[1]) == size && !memcmp(states[0], states[1], size));
            put(0x408, number << 11);
            scsp_run(&chip, out, count);
            CHECK(scsp_read(&chip, 0x408, 0xFFFF) == monitor);
            known++;
         }
         else
            scsp_run(&chip, out, count);
         scsp_flush(&chip);
         if (!rnd(4))
            calm_slot((int)rnd(SCSP_SLOTS));
      }
   }
   CHECK(known > 500);
}

/* The 68K does not have to wait where nothing is said to be read or written: that is so */
static void test_shared_ram(void)
{
   static INT16 out[2][2 * SCSP_MAX_BLOCK];
   UINT16 *copy   = (UINT16 *)malloc(SCSP_RAM_SIZE);
   unsigned tried = 0, near_ones = 0, needed = 0;
   unsigned scene;
   const scsp_slot_t *slot = &chip.slots[0];
   int round, i;

   if (!copy)
      return;
   for (scene = 0; scene < SCENES; scene++)
   {
      seed = scene * 104729 + 7;
      init();
      calm_scene(scene);
      for (round = 0; round < 120; round++)
      {
         const int count         = 1 + (int)rnd(rnd(2) ? 4 : SCSP_MAX_BLOCK);
         UINT32 word             = rnd(SCSP_RAM_SIZE / 2);
         UINT32 at;
         UINT16 value;
         unsigned uses;
         bool waits;

         scsp_flush(&chip);
         /* The same one for a while, which gets to where it was not before */
         if (!rnd(8))
            slot = &chip.slots[rnd(SCSP_SLOTS)];
         for (i = 0; i < 40 && !(chip.key_execute ? slot->key : slot->playing); i++)
            slot = &chip.slots[rnd(SCSP_SLOTS)];
         at     = chip.key_execute ? 0 : slot->address;
         if (rnd(4))                  /* where one plays */
            word = (slot->is_8bit ? (slot->start + at) >> 1 : (slot->start >> 1) + at) + (rnd(3) ? rnd(((UINT32)count << slot->octave >> 6) + 3) : rnd(4000));
         else if (rnd(2))             /* or the DSP */
            word = ((UINT32)chip.ring_base << 12) + rnd(0x2000);
         word  &= SCSP_RAM_SIZE / 2 - 1;
         uses   = SCSP_PAGE_USES(&chip, word * 2);
         waits  = uses && (uses != SCSP_PAGE_PLAYS || scsp_plays_soon(&chip, word * 2));
         value  = ram[word];

         before = chip;
         memcpy(copy, ram, SCSP_RAM_SIZE);
         scsp_run(&chip, out[0], count);
         scsp_flush(&chip);
         if (!(uses & SCSP_PAGE_WRITES))
            CHECK(ram[word] == value);
         if (!waits)
         {
            chip      = before;
            memcpy(ram, copy, SCSP_RAM_SIZE);
            ram[word] = (UINT16)(value ^ 0x5555);
            scsp_run(&chip, out[1], count);
            scsp_flush(&chip);
            CHECK(!memcmp(out[0], out[1], 4 * (size_t)count));
            tried++;
            near_ones += uses != 0;
         }
         else
            needed++;
         if (!rnd(12))
            calm_slot((int)rnd(SCSP_SLOTS));
      }
   }
   CHECK(tried > 300 && near_ones > 100 && needed > 100);
   free(copy);
}

static void copy_near(scsp_t *to, const scsp_t *from)
{
   memcpy(to->near_at, from->near_at, sizeof(to->near_at));
   memcpy(to->near_first, from->near_first, sizeof(to->near_first));
   memcpy(to->near_end, from->near_end, sizeof(to->near_end));
   memcpy(to->near_known, from->near_known, sizeof(to->near_known));
}

/* The same with one slot in each way to play, maybe with another one that modulates it, over the end
 * of a page and back */
static void test_shared_wave(void)
{
   static INT16 out[2][2 * SCSP_MAX_BLOCK];
   static UINT16 copy[0x2000];
   unsigned waits = 0, others = 0;
   int kind, round, i, k;

   for (kind = 0; kind < 32; kind++)
   {
      seed = (UINT32)kind * 31 + 5;
      init();
      for (i = 0; i < 0x2000; i++)
         ram[i] = (UINT16)rnd(0x10000);
      /* The loop, 8 bits, and twice as fast */
      play(1, (UINT32)(kind & 3) << 5 | (kind & 4 ? 0x10 : 0), 0x700 * 2, 0x80, kind & 4 ? 0x900 : 0x480, kind & 8 ? 0x0800 : 0x0123);
      if (kind & 16)
      {
         play(0, 0x20, 0x1800 * 2, 0, 0x100, 0x0321);
         put(0x00C, 0x0100);
         put(0x02E, 0xFFFF);          /* by the slot before it */
      }
      for (round = 0; round < 220; round++)
      {
         const int count = 1 + (int)rnd(rnd(2) ? 3 : 24);

         scsp_flush(&chip);
         SCSP_PAGE_USES(&chip, 0);
         before = chip;
         memcpy(copy, ram, sizeof(copy));
         scsp_run(&chip, out[0], count);
         scsp_flush(&chip);
         for (k = 0; k < 12; k++)
         {
            const UINT32 word = (k & 1 ? 0x780 : 0x680) + rnd(k & 1 ? 0x100 : 0x500);
            const scsp_t after = chip;
            bool differs;

            chip = before;
            if (SCSP_PAGE_USES(&chip, word * 2) && scsp_plays_soon(&chip, word * 2))
               waits++;
            else
            {
               ram[word] ^= 0x5555;
               scsp_run(&chip, out[1], count);
               scsp_flush(&chip);
               ram[word] ^= 0x5555;
               differs    = memcmp(out[0], out[1], 4 * (size_t)count) != 0;
               CHECK(!differs);
               others++;
            }
            /* What is known of the pages stays */
            copy_near(&before, &chip);
            chip = after;
            copy_near(&chip, &before);
         }
      }
   }
   CHECK(waits > 5000 && others > 5000);

   /* A slot that is keyed on starts at once */
   init();
   play(1, 0x20, 0x4000, 0, 0x100, 0);
   scsp_run(&chip, out[0], 8);
   CHECK(!SCSP_PAGE_USES(&chip, 0x9000) && !scsp_plays_soon(&chip, 0x9000));
   play(2, 0x20, 0x9000, 0, 0x100, 0);
   CHECK(SCSP_PAGE_USES(&chip, 0x9000) == SCSP_PAGE_PLAYS && scsp_plays_soon(&chip, 0x9000));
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
   test_look_ahead();
   test_shared_ram();
   test_shared_wave();

   free(ram);
   if (failures)
      printf("scsp_test: %d failure(s)\n", failures);
   return failures != 0;
}
