/*
 * Tests of the Namco System 21: its C68, C65, 6809, C140 and YM2151 with random programs, whose results are what
 * they were when all of them did the same as upstream's, loops of a DSP that are skipped, and the machine with
 * programs of a few instructions.
 * Run by hand: make check
 *
 * This includes Namco21.c for what is inside of it.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Namco21/Namco21.c"

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static int failures;
static unsigned gpu_pictures;
static UINT32 seed;
static UINT32 hash;
static UINT8 state[8 << 20];
static config_t config;

/* Nothing is drawn with a GPU: it is only counted */
void namco21_render_attach(void *object, const namco21_scene_t *scene) { (void)object; (void)scene; }
void namco21_render_draw(void *object) { (void)object; gpu_pictures++; }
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

static void check_hash(const char *name, UINT32 value, UINT32 expected)
{
   if (value == expected)
      return;
   printf("%s: %08X, not %08X\n", name, (unsigned)value, (unsigned)expected);
   failures++;
}

static void begin_save(blockfile_t *file)
{
   blockfile_open_write(file, state, sizeof(state));
}

static void begin_load(blockfile_t *file)
{
   size_t size;
   CHECK(blockfile_finish(file));
   size = file->offset;
   blockfile_open_read(file, state, size);
}

/******************************************************************************
 The Small CPUs
******************************************************************************/

static UINT8 memory[0x10000];

static UINT8 get(void *object, UINT32 addr)
{
   (void)object;
   return memory[addr & 0xFFFF];
}

static void put(void *object, UINT32 addr, UINT8 data)
{
   (void)object;
   memory[addr & 0xFFFF] = data;
}

static UINT8 get_port(void *object, unsigned port)
{
   (void)object;
   return (UINT8)(next_random() ^ port);
}

static void put_port(void *object, unsigned port, UINT8 data)
{
   (void)object;
   add_to_hash(port << 8 | data);
}

static UINT32 run_c68(bool saves)
{
   static m740_t cpu;
   m740_bus_t bus;
   unsigned run, i;

   hash           = 2166136261u;
   bus.object     = NULL;
   bus.read       = get;
   bus.write      = put;
   bus.read_port  = get_port;
   bus.write_port = put_port;
   bus.read_analog = get_port;
   for (run = 1; run <= 60; run++)
   {
      seed        = run * 2654435761u;
      for (i = 0; i < sizeof(memory); i++)
         memory[i] = (UINT8)(next_random() >> 8);
      for (i = 0xFFE1; i < 0x10000; i += 2)
         memory[i] |= 4;
      m740_init(&cpu, &bus);
      m740_reset(&cpu);
      for (i = 0; i < 300; i++)
      {
         if (!(next_random() & 7))
         {
            const bool on = (next_random() & 1) != 0;  /* first: compilers don't agree on the order of arguments */
            m740_set_line(&cpu, (enum m740_line)(next_random() % 3), on);
         }
         add_to_hash((UINT32)m740_run(&cpu, 100));
         add_to_hash((UINT32)cpu.pc << 16 | cpu.sp);
         add_to_hash((UINT32)cpu.a << 24 | (UINT32)cpu.x << 16 | (UINT32)cpu.y << 8 | cpu.p);
         if (cpu.state > 1)
            m740_reset(&cpu);
         if (saves && !(i & 15))
         {
            blockfile_t file;
            begin_save(&file);
            m740_save_state(&cpu, &file, "CPU");
            begin_load(&file);
            memset(&cpu, 0x55, sizeof(cpu));
            m740_init(&cpu, &bus);
            m740_load_state(&cpu, &file, "CPU");
         }
      }
      for (i = 0; i < sizeof(memory); i++)
         add_to_hash(memory[i]);
   }
   return hash;
}

static UINT32 run_c65(bool saves)
{
   static hd63705_t cpu;
   static hd63705_bus_t bus;
   unsigned run, i;

   hash      = 2166136261u;
   bus.rom   = memory;
   bus.read  = get;
   bus.write = put;
   for (run = 1; run <= 60; run++)
   {
      seed   = run * 2654435761u;
      for (i = 0; i < sizeof(memory); i++)
         memory[i] = (UINT8)(next_random() >> 8);
      hd63705_init(&cpu, &bus);
      hd63705_reset(&cpu);
      for (i = 0; i < 300; i++)
      {
         if (!(next_random() & 7))
            hd63705_interrupt(&cpu, (enum hd63705_line)(next_random() % HD63705_LINES));
         if (!(next_random() & 63))
            hd63705_reset(&cpu);
         add_to_hash((UINT32)hd63705_run(&cpu, 100));
         add_to_hash((UINT32)cpu.pc << 16 | cpu.s);
         add_to_hash((UINT32)cpu.a << 24 | (UINT32)cpu.x << 16 | cpu.cc);
         add_to_hash(cpu.ram[i]);
         if (saves && !(i & 15))
         {
            blockfile_t file;
            begin_save(&file);
            hd63705_save_state(&cpu, &file, "CPU");
            begin_load(&file);
            memset(&cpu, 0x55, sizeof(cpu));
            hd63705_init(&cpu, &bus);
            hd63705_load_state(&cpu, &file, "CPU");
         }
      }
   }
   return hash;
}

static UINT32 run_6809(bool saves)
{
   static m6809_t cpu;
   static m6809_bus_t bus;
   unsigned run, i;

   hash         = 2166136261u;
   bus.read     = get;
   bus.write    = put;
   bus.page[7]  = saves ? NULL : &memory[0x7000];
   bus.page[15] = saves ? NULL : &memory[0xF000];
   for (run = 1; run <= 60; run++)
   {
      seed      = run * 2654435761u;
      for (i = 0; i < sizeof(memory); i++)
         memory[i] = (UINT8)(next_random() >> 8);
      m6809_init(&cpu, &bus);
      m6809_reset(&cpu);
      for (i = 0; i < 300; i++)
      {
         if (!(next_random() & 7))
         {
            const bool on = (next_random() & 3) == 0;
            m6809_set_line(&cpu, (enum m6809_line)(next_random() % M6809_LINES), on);
         }
         add_to_hash((UINT32)m6809_run(&cpu, 100));
         add_to_hash((UINT32)cpu.x << 16 | cpu.y);
         add_to_hash((UINT32)cpu.u << 16 | cpu.s);
         add_to_hash((UINT32)cpu.a << 24 | (UINT32)cpu.b << 16 | (UINT32)cpu.dp << 8 | cpu.cc);
         add_to_hash(cpu.pc);
         if (cpu.runs_away)
            m6809_reset(&cpu);
         if (saves && !(i & 15))
         {
            blockfile_t file;
            begin_save(&file);
            m6809_save_state(&cpu, &file, "CPU");
            begin_load(&file);
            memset(&cpu, 0x55, sizeof(cpu));
            m6809_init(&cpu, &bus);
            m6809_load_state(&cpu, &file, "CPU");
         }
      }
      for (i = 0; i < sizeof(memory); i++)
         add_to_hash(memory[i]);
   }
   return hash;
}

