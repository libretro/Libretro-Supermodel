/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free 
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * system32_test.c
 *
 * The chips of the Sega System 32 with random programs, registers and lists, with and without states in between, and a board
 * that has such a program. The expected hashes are from when the V25, the V60, the RF5C68 and the picture had been compared
 * with their originals in Supermodel over many more of these, and games over thousands of frames: all of it was the same.
 *
 * All machines have to have these, for states and network play.
 */

#include <stdio.h>

#include "System32/System32.c"

#define CHECK(condition) do { if (!(condition)) { printf("line %d: %s\n", __LINE__, #condition); failures++; } } while (0)

static int failures;
static UINT32 seed;
static UINT32 hash;
static UINT8 state[8 << 20];
static config_t config;
static bool is_multi32;

static UINT32 next_random(void)
{
   seed ^= seed << 13;
   seed ^= seed >> 17;
   seed ^= seed << 5;
   return seed;
}

static void begin_hash(void)
{
   seed = 0x12345678;
   hash = 2166136261u;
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

static void begin_load(blockfile_t *file)
{
   size_t size;
   CHECK(blockfile_finish(file));
   size = file->offset;
   blockfile_open_read(file, state, size);
}

/******************************************************************************
 ROMs: the same for each region, in its own size
******************************************************************************/

size_t rom_set_region_size(const rom_set_t *set, const char *region)
{
   (void)set;
   if (!strcmp(region, "mcu"))
      return is_multi32 ? 0 : 0x10000;
   if (!strcmp(region, "pcm"))
      return is_multi32 ? 0x200000 : 0;
   if (!strcmp(region, "eeprom"))
      return 0x80;
   if (!strcmp(region, "maincpu_data"))
      return 0;
   return !strcmp(region, "sprites") ? 0x500000 : !strcmp(region, "tiles") ? 0x180000 : 0x100000;
}

bool rom_set_load_region(rom_set_t *set, const char *name, void *dest, size_t capacity, size_t word, bool needed)
{
   const size_t size = MIN(rom_set_region_size(set, name), capacity);
   size_t i;

   (void)word;
   (void)needed;
   for (i = 0; i < size; i++)
      ((UINT8 *)dest)[i] = (UINT8)(next_random() >> 9);
   return true;
}

/******************************************************************************
 The RF5C68
******************************************************************************/

static UINT32 run_rf5c68(bool with_states)
{
   static rf5c68_t chip;
   static INT32 samples[2][400];
   int i;
   unsigned k;

   begin_hash();
   memset(&chip, 0, sizeof(chip));
   rf5c68_init(&chip);
   for (i = 0; i < 20000; i++)
   {
      const bool is_register = (next_random() & 3) == 0;
      const unsigned offset  = is_register ? next_random() % 9 : 0x1000 | (next_random() & 0xFFF);
      const unsigned count   = i & 15 ? next_random() % 4 : next_random() % 400;
      UINT8 data             = (UINT8)next_random();

      if (is_register && offset == 7)    /* mostly on */
         data |= 0x80;
      rf5c68_write(&chip, offset, data);
      rf5c68_generate(&chip, samples[0], samples[1], count);
      for (k = 0; k < count; k++)
      {
         add_to_hash((UINT32)samples[0][k]);
         add_to_hash((UINT32)samples[1][k]);
      }
      if (with_states && i % 1000 == 999)
      {
         blockfile_t file;

         blockfile_open_write(&file, state, sizeof(state));
         rf5c68_save_state(&chip, &file, "RF5C68");
         memset(&chip, 0x55, sizeof(chip));
         begin_load(&file);
         rf5c68_load_state(&chip, &file, "RF5C68");
      }
   }
   return hash;
}

/******************************************************************************
 The CPUs
******************************************************************************/

static UINT8 code[0x10000], ram[0x10000];

static UINT8 get(void *object, UINT32 addr)
{
   (void)object;
   return ram[addr & 0xFFFF];
}

static UINT16 get16(void *object, UINT32 addr)
{
   (void)object;
   return get_word(&ram[addr & 0xFFFE]);
}

static void put(void *object, UINT32 addr, UINT8 data)
{
   (void)object;
   ram[addr & 0xFFFF] = data;
   add_to_hash(addr << 8 | data);
}

static void put16(void *object, UINT32 addr, UINT16 data)
{
   put(object, addr, (UINT8)data);
   put(object, addr + 1, (UINT8)(data >> 8));
}

static int give_vector(void *object)
{
   (void)object;
   return 0x40;
}

static void randomize(void)
{
   int i;

   for (i = 0; i < 0x10000; i++)
   {
      code[i] = (UINT8)(next_random() >> 11);
      ram[i]  = (UINT8)(next_random() >> 11);
   }
}

static UINT32 run_v25(bool with_states)
{
   static v25_t cpu;
   static UINT8 opcodes[256];
   bus_t bus;
   int i, k;

   begin_hash();
   bus_init(&bus, NULL);
   bus.read8     = get;
   bus.write8    = put;
   bus.io_read8  = get;
   bus.io_write8 = put;
   for (i = 0; i < 200; i++)
   {
      if (i % 10 == 0)
      {
         randomize();
         for (k = 0; k < 256; k++)
            opcodes[k] = (UINT8)k;
         v25_init(&cpu, &bus, i % 20 ? opcodes : NULL);
         cpu.pages[0]  = code;
         cpu.pages[15] = code;
         v25_reset(&cpu);
      }
      v25_run(&cpu, 200 + (int)(next_random() & 0x3FF));
      if ((next_random() & 7) == 0)
         v25_set_line(&cpu, (enum v25_line)(next_random() % 5), next_random() & 1);
      add_to_hash(v25_get_pc(&cpu));
      if (with_states && i % 7 == 3)
      {
         blockfile_t file;

         blockfile_open_write(&file, state, sizeof(state));
         v25_save_state(&cpu, &file, "V25");
         v25_reset(&cpu);
         begin_load(&file);
         v25_load_state(&cpu, &file, "V25");
      }
   }
   return hash;
}

/* With the clocks of a System 32 */
static UINT32 run_v60_timed(bool with_states)
{
   static const UINT8 clocks[2][16] =
   {
      { 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 4, 4, 4 }, { 3, 5, 4, 3, 5, 4, 3, 5, 4, 3, 5, 4, 3, 5, 4, 3 }
   };
   bus_t bus;
   int i;
   unsigned k;

   begin_hash();
   bus_init(&bus, NULL);
   bus.read8   = get;
   bus.read16  = get16;
   bus.write8  = put;
   bus.write16 = put16;
   for (i = 0; i < 600; i++)
   {
      if (i % 6 == 0)
      {
         randomize();
         v60_init(&bus, NULL, give_vector, NULL);
         v60_set_fetch_region(0xFF0000, 0x10000, code);
         v60_set_bus_clocks(clocks[i / 6 & 1]);
         v60_reset();
         v60_set_irq(false);
         v60_set_register(32, 0xFF0000 | (next_random() & 0xFFFF));
         for (k = 0; k < 32; k++)
            v60_set_register(k, next_random() & 0xFFFF);
      }
      add_to_hash((UINT32)v60_run(100 + (int)(next_random() & 0x3FF)));
      for (k = 0; k < 34; k++)
         add_to_hash(v60_get_register(k));
      if (with_states)
      {
         blockfile_t file;

         blockfile_open_write(&file, state, sizeof(state));
         v60_save_state(&file, "V60");
         v60_reset();
         begin_load(&file);
         v60_load_state(&file, "V60");
      }
   }
   v60_init(&bus, NULL, give_vector, NULL);
   return hash;
}

/* Two of them in turns are as one after the other */
static void test_two_v60(void)
{
   static UINT32 pcs[2][50];
   void *other = calloc(1, v60_get_size());
   bus_t bus;
   int i, k;

   begin_hash();
   randomize();
   bus_init(&bus, NULL);
   bus.read8  = get;
   bus.read16 = get16;
   for (k = 0; k < 4; k++)
   {
      if (k < 2 || k == 2)
         v60_init(&bus, NULL, give_vector, NULL);
      if (k == 3)
         break;
      v60_set_fetch_region(0xFF0000, 0x10000, code);
      v60_reset();
      v60_set_register(32, k & 1 ? 0xFF1230 : 0xFF5670);
      if (k < 2)
         for (i = 0; i < 50; i++)
         {
            v60_run(100);
            pcs[k][i] = v60_get_pc();
         }
   }
   v60_set_fetch_region(0xFF0000, 0x10000, code);
   v60_reset();
   v60_set_register(32, 0xFF5670);
   v60_exchange(other);
   v60_init(&bus, NULL, give_vector, NULL);
   v60_set_fetch_region(0xFF0000, 0x10000, code);
   v60_reset();
   v60_set_register(32, 0xFF1230);
   v60_exchange(other);
   for (i = 0; i < 50; i++)
   {
      v60_run(100);
      CHECK(v60_get_pc() == pcs[0][i]);
      v60_exchange(other);
      v60_run(100);
      CHECK(v60_get_pc() == pcs[1][i]);
      v60_exchange(other);
   }
   free(other);
}

/******************************************************************************
 The EEPROM with its times
******************************************************************************/

static UINT64 now;

static UINT64 tell_time(void *object)
{
   (void)object;
   return now;
}

static void send(eeprom_t *eeprom, UINT32 bits, int count)
{
   while (count--)
   {
      eeprom_write(eeprom, 1, 0, bits >> count & 1);
      eeprom_write(eeprom, 1, 1, bits >> count & 1);
   }
}

static UINT32 receive(eeprom_t *eeprom, int count)
{
   UINT32 bits = 0;

   while (count--)
   {
      eeprom_write(eeprom, 1, 0, 0);
      eeprom_write(eeprom, 1, 1, 0);
      bits = bits << 1 | eeprom_read(eeprom);
   }
   return bits;
}

static void test_eeprom(void)
{
   eeprom_times_t times;
   eeprom_t eeprom;

   times.clock     = tell_time;
   times.object    = NULL;
   times.write     = 100;
   times.write_all = 400;
   times.erase     = 50;
   times.erase_all = 400;
   now             = 1000;
   eeprom_init(&eeprom);
   eeprom.times    = &times;
   eeprom_write(&eeprom, 0, 0, 0);
   CHECK(eeprom_read(&eeprom) == 1);     /* nobody drives it */
   send(&eeprom, 0x13, 9);               /* not locked any more */
   eeprom_write(&eeprom, 0, 0, 0);
   send(&eeprom, 0x145, 9);              /* 5 */
   send(&eeprom, 0xA5C3, 16);
   CHECK(eeprom.regs[5] == 0xA5C3 && eeprom_read(&eeprom) == 1);
   eeprom_write(&eeprom, 0, 0, 0);
   eeprom_write(&eeprom, 1, 0, 0);
   CHECK(eeprom_read(&eeprom) == 0);     /* busy */
   send(&eeprom, 0x185, 9);              /* and it does not see this */
   CHECK(eeprom.receiving);
   now += 100;
   eeprom_write(&eeprom, 0, 0, 0);
   eeprom_write(&eeprom, 1, 0, 0);
   CHECK(eeprom_read(&eeprom) == 1);
   send(&eeprom, 0x185, 9);
   CHECK(!eeprom.receiving && eeprom_read(&eeprom) == 0);
   CHECK(receive(&eeprom, 16) == 0xA5C3);
   CHECK(receive(&eeprom, 16) == 0);     /* not the next word */
   CHECK(receive(&eeprom, 4) == 15);
   eeprom_write(&eeprom, 0, 0, 0);
   send(&eeprom, 0x1C5, 9);
   CHECK(eeprom.regs[5] == 0xFFFF);
   eeprom_write(&eeprom, 0, 0, 0);
   eeprom_write(&eeprom, 1, 0, 0);
   now += 49;
   CHECK(eeprom_read(&eeprom) == 0);
   now++;
   CHECK(eeprom_read(&eeprom) == 1);
}

/******************************************************************************
 The picture
******************************************************************************/

#define SCALE 3
static UINT32 picture[SYSTEM32_HEIGHT * SCALE][SYSTEM32_MAX_WIDTH * 2 * SCALE];

/* Sprites, windows, jumps, and one that waits for itself */
static void make_list(UINT16 *list)
{
   unsigned at = 0;

   while (at < 100)
   {
      UINT16 *entry       = &list[at * 8];
      const unsigned kind = next_random() % 20;
      int i;

      for (i = 0; i < 8; i++)
         entry[i]         = (UINT16)(next_random() >> 7);
      if (kind < 16)
      {
         entry[0]        &= 0x3FFF;
         if (kind & 3)
            entry[0]     &= (UINT16)~0x2C00;
         entry[2]        &= 0xF07F;
         entry[3]        &= 0xFC7F;
         entry[4]         = (UINT16)(next_random() % 250);
         entry[5]         = (UINT16)(next_random() % 420);
      }
      else if (kind < 18)
      {
         entry[0]         = (UINT16)(0x4000 | (next_random() & 0x3000) | (next_random() & 0x3F));
         entry[1]         = (UINT16)(120 + (next_random() & 0x7F));
         entry[2]        &= 0x7F;
         entry[3]         = (UINT16)(200 + (next_random() & 0xFF));
         for (i = 4; i < 8; i++)
            entry[i]     &= 0xFF;
      }
      else if (kind == 18)
      {
         entry[0]         = (UINT16)(0xA000 | (at + 1));
         entry[1]        &= 15;
         entry[2]        &= 15;
      }
      else if (at > 50)
         entry[0]         = (UINT16)(0x8000 | at);
      at++;
   }
   list[at * 8]           = 0xC000;
}

static void randomize_picture(system32_board_t *b)
{
   UINT16 *regs     = &b->video_ram[0xFF80];
   const int count  = b->machine->multi32 ? 2 : 1;
   unsigned i;
   int k;

   for (i = 0; i < SYSTEM32_VIDEO_WORDS; i++)
      b->video_ram[i] = (UINT16)(next_random() >> 5);
   regs[1]         &= 0x803F;
   if (next_random() & 3)
      regs[1]      &= 0xFFC0;
   regs[0x47]      &= 0xFF00;
   for (i = 0; i < 5; i++)
   {
      regs[0x31 + i * 4] &= 0x3F;
      regs[0x33 + i * 4] |= 0x80;
   }
   for (k = 0; k < count; k++)
   {
      for (i = 0; i < SYSTEM32_COLOURS; i++)
         b->palette[k][i]  = (UINT16)(next_random() >> 5);
      for (i = 0; i < SYSTEM32_MIXER_WORDS; i++)
         b->mixer[k][i]    = (UINT16)(next_random() >> 5);
      if (next_random() & 1)
         memset(&b->mixer[k][0x20], 0, 6 * sizeof(UINT16));
      b->state.display_on[k] = 1;
   }
   make_list(b->sprite_ram);
   for (i = 0; i < 8; i++)
      system32_video_write_control(&b->video, i, (UINT8)(i == 3 ? 0 : i == 0 ? 3 : next_random() >> 6));
}

/* The program is random and comes to an end soon. What it would do is done here. */
static UINT32 run_board(const char *name, const char *stepping, int scale, bool with_states)
{
   game_t game;
   system32_t *m;
   INT16 audio[950 * 2];
   int frame, i, k, x, y;

   begin_hash();
   is_multi32 = !strcmp(stepping, "M32");
   memset(&game, 0, sizeof(game));
   strlcpy(game.name, name, sizeof(game.name));
   strlcpy(game.stepping, stepping, sizeof(game.stepping));
   game.netboard_present = true;
   m          = system32_create(&config, &game);
   CHECK(m && system32_load(m, NULL));
   system32_set_scale(m, scale);
   CHECK(m->scale == scale);
   system32_reset(m);
   for (frame = 0; frame < 24; frame++)
   {
      if (scale > 1 && frame == 20)      /* an option can change while it runs */
         system32_set_scale(m, 1);
      system32_set_picture(m, picture, sizeof(picture[0]));
      for (k = 0; k < 2 && m->boards[k]; k++)
      {
         system32_board_t *b = m->boards[k];

         randomize_picture(b);
         b->state.sound_held = 0;
         for (i = 0; i < 400; i++)
         {
            sound_write_port(b, 0x80 | (next_random() & 0x13), (UINT8)(next_random() >> 9));
            sound_write(b, 0xC000 | (next_random() & (i & 1 ? 0x1FFF : 7)), (UINT8)(next_random() >> 9));
            write8(b, next_random() & 0xFFFFFF, (UINT8)(next_random() >> 9));
            add_to_hash(read16(b, next_random() & 0xFFFFFE));
         }
         /* These stay as they are */
         b->state.display_on[0] = 1;
         b->video_ram[0xFF80]  &= 0x7FFF;
      }
      system32_run_frame(m, audio, 900);
      for (y = 0; y < SYSTEM32_HEIGHT * m->scale; y++)
         for (x = 0; x < (int)(m->width * system32_screens(m)) * m->scale; x++)
            add_to_hash(picture[y][x]);
      for (i = 0; i < 1800; i++)
         add_to_hash((UINT32)(INT32)audio[i]);
      if (with_states && frame % 5 == 2)
      {
         blockfile_t file;

         blockfile_open_write(&file, state, sizeof(state));
         system32_save_state(m, &file);
         system32_reset(m);
         for (k = 0; k < 2 && m->boards[k]; k++)
            memset(m->boards[k]->memory, 0x77, m->boards[k]->memory_size);
         begin_load(&file);
         system32_load_state(m, &file);
      }
   }
   system32_free(m);
   return hash;
}

/******************************************************************************
 The communication board, alone
******************************************************************************/

static void test_link(void)
{
   static const struct { const char *name; UINT8 role_at, role, linked, id, machines, ready; unsigned part, place; } games[] =
   {
      { "radr", 2, 1, 4, 1, 0, 3, 0x480, 0x80 }, { "orunners", 2, 1, 4, 1, 0, 3, 0x710, 0x10 }, { "f1lap", 1, 1, 0, 2, 3, 4, 0x10, 0xF0 }
   };
   static system32_comm_t comm;
   unsigned i;
   int frames;

   CHECK(!system32_comm_family("radm", "") && !strcmp(system32_comm_family("orunnersj", "orunners"), "orunners"));
   for (i = 0; i < ARRAY_SIZE(games); i++)
   {
      memset(&comm, 0, sizeof(comm));
      system32_comm_connect(&comm, system32_comm_family(games[i].name, ""), 1);
      system32_comm_reset(&comm);
      CHECK(system32_comm_read(&comm, 0) == 0xFE);
      comm.state.ram[games[i].role_at] = games[i].role;
      if (i == 1)
         memcpy(comm.state.ram, "V70", 3);
      comm.state.ram[games[i].role_at] = games[i].role;
      system32_comm_write(&comm, 0, 1);
      CHECK(system32_comm_read(&comm, 0) == 0xFF);
      for (frames = 0; frames < 400 && comm.state.linked != 1; frames++)
         system32_comm_run(&comm);
      CHECK(frames > 200 && frames < 300);
      CHECK(comm.state.ram[games[i].linked] == 1 && comm.state.ram[games[i].id] == 1 && comm.state.ram[games[i].machines] == 1);
      comm.state.ram[games[i].part]      = 0x5A;
      comm.state.ram[games[i].ready]     = 1;
      system32_comm_run(&comm);
      CHECK(comm.state.ram[games[i].place] == 0x5A && !comm.state.ram[games[i].ready]);
   }
   /* The greeting */
   memset(&comm, 0, sizeof(comm));
   system32_comm_connect(&comm, "orunners", 1);
   system32_comm_reset(&comm);
   memcpy(comm.state.ram, "V70", 3);
   system32_comm_write(&comm, 0, 1);
   CHECK(!memcmp(&comm.state.ram[8], "Z80", 3));
}

int main(void)
{
   config_set_bool(&config, "EmulateSound", true);
   config_set_int(&config, "SoundVolume", 100);
   check_hash("RF5C68", run_rf5c68(false), 0xDB98F4FD);
   check_hash("RF5C68 with states", run_rf5c68(true), 0xDB98F4FD);
   check_hash("V25", run_v25(false), 0x4A4F848C);
   check_hash("V25 with states", run_v25(true), 0x4A4F848C);
   check_hash("V60", run_v60_timed(false), 0x66D121CF);
   check_hash("V60 with states", run_v60_timed(true), 0x66D121CF);
   test_two_v60();
   test_eeprom();
   check_hash("System 32", run_board("ga2", "S32", 1, false), 0x19B7266E);
   check_hash("System 32 with states", run_board("ga2", "S32", 1, true), 0x19B7266E);
   check_hash("two boards", run_board("f1en", "S32", 1, false), 0xDC00418F);
   check_hash("two boards with states", run_board("f1en", "S32", 1, true), 0xDC00418F);
   check_hash("System Multi 32", run_board("scross", "M32", 1, false), 0x5972A89F);
   check_hash("System Multi 32 with states", run_board("scross", "M32", 1, true), 0x5972A89F);
   check_hash("System 32, larger", run_board("ga2", "S32", SCALE, false), 0x04E0EB96);
   check_hash("two boards, larger, with states", run_board("f1en", "S32", SCALE, true), 0x6A1572CF);
   config_set_bool(&config, "MultiThreaded", true);
   check_hash("System 32, larger, with threads and states", run_board("ga2", "S32", SCALE, true), 0x04E0EB96);
   check_hash("two boards, larger, with threads", run_board("f1en", "S32", SCALE, false), 0x6A1572CF);
   check_hash("System Multi 32, larger, with threads and states", run_board("scross", "M32", SCALE, true), 0xAE6E1477);
   test_link();
   printf("system32_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
