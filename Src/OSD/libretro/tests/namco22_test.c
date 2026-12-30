/*
 * Tests of the Namco System 22: its DSP, sound MCU and C352 with random programs, whose results
 * are what they were when all three did the same as upstream's, and the machine with its polygons and
 * programs of a few instructions.
 * Run by hand: make check
 *
 * This includes Namco22.c for what is inside of it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Graphics/ColourRuns.h"
#include "Namco22/Namco22.c"

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static int failures;
static UINT32 seed;
static UINT32 hash;
static UINT8 state[8 << 20], after[8 << 20];
static config_t config;
static unsigned gpu_pictures;

/* Nothing is drawn with a GPU: it is only counted */
void namco22_render_attach(void *object, const namco22_scene_t *scene) { (void)object; (void)scene; }
void namco22_render_draw(void *object) { (void)object; gpu_pictures++; }
void super_aa_draw(super_aa_t *aa) { (void)aa; }
void video_end_frame(void) { }

static UINT32 next_random(void)
{
   seed ^= seed << 13;
   seed ^= seed >> 17;
   seed ^= seed << 5;
   return seed;
}

static void add_to_hash(UINT32 value)
{
   int i;
   for (i = 0; i < 4; i++, value >>= 8)
      hash = (hash ^ (value & 0xFF)) * 16777619u;
}

/******************************************************************************
 The DSP
******************************************************************************/

static tms32025_t dsp;
static UINT16 dsp_code[0x1000];
static UINT16 dsp_ram[0x10000];

static UINT16 dsp_read(void *object, UINT32 addr)
{
   (void)object;
   return dsp_ram[addr & 0xFFFF];
}

static void dsp_write(void *object, UINT32 addr, UINT32 data)
{
   (void)object;
   dsp_ram[addr & 0xFFFF] = (UINT16)data;
}

static UINT16 dsp_read_io(void *object, UINT32 port)
{
   (void)object;
   return (UINT16)(next_random() ^ port);
}

static void dsp_write_io(void *object, UINT32 port, UINT32 data)
{
   (void)object;
   add_to_hash(port << 16 | (data & 0xFFFF));
}

static bool dsp_bio(void *object)
{
   (void)object;
   return (next_random() & 1) != 0;
}

static UINT16 dsp_receive(void *object)
{
   (void)object;
   return (UINT16)next_random();
}

static UINT32 run_dsp(bool saves)
{
   static tms32025_bus_t bus;
   unsigned i, k, run;

   hash = 2166136261u;
   memset(&bus, 0, sizeof(bus));
   bus.read_program  = dsp_read;
   bus.write_program = dsp_write;
   bus.read_data     = dsp_read;
   bus.write_data    = dsp_write;
   bus.read_io       = dsp_read_io;
   bus.write_io      = dsp_write_io;
   bus.bio           = dsp_bio;
   bus.receive       = dsp_receive;
   for (run = 1; run <= 40; run++)
   {
      seed = run * 2654435761u;
      for (i = 0; i < ARRAY_SIZE(dsp_code); i++)
         dsp_code[i] = (UINT16)next_random();
      for (i = 0; i < ARRAY_SIZE(dsp_ram); i++)
         dsp_ram[i] = (UINT16)next_random();
      memset(&dsp, 0, sizeof(dsp));
      tms32025_init(&dsp, &bus, dsp_code);
      tms32025_reset(&dsp);
      for (i = 0; i < 200; i++)
      {
         add_to_hash((UINT32)tms32025_run(&dsp, 400));
         add_to_hash(dsp.acc);
         add_to_hash(dsp.p);
         add_to_hash((UINT32)dsp.pc << 16 | dsp.st0);
         add_to_hash((UINT32)dsp.t << 16 | dsp.st1);
         for (k = 0; k < 8; k++)
            add_to_hash((UINT32)dsp.ar[k] << 16 | dsp.stack[k]);
         if (!(next_random() & 7))
            tms32025_interrupt(&dsp, (enum tms32025_irq)(next_random() % 6));
         if (saves && !(i & 15))
         {
            blockfile_t file;
            blockfile_open_write(&file, state, sizeof(state));
            tms32025_save_state(&dsp, &file, "DSP");
            CHECK(blockfile_finish(&file));
            k = (unsigned)file.offset;
            memset(&dsp, 0x55, sizeof(dsp));
            tms32025_init(&dsp, &bus, dsp_code);
            blockfile_open_read(&file, state, k);
            tms32025_load_state(&dsp, &file, "DSP");
         }
      }
      for (i = 0; i < ARRAY_SIZE(dsp_ram); i++)
         add_to_hash(dsp_ram[i]);
   }
   return hash;
}