/******************************************************************************
 The Sound Chips
******************************************************************************/

static UINT16 samples[0x40000];

static UINT32 run_c140(bool saves)
{
   static c140_t chip;
   static INT32 out[256];
   unsigned i, k;

   hash = 2166136261u;
   seed = 1;
   for (i = 0; i < ARRAY_SIZE(samples); i++)
      samples[i] = (UINT16)next_random();
   c140_init(&chip, samples, ARRAY_SIZE(samples));
   for (i = 0; i < 3000; i++)
   {
      for (k = next_random() % 6; k; k--)
      {
         const unsigned reg = next_random() & 7 ? next_random() % 0x180 : 0x1F8 + (next_random() & 7);
         c140_write(&chip, reg, (UINT8)((reg & 15) == 2 ? next_random() & 3 : next_random()));
      }
      k = 1 + next_random() % 128;
      c140_render(&chip, out, k);
      while (k--)
      {
         add_to_hash((UINT32)out[k * 2]);
         add_to_hash((UINT32)out[k * 2 + 1]);
      }
      add_to_hash((UINT32)chip.interrupt << 8 | c140_read(&chip, next_random() & 0x1FF));
      if (saves && !(i & 15))
      {
         blockfile_t file;
         begin_save(&file);
         c140_save_state(&chip, &file, "C140");
         begin_load(&file);
         memset(&chip, 0x55, sizeof(chip));
         c140_init(&chip, samples, ARRAY_SIZE(samples));
         c140_load_state(&chip, &file, "C140");
      }
   }
   return hash;
}

/* Quiet voices are not rounded one by one: they are as exact as the output, and what is below 0 is as what is above */
static void test_c140_precision(void)
{
   static c140_t chip;
   static const UINT8 setup[] = { 3, 1, 1, 0, 0, 0, 0, 0, 0x7F, 0xFF, 0, 0 };
   INT32 out[2 * 8];
   int voices, i, k;

   for (voices = 1; voices <= C140_VOICES; voices++)
   {
      for (i = 0; i < 0x8000; i++)
         samples[i] = 0x0010;                            /* the smallest step */
      c140_init(&chip, samples, ARRAY_SIZE(samples));
      for (i = 0; i < voices; i++)
      {
         for (k = 0; k < (int)ARRAY_SIZE(setup); k++)
            c140_write(&chip, (unsigned)(i * 16 + k), setup[k]);
         c140_write(&chip, (unsigned)(i * 16 + 5), 0x90);
      }
      for (i = 0; i < 200; i++)
         c140_render(&chip, out, 8);
      CHECK(out[14] == (voices * 4096 + 24) / 48 && out[15] == (3 * voices * 4096 + 24) / 48);
      for (i = 0; i < 0x8000; i++)
         samples[i] = 0xFFF0;                            /* and the one below 0 */
      for (i = 0; i < 200; i++)
         c140_render(&chip, out, 8);
      CHECK(out[14] == -((voices * 4096 + 24) / 48) && out[15] == -((3 * voices * 4096 + 24) / 48));
   }
}

static UINT32 run_ym2151(bool saves)
{
   static ym2151_t chip;
   static INT16 out[256];
   UINT64 now = 0;
   unsigned i, k;

   hash = 2166136261u;
   seed = 1;
   ym2151_init(&chip);
   for (i = 0x20; i < 0x100; i++)
   {
      ym2151_write(&chip, 0, (UINT8)i, now);
      ym2151_write(&chip, 1, (UINT8)(i >= 0x60 && i < 0x80 ? next_random() & 31 : next_random()), now);
   }
   for (i = 0; i < 6000; i++)
   {
      static const UINT8 regs[] = { 0x08, 0x08, 0x08, 0x08, 0x0F, 0x10, 0x11, 0x12, 0x14, 0x18, 0x19, 0x1A, 0x1B };
      if (next_random() & 1)
      {
         const UINT8 reg = next_random() & 3 ? regs[next_random() % ARRAY_SIZE(regs)] : (UINT8)(0x20 + next_random() % 0xE0);
         ym2151_write(&chip, 0, reg, now);
         ym2151_write(&chip, 1, (UINT8)next_random(), now);
      }
      k    = 1 + next_random() % 64;
      ym2151_generate(&chip, out, k);
      now += k * YM2151_CLOCKS;
      while (k--)
         add_to_hash((UINT32)(UINT16)out[k * 2] << 16 | (UINT16)out[k * 2 + 1]);
      ym2151_run_timers(&chip, now);
      add_to_hash(ym2151_read(&chip, 1, now + (next_random() & 127)));
      if (saves && !(i & 15))
      {
         blockfile_t file;
         begin_save(&file);
         ym2151_save_state(&chip, &file, "YM2151");
         begin_load(&file);
         memset(&chip, 0x55, sizeof(chip));
         ym2151_init(&chip);
         ym2151_load_state(&chip, &file, "YM2151");
      }
   }
   return hash;
}

