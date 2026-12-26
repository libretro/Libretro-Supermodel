/*
 * tilegen_test.c
 *
 * The tile generator only draws the lines that have changed, and says which surfaces are
 * others than before. Here one does that and another, with the same in its memory and
 * registers, is made to draw everything: both have to show the same. So does a drawing here
 * that goes pixel by pixel.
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

/* The two surfaces drawn pixel by pixel */
static UINT32 plain[2][TILEGEN_WIDTH * TILEGEN_HEIGHT];

static UINT32 plain_component(int five_bits, UINT32 offset)
{
   const int value = five_bits * 255 / 31 + 2 * (INT32)(INT8)(offset & 0xFF);
   return (UINT32)(value < 0 ? 0 : value > 255 ? 255 : value);
}

static UINT32 plain_colour(int pair, unsigned index)
{
   const UINT32 colour = tilegen_read_ram32(&reference, COLOURS + index * 4);
   const UINT32 offset = tilegen_read_register(&reference, 0x40 + pair * 4);

   if (colour & 0x8000)
      return 0;
   return 0xFF000000 | plain_component((colour >> 10) & 31, offset >> 16) << 16
      | plain_component((colour >> 5) & 31, offset >> 8) << 8 | plain_component(colour & 31, offset);
}

/* Pixel @x of the 16 of a pair of tiles, or 0 */
static UINT32 plain_pixel(int pair, bool is_4bit, UINT32 names, int x, int y)
{
   const UINT32 name = (x < 8 ? names >> 16 : names) & 0xFFFF;
   UINT32 word;

   x &= 7;
   if (is_4bit)
   {
      word = tilegen_read_ram32(&reference, ((((name & 0x3FFF) << 1) | (name >> 15)) * 8 + y) * 4);
      return plain_colour(pair, (name & 0x7FF0) + ((word >> (28 - x * 4)) & 15));
   }
   word = tilegen_read_ram32(&reference, ((name & 0x3FFF) * 16 + y * 2 + x / 4) * 4);
   return plain_colour(pair, (name & 0x7F00) + ((word >> (24 - x % 4 * 8)) & 0xFF));
}

static void plain_draw(int line)
{
   const UINT32 modes = tilegen_read_register(&reference, 0x20);
   int pair;

   for (pair = 1; pair >= 0; pair--)
   {
      const UINT32 mask = tilegen_read_ram32(&reference, 0xF7000 + line * 4) >> (pair ? 0 : 16);
      int x             = 0;

      while (x < TILEGEN_SHOWN)
      {
         const bool primary = ((mask >> (15 - x / 32)) & 1) != 0;
         const bool changes = primary != (((mask >> (15 - (x + 15 < 512 ? x + 15 : 511) / 32)) & 1) != 0);
         const int layer    = pair * 2 + (primary ? 0 : 1);
         const UINT32 reg   = tilegen_read_register(&reference, 0x60 + layer * 4);
         UINT32 *dest       = plain[(modes >> (8 + layer)) & 1] + line * TILEGEN_WIDTH;
         const int y        = line + (int)((reg >> 16) & 0x1FF);
         int scroll         = (int)(reg & 0x3FF);
         int end            = changes ? 16 - (x & 15) : 16;
         int i, tile;
         UINT32 names;

         if (!(reg & 0x80000000u))
         {
            x += 32 - (x & 15);
            continue;
         }
         if (reg & 0x8000)
            scroll = (int)((tilegen_read_ram32(&reference, 0xF6000 + layer * 0x400 + line / 2 * 4) >> (line & 1 ? 0 : 16)) & 0xFFFF);
         /* Of a pair that the mask changes in, the one before it is seen */
         tile  = ((x + scroll - (changes ? 16 : 0)) / 16) & 31;
         names = tilegen_read_ram32(&reference, NAMES + layer * 0x2000 + ((y / 8) & 63) * 128 + tile * 4);
         for (i = (x + scroll) & 15; i < end && x < TILEGEN_WIDTH; i++, x++)
         {
            const UINT32 colour = plain_pixel(pair, ((modes >> (12 + layer)) & 1) != 0, names, i, y & 7);
            if (colour)
               dest[x] = colour;
         }
      }
   }
}

static void begin(void)
{
   int i;

   memset(plain, 0, sizeof(plain));

   tilegen_begin_vblank(&tested);
   tilegen_begin_vblank(&reference);
   for (i = 0; i < TILEGEN_HEIGHT; i++)
      reference.shown_lines[i].known = false;
}

static void draw(int line)
{
   tilegen_draw_line(&tested, line);
   tilegen_draw_line(&reference, line);
   plain_draw(line);
}

static UINT32 layer(void)
{
   return (rnd() % 4 ? 0x80000000u : 0) | (rnd() & 0x7FFFFFFF);
}

