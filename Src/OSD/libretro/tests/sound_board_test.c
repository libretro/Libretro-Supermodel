/*
 * Checks the sound board with a small 68K program: that each frame has its samples, that what
 * the main board sends arrives, in order and in time, and that nothing depends on where a
 * state is made or how the frames are cut.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

#include "BlockFile.h"
#include "Model3/SoundBoard.h"
#include "OSD/Logger.h"

#define ROM_SIZE   0x80000
#define STATE_SIZE 0x300000
#define BYTES      0x2000       /* where the program puts what it gets, a byte each, */
#define TIMES      0x4000       /* and when, a long word each */

static int failures;
static sound_board_t board;
static UINT16 *rom;
static UINT8 *samples;

#define CHECK(x) \
   do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

enum Result ErrorLog(const char *fmt, ...) { (void)fmt; failures++; return FAIL; }
void InfoLog(const char *fmt, ...) { (void)fmt; }
void DebugLogMessage(const char *fmt, ...) { (void)fmt; }

/* There is no DSB, whose music comes from files */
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

/* It counts, and has the count and the byte written down for each one that comes */
static const UINT16 program[] =
{
   0x21FC, 0x0060, 0x0140, 0x0064,     /* move.l  #handler,$64    level 1 */
   0x33FC, 0x0008, 0x0010, 0x0424,     /* move.w  #8,$100424      which MIDI has */
   0x33FC, 0x0008, 0x0010, 0x041E,     /* move.w  #8,$10041E      and is enabled */
   0x41F8, BYTES,                      /* lea     BYTES,a0 */
   0x43F8, TIMES,                      /* lea     TIMES,a1 */
   0x7200,                             /* moveq   #0,d1 */
   0x027C, 0xF8FF,                     /* andi    #$F8FF,sr */
   0x5281,                             /* loop: addq.l #1,d1 */
   0x60FC                              /* bra     loop */
};
static const UINT16 handler[] =
{
   0x3039, 0x0010, 0x0404,             /* move.w  $100404,d0 */
   0x10C0,                             /* move.b  d0,(a0)+ */
   0x22C1,                             /* move.l  d1,(a1)+ */
   0x33C1, 0x0010, 0x0030,             /* move.w  d1,$100030      the pitch of slot 1 */
   0x4E73                              /* rte */
};

/* It looks at one slot after the other, and changes samples that are played at the same time */
static const UINT16 busy_program[] =
{
   0x21FC, 0x0060, 0x0140, 0x0064,     /* as above */
   0x33FC, 0x0008, 0x0010, 0x0424,
   0x33FC, 0x0008, 0x0010, 0x041E,
   0x41F8, BYTES,
   0x43F8, TIMES,
   0x45F9, 0x0001, 0x0000,             /* lea     $10000,a2 */
   0x7200,
   0x7600,                             /* moveq   #0,d3 */
   0x7400,                             /* moveq   #0,d2 */
   0x027C, 0xF8FF,
   0x5281,                             /* loop: addq.l #1,d1 */
   0x13C1, 0x0010, 0x0408,             /* move.b  d1,$100408 */
   0x3439, 0x0010, 0x0408,             /* move.w  $100408,d2 */
   0xD682,                             /* add.l   d2,d3 */
   0x21C3, 0x3000,                     /* move.l  d3,$3000 */
   0x3801,                             /* move.w  d1,d4 */
   0x0244, 0x07FE,                     /* andi.w  #$7FE,d4 */
   0x3583, 0x4000,                     /* move.w  d3,(a2,d4.w) */
   0x60E0                              /* bra     loop */
};

#define BUSY_HASH 0x7769D139u          /* if the chips are run up to each access of the 68K */

static void start(void)
{
   int i;

   memset(board.ram1, 0, SCSP_RAM_SIZE);
   memset(board.ram2, 0, SCSP_RAM_SIZE);
   sound_board_reset(&board);
   for (i = 0; i < 0x400; i++)
      ((UINT16 *)board.ram1)[0x8000 + i] = (UINT16)(i * 64);

   /* a slot of each chip that plays that over and over */
   for (i = 0; i < 2; i++)
   {
      scsp_t *chip = &board.scsp[i];

      ((UINT16 *)board.ram2)[0x8000 + i * 3] = 0x2000;
      scsp_write(chip, 0x400, 0x000F, 0xFFFF);
      scsp_write(chip, 0x026, 0x03F0, 0xFFFF);
      scsp_write(chip, 0x028, 0x003F, 0xFFFF);
      scsp_write(chip, 0x02A, 0x001F, 0xFFFF);
      scsp_write(chip, 0x02C, 0x0300, 0xFFFF);
      scsp_write(chip, 0x036, i ? 0x6F00 : 0x7F00, 0xFFFF);
      scsp_write(chip, 0x020, 0x1821, 0xFFFF);
   }
}

static UINT8 received(int i)
{
   return board.ram1[(BYTES + i) ^ 1];
}

static UINT32 time_of(int i)
{
   const UINT16 *words = (const UINT16 *)(board.ram1 + TIMES) + 2 * i;
   return (UINT32)words[0] << 16 | words[1];
}

static UINT32 sum(UINT32 hash, const INT16 *data, unsigned count)
{
   while (count--)
      hash = (hash ^ (UINT32)*data++) * 16777619u;
   return hash;
}

