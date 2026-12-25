/*
 * tilegen_test.c
 *
 * The tile generator only draws the lines that have changed, and says which surfaces are
 * others than before. Here one does that and another, with the same in its memory and
 * registers, is made to draw everything: both have to show the same.
 *
 *    tilegen_test [programs [first]]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Model3/TileGen.h"
#include "OSD/Logger.h"

#define STATE_SIZE      0x130000
#define NAMES           0xF8000
#define COLOURS         0x100000
#define SURFACE         (TILEGEN_WIDTH * TILEGEN_HEIGHT * sizeof(UINT32))

void InfoLog(const char *fmt, ...) { (void)fmt; }
enum Result ErrorLog(const char *fmt, ...) { (void)fmt; return FAIL; }
void DebugLogMessage(const char *fmt, ...) { (void)fmt; }
void ppc_set_irq_line(int line) { (void)line; }

static tilegen_t tested, reference;
static irq_t irq;
static UINT32 random_state;

static UINT32 rnd(void)
{
   random_state ^= random_state << 13;
   random_state ^= random_state >> 17;
   random_state ^= random_state << 5;
   return random_state;
}

static void write32(unsigned addr, UINT32 data)
{
   tilegen_write_ram32(&tested, addr, data);
   tilegen_write_ram32(&reference, addr, data);
}

static void write_register(unsigned reg, UINT32 data)
{
   tilegen_write_register(&tested, reg, data);
   tilegen_write_register(&reference, reg, data);
}

static void begin(void)
{
   int i;

   tilegen_begin_vblank(&tested);
   tilegen_begin_vblank(&reference);
   for (i = 0; i < TILEGEN_HEIGHT; i++)
      reference.shown_lines[i].known = false;
}

static void draw(int line)
{
   tilegen_draw_line(&tested, line);
   tilegen_draw_line(&reference, line);
}

static UINT32 layer(void)
{
   return (rnd() % 4 ? 0x80000000u : 0) | (rnd() & 0x7FFFFFFF);
}

/* What a game does between two frames: mostly little. @names: the bits that names have */
static void change(UINT32 names, UINT32 *offset)
{
   unsigned n = rnd() % 4 ? rnd() % 3 : rnd() % 40;

   while (n--)
   {
      unsigned addr = (rnd() % 3 ? 0xF6000 + rnd() % 0xA000 : rnd() % 0x120000) & ~3u;
      UINT32 data;

      if (rnd() % 3 == 0)
         addr = COLOURS + (rnd() % 0x20000 & ~3u);
      data = rnd() & (addr >= NAMES && addr < COLOURS ? names : 0xFFFFFFFFu);
      switch (rnd() % 5)
      {
         case 0:
         case 1:        /* what is there */
            write32(addr, tilegen_read_ram32(&tested, addr));
            break;
         case 2:
            addr += rnd() % 4;
            tilegen_write_ram8(&tested, addr, (UINT8)data);
            tilegen_write_ram8(&reference, addr, (UINT8)data);
            break;
         case 3:
            addr += rnd() % 2 * 2;
            tilegen_write_ram16(&tested, addr, (UINT16)data);
            tilegen_write_ram16(&reference, addr, (UINT16)data);
            break;
         default:
            write32(addr, data);
            break;
      }
   }
   if (rnd() % 4 == 0)  /* where some lines are scrolled to, and their mask */
   {
      const unsigned first = rnd() % 0x600;

      for (n = 0; n < 32; n++)
         write32(0xF6000 + (first + n) * 4, rnd());
   }
   if (rnd() % 10 == 0)
      write_register(0x60 + rnd() % 4 * 4, layer());
   if (rnd() % 25 == 0)
      write_register(0x20, rnd());
   if (rnd() % 12 == 0) /* there and back again */
   {
      const unsigned reg = 0x40 + rnd() % 2 * 4;
      const UINT32 now   = tilegen_read_register(&tested, reg);

      write_register(reg, *offset);
      *offset = now;
   }
   if (rnd() % 30 == 0)
   {
      tilegen_reset(&tested);
      tilegen_reset(&reference);
      write_register(0x60, 0x80000000u);
   }
}