/* What a game does between two frames: mostly little. @names: the bits that names have */
static void change(UINT32 names, UINT32 *offset)
{
   static UINT32 old_names[0x800];
   static bool has_old_names;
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
   if (rnd() % 3 == 0)  /* some rows of names are cleared and written again, most of them with the same */
   {
      const unsigned first = NAMES + rnd() % 0x100 * 128;
      const unsigned count = 32 * (1 + rnd() % 4);
      UINT32 row[128];

      for (n = 0; n < count && first + n * 4 < COLOURS; n++)
      {
         row[n] = tilegen_read_ram32(&tested, first + n * 4);
         write32(first + n * 4, 0);
      }
      if (rnd() % 8 == 0)
         row[rnd() % 128] = rnd() & names;
      for (n = 0; n < count && first + n * 4 < COLOURS; n++)
         write32(first + n * 4, row[n]);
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
   if (has_old_names)
   {
      for (n = 0; n < 0x800; n++)
         write32(NAMES + n * 4, old_names[n]);
      has_old_names = false;
   }
   if (rnd() % 30 == 0)
   {
      for (n = 0; n < 0x800; n++)
         old_names[n] = tilegen_read_ram32(&tested, NAMES + n * 4);
      tilegen_reset(&tested);
      tilegen_reset(&reference);
      write_register(0x60, 0x80000000u);
      if (rnd() % 2)    /* something to see, and the names there were before a frame later */
      {
         for (n = 0; n < 0x40000 - 0xA000 / 4; n += 1 + rnd() % 8)
            write32(n * 4, rnd());
         for (n = 0; n < 0x8000; n += 1 + rnd() % 8)
            write32(COLOURS + n * 4, rnd());
         for (n = 0; n < TILEGEN_HEIGHT; n++)
            write32(0xF7000 + n * 4, 0xFFFF0000u);
         has_old_names = true;
      }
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

/* The frame that is shown goes into a state of its own accord: it may have been drawn before
 * the memory was as it is now */
static bool test_frame(irq_t *irq)
{
   const size_t size = 0x130000 + 2 * SURFACE;
   UINT8 *state      = (UINT8 *)malloc(size);
   UINT32 *frame     = (UINT32 *)malloc(2 * SURFACE);
   blockfile_t file;
   bool ok           = state && frame;
   unsigned i;

   ok = tilegen_init(&tested, irq) && ok;
   for (i = 0; ok && i < 3; i++)
   {
      unsigned k;

      for (k = 0; k < 0x120000; k += 4)
         tilegen_write_ram32(&tested, k, rnd());
      tilegen_write_register(&tested, 0x60, 0x80000000 | (rnd() & 0x1FF03FF));
      tilegen_write_register(&tested, 0x20, i ? 0x100 : 0);
      tilegen_redraw_frame(&tested);
      if (i == 1)
         continue;
      if (i == 0)
      {
         /* The game goes on to write the next one */
         tilegen_write_ram32(&tested, 0, ~tilegen_read_ram32(&tested, 0));
         tilegen_write_register(&tested, 0x60, 0x80000007);
         memcpy(frame, tested.shown[0]->data, SURFACE);
         memcpy(frame + SURFACE / 4, tested.shown[1]->data, SURFACE);
         blockfile_open_write(&file, state, size);
         tilegen_save_state(&tested, &file);
         tilegen_save_frame(&tested, &file);
         ok = blockfile_finish(&file);
      }
      else
      {
         const UINT32 version = tested.shown[0]->version;

         blockfile_open_read(&file, state, size);
         tilegen_load_state(&tested, &file);
         tilegen_load_frame(&tested, &file);
         ok = !file.error && tested.shown[0]->version != version
            && !memcmp(frame, tested.shown[0]->data, SURFACE)
            && !memcmp(frame + SURFACE / 4, tested.shown[1]->data, SURFACE);
         /* and is not taken for one of what the memory has */
         tilegen_redraw_frame(&tested);
         ok = ok && memcmp(frame, tested.shown[0]->data, SURFACE);
      }
   }
   tilegen_free(&tested);
   free(frame);
   free(state);
   return ok;
}

int main(int argc, char **argv)
{
   const unsigned seeds = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 0) : 40;
   const unsigned first = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 0;
   UINT8 *state         = (UINT8 *)malloc(STATE_SIZE);
   UINT32 *texture[2];
   UINT32 has[2]        = { 0, 0 };
   unsigned seed, differ = 0, kept = 0, sent = 0, parts = 0;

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
      if (seed % 5 == 0)   /* mostly blank tiles, with others among them */
      {
         for (i = 0; i < 0x20000; i += 4)
            write32(i, i / 0x40 % 4 == 3 ? rnd() : 0);
         for (i = NAMES; i < COLOURS; i += 4)
            write32(i, rnd() & 0x000F000F);
         write32(COLOURS, 0x8000);
      }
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
            tilegen_redraw_frame(&tested);
            blockfile_open_read(&file, state, STATE_SIZE);
            tilegen_load_state(&reference, &file);
            tilegen_redraw_frame(&reference);
            memset(plain, 0, sizeof(plain));
            for (i = 0; i < TILEGEN_HEIGHT; i++)
               plain_draw((int)i);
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

            if (shown->used != right->used || memcmp(shown->data, right->data, SURFACE)
                  || memcmp(plain[i], right->data, SURFACE))
               ok = false;
            if (!shown->used)
               continue;
            /* As the renderer does */
            if (shown->version != has[i])
            {
               const bool part = shown->base && shown->base == has[i];
               const int from  = part ? shown->first_row * TILEGEN_WIDTH : 0;

               parts += part;
               memcpy(texture[i] + from, shown->data + from,
                     (part ? (size_t)shown->num_rows * TILEGEN_WIDTH : TILEGEN_WIDTH * TILEGEN_HEIGHT) * sizeof(UINT32));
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
   if (!test_frame(&irq))
   {
      printf("the frame of a state differs\n");
      differ++;
   }
   printf("tile generator: %u of %u differ, %u surfaces of %u were the same as before, and %u in part\n", differ, seeds, kept,
         kept + sent, parts);
   printf("tile generator: %s\n", differ || !kept || !parts ? "FAILED" : "ok");
   return differ || !kept || !parts;
}