/* A sine of one rate at the other, with fewer rows in the filter than places */
static void test_resampler(void)
{
   static INT32 filter[FILTER_ROWS][RESAMPLER_TAPS];
   static resampler_t r;
   const double step = 2.0 * 3.14159265358979323846 * 1000.0 / 21333.0;
   double worst      = 0.0;
   unsigned taken    = 0;
   unsigned i;

   r.filter = filter;
   r.rows   = FILTER_ROWS;
   resampler_set_rates(&r, C140_RATE, YM_RATE);
   CHECK(r.between);
   for (i = 0; i < 50000; i++)
   {
      const double place = (double)i * C140_RATE / YM_RATE - RESAMPLER_TAPS / 2 - 1;
      INT32 out[2];
      unsigned next;

      resampler_get(&r, out);
      if (taken > 2 * RESAMPLER_TAPS)
      {
         const double error = fabs(out[0] - 100000000.0 * sin(place * step));
         worst              = MAX(worst, error);
         CHECK(out[1] == 1000);
      }
      for (next = resampler_advance(&r); next; next--, taken++)
         resampler_put(&r, (INT32)floor(100000000.0 * sin(taken * step) + 0.5), 1000);
   }
   if (worst > 2000.0)                                 /* -94 dB */
   {
      printf("The resampler is %f off.\n", worst);
      failures++;
   }
}

/******************************************************************************
 Loops of a DSP
******************************************************************************/

typedef struct test_dsp
{
   tms32025_t dsp;
   tms32025_bus_t bus;
   UINT16 ram[0x1000];
   UINT32 written;
} test_dsp_t;

static UINT16 test_read(void *object, UINT32 addr) { return ((test_dsp_t *)object)->ram[addr & 0xFFF]; }
static UINT16 test_read_io(void *object, UINT32 port) { return ((test_dsp_t *)object)->ram[port]; }
static bool test_steady(void *object, UINT32 port) { (void)object; (void)port; return true; }
static bool test_bio(void *object) { return (((test_dsp_t *)object)->ram[0] & 1) != 0; }

static void test_write(void *object, UINT32 addr, UINT32 data)
{
   test_dsp_t *t = (test_dsp_t *)object;
   t->written    = t->written * 31 + addr * 7 + data;
   t->ram[addr & 0xFFF] = (UINT16)data;
}

/* One that skips and one that does not have to be the same after each run */
static void test_loops(void)
{
   static const UINT16 first[]    = { 0x2060, 0x2061, 0x2080, 0x1060, 0x4061, 0x8260, 0x8361, 0x6062, 0xCA01, 0xD001, 0xCC05, 0x5590, 0x0061, 0x2002 };
   static const UINT16 branches[] = { 0xF580, 0xF680, 0xF180, 0xF380, 0xFA80, 0xFF80, 0xFB90 };
   static UINT16 code[0x1000];
   static test_dsp_t pair[2];
   unsigned run, i, k, skipped = 0;

   for (run = 1; run <= 2000; run++)
   {
      unsigned at = 0x40;

      seed = run * 2654435761u;
      for (i = 0; i < ARRAY_SIZE(code); i += 2)
      {
         code[i]     = 0xFF80;                         /* B 40 */
         code[i + 1] = 0x40;
      }
      for (i = 2; i < 0x20; i += 4)                    /* interrupts: ADDK 1, EINT, RET */
      {
         code[i]     = 0xCE00;
         code[i + 1] = 0xCE26;
      }
      code[at++]     = 0xC800;                         /* LDPK 0 */
      code[at++]     = 0xD100;                         /* LRLK AR1, 8000 */
      code[at++]     = 0x8000 + (next_random() & 7);
      code[at++]     = (UINT16)(0xCA00 | (next_random() & 15));   /* LACK, SACL IMR */
      code[at++]     = 0x6004;
      code[at++]     = (UINT16)(0xCA00 | (next_random() & 0xFF)); /* LACK, SACL PRD */
      code[at++]     = 0x6003;
      if (next_random() & 1)
         code[at++]  = 0xCE00;
      for (k = 0; k < 20; k++)
      {
         const unsigned begin = at;
         for (i = 1 + next_random() % 3; i; i--)
         {
            code[at]     = first[next_random() % ARRAY_SIZE(first)];
            if (code[at++] == 0xD001)
               code[at++] = (UINT16)next_random();
         }
         code[at++]      = branches[next_random() % ARRAY_SIZE(branches)];
         code[at++]      = (UINT16)begin;
      }
      for (k = 0; k < 2; k++)
      {
         test_dsp_t *t     = &pair[k];
         memset(t, 0, sizeof(*t));
         t->bus.object        = t;
         t->bus.read_program  = test_read;
         t->bus.write_program = test_write;
         t->bus.read_data     = test_read;
         t->bus.write_data    = test_write;
         t->bus.read_io       = test_read_io;
         t->bus.write_io      = test_write;
         t->bus.bio           = test_bio;
         t->bus.steady        = k ? test_steady : NULL;
         tms32025_init(&t->dsp, &t->bus, code);
         tms32025_reset(&t->dsp);
      }
      for (i = 0; i < 60; i++)
      {
         const UINT32 place = next_random() & 7;
         const UINT16 value = (UINT16)(next_random() & 3);
         const int clocks   = 1 + (int)(next_random() % 3000);
         const bool irq     = (next_random() & 7) == 0;
         int used[2];
         for (k = 0; k < 2; k++)
         {
            pair[k].ram[place] = value;
            if (irq)
               tms32025_interrupt(&pair[k].dsp, TMS32025_INT0);
            used[k]            = tms32025_run(&pair[k].dsp, clocks);
         }
         if (used[0] != used[1] || memcmp(&pair[0].dsp, &pair[1].dsp, offsetof(tms32025_t, bus)) || pair[0].written != pair[1].written)
         {
            printf("A loop of the DSP was skipped wrongly: %u %u\n", run, i);
            failures++;
            return;
         }
         skipped += pair[1].dsp.loop_known;
      }
   }
   CHECK(skipped > 10000);
}

/******************************************************************************
 The Recompiler of a DSP
******************************************************************************/

