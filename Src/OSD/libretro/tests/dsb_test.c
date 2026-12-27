/* Checks the Digital Sound Board: its Z80 starts a stream of MPEG frames, and
 * the music is taken from it at the stream's own rate, starts when the command
 * for it arrives, goes on exactly after a state is loaded and does not depend
 * on how the time is cut in frames. No command or timer interrupt gets lost. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

/* The resampler is checked by itself */
#include "Model3/DSB.c"

#define MAX_SAMPLES_PER_FRAME 767
#define STREAM_START  0x100
#define STREAM_FRAMES 600
#define STATE_SIZE    0x10000

static int failures;
static UINT8 prog_rom[0x8000];
static UINT8 mpeg_rom[0x80000];
static INT32 music[2 * MAX_SAMPLES_PER_FRAME + 1];

#define CHECK(x) \
   do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

/*
 * What the board needs of the rest of the machine. In place of type 2's 68K is
 * one that only takes interrupts, one in LATENCY cycles, and notes them.
 */
#define LATENCY 700

static const bus_t *m68k_bus;
static m68k_irq_ack_t m68k_ack;
static int m68k_level;
static int m68k_busy;
static int timer_interrupts;
static UINT8 commands[256];
static int num_commands;

void M68KInit(const bus_t *bus, m68k_irq_ack_t irq_ack) { m68k_bus = bus; m68k_ack = irq_ack; }
void M68KReset(void) { }
int m68k_cycles_run(void) { return 0; }
void M68KSetIRQ(int level) { m68k_level = level; }

int M68KRun(int cycles)
{
   if (m68k_busy <= 0 && m68k_level)
   {
      const int level = m68k_level;

      m68k_ack(level);
      m68k_busy = LATENCY;
      if (level == 2)
         timer_interrupts++;
      else if (num_commands < 256)
         commands[num_commands++] = m68k_bus->read8(m68k_bus->object, 0xc00001);
   }
   m68k_busy -= cycles;
   return cycles;
}
void M68KGetContext(M68KCtx *ctx) { (void)ctx; }
void M68KSetContext(const M68KCtx *ctx) { (void)ctx; }
void M68KSaveState(blockfile_t *file, const char *name) { blockfile_new_block(file, name, ""); }
void M68KLoadState(blockfile_t *file, const char *name) { (void)file; (void)name; }
enum Result ErrorLog(const char *fmt, ...) { (void)fmt; failures++; return FAIL; }
void DebugLogMessage(const char *fmt, ...) { (void)fmt; }
int filestream_close(RFILE *stream) { (void)stream; return 0; }

int64_t filestream_read_file_or_map(const char *path, void **buf, int64_t *len,
      unsigned hints, RFILE **mapped)
{
   (void)path;
   (void)buf;
   (void)len;
   (void)hints;
   (void)mapped;
   return 0;
}

/* A stream of MPEG-1 layer II frames at 128 kbit/s that decode to silence.
 * @rate_index: 1 for 48 kHz, 2 for 32 kHz. Returns its size. */
static int make_stream(int rate_index)
{
   const int frame_size = rate_index == 1 ? 384 : 576;
   int i;

   memset(mpeg_rom, 0, sizeof(mpeg_rom));
   for (i = 0; i < STREAM_FRAMES; i++)
   {
      UINT8 *frame = &mpeg_rom[STREAM_START + i * frame_size];
      frame[0] = 0xff;
      frame[1] = 0xfd;
      frame[2] = (UINT8)(0x80 | (rate_index << 2));
      frame[3] = 0x04;
   }
   return STREAM_FRAMES * frame_size;
}

