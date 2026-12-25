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
   SCSP_Init(ram, ram + 2 * RAM_SIZE, legacy_dsp);
}

static size_t save(UINT8 *state)
{
   blockfile_t file;

   blockfile_open_write(&file, state, STATE_SIZE);
   SCSP_SaveState(&file);
   return blockfile_finish(&file) ? file.offset : 0;
}

#define FRAME 256
static float out[4][FRAME];     /* left channel of the front (0) and of the rear (2) */
static INT16 stereo[2 * FRAME + 2];

/* Byte @addr of a chip's sound RAM, which holds 68K words in host order */
#define RAM8(chip, addr) ram[(chip) * 2 * RAM_SIZE + ((addr) ^ 1)]

static void put16(int chip, UINT32 addr, int value)
{
   RAM8(chip, addr)     = (UINT8)(value >> 8);
   RAM8(chip, addr + 1) = (UINT8)value;
}

/*
 * Sets up a slot and keys it on: no envelope, level or LFO (SDIR), straight to
 * the left output at full level, where a 16 bit sample comes out as it is.
 * @control: SBCTL, SSCTL, LPCTL and PCM8B of register 0.
 */
static void key_on(int chip, int slot, UINT16 control, UINT32 sa, UINT16 lsa, UINT16 lea, UINT16 pitch, UINT16 lfo)
{
   UINT32 base = slot * 0x20;

   SCSP_w16(chip, base + 0x00, 0x1000);                 /* key off */
   SCSP_w16(chip, base + 0x02, (UINT16)sa);
   SCSP_w16(chip, base + 0x04, lsa);
   SCSP_w16(chip, base + 0x06, lea);
   SCSP_w16(chip, base + 0x08, 0x003f);                 /* EGHOLD, fastest attack */
   SCSP_w16(chip, base + 0x0a, 0x001f);
   SCSP_w16(chip, base + 0x0c, 0x0300);                 /* SDIR, STWINH */
   SCSP_w16(chip, base + 0x0e, 0);
   SCSP_w16(chip, base + 0x10, pitch);
   SCSP_w16(chip, base + 0x12, lfo);
   SCSP_w16(chip, base + 0x14, 0);
   SCSP_w16(chip, base + 0x16, 0xe000);                 /* DISDL 7, DIPAN 0 */
   SCSP_w16(chip, base + 0x00, (UINT16)(0x1800 | control | (sa >> 16)));
}

/* Runs the chips for @count samples, with the front on the left and the rear,
 * whose slots are not panned in these tests, on the right */
static void run_samples(int count)
{
   static const float gains[SCSP_GAINS] = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
   int i;

   SCSP_Update(stereo, NULL, count, gains, false);
   for (i = 0; i < count; i++)
   {
      out[0][i] = stereo[2 * i];
      out[2][i] = stereo[2 * i + 1];
   }
}

#define run() run_samples(FRAME)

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

/* Samples are read from the 1 MB of sound RAM, around its end and from any address in it */
static void test_sample_addresses(void)
{
   static const UINT8 bytes[8] = { 10, 20, 30, 40, 50, 60, 70, 80 };
   int chip, odd, i;

   for (chip = 0; chip < 2; chip++)
      for (odd = 0; odd < 2; odd++)
      {
         /* 8 bit samples that start 4 or 3 bytes before the end of the RAM */
         init(false);
         for (i = 0; i < 8; i++)
            RAM8(chip, (0xffffc + i) & 0xfffff) = bytes[i];
         key_on(chip, 3, 0x0010, 0xffffc + odd, 0, 8, 0, 0);
         run();
         for (i = 0; i < 7 - odd; i++)
            CHECK(out[chip * 2][i] == bytes[i + odd] * 256.0f);
      }

   /* 16 bit samples in the upper half of the RAM */
   init(false);
   put16(0, 0x00000, 0x0111);
   put16(0, 0x80000, 0x1234);
   put16(0, 0x80002, 0x2345);
   key_on(0, 0, 0, 0x80000, 0, 8, 0, 0);
   run();
   CHECK(out[0][0] == (float)0x1234);
   CHECK(out[0][1] == (float)0x2345);
}

/* A ramp of 16 bit samples for slot 0 of the master: sample i is i * @slope */
static void ramp(unsigned count, int slope)
{
   unsigned i;

   for (i = 0; i < count; i++)
      put16(0, 0x1000 + i * 2, (int)i * slope);
}

/* Smallest and largest step between two output samples, where the ramp did not start over */
static void steps(float *lowest, float *highest)
{
   int i;

   *lowest  = 1e9f;
   *highest = -1e9f;
   for (i = 1; i < FRAME; i++)
   {
      float step = out[0][i] - out[0][i - 1];
      if (step < -1000.0f)
         continue;
      if (step < *lowest)
         *lowest = step;
      if (step > *highest)
         *highest = step;
   }
}