/* Bytes come at the time they are sent for, in this frame or the next */
static void test_times(void)
{
   static INT16 out[2 * 735];
   UINT32 step;
   int i;

   start();
   for (i = 0; i < 8; i++)
      sound_board_write_midi(&board, (UINT8)(0x90 + i), 8192 + (UINT32)i * 16384);
   sound_board_run_frame(&board, out, 735, 100, 100, false);
   CHECK(board.queued == 4);
   sound_board_run_frame(&board, out, 735, 100, 100, false);
   CHECK(board.queued == 0);
   for (i = 0; i < 8; i++)
      CHECK(received(i) == 0x90 + i);

   /* a quarter of a frame is 47040 cycles, a round of the loop 18 */
   for (i = 1; i < 8; i++)
   {
      step = time_of(i) - time_of(i - 1);
      CHECK(step > 47040 / 18 - 40 && step < 47040 / 18 + 20);
   }
}

/* None is lost when many come at once, more than the chip can hold */
static void test_many(void)
{
   static INT16 out[2 * 735];
   int i;

   start();
   for (i = 0; i < 200; i++)
      sound_board_write_midi(&board, (UINT8)(i * 7), 30000);
   sound_board_run_frame(&board, out, 735, 100, 100, false);
   CHECK(board.queued == 0);
   for (i = 0; i < 200; i++)
      CHECK(received(i) == (UINT8)(i * 7));
   CHECK(received(200) == 0);
}

/* As many samples as asked for, the same with a state after each frame, and right and left turned round */
static void test_frames(void)
{
   static const unsigned counts[6] = { 735, 1, 766, 767, 64, 1024 };
   static INT16 out[2 * SOUND_BOARD_MAX_FRAMES + 2];
   static UINT8 state[STATE_SIZE];
   UINT32 hashes[3];
   int way, i, k, sounds = 0;

   for (way = 0; way < 3; way++)
   {
      UINT32 hash = 2166136261u;

      start();
      for (i = 0; i < 24; i++)
      {
         const unsigned count = counts[i % 6];

         for (k = 0; k < i % 5; k++)
            sound_board_write_midi(&board, (UINT8)(i + k), (UINT32)k * 21000);
         out[2 * count] = 1234;
         sound_board_run_frame(&board, out, count, 100, 100, way == 2);
         CHECK(out[2 * count] == 1234);
         for (k = 0; k < (int)count; k++)
         {
            sounds += out[2 * k] != 0;
            if (way == 2)
            {
               const INT16 left = out[2 * k];
               out[2 * k]       = out[2 * k + 1];
               out[2 * k + 1]   = left;
            }
         }
         hash = sum(hash, out, 2 * count);
         if (way == 1)
         {
            blockfile_t file;
            size_t size;

            blockfile_open_write(&file, state, STATE_SIZE);
            sound_board_save_state(&board, &file);
            size = file.offset;
            CHECK(blockfile_finish(&file));
            start();
            blockfile_open_read(&file, state, size);
            sound_board_load_state(&board, &file);
         }
      }
      hashes[way] = hash;
   }
   CHECK(hashes[0] == hashes[1]);
   CHECK(hashes[0] == hashes[2]);
   CHECK(sounds > 1000);
}

static void test_shared_ram(void)
{
   static INT16 out[2 * 735];
   UINT32 hash = 2166136261u;
   int i;

   memcpy(rom + 0xC0, busy_program, sizeof(busy_program));
   rom[3] = 0x0180;
   start();
   for (i = 2; i < 12; i++)            /* slot 2 plays the stack over and over */
   {
      const UINT32 base = (UINT32)i * 0x20;
      scsp_t *chip      = &board.scsp[0];

      scsp_write(chip, base + 0x02, i == 2 ? 0 : (UINT16)(i * 64), 0xFFFF);
      scsp_write(chip, base + 0x04, i == 2 ? 0x7E0 : 0x100, 0xFFFF);
      scsp_write(chip, base + 0x06, i == 2 ? 0x800 : 0x900, 0xFFFF);
      scsp_write(chip, base + 0x08, 0x003F, 0xFFFF);
      scsp_write(chip, base + 0x0A, 0x001F, 0xFFFF);
      scsp_write(chip, base + 0x0C, 0x0300, 0xFFFF);
      scsp_write(chip, base + 0x10, (UINT16)(i * 0x30 | (i & 1) << 11), 0xFFFF);
      scsp_write(chip, base + 0x16, 0x5F00, 0xFFFF);
      scsp_write(chip, base, i == 2 ? 0x1820 : 0x1821, 0xFFFF);
   }
   for (i = 0; i < 40; i++)
   {
      sound_board_write_midi(&board, (UINT8)i, i & 1 ? 0 : 20000);
      sound_board_run_frame(&board, out, 735, 100, 100, false);
      hash = sum(hash, out, 2 * 735);
   }
   hash = sum(hash, (const INT16 *)(board.ram1 + 0x3000), 2);
   if (hash != BUSY_HASH)
      printf("sound_board_test: %08lX\n", (unsigned long)hash);
   CHECK(hash == BUSY_HASH);
}

int main(void)
{
   rom     = (UINT16 *)calloc(1, ROM_SIZE);
   samples = (UINT8 *)calloc(1, 0x1000000);
   if (!rom || !samples || !sound_board_init(&board, rom ? (UINT8 *)rom : NULL, samples, 0.0f, 0.0f, 0.0f))
      return 1;
   rom[1] = 0x1000;     /* stack */
   rom[2] = 0x0060;     /* start */
   rom[3] = 0x0100;
   memcpy(rom + 0x80, program, sizeof(program));
   memcpy(rom + 0xA0, handler, sizeof(handler));

   test_times();
   test_many();
   test_frames();
   test_shared_ram();

   free(board.memory_pool);
   free(samples);
   free(rom);
   if (failures)
      printf("sound_board_test: %d failure(s)\n", failures);
   return failures != 0;
}