/* The Z80 sets the start and the end of the stream and the volume, plays, stops if asked to, and waits */
static void make_program(int size, bool stop)
{
   static const UINT8 ports[6] = { 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7 };
   const UINT32 end            = STREAM_START + size;
   UINT8 values[6];
   UINT8 *p = prog_rom;
   int i;

   values[0] = (UINT8)(STREAM_START >> 16);
   values[1] = (UINT8)(STREAM_START >> 8);
   values[2] = (UINT8)STREAM_START;
   values[3] = (UINT8)(end >> 16);
   values[4] = (UINT8)(end >> 8);
   values[5] = (UINT8)end;

   memset(prog_rom, 0, sizeof(prog_rom));
   for (i = 0; i < 6; i++)
   {
      *p++ = 0x3e; *p++ = values[i];    /* ld a,value */
      *p++ = 0xd3; *p++ = ports[i];     /* out (port),a */
   }
   *p++ = 0x3e; *p++ = 0x00; *p++ = 0xd3; *p++ = 0xe8;   /* full volume */
   *p++ = 0x3e; *p++ = 0x01; *p++ = 0xd3; *p++ = 0xe0;   /* play */
   if (stop)
   {
      *p++ = 0x3e; *p++ = 0x00; *p++ = 0xd3; *p++ = 0xe0;
   }
   *p++ = 0x18; *p++ = 0xfe;                             /* jr $ */
}

/* Where the decoder is in the stream, as the save state has it */
static UINT8 state[STATE_SIZE];

static UINT32 position(dsb_t *dsb)
{
   blockfile_t file;
   UINT32 pos      = 0;
   UINT8 is_playing = 0;

   blockfile_open_write(&file, state, sizeof(state));
   dsb_save_state(dsb, &file);
   CHECK(blockfile_finish(&file));
   blockfile_open_read(&file, state, file.offset);
   CHECK(blockfile_find_block(&file, "DSB1"));
   CHECK(blockfile_read(&file, &is_playing, sizeof(is_playing)));
   CHECK(blockfile_read(&file, &pos, sizeof(pos)));
   CHECK(is_playing);
   return pos;
}

/*
 * After some frames the music has been played for as long as they were, and
 * the decoder is at most the two samples ahead that are interpolated between:
 * so many whole frames of 1152 samples have been read. @count: samples of a
 * frame; 0 for 766 and 767 in turn.
 */
static void test_rate(int rate_index, int rate, int count)
{
   const int frame_size = rate_index == 1 ? 384 : 576;
   long samples         = 0;
   long played;
   dsb_t *dsb;
   UINT32 pos;
   int i, j;

   make_program(make_stream(rate_index), false);
   dsb = dsb_create(DSB_TYPE_1, prog_rom, mpeg_rom, true);
   CHECK(dsb != NULL);
   if (!dsb)
      return;
   dsb_reset(dsb);

   for (i = 0; i < 400; i++)
   {
      const int frames = count ? count : 766 + (i & 1);

      memset(music, 0x55, sizeof(music));
      dsb_run_frame(dsb, music, frames, 100);
      for (j = 0; j < 2 * frames; j++)
         if (music[j] != 0)
            break;
      CHECK(j == 2 * frames);
      CHECK(music[2 * frames] != 0);         /* nothing is written past the frame */
      samples += frames;
   }

   played = (long)((double)samples * rate / 44100.0);
   pos    = position(dsb);
   CHECK(pos % frame_size == 0);
   CHECK((long)(pos / frame_size) >= (played + 1151) / 1152);
   CHECK((long)(pos / frame_size) <= (played + 2 + 1151) / 1152);
   free(dsb);
}

/* A program can read where music was stopped, also after a state */
static void test_stopped_position(void)
{
   blockfile_t file;
   dsb_t *dsb, *other;
   unsigned i;

   make_program(make_stream(2), false);
   dsb   = dsb_create(DSB_TYPE_1, prog_rom, mpeg_rom, true);
   other = dsb_create(DSB_TYPE_1, prog_rom, mpeg_rom, true);
   CHECK(dsb && other);
   if (dsb && other)
   {
      dsb_reset(dsb);
      dsb_reset(other);
      for (i = 0; i < 10; i++)
         dsb_run_frame(dsb, music, 735, 100);
      dsb->mpeg.stopped = true;
      CHECK(dsb->mpeg.pos > 0);
      blockfile_open_write(&file, state, sizeof(state));
      dsb_save_state(dsb, &file);
      CHECK(blockfile_finish(&file));
      blockfile_open_read(&file, state, file.offset);
      dsb_load_state(other, &file);
      CHECK(other->mpeg.stopped);
      for (i = 0xE2; i <= 0xE4; i++)
         CHECK(dsb1_io_read8(other, i) == dsb1_io_read8(dsb, i));
   }
   free(dsb);
   free(other);
}