static void random_instruction(UINT16 *code, unsigned *at)
{
   /* Upper bytes that are more likely than others */
   static const UINT8 usual[]    = { 0x20, 0x60, 0x3C, 0x3D, 0x3A, 0x10, 0x00, 0x38, 0x68, 0x30, 0x70, 0x40, 0x44, 0x48, 0x7D, 0x7C, 0xC8, 0x90 };
   static const UINT8 others[]   = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x14, 0x15, 0x16, 0x18, 0x19, 0x1B, 0x26, 0x27, 0x34, 0xA2 };
   static const UINT8 branches[] = { 0x5E, 0x5F, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF8, 0xF9, 0xFB, 0xFB, 0xFE, 0xFF, 0xFA };
   const UINT32 random = next_random();
   const UINT32 low    = random >> 16 & 1 ? 0x80 | (random >> 8 & 0x3F) : random >> 8 & 0x7F;

   switch (random & 7)
   {
      case 0:
         code[*at]     = (UINT16)(branches[next_random() % ARRAY_SIZE(branches)] << 8 | (0x80 | (random >> 8 & 0x2F)));
         code[*at + 1] = (UINT16)(0x8000 + (next_random() & 3 ? (*at + 0x1000 - next_random() % 24) & 0xFFF : next_random() & 0xFFF));
         *at          += 2;
         break;
      case 1:
         code[(*at)++] = (UINT16)(0xCE00 | others[next_random() % ARRAY_SIZE(others)]);
         break;
      case 2:
         code[*at]     = (UINT16)(0xD000 | (random >> 8 & 0xF00) | (next_random() % 7));
         code[*at + 1] = (UINT16)next_random();
         *at          += 2;
         break;
      case 3:                                          /* a division, or another repetition */
         code[*at]     = (UINT16)(0xCB00 | (random >> 20 & 15));
         code[*at + 1] = (UINT16)(0x4700 | (random >> 16 & 1 ? 0x80 : low));
         *at          += 2;
         break;
      case 4:                                          /* any */
         code[(*at)++] = (UINT16)next_random();
         break;
      default:
         code[(*at)++] = (UINT16)((usual[next_random() % ARRAY_SIZE(usual)] | (random >> 24 & 1)) << 8 | low);
         break;
   }
}

/* The interpreter and the recompiler have to leave the same after each run. The program is in the data as well, so that it can
 * change itself. */
static void test_recompiler(void)
{
   static UINT16 start[0x1000], code[2][0x1000];
   static test_dsp_t pair[2];
   unsigned run, i, k, used_it = 0;

   for (run = 1; run <= 1500; run++)
   {
      unsigned at = 0;

      seed = run * 2654435761u;
      for (i = 0; i < ARRAY_SIZE(start); i += 2)
      {
         start[i]     = 0xFF80;
         start[i + 1] = (UINT16)(0x8000 | (next_random() & 0xFFF));
      }
      while (at < ARRAY_SIZE(code[0]) - 2)
         random_instruction(code[0], &at);
      memcpy(code[1], code[0], sizeof(code[0]));
      for (k = 0; k < 2; k++)
      {
         test_dsp_t *t        = &pair[k];
         memset(t, 0, sizeof(*t));
         t->bus.object        = t;
         t->bus.read_program  = test_read;
         t->bus.write_program = test_write;
         t->bus.read_data     = test_read;
         t->bus.write_data    = test_write;
         t->bus.read_io       = test_read_io;
         t->bus.write_io      = test_write;
         t->bus.bio           = test_bio;
         t->bus.steady        = run & 1 ? test_steady : NULL;
         t->bus.program[8]    = code[k];
         t->bus.data[9]       = code[k];
         t->bus.data[10]      = t->ram;
         tms32025_init(&t->dsp, &t->bus, start);
         tms32025_reset(&t->dsp);
      }
      for (i = 0; i < 8; i++)
         pair[0].dsp.ar[i] = pair[1].dsp.ar[i] = (UINT16)(next_random() & 7 ? 0xA000 | (next_random() & 0xFFF) : 0x200 | (next_random() & 0x1FF));
      tms32025_use_jit(&pair[1].dsp, true);
      used_it += pair[1].dsp.jit != NULL;
      for (i = 0; i < 40; i++)
      {
         tms32025_t *a     = &pair[0].dsp;
         tms32025_t *b     = &pair[1].dsp;
         const int clocks  = 1 + (int)(next_random() % (i & 1 ? 60 : 3000));
         const bool irq    = (next_random() & 7) == 0;
         const UINT32 word = next_random();
         int used[2];

         for (k = 0; k < 2; k++)
         {
            tms32025_t *c = &pair[k].dsp;
            if (irq)
               tms32025_interrupt(c, TMS32025_INT0);
            if (i % 8 == 7)
            {
               code[k][word & 0xFFF] = 0x5500;
               tms32025_program_written(c, 0x8000 | (word & 0xFFF));
            }
            used[k] = tms32025_run(c, clocks);
         }
         /* What is only for the instruction that is being done */
         b->old_acc  = a->old_acc;
         b->alu      = a->alu;
         b->address  = a->address;
         b->external = a->external;
         b->opcode   = a->opcode;
         b->ppc      = a->ppc;
         b->pfc      = a->pfc;
         if (     used[0] != used[1] || pair[0].written != pair[1].written || memcmp(a, b, offsetof(tms32025_t, bus))
               || memcmp(pair[0].ram, pair[1].ram, sizeof(pair[0].ram)) || memcmp(code[0], code[1], sizeof(code[0])))
         {
            printf("The DSP's recompiler is wrong: %u %u, at %X and %X\n", run, i, (unsigned)a->pc, (unsigned)b->pc);
            failures++;
            tms32025_free(b);
            return;
         }
         if (a->dead)
         {
            a->dead  = b->dead = 0;
            a->pc    = b->pc   = (UINT16)(0x8000 | (word & 0xFFF));
         }
      }
      tms32025_free(&pair[1].dsp);
   }
   printf("The DSP's recompiler was %s.\n", used_it ? "tested" : "not there");
}

/******************************************************************************
 The Machine
******************************************************************************/

#define PIXEL(x, y) picture[(y) * NAMCO21_WIDTH + (x)]
static UINT32 picture[NAMCO21_WIDTH * NAMCO21_HEIGHT];
static UINT16 programs[2][0x400], dsp_code[0x1000];
static UINT8 sound_code[0x4000], texels[0x200];
static unsigned at;

size_t rom_set_region_size(const rom_set_t *set, const char *region)
{
   (void)set;
   return !strcmp(region, "audiocpu") ? sizeof(sound_code) : !strcmp(region, "c67") ? sizeof(dsp_code) : 0;
}

