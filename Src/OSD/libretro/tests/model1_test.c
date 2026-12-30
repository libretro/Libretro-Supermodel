/*
 * Tests of the Sega Model 1: the machine with a program of a few instructions, its geometry
 * and its communication board. Run by hand: make check
 *
 * This includes Model1.c for what is inside of it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

#include "Model1/Model1.c"

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static int failures;
static UINT32 polygon_rom[MODEL1_ROM_WORDS];
static UINT16 lists[2][MODEL1_LIST_WORDS];
static UINT16 palette[0x2000], tables[0x6000];
static unsigned length;
static UINT32 colours[MODEL1_COLOURS];
static UINT32 picture[MODEL1_WIDTH * MODEL1_HEIGHT];
static UINT8 state[8 << 20];
static config_t config;

struct CoreOptions g_options;

/* Nothing is drawn with a GPU, and there is no music */
void video_end_frame(void) { }
void render2d_pre_render_frame(render2d_t *r) { (void)r; }
void render2d_render_frame_bottom(render2d_t *r) { (void)r; }
void render2d_render_frame_top(render2d_t *r) { (void)r; }
void super_aa_draw(super_aa_t *aa) { (void)aa; }
void model2_render_begin(void *object) { (void)object; }
void model2_render_draw(void *object) { (void)object; }
void model2_render_attach(void *object, const model2_polygons_t *polygons, model2_tables_t *t) { (void)object; (void)polygons; (void)t; }
int filestream_close(RFILE *stream) { (void)stream; return 0; }
int64_t filestream_read_file_or_map(const char *path, void **data, int64_t *size, unsigned hints, RFILE **mapped)
{
   (void)hints;
   (void)path;
   (void)data;
   (void)size;
   (void)mapped;
   return 0;
}

/******************************************************************************
 The ROMs of the machine, made below
******************************************************************************/

static UINT8 boot[BOOT_SIZE];
static UINT32 copro_program[COPRO_PROGRAM / 4];
static UINT32 copro_tables[COPRO_TABLES / 4];

size_t rom_set_region_size(const rom_set_t *set, const char *region)
{
   (void)set;
   return !strcmp(region, "rom_boot") ? sizeof(boot) : 0;
}

bool rom_set_load_region(rom_set_t *set, const char *region, void *dest, size_t capacity, size_t word, bool needed)
{
   const void *from = !strcmp(region, "rom_boot") ? (const void*)boot : !strcmp(region, "tgp_program") ? (const void*)copro_program
      : !strcmp(region, "copro_tables") ? (const void*)copro_tables : NULL;

   (void)set;
   (void)word;
   (void)needed;
   if (from)
      memcpy(dest, from, capacity);
   return true;
}

/******************************************************************************
 Geometry
******************************************************************************/

static UINT32 bits(float number)
{
   UINT32 word;

   memcpy(&word, &number, sizeof(word));
   return word;
}

static void put(UINT32 word)
{
   lists[0][length++] = (UINT16)word;
   lists[0][length++] = (UINT16)(word >> 16);
}

static void put_viewport(int left, int bottom, int right, int top)
{
   put(3);
   put(0);
   put(248);
   put(191 + 39);
   put((UINT32)left);
   put((UINT32)bottom + 39);
   put((UINT32)right);
   put((UINT32)top + 39);
}

