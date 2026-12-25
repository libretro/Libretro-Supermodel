/* Checks the Digital Sound Board: its Z80 starts a stream of silent MPEG
 * frames, and the music is taken from it at the stream's own rate. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

#include "BlockFile.h"
#include "Model3/DSB.h"
#include "CPU/68K/68K.h"
#include "OSD/Logger.h"

#define MAX_SAMPLES_PER_FRAME 767
#define STREAM_START  0x100
#define STREAM_FRAMES 600
#define STATE_SIZE    0x10000

static int failures;
static UINT8 prog_rom[0x8000];
static UINT8 mpeg_rom[0x80000];
static float music[2 * MAX_SAMPLES_PER_FRAME + 1];

#define CHECK(x) \
   do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

/* What the board needs of the rest of the machine; type 2's 68K is not there */
void M68KInit(const bus_t *bus, m68k_irq_ack_t irq_ack) { (void)bus; (void)irq_ack; }
void M68KReset(void) { }
int M68KRun(int cycles) { return cycles; }
void M68KSetIRQ(int level) { (void)level; }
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
         if (music[j] != 0.0f)
            break;
      CHECK(j == 2 * frames);
      CHECK(music[2 * frames] != 0.0f);         /* nothing is written past the frame */
      samples += frames;
   }

   played = (long)((double)samples * rate / 44100.0);
   pos    = position(dsb);
   CHECK(pos % frame_size == 0);
   CHECK((long)(pos / frame_size) >= (played + 1151) / 1152);
   CHECK((long)(pos / frame_size) <= (played + 2 + 1151) / 1152);
   free(dsb);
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

int main(void)
{
   test_rate(2, 32000, 735);
   test_rate(1, 48000, 735);
   test_rate(2, 32000, 0);
   test_rate(2, 32000, 1);
   test_stopped_state();

   if (failures)
      printf("dsb_test: %d failure(s)\n", failures);
   return failures != 0;
}