bool rom_set_load_region(rom_set_t *set, const char *region, void *dest, size_t capacity, size_t word, bool needed)
{
   const UINT16 *words = !strcmp(region, "maincpu") ? programs[0] : !strcmp(region, "slave") ? programs[1] : !strcmp(region, "c67") ? dsp_code : NULL;
   size_t i;

   (void)set;
   (void)word;
   (void)needed;
   if (words)
      for (i = 0; i < (words == dsp_code ? ARRAY_SIZE(dsp_code) : ARRAY_SIZE(programs[0])); i++)
      {
         ((UINT8 *)dest)[i * 2]     = (UINT8)(words[i] >> 8);
         ((UINT8 *)dest)[i * 2 + 1] = (UINT8)words[i];
      }
   else if (!strcmp(region, "audiocpu"))
      memcpy(dest, sound_code, sizeof(sound_code));
   else if (!strcmp(region, "sprite"))
      memcpy(dest, texels, sizeof(texels));
   CHECK(capacity >= 0x2000);
   return true;
}

static void add_words(int cpu, unsigned count, unsigned a, unsigned b, unsigned c, unsigned d)
{
   const unsigned words[4] = { a, b, c, d };
   unsigned i;
   for (i = 0; i < count; i++)
      programs[cpu][at++] = (UINT16)words[i];
}

static void sound_write_code(unsigned reg, unsigned data)
{
   static const UINT8 instructions[] = { 0x86, 0, 0xB7, 0x40, 0x00, 0x86, 0, 0xB7, 0x40, 0x01, 0xF6, 0x40, 0x01, 0x2B, 0xFB };
   memcpy(&sound_code[at], instructions, sizeof(instructions));
   sound_code[at + 1] = (UINT8)reg;
   sound_code[at + 6] = (UINT8)data;
   at                += sizeof(instructions);
}

/* The DSP sends these words to a port */
static void send_code(UINT16 *code, unsigned port, const UINT16 *words, unsigned count)
{
   while (count--)
   {
      code[at++] = 0xD001;                             /* LALK */
      code[at++] = *words++;
      code[at++] = 0x6060;                             /* SACL 60 */
      code[at++] = (UINT16)(0xE060 | port << 8);       /* OUT 60 */
   }
}

static void make_corners(UINT16 *words, int left, int top, int right, int bottom, int depth)
{
   int i;
   for (i = 0; i < 4; i++)
   {
      words[i * 3]     = (UINT16)((i == 1 || i == 2 ? left : right) - NAMCO21_WIDTH / 2);
      words[i * 3 + 1] = (UINT16)((i >= 2 ? bottom : top) - NAMCO21_HEIGHT / 2);
      words[i * 3 + 2] = (UINT16)depth;
   }
}

static void set_colour(namco21_t *m, unsigned pen, UINT32 rgb)
{
   write_word(m, SLAVE, 0x740000 + pen * 2, rgb >> 8, 0xFFFF);
   write_word(m, SLAVE, 0x750000 + pen * 2, rgb & 0xFF, 0xFF);
}

static namco21_t *start(const char *name)
{
   game_t game;
   namco21_t *m;

   memset(&game, 0, sizeof(game));
   strcpy(game.name, name);
   strcpy(game.stepping, "S21");
   CHECK(namco21_is_for(&game));
   m = namco21_create(&config);
   CHECK(m && namco21_load(m, &game, NULL));
   namco21_reset(m);
   namco21_set_picture(m, picture, NAMCO21_WIDTH * sizeof(*picture));
   return m;
}

static void make_programs(void)
{
   UINT16 words[16];
   int cpu;
   unsigned i;

   /* Both count the vertical blanking, the master in its RAM and the slave where the other sees it. The master
    * lets the others go. */
   for (cpu = 0; cpu < 2; cpu++)
   {
      at = 0;
      add_words(cpu, 4, cpu ? 0x0014 : 0x0011, 0x0000, 0, 0x100);
      at = 0x70 / 2;
      add_words(cpu, 2, 0, 0x200, 0, 0);
      at = 0x100 / 2;
      add_words(cpu, 4, 0x33FC, 0x0004, 0x001C, 0xE000);         /* MOVE.W #4, 1CE000 */
      if (!cpu)
      {
         add_words(cpu, 4, 0x33FC, 0x0040, 0x0076, 0x0000);
         add_words(cpu, 4, 0x33FC, 0x0001, 0x001E, 0x4000);
         add_words(cpu, 4, 0x33FC, 0x0001, 0x001E, 0x2000);
      }
      add_words(cpu, 3, 0x46FC, 0x2000, 0x60FE, 0);              /* MOVE #2000, SR; BRA to itself */
      at = 0x200 / 2;
      add_words(cpu, 3, 0x52B9, cpu ? 0x0090 : 0x0010, 0x0000, 0);     /* ADDQ.L #1 */
      add_words(cpu, 1, 0x4E73, 0, 0, 0);                        /* RTE */
   }

   /* The master sends a quad itself when it is told to begin, and a slave one that is in the point RAM */
   dsp_code[0] = 0xFF80;
   dsp_code[1] = 0x20;
   dsp_code[2] = 0xFF80;
   dsp_code[3] = 0x40;
   at = 0x20;
   dsp_code[at++] = 0xC800;                            /* LDPK 0 */
   dsp_code[at++] = 0x8F60;                            /* IN 60, F */
   dsp_code[at++] = 0x2060;                            /* LAC 60 */
   dsp_code[at++] = 0xF580;                            /* BNZ */
   dsp_code[at++] = 0x100;
   dsp_code[at++] = 0xCA01;                            /* LACK 1, SACL IMR, EINT, B to itself */
   dsp_code[at++] = 0x6004;
   dsp_code[at++] = 0xCE00;
   dsp_code[at]   = 0xFF80;
   dsp_code[at + 1] = (UINT16)at;
   at = 0x40;
   words[0] = 0;
   send_code(dsp_code, 0xB, words, 1);
   words[0] = 0x8000 | 0x200 | 0x11;
   make_corners(&words[1], 100, 50, 200, 150, 400);
   send_code(dsp_code, 0xC, words, 13);
   words[0] = 1;
   send_code(dsp_code, 0xB, words, 1);
   dsp_code[at++] = 0xCE00;
   dsp_code[at]   = 0xFF80;
   dsp_code[at + 1] = (UINT16)at;
   at = 0x100;
   words[0] = 13;
   words[1] = 2;                                       /* the number of the quad */
   make_corners(&words[2], 150, 100, 250, 200, 40);
   send_code(dsp_code, 0x0, words, 14);
   dsp_code[at]   = 0xFF80;
   dsp_code[at + 1] = (UINT16)at;

   /* An A of 440 Hz, and then it counts */
   at = 0;
   sound_write_code(0x20, 0xC7);
   sound_write_code(0x28, 0x4A);
   for (i = 0; i < 4; i++)
   {
      sound_write_code(0x40 + i * 8, 0x01);
      sound_write_code(0x60 + i * 8, i ? 0x7F : 0x00);
      sound_write_code(0x80 + i * 8, 0x1F);
      sound_write_code(0xE0 + i * 8, 0x0F);
   }
   sound_write_code(0x08, 0x78);
   sound_code[at++] = 0x7C;                            /* INC 8000 */
   sound_code[at++] = 0x80;
   sound_code[at++] = 0x00;
   sound_code[at++] = 0x20;                            /* BRA */
   sound_code[at++] = 0xFB;
   sound_code[0x3FFE] = 0xC0;
   memset(&texels[0x100], 5, 0x100);                   /* the first tile is shadow */
}