/******************************************************************************
 The Sound MCU
******************************************************************************/

static m37710_t mcu;
static UINT8 mcu_ram[0x10000];

static UINT8 mcu_get(void *object, UINT32 addr)
{
   (void)object;
   return mcu_ram[addr & 0xFFFF];
}

static UINT16 mcu_get16(void *object, UINT32 addr)
{
   (void)object;
   return (UINT16)(mcu_ram[addr & 0xFFFF] | mcu_ram[(addr + 1) & 0xFFFF] << 8);
}

static void mcu_put(void *object, UINT32 addr, UINT8 data)
{
   (void)object;
   mcu_ram[addr & 0xFFFF] = data;
}

static void mcu_put16(void *object, UINT32 addr, UINT16 data)
{
   (void)object;
   mcu_ram[addr & 0xFFFF]       = (UINT8)data;
   mcu_ram[(addr + 1) & 0xFFFF] = (UINT8)(data >> 8);
}

static UINT32 run_mcu_programs(enum m37710_model model, bool saves)
{
   static bus_t bus;
   static m37710_ports_t ports;
   static UINT8 rom[M37710_ROM_SIZE];
   unsigned i, run;

   hash = 2166136261u;
   memset(&bus, 0, sizeof(bus));
   bus.read8   = mcu_get;
   bus.read16  = mcu_get16;
   bus.write8  = mcu_put;
   bus.write16 = mcu_put16;
   for (run = 1; run <= 40; run++)
   {
      seed = run * 2654435761u;
      for (i = 0; i < sizeof(mcu_ram); i++)
         mcu_ram[i] = (UINT8)(next_random() >> 8);
      for (i = 0; i < sizeof(rom); i++)
         rom[i] = (UINT8)(next_random() >> 8);
      memset(&mcu, 0, sizeof(mcu));
      m37710_init(&mcu, model, &bus, &ports, model == M37710_M37702M2 ? rom : NULL);
      m37710_reset(&mcu);
      for (i = 0; i < 200; i++)
      {
         add_to_hash((UINT32)m37710_run(&mcu, 130));
         add_to_hash(mcu.pg | (mcu.pc & 0xFFFF));
         add_to_hash(mcu.a);
         add_to_hash(mcu.x);
         add_to_hash(mcu.y);
         add_to_hash(mcu.s);
         add_to_hash((UINT32)m37710_time(&mcu));
         if (!(next_random() & 7))
            m37710_set_line(&mcu, M37710_INT0, true);
         if (saves && !(i & 15))
         {
            blockfile_t file;
            unsigned size;
            blockfile_open_write(&file, state, sizeof(state));
            m37710_save_state(&mcu, &file, "MCU");
            CHECK(blockfile_finish(&file));
            size = (unsigned)file.offset;
            memset(&mcu, 0, sizeof(mcu));
            m37710_init(&mcu, model, &bus, &ports, model == M37710_M37702M2 ? rom : NULL);
            blockfile_open_read(&file, state, size);
            m37710_load_state(&mcu, &file, "MCU");
         }
      }
      for (i = 0; i < sizeof(mcu_ram); i++)
         add_to_hash(mcu_ram[i]);
   }
   return hash;
}

/******************************************************************************
 The C352
******************************************************************************/