/* The pitch LFO bends the pitch of the highest octave like any other: by less than a third at most */
static void test_pitch_lfo_high_octave(void)
{
   float lowest, highest;

   init(false);
   ramp(0x8000, 1);
   /* OCT 7, FNS 3FFh: 256 samples per output sample; LFOF 1Fh, saw, PLFOS 7 */
   key_on(0, 0, 0x0020, 0x1000, 0, 0x7800, 0x3bff, 0x7ce0);
   run();
   steps(&lowest, &highest);
   CHECK(lowest >= 256.0f * 0.74f);
   CHECK(highest <= 256.0f * 1.34f);
   CHECK(highest > lowest);
}

/* Every depth and waveform of the pitch LFO bends the pitch, and by no more than the depth allows */
static void test_pitch_lfo(void)
{
   /* cents of PLFOS 1 to 7, as factors */
   static const float deepest[8] = { 1.0f, 1.0041f, 1.0079f, 1.0158f, 1.0323f, 1.0669f, 1.1421f, 1.3303f };
   float lowest, highest;
   int depth, wave;

   for (depth = 1; depth < 8; depth++)
      for (wave = 0; wave < 4; wave++)
      {
         init(false);
         ramp(0x400, 64);
         /* one sample per output sample; LFOF 1Fh: a cycle of the LFO is 256 samples */
         key_on(0, 0, 0, 0x1000, 0, 0x3f0, 0, (UINT16)(0x7c00 | (wave << 8) | (depth << 5)));
         run();
         steps(&lowest, &highest);
         CHECK(highest > lowest);
         CHECK(lowest >= 64.0f / deepest[depth] - 1.0f);
         CHECK(highest <= 64.0f * deepest[depth] + 1.0f);
         /* at least a third of the depth is reached */
         CHECK(highest - lowest >= 64.0f * (deepest[depth] - 1.0f) / 3.0f);
      }
}

/* The interrupts and the DAC of the master are its own, whichever chip was accessed last */
static void test_master(void)
{
   init(false);

   /* a MIDI byte is pending in the master's SCIPD while its interrupt is not enabled */
   SCSP_r16(1, 0x400);
   SCSP_MidiIn(0x42);
   run_samples(1);
   CHECK(SCSP_r16(0, 0x420) & 0x0008);
   CHECK(!(SCSP_r16(1, 0x420) & 0x0008));

   /* 18 bit output of the master: four times the level, and none of it on the slave */
   init(false);
   put16(0, 0x1000, 0x1000);
   put16(0, 0x1002, 0x1000);
   put16(1, 0x1000, 0x1000);
   put16(1, 0x1002, 0x1000);
   key_on(0, 0, 0, 0x1000, 0, 8, 0, 0);
   key_on(1, 0, 0, 0x1000, 0, 8, 0, 0);
   SCSP_w16(0, 0x400, 0x0100);
   SCSP_w16(1, 0x400, 0x0000);
   run_samples(1);
   CHECK(out[0][0] == (float)0x4000);
   CHECK(out[2][0] == (float)0x1000);
}

/* The first key on after power on starts a slot */
static void test_first_key_on(void)
{
   int chip;

   for (chip = 0; chip < 2; chip++)
   {
      init(false);
      put16(chip, 0x1000, 0x1000);
      put16(chip, 0x1002, 0x1000);
      SCSP_w16(chip, 0x02, 0x1000);
      SCSP_w16(chip, 0x06, 8);
      SCSP_w16(chip, 0x08, 0x003f);
      SCSP_w16(chip, 0x0c, 0x0300);
      SCSP_w16(chip, 0x16, 0xe000);
      SCSP_w16(chip, 0x00, 0x1800);
      run_samples(1);
      CHECK(out[chip * 2][0] == (float)0x1000);
   }
}

/* The noise of the LFOs does not depend on what the C library's rand() gives */
static void test_lfo_noise(void)
{
   static float first[FRAME];
   int pass, i;

   for (pass = 0; pass < 2; pass++)
   {
      srand(pass ? 12345 : 1);
      init(false);
      ramp(0x400, 64);
      /* pitch LFO: noise at depth 7 */
      key_on(0, 0, 0, 0x1000, 0, 0x3f0, 0, 0x7fe0);
      run();
      if (!pass)
         memcpy(first, out[0], sizeof(first));
   }
   CHECK(!memcmp(first, out[0], sizeof(first)));

   /* and it is noise: steps of many sizes */
   {
      int sizes = 0;
      for (i = 2; i < FRAME; i++)
         sizes += (out[0][i] - out[0][i - 1]) != (out[0][i - 1] - out[0][i - 2]);
      CHECK(sizes > FRAME / 2);
   }
}

/* A slot of each chip that plays the same 16 bit sample over and over */
static void constant(int front, int rear)
{
   init(false);
   put16(0, 0x1000, front);
   put16(0, 0x1002, front);
   put16(1, 0x1000, rear);
   put16(1, 0x1002, rear);
   key_on(0, 0, 0x0020, 0x1000, 0, 1, 0, 0);
   key_on(1, 0, 0x0020, 0x1000, 0, 1, 0, 0);
}