/* Whatever numbers there are in a state, only the ROM is read */
static void test_bad_state(void)
{
   static const UINT32 bad[] = { 0, 1, 0xFFFFFF, 0x1000000, 0x1000001, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF };
   UINT8 *rom = (UINT8 *)malloc(DSB_MPEG_ROM_SIZE);
   dsb_t *dsb, *other;
   blockfile_t file;
   unsigned i, k;

   make_program(make_stream(2), false);
   dsb   = dsb_create(DSB_TYPE_1, prog_rom, rom, true);
   other = dsb_create(DSB_TYPE_1, prog_rom, rom, true);
   CHECK(rom && dsb && other);
   for (i = 0; rom && dsb && other && i < 8 * 8 * 5; i++)
   {
      if (i == 0)
      {
         /* The program has started the music that it does */
         for (k = 0; k + 576 <= DSB_MPEG_ROM_SIZE; k += 576)
            memcpy(rom + k, &mpeg_rom[STREAM_START], 576);
         memset(rom + k, 0, DSB_MPEG_ROM_SIZE - k);
         dsb_reset(dsb);
         dsb_run_frame(dsb, music, 735, 100);
      }
      dsb->mpeg.buffer      = rom;
      dsb->mpeg.stopped     = false;
      dsb->mpeg.info.hz     = (int)bad[i % 8];
      dsb->using_mpeg_start = i / 64 == 1 ? bad[i / 8 % 8] : 0;
      dsb->using_mpeg_end   = i / 64 == 2 ? bad[i / 8 % 8] : 0x1000;
      dsb->using_loop_start = bad[i / 8 % 8];
      dsb->using_loop_end   = bad[(i + i / 8) % 8];
      dsb->mpeg.pos         = (int)bad[i % 8];
      dsb->mpeg.num_samples = i / 64 == 3 ? (int)bad[i / 8 % 8] : 1;
      dsb->mpeg.pcm_pos     = i / 64 == 4 ? (int)bad[i / 8 % 8] : 0;
      dsb->mpeg.info.channels = 1 + (int)(i & 1);
      blockfile_open_write(&file, state, sizeof(state));
      dsb_save_state(dsb, &file);
      CHECK(blockfile_finish(&file));
      blockfile_open_read(&file, state, file.offset);
      dsb_load_state(other, &file);
      for (k = 0; k < 2; k++)
         dsb_run_frame(other, music, 735, 100);
   }
   free(dsb);
   free(other);
   free(rom);
}

/* Music that was stopped is silent and stays where it is when its state is loaded */
static void test_stopped_state(void)
{
   blockfile_t file;
   dsb_t *dsb, *other;
   UINT32 pos;
   int i;

   make_program(make_stream(2), true);
   dsb   = dsb_create(DSB_TYPE_1, prog_rom, mpeg_rom, true);
   other = dsb_create(DSB_TYPE_1, prog_rom, mpeg_rom, true);
   CHECK(dsb && other);
   if (dsb && other)
   {
      dsb_reset(dsb);
      dsb_reset(other);
      dsb_run_frame(dsb, music, 735, 100);

      blockfile_open_write(&file, state, sizeof(state));
      dsb_save_state(dsb, &file);
      CHECK(blockfile_finish(&file));
      blockfile_open_read(&file, state, file.offset);
      dsb_load_state(other, &file);

      blockfile_open_write(&file, state, sizeof(state));
      dsb_save_state(other, &file);
      CHECK(blockfile_finish(&file));
      blockfile_open_read(&file, state, file.offset);
      dsb_load_state(other, &file);

      for (i = 0; i < 10; i++)
         dsb_run_frame(other, music, 735, 100);

      blockfile_open_write(&file, state, sizeof(state));
      dsb_save_state(other, &file);
      CHECK(blockfile_finish(&file));
      blockfile_open_read(&file, state, file.offset);
      CHECK(blockfile_find_block(&file, "DSB1"));
      CHECK(blockfile_read(&file, &pos, 1));
      CHECK(blockfile_read(&file, &pos, sizeof(pos)));
      CHECK(pos == 0);
   }
   free(dsb);
   free(other);
}