static void put_sprite_there(namco21_t *m, unsigned number, unsigned tile, unsigned priority, int x, int y)
{
   UINT16 *sprite = &m->sprite_ram[number * 8];

   sprite[0] = 0;
   sprite[1] = (UINT16)tile;
   sprite[2] = (UINT16)x;
   sprite[3] = (UINT16)(y + 0x20);
   sprite[4] = 32;                                     /* twice its size */
   sprite[5] = 32;
   sprite[6] = (UINT16)(priority << 4 | 2);
   m->sprite_ram[0x1000 + number] = (UINT16)number;
   m->sprite_ram[0x1201] = 0x3FF;                      /* the window */
   m->sprite_ram[0x1203] = 0x3FF;
   m->sprite_ram[0x2001] = 0x11;                       /* one tile */
}

static void test_machine(void)
{
   static INT16 audio[2 * 1000], again[2 * 1000];
   static const UINT8 quad[6] = { 0x80, 0x22, 0, 1, 2, 3 };
   unsigned rate, part, i, crossings = 0;
   int before = 0, loudest = 0;
   blockfile_t file;
   namco21_t *m, *other;
   UINT32 seen, count;

   make_programs();
   m = start("starblad");
   namco21_audio_rate(m, namco21_frame_rate(m), &rate, &part);
   CHECK(rate / part == 55930);
   namco21_audio_rate(m, 60000000, &rate, &part);
   CHECK(rate / part == 55986);
   set_colour(m, 0xFF, 0x010203);                      /* the background */
   set_colour(m, 0x3E11, 0x204060);                    /* the master's: as near as it can be */
   set_colour(m, 0x3F22, 0x800000);
   for (i = 0; i < 6; i++)
      m->point_ram[12 + i] = quad[i];
   for (i = 1; i <= 5; i++)
   {
      namco21_run_frame(m, false, audio, 933);
      if (m->state.dsps_run)
         start_dsps(m);
   }
   CHECK((m->ram[0][0] << 16 | m->ram[0][1]) == 4);    /* the last is not taken yet */
   CHECK((m->shared_ram[0] << 16 | m->shared_ram[1]) == 4);
   CHECK(m->sound_ram[0] != 0);
   CHECK(m->video->count[m->video->seen] == 2 && !m->video->count[m->video->seen ^ 1]);
   CHECK(PIXEL(0, 0) == 0x010203);
   CHECK(PIXEL(100, 50) == 0x204060 && PIXEL(199, 149) == 0x800000 && PIXEL(199, 99) == 0x204060 && PIXEL(99, 50) == 0x010203
         && PIXEL(100, 49) == 0x010203);
   CHECK(PIXEL(150, 100) == 0x800000 && PIXEL(249, 199) == 0x800000 && PIXEL(250, 199) == 0x010203 && PIXEL(249, 200) == 0x010203);

   /* A sprite in front, one behind, and one that is a shadow */
   set_colour(m, 0x1D05, 0x00FF00);
   set_colour(m, 0x4000 | 0x1E11, 0x102030);
   put_sprite_there(m, 0, 1, 3, 110, 60);
   put_sprite_there(m, 1, 1, 2, 90, 100);
   put_sprite_there(m, 2, 0, 3, 150, 60);
   m->sprite_ram[0x1002] |= 0x100;
   namco21_run_frame(m, false, audio, 933);
   CHECK(PIXEL(110, 60) == 0x00FF00 && PIXEL(141, 91) == 0x00FF00 && PIXEL(142, 91) == 0x204060 && PIXEL(109, 60) == 0x204060);
   CHECK(PIXEL(90, 100) == 0x00FF00 && PIXEL(99, 131) == 0x00FF00 && PIXEL(100, 110) == 0x204060);
   CHECK(PIXEL(150, 60) == 0x102030 && PIXEL(181, 91) == 0x102030);

   /* The tone */
   for (i = 0; i < 60; i++)
   {
      unsigned k;
      namco21_run_frame(m, false, audio, 933);
      for (k = 0; k < 933; k++)
      {
         CHECK(audio[k * 2] == audio[k * 2 + 1]);
         loudest    = MAX(loudest, audio[k * 2]);
         crossings += before < 0 && audio[k * 2] >= 0;
         before     = audio[k * 2];
      }
   }
   CHECK(crossings >= 438 && crossings <= 443);
   CHECK(loudest > 2300 && loudest < 2500);            /* 0.3 of 8100 */

   /* A state goes on in another machine */
   begin_save(&file);
   namco21_save_state(m, &file);
   begin_load(&file);
   other = start("starblad");
   namco21_load_state(other, &file);
   for (i = 0; i < 10; i++)
   {
      namco21_run_frame(m, false, audio, 933);
      seen = PIXEL(150, 60);
      memset(picture, 0, sizeof(picture));
      namco21_run_frame(other, false, again, 933);
      CHECK(!memcmp(audio, again, 933 * 4) && PIXEL(150, 60) == seen && PIXEL(150, 100) == 0x800000);
   }
   namco21_free(other);

   /* Without a picture it goes on too */
   count = m->ram[0][1];
   namco21_set_picture(m, NULL, 0);
   namco21_run_frame(m, false, audio, 933);
   CHECK(m->ram[0][1] == count + 1 && !gpu_pictures);
   namco21_use_gpu(m);
   namco21_attach_renderers(m, m, NULL);
   namco21_run_frame(m, false, audio, 933);
   namco21_run_frame(m, true, audio, 933);
   CHECK(gpu_pictures == 1 && m->scene.video == m->video && m->scene.enabled);
   namco21_free(m);
}

