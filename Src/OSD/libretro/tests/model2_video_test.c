/*
 * The 3D and the tilemaps of the Model 2.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "BlockFile.h"
#include "Model2/Model2Quad.h"
#include "Model2/Model2Tilemap.h"
#include "Model2/Model2Video.h"
#include "OSD/Logger.h"

static unsigned failures;

#define CHECK(condition) \
   do { if (!(condition)) { printf("model2_video_test.c:%d: %s\n", __LINE__, #condition); failures++; } } while (0)

enum Result ErrorLog(const char *fmt, ...)
{
   (void)fmt;
   return FAIL;
}

void DebugLogMessage(const char *fmt, ...)
{
   (void)fmt;
}

#define WHITE        0xFFFFFFFF
#define STATE_SIZE   (8 * 1024 * 1024)

#define DOUBLE_SIDED 0x20000
#define QUAD         (1 | (2 << 8) | (1 << 10) | DOUBLE_SIDED)     /* as deep as its nearest corner */

static UINT32 list[MODEL2_BUFFER_WORDS], polygon_rom[1024];
static UINT32 sheets[2][MODEL2_SHEET_WORDS];
static UINT16 palette[0x2000], colour_tables[0x6000], texture_rom[1024];
static UINT8 lumas[0x8000], gamma_table[256];
static UINT32 picture[MODEL2_HEIGHT][MODEL2_WIDTH];
static model2_video_t *video;
static unsigned length, rom_length;

static UINT32 bits(float number)
{
   UINT32 value;

   memcpy(&value, &number, sizeof(value));
   return value;
}

static void put(UINT32 word)
{
   list[length++] = word;
}

static void put_command(unsigned command)
{
   put((UINT32)command << 23);
}

static void put_point(float x, float y, float z)
{
   polygon_rom[rom_length++] = bits(x);
   polygon_rom[rom_length++] = bits(y);
   polygon_rom[rom_length++] = bits(z);
}

static void put_window(unsigned left, unsigned bottom, unsigned right, unsigned top)
{
   int i;

   put_command(3);
   put((left << 16) | bottom);
   put((right << 16) | top);
   for (i = 0; i < 4; i++)
      put((248u << 16) | 192);
}