static UINT32 run_c352(bool saves)
{
   static UINT8 rom[0x20000];
   static INT16 out[256 * C352_OUTPUTS];
   static c352_t chip;
   unsigned i, k;

   hash = 2166136261u;
   seed = 1;
   for (i = 0; i < sizeof(rom); i++)
      rom[i] = (UINT8)(next_random() >> 8);
   c352_init(&chip, rom, sizeof(rom));
   c352_reset(&chip);
   for (i = 0; i < 2000; i++)
   {
      const unsigned frames = next_random() & 0xFF;
      for (k = next_random() & 7; k > 0; k--)
      {
         unsigned reg = next_random() & 0xFF;
         UINT16 data  = (UINT16)next_random();
         if ((reg & 7) == 3)
            data |= 0x4000;
         if (!(next_random() & 3))
         {
            reg  = 0x202;
            data = 0;
         }
         c352_write(&chip, reg, data, 0xFFFF);
      }
      c352_render(&chip, out, frames);
      for (k = 0; k < frames * C352_OUTPUTS; k++)
         add_to_hash((UINT16)out[k]);
      add_to_hash(c352_read(&chip, next_random() & 0xFF));
      if (saves && !(i & 15))
      {
         blockfile_t file;
         unsigned size;
         blockfile_open_write(&file, state, sizeof(state));
         c352_save_state(&chip, &file, "C352");
         CHECK(blockfile_finish(&file));
         size = (unsigned)file.offset;
         c352_reset(&chip);
         blockfile_open_read(&file, state, size);
         c352_load_state(&chip, &file, "C352");
      }
   }
   return hash;
}

static void check_hash(const char *name, UINT32 result, UINT32 expected)
{
   if (result == expected)
      return;
   printf("%s: %08X, not %08X\n", name, result, expected);
   failures++;
}

/******************************************************************************
 The Machine
******************************************************************************/

static UINT16 program[0x200000];
static UINT16 dsp_program[DSP_ROM_WORDS];
static unsigned at;

size_t rom_set_region_size(const rom_set_t *set, const char *region)
{
   (void)set;
   return !strcmp(region, "maincpu") ? sizeof(program) : !strcmp(region, "c71") ? sizeof(dsp_program) : 0;
}

/* The words of both programs are those of the host in here, and big endian in ROMs */
bool rom_set_load_region(rom_set_t *set, const char *region, void *dest, size_t capacity, size_t word, bool needed)
{
   const UINT16 *from = !strcmp(region, "maincpu") ? program : !strcmp(region, "c71") ? dsp_program : NULL;
   UINT8 *to          = (UINT8 *)dest;
   size_t i;

   (void)set;
   (void)word;
   (void)needed;
   if (from)
      for (i = 0; i < capacity / 2; i++)
      {
         to[i * 2]     = (UINT8)(from[i] >> 8);
         to[i * 2 + 1] = (UINT8)from[i];
      }
   else if (!strcmp(region, "gamma_proms"))
      for (i = 0; i < 0x300; i++)
         to[i] = (UINT8)i;
   return true;
}

static void code(unsigned count, unsigned a, unsigned b, unsigned c, unsigned d)
{
   const unsigned words[4] = { a, b, c, d };
   unsigned i;
   for (i = 0; i < count; i++)
      program[at++] = (UINT16)words[i];
}

/* A rectangle for the master DSP to send, or for namco22_polygons_add() */
static void make_quad(UINT16 *words, unsigned depth, unsigned colour, unsigned light, int left, int top, int right, int bottom)
{
   int i;

   memset(words, 0, NAMCO22_DIRECT_WORDS * sizeof(*words));
   words[0] = (UINT16)(depth & 0xFFF);
   words[1] = (UINT16)(depth >> 12);
   words[2] = (UINT16)((0x80 | colour) << 8);          /* no fog */
   for (i = 0; i < 4; i++)
   {
      UINT16 *corner = &words[4 + i * 6];
      corner[2] = (UINT16)((i == 1 || i == 2 ? right : left) - 320);
      corner[3] = (UINT16)((i >= 2 ? bottom : top) - 240);
      corner[4] = (UINT16)(light << 8 | 0x2E);
      corner[5] = 0x4000;
   }
}

#define PIXEL(x, y) picture[(y) * NAMCO22_WIDTH + (x)]
static UINT32 picture[NAMCO22_PIXELS];