/* Pseudorandom bits in the lowest subbands of the frames */
static void make_noise(void)
{
   UINT32 seed = 1;
   int i, j;

   for (i = 0; i < STREAM_FRAMES; i++)
   {
      UINT8 *frame = &mpeg_rom[STREAM_START + i * 576];

      frame[4] = 0x33;          /* 4 bits of allocation for each channel of 2 subbands */
      frame[5] = 0x33;
      for (j = 40; j < 200; j++)
      {
         seed     = (seed * 1103515245u + 12345u) & 0xffffffffu;
         frame[j] = (UINT8)(seed >> 16);
      }
   }
}

/* Waits for a command by its status bit, and plays */
static void make_waiting_program(void)
{
   UINT8 *p;

   make_program(make_stream(2), false);
   make_noise();
   for (p = prog_rom; !(p[0] == 0x3e && p[1] == 0x01 && p[2] == 0xd3 && p[3] == 0xe0); p++)
      ;
   *p++ = 0xdb; *p++ = 0xf1;    /* in a,(0f1h) */
   *p++ = 0xe6; *p++ = 0x02;    /* and 2 */
   *p++ = 0x28; *p++ = 0xfa;    /* jr z,$-4 */
   *p++ = 0xdb; *p++ = 0xf0;    /* in a,(0f0h) */
   *p++ = 0x3e; *p++ = 0x01; *p++ = 0xd3; *p++ = 0xe0;
   *p++ = 0x18; *p++ = 0xfe;
}

static dsb_t *create_waiting(void)
{
   dsb_t *dsb;

   make_waiting_program();
   dsb = dsb_create(DSB_TYPE_1, prog_rom, mpeg_rom, true);
   if (dsb)
      dsb_reset(dsb);
   return dsb;
}

/* The first sample that is not silent, of 4 frames after a command at @time */
static int find_onset(UINT32 time)
{
   dsb_t *dsb = create_waiting();
   int onset  = -1;
   int i, j;

   CHECK(dsb != NULL);
   if (!dsb)
      return 0;
   dsb_run_frame(dsb, music, 735, 100);
   dsb_send_command(dsb, 0x55, time);
   for (i = 0; i < 4; i++)
   {
      dsb_run_frame(dsb, music, 735, 100);
      for (j = 0; j < 735 && onset < 0; j++)
         if (music[2 * j] != 0.0f || music[2 * j + 1] != 0)
            onset = 735 * i + j;
   }
   CHECK(onset >= 0);
   free(dsb);
   return onset;
}

static void test_command_time(void)
{
   const int first = find_onset(0);
   int i;

   for (i = 1; i < 8; i++)
   {
      const int expected = first + i * 735 / 4;
      const int onset    = find_onset((UINT32)i * 16384);

      CHECK(onset >= expected - 2 && onset <= expected + 2);
   }
}

/* A board that a state is loaded into after every frame plays the same as one that runs on */
static void test_state(void)
{
   static INT32 other_music[2 * MAX_SAMPLES_PER_FRAME + 1];
   dsb_t *dsb   = create_waiting();
   dsb_t *other = create_waiting();
   bool silent  = true;
   blockfile_t file;
   int i, j;

   CHECK(dsb && other);
   if (dsb && other)
   {
      dsb_send_command(dsb, 0x55, 70000);
      dsb_send_command(other, 0x55, 70000);
      for (i = 0; i < 40; i++)
      {
         dsb_run_frame(dsb, music, 735, 100);
         dsb_run_frame(other, other_music, 735, 100);
         CHECK(!memcmp(music, other_music, 2 * 735 * sizeof(music[0])));
         for (j = 0; j < 2 * 735; j++)
            if (music[j] != 0)
               silent = false;

         blockfile_open_write(&file, state, sizeof(state));
         dsb_save_state(other, &file);
         CHECK(blockfile_finish(&file));
         free(other);
         other = create_waiting();
         CHECK(other != NULL);
         if (!other)
            break;
         blockfile_open_read(&file, state, file.offset);
         dsb_load_state(other, &file);
      }
      CHECK(!silent);
   }
   free(dsb);
   free(other);
}