/* The eye at the middle of the screen, where something 100 units away has 1 unit a pixel */
static void begin_list(void)
{
   static const float matrix[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
   int i;

   length     = 0;
   rom_length = 0;
   memset(list, 0, sizeof(list));
   memset(polygon_rom, 0, sizeof(polygon_rom));
   put_window(0, 0, 495, 383);
   put_command(9);
   put(bits(100.0f));
   put(bits(100.0f));
   put_command(0x0B);
   for (i = 0; i < 12; i++)
      put(bits(matrix[i]));
   put_command(7);
   put(0);
   put_command(8);                    /* depths of 1 and more are told from each other */
   put(bits(1.0f));
   put_command(6);                    /* a material that is always bright, and one that is not */
   put(0);
   put(2);
   put(0xFF00);
   put(bits(1.0f));
   put(0x00FF);
   put(bits(1.0f));
   put_command(0x16);
   put(bits(1.0f));
   put_command(0x0A);
   put(0);
   put(0);
   put(bits(1.0f));
}

/* A square that is @size to each side of the middle */
static void put_square(float size, float z, UINT32 attr, unsigned header)
{
   put_command(1);
   put(0);                            /* the coordinates and the header are in ROM */
   put(header * 4 + 16);
   put(0x800000 + rom_length);
   put(1);
   put_point(-size, -size, z);
   put_point(-size, size, z);
   polygon_rom[rom_length++] = attr;
   put_point(0.0f, 0.0f, -1.0f);
   put_point(size, -size, z);
   put_point(size, size, z);
   polygon_rom[rom_length++] = 0;
}

static void end_list(void)
{
   put_command(0x0F);
}

static void draw(void)
{
   memset(picture, 0, sizeof(picture));
   model2_video_draw(video, picture[0], MODEL2_WIDTH);
}

static void set_header(unsigned number, unsigned h0, unsigned h1, unsigned h2, unsigned h3)
{
   texture_rom[16 + number * 4]     = (UINT16)h0;
   texture_rom[16 + number * 4 + 1] = (UINT16)h1;
   texture_rom[16 + number * 4 + 2] = (UINT16)h2;
   texture_rom[16 + number * 4 + 3] = (UINT16)h3;
}

static void set_texel(int sheet, unsigned x, unsigned y, UINT32 value)
{
   const unsigned shift = ((x & 2) ? 16 : 0) + ((y & 1) ? 0 : 8) + ((x & 1) ? 0 : 4);
   UINT32 *word;

   if (x >= 1024)
   {
      x  -= 1024;
      y  ^= 1024;
   }
   word   = &sheets[sheet][(y / 2) * 256 + x / 4];
   *word  = (*word & ~(15u << shift)) | (value << shift);
}

static void setup(void)
{
   model2_memory_t memory;
   int i, k;

   memory.buffer_ram       = list;
   memory.palette_ram      = palette;
   memory.colour_tables    = colour_tables;
   memory.luma_ram         = lumas;
   memory.sheets[0]        = sheets[0];
   memory.sheets[1]        = sheets[1];
   memory.gamma            = gamma_table;
   memory.polygon_rom      = polygon_rom;
   memory.texture_rom      = texture_rom;
   memory.polygon_rom_mask = 1023;
   memory.texture_rom_mask = 1023;

   /* Colour 0 is black, 1 white, 2 red: at any luma but 0 */
   palette[0x1001] = 0x7FFF;
   palette[0x1002] = 0x001F;
   for (k = 0; k < 3; k++)
      for (i = 0; i < 256; i++)
         colour_tables[k * 0x2000 + 0x1F00 + i] = (UINT16)(i ? 255 - 63 + i : 0);
   for (i = 0; i < 256; i++)
      gamma_table[i] = (UINT8)i;
   for (i = 0; i < 128; i++)
      lumas[i] = (UINT8)(i / 2);
   set_header(0, 0, 0, 0, 1 << 6);
   set_header(1, 0, 0, 0, 2 << 6);

   video = model2_video_new(&memory, MODEL2_INDEXED_LIGHTS);
   if (!video)
      exit(1);
   model2_video_set_hsync(video, (UINT16)-84);
   model2_video_set_vsync(video, (UINT16)-130);
}

/******************************************************************************
 3D
******************************************************************************/

static void test_order(void)
{
   const model2_vertex_t *vertices;
   bool changed;

   /* What is nearer is in front, whichever is drawn first */
   begin_list();
   put_square(10.0f, 50.0f, QUAD, 1);
   put_square(50.0f, 100.0f, QUAD, 0);
   end_list();
   model2_video_parse(video, 0);
   draw();
   CHECK(model2_video_num_polygons(video) == 2);
   CHECK(picture[192][248] == 0xFF0000FF);
   CHECK(picture[192][248 - 20] == 0xFF0000FF && picture[192][248 - 21] == WHITE);
   CHECK(picture[192 - 50][248 - 50] == WHITE && picture[192 + 49][248 + 49] == WHITE);
   CHECK(picture[192 - 51][248] == 0 && picture[192 + 50][248] == 0);
   CHECK(picture[192][248 - 51] == 0 && picture[192][248 + 50] == 0);

   /* The GPU gets them from back to front, once */
   CHECK(model2_video_build(video, &vertices, &changed) == 8 && changed);
   CHECK(vertices[0].w == 100.0f && vertices[4].w == 50.0f);
   CHECK(vertices[0].x == 198.0f * 100.0f && vertices[0].y == 142.0f * 100.0f);
   CHECK(vertices[0].clip[2] == 495.0f && vertices[0].clip[3] == 383.0f);
   CHECK(vertices[4].header23 == (2u << 22) && (vertices[4].luma_lod & 0xFF) == 255);
   CHECK(model2_video_build(video, &vertices, &changed) == 8 && !changed);

   /* Of two that are as near it is the later one */
   begin_list();
   put_square(10.0f, 50.0f, QUAD, 1);
   put_square(10.0f, 50.0f, QUAD, 0);
   end_list();
   model2_video_parse(video, 0);
   draw();
   CHECK(picture[192][248] == WHITE);

   /* A later window is in front of all, but only within its bounds: y goes up */
   begin_list();
   put_square(10.0f, 50.0f, QUAD, 1);
   put_window(240, 192, 495, 383);
   put_square(50.0f, 100.0f, QUAD, 0);
   end_list();
   model2_video_parse(video, 0);
   draw();
   CHECK(picture[185][250] == WHITE && picture[195][250] == 0xFF0000FF && picture[185][235] == 0xFF0000FF);
   CHECK(picture[185][290] == WHITE && picture[195][290] == 0);
}

static void test_culling(void)
{
   /* Sides that are not seen, polygons that are there for the next one, and those behind the eye */
   begin_list();
   put_square(10.0f, 50.0f, QUAD, 0);
   end_list();
   model2_video_parse(video, 0);
   CHECK(model2_video_num_polygons(video) == 1);

   begin_list();
   put_square(10.0f, 50.0f, QUAD & ~(UINT32)DOUBLE_SIDED, 0);
   put_square(10.0f, 50.0f, QUAD & ~(UINT32)0x300, 0);
   put_square(10.0f, -50.0f, QUAD, 0);
   put_square(-10.0f, 50.0f, QUAD, 0);
   end_list();
   model2_video_parse(video, 0);
   CHECK(model2_video_num_polygons(video) == 1);

   /* Nearer than the register allows: 1 / z is more than its value */
   begin_list();
   put_square(0.1f, 0.25f, QUAD, 0);
   put_square(0.1f, 0.5f, QUAD, 0);
   end_list();
   model2_video_set_z_clip(video, 2);
   model2_video_parse(video, 0);
   CHECK(model2_video_num_polygons(video) == 1);
   model2_video_set_z_clip(video, 0xFF);
   model2_video_parse(video, 0);
   CHECK(model2_video_num_polygons(video) == 2);
}

static void test_textures(void)
{
   unsigned x, y;

   /* Texels are 1 / 8 units of a coordinate. The largest level has all the same
    * brightness, and that with 2 by 2 texels another. This texture is not at a
    * multiple of its size, so the smallest begins at an odd line. */
   for (y = 0; y < 64; y++)
      for (x = 0; x < 64; x++)
         set_texel(0, x, 544 + y, 14);
   for (y = 1007; y < 1013; y++)
      for (x = 1984; x < 1986; x++)
         set_texel(1, x, y, 1);
   for (y = 1009; y < 1011; y++)
      for (x = 1984; x < 1986; x++)
         set_texel(1, x, y, 8);
   set_header(2, 0x4000 | 0xC0 | (1 << 3) | 1, 0, (544 / 32) << 6, 1 << 6);
   for (y = 0; y < 4; y++)
   {
      texture_rom[y * 2]     = (UINT16)(y == 1 || y == 2 ? 64 * 8 : 0);
      texture_rom[y * 2 + 1] = (UINT16)(y >= 2 ? 64 * 8 : 0);
   }

   begin_list();
   put_square(100.0f, 100.0f, QUAD, 2);
   end_list();
   for (y = 0; y < length; y++)       /* the factor for the LOD */
      if (list[y] == (0x16u << 23))
         list[y + 1] = bits(1e12f);
   model2_video_parse(video, 0);
   draw();
   CHECK((picture[192][248] & 0xFF) == 255 - 63 + (14 * 16 / 2 / 2) * 255 / 256);
   for (y = 0; y < length; y++)
      if (list[y] == (0x16u << 23))
         list[y + 1] = bits(1e-12f);
   model2_video_parse(video, 0);
   draw();
   CHECK((picture[192][248] & 0xFF) == 255 - 63 + (8 * 16 / 2 / 2) * 255 / 256);

   /* White is what can be looked through */
   for (y = 0; y < 64; y++)
      for (x = 0; x < 64; x++)
         set_texel(0, x, 544 + y, x < 32 ? 15 : 14);
   set_header(2, 0x6000 | (1 << 3) | 1, 0, (544 / 32) << 6, 1 << 6);
   for (y = 0; y < length; y++)
      if (list[y] == (0x16u << 23))
         list[y + 1] = bits(1e12f);
   model2_video_parse(video, 0);
   draw();
   CHECK((picture[192][200] == 0) != (picture[192][300] == 0));
}

static void test_state(void)
{
   static UINT32 before[MODEL2_HEIGHT][MODEL2_WIDTH];
   UINT8 *state = (UINT8 *)malloc(STATE_SIZE);
   UINT8 *again = (UINT8 *)malloc(STATE_SIZE);
   blockfile_t file;
   unsigned size;

   if (!state || !again)
      exit(1);
   begin_list();
   put_square(50.0f, 100.0f, QUAD, 0);
   put_square(10.0f, 50.0f, QUAD, 1);
   put_square(10.0f, 50.0f, QUAD & ~(UINT32)0x300, 1);     /* one that is not seen */
   end_list();
   model2_video_parse(video, 0);
   draw();
   memcpy(before, picture, sizeof(before));
   blockfile_open_write(&file, state, STATE_SIZE);
   model2_video_save_state(video, &file);
   CHECK(blockfile_finish(&file));
   size = (unsigned)file.offset;

   begin_list();
   end_list();
   model2_video_parse(video, 0);
   CHECK(model2_video_num_polygons(video) == 0);
   blockfile_open_read(&file, state, STATE_SIZE);
   model2_video_load_state(video, &file);
   CHECK(model2_video_num_polygons(video) == 2);
   draw();
   CHECK(!memcmp(before, picture, sizeof(before)));
   blockfile_open_write(&file, again, STATE_SIZE);
   model2_video_save_state(video, &file);
   CHECK(blockfile_finish(&file) && file.offset == size && !memcmp(state, again, size));
   free(state);
   free(again);
}

/* What a program of the geometry engine gives */
static void test_push(void)
{
   static const UINT32 words[] =
   {
      0xFF000003, 0, (495u << 12) | 383, (248u << 12) | 192, (248u << 12) | 192, (248u << 12) | 192, (248u << 12) | 192,
      0xFF000001, 0, 16
   };
   static const float corners[4][3] = { { -5000, -5000, 100 }, { -5000, 5000, 100 }, { 5000, -5000, 100 }, { 5000, 5000, 100 } };
   unsigned i, k;

   model2_video_begin(video);
   for (i = 0; i < sizeof(words) / sizeof(words[0]); i++)
      model2_video_push(video, words[i]);
   for (i = 0; i < 4; i++)
   {
      if (i == 2)
      {
         model2_video_push(video, QUAD);
         model2_video_push(video, 255u << 15);
         model2_video_push(video, 0);
      }
      for (k = 0; k < 3; k++)
         model2_video_push(video, bits(corners[i][k]) >> 8);
   }
   model2_video_push(video, 0xFF000000);
   model2_video_push(video, 0xFF00000F);
   CHECK(model2_video_num_polygons(video) == 1);
   draw();
   CHECK(picture[142][198] == WHITE && picture[241][297] == WHITE && picture[141][198] == 0);
}

/* Nothing that memory can have in it is a problem */
static void test_garbage(void)
{
   UINT32 seed = 1;
   int run, i;

   for (run = 0; run < 100; run++)
   {
      const model2_vertex_t *vertices;
      bool changed;

      for (i = 0; i < MODEL2_BUFFER_WORDS; i++)
      {
         seed    = seed * 1664525 + 1013904223;
         list[i] = (seed >> 28) < 6 ? ((seed >> 8) & 31) << 23 : (seed >> 28) < 12 ? bits((float)((int)(seed >> 8) & 1023) - 512.0f)
               : seed & 0xFFFFFF;
      }
      model2_video_parse(video, 0);
      model2_video_build(video, &vertices, &changed);
      draw();
   }
   model2_video_begin(video);
   for (i = 0; i < MODEL2_BUFFER_WORDS; i++)
      model2_video_push(video, list[i]);
   draw();
   model2_video_reset(video);
}

/******************************************************************************
 Tilemaps
******************************************************************************/

static UINT16 tile_ram[MODEL2_TILE_RAM_WORDS], char_ram[MODEL2_CHAR_RAM_WORDS];

static void test_tilemaps(void)
{
   static UINT32 colours[0x1000], behind[MODEL2_WIDTH], front[MODEL2_WIDTH];
   static model2_tilemap_t tilemap;
   int i;

   for (i = 0; i < 0x1000; i++)
      colours[i]     = 0xFF000000 | (UINT32)i;
   tilemap.tile_ram  = tile_ram;
   tilemap.char_ram  = char_ram;
   tilemap.palette   = colours;
   tilemap.tile_mask = 0x3FFF;

   /* Tile 0 has nothing in it, 1 to 4 are of that pen, and 5 has its first pixel only */
   for (i = 1; i < 5; i++)
   {
      int k;

      for (k = 0; k < 16; k++)
         char_ram[i * 16 + k] = (UINT16)(i * 0x1111);
   }
   for (i = 0; i < 16; i += 2)
      char_ram[5 * 16 + i]    = 0x5000;

   /* All of the first pair: 1 in front of the 3D at some places, and 2 where the mask has it */
   for (i = 0; i < 0x1000; i++)
   {
      tile_ram[i]          = (UINT16)((i & 63) == 1 ? 0x8001 : 5);
      tile_ram[0x1000 + i] = 2;
      tile_ram[0x2000 + i] = 3;
      tile_ram[0x3000 + i] = 4;
   }
   tile_ram[0x6000]        = 0x2000;  /* the third 8 pixels of the first line */
   tile_ram[0x6800]        = 0x0001;
   model2_tilemap_draw_line(&tilemap, 0, behind, front);
   CHECK(behind[0] == colours[5] && behind[1] == colours[3] && front[0] == 0);
   CHECK(front[8] == colours[1] && front[15] == colours[1] && behind[8] == colours[3]);
   CHECK(behind[16] == colours[2] && behind[23] == colours[2] && front[16] == 0 && behind[24] == colours[5]);
   CHECK(behind[121] == colours[4] && behind[119] == colours[3] && behind[129] == colours[3]);

   /* Scrolled to the right by three pixels, this line by one */
   tile_ram[0x5000]        = 3;
   model2_tilemap_draw_line(&tilemap, 1, behind, front);
   CHECK(front[10] == 0 && front[11] == colours[1] && front[18] == colours[1] && front[19] == 0);
   tile_ram[0x5000]        = 0x8000;
   tile_ram[0x4000 + 2]    = 1;
   model2_tilemap_draw_line(&tilemap, 2, behind, front);
   CHECK(front[8] == 0 && front[9] == colours[1] && front[16] == colours[1] && front[17] == 0);

   /* Off */
   tile_ram[0x5004]        = 0x8000;
   model2_tilemap_draw_line(&tilemap, 2, behind, front);
   CHECK(front[9] == 0);

   /* The screen split at pixel 100, with the first tilemap on the left */
   tile_ram[0x5004]        = 0x4000;
   tile_ram[0x5000]        = 0x200 | 100;
   model2_tilemap_draw_line(&tilemap, 3, behind, front);
   CHECK(behind[99] == colours[3] && behind[100] == colours[2] && behind[495] == colours[2]);
   tile_ram[0x5000]        = 100;
   model2_tilemap_draw_line(&tilemap, 3, behind, front);
   CHECK(behind[99] == colours[2] && behind[101] == colours[3] && front[108] == colours[1]);
}

static UINT32 next_random(UINT32 *number)
{
   *number = *number * 1664525 + 1013904223;
   return *number >> 8;
}

/* A line as Model2Tilemap.c says that the memory is, a pixel at a time */
static void draw_plain_line(const UINT32 *colours, unsigned y, UINT32 *behind, UINT32 *front)
{
   const UINT16 *ram = tile_ram;
   unsigned x, number;

   for (x = 0; x < MODEL2_WIDTH; x++)
   {
      behind[x]    = colours[0];
      front[x]     = 0;
      for (number = 4; number--; )
      {
         const UINT16 scroll_y = ram[0x5004 + number];
         const unsigned mode   = ram[0x5004 + (number & 2)] >> 13 & 3;
         unsigned scroll_x     = ram[0x5000 + number];
         unsigned map          = number;
         unsigned column, row, tile, pixel, colour;

         if ((scroll_y & 0x8000) || (mode && (number & 1)))
            continue;
         if (scroll_x & 0x8000)
            scroll_x           = ram[0x4000 + number * 0x200 + y];
         row                   = (y + scroll_y) & 511;
         column                = (x - scroll_x) & 511;
         if (!mode)
         {
            if ((ram[0x6000 + (number & 2) * 0x400 + y * 4 + x / 128] >> (15 - x / 8 % 16) & 1) != (number & 1))
               continue;
         }
         else if (mode == 1)
            map               ^= ((0u - scroll_y) & 0x200 ? 0 : 1) ^ (y >= ((0u - scroll_y) & 511));
         else
            map               ^= (scroll_x & 0x200 ? 0 : 1) ^ (x >= (scroll_x & 511));
         tile                  = ram[map * 0x1000 + row / 8 * 64 + column / 8];
         pixel                 = char_ram[((tile & 0x3FFF) * 16 + row % 8 * 2 + column % 8 / 4) & (MODEL2_CHAR_RAM_WORDS - 1)]
            >> (12 - column % 4 * 4) & 15;
         colour                = colours[(tile >> 7 & 0xFF) * 16 + pixel];
         if (number >= 2 && (!(tile & 0x8000) || !mode))
            behind[x]          = colour;
         if (pixel && (tile & 0x8000))
            front[x]           = colour;
         else if (pixel && number < 2)
            behind[x]          = colour;
      }
   }
}

/* Lines that are said to be the same have to be, with writes to anything in between */
static void test_same_lines(void)
{
   static UINT32 colours[0x1000], shown[2][MODEL2_TILEMAP_LINES][MODEL2_WIDTH], all[2][MODEL2_WIDTH];
   static model2_tilemap_t tilemap, fresh;
   UINT32 number  = 1;
   unsigned wrong = 0, same = 0, frame, y, i, k;

   memset(tile_ram, 0, sizeof(tile_ram));
   for (i = 0; i < 0x4000; i++)
      tile_ram[i] = (UINT16)next_random(&number);
   for (i = 0; i < 0x1000; i++)
      tile_ram[0x6000 + i] = (UINT16)(next_random(&number) & next_random(&number));
   for (i = 0; i < MODEL2_CHAR_RAM_WORDS; i++)
      char_ram[i] = (UINT16)next_random(&number);
   for (i = 0; i < 0x1000; i++)
      colours[i]  = 0xFF000000 | next_random(&number);
   tilemap.tile_ram  = tile_ram;
   tilemap.char_ram  = char_ram;
   tilemap.palette   = colours;
   tilemap.tile_mask = 0x3FFF;
   tilemap.now       = 0xFFFFFFFFu - 5000;   /* it starts again on the way */
   /* The one is drawn as this CPU can, and the other one in plain C */
   model2_tilemap_set_cpu(&fresh, 0);
   for (frame = 0; frame < 300; frame++)
      for (y = 0; y < MODEL2_TILEMAP_LINES; y++)
      {
         if (frame == 150 && !y)
         {
            /* From here on it is more as games have it: mostly empty tiles, and lines that have one of two */
            for (i = 0; i < 0x4000; i++)
               if ((i >> 6) % 5)
                  tile_ram[i] = (UINT16)(5 | (i >> 6 & 3) << 9 | (next_random(&number) % 200 ? 0 : 0x80));
            for (i = 0; i < 16; i++)
               char_ram[5 * 16 + i] = 0;
            for (i = 0; i < 0x1000; i += 4)
            {
               const UINT16 mask = next_random(&number) & 1 ? 0xFFFF : 0;

               for (k = 0; k < 4; k++)
                  tile_ram[0x6000 + i + k] = next_random(&number) % 40 ? mask : (UINT16)(mask ^ 4);
            }
            for (i = 0; i < 8; i++)
               tile_ram[0x5000 + i] = 0;
            for (i = 0; i < 0x4000; i++)
               if ((i >> 6) % 5 && next_random(&number) % 100 == 0)
                  tile_ram[i]       = (UINT16)next_random(&number);
            model2_tilemap_forget(&tilemap);
         }
         if (frame >= 150 && next_random(&number) % 60 == 0)
         {
            i                       = next_random(&number) & 7;
            tile_ram[0x5000 + i]    = (UINT16)(next_random(&number) & (i < 4 ? 0x83FF : 0x01FF));
            if (next_random(&number) % 32 == 0)
               tile_ram[0x5000 + (i | 4)] = (UINT16)(next_random(&number) & 0xE1FF);
            /* An empty row that is not quite, somewhere */
            i                       = next_random(&number) & 0x3FFF;
            if ((i >> 6) % 5)
            {
               tile_ram[i]          = (UINT16)(tile_ram[i] == 5 || next_random(&number) % 3 ? 5 | (i >> 6 & 3) << 9 : next_random(&number));
               model2_tilemap_wrote_tile(&tilemap, i);
            }
         }
         if (next_random(&number) % 200 == 0)
         {
            /* mostly to something that the line before has, which was only just drawn */
            const UINT32 value = next_random(&number);
            const unsigned row = tilemap.lines[y ? y - 1 : 0].rows[value & 1] * 64;
            const bool nearby  = (value & 6) != 0;
            const UINT32 tile  = tile_ram[row + (next_random(&number) & 63)];

            switch (next_random(&number) % 8)
            {
               case 0:
               case 1:
                  i           = nearby ? row + (next_random(&number) & 63) : next_random(&number) & 0x3FFF;
                  tile_ram[i] = (UINT16)value;
                  model2_tilemap_wrote_tile(&tilemap, i);
                  break;
               case 2:              /* the registers, which nothing is told of */
                  if (next_random(&number) % 8 == 0)
                     tile_ram[0x5000 + (value & 7)] = (UINT16)(next_random(&number) & ((value & 4) ? 0xE1FF : 0x83FF));
                  else if (value & 1)              /* only the background, or not */
                     for (i = 0; i < 4; i++)
                        tile_ram[0x5004 + i]       = (UINT16)((value & 0x10) << 11);
                  break;
               case 3:              /* line scrolling and masks */
                  tile_ram[0x4000 + (value & 0x7FF)] = (UINT16)next_random(&number);
                  tile_ram[0x6000 + (value & 0xFFF)] = (UINT16)next_random(&number);
                  break;
               case 4:
               case 5:
                  i           = nearby ? (tile & 0x3FFF) * 16 + (next_random(&number) & 15)
                     : next_random(&number) & (MODEL2_CHAR_RAM_WORDS - 1);
                  /* The empty one stays that, but for a while now and then */
                  if (frame < 150 || i / 16 != 5 || value % 100 == 0)
                     char_ram[i] = (UINT16)value;
                  else
                     for (k = 0; k < 16; k++)
                        char_ram[5 * 16 + k] = 0;
                  model2_tilemap_wrote_pattern(&tilemap, i);
                  break;
               default:
                  i           = (value & 0x18) == 0 ? 0 : nearby ? (tile >> 7 & 0xFF) * 16 + (next_random(&number) & 15)
                     : next_random(&number) & 0xFFF;
                  colours[i]  = 0xFF000000 | value;
                  model2_tilemap_wrote_colour(&tilemap, i);
                  break;
            }
         }
         if (!model2_tilemap_draw_line(&tilemap, y, shown[0][y], shown[1][y]))
            same++;
         fresh.tile_ram  = tile_ram;
         fresh.char_ram  = char_ram;
         fresh.palette   = colours;
         fresh.tile_mask = 0x3FFF;
         model2_tilemap_forget(&fresh);
         model2_tilemap_draw_line(&fresh, y, all[0], all[1]);
         if (memcmp(shown[0][y], all[0], sizeof(all[0])) || memcmp(shown[1][y], all[1], sizeof(all[1])))
            wrong++;
         if ((y + frame) % 8 == 0)
         {
            draw_plain_line(colours, y, all[0], all[1]);
            if (memcmp(shown[0][y], all[0], sizeof(all[0])) || memcmp(shown[1][y], all[1], sizeof(all[1])))
               wrong++;
         }
      }
   CHECK(!wrong);
   CHECK(same > 5000);
   if (wrong || same <= 5000)
      printf("model2_video_test: %u lines wrong, %u the same\n", wrong, same);
   memset(tile_ram, 0, sizeof(tile_ram));
   memset(char_ram, 0, sizeof(char_ram));
}

/* Without any relation between one and the next few */
static UINT32 shuffled(UINT32 *number)
{
   *number ^= *number << 13;
   *number ^= *number >> 17;
   *number ^= *number << 5;
   return *number * 0x9E3779B1u >> 8;
}

/* A tilemap whose row is empty may be scrolled with no effect, but not if a tile that is not on the screen
 * has something, or gets it */
static void test_empty_rows(void)
{
   static UINT32 colours[0x1000], shown[2][MODEL2_WIDTH], all[2][MODEL2_WIDTH];
   static model2_tilemap_t tilemap;
   UINT32 number  = 3;
   unsigned wrong = 0, same = 0, round, i;

   memset(tile_ram, 0, sizeof(tile_ram));
   memset(char_ram, 0, sizeof(char_ram));
   for (i = 0; i < 0x1000; i++)
      colours[i]  = 0xFF000000 | shuffled(&number);
   for (i = 16; i < 32; i++)
      char_ram[i] = (UINT16)(shuffled(&number) | 1);
   tilemap.tile_ram  = tile_ram;
   tilemap.char_ram  = char_ram;
   tilemap.palette   = colours;
   tilemap.tile_mask = 0x3FFF;
   for (round = 0; round < 20000; round++)
   {
      const unsigned which = shuffled(&number) & 3;
      const unsigned odd   = which * 0x1000 + (shuffled(&number) & 63);
      const UINT16 tile    = (UINT16)((shuffled(&number) & 63) << 9);
      const unsigned line  = 1 + (shuffled(&number) & 1);      /* in the same row of tiles */
      unsigned pattern;                                           /* that of the odd one */
      UINT16 before;

      for (i = 0; i < 64; i++)
         tile_ram[which * 0x1000 + i] = tile;
      switch (shuffled(&number) & 3)
      {
         case 2:
            tile_ram[odd]  |= 0x100;                               /* another empty one, of another group, */
            break;
         case 0:
            tile_ram[odd]  |= 1;                                   /* one with pixels, */
            break;
         case 1:
            tile_ram[odd]  ^= 0x80 << (shuffled(&number) & 7);  /* or with other colours */
            break;
         default:
            break;
      }
      pattern = ((tile_ram[odd] & 0x3FFFu) * 16 + line * 2) & (MODEL2_CHAR_RAM_WORDS - 1);
      before  = char_ram[pattern];
      for (i = 0; i < 4; i++)
      {
         tile_ram[0x5000 + i]       = (UINT16)(shuffled(&number) & 0x81FF);
         tile_ram[0x5004 + i]       = i == which ? 0 : 0x8000;
         tile_ram[0x4000 + i * 0x200 + line] = (UINT16)(shuffled(&number) & 0x1FF);
         tile_ram[0x6000 + line * 4 + i] = tile_ram[0x6800 + line * 4 + i] = which & 1 ? 0xFFFF : 0;
      }
      if (shuffled(&number) % 8 == 0)                           /* or not all of the line */
         tile_ram[(which & 2 ? 0x6800 : 0x6000) + line * 4 + (shuffled(&number) & 3)] ^= (UINT16)(1 << (shuffled(&number) & 15));
      model2_tilemap_forget(&tilemap);
      model2_tilemap_draw_line(&tilemap, line, shown[0], shown[1]);
      switch (shuffled(&number) % 6)
      {
         case 0:
            tile_ram[odd]            = (UINT16)(tile | 1);
            model2_tilemap_wrote_tile(&tilemap, odd);
            break;
         case 1:
            char_ram[pattern]        = 0x1234;                     /* it gets something */
            model2_tilemap_wrote_pattern(&tilemap, pattern);
            break;
         case 5:
            char_ram[pattern]        = 0x1234;
            model2_tilemap_wrote_pattern(&tilemap, pattern);
            tile_ram[0x5000 + which] = (UINT16)(shuffled(&number) & 0x81FF);
            break;
         case 2:
            tile_ram[0x4000 + which * 0x200 + line] = (UINT16)(shuffled(&number) & 0x1FF);
            break;
         default:
            tile_ram[0x5000 + which] = (UINT16)(shuffled(&number) & 0x81FF);
            break;
      }
      same += !model2_tilemap_draw_line(&tilemap, line, shown[0], shown[1]);
      draw_plain_line(colours, line, all[0], all[1]);
      wrong += memcmp(shown, all, sizeof(all)) != 0;
      char_ram[pattern] = before;
   }
   CHECK(!wrong && same > 3000);
   if (wrong || same <= 3000)
      printf("model2_video_test: %u of the empty lines wrong, %u the same\n", wrong, same);
   memset(tile_ram, 0, sizeof(tile_ram));
   memset(char_ram, 0, sizeof(char_ram));
}

static model2_point_t pieces[1024][3];
static unsigned num_pieces;

static void put_piece(void *object, const model2_point_t *a, const model2_point_t *b, const model2_point_t *c)
{
   (void)object;
   if (num_pieces == 1024)
   {
      CHECK(0);
      return;
   }
   pieces[num_pieces][0]   = *a;
   pieces[num_pieces][1]   = *b;
   pieces[num_pieces++][2] = *c;
}

/* Twice the area of a triangle */
static double area_of(const model2_point_t *a, const model2_point_t *b, const model2_point_t *c)
{
   return (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
}

/* The markings on a road: a texture that is wider at one end */
static void test_quads(void)
{
   static const float view[4]       = { 0.0f, 0.0f, 495.0f, 383.0f };
   static const float flat[4][5]    =
   {
      { 100.0f, 100.0f, 1.0f, 0.0f, 0.0f }, { 300.0f, 100.0f, 1.0f, 64.0f, 0.0f },
      { 300.0f, 300.0f, 1.0f, 64.0f, 64.0f }, { 100.0f, 300.0f, 1.0f, 0.0f, 64.0f }
   };
   static const float bent[4][5]    =
   {
      { 200.0f, 100.0f, 1.0f, 0.0f, 0.0f }, { 240.0f, 100.0f, 1.0f, 64.0f, 0.0f },
      { 420.0f, 300.0f, 1.0f, 64.0f, 64.0f }, { 20.0f, 300.0f, 1.0f, 0.0f, 64.0f }
   };
   static model2_edge_t edges[MODEL2_EDGES];
   const float *all[4];
   model2_quad_t quad;
   model2_point_t corners[4];
   double values[3];
   double area  = 0.0;
   double worst = 0.0;
   unsigned i;
   int j, k, y;

   for (i = 0; i < 4; i++)
      all[i]    = flat[i];
   CHECK(!model2_quad_init(&quad, all, view));
   for (i = 0; i < 4; i++)
      all[i]    = bent[i];
   CHECK(model2_quad_init(&quad, all, view));
   /* Its middle is straight, and its edges are as those of triangles */
   for (y = 101; y < 300; y += 11)
   {
      model2_quad_at(&quad, 220.0, y, values);
      CHECK(fabs(values[0] - 1.0) < 1e-9 && fabs(values[1] - 32.0) < 1e-9);
      model2_quad_at(&quad, 200.0 - (y - 100) * 0.9, y, values);
      CHECK(fabs(values[1]) < 1e-6 && fabs(values[2] - (y - 100) * 0.32) < 1e-6);
   }

   for (i = 0; i < 4; i++)
   {
      corners[i].x = bent[i][0];
      corners[i].y = bent[i][1];
      corners[i].w = 1.0;
      corners[i].u = bent[i][3];
      corners[i].v = bent[i][4];
   }
   for (k = 0; k < 2; k++)
   {
      model2_point_t half[3];

      half[0]    = corners[0];
      half[1]    = corners[1 + k];
      half[2]    = corners[2 + k];
      num_pieces = 0;
      model2_quad_divide(&quad, half, k ? 1 : 4, edges, 1024, put_piece, NULL);
      CHECK(num_pieces > 1 && num_pieces < 400);
      for (i = 0; i < num_pieces; i++)
      {
         const model2_point_t *p = pieces[i];

         /* All of them the same way round: there are no gaps if they are as large as the quad */
         CHECK(area_of(&p[0], &p[1], &p[2]) > 0.0);
         area += area_of(&p[0], &p[1], &p[2]);
         model2_quad_at(&quad, (p[0].x + p[1].x + p[2].x) / 3.0, (p[0].y + p[1].y + p[2].y) / 3.0, values);
         for (j = 0; j < 2; j++)
         {
            const double off = fabs(values[1 + j] - (j ? p[0].v + p[1].v + p[2].v : p[0].u + p[1].u + p[2].u) / 3.0);

            if (off > worst)
               worst = off;
         }
      }
      /* Little room */
      num_pieces = 0;
      model2_quad_divide(&quad, half, k ? 1 : 4, edges, 5, put_piece, NULL);
      CHECK(num_pieces > 1 && num_pieces <= 5);
   }
   CHECK(fabs(area - 2.0 * 200.0 * (40.0 + 400.0) / 2.0) < 1e-6);
   CHECK(worst < 0.5);
}

int main(void)
{
   setup();
   test_order();
   test_culling();
   test_textures();
   test_state();
   test_push();
   test_garbage();
   model2_video_set_quads(video, true);
   test_garbage();
   test_quads();
   test_tilemaps();
   test_same_lines();
   test_empty_rows();
   model2_video_free(video);
   printf("model2_video_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