static void set_colour(namco22_t *m, unsigned pen, UINT32 rgb)
{
   m->palette_ram[pen]                    = (UINT8)(rgb >> 16);
   m->palette_ram[pen + NAMCO22_PENS]     = (UINT8)(rgb >> 8);
   m->palette_ram[pen + NAMCO22_PENS * 2] = (UINT8)rgb;
}

static namco22_t *start(const char *name, const char *stepping)
{
   game_t game;
   namco22_t *m;

   memset(&game, 0, sizeof(game));
   strcpy(game.name, name);
   strcpy(game.stepping, stepping);
   CHECK(namco22_is_for(&game));
   m = namco22_create(&config);
   CHECK(m && namco22_load(m, &game, NULL));
   namco22_reset(m);
   namco22_set_picture(m, picture, NAMCO22_WIDTH * sizeof(*picture));
   return m;
}

static int wheel_effect;
static float wheel_force;

void inputs_effect(inputs_t *inputs, const input_t *input, int effect, float force)
{
   (void)inputs;
   (void)input;
   wheel_effect = effect;
   wheel_force  = force;
}

/* Bytes as Rave Racer has them, and Dirt Dash's from its MCU */
static void test_wheel(void)
{
   static inputs_t inputs;
   static INT16 audio[2 * 1500];
   namco22_t *m;

   memset(&inputs, 0, sizeof(inputs));
   m           = start("raverace", "S22");
   m->inputs   = &inputs;
   wheel_force = 0.0f;
   m->state.system[SYSTEM_MCU(m)] = 1;
   m->shared_ram[0x2A / 2]        = 3;
   run_wheel(m);
   CHECK(wheel_force == 0.0f);                         /* 0 is as strong as can be, but the relay is off, */
   m->shared_ram[0x20 / 2] = 8;
   run_wheel(m);
   CHECK(wheel_force == 0.0f);                         /* and takes a frame */
   run_wheel(m);
   CHECK(wheel_effect == DRIVE_EFFECT_CONSTANT_FORCE && wheel_force == -1.0f);
   m->shared_ram[0x40 / 2] = 0x02;
   run_wheel(m);
   CHECK(wheel_force == 1.0f);
   m->shared_ram[0x40 / 2] = 0xFF;
   run_wheel(m);
   CHECK(wheel_force == 0.0f);
   m->shared_ram[0x40 / 2] = 0x7E;                     /* the highest bit of the byte is the lowest of it */
   run_wheel(m);
   CHECK(wheel_force == 1.0f / 63.0f);
   m->shared_ram[0x40 / 2] = 0xF8;                     /* and the lowest its highest */
   run_wheel(m);
   CHECK(wheel_force == -32.0f / 63.0f);
   m->shared_ram[0x20 / 2] = 0;
   run_wheel(m);
   CHECK(wheel_force == 0.0f);
   namco22_reset(m);
   CHECK(wheel_effect == DRIVE_EFFECT_STOP);
   namco22_free(m);

   m         = start("dirtdash", "SS22");
   m->inputs = &inputs;
   m->mcu.ports->send(m, 0, 0x02);
   CHECK(wheel_force == 0.0f);
   mcu_write_port(m, 5, 2);
   mcu_write_port(m, 4, 0x20);
   m->mcu.ports->send(m, 0, 0x02);
   CHECK(wheel_force == 1.0f);
   mcu_write_port(m, 5, 0);
   mcu_write_port(m, 4, 0);
   CHECK(wheel_force == 1.0f);
   mcu_write_port(m, 4, 0x20);
   CHECK(wheel_force == 0.0f);

   /* The speaker for the road is at the fourth output, and half as loud */
   m->sound[0]    = 100;
   m->sound[1]    = 200;
   m->sound[2]    = 1000;
   m->sound[3]    = 300;
   m->sound_count = 1;
   config_set_bool(&config, "EmulateSound", true);
   config_set_int(&config, "SoundVolume", 100);
   run_sound(m, audio, 1);
   CHECK(audio[0] == 250 && audio[1] == 350);
   namco22_free(m);
}