/* A list of the master with one model of two parts, and what the slaves are sent of it */
static void test_transfer(void)
{
   static const UINT16 list[]     = { 2, 0x11, 0x22, 5, 2, 0x33, 0x44, 0xFFFF, 0x8010 + 7 };
   static const UINT16 expected[] =
   {
      3, 0x11, 0x22,
      0, 3, 0x33, 0x44, 0, 4, 0x101, 0x102, 0x103,
      0, 3, 0x33, 0x44, 0, 5, 0x201, 0x202, 0x203, 0x204
   };
   namco21_t *m = start("starblad");
   unsigned i;

   memcpy(&m->dsp_ram[0x10], list, sizeof(list));
   m->points[5]     = 0x40;                            /* where the parts are */
   m->points[0x40]  = 0x100;
   m->points[0x41]  = 0x300;
   m->points[0x42]  = 0x200;
   m->points[0x43]  = 0xFFFFFF;
   for (i = 0; i < 5; i++)
   {
      m->points[0x100 + i] = i ? 0x100 + i : 3;
      m->points[0x200 + i] = i ? 0x200 + i : 4;
   }
   m->points[0x300] = 2;                               /* nothing */
   master_write_io(m, 2, 0x8010);
   CHECK(m->state.queued == ARRAY_SIZE(expected) && m->state.list_address == 0x8017);
   CHECK(!memcmp(m->state.queue, expected, sizeof(expected)));
   /* It goes on where the master changes the jump */
   m->dsp_ram[0x20] = 5;
   m->dsp_ram[0x21] = 1;
   m->dsp_ram[0x22] = 0x55;
   m->dsp_ram[0x23] = 0xFFFF;
   m->dsp_ram[0x24] = 0x23;
   master_write_data(m, 0x8018, 0x20);
   CHECK(m->state.queued == ARRAY_SIZE(expected) + 17 && m->state.list_address == 0x23);
   CHECK(!slave_steady(m, 2) && slave_read_io(m, 2) == 1 && slave_read_io(m, 0) == 3 && slave_read_io(m, 2) == 1);
   namco21_free(m);
}

/* The DSP of Driver's Eyes gets its program from the master */
static void test_driver(void)
{
   static INT16 audio[2 * 1000];
   static UINT16 code[0x1000];
   UINT16 words[13];
   namco21_t *m = start("driveyes");
   unsigned i;

   memset(code, 0, sizeof(code));
   at         = 0;
   code[at++] = 0xC800;
   code[at++] = 0xC103;                                /* LARK AR1, 3 */
   words[0]   = 0x8033;
   make_corners(&words[1], 10, 20, 30, 40, 0x400);
   send_code(code, 0xA, words, 13);
   code[at]   = 0xFF80;
   code[at + 1] = (UINT16)at;
   set_colour(m, 0x3F33 - 0x100, 0x445566);
   set_colour(m, 0xFF, 0);
   for (i = 0; i < 0x1000; i++)
      write_word(m, MASTER, 0x280000 + i * 2, code[i], 0xFFFF);
   CHECK(m->state.dsps_run);
   namco21_run_frame(m, false, audio, 933);
   CHECK(m->video->count[m->video->seen ^ 1] == 1);
   write_word(m, MASTER, 0x380004, 1, 0xFFFF);
   namco21_run_frame(m, false, audio, 933);
   CHECK(PIXEL(10, 20) == 0x445566 && PIXEL(29, 39) == 0x445566 && PIXEL(30, 39) == 0);
   write_word(m, MASTER, 0x3C0000, 0x1234, 0xFFFF);
   CHECK(driver_read_data(m, 0x4000) == 0 && read_word(m, MASTER, 0x3C0000) == 0x1234);
   write_word(m, MASTER, 0x380004, 0, 0xFFFF);
   CHECK(driver_read_data(m, 0x4000) == 0x1234 && read_word(m, MASTER, 0x3C0000) == 0);
   namco21_free(m);
}

static UINT16 look_at(const namco21_t *m, int x, int y)
{
   return m->video->sprites[y * NAMCO21_WIDTH + x];
}