/* The eye at the middle of the screen, where something 100 units away has 4 pixels to a unit */
static void begin_list(void)
{
   static const float matrix[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
   int i;

   length = 0;
   memset(lists, 0, sizeof(lists));
   put(9);
   put(bits(100.0f));
   put(bits(100.0f));
   put(0xC);
   put(0);
   put(0);
   put(0xA);
   put(0);
   put(0);
   put(bits(1.0f));
   put(0xB);
   for (i = 0; i < 12; i++)
      put(bits(matrix[i]));
   put(7);
   put(0);
   put(6);                            /* material 0: half of its light is from the front */
   put(0);
   put(1);
   put(0x007F80);
   put(4);                            /* colour words 0 to 7 */
   put(0x40000);
   put(7);
   for (i = 0; i < 8; i++)
      put((UINT32)i);
}

/* An object of a square, @size to each side of the middle of the view */
static unsigned rom_length = 16;
static void put_square(UINT32 command, float size, float z, UINT32 flags, unsigned colour, float normal)
{
   const float corners[4][2] = { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
   int i;

   put(command);
   put(0x40000 + colour);
   put(rom_length);
   put(1);
   for (i = 0; i < 4; i++)
   {
      if (i == 2)
      {
         polygon_rom[rom_length++] = 1 | flags;
         polygon_rom[rom_length++] = 0;
         polygon_rom[rom_length++] = 0;
         polygon_rom[rom_length++] = bits(normal);
      }
      polygon_rom[rom_length++] = bits(corners[i][0] * size);
      polygon_rom[rom_length++] = bits(corners[i][1] * size);
      polygon_rom[rom_length++] = bits(z);
   }
   polygon_rom[rom_length++] = 0;
}

#define LINK      0x200               /* it is drawn */
#define FARTHEST  0x800               /* and sorted by the farthest corner */
#define PIXEL(x, y) picture[(y) * MODEL1_WIDTH + (x)]

static model1_geometry_t *geometry;

static void draw(void)
{
   put(0xF);
   memset(picture, 0, sizeof(picture));
   model1_geometry_write(geometry, 0, 0, 0xFFFF);
   model1_geometry_write(geometry, 1, 0x1F, 0xFFFF);
   model1_geometry_run(geometry, 0);
   model1_geometry_draw(geometry, MODEL1_BELOW, picture, MODEL1_WIDTH);
}

/* What the colour @i of the palette is at 64 levels of brightness */
static UINT32 colour_of(unsigned i, unsigned luma)
{
   const UINT32 red = (i * 4 * luma / 63) & 31;

   return colours[red];
}

static void test_geometry(void)
{
   static UINT32 before[MODEL1_WIDTH * MODEL1_HEIGHT];
   const model2_vertex_t *vertices;
   model1_memory_t memory;
   blockfile_t file;
   unsigned i, k, count;
   int first, last;
   bool changed;

   for (i = 0; i < 8; i++)
      palette[0x1000 + i] = (UINT16)(0x8000 | (i * 4));
   for (i = 0; i < 32; i++)
      for (k = 0; k < 64; k++)
         tables[(i << 8) | k] = (UINT16)((i * k / 63) << 3);
   memory.lists[0]      = lists[0];
   memory.lists[1]      = lists[1];
   memory.palette_ram   = palette;
   memory.colour_tables = tables;
   memory.polygon_rom   = polygon_rom;
   geometry             = model1_geometry_new(&memory);
   CHECK(geometry != NULL);
   model1_geometry_colours(colours);
   CHECK(colours[0] == 0xFF000000 && colours[0x7FFF] == 0xFFFFFFFF && colours[31 << 5] == 0xFF00FF00 && colours[0x801F] == 0xFF00007F);
   CHECK(model1_geometry_read(geometry, 0) == 0x30);

   /* Nothing without a viewport, and nothing without a normal towards the viewer */
   begin_list();
   put_viewport(0, 0, 495, 383);
   put_square(1, 10, 100, LINK | FARTHEST, 7, -1);
   draw();
   CHECK(!model1_geometry_num_polygons(geometry, MODEL1_BELOW));

   /* 40 pixels to each side. Its light is 127 of the material and 128 for being seen from the front. */
   begin_list();
   put_viewport(0, 0, 495, 383);
   put_square(1, 10, 100, LINK | FARTHEST, 7, 1);
   draw();
   CHECK(model1_geometry_num_polygons(geometry, MODEL1_BELOW) == 1);
   for (i = 0, count = 0; i < ARRAY_SIZE(picture); i++)
      count += picture[i] != 0;
   CHECK(count == 81 * 80);             /* the last row is only there for the other way around */
   CHECK(PIXEL(248, 191) == colour_of(7, 63) && PIXEL(208, 152) == colour_of(7, 63) && !PIXEL(207, 191) && PIXEL(288, 231) && !PIXEL(289, 191));
   count = model1_geometry_build(geometry, &vertices, &changed);
   CHECK(count == 8 && changed);
   CHECK(vertices[4].w == 1.0f && vertices[4].x == 208.0f && vertices[4].y == 151.0f + 1.0f && vertices[4].clip[2] == 495.0f);
   CHECK(vertices[0].x < 208.0f && vertices[0].x >= 207.0f);
   CHECK(model1_geometry_build(geometry, &vertices, &changed) == 8 && !changed);

   /* The nearer one is drawn last, whatever comes first. With the same depth it is the second. */
   begin_list();
   put_viewport(0, 0, 495, 383);
   put_square(1, 5, 50, LINK | FARTHEST, 6, 1);
   put_square(1, 20, 200, LINK | FARTHEST, 7, 1);
   put_square(1, 2, 50, LINK | FARTHEST, 5, 1);
   draw();
   CHECK(PIXEL(248, 191) == colour_of(5, 63) && PIXEL(220, 191) == colour_of(6, 63) && PIXEL(209, 160) == colour_of(6, 63));

   /* Of a viewport nothing gets out, not even with a corner behind the eye */
   begin_list();
   put_viewport(100, 100, 199, 149);
   put_square(1, 1000, 100, LINK | FARTHEST, 7, 1);
   draw();
   for (i = 0, count = 0; i < ARRAY_SIZE(picture); i++)
      count += picture[i] != 0;
   CHECK(count == 100 * 50 && PIXEL(100, 383 - 149) && PIXEL(199, 383 - 100) && !PIXEL(200, 383 - 100));
   model1_geometry_set_extension(geometry, 10);
   begin_list();
   put_viewport(0, 0, 495, 383);
   put_square(1, 1000, 100, LINK | FARTHEST, 7, 1);
   draw();
   model1_geometry_build(geometry, &vertices, &changed);
   CHECK(vertices[4].clip[0] == -10.0f && vertices[4].clip[2] == 505.0f && vertices[4].x > 505.0f && vertices[6].x < -9.0f);
   model1_geometry_set_extension(geometry, 0);

   /* Every other pixel, and in front of the tilemaps only where they are dark */
   begin_list();
   put_viewport(0, 0, 495, 383);
   put_square(1, 10, 100, LINK | FARTHEST | 0x2000, 7, 1);
   put_square(0x41, 10, 100, LINK | FARTHEST, 7, 1);
   draw();
   CHECK(!!PIXEL(248, 190) == !((248 ^ 190) & 1) && !!PIXEL(249, 190) == !((249 ^ 190) & 1));
   CHECK(model1_geometry_num_polygons(geometry, MODEL1_ABOVE) == 1);
   for (i = 0; i < ARRAY_SIZE(picture); i++)
      picture[i] = (i & 1) ? 0xFF080808 : 0xFF000009;
   memcpy(before, picture, sizeof(before));
   model1_geometry_make_holes(geometry, picture, MODEL1_WIDTH, &first, &last);
   CHECK(first <= 152 && last >= 231);
   for (i = 0, count = 0, k = 0; i < ARRAY_SIZE(picture); i++)
   {
      count += !picture[i];
      k     += picture[i] && picture[i] != before[i];
   }
   CHECK(count == 40 * 80 && !k);
   memcpy(picture, before, sizeof(before));
   model1_geometry_draw(geometry, MODEL1_ABOVE, picture, MODEL1_WIDTH);
   CHECK(PIXEL(249, 191) == colour_of(7, 63) && PIXEL(248, 191) == 0xFF000009);

   /* The state has all that a list goes on with */
   blockfile_open_write(&file, state, sizeof(state));
   model1_geometry_save_state(geometry, &file);
   CHECK(blockfile_finish(&file));
   i = (unsigned)file.offset;
   model1_geometry_reset(geometry);
   CHECK(!model1_geometry_num_polygons(geometry, MODEL1_ABOVE));
   blockfile_open_read(&file, state, i);
   model1_geometry_load_state(geometry, &file);
   CHECK(model1_geometry_read(geometry, 1) == 0x1F);
   model1_geometry_show(geometry, 0);
   CHECK(model1_geometry_num_polygons(geometry, MODEL1_ABOVE) == 1 && model1_geometry_num_polygons(geometry, MODEL1_BELOW) == 1);

   /* A list of noise ends */
   for (i = 0; i < 200; i++)
   {
      UINT32 seed = i * 2654435761u + 1;

      for (k = 0; k < MODEL1_LIST_WORDS; k++)
      {
         seed        = seed * 1664525 + 1013904223;
         lists[0][k] = (UINT16)((k & 1) ? (seed >> 28 ? 0 : seed >> 12) : (seed >> 30 ? seed >> 25 & 15 : seed >> 14));
      }
      model1_geometry_run(geometry, i);
      model1_geometry_draw(geometry, MODEL1_BELOW, picture, MODEL1_WIDTH);
      model1_geometry_vblank(geometry, i);
      model1_geometry_vblank(geometry, i);
      model1_geometry_build(geometry, &vertices, &changed);
   }
   model1_geometry_free(geometry);
}

/******************************************************************************
 The machine
******************************************************************************/

static unsigned at;

static void code(unsigned count, UINT32 a, UINT32 b, UINT32 c, UINT32 d)
{
   const UINT32 words[4] = { a, b, c, d };
   unsigned i;

   for (i = 0; i < count; i++)
      boot[at++] = (UINT8)words[i];
}

static void code32(UINT32 word)
{
   code(4, word & 0xFF, (word >> 8) & 0xFF, (word >> 16) & 0xFF, word >> 24);
}

#define MOV_W 0x2D
#define IN_W  0x24                    /* from the IO space. It waits for a FIFO, where MOV would go on with a 0. */

/* MOV.W #data, address, the same with MOV.H, and one of the above from an address to another */
static void store(UINT32 address, UINT32 data)
{
   code(3, MOV_W, 0x80, 0xF4, 0);
   code32(data);
   code(1, 0xF3, 0, 0, 0);
   code32(address);
}

static void store16(UINT32 address, UINT32 data)
{
   code(3, 0x1B, 0x80, 0xF4, 0);
   code(3, data & 0xFF, data >> 8, 0xF3, 0);
   code32(address);
}

static void read_to(UINT32 opcode, UINT32 to, UINT32 from)
{
   code(3, opcode, 0x80, 0xF3, 0);
   code32(from);
   code(1, 0xF3, 0, 0, 0);
   code32(to);
}

#define TGP_LOAD(reg, value)      (0x40000000u | ((UINT32)(reg) << 24) | ((value) & 0xFFFFFF))
#define LOOP                      0x6A    /* BR to itself, with a 0 after it */

static const UINT32 *word_at(const model1_t *m, unsigned index)
{
   return (const UINT32*)(const void*)&m->ram[index * 2];
}

static model1_t *start(void)
{
   game_t game;
   model1_t *m;

   memset(&game, 0, sizeof(game));
   strcpy(game.name, "test");
   strcpy(game.stepping, "1");
   game.netboard_present = true;
   CHECK(model1_is_for(&game));
   m = model1_create(&config);
   CHECK(m && model1_load(m, &game, NULL));
   model1_reset(m);
   return m;
}

static void test_machine(void)
{
   static INT16 audio[2 * 1024];
   static UINT8 second[8 << 20];
   blockfile_t file;
   model1_t *m;
   unsigned rate, part, i, size;

   memset(boot, 0xCD, sizeof(boot));  /* NOP */
   at = 0x7FFF0;                      /* where it starts: a branch to the code */
   code(3, 0x7A, (0x78000 - 0x7FFF0) & 0xFF, ((0x78000 - 0x7FFF0) >> 8) & 0xFF, 0);
   at = 0x78000;
   store(0x500000, 0x12345678);
   read_to(MOV_W, 0x500004, 0x500000);
   store16(0xD00000, 0x8010);         /* the RAM of the coprocessor, with an address that counts */
   store(0xD20000, 0xCAFEBABE);
   store(0xD20000, 0x00C0FFEE);
   for (i = 0; i < 40; i++)           /* more than the FIFO has room for */
      store(0xD80000, 100 + i);
   for (i = 0; i < 40; i++)
      read_to(IN_W, 0x500100 + 4 * i, 0xD80000);
   store(0xE00008, 0x00000002);       /* a timer */
   read_to(MOV_W, 0x500008, 0xE0000C);
   code(2, LOOP, 0, 0, 0);

   memset(copro_program, 0, sizeof(copro_program));
   m = start();
   model1_run_frame(m, true, audio, 735);
   CHECK(*word_at(m, 0) == 0x12345678 && *word_at(m, 1) == 0x12345678);
   CHECK(m->copro_ram[0x10] == 0xCAFEBABE && m->copro_ram[0x11] == 0x00C0FFEE && m->state.copro_address == 0x8012);
   CHECK(m->state.time[MODEL1_MAIN] >= (INT64)LINES * LINE_TIME);
   /* The program of the coprocessor does nothing. This takes its part.
    * The V60 waits with one word more than there is room for. */
   CHECK(m->state.halted[MODEL1_MAIN] && m->state.fifos[TO_COPRO].count == MODEL1_FIFO_WORDS + 1 && !m->state.halted[MODEL1_COPRO]);
   for (i = 0; i < 40; i++)
   {
      UINT32 word;

      CHECK(!v60_has_crashed());
      word = copro_read_data(m, 0x100);
      CHECK(word == 100 + i && !m->copro.stalled);
      copro_write_data(m, 0x400, word * 2);
      if (i % 8 == 7 || m->state.fifos[TO_COPRO].count == 0)
         run_line(m);
   }
   CHECK(!m->state.halted[MODEL1_MAIN]);
   copro_read_data(m, 0x100);         /* there is nothing: it has to try again */
   CHECK(m->copro.stalled && m->state.halted[MODEL1_COPRO]);
   m->copro.stalled = false;
   for (i = 0; i < 4; i++)
      run_line(m);
   for (i = 0; i < 40; i++)
      CHECK(*word_at(m, 0x40 + i) == 2 * (100 + i));
   CHECK(m->state.timer_period[0] == 2 && (*word_at(m, 2) & 0xFFFF) <= 2);

   /* Interrupts are requested as long as the mask lets them */
   write16(m, 0xE00002, 0xFE);
   CHECK(!m->state.irq_requests && read16(m, 0xE00002) == 0xFFFE);
   run_timers(m, 3 * TIMER_CYCLES);
   CHECK(m->state.irq_requests == 1 << IRQ_TIMER && take_irq(m) == IRQ_TIMER);
   write16(m, 0xE00000, 0x20);
   CHECK(!m->state.irq_requests);
   write16(m, 0xE00002, 0xFF);

   /* Bytes are at both halves of the bus, and these devices at the lower one */
   write8(m, 0x500021, 0xAB);
   write8(m, 0x500020, 0xCD);
   CHECK(read16(m, 0x500020) == 0xABCD && read8(m, 0x500021) == 0xAB && m->ram[0x10] == 0xABCD);
   write16(m, 0xC00202, 0x1234);
   CHECK(m->io_ram[0x101] == 0x34 && read16(m, 0xC00202) == 0xFF34);
   write16(m, 0x900002, 0x7FFF);
   CHECK(m->palette[1] == 0xFF7F7F7F && read16(m, 0x900002) == 0x7FFF && read16(m, 0xA00000) == 0xFFFF);
   write16(m, 0xE00004, 0x31);
   CHECK(m->state.bank == 3);

   /* The tables of the coprocessor */
   m->copro_tables[0x1000] = 0x3F000000;
   copro_write_io(m, 0x20, 0x9000);
   CHECK(copro_read_io(m, 0x20) == 0xBF000000);
   m->copro_tables[0x4005] = 0x0FFB0005;
   copro_write_io(m, 0x24, 0);
   copro_write_io(m, 0x25, 0);
   copro_write_io(m, 0x26, 0);
   copro_write_io(m, 0x27, 5);
   CHECK(copro_read_io(m, 0x24) == 0x0005);
   CHECK(correct_arctan(0x0FFB000E) == 0x0FFB000D && correct_arctan(0x0FFB0004) == 0x0EEA0004);

   /* A state is all of it */
   for (i = 0; i < 40; i++)
      model1_run_frame(m, true, audio, 735);
   CHECK(m->io_ram[IO_READY] == IO_IS_READY);
   blockfile_open_write(&file, state, sizeof(state));
   model1_save_state(m, &file);
   CHECK(blockfile_finish(&file));
   size = (unsigned)file.offset;
   for (i = 0; i < 3; i++)
      model1_run_frame(m, true, audio, 735);
   blockfile_open_write(&file, second, sizeof(second));
   model1_save_state(m, &file);
   blockfile_finish(&file);
   CHECK(memcmp(state, second, size));
   blockfile_open_read(&file, state, size);
   model1_load_state(m, &file);
   for (i = 0; i < 3; i++)
      model1_run_frame(m, true, audio, 735);
   blockfile_open_write(&file, state, sizeof(state));
   model1_save_state(m, &file);
   blockfile_finish(&file);
   CHECK(!memcmp(state, second, size));

   model1_audio_rate(m, &rate, &part);
   CHECK(rate == 44100 && part == 1);
   model1_free(m);
}

/******************************************************************************
 The communication board
******************************************************************************/

static void test_comm(void)
{
   static model1_comm_t comm;
   unsigned frame;

   model1_comm_connect(&comm, "vr", 1);
   model1_comm_reset(&comm);
   model1_comm_run(&comm);
   CHECK(model1_comm_read(&comm, 0) == 0xFE && !comm.state.ram[0]);
   comm.state.ram[1] = 1;                   /* the master */
   model1_comm_write(&comm, 0, 1);
   for (frame = 0; frame < 200; frame++)
      model1_comm_run(&comm);
   CHECK(comm.state.ram[0] == 5);
   for (; frame < 240; frame++)
      model1_comm_run(&comm);
   CHECK(comm.state.ram[0] == 1 && comm.state.ram[2] == 1 && comm.state.ram[3] == 1);
   CHECK(model1_comm_read(&comm, 0) == 0xFF && model1_comm_read(&comm, 1) == 0x7E);
   comm.state.ram[4] = 1;
   memset(&comm.state.ram[0x10], 0x5A, MODEL1_COMM_PART);
   model1_comm_run(&comm);
   CHECK(comm.state.ram[0x10 + MODEL1_COMM_PART] == 0x5A && comm.state.ram[0x10 + 2 * MODEL1_COMM_PART - 1] == 0x5A
         && !comm.state.ram[0x10 + 2 * MODEL1_COMM_PART] && comm.state.count <= 3);

   /* A slave is not found by anybody */
   memset(&comm, 0, sizeof(comm));
   model1_comm_connect(&comm, "vr", 1);
   comm.state.ram[1] = 2;
   model1_comm_write(&comm, 0, 1);
   for (frame = 0; frame < 300; frame++)
      model1_comm_run(&comm);
   CHECK(comm.state.ram[0] == 5 && !comm.state.linked);
}

/******************************************************************************
 Loops of the V60 that wait
******************************************************************************/

static UINT8 v60_memory[0x20000];
static unsigned v60_reads;

static UINT8 v60_read8(void *object, UINT32 addr) { (void)object; v60_reads++; return v60_memory[addr & 0x1FFFF]; }
static UINT16 v60_read16(void *object, UINT32 addr) { return (UINT16)(v60_read8(object, addr) | v60_read8(object, addr + 1) << 8); }
static void v60_write8(void *object, UINT32 addr, UINT8 data) { (void)object; v60_memory[addr & 0x1FFFF] = data; }
static void v60_write16(void *object, UINT32 addr, UINT16 data) { v60_write8(object, addr, (UINT8)data); v60_write8(object, addr + 1, (UINT8)(data >> 8)); }
static bool v60_steady(void *object, UINT32 addr) { (void)object; (void)addr; return true; }

/* For a byte, without an end and with one: whether they are skipped makes no difference but for what is read */
static void test_v60_waits(void)
{
   static const UINT8 waits[2][20] =
   {
      { 0x09, 0x20, 0x39, 0x00, 0x70, 0xF1, 0x60, 0x64, 0xF9 },               /* mov.b 7000[r25],r0; test.b r0; be */
      { 0x09, 0x20, 0x39, 0x00, 0x70, 0xF1, 0x60, 0xC7, 0xC1, 0xF9, 0xFF }    /* and dbge r1 */
   };
   static UINT32 seen[2][400];
   bus_t bus;
   unsigned reads[2];
   int which, skips, i;

   memset(&bus, 0, sizeof(bus));
   bus.read8   = v60_read8;
   bus.read16  = v60_read16;
   bus.write8  = v60_write8;
   bus.write16 = v60_write16;
   for (which = 0; which < 2; which++)
   {
      for (skips = 0; skips < 2; skips++)
      {
         v60_init(&bus, NULL, NULL, NULL);
         v60_skip_idle(skips ? v60_steady : NULL);
         memset(v60_memory, 0xCD, sizeof(v60_memory));  /* nop */
         memcpy(&v60_memory[0x1000], waits[which], which ? 11 : 9);
         v60_memory[0x1040] = 0x6A;                     /* back to it, */
         v60_memory[0x1041] = 0xC0;
         v60_memory[0x17000] = 0;
         v60_set_fetch_region(0, 0x10000, v60_memory);
         v60_reset();
         for (i = 0; i < 32; i++)
            v60_set_register(i, 0);
         v60_set_register(1, 5000);
         v60_set_register(25, 0x10000);
         v60_set_register(32, 0x1000);
         v60_reads = 0;
         for (i = 0; i < 100; i++)
         {
            v60_memory[0x17000] = i % 9 == 4;
            seen[skips][i * 4]     = (UINT32)v60_run(1 + i * 397 % 9000);
            seen[skips][i * 4 + 1] = v60_get_pc();
            seen[skips][i * 4 + 2] = v60_get_register(1);
            seen[skips][i * 4 + 3] = v60_get_register(33);
         }
         CHECK(!v60_has_crashed());
         reads[skips] = v60_reads;
      }
      CHECK(!memcmp(seen[0], seen[1], sizeof(seen[0])));
      CHECK(reads[1] * 8 < reads[0]);
   }
}

int main(void)
{
   test_v60_waits();
   test_geometry();
   test_machine();
   test_comm();
   printf("model1_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