static void test_machine(void)
{
   static INT16 audio[2 * 1500];
   static UINT32 before[NAMCO22_PIXELS];
   UINT16 words[NAMCO22_DIRECT_WORDS];
   blockfile_t file;
   namco22_t *m;
   unsigned rate, part, i, size;

   /* The vertical blanking has level 4, and is counted. The DSPs are on. */
   code(4, 0x1000, 0x8000, 0, 0x100);
   at = 0x70 / 2;
   code(2, 0, 0x200, 0, 0);
   at = 0x100 / 2;
   code(4, 0x13FC, 0x0001, 0x4000, 0x001A);            /* MOVE.B #1, 4000001A */
   code(4, 0x13FC, 0x0034, 0x4000, 0x0004);
   code(3, 0x46FC, 0x2000, 0x60FE, 0);                 /* MOVE #2000, SR; BRA to itself */
   at = 0x200 / 2;
   code(3, 0x52B9, 0x1000, 0x0000, 0);                 /* ADDQ.L #1, 10000000 */
   code(4, 0x13FC, 0x0000, 0x4000, 0x0009);
   code(1, 0x4E73, 0, 0, 0);                           /* RTE */

   /* The master sends a polygon each time that INT0 comes */
   at = 0;
   dsp_program[at++] = 0xFF80;                         /* B 20, and the same at the vector of INT0 */
   dsp_program[at++] = 0x0020;
   dsp_program[at++] = 0xFF80;
   dsp_program[at++] = 0x0020;
   at = 0x20;
   dsp_program[at++] = 0xC800;                         /* LDPK 0 */
   dsp_program[at++] = 0xCA01;                         /* LACK 1 */
   dsp_program[at++] = 0x6004;                         /* SACL IMR */
   dsp_program[at++] = 0xE860;                         /* OUT 60, 8 */
   make_quad(words, 100, 1, 0x40, 100, 50, 200, 150);
   for (i = 0; i < NAMCO22_DIRECT_WORDS; i++)
   {
      dsp_program[at++] = 0xD001;                      /* LALK */
      dsp_program[at++] = words[i];
      dsp_program[at++] = 0x6060;                      /* SACL 60 */
      dsp_program[at++] = 0xEC60;                      /* OUT 60, C */
   }
   dsp_program[at++] = 0xCE00;                         /* EINT */
   dsp_program[at] = 0xFF80;                           /* B to itself */
   dsp_program[at + 1] = (UINT16)at;

   namco22_audio_rate(59904177, &rate, &part);
   CHECK((double)rate / part > 85333.2 && (double)rate / part < 85333.4);
   namco22_audio_rate(60000000, &rate, &part);
   CHECK(rate / part == 85470);

   m = start("raverace", "S22");
   set_colour(m, 0x100, 0x204060);
   set_colour(m, 0xFF, 0x010203);                      /* the background */
   set_colour(m, 0x001, 0xFFFFFF);
   m->mixer_ram[0x11] = 1;                             /* no fade */
   m->mixer_ram[0x13] = 1;
   m->mixer_ram[0x15] = 1;
   memset(&m->character_ram[0], 0xFF, 128);
   memset(&m->character_ram[128], 0x11, 128);
   m->state.text_registers[0] = 0x35C;
   m->character_ram[0x1E001]  = 1;                     /* a tile of text at the left and top */
   for (i = 1; i <= 5; i++)
      namco22_run_frame(m, false, audio, i & 1 ? 1424 : 1425);
   CHECK(get_long(m->ram) == 4 && m->state.frame == 5);        /* the last is not taken yet */
   CHECK(PIXEL(0, 0) == 0xFFFFFF && PIXEL(15, 15) == 0xFFFFFF && PIXEL(16, 0) == 0x010203);
   CHECK(PIXEL(150, 100) == 0x204060 && PIXEL(100, 50) == 0x204060 && PIXEL(199, 149) == 0x204060);
   CHECK(PIXEL(99, 100) == 0x010203 && PIXEL(200, 100) == 0x010203 && PIXEL(150, 49) == 0x010203 && PIXEL(150, 150) == 0x010203);

   /* The nearer is on top, and of two at one depth the first */
   set_colour(m, 0x200, 0x300000);
   set_colour(m, 0x300, 0x003000);
   set_colour(m, 0x400, 0x000030);
   make_quad(words, 200, 2, 0x40, 150, 50, 250, 150);
   namco22_polygons_add(m->polygons, words);
   make_quad(words, 50, 3, 0x80, 120, 60, 130, 70);
   namco22_polygons_add(m->polygons, words);
   make_quad(words, 200, 4, 0x20, 240, 50, 260, 150);
   namco22_polygons_add(m->polygons, words);
   namco22_run_frame(m, false, audio, 1424);
   CHECK(PIXEL(150, 100) == 0x204060 && PIXEL(210, 100) == 0x300000 && PIXEL(245, 100) == 0x300000 && PIXEL(255, 100) == 0x000018);
   CHECK(PIXEL(125, 65) == 0x006000 && PIXEL(119, 65) == 0x204060);

   /* A state goes on as the machine did */
   blockfile_open_write(&file, state, sizeof(state));
   namco22_save_state(m, &file);
   CHECK(blockfile_finish(&file));
   size = (unsigned)file.offset;
   set_colour(m, 0x100, 0x123456);
   namco22_run_frame(m, false, audio, 1425);
   CHECK(PIXEL(150, 100) == 0x123456);
   namco22_run_frame(m, false, audio, 1424);
   blockfile_open_read(&file, state, size);
   namco22_load_state(m, &file);
   namco22_run_frame(m, false, audio, 1425);
   CHECK(PIXEL(150, 100) == 0x204060 && get_long(m->ram) == 6);
   memcpy(before, picture, sizeof(before));

   /* and without a picture there is no other */
   blockfile_open_read(&file, state, size);
   namco22_load_state(m, &file);
   namco22_set_picture(m, NULL, 0);
   for (i = 0; i < 5; i++)
      namco22_run_frame(m, false, audio, 1424);
   namco22_set_picture(m, picture, NAMCO22_WIDTH * sizeof(*picture));
   memset(picture, 0, sizeof(picture));
   namco22_run_frame(m, false, audio, 1424);
   CHECK(!memcmp(before, picture, sizeof(before)));

   /* A GPU gets each picture that is asked for, and the machine goes on as without one */
   blockfile_open_write(&file, state, sizeof(state));
   namco22_save_state(m, &file);
   size = (unsigned)file.offset;
   for (i = 0; i < 4; i++)
      namco22_run_frame(m, false, audio, 1424);
   blockfile_open_write(&file, after, sizeof(after));
   namco22_save_state(m, &file);
   CHECK(blockfile_finish(&file) && file.offset == size);
   blockfile_open_read(&file, state, size);
   namco22_load_state(m, &file);
   namco22_set_picture(m, NULL, 0);
   namco22_use_gpu(m);
   namco22_attach_renderers(m, &gpu_pictures, NULL);
   for (i = 0; i < 4; i++)
      namco22_run_frame(m, i == 2, audio, 1424);
   CHECK(gpu_pictures == 3);
   blockfile_open_write(&file, state, sizeof(state));
   namco22_save_state(m, &file);
   CHECK(blockfile_finish(&file) && file.offset == size && !memcmp(state, after, size));
   namco22_free(m);
}