/* The output: as many stereo frames as asked for, mixed with the gains and rounded */
static void test_output(void)
{
   static const float mean[SCSP_GAINS]  = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.25f };
   static const float front[SCSP_GAINS] = { 1.0f, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f };
   static const float music[2 * 3]      = { 100.0f, -100.0f, 0.25f, -0.25f, 40000.0f, -400000.0f };
   static const int counts[4]           = { 1, 735, 766, 767 };
   static INT16 whole[2 * 2269], parts[2 * 2269 + 2];   /* 1 + 735 + 766 + 767 frames */
   int pass, i, done;

   /* the mean of front and rear, to the nearest of the 16 bit steps */
   constant(0x1001, 0x0002);
   SCSP_Update(stereo, NULL, 2, mean, false);
   CHECK(stereo[2] == 0x0802 && stereo[3] == 0x0802);    /* 2049.5 */
   constant(-0x1001, -0x0002);
   SCSP_Update(stereo, NULL, 2, mean, false);
   CHECK(stereo[2] == -0x0802 && stereo[3] == -0x0802);

   /* each side has its gain, the output stays within 16 bits and can be swapped */
   constant(0x5000, 0);
   SCSP_Update(stereo, NULL, 1, front, false);
   CHECK(stereo[0] == 0x5000 && stereo[1] == 32767);
   constant(-0x5000, 0);
   SCSP_Update(stereo, NULL, 1, front, true);
   CHECK(stereo[0] == -32768 && stereo[1] == -0x5000);

   /* music is mixed in */
   constant(0x0100, 0x0200);
   SCSP_Update(stereo, music, 3, mean, false);
   CHECK(stereo[0] == 0x0180 + 50 && stereo[1] == 0x0180 - 25);
   CHECK(stereo[2] == 0x0180 && stereo[3] == 0x0180);    /* an eighth and a sixteenth */
   CHECK(stereo[4] == 0x0180 + 20000 && stereo[5] == -32768);

   /* a run of samples is the same however it is cut into frames, and nothing is written past them */
   for (pass = 0; pass < 2; pass++)
   {
      init(false);
      ramp(0x400, 64);
      key_on(0, 0, 0x0020, 0x1000, 0, 0x3f0, 0x0123, 0x7de7);
      if (!pass)
         SCSP_Update(whole, NULL, 2269, mean, false);
      else
         for (i = 0, done = 0; i < 4; done += counts[i], i++)
         {
            parts[2 * (done + counts[i])] = 0x1234;
            SCSP_Update(parts + 2 * done, NULL, counts[i], mean, false);
            CHECK(parts[2 * (done + counts[i])] == 0x1234);
         }
   }
   CHECK(!memcmp(whole, parts, sizeof(whole)));
}

/* The slots of the slave modulate each other, whatever the master plays */
static void test_fm_of_slave(void)
{
   static float alone[FRAME];
   int pass, i, moved = 0;

   for (pass = 0; pass < 2; pass++)
   {
      init(false);
      ramp(0x400, 60);
      for (i = 0; i < 0x400; i++)
         RAM8(1, 0x1000 + i) = (UINT8)(i * 37);
      if (pass)
      {
         /* a slot of the master that writes to its sound stack */
         for (i = 0; i < 32; i++)
         {
            key_on(0, i, 0x0020, 0x1000, 0, 0x3f0, 0x0155, 0);
            SCSP_w16(0, i * 0x20 + 0x0c, 0x0100);
         }
      }
      /* slot 0 of the slave is the modulator of its slot 1, and is not heard itself */
      key_on(1, 0, 0x0030, 0x1000, 0, 0x3f0, 0, 0);
      SCSP_w16(1, 0x0c, 0x0100);
      SCSP_w16(1, 0x16, 0x0000);
      key_on(1, 1, 0x0030, 0x1100, 0, 0x200, 0, 0);
      SCSP_w16(1, 0x20 + 0x0e, 0xcfff);     /* MDL 12, both inputs the slot before */
      run();
      if (!pass)
         memcpy(alone, out[2], sizeof(alone));
   }
   CHECK(!memcmp(alone, out[2], sizeof(alone)));

   /* and they do modulate: without it the samples come one after the other */
   for (i = 0; i < 64; i++)
      moved += alone[i] != (float)((signed char)(UINT8)((i + 0x100) * 37) * 256);
   CHECK(moved > 16);
}

int main(void)
{
   ram = (UINT8 *)malloc(4 * RAM_SIZE);
   if (!ram)
      return 1;

   test_register_bounds();
   test_long_writes();
   test_madrs();
   test_sample_addresses();
   test_pitch_lfo();
   test_pitch_lfo_high_octave();
   test_master();
   test_first_key_on();
   test_lfo_noise();
   test_output();
   test_fm_of_slave();

   free(ram);
   if (failures)
      printf("scsp_test: %d failure(s)\n", failures);
   return failures != 0;
}