/* The bitmap of Winning Run, what the 68000s and the C65 have to do with it, and the mix with quads */
static void test_race(void)
{
   static const UINT8 pens[4] = { 0x00, 0x01, 0x45, 0xFF };
   static INT16 audio[2 * 1000];
   namco21_t *m = start("winrun91");
   unsigned rate, part, i;
   UINT16 words[12];

   CHECK(namco21_frame_rate(m) == 60000000);
   namco21_audio_rate(m, 60000000, &rate, &part);
   CHECK(rate / part == 55930);

   /* 16 pixels of each pen from the left on, in all lines that are seen */
   for (i = 0; i < 480 * 4; i++)
   {
      write_graphics(m, 0xC00000 + ((i / 4) * 512 + (i & 3) * 16) * 2, (UINT32)pens[i & 3] << 8 | 0xFF, 0xFFFF);
      write_graphics(m, 0xC00000 + ((i / 4) * 512 + (i & 3) * 16 + 8) * 2, (UINT32)pens[i & 3] << 8 | 0xFF, 0xFFFF);
   }
   write_graphics(m, 0xC00000 + 40 * 2, 0x5509, 0xFFFF);
   CHECK(m->bitmap[40] == 0x55 && m->bitmap[41] == 0x45 && m->bitmap[43] == 0x55 && read_graphics(m, 0xC00000 + 40 * 2) == 0x5509);
   write_graphics(m, 0x100000, 3, 0xFFFF);
   write_graphics(m, 0x410002, 0x100, 0xFF00);
   write_graphics(m, 0x1E2000, 2, 0xFFFF);

   /* Each part begins with the line that is for the top */
   m->is_seen     = true;
   m->line        = 100;
   write_graphics(m, 0xD00000, 16, 0xFFFF);
   m->line        = 200;
   write_graphics(m, 0xD00002, 0x3FF, 0xFFFF);
   m->line        = 300;
   write_graphics(m, 0x1E2000, 0, 0xFFFF);
   draw_bitmap(m, 300);
   CHECK(m->lines_drawn == 300);
   CHECK(look_at(m, 0, 50) == (0x300 | NAMCO21_QUAD_IS_DARKER) && look_at(m, 16, 99) == (0x301 | NAMCO21_QUAD_IS_SHADED));
   CHECK(look_at(m, 32, 0) == (0x1345 | NAMCO21_QUAD_IS_HIDDEN) && look_at(m, 48, 50) == 0x3FF && look_at(m, 47, 1) == (0x1345 | NAMCO21_QUAD_IS_HIDDEN));
   CHECK(look_at(m, 0, 100) == (0x301 | NAMCO21_QUAD_IS_SHADED) && look_at(m, 24, 100) == (0x1355 | NAMCO21_QUAD_IS_HIDDEN));
   CHECK(look_at(m, 0, 200) == NAMCO21_IS_BLACK && m->video->sprites[NAMCO21_SIDES + 200] == NAMCO21_IS_BLACK);
   CHECK(m->video->sprites[NAMCO21_SIDES + 99] == 0x3FF);

   /* What a quad does in each of those places, and in the other modes */
   make_corners(words, 0, 0, 100, 100, 0x400);
   namco21_video_add_quad(m->video, words, 0x8022);
   namco21_video_swap(m->video);
   write_graphics(m, 0x400000 + 0x2122 * 2, 0x1111, 0xFFFF);
   write_graphics(m, 0x400000 + 0x4122 * 2, 0x2222, 0xFFFF);
   write_graphics(m, 0x400000 + 0x6122 * 2, 0x3333, 0xFFFF);
   write_graphics(m, 0x400000 + 0x1345 * 2, 0x4444, 0xFFFF);
   write_graphics(m, 0x400000 + 0x03FF * 2, 0x5555, 0xFFFF);
   m->state.bitmap_place[0] = 0;
   m->state.bitmap_place[1] = 0;
   m->state.bitmap_on       = 1;
   m->lines_drawn           = 0;
   draw_bitmap(m, NAMCO21_HEIGHT);
   namco21_video_draw(m->video, picture, NAMCO21_WIDTH * sizeof(*picture), true);
   CHECK(PIXEL(5, 50) == 0x222200 && PIXEL(20, 50) == 0x333300 && PIXEL(36, 50) == 0x444400 && PIXEL(50, 50) == 0x111100);
   CHECK(PIXEL(200, 50) == 0 && PIXEL(50, 150) == 0x555500);
   write_graphics(m, 0x410002, 0x500, 0xFF00);
   m->lines_drawn           = 0;
   draw_bitmap(m, NAMCO21_HEIGHT);
   namco21_video_draw(m->video, picture, NAMCO21_WIDTH * sizeof(*picture), true);
   CHECK(PIXEL(5, 50) == 0x111100 && PIXEL(36, 50) == 0x111100 && PIXEL(36, 150) == 0x444400);
   write_graphics(m, 0x410002, 0x000, 0xFF00);
   m->lines_drawn           = 0;
   draw_bitmap(m, NAMCO21_HEIGHT);
   namco21_video_draw(m->video, picture, NAMCO21_WIDTH * sizeof(*picture), true);
   CHECK(PIXEL(36, 50) == 0x444400 && PIXEL(50, 50) == 0x555500);

   /* The interrupt is that many lines of 240 from here on, and only the third has it */
   m->line = 100;
   write_graphics(m, 0x1CA000, 5, 0xFFFF);
   write_graphics(m, 0xE0000C, ~10u, 0xFFFF);
   CHECK(m->state.position == 60);
   namco21_run_frame(m, false, audio, 932);
   CHECK(m->state.lines[GRAPHICS] == 1 << 5 && !(m->state.lines[SLAVE] >> 5 & 1));
   CHECK(read_graphics(m, 0x1E0000) == 1 && read_word(m, SLAVE, 0x1E0000) == 7);
   write_graphics(m, 0x1DA000, 0, 0xFFFF);
   CHECK(!m->state.lines[GRAPHICS]);

   /* RAM that is shared, and what is not there */
   write_graphics(m, 0x200010, 0x1234, 0xFFFF);
   CHECK(read_word(m, MASTER, 0x600010) == 0x1234 && read_word(m, SLAVE, 0x600010) == 0x1234);
   write_word(m, MASTER, 0x260000, 0x5678, 0xFFFF);
   CHECK(read_word(m, MASTER, 0x260000) == 0x5678 && !read_word(m, SLAVE, 0x260000) && !read_word(m, MASTER, 0xC00000));

   /* The converter of the C65 says that it is done until the value was read after that */
   m->analog[2]   = 0x5A;
   m->c65.pending = 0;
   c65_write(m, 0x10, 0x40 | 2 << 2);
   CHECK(c65_read(m, 0x11) == 0x5A && c65_read(m, 0x10) == (0x80 | 2 << 2) && c65_read(m, 0x11) == 0x5A && !(c65_read(m, 0x10) & 0x80));
   CHECK(!m->c65.pending);
   c65_write(m, 0x10, 0x60);
   CHECK(m->c65.pending == 1 << HD63705_ADC);
   namco21_free(m);
}

int main(void)
{
   config_set_bool(&config, "EmulateSound", true);
   config_set_int(&config, "SoundVolume", 100);
   check_hash("C68", run_c68(false), 0xD67E9524);
   check_hash("C68 with states", run_c68(true), 0xD67E9524);
   check_hash("C65", run_c65(false), 0x132B3450);
   check_hash("C65 with states", run_c65(true), 0x132B3450);
   check_hash("6809", run_6809(false), 0xF9963E1F);
   check_hash("6809 with states", run_6809(true), 0xF9963E1F);
   test_c140_precision();
   check_hash("C140", run_c140(false), 0xB4AE7B57);
   check_hash("C140 with states", run_c140(true), 0xB4AE7B57);
   check_hash("YM2151", run_ym2151(false), 0x7A141FD6);
   check_hash("YM2151 with states", run_ym2151(true), 0x7A141FD6);
   test_resampler();
   test_loops();
   test_recompiler();
   test_machine();
   test_transfer();
   test_driver();
   test_race();
   printf("namco21_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