/* What only a Super System 22 has: what is nearer can be seen through */
static void test_super(void)
{
   static INT16 audio[2 * 1500];
   UINT16 words[NAMCO22_DIRECT_WORDS];
   namco22_t *m;
   int i;

   program[0x100 / 2] = 0x60FE;
   m = start("timecris", "SS22");
   for (i = 0; i < 0x300; i++)
      m->mixer_ram[0x100 + i] = (UINT8)i;              /* the gamma */
   m->mixer_ram[0x00] = 0xFF;
   m->mixer_ram[0x01] = 0xFF;
   m->mixer_ram[0x02] = 0xFF;
   m->mixer_ram[0x0F] = 3;                             /* palette 3 has none of it but for pen 7 */
   m->mixer_ram[0x10] = 7;
   m->mixer_ram[0x11] = 0x80;                          /* a half */
   m->mixer_ram[0x1F] = NAMCO22_LAYER_POLYGONS;
   set_colour(m, 0x100, 0x000080);
   set_colour(m, 0x200, 0x800000);
   set_colour(m, 0x300, 0x008000);
   make_quad(words, 300, 1, 0x40, 0, 0, 100, 100);
   namco22_polygons_add(m->polygons, words);
   make_quad(words, 200, 2, 0x40, 50, 0, 150, 100);
   namco22_polygons_add(m->polygons, words);
   make_quad(words, 100, 3, 0x40, 0, 50, 150, 60);
   namco22_polygons_add(m->polygons, words);
   make_quad(words, 250, 3, 0x40, 0, 80, 150, 90);
   namco22_polygons_add(m->polygons, words);
   namco22_run_frame(m, false, audio, 1424);
   CHECK(PIXEL(10, 10) == NAMCO22_BLEND(0x000080, 0, 0x7F) && PIXEL(10, 55) == 0x008000 && PIXEL(75, 55) == 0x008000);
   CHECK(PIXEL(75, 10) == NAMCO22_BLEND(0x800000, PIXEL(10, 10), 0x7F));
   CHECK(PIXEL(10, 85) == 0x008000 && PIXEL(75, 85) == NAMCO22_BLEND(0x800000, 0x008000, 0x7F));
   namco22_free(m);
}