/* The same samples come out, whatever the length of the frames */
static void test_frame_lengths(void)
{
   static const int lengths[4] = { 735, 1, 767, 400 };
   static INT32 samples[4][2 * 12000 + 2 * MAX_SAMPLES_PER_FRAME];
   int i;

   for (i = 0; i < 4; i++)
   {
      dsb_t *dsb;
      int done = 0;

      make_program(make_stream(2), false);
      make_noise();
      dsb = dsb_create(DSB_TYPE_1, prog_rom, mpeg_rom, true);
      CHECK(dsb != NULL);
      if (!dsb)
         return;
      dsb_reset(dsb);
      for (; done < 12000; done += lengths[i])
         dsb_run_frame(dsb, samples[i] + 2 * done, lengths[i], 100);
      CHECK(!memcmp(samples[0], samples[i], 2 * 12000 * sizeof(INT32)));
      free(dsb);
   }
}

/* Every byte of a burst gets to the 68K, in order, and so does each interrupt of the timer */
static void test_type_2(void)
{
   dsb_t *dsb = dsb_create(DSB_TYPE_2, prog_rom, mpeg_rom, true);
   int i;

   CHECK(dsb != NULL);
   if (!dsb)
      return;
   dsb_reset(dsb);
   m68k_level       = 0;
   m68k_busy        = 0;
   num_commands     = 0;
   timer_interrupts = 0;
   for (i = 0; i < 200; i++)
      dsb_send_command(dsb, (UINT8)i, (UINT32)i * 100);
   for (i = 0; i < 60; i++)
      dsb_run_frame(dsb, music, 735, 100);
   CHECK(num_commands == 200);
   for (i = 0; i < num_commands; i++)
      CHECK(commands[i] == (UINT8)i);
   CHECK(timer_interrupts >= 998 && timer_interrupts <= 1001);
   free(dsb);
}

/* How far a sine of @frequency in music of @rate is from what it should be, in dB of it */
static double measure(int rate, double frequency)
{
   const double step = 2.0 * 3.14159265358979323846 * frequency;
   dsb_t *dsb        = dsb_create(DSB_TYPE_1, prog_rom, mpeg_rom, true);
   double error      = 0.0;
   double power      = 0.0;
   long made         = 0;
   int i, j;

   CHECK(dsb != NULL);
   if (!dsb)
      return 0.0;
   dsb_reset(dsb);
   dsb->mpeg.stopped       = false;
   dsb->mpeg.info.hz       = rate;
   dsb->mpeg.info.channels = 2;
   for (i = 0; i < 40; i++)
   {
      /* A quarter of a frame at a time, before the decoder's buffer has been used up */
      dsb->mpeg.num_samples = 1152;
      dsb->mpeg.pcm_pos     = 0;
      for (j = 0; j < 1152; j++)
         dsb->mpeg.pcm[2 * j] = dsb->mpeg.pcm[2 * j + 1] = (INT32)floor(sin(step * (double)(made + j) / rate) * AUDIO_ONE / 2 + 0.5);
      resample(dsb, music, 200, 0, 1, AUDIO_FACTOR(1, 1), AUDIO_FACTOR(1, 1));
      made += dsb->mpeg.pcm_pos / 2;
      for (j = 0; j < 200 && i; j++)
      {
         /* The middle of the filter is RESAMPLER_TAPS / 2 + 1 samples behind the newest */
         const double at       = (double)(i * 200 + j) / OUTPUT_RATE - (double)(RESAMPLER_TAPS / 2 + 1) / rate;
         const double expected = sin(step * at) * AUDIO_ONE / 2;

         error += (music[2 * j] - expected) * (music[2 * j] - expected);
         power += expected * expected;
      }
   }
   free(dsb);
   return 10.0 * log10(error / power + 1e-20);
}

static void test_resampler(void)
{
   CHECK(measure(32000, 1000.0) < -80.0);
   CHECK(measure(32000, 10000.0) < -70.0);
   CHECK(measure(32000, 13000.0) < -55.0);
   CHECK(measure(44100, 15000.0) < -80.0);
   CHECK(measure(48000, 10000.0) < -70.0);
}

int main(void)
{
   test_rate(2, 32000, 735);
   test_rate(1, 48000, 735);
   test_rate(2, 32000, 0);
   test_rate(2, 32000, 1);
   test_stopped_state();
   test_stopped_position();
   test_bad_state();
   test_command_time();
   test_state();
   test_frame_lengths();
   test_type_2();
   test_resampler();

   if (failures)
      printf("dsb_test: %d failure(s)\n", failures);
   return failures != 0;
}