static void draw_frame(UINT32 names)
{
   const unsigned kind = rnd() % 25;
   const int count     = kind == 0 ? (int)(rnd() % TILEGEN_HEIGHT) : TILEGEN_HEIGHT;
   const bool split    = rnd() % 8 == 0;
   const UINT32 reg    = tilegen_read_register(&tested, 0x60);
   int line;

   begin();
   if (rnd() % 15 == 0) /* one that is not shown */
   {
      for (line = 0; line < 100; line++)
         draw(line);
      begin();
   }
   for (line = 0; line < count; line++)
   {
      if (split && line == 128)
         write_register(0x60, reg ^ 0x10005);
      if (split && line == 256)
         write_register(0x60, reg);
      if (rnd() % 3000 == 0)
         write32(NAMES + (rnd() % 0x8000 & ~3u), rnd() & names);
      if (rnd() % 6000 == 0)
         write32(COLOURS + (rnd() % 0x20000 & ~3u), rnd());
      draw(kind == 1 ? TILEGEN_HEIGHT - 1 - line : kind == 2 && line == 200 ? 7 : line);
   }
}

int main(int argc, char **argv)
{
   const unsigned seeds = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 0) : 40;
   const unsigned first = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 0;
   UINT8 *state         = (UINT8 *)malloc(STATE_SIZE);
   UINT32 *texture[2];
   UINT32 has[2]        = { 0, 0 };
   unsigned seed, differ = 0, kept = 0, sent = 0;

   texture[0] = (UINT32 *)malloc(SURFACE);
   texture[1] = (UINT32 *)malloc(SURFACE);
   if (!state || !texture[0] || !texture[1])
      return 1;
   irq_reset(&irq);
   for (seed = first; seed < first + seeds; seed++)
   {
      /* Some have names of what is not for patterns */
      const UINT32 names = seed % 4 == 3 ? 0xFFFFFFFFu : seed % 2 ? 0x1FFF1FFF : 0x3FFF3FFF;
      UINT32 offset;
      bool have_state = false, ok = true;
      unsigned i;
      int frame;

      random_state = seed * 2654435761u + 99;
      offset       = rnd() & 0x3F3F3F;
      if (!tilegen_init(&tested, &irq) || !tilegen_init(&reference, &irq))
         return 1;
      if (seed % 3)
      {
         tilegen_reset(&tested);
         tilegen_reset(&reference);
      }
      for (i = 0; i < 0x120000; i += 4)
         write32(i, i >= NAMES && i < COLOURS ? rnd() & names : rnd() % 4 ? rnd() : 0);
      write_register(0x20, rnd());
      for (i = 0; i < 4; i++)
         write_register(0x60 + i * 4, layer());

      for (frame = 0; frame < 30 && ok; frame++)
      {
         blockfile_t file;

         change(names, &offset);
         draw_frame(names);
         if (rnd() % 20 == 0)
         {
            blockfile_open_write(&file, state, STATE_SIZE);
            tilegen_save_state(&tested, &file);
            have_state = blockfile_finish(&file);
         }
         if (have_state && rnd() % 20 == 0)
         {
            blockfile_open_read(&file, state, STATE_SIZE);
            tilegen_load_state(&tested, &file);
            blockfile_open_read(&file, state, STATE_SIZE);
            tilegen_load_state(&reference, &file);
         }
         else
         {
            tilegen_sync_snapshots(&tested);
            tilegen_sync_snapshots(&reference);
         }
         for (i = 0; i < 2; i++)
         {
            const tilegen_buffer_t *shown = tested.shown[i];
            const tilegen_buffer_t *right = reference.shown[i];

            if (shown->used != right->used || memcmp(shown->data, right->data, SURFACE))
               ok = false;
            if (!shown->used)
               continue;
            /* As the renderer does */
            if (shown->version != has[i])
            {
               memcpy(texture[i], shown->data, SURFACE);
               has[i] = shown->version;
               sent++;
            }
            else
               kept++;
            if (memcmp(texture[i], right->data, SURFACE))
               ok = false;
         }
         if (!ok)
            printf("  program %u, frame %d differs\n", seed, frame);
      }
      differ += !ok;
      tilegen_free(&tested);
      tilegen_free(&reference);
   }
   free(texture[0]);
   free(texture[1]);
   free(state);
   printf("tile generator: %u of %u differ, %u surfaces of %u were the same as before\n", differ, seeds, kept, kept + sent);
   printf("tile generator: %s\n", differ || !kept ? "FAILED" : "ok");
   return differ || !kept;
}