static UINT32 mix_colour(UINT32 rgb, UINT32 factor, UINT32 other, UINT32 rest, int shift)
{
   return ((rgb >> shift & 0xFF) * (factor >> shift & 0xFF) + (other >> shift & 0xFF) * rest) >> 8 << shift;
}

/* All colours with all factors that make a difference, in runs of all lengths up to 9 */
static void test_colour_runs(void)
{
   UINT32 rgb[16], was[16], factors, other;
   INT32 lights[16];
   unsigned wrong = 0;
   int light, colour, count, i;

   for (light = 0; light <= MOST_LIGHT; light += light < 0x500 ? 1 : 0x55)
      for (colour = 0; colour < 256; colour += 5)
      {
         count = 1 + (light + colour) % 9;
         for (i = 0; i < 16; i++)
         {
            was[i]    = (UINT32)colour << 16 | (UINT32)((colour * 7 + i) & 0xFF) << 8 | (UINT32)(255 - colour);
            rgb[i]    = was[i];
            lights[i] = (light + i * 0x41) % (MOST_LIGHT + 1);
         }
         colour_scale_run(rgb, lights, count);
         for (i = 0; i < 16; i++)
            wrong += rgb[i] != (i < count ? namco22_scale(was[i], (UINT32)lights[i]) : was[i]);
      }
   seed = 0x2468ACE1;
   for (light = 0; light < 100000; light++)
   {
      const UINT32 factor = light < 256 ? (UINT32)light : next_random() & 0xFF;
      const UINT32 mask   = light < 512 ? 0xFFFFFF : next_random();

      count   = 1 + light % 9;
      factors = next_random() & 0xFFFFFF;
      other   = next_random() & 0xFFFFFF & mask;
      for (i = 0; i < 16; i++)
         was[i] = light < 512 ? 0xFFFFFF : next_random() & 0xFFFFFF;
      memcpy(rgb, was, sizeof(rgb));
      colour_blend_run(rgb, other, factor, count);
      for (i = 0; i < 16; i++)
         wrong += rgb[i] != (i < count ? NAMCO22_BLEND(was[i], other, factor) : was[i]);
      memcpy(rgb, was, sizeof(rgb));
      colour_multiply_run(rgb, factors, count);
      for (i = 0; i < count; i++)
         wrong += rgb[i] != (mix_colour(was[i], factors, 0, 0, 16) | mix_colour(was[i], factors, 0, 0, 8) | mix_colour(was[i], factors, 0, 0, 0));
   }
   CHECK(!wrong);
}

/* Whatever there is to draw, several threads draw the same as one */
static void test_bands(const char *name, const char *stepping)
{
   static UINT16 words[1500][NAMCO22_DIRECT_WORDS];
   static UINT32 alone[NAMCO22_PIXELS];
   namco22_t *m = start(name, stepping);
   int pass, frame, i, k;

   seed = 0x13579BDF;
   board_bands_start(&m->bands, BOARD_BANDS_HELPERS);
   for (i = 0; i < NAMCO22_PENS * 3; i++)
      m->palette_ram[i] = (UINT8)next_random();
   for (i = 0; i < 0x300 && !m->super; i++)
      m->gamma[i] = (UINT8)i;
   for (i = 0; i < 0x20000; i++)                        /* most of the text is transparent */
      m->character_ram[i] = (UINT8)(next_random() & 0x300 ? 0xFF : next_random());
   for (frame = 0; frame < 12; frame++)
   {
      for (i = 0; i < 0x400; i++)
         m->mixer_ram[i] = (UINT8)next_random();
      if (!m->super)
         m->mixer_ram[0x11] = m->mixer_ram[0x13] = m->mixer_ram[0x15] = (UINT8)(frame & 1);
      if (m->super)
      {
         m->mixer_ram[0x1F] = (UINT8)(frame & 1 ? 7 : 3);
         if (frame & 2)
            m->mixer_ram[0x11] = 0;
         for (i = 0; i < 0x8000; i++)
            m->sprite_ram[i] = (UINT8)(i & 1 ? next_random() : next_random() & 1);
         memset(m->sprite_ram, 0, 16);
         m->sprite_ram[5]  = 40;                        /* the last of them */
         for (i = 0; i < 0xA00; i++)
            m->sprite_attributes[i] = (UINT8)next_random();
      }
      for (i = 0; i < 1500; i++)
      {
         const int left = (int)(next_random() % 800) - 80;
         const int top  = (int)(next_random() % 640) - 80;

         make_quad(words[i], next_random() & 0xFFFFFF, next_random() & 0x7F, next_random() & 0xFF, left, top,
               left + (int)(next_random() % 200), top + (int)(next_random() % 200));
         words[i][3] = (UINT16)next_random();
         for (k = 0; k < 4; k++)
         {
            words[i][4 + k * 6]     = (UINT16)next_random();
            words[i][4 + k * 6 + 1] = (UINT16)next_random();
            words[i][4 + k * 6 + 2] = (UINT16)(words[i][4 + k * 6 + 2] + next_random() % 60);
            words[i][4 + k * 6 + 3] = (UINT16)(words[i][4 + k * 6 + 3] + next_random() % 60);
         }
      }
      for (pass = 0; pass < 2; pass++)
      {
         namco22_video_begin(&m->video, 1, m->super, frame & 4);
         if (m->super)
            namco22_polygons_add_sprites(m->polygons);
         for (i = 0; i < 1500; i++)
            namco22_polygons_add(m->polygons, words[i]);
         namco22_polygons_draw(m->polygons, false);
         m->picture = pass ? picture : alone;
         board_bands_run(pass ? &m->bands : NULL, draw_band, m, NAMCO22_HEIGHT / BAND_LINES);
      }
      CHECK(!memcmp(alone, picture, sizeof(alone)));
      for (i = 1, k = 0; i < NAMCO22_PIXELS; i++)
         k += picture[i] != picture[i - 1];
      CHECK(k > 1000);
   }
   namco22_free(m);
}

int main(void)
{
   check_hash("TMS320C25", run_dsp(false), 0xB9FB0D9F);
   check_hash("TMS320C25 with states", run_dsp(true), 0xB9FB0D9F);
   check_hash("M37702", run_mcu_programs(M37710_M37702M2, false), 0xB8720D92);
   check_hash("M37702 with states", run_mcu_programs(M37710_M37702M2, true), 0xB8720D92);
   check_hash("M37710", run_mcu_programs(M37710_M37710S4, false), 0xC6DD6389);
   check_hash("M37710 with states", run_mcu_programs(M37710_M37710S4, true), 0xC6DD6389);
   check_hash("C352", run_c352(false), 0x1A001B74);
   check_hash("C352 with states", run_c352(true), 0x1A001B74);
   test_machine();
   test_super();
   test_bands("ridgerac", "S22");
   test_bands("timecris", "SS22");
   test_colour_runs();
   test_wheel();
   printf("namco22_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
