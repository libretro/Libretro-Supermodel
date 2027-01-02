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
 * Namco21.c
 *
 * The Namco System 21: see Namco21.h.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, David Haywood, R. Belmont and others), with
 * the corrections of Supermodel's port of it. Portions Copyright (c) the authors of those parts of MAME, used under
 * the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * What both 68000s have at which address:
 *
 *    200000   RAM of the master DSP, 64 KB       760000   video on or off
 *    400000   control of the point RAM           800000   data ROM, 1 MB
 *    440000   the point RAM, through a port      900000   RAM that both have, 64 KB
 *    480000   depth cue, two banks of 1 KB       A00000   RAM that the C68 and the 6809 have too, 2 KB
 *    700000   sprite RAM, 128 KB                 B00000   RAM of the C139, 16 KB
 *    720000   where the sprites are              B80000   and its registers
 *    740000   palette, two times 64 KB           C00000   more data ROM, 1 MB
 *
 * and each of them for itself:
 *
 *    000000   program ROM                        180000   NVRAM, 8 KB (the master)
 *    100000   RAM                                1C0000   C148: interrupts, and resets of the others
 *
 * The master of Driver's Eyes has at 250000 the RAM for models and at 280000 the program of its DSP, at 380000 which
 * half of the RAM at 3C0000 it has, while the DSP has the other.
 *
 * Winning Run has a master and a slave like that, with less of it: no 200000, 480000, 700000 to 760000 and C00000, but
 * at 600000 the RAM that they have with the third 68000. That one has
 *
 *    000000   its ROM, 512 KB                    400000   the palette, two times 64 KB
 *    100000   the colour of the bitmap           600000   data ROM, 1 MB
 *    180000   RAM, 128 KB                        C00000   the bitmap, 1024 lines of 512 pixels: a word is a colour
 *    1C0000   C148, also video on or off                  and a mask for the 8 from there on
 *    200000   the RAM that all three have        D00000   where the bitmap is, and at E0000C the next interrupt
 *
 * The master DSP makes a list of models with their positions, and starts a transfer that sends these to the slaves,
 * with all of the points. A slave gives back the corners on the screen, and the number of the first quad between
 * them, which are in the point RAM.
 */

#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Namco21.h"
#include "OSD/Audio.h"
#include "OSD/Video.h"
#include "OSD/Logger.h"

/* The board goes on in halves of a line */
#define LINES            525
#define SLICES           2

/* Cycles in such a slice, as fractions: 68000s of 12.288 MHz, DSPs of 40 MHz, C68 and 6809 of 2.048 MHz. That of a C65
 * is as long as four of those. */
static const namco21_cycles_t cycles_c67  = { 276923, 54067200, 176000000, 9011200, 9011200 };
static const namco21_cycles_t cycles_race = { 63, 12288, 40000, 2048, 512 };

/* The C140 makes a sample in as many cycles of the 6809, and that has 409600 while the YM2151 has 715909 clocks */
#define C140_CYCLES      96
#define YM_TIME(cycles)  ((cycles) * 715909 / 409600)
/* So that this is how many samples the C140 has for how many of the YM2151 */
#define C140_RATE        819200
#define YM_RATE          2147727
#define FILTER_ROWS      513

#define RAM_SIZE(cpu)     ((cpu) == MASTER ? 0x10000u : (cpu) == SLAVE ? 0x40000u : 0x20000u)
#define PROGRAM_SIZE(cpu) ((cpu) ? 0x80000u : 0x100000u)
#define DATA_SIZE        0x100000
#define DUAL_SIZE        0x800
#define NVRAM_SIZE       0x2000
#define SOUND_RAM_SIZE   0x2000
#define LINK_SIZE        0x4000
#define SPRITE_SIZE      0x400000
#define SAMPLE_SIZE      0x400000
#define POINT_SIZE       0x400000
#define C67_WORDS        0x1000
#define C68_SIZE         0x8000
#define BANK_SIZE        0x4000

enum { STARBLADE = 0, SOLVALOU, AIR_COMBAT, CYBER_SLED, DRIVERS_EYES, WINNING_RUN, WINNING_RUN_GP, WINNING_RUN_91 };

static const char *const names[] =
{
   "starblad", "solvalou", "aircomb", "cybsled", "driveyes", "winrun", "winrungp", "winrun91"
};

#define HAS_ONE_DSP(m) ((m)->kind >= DRIVERS_EYES)
#define IS_RACE(m)     ((m)->kind >= WINNING_RUN)

enum { MASTER = 0, SLAVE, GRAPHICS };

/* The board whose 68000 acknowledges an interrupt */
static namco21_t *running_board;

static UINT64 timing_ticks(void)
{
   return (UINT64)cpu_features_get_perf_counter();
}

static UINT16 no_read(void *object, UINT32 addr)
{
   (void)object;
   (void)addr;
   return 0;
}

static void no_write(void *object, UINT32 addr, UINT32 data)
{
   (void)object;
   (void)addr;
   (void)data;
}

static INLINE void write_half(UINT16 *word, UINT32 data, UINT32 mask)
{
   *word = (UINT16)((*word & ~mask) | (data & mask));
}

/******************************************************************************
 Interrupts and Resets
******************************************************************************/

static UINT8 highest_line(const namco21_state_t *s, int cpu)
{
   UINT8 level = 7;

   while (level && !(s->lines[cpu] >> level & 1))
      level--;
   return level;
}

/* A 68000 that runs gets to see it after the instruction, the other one when it is its turn */
static void set_line(namco21_t *m, int cpu, unsigned level, bool on, bool passing)
{
   namco21_state_t *s = &m->state;
   const UINT8 bit    = (UINT8)(1u << (level & 7));

   if (!level)
      return;
   s->lines[cpu]     &= (UINT8)~bit;
   s->passing[cpu]   &= (UINT8)~bit;
   if (on)
      s->lines[cpu]   |= bit;
   if (on && passing)
      s->passing[cpu] |= bit;
   level              = highest_line(s, cpu);
   if (level == s->irq_level[cpu])
      return;
   s->irq_level[cpu]  = (UINT8)level;
   if (m->running == cpu)
      M68KEndTimeslice();
}

static int acknowledge_irq(int irq)
{
   namco21_t *m = running_board;

   if (m && m->running >= 0 && (m->state.passing[m->running] >> irq & 1))
   {
      namco21_state_t *s   = &m->state;
      const int cpu        = m->running;
      s->lines[cpu]       &= (UINT8)~(1u << irq);
      s->passing[cpu]     &= (UINT8)~(1u << irq);
      s->irq_level[cpu]    = highest_line(s, cpu);
      M68KSetIRQ(s->irq_level[cpu]);
   }
   return M68K_IRQ_AUTOVECTOR;
}

/* All but the master */
static void reset_mains(namco21_t *m)
{
   int i;

   for (i = SLAVE; i < m->mains; i++)
   {
      M68KSetContext(&m->main[i].context);
      M68KReset();
      M68KGetContext(&m->main[i].context);
   }
}

/* The transfer to the slaves and what they make starts again */
static void reset_transfer(namco21_t *m)
{
   namco21_state_t *s   = &m->state;

   namco21_video_swap(m->video);
   namco21_video_swap(m->video);
   s->list_address      = 0;
   s->queue_start       = 0;
   s->queued            = 0;
   s->announced         = 0;
   s->output_count      = 0;
   s->direct_count      = 0;
   s->finished          = 0;
   s->slaves_busy       = 0;
   s->point_ram_address = 0;
   s->point_ram_control = 0;
   s->point_address     = 0;
   s->point             = 0;
   s->point_waits       = 0;
   s->needs_start       = 1;
}

/* The slaves are with their work, or there was none: what they made is seen, and the master goes on */
static void start_dsps(namco21_t *m)
{
   namco21_state_t *s = &m->state;

   namco21_video_swap(m->video);
   s->list_address    = 0;
   s->output_count    = 0;
   s->finished        = 0;
   s->slaves_busy     = 0;
   if (!m->has_dsps)
      return;
   tms32025_interrupt(&m->dsp[MASTER], TMS32025_INT0);
   if (m->dsp_runs)
   {
      m->dsp_reset    = true;
      tms32025_stop(&m->dsp[SLAVE]);
   }
   else
      tms32025_reset(&m->dsp[SLAVE]);
}

/* The master holds the sound, */
static void control_sound(namco21_t *m, unsigned data)
{
   const UINT8 runs = data & 1;

   if (!runs || !m->state.sound_runs)
      m6809_reset(&m->sound);
   m->state.sound_runs = runs;
   if ((data & 4) && m->state.needs_start && !HAS_ONE_DSP(m))
   {
      m->state.needs_start = 0;
      start_dsps(m);
   }
}

/* and the other 68000s, the C68 and the DSPs */
static void control_others(namco21_t *m, bool run)
{
   namco21_state_t *s = &m->state;
   const bool runs    = m->slave_reset >= 0 ? !m->slave_reset : s->second_runs != 0;
   int i;

   if (!run || !runs)
   {
      if (m->running == MASTER)
         m->slave_reset = run ? 0 : 1;
      else
      {
         reset_mains(m);
         s->second_runs = run;
      }
   }
   if (IS_RACE(m) && run && !s->c68_runs)
      hd63705_reset(&m->c65);
   else if (!IS_RACE(m) && (!run || !s->c68_runs))
      m740_reset(&m->c68);
   s->c68_runs = run;
   if (!HAS_ONE_DSP(m))
   {
      if (!run)
         reset_transfer(m);
      if (m->has_dsps && (!run || !s->dsps_run))
      {
         tms32025_reset(&m->dsp[MASTER]);
         tms32025_reset(&m->dsp[SLAVE]);
      }
      s->dsps_run = run;
   }
   for (i = SLAVE; !run && i < m->mains; i++)
   {
      namco21_levels_t *l = &s->levels[i];
      const UINT8 bus     = l->bus;
      set_line(m, i, l->blanking, false, false);
      set_line(m, i, l->position, false, false);
      set_line(m, i, l->cpu, false, false);
      set_line(m, i, l->ex, false, false);
      set_line(m, i, l->serial, false, false);
      memset(l, 0, sizeof(*l));
      l->bus              = bus;
   }
}

/* Registers of a C148, 2000 apart: 2 to 7 are levels, B to F acknowledge the interrupts 3 to 7 have the level of */
static UINT8 *find_level(namco21_levels_t *l, unsigned reg)
{
   switch (reg)
   {
      case 0x3: return &l->cpu;
      case 0x4: return &l->ex;
      case 0x5: return &l->position;
      case 0x6: return &l->serial;
      case 0x7: return &l->blanking;
   }
   return NULL;
}

static UINT16 read_levels(namco21_t *m, int cpu, unsigned reg)
{
   namco21_levels_t *l = &m->state.levels[cpu];

   if (reg == 2)
      return l->bus;
   if (reg >= 3 && reg <= 7)
      return *find_level(l, reg);
   if (reg >= 0xB && reg <= 0xF)
      set_line(m, cpu, *find_level(l, reg - 8), false, false);
   if (reg != 0x10)
      return 0;
   return cpu == GRAPHICS ? m->state.frame & 1 : 7;                      /* the EEPROM is ready */
}

static void write_levels(namco21_t *m, int cpu, unsigned reg, UINT32 data)
{
   namco21_levels_t *l = &m->state.levels[cpu];

   if (reg == 2)
      l->bus = data & 7;
   else if (reg >= 3 && reg <= 7)
   {
      UINT8 *level = find_level(l, reg);
      set_line(m, cpu, *level, false, false);
      *level       = data & 7;
   }
   else if (reg == 8 && cpu != GRAPHICS) /* for the other 68000 */
      set_line(m, cpu ^ 1, m->state.levels[cpu ^ 1].cpu, true, false);
   else if (reg >= 0xB && reg <= 0xF)
      set_line(m, cpu, *find_level(l, reg - 8), false, false);
   else if (reg == 0x11 && cpu == MASTER)
      control_sound(m, data);
   else if (reg == 0x11 && cpu == GRAPHICS)
      m->state.bitmap_on = data >> 1 & 1;
   else if (reg == 0x12 && cpu == MASTER)
      control_others(m, (data & 1) != 0);
}

/******************************************************************************
 The DSPs
******************************************************************************/

static INLINE UINT32 read_point(const namco21_t *m, UINT32 index)
{
   return m->points[index & m->point_mask];
}

static void send_word(namco21_t *m, UINT32 data)
{
   namco21_state_t *s = &m->state;
   UINT32 at          = s->queue_start + s->queued;

   if (at >= NAMCO21_QUEUE_WORDS)
      at             -= NAMCO21_QUEUE_WORDS;
   s->queue[at]       = (UINT16)data;
   s->slaves_busy     = 1;
   if (s->queued < NAMCO21_QUEUE_WORDS - 1)
      s->queued++;
}

/* @count words of the DSP's RAM, with how many there are in front of them. Returns the address after them. */
static UINT32 send_words(namco21_t *m, UINT32 at, UINT32 size, UINT32 count)
{
   send_word(m, size);
   while (count--)
      send_word(m, m->dsp_ram[at++ & 0x7FFF]);
   return at & 0x7FFF;
}

/* A model is a list of parts in the point ROM, and each goes with the position. The slaves expect a word in front
 * of both. */
static void send_model(namco21_t *m, UINT32 number, UINT32 at, UINT32 count)
{
   UINT32 list = read_point(m, number);
   UINT32 left = m->point_mask;

   for (; left; left--)
   {
      UINT32 part = read_point(m, list++);
      UINT32 words;

      if (part == 0xFFFFFF)
         return;
      words = read_point(m, part++) & 0xFFFF;
      if (words <= 2)
         continue;
      send_word(m, 0);
      send_words(m, at, count + 1, count);
      send_word(m, 0);
      send_word(m, words + 1);
      while (words--)
         send_word(m, read_point(m, part++));
      if (m->state.queued >= NAMCO21_QUEUE_WORDS - 1)
         return;
   }
}

/* Goes through the list of the master until its end, or a jump to itself, where it waits for the master to write
 * another address. @first: it begins with a header. */
static void run_transfer(namco21_t *m, bool first)
{
   namco21_state_t *s = &m->state;
   const bool models  = (s->list_address & 0x8000) != 0;
   UINT32 at          = s->list_address & 0x7FFF;
   UINT32 left        = 0x8000;

   if (!at)
      return;
   for (; left; left--)
   {
      const UINT32 begin = at;
      const UINT32 code  = m->dsp_ram[at];

      at = (at + 1) & 0x7FFF;
      if (code == 0xFFFF)
      {
         s->list_address = models ? m->dsp_ram[at] : 0;
         at              = s->list_address & 0x7FFF;
         if (!models || at == begin)
            return;
         continue;                       /* what comes there is as before */
      }
      if (!models)
         at    = send_words(m, at, code, code);
      else if (first)
         at    = send_words(m, at, code + 1, code);
      else
      {
         const UINT32 count = m->dsp_ram[at];
         at = (at + 1) & 0x7FFF;
         send_model(m, code, at, count);
         at = (at + count) & 0x7FFF;
      }
      first    = false;
   }
}

static void write_dsp_ram(namco21_t *m, UINT32 index, UINT32 data, UINT32 mask)
{
   write_half(&m->dsp_ram[index], data, mask);
   if (m->state.list_address && index == 1u + (m->state.list_address & 0x7FFF))
      run_transfer(m, false);
}

/* What it expects from the key chip, at the places where it asks */
static UINT16 read_key(const namco21_t *m)
{
   static const struct
   {
      UINT8 kind;
      UINT16 pc, answer;
   }
   answers[] =
   {
      { SOLVALOU,     0x805F, 0xFEBA },
      { SOLVALOU,     0x8067, 0xFFFF },
      { SOLVALOU,     0x806E, 0x0145 },
      { CYBER_SLED,   0x8061, 0xFE95 },
      { CYBER_SLED,   0x8069, 0xFFFF },
      { CYBER_SLED,   0x8070, 0x016A },
      { AIR_COMBAT,   0x8062, 0xFEB9 },
      { AIR_COMBAT,   0x806A, 0xFFFF },
      { AIR_COMBAT,   0x8071, 0x0146 },
      { DRIVERS_EYES, 0x0064, 0xFEBB },
      { DRIVERS_EYES, 0x006C, 0xFFFF },
      { DRIVERS_EYES, 0x0073, 0x0144 },
      { DRIVERS_EYES, 0x0075, 0x0024 }
   };
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(answers); i++)
      if (answers[i].kind == MIN(m->kind, DRIVERS_EYES) && answers[i].pc == m->dsp[MASTER].pc)
         return answers[i].answer;
   return 0;
}

static UINT16 master_read_data(void *object, UINT32 addr)
{
   const namco21_t *m = (const namco21_t *)object;

   if (addr >= 0x8000)
      return m->dsp_ram[addr - 0x8000];
   return addr >= 0x2000 && addr < 0x2010 ? read_key(m) : 0;
}

static void master_write_data(void *object, UINT32 addr, UINT32 data)
{
   if (addr >= 0x8000)
      write_dsp_ram((namco21_t *)object, addr - 0x8000, data, 0xFFFF);
}

static void master_write_program(void *object, UINT32 addr, UINT32 data)
{
   if (addr >= 0x8000 && addr < 0xC000)
      ((namco21_t *)object)->dsp_program[MASTER][addr - 0x8000] = (UINT16)data;
}

static UINT16 master_read_io(void *object, UINT32 port)
{
   namco21_t *m       = (namco21_t *)object;
   namco21_state_t *s = &m->state;

   switch (port)
   {
      case 0x0:
         s->point       = read_point(m, s->point_address++);
         s->point_waits = 1;
         return (UINT16)s->point;
      case 0x1:
         if (!s->point_waits)
            return 0x8000;
         s->point_waits = 0;
         return (UINT16)(s->point >> 16 & 0xFF);
      case 0x8:
      case 0xB:
         return 1;
   }
   return 0;                             /* F: it is the master */
}

static void master_write_io(void *object, UINT32 port, UINT32 data)
{
   namco21_t *m       = (namco21_t *)object;
   namco21_state_t *s = &m->state;

   switch (port)
   {
      case 0x2:
         s->list_address  = (UINT16)data;
         run_transfer(m, true);
         break;
      case 0x3:
         s->point_address = s->point_address << 16 | (data & 0xFFFF);
         break;
      case 0x8:
         if (~s->finish_port & data & 1)
            s->finished   = 1;
         s->finish_port   = (UINT16)data;
         break;
      case 0xB:
         if (~s->direct_port & data & 1)
         {
            if (s->direct_count == 13 && (s->direct[0] & 0x8000))
               namco21_video_add_quad(m->video, &s->direct[1], s->direct[0]);
            s->direct_count = 0;
         }
         s->direct_port   = (UINT16)data;
         break;
      case 0xC:
         if (s->direct_count < ARRAY_SIZE(s->direct))
            s->direct[s->direct_count++] = (UINT16)data;
         break;
   }
}

static void slave_write_program(void *object, UINT32 addr, UINT32 data)
{
   if (addr >= 0x8000 && addr < 0x9000)
      ((namco21_t *)object)->dsp_program[SLAVE][addr - 0x8000] = (UINT16)data;
}

/* The slave waits until it has been told of words. Nobody else runs while it does. */
static bool slave_steady(void *object, UINT32 port)
{
   const namco21_state_t *s = &((const namco21_t *)object)->state;

   return port == 0 ? !s->queued : port != 2 || (s->announced >= s->queued && !(s->slaves_busy && s->finished && s->list_address));
}

/* and the master for a 68000 */
static bool master_steady(void *object, UINT32 port)
{
   (void)object;
   return port > 1;
}

static UINT16 slave_read_io(void *object, UINT32 port)
{
   namco21_t *m       = (namco21_t *)object;
   namco21_state_t *s = &m->state;

   if (port == 0 && s->queued)
   {
      const UINT16 data = s->queue[s->queue_start];
      if (++s->queue_start >= NAMCO21_QUEUE_WORDS)
         s->queue_start = 0;
      s->queued--;
      if (s->announced)
         s->announced--;
      return data;
   }
   if (port == 2)
   {
      if (s->announced < s->queued)
         s->announced++;
      else if (s->slaves_busy && s->finished && s->list_address)
         start_dsps(m);
      return (UINT16)s->announced;
   }
   return port == 0xF;                   /* it is a slave */
}

/* Bit 15 of the colour is for a quad, else it is the number of the first one between the corners */
static void draw_model(namco21_t *m, const UINT16 *words)
{
   if (words[0] & 0x8000)
      namco21_video_add_quad(m->video, &words[1], words[0]);
   else
      namco21_video_add_quads(m->video, &words[1], m->point_ram, words[0]);
}

static void slave_write_io(void *object, UINT32 port, UINT32 data)
{
   namco21_t *m       = (namco21_t *)object;
   namco21_state_t *s = &m->state;

   if (port != 0)
      return;
   if (s->output_count >= NAMCO21_OUTPUT_WORDS)
      s->output_count = 0;
   s->output[s->output_count++] = (UINT16)data;
   if (s->output[0] && s->output_count <= s->output[0])
      return;
   if (s->output[0])
   {
      draw_model(m, &s->output[1]);
      memset(s->output, 0xFF, s->output_count * sizeof(*s->output));
   }
   s->output_count    = 0;
}

static bool slave_bio(void *object)
{
   (void)object;
   return true;
}

/******************************************************************************
 The DSP of Driver's Eyes and Winning Run
******************************************************************************/

/* The half of the RAM that the DSP has. The master has the other. */
static UINT16 *exchange_word(const namco21_t *m, bool dsp, UINT32 index)
{
   const UINT32 half = (m->state.control[2] ^ (dsp ? 1u : 0u)) & 1;
   return &m->exchange_ram[(half * 0x800 + index) & 0xFFF];
}

static UINT16 driver_read_data(void *object, UINT32 addr)
{
   const namco21_t *m = (const namco21_t *)object;

   if (addr >= 0x8000)
      return m->model_ram[addr - 0x8000];
   if (addr >= 0x4000 && addr < 0x5000)
      return *exchange_word(m, true, addr - 0x4000);
   return addr >= 0x2000 && addr < 0x2010 ? read_key(m) : 0;
}

static void driver_write_data(void *object, UINT32 addr, UINT32 data)
{
   if (addr >= 0x4000 && addr < 0x5000)
      *exchange_word((namco21_t *)object, true, addr - 0x4000) = (UINT16)data;
}

static void driver_write_program(void *object, UINT32 addr, UINT32 data)
{
   if (addr < 0x1000)
      ((namco21_t *)object)->dsp_program[MASTER][addr] = (UINT16)data;
}

static UINT16 driver_read_io(void *object, UINT32 port)
{
   namco21_t *m = (namco21_t *)object;
   return port == 8 || port == 9 ? (UINT16)read_point(m, m->state.port_address++) : 0;
}

static void driver_write_io(void *object, UINT32 port, UINT32 data)
{
   namco21_t *m       = (namco21_t *)object;
   namco21_state_t *s = &m->state;

   data &= 0xFFFF;
   switch (port)
   {
      case 0x8:
         s->port_address = (s->port_address & 0xFFFF0000) | data;
         break;
      case 0x9:
         s->port_address = (s->port_address & 0xFFFF) | data << 16;
         break;
      case 0xA:                          /* AR1 is how many corners are to come when the first word does */
         if (!s->polygon_words)
            s->polygon_size = (m->dsp[MASTER].ar[1] + 1u) * 3 + 1;
         s->polygon[s->polygon_words++] = (UINT16)data;
         if (s->polygon_words == s->polygon_size)
         {
            draw_model(m, s->polygon);
            memset(s->polygon, 0xFF, s->polygon_words * sizeof(*s->polygon));
            s->polygon_words = 0;
         }
         else if (s->polygon_words >= ARRAY_SIZE(s->polygon))
            s->polygon_words = 0;
         break;
      case 0xB:
         s->busy         = (UINT16)data;
         break;
      case 0xC:                          /* it is done, and starts again */
         if (~s->complete & data & 1)
         {
            s->polygon_words = 0;
            m->dsp_reset     = true;
            tms32025_stop(&m->dsp[MASTER]);
         }
         s->complete     = (UINT16)data;
         break;
   }
}

static bool driver_bio(void *object)
{
   (void)object;
   return false;
}

/* What the master 68000 has there. False if it is where the others have something. */
static bool read_driver(const namco21_t *m, UINT32 addr, UINT16 *data)
{
   const UINT32 index = addr >> 1;

   *data = 0;
   switch (addr >> 16)
   {
      case 0x25:
         *data = m->model_ram[index & 0x7FFF];
         return true;
      case 0x38:
         if (addr < 0x380010)
            *data = (index & 7) == 4 ? m->state.busy : m->state.control[index & 7];
         return true;
      case 0x3C:
         if (addr < 0x3C1000)
            *data = *exchange_word(m, false, index & 0x7FF);
         return true;
      case 0x20: case 0x28: case 0x48:
         return true;
   }
   return false;
}

static bool write_driver(namco21_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   namco21_state_t *s = &m->state;
   const UINT32 index = addr >> 1;

   switch (addr >> 16)
   {
      case 0x25:
         write_half(&m->model_ram[index & 0x7FFF], data, mask);
         return true;
      case 0x28:                         /* with the last word it starts */
         if (addr < 0x282000)
         {
            write_half(&m->dsp_program[MASTER][index & 0xFFF], data, mask);
            tms32025_program_written(&m->dsp[MASTER], index & 0xFFF);
         }
         if (addr == 0x281FFE)
            s->dsps_run = 1;
         return true;
      case 0x38:                         /* with the halves of the RAM the picture changes too */
         if (addr < 0x380010)
         {
            const UINT16 before = s->control[index & 7];
            write_half(&s->control[index & 7], data, mask);
            if ((before ^ s->control[2]) & 1)
               namco21_video_swap(m->video);
         }
         return true;
      case 0x3C:
         if (addr < 0x3C1000)
            write_half(exchange_word(m, false, index & 0x7FF), data, mask);
         return true;
      case 0x20: case 0x48:
         return true;
   }
   return false;
}

/******************************************************************************
 The Graphics of Winning Run
******************************************************************************/

/* The lines up to this one, as the bitmap is now. Each part begins with the line that is for the top. */
static void draw_bitmap(namco21_t *m, unsigned end)
{
   const namco21_state_t *s = &m->state;

   if (end <= m->lines_drawn)
      return;
   if (m->is_seen)
      namco21_video_draw_bitmap(m->video, m->bitmap, m->lines_drawn, end, s->bitmap_place[0], s->bitmap_place[1],
            s->bitmap_colour, s->bitmap_on != 0);
   m->lines_drawn = end;
}

static UINT16 read_graphics(namco21_t *m, UINT32 addr)
{
   const namco21_state_t *s = &m->state;
   const UINT32 index       = addr >> 1;

   if (addr < PROGRAM_SIZE(GRAPHICS))
      return m->program[GRAPHICS][index];
   if (addr >= 0x600000 && addr < 0x700000)
      return m->more_data[index & (DATA_SIZE / 2 - 1)];
   if (addr >= 0xC00000 && addr < 0xD00000)
      return (UINT16)(m->bitmap[index & (NAMCO21_BITMAP_SIZE - 1)] << 8 | s->bitmap_mask);
   if (addr >= 0x1C0000 && addr < 0x200000)
      return read_levels(m, GRAPHICS, (addr - 0x1C0000) >> 13);
   switch (addr >> 16)
   {
      case 0x10: return addr < 0x100002 ? s->bitmap_colour : 0;
      case 0x18:
      case 0x19: return m->ram[GRAPHICS][index & 0xFFFF];
      case 0x20: return m->graphics_ram[index & 0x7FFF];
      case 0x40: return m->palette_ram[index & 0x7FFF];
      case 0x41: return m->palette_more[index & 0x7FFF];
      case 0xD0: return addr < 0xD00010 ? s->bitmap_place[index & 7] : 0;
   }
   return 0;
}

static void write_graphics(namco21_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   namco21_state_t *s = &m->state;
   const UINT32 index = addr >> 1;
   UINT32 i;

   if (addr >= 0xC00000 && addr < 0xD00000)
   {
      s->bitmap_mask = (UINT8)data;
      for (i = 0; i < 8; i++)
         if (data >> i & 1)
            m->bitmap[(index + i) & (NAMCO21_BITMAP_SIZE - 1)] = (UINT8)(data >> 8);
      return;
   }
   if (addr >= 0x1C0000 && addr < 0x200000)
   {
      write_levels(m, GRAPHICS, (addr - 0x1C0000) >> 13, data);
      return;
   }
   switch (addr >> 16)
   {
      case 0x10:
         if (addr < 0x100002)
            write_half(&s->bitmap_colour, data, mask);
         break;
      case 0x18:
      case 0x19:
         write_half(&m->ram[GRAPHICS][index & 0xFFFF], data, mask);
         break;
      case 0x20:
         write_half(&m->graphics_ram[index & 0x7FFF], data, mask);
         break;
      case 0x40:
      case 0x41:
         write_half(&(addr < 0x410000 ? m->palette_ram : m->palette_more)[index & 0x7FFF], data, mask);
         namco21_video_set_colour(m->video, index & 0x7FFF);
         break;
      case 0xD0:
         if (addr >= 0xD00010)
            break;
         if (m->line < NAMCO21_HEIGHT)
            draw_bitmap(m, m->line);
         write_half(&s->bitmap_place[index & 7], data, mask);
         break;
      case 0xE0:                         /* lines from here on, inverted */
         if (addr == 0xE0000C && (mask & 0xFF))
            s->position = (UINT8)((m->line < NAMCO21_HEIGHT ? m->line / 2 : 0) + (~data & 0xFF));
         break;
   }
}

/* What of the memory below both others have, or only the master */
static bool is_there_in_race(int cpu, UINT32 page)
{
   switch (page)
   {
      case 0x60: case 0x90: case 0xA0: case 0xB0: case 0xB8:
         return true;
      case 0x26: case 0x40: case 0x44:
         return cpu == MASTER;
   }
   return page >= 0x80 && page < 0x88;
}

/******************************************************************************
 The Bus of the 68000s
******************************************************************************/

static UINT16 read_word(namco21_t *m, int cpu, UINT32 addr)
{
   const namco21_state_t *s = &m->state;
   const UINT32 index       = addr >> 1;
   UINT16 data;

   if (addr < 0x200000)
   {
      if (addr < PROGRAM_SIZE(cpu))
         return m->program[cpu][index];
      if (addr >= 0x100000 && addr < 0x100000 + RAM_SIZE(cpu))
         return m->ram[cpu][index - 0x80000];
      if (cpu == MASTER && addr >= 0x180000 && addr < 0x184000)
         return m->nvram[index - 0xC0000];
      return addr >= 0x1C0000 ? read_levels(m, cpu, (addr - 0x1C0000) >> 13) : 0;
   }
   if (HAS_ONE_DSP(m) && cpu == MASTER && read_driver(m, addr, &data))
      return data;
   if (IS_RACE(m) && !is_there_in_race(cpu, addr >> 16))
      return 0;
   switch (addr >> 16)
   {
      case 0x26: return IS_RACE(m) ? m->more_ram[index & 0x7FFF] : 0;
      case 0x60: return IS_RACE(m) ? m->graphics_ram[index & 0x7FFF] : 0;
      case 0x20: return m->dsp_ram[index & 0x7FFF];
      case 0x44: return addr < 0x440002 ? m->point_ram[s->point_ram_address] : 0;
      case 0x48: return addr < 0x480800 ? s->depth_cue[s->point_ram_control >> 5 & 1][index & 0x3FF] : 0;
      case 0x70:
      case 0x71: return m->sprite_ram[index & 0xFFFF];
      case 0x72: return addr < 0x720008 ? s->sprite_position[index & 3] : 0;
      case 0x74: return m->palette_ram[index & 0x7FFF];
      case 0x75: return m->palette_more[index & 0x7FFF];
      case 0x76: return addr < 0x760002 ? s->video_enable : 0;
      case 0x90: return m->shared_ram[index & 0x7FFF];
      case 0xA0: return addr < 0xA01000 ? m->dual_ram[index & 0x7FF] : 0;
      case 0xB0:
         if (addr >= 0xB04000)
            return 0;
         return m->kind == DRIVERS_EYES ? namco22_link_read_ram(&m->link, index & 0x1FFF) : m->link_ram[index & 0x1FFF];
      case 0xB8:
         if (m->kind == DRIVERS_EYES)
            return addr < 0xB80010 ? namco22_link_read(&m->link, index & 7) : 0;
         return addr < 0xB80002 ? 4 : 0;
   }
   if (addr >= 0x800000 && addr < 0x900000)
      return m->data[index & (DATA_SIZE / 2 - 1)];
   return addr >= 0xC00000 && addr < 0xE00000 ? m->more_data[index & (DATA_SIZE / 2 - 1)] : 0;
}

static void write_word(namco21_t *m, int cpu, UINT32 addr, UINT32 data, UINT32 mask)
{
   namco21_state_t *s = &m->state;
   const UINT32 index = addr >> 1;

   if (addr < 0x200000)
   {
      if (addr >= 0x100000 && addr < 0x100000 + RAM_SIZE(cpu))
         write_half(&m->ram[cpu][index - 0x80000], data, mask);
      else if (cpu == MASTER && addr >= 0x180000 && addr < 0x184000)
      {
         if (mask & 0xFF)
            m->nvram[index - 0xC0000] = (UINT8)data;
      }
      else if (addr >= 0x1C0000)
         write_levels(m, cpu, (addr - 0x1C0000) >> 13, data);
      return;
   }
   if (HAS_ONE_DSP(m) && cpu == MASTER && write_driver(m, addr, data, mask))
      return;
   if (IS_RACE(m) && !is_there_in_race(cpu, addr >> 16))
      return;
   switch (addr >> 16)
   {
      case 0x26:
         if (IS_RACE(m))
            write_half(&m->more_ram[index & 0x7FFF], data, mask);
         break;
      case 0x60:
         if (IS_RACE(m))
            write_half(&m->graphics_ram[index & 0x7FFF], data, mask);
         break;
      case 0x20:
         write_dsp_ram(m, index & 0x7FFF, data, mask);
         break;
      case 0x40:
         if (addr >= 0x400002)
            break;
         write_half(&s->point_ram_control, data, mask);
         s->point_ram_address = 0;
         break;
      case 0x44:
         if (addr >= 0x440002 || !(mask & 0xFF))
            break;
         m->point_ram[s->point_ram_address] = (UINT8)data;
         s->point_ram_address = (s->point_ram_address + 1) & (NAMCO21_POINT_RAM - 1);
         break;
      case 0x48:
         if (addr < 0x480800 && (mask & 0xFF))
            s->depth_cue[s->point_ram_control >> 5 & 1][index & 0x3FF] = (UINT8)data;
         break;
      case 0x70:
      case 0x71:                         /* the second half has the sprites and formats of the first one */
      {
         const UINT32 at = index & 0xFFFF;
         write_half(&m->sprite_ram[at], data, mask);
         if (at >= 0x8000 && at < 0x9000)
            write_half(&m->sprite_ram[at - 0x8000], data, mask);
         else if (at >= 0xA000 && at < 0xA200)
            write_half(&m->sprite_ram[at - 0x9000], data, mask);
         break;
      }
      case 0x72:
         if (addr < 0x720008)
            write_half(&s->sprite_position[index & 3], data, mask);
         break;
      case 0x74:
      case 0x75:
         write_half(&(addr < 0x750000 ? m->palette_ram : m->palette_more)[index & 0x7FFF], data, mask);
         namco21_video_set_colour(m->video, index & 0x7FFF);
         break;
      case 0x76:
         if (addr < 0x760002)
            write_half(&s->video_enable, data, mask);
         break;
      case 0x90:
         write_half(&m->shared_ram[index & 0x7FFF], data, mask);
         break;
      case 0xA0:
         if (addr < 0xA01000 && (mask & 0xFF))
            m->dual_ram[index & 0x7FF] = (UINT8)data;
         break;
      case 0xB0:
         if (addr >= 0xB04000)
            break;
         if (m->kind == DRIVERS_EYES)
            namco22_link_write_ram(&m->link, index & 0x1FFF, data, mask);
         else
            write_half(&m->link_ram[index & 0x1FFF], data, mask);
         break;
      case 0xB8:
         if (m->kind == DRIVERS_EYES && addr < 0xB80010)
            namco22_link_write(&m->link, index & 7, data, mask);
         break;
   }
}

static UINT16 read16(void *object, UINT32 addr)
{
   const namco21_main_t *cpu = (const namco21_main_t *)object;
   if (cpu->index == GRAPHICS)
      return read_graphics(cpu->board, addr & 0xFFFFFE);
   return read_word(cpu->board, cpu->index, addr & 0xFFFFFE);
}

/* See bus_t: memory, and what the board without chips for it has nothing at */
static bool is_steady(void *object, UINT32 addr, bool writes)
{
   const namco21_main_t *cpu = (const namco21_main_t *)object;

   addr &= 0xFFFFFE;
   if (writes || cpu->index == GRAPHICS)
      return false;
   if (addr < 0x1C0000)
      return true;
   if (addr < 0x200000)             /* reading some of the registers of the interrupts ends one */
   {
      const UINT32 reg = (addr - 0x1C0000) >> 13;
      return reg < 0xB || reg > 0xF;
   }
   return !HAS_ONE_DSP(cpu->board) && ((addr >> 16) == 0x90 || (addr >> 16) == 0xA0);
}

static UINT8 read8(void *object, UINT32 addr)
{
   return (UINT8)(read16(object, addr) >> (addr & 1 ? 0 : 8));
}

static UINT32 read32(void *object, UINT32 addr)
{
   const UINT32 high = read16(object, addr);
   return high << 16 | read16(object, addr + 2);
}

static void write_part(const namco21_main_t *cpu, UINT32 addr, UINT32 data, UINT32 mask)
{
   if (cpu->index == GRAPHICS)
      write_graphics(cpu->board, addr & 0xFFFFFE, data, mask);
   else
      write_word(cpu->board, cpu->index, addr & 0xFFFFFE, data, mask);
}

static void write16(void *object, UINT32 addr, UINT16 data)
{
   write_part((const namco21_main_t *)object, addr, data, 0xFFFF);
}

static void write8(void *object, UINT32 addr, UINT8 data)
{
   if (addr & 1)
      write_part((const namco21_main_t *)object, addr, data, 0xFF);
   else
      write_part((const namco21_main_t *)object, addr, (UINT32)data << 8, 0xFF00);
}

static void write32(void *object, UINT32 addr, UINT32 data)
{
   write16(object, addr, (UINT16)(data >> 16));
   write16(object, addr + 2, (UINT16)data);
}

/******************************************************************************
 The C68
******************************************************************************/

/* 2000 the DIP switches, 3000 the gearbox of Driver's Eyes, 5000 the RAM that the others have too, 6000 acknowledges
 * the interrupt of the blanking, 8000 its program */
static UINT8 c68_read(void *object, UINT32 addr)
{
   namco21_t *m = (namco21_t *)object;

   if (addr >= 0x8000)
      return m->c68_program[addr - 0x8000];
   if (addr >= 0x5000 && addr < 0x5800)
      return m->dual_ram[addr - 0x5000];
   if (addr >= 0x6000 && addr < 0x7000)
      m740_set_line(&m->c68, M740_INT1, false);
   if (addr == 0x2000)
      return m->dips;
   if (addr == 0x3000)
      return m->gearbox;
   return addr > 0x3000 && addr < 0x3004 ? 0xFF : 0;
}

static void c68_write(void *object, UINT32 addr, UINT8 data)
{
   if (addr >= 0x5000 && addr < 0x5800)
      ((namco21_t *)object)->dual_ram[addr - 0x5000] = data;
}

static UINT8 c68_read_port(void *object, unsigned port)
{
   /* What the bits of port 5 are wired to, one half and the other */
   static const UINT8 wires[8] = { 14, 0, 2, 4, 12, 10, 8, 6 };
   const namco21_t *m          = (const namco21_t *)object;
   unsigned data               = 0;
   int i;

   if (port == 3)
      return (UINT8)(m->coins >> 4 | m->coins << 4);
   if (port != 5)
      return port == 6 ? 0 : 0xFF;
   for (i = 0; i < 8; i++)
      data |= ((unsigned)m->more_buttons << 8 | m->buttons) >> (wires[i] + (m->state.half ? 0 : 1)) << i & 1u << i;
   return (UINT8)data;
}

static void c68_write_port(void *object, unsigned port, UINT8 data)
{
   if (port == 3)
      ((namco21_t *)object)->state.half = data >> 7;
}

static UINT8 c68_read_analog(void *object, unsigned channel)
{
   return ((const namco21_t *)object)->analog[channel & 7];
}

/******************************************************************************
 The C65
******************************************************************************/

/* Its ports and its converter, 2000 the DIP switches, 3000 inputs that are not used, 5000 the RAM that the others have
 * too, 8000 its program */
static UINT8 c65_read(void *object, UINT32 addr)
{
   namco21_t *m       = (namco21_t *)object;
   namco21_state_t *s = &m->state;
   unsigned data      = 0;
   int i;

   if (addr >= 0x8000)
      return m->c68_program[addr - 0x8000];
   if (addr >= 0x5000 && addr < 0x5800)
      return m->dual_ram[addr - 0x5000];
   switch (addr)
   {
      case 0x00: return 0;
      case 0x01: return m->buttons;
      case 0x02: return m->coins;
      case 0x03:                         /* the same as at the converter */
         for (i = 0; i < 8; i++)
            data |= (unsigned)m->analog[i] >> 7 << i;
         return (UINT8)data;
      case 0x07: return m->more_buttons;
      case 0x10:                         /* bit 7 goes off by reading this and then the value */
         if (s->analog_done == 2)
            s->analog_done = 1;
         return (UINT8)((s->analog_done ? 0x80 : 0) | (s->analog_control & 0x3F));
      case 0x11:
         if (s->analog_done == 1)
            s->analog_done = 0;
         return s->analog_data;
      case 0x2000: return m->dips;
   }
   if (addr < sizeof(s->registers))
      return s->registers[addr];
   return addr >= 0x3000 && addr < 0x3004 ? 0xFF : 0;
}

static void c65_write(void *object, UINT32 addr, UINT8 data)
{
   namco21_t *m       = (namco21_t *)object;
   namco21_state_t *s = &m->state;

   if (addr >= 0x5000 && addr < 0x5800)
      m->dual_ram[addr - 0x5000] = data;
   else if (addr == 0x10)
   {
      s->analog_control = data;
      if (!(data & 0x40))
         return;
      s->analog_done    = 2;
      s->analog_data    = m->analog[data >> 2 & 7];
      if (data & 0x20)
         hd63705_interrupt(&m->c65, HD63705_ADC);
   }
   else if (addr < sizeof(s->registers) && addr != 0x03 && addr != 0x11)
      s->registers[addr] = data;
}

/******************************************************************************
 Sound
******************************************************************************/

/* What an MB87077 makes of a volume, in 65536ths: steps of half a decibel */
static INT64 volume_gain(unsigned volume)
{
   static const UINT16 half_decibels[64] =
   {
      1744, 1847, 1957, 2072, 2195, 2325, 2463, 2609,
      2764, 2927, 3101, 3285, 3479, 3685, 3904, 4135,
      4380, 4640, 4915, 5206, 5514, 5841, 6187, 6554,
      6942, 7353, 7789, 8250, 8739, 9257, 9806, 10387,
      11002, 11654, 12345, 13076, 13851, 14672, 15541, 16462,
      17437, 18471, 19565, 20724, 21952, 23253, 24631, 26090,
      27636, 29274, 31008, 32846, 34792, 36854, 39037, 41350,
      43801, 46396, 49145, 52057, 55142, 58409, 61870, 65535
   };

   if (!(volume & 0x40))
      return 0;
   if (volume & 0x100)
      return 1646;                       /* -32 dB */
   return (volume & 0x80) || (volume & 0x3F) == 0x3F ? 0x10000 : half_decibels[volume & 0x3F];
}

/* Half of the C140 and 0.3 of the YM2151. Cyber Sled has a speaker in front for the right one, and one in the back
 * for the left one, both in the middle. Driver's Eyes and Winning Run have two at each side, with a volume for each. */
static void update_gains(namco21_t *m)
{
   int chip, side;

   for (chip = 0; chip < 2; chip++)
   {
      const INT64 level = chip ? AUDIO_FACTOR(3, 10) : AUDIO_FACTOR(1, 2);

      for (side = 0; side < 2; side++)
      {
         INT64 *gains   = m->gains[chip][side];
         gains[0]       = 0;
         gains[1]       = 0;
         if (m->kind == CYBER_SLED)
            gains[0]    = gains[1] = level / 2;
         else if (HAS_ONE_DSP(m))
         {
            const UINT16 *volumes = &m->state.volumes[chip][side ? 0 : 2];
            gains[side] = level * (volume_gain(volumes[0]) + volume_gain(volumes[1])) >> 17;
         }
         else
            gains[side] = level;
      }
   }
}

static UINT64 sound_now(const namco21_t *m)
{
   return m->state.sound_time + (m->sound_cpu_runs ? (UINT64)m->sound.cycles : 0);
}

/* The samples of the C140 up to @frames since power on */
static void make_c140(namco21_t *m, UINT64 frames)
{
   if (frames <= m->state.c140_frames)
      return;
   frames               -= m->state.c140_frames;
   frames                = MIN(frames, NAMCO21_C140_FRAMES - m->c140_count);
   c140_render(&m->c140, &m->c140_samples[m->c140_count * 2], (unsigned)frames);
   m->c140_count        += (unsigned)frames;
   m->state.c140_frames += frames;
   m6809_set_line(&m->sound, M6809_FIRQ, m->c140.interrupt != 0);
}

/* As many of the YM2151, and what the C140 has to that */
static void make_sound(namco21_t *m, unsigned frames)
{
   INT16 ym[256 * 2];
   unsigned taken = 0;

   frames         = MIN(frames, NAMCO21_SOUND_FRAMES - m->mixed_count);
   while (frames)
   {
      const unsigned part = MIN(frames, 256);
      INT32 *out          = &m->mixed[m->mixed_count * 2];
      unsigned i, next;

      /* None but when the frontend wants more than there are */
      make_c140(m, (m->state.ym_frames + part) * C140_RATE / YM_RATE);
      ym2151_generate(&m->ym, ym, part);
      for (i = 0; i < part; i++)
      {
         INT32 pcm[2];
         int side;

         resampler_get(&m->resampler, pcm);
         for (next = resampler_advance(&m->resampler); next; next--)
            if (taken < m->c140_count)
            {
               const INT32 *samples = &m->c140_samples[taken++ * 2];
               resampler_put(&m->resampler, samples[0], samples[1]);
            }
         for (side = 0; side < 2; side++)
            *out++ = (INT32)AUDIO_PRODUCT(pcm[0] * m->gains[0][side][0] + pcm[1] * m->gains[0][side][1]
                  + (ym[i * 2] * m->gains[1][side][0] + ym[i * 2 + 1] * m->gains[1][side][1]) * 4096);
      }
      m->mixed_count     += part;
      m->state.ym_frames += part;
      frames             -= part;
   }
   m->c140_count -= taken;
   if (taken)
      memmove(m->c140_samples, &m->c140_samples[taken * 2], m->c140_count * 2 * sizeof(*m->c140_samples));
}

/* The samples up to now. Returns that in clocks of the YM2151. */
static UINT64 update_sound(namco21_t *m)
{
   const UINT64 now = sound_now(m);
   const UINT64 ym  = YM_TIME(now);

   make_c140(m, now / C140_CYCLES);
   ym2151_run_timers(&m->ym, ym);
   if (ym / YM2151_CLOCKS > m->state.ym_frames)
      make_sound(m, (unsigned)(ym / YM2151_CLOCKS - m->state.ym_frames));
   return ym;
}

static void set_bank(namco21_t *m, unsigned bank)
{
   int i;

   m->state.bank = (UINT8)bank;
   for (i = 0; i < 4; i++)
      m->sound_bus.page[i] = &m->sound_program[(bank % m->sound_banks) * BANK_SIZE + (UINT32)i * 0x1000];
}

/* 0000 a bank of its program, 4000 the YM2151, 5000 the C140, 6000 the volumes of those with one DSP, 7000 the RAM that
 * the others have too, 8000 RAM, C000 the first bank, and at C001 which of them is below. Reading memory comes
 * without this. */
static UINT8 sound_read(void *object, UINT32 addr)
{
   namco21_t *m = (namco21_t *)object;

   if (addr >= 0x4000 && addr < 0x4002)
   {
      const UINT64 now = update_sound(m);
      return ym2151_read(&m->ym, addr & 1, now);
   }
   if (addr >= 0x5000 && addr < 0x6000)
   {
      update_sound(m);
      return c140_read(&m->c140, addr & 0x1FF);
   }
   return addr >= 0x7000 && addr < 0x8000 ? m->dual_ram[addr & 0x7FF] : 0;
}

static void sound_write(void *object, UINT32 addr, UINT8 data)
{
   namco21_t *m       = (namco21_t *)object;
   namco21_state_t *s = &m->state;

   if (addr >= 0x8000 && addr < 0xA000)
      m->sound_ram[addr - 0x8000]   = data;
   else if (addr >= 0x7000 && addr < 0x8000)
      m->dual_ram[addr & 0x7FF]     = data;
   else if (addr >= 0x4000 && addr < 0x4002)
   {
      const UINT64 now              = update_sound(m);
      ym2151_write(&m->ym, addr & 1, data, now);
   }
   else if (addr >= 0x5000 && addr < 0x6000)
   {
      update_sound(m);
      c140_write(&m->c140, addr & 0x1FF, data);
      m6809_set_line(&m->sound, M6809_FIRQ, m->c140.interrupt != 0);
   }
   else if (addr == 0xC001)
      set_bank(m, data >> 4);
   else if ((addr & 0xF7FE) == 0x6000 && HAS_ONE_DSP(m))
   {
      const unsigned chip           = addr >> 11 & 1;
      const unsigned control        = s->volume_control[chip];

      if (addr & 1)
         s->volume_control[chip]    = data & 0x1F;
      else
      {
         update_sound(m);
         s->volumes[chip][control & 3] = (UINT16)((control << 4 & 0x1C0) | (data & 0x3F));
         update_gains(m);
      }
   }
}

unsigned namco21_frame_rate(const namco21_t *m)
{
   return IS_RACE(m) ? 60000000 : 59940043;
}

void namco21_audio_rate(const namco21_t *m, unsigned frame_rate, unsigned *rate, unsigned *part)
{
   if (frame_rate == namco21_frame_rate(m))
   {
      *rate = 3579545;
      *part = 64;
   }
   else
   {
      /* 5775 * 715909 / (16 * 276923) samples a frame, or 715909 / 768 */
      *rate = (unsigned)(IS_RACE(m) ? (UINT64)frame_rate * 715909 / (768 * 1000)
            : (UINT64)frame_rate * ((UINT64)5775 * 715909) / ((UINT64)16 * 276923 * 1000));
      *part = 1000;
   }
}

static void run_sound(namco21_t *m, INT16 *audio, unsigned audio_frames)
{
   const int volume    = MAX(0, MIN(200, config_get_int(m->config, "SoundVolume", 0)));
   const unsigned left = config_get_bool(m->config, "FlipStereo", false) ? 1 : 0;
   const INT64 factor  = AUDIO_FACTOR(volume, 100);
   unsigned i;

   update_sound(m);
   if (m->mixed_count < audio_frames)
      make_sound(m, audio_frames - m->mixed_count);
   audio_frames = MIN(audio_frames, m->mixed_count);
   if (!config_get_bool(m->config, "EmulateSound", false))
      memset(audio, 0, audio_frames * 2 * sizeof(*audio));
   else
      for (i = 0; i < audio_frames * 2; i++)
      {
         const INT64 sample  = m->mixed[i] * factor;
         audio[i ^ left]     = AUDIO_OUTPUT(sample);
      }

   /* Of what is left the newest, if there is more than can be kept */
   i               = m->mixed_count - audio_frames;
   m->mixed_count  = MIN(i, NAMCO21_SOUND_LEFT);
   memmove(m->mixed, &m->mixed[(audio_frames + i - m->mixed_count) * 2], m->mixed_count * 2 * sizeof(*m->mixed));
}

/******************************************************************************
 Controls
******************************************************************************/

/* A button in the place of @bit, 0 for one that is pressed */
#define BUTTON(input, bit) ((input).value ? 1u << (bit) : 0)

/* An axis or pedal with other ends */
static UINT8 scale(int value, int low, int high)
{
   return (UINT8)(low + MAX(0, MIN(255, value)) * (high - low) / 255);
}

static void read_controls(namco21_t *m)
{
   /* An H: bit 0 up, 1 down, 2 left, 3 right, 0 where the lever is. Neutral and the gears. */
   static const UINT8 gears[7] = { 0xFF, 0xFA, 0xF9, 0xFE, 0xFD, 0xF6, 0xF5 };
   const inputs_t *in          = m->inputs;
   unsigned pressed, more;
   int x, y;

   if (!in)
      return;
   x       = in->analog_joy_x.value;
   y       = in->analog_joy_y.value;
   if (in->test[0].value && !m->state.test_pressed)
      m->state.test = !m->state.test;
   m->state.test_pressed = in->test[0].value != 0;

   memset(m->analog, 0xFF, sizeof(m->analog));
   m->coins   = (UINT8)~(BUTTON(in->coin[0], 5) | BUTTON(in->coin[1], 4) | BUTTON(in->service[0], 7));
   /* A switch of its own, not one of the DIPs */
   if (m->state.test && m->kind == AIR_COMBAT)
      m->coins &= (UINT8)~0x40;
   m->gearbox = 0xFF;
   m->buttons = 0xFF;
   m->dips    = (UINT8)(m->state.test && m->kind != AIR_COMBAT ? 0xFE : 0xFF);
   if (m->kind == DRIVERS_EYES)
   {
      m->more_buttons = 0xFF;
      /* The boards of the screens to the left and to the right have no controls, and a switch each */
      if (namco22_link_place(&m->link))
      {
         m->dips     &= namco22_link_place(&m->link) == 1 ? 0xFB : 0xF7;
         return;
      }
      if (INPUT_PRESSED(in->gear_shift_up) && m->state.gear < 6)
         m->state.gear++;
      if (INPUT_PRESSED(in->gear_shift_down) && m->state.gear > 0)
         m->state.gear--;
      m->gearbox      = gears[m->state.gear];
      m->analog[1]    = scale(in->accelerator.value, 0, 0x40);
      m->analog[2]    = scale(in->steering.value, 0, 0xFF);
      m->analog[3]    = scale(in->brake.value, 0, 0x40);
      m->more_buttons = (UINT8)~(BUTTON(in->start[0], 5) | BUTTON(in->start[1], 3));
      return;
   }

   if (m->kind != WINNING_RUN)
      m->dips      &= 0xDF;              /* the ROMs of samples have 4 Mbit */
   if (IS_RACE(m))
   {
      m->analog[1]    = scale(in->accelerator.value, 0, 0x40);
      m->analog[2]    = scale(in->steering.value, 0, 0xFF);
      m->analog[3]    = scale(in->brake.value, 0, 0x40);
      m->buttons      = (UINT8)~(BUTTON(in->start[0], 5) | BUTTON(in->start[1], 4));
      m->more_buttons = (UINT8)~(BUTTON(in->gear_shift_down, 3) | BUTTON(in->gear_shift_up, 5));
      return;
   }

   pressed  = BUTTON(in->start[0], 7) | BUTTON(in->start[1], 6);
   more     = BUTTON(in->analog_joy_trigger1, 5) | BUTTON(in->analog_joy_trigger2, 3);
   switch (m->kind)
   {
      case STARBLADE:
         m->analog[1] = scale(MAX(x, 1), 0, 0xFF);
         m->analog[2] = scale(y, 0x18, 0xE8);
         more        |= BUTTON(in->analog_joy_event1, 1) | BUTTON(in->analog_joy_event2, 0);
         break;
      case SOLVALOU:                     /* what would be its start buttons is for the developers */
         m->analog[1] = scale(MAX(x, 1), 0, 0xFF);
         m->analog[2] = scale(MAX(y, 1), 0, 0xFF);
         pressed      = 0;
         break;
      case AIR_COMBAT:
         m->analog[1] = scale(x, 0x40, 0xC0);
         m->analog[2] = scale(y, 0x08, 0xF8);
         m->analog[3] = scale(in->throttle.value, 0x40, 0xC0);
         more        |= BUTTON(in->analog_joy_event1, 1) | BUTTON(in->analog_joy_event2, 0);
         break;
      case CYBER_SLED:                   /* two sticks */
         m->analog[3] = scale(x, 0x3F, 0xBF);
         m->analog[1] = scale(y, 0x3F, 0xBF);
         m->analog[2] = scale(in->analog_joy2_x.value, 0x3F, 0xBF);
         m->analog[0] = scale(in->analog_joy2_y.value, 0x3F, 0xBF);
         more        |= BUTTON(in->analog_joy_event1, 1);
         break;
   }
   m->buttons      = (UINT8)~pressed;
   m->more_buttons = (UINT8)~more;
}

/******************************************************************************
 A Frame
******************************************************************************/

/* The whole cycles of what is to be run, of which the rest stays */
static int take_cycles(INT32 *credit, INT32 cycles, INT32 part)
{
   int whole;

   *credit += cycles;
   if (*credit < part)
      return 0;
   whole    = *credit / part;
   *credit -= whole * part;
   return whole;
}

static void run_main(namco21_t *m, int cpu, int cycles)
{
   namco21_state_t *s = &m->state;

   M68KSetContext(&m->main[cpu].context);
   m->running         = cpu;
   M68KSetIRQ(s->irq_level[cpu]);
   while (cycles > 0)
   {
      const int used = M68KRun(cycles);
      M68KSetIRQ(s->irq_level[cpu]);
      cycles        -= MAX(used, 1);
   }
   m->running         = -1;
   M68KGetContext(&m->main[cpu].context);
   s->main_credit[cpu] += cycles * m->cycles->part;

   if (m->slave_reset >= 0)
   {
      reset_mains(m);
      s->second_runs  = !m->slave_reset;
      m->slave_reset  = -1;
   }
}

/* One that can end its run to be reset */
static int run_dsp(namco21_t *m, tms32025_t *dsp, int clocks)
{
   m->dsp_runs        = true;
   while (clocks > 0)
   {
      const int used  = tms32025_run(dsp, clocks);
      clocks         -= MAX(used, 1);
      if (m->dsp_reset)
         tms32025_reset(dsp);
      m->dsp_reset    = false;
   }
   m->dsp_runs        = false;
   return clocks;
}

static void run_slice(namco21_t *m)
{
   namco21_state_t *s = &m->state;
   const INT32 part   = m->cycles->part;
   int cycles, slaves, i;

   for (i = 0; i < m->mains; i++)
   {
      cycles          = take_cycles(&s->main_credit[i], m->cycles->main, part);
      if (i == MASTER || s->second_runs)
         run_main(m, i, cycles);
   }

   cycles             = take_cycles(&s->dsp_credit[MASTER], m->cycles->dsp, part);
   slaves             = take_cycles(&s->dsp_credit[SLAVE], 4 * m->cycles->dsp, part);
   if (s->dsps_run && HAS_ONE_DSP(m))
      s->dsp_credit[MASTER] += run_dsp(m, &m->dsp[MASTER], cycles) * part;
   else if (s->dsps_run && m->has_dsps)
   {
      s->dsp_credit[MASTER] -= (tms32025_run(&m->dsp[MASTER], cycles) - cycles) * part;
      s->dsp_credit[SLAVE]  += run_dsp(m, &m->dsp[SLAVE], slaves) * part;
   }

   cycles             = take_cycles(&s->c68_credit, m->cycles->controls, part);
   if (s->c68_runs && m->has_c68)
      s->c68_credit  -= ((IS_RACE(m) ? hd63705_run(&m->c65, cycles) : m740_run(&m->c68, cycles)) - cycles) * part;

   cycles             = take_cycles(&s->sound_credit, m->cycles->sound, part);
   if (s->sound_runs)
   {
      int used;
      m->sound_cpu_runs = true;
      used              = m6809_run(&m->sound, cycles);
      m->sound_cpu_runs = false;
      s->sound_credit  -= (used - cycles) * part;
      cycles            = used;
   }
   s->sound_time     += (UINT64)(INT64)cycles;
   update_sound(m);
}

static void run_link(namco21_t *m)
{
   const namco21_levels_t *levels = m->state.levels;
   int cpu;

   /* It stays until its cause was looked at, even if a processor has acknowledged it */
   if (namco22_link_run(&m->link, levels[MASTER].serial || levels[SLAVE].serial) || namco22_link_requests(&m->link))
      for (cpu = 0; cpu < 2; cpu++)
         set_line(m, cpu, levels[cpu].serial, true, false);
}

void namco21_use_gpu(namco21_t *m)
{
   m->uses_gpu = true;
}

void namco21_attach_renderers(namco21_t *m, void *render, super_aa_t *super_aa)
{
   m->render         = render;
   m->super_aa       = super_aa;
   if (render)
   {
      m->scene.video = m->video;
      namco21_render_attach(render, &m->scene);
   }
}

void namco21_render_frame(namco21_t *m)
{
   if (!m->render)
      return;
   namco21_render_draw(m->render);
   super_aa_draw(m->super_aa);
   video_end_frame();
}

/* From one blanking to the next, whose beginning draws the frame */
void namco21_run_frame(namco21_t *m, bool skip_render, INT16 *audio, unsigned audio_frames)
{
   namco21_state_t *s = &m->state;
   const UINT64 start = timing_ticks();
   UINT64 drawn;
   bool enabled;
   int i, k;

   running_board      = m;
   m->is_seen         = m->uses_gpu ? !skip_render : m->picture != NULL;
   m->lines_drawn     = 0;
   if (m->has_dsps || HAS_ONE_DSP(m))
      tms32025_use_jit(&m->dsp[MASTER], tms32025_get_jit_enabled());
   if (m->has_dsps && !HAS_ONE_DSP(m))
      tms32025_use_jit(&m->dsp[SLAVE], tms32025_get_jit_enabled());
   read_controls(m);
   for (i = 0; i < LINES; i++)
   {
      m->line         = (unsigned)(NAMCO21_HEIGHT + i) % LINES;
      if (IS_RACE(m) && m->line == s->position * 2u)
         set_line(m, GRAPHICS, s->levels[GRAPHICS].position, true, false);
      for (k = 0; k < SLICES; k++)
         run_slice(m);
      if (m->kind == DRIVERS_EYES)
         run_link(m);
   }
   namco22_link_exchange(&m->link);
   m->line            = NAMCO21_HEIGHT;
   if (IS_RACE(m))
   {
      draw_bitmap(m, NAMCO21_HEIGHT);
      hd63705_interrupt(&m->c65, HD63705_IRQ1);
   }
   else
      m740_set_line(&m->c68, M740_INT1, true);
   for (i = 0; i < m->mains; i++)
      set_line(m, i, s->levels[i].blanking, true, true);
   s->frame++;
   enabled            = IS_RACE(m) || (s->video_enable & 0x40);          /* Winning Run has that for each line */
   drawn              = timing_ticks();
   m->timings.ppc     = drawn - start;
   if (m->picture)
      namco21_video_draw(m->video, m->picture, m->pitch, enabled);
   else if (m->uses_gpu)
   {
      m->scene.enabled = enabled;
      if (!skip_render)
         namco21_render_frame(m);
   }
   m->timings.render  = timing_ticks() - drawn;
   run_sound(m, audio, audio_frames);
   m->timings.frame   = timing_ticks() - start;
}

void namco21_set_picture(namco21_t *m, void *pixels, size_t pitch)
{
   m->picture = (UINT32 *)pixels;
   m->pitch   = pitch;
}

/******************************************************************************
 States
******************************************************************************/

/* The memories that change, which are the first */
static size_t state_size(const namco21_t *m)
{
   return (size_t)(m->nvram + NVRAM_SIZE - m->memory);
}

#define STATE_BLOCK "Namco System 21 2"

static const char *const main_blocks[NAMCO21_MAINS] =
{
   "Namco System 21 Master 68000", "Namco System 21 Slave 68000", "Namco System 21 Graphics 68000"
};

void namco21_save_state(namco21_t *m, blockfile_t *file)
{
   const UINT32 mixed = m->mixed_count;
   const UINT32 c140  = m->c140_count;
   INT16 steps[NAMCO21_SOUND_LEFT * 2];
   UINT16 parts[NAMCO21_SOUND_LEFT * 2];
   int i;

   /* The samples of the C140 in two parts, the lower bits last */
   for (i = 0; i < NAMCO21_SOUND_LEFT * 2; i++)
   {
      parts[i] = (UINT16)(m->c140_samples[i] & 0xFFF);
      steps[i] = (INT16)((m->c140_samples[i] - parts[i]) / 4096);
   }

   blockfile_new_block(file, STATE_BLOCK, "");
   blockfile_write(file, m->memory, state_size(m));
   blockfile_write(file, &m->state, sizeof(m->state));
   blockfile_write(file, &mixed, sizeof(mixed));
   blockfile_write(file, m->mixed, NAMCO21_SOUND_LEFT * 2 * sizeof(*m->mixed));
   blockfile_write(file, &c140, sizeof(c140));
   blockfile_write(file, steps, sizeof(steps));
   blockfile_write(file, m->resampler.history, sizeof(m->resampler.history));
   blockfile_write(file, &m->resampler.newest, sizeof(m->resampler.newest));
   blockfile_write(file, &m->resampler.phase, sizeof(m->resampler.phase));
   for (i = 0; i < m->mains; i++)
   {
      M68KSetContext(&m->main[i].context);
      M68KSaveState(file, main_blocks[i]);
   }
   tms32025_save_state(&m->dsp[MASTER], file, "Namco System 21 Master DSP");
   tms32025_save_state(&m->dsp[SLAVE], file, "Namco System 21 Slave DSP");
   if (IS_RACE(m))
      hd63705_save_state(&m->c65, file, "Namco System 21 C65");
   else
      m740_save_state(&m->c68, file, "Namco System 21 C68");
   m6809_save_state(&m->sound, file, "Namco System 21 6809");
   c140_save_state(&m->c140, file, "Namco System 21 C140");
   ym2151_save_state(&m->ym, file, "Namco System 21 YM2151");
   blockfile_new_block(file, NAMCO21_PARTS_BLOCK, "");
   blockfile_write(file, parts, sizeof(parts));
   namco22_link_save_state(&m->link, file);
   namco21_video_save_state(m->video, file);
}

/* A state that came from elsewhere could have anything in it */
static void check_state(namco21_t *m)
{
   namco21_state_t *s    = &m->state;
   int i;

   s->queue_start       %= NAMCO21_QUEUE_WORDS;
   s->queued             = MIN(s->queued, NAMCO21_QUEUE_WORDS - 1);
   s->announced          = MIN(s->announced, s->queued);
   s->output_count       = MIN(s->output_count, NAMCO21_OUTPUT_WORDS);
   s->direct_count       = MIN(s->direct_count, ARRAY_SIZE(s->direct));
   s->point_ram_address &= NAMCO21_POINT_RAM - 1;
   s->gear               = MIN(s->gear, 6);
   s->half              &= 1;
   if (s->polygon_words >= ARRAY_SIZE(s->polygon))
      s->polygon_words   = 0;
   for (i = 0; i < m->mains; i++)
      s->irq_level[i]    = highest_line(s, i);
   m->resampler.newest   = (int)((unsigned)m->resampler.newest % RESAMPLER_TAPS);
   m->resampler.phase   %= YM_RATE;
}

void namco21_load_state(namco21_t *m, blockfile_t *file)
{
   UINT32 mixed = 0, c140 = 0;
   INT16 steps[NAMCO21_SOUND_LEFT * 2];
   UINT16 parts[NAMCO21_SOUND_LEFT * 2];
   int i;

   if (!blockfile_find_block(file, STATE_BLOCK))
   {
      ErrorLog("Unable to load the state of a Namco System 21.");
      return;
   }
   blockfile_read(file, m->memory, state_size(m));
   blockfile_read(file, &m->state, sizeof(m->state));
   blockfile_read(file, &mixed, sizeof(mixed));
   blockfile_read(file, m->mixed, NAMCO21_SOUND_LEFT * 2 * sizeof(*m->mixed));
   blockfile_read(file, &c140, sizeof(c140));
   if (!blockfile_read(file, steps, sizeof(steps)))
      memset(steps, 0, sizeof(steps));
   blockfile_read(file, m->resampler.history, sizeof(m->resampler.history));
   blockfile_read(file, &m->resampler.newest, sizeof(m->resampler.newest));
   blockfile_read(file, &m->resampler.phase, sizeof(m->resampler.phase));
   m->mixed_count = MIN(mixed, NAMCO21_SOUND_LEFT);
   m->c140_count  = MIN(c140, NAMCO21_SOUND_LEFT);
   check_state(m);
   for (i = 0; i < m->mains; i++)
   {
      M68KSetContext(&m->main[i].context);
      M68KLoadState(file, main_blocks[i]);
      M68KGetContext(&m->main[i].context);
   }
   tms32025_load_state(&m->dsp[MASTER], file, "Namco System 21 Master DSP");
   tms32025_load_state(&m->dsp[SLAVE], file, "Namco System 21 Slave DSP");
   if (IS_RACE(m))
      hd63705_load_state(&m->c65, file, "Namco System 21 C65");
   else
      m740_load_state(&m->c68, file, "Namco System 21 C68");
   m6809_load_state(&m->sound, file, "Namco System 21 6809");
   c140_load_state(&m->c140, file, "Namco System 21 C140");
   ym2151_load_state(&m->ym, file, "Namco System 21 YM2151");
   /* States from before there were any do not have them */
   if (!blockfile_find_block(file, NAMCO21_PARTS_BLOCK) || !blockfile_read(file, parts, sizeof(parts)))
      memset(parts, 0, sizeof(parts));
   for (i = 0; i < NAMCO21_SOUND_LEFT * 2; i++)
      m->c140_samples[i] = steps[i] * 4096 + (parts[i] & 0xFFF);
   namco22_link_load_state(&m->link, file);
   namco21_video_load_state(m->video, file);
   set_bank(m, m->state.bank);
   update_gains(m);
}

void namco21_save_nvram(namco21_t *m, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 21 NVRAM", "");
   blockfile_write(file, m->nvram, NVRAM_SIZE);
}

void namco21_load_nvram(namco21_t *m, blockfile_t *file)
{
   if (blockfile_find_block(file, "Namco System 21 NVRAM"))
      blockfile_read(file, m->nvram, NVRAM_SIZE);
}

void namco21_clear_nvram(namco21_t *m)
{
   memcpy(m->nvram, m->default_nvram, NVRAM_SIZE);
}

/******************************************************************************
 Reset
******************************************************************************/

/* The RAM stays, and so does the switch for the test mode */
void namco21_reset(namco21_t *m)
{
   namco21_state_t *s = &m->state;
   int i;

   memset(s->levels, 0, sizeof(s->levels));
   memset(s->lines, 0, sizeof(s->lines));
   memset(s->passing, 0, sizeof(s->passing));
   memset(s->irq_level, 0, sizeof(s->irq_level));
   memset(s->main_credit, 0, sizeof(s->main_credit));
   memset(s->dsp_credit, 0, sizeof(s->dsp_credit));
   memset(s->control, 0, sizeof(s->control));
   memset(s->volume_control, 0, sizeof(s->volume_control));
   memset(s->output, 0xFF, sizeof(s->output));
   memset(s->polygon, 0xFF, sizeof(s->polygon));
   memset(s->bitmap_place, 0, sizeof(s->bitmap_place));
   for (i = 0; i < 8; i++)
      s->volumes[i >> 2][i & 3] = 0x7F;  /* all of it */
   s->c68_credit    = 0;
   s->sound_credit  = 0;
   s->finish_port   = 0;
   s->direct_port   = 0;
   s->video_enable  = 0;
   s->sound_runs    = 0;
   s->half          = 0;
   s->gear          = 0;
   s->polygon_words = 0;
   s->port_address  = 0;
   s->busy          = 0;
   s->complete      = 0;
   s->bitmap_colour = 0;
   s->bitmap_on     = 0;
   s->position      = 0;
   s->analog_control = 0;
   s->analog_data   = 0xAA;
   s->analog_done   = 0;
   m->running       = -1;
   m->slave_reset   = -1;
   m->dsp_reset     = false;

   running_board    = m;
   set_bank(m, 0);
   update_gains(m);
   m6809_reset(&m->sound);
   c140_reset(&m->c140);
   m6809_set_line(&m->sound, M6809_FIRQ, false);
   ym2151_reset(&m->ym);
   namco22_link_connect(&m->link, m->game.name, m->game.parent,
         config_get_bool(m->config, "Network", false) ? config_get_unsigned(m->config, "NetworkCabinets", 1) : 1);
   namco22_link_reset(&m->link);
   for (i = m->mains - 1; i >= MASTER; i--)
   {
      M68KSetContext(&m->main[i].context);
      M68KSetIRQ(0);
      M68KReset();
      M68KGetContext(&m->main[i].context);
   }
   control_others(m, false);
   if (IS_RACE(m))
      hd63705_reset(&m->c65);
   if (HAS_ONE_DSP(m))
   {
      reset_transfer(m);
      tms32025_reset(&m->dsp[MASTER]);
      s->dsps_run   = 0;                 /* until its program is there */
   }
}

/******************************************************************************
 ROMs
******************************************************************************/

static void *take(UINT8 **memory, size_t size)
{
   void *taken = *memory;
   *memory    += (size + 15) & ~(size_t)15;
   return taken;
}

/* Twice: without memory it only adds up what is needed */
static size_t divide_memory(namco21_t *m, UINT8 *memory)
{
   static UINT8 origin[16];
   UINT8 *at          = memory ? memory : origin;
   UINT8 *const start = at;
   const bool race    = IS_RACE(m);

   m->ram[MASTER]         = (UINT16 *)take(&at, RAM_SIZE(MASTER));
   m->ram[SLAVE]          = (UINT16 *)take(&at, RAM_SIZE(SLAVE));
   m->shared_ram          = (UINT16 *)take(&at, 0x10000);
   m->dsp_ram             = (UINT16 *)take(&at, 0x10000);
   m->palette_ram         = (UINT16 *)take(&at, NAMCO21_COLOURS * sizeof(UINT16));
   m->palette_more        = (UINT16 *)take(&at, NAMCO21_COLOURS * sizeof(UINT16));
   m->sprite_ram          = (UINT16 *)take(&at, race ? 0 : NAMCO21_SPRITE_WORDS * sizeof(UINT16));
   m->link_ram            = (UINT16 *)take(&at, LINK_SIZE);
   m->dsp_program[MASTER] = (UINT16 *)take(&at, 0x8000);
   m->dsp_program[SLAVE]  = (UINT16 *)take(&at, 0x2000);
   m->point_ram           = (UINT8 *)take(&at, NAMCO21_POINT_RAM);
   m->dual_ram            = (UINT8 *)take(&at, DUAL_SIZE);
   m->sound_ram           = (UINT8 *)take(&at, SOUND_RAM_SIZE);
   if (HAS_ONE_DSP(m))
   {
      m->model_ram        = (UINT16 *)take(&at, 0x10000);
      m->exchange_ram     = (UINT16 *)take(&at, 0x2000);
   }
   if (race)
   {
      m->ram[GRAPHICS]    = (UINT16 *)take(&at, RAM_SIZE(GRAPHICS));
      m->more_ram         = (UINT16 *)take(&at, 0x10000);
      m->graphics_ram     = (UINT16 *)take(&at, 0x10000);
      m->bitmap           = (UINT8 *)take(&at, NAMCO21_BITMAP_SIZE);
   }
   m->nvram               = (UINT8 *)take(&at, NVRAM_SIZE);
   m->default_nvram       = (UINT8 *)take(&at, NVRAM_SIZE);
   m->program[MASTER]     = (UINT16 *)take(&at, PROGRAM_SIZE(MASTER));
   m->program[SLAVE]      = (UINT16 *)take(&at, PROGRAM_SIZE(SLAVE));
   m->program[GRAPHICS]   = (UINT16 *)take(&at, race ? PROGRAM_SIZE(GRAPHICS) : 0);
   m->data                = (UINT16 *)take(&at, DATA_SIZE);
   m->more_data           = (UINT16 *)take(&at, DATA_SIZE);
   m->points              = (UINT32 *)take(&at, POINT_SIZE);
   m->sample_rom          = (UINT16 *)take(&at, SAMPLE_SIZE);
   m->c67_program         = (UINT16 *)take(&at, C67_WORDS * sizeof(UINT16));
   m->c68_program         = (UINT8 *)take(&at, C68_SIZE);
   m->c65_program         = (UINT8 *)take(&at, race ? HD63705_ROM_SIZE : 0);
   m->sprite_texels       = (UINT8 *)take(&at, race ? 0 : SPRITE_SIZE);
   m->sound_program       = (UINT8 *)take(&at, m->sound_banks * BANK_SIZE);
   m->filter              = (INT32 (*)[RESAMPLER_TAPS])take(&at, FILTER_ROWS * sizeof(*m->filter));
   return (size_t)(at - start);
}

/* Words that the high byte of comes first */
static void order_words(UINT16 *words, size_t count)
{
   size_t i;
   for (i = 0; i < count; i++)
   {
      const UINT8 *bytes = (const UINT8 *)&words[i];
      words[i] = (UINT16)(bytes[0] << 8 | bytes[1]);
   }
}

static bool load_roms(namco21_t *m, rom_set_t *roms)
{
   const size_t points = rom_set_region_size(roms, "pointrom");
   UINT8 *bytes        = (UINT8 *)m->points;
   size_t i;

   if (!IS_RACE(m) && !rom_set_region_size(roms, "edata"))
      memset(m->more_data, 0xFF, DATA_SIZE);
   if (     !rom_set_load_region(roms, "maincpu", m->program[MASTER], PROGRAM_SIZE(MASTER), 1, true)
         || !rom_set_load_region(roms, "slave", m->program[SLAVE], PROGRAM_SIZE(SLAVE), 1, true)
         || !rom_set_load_region(roms, "audiocpu", m->sound_program, m->sound_banks * BANK_SIZE, 1, true)
         || !rom_set_load_region(roms, "data", m->data, DATA_SIZE, 1, true)
         || !rom_set_load_region(roms, "pointrom", m->points, POINT_SIZE, 1, true)
         || !rom_set_load_region(roms, "c140", m->sample_rom, SAMPLE_SIZE, 1, true)
         || !rom_set_load_region(roms, "nvram", m->default_nvram, NVRAM_SIZE, 1, false))
      return false;
   if (IS_RACE(m))
   {
      if (     !rom_set_load_region(roms, "gpu", m->program[GRAPHICS], PROGRAM_SIZE(GRAPHICS), 1, true)
            || !rom_set_load_region(roms, "gdata", m->more_data, DATA_SIZE, 1, true)
            || !rom_set_load_region(roms, "c65ext", m->c68_program, C68_SIZE, 1, true)
            || !rom_set_load_region(roms, "c65", m->c65_program, HD63705_ROM_SIZE, 1, false))
         return false;
   }
   else if (!rom_set_load_region(roms, "sprite", m->sprite_texels, SPRITE_SIZE, 1, true)
         || !rom_set_load_region(roms, "edata", m->more_data, DATA_SIZE, 1, false)
         || !rom_set_load_region(roms, "c67", m->c67_program, C67_WORDS * sizeof(UINT16), 1, false)
         || !rom_set_load_region(roms, "c68", m->c68_program, C68_SIZE, 1, false))
      return false;
   m->has_dsps = !HAS_ONE_DSP(m) && rom_set_region_size(roms, "c67") != 0;
   m->has_c68  = rom_set_region_size(roms, IS_RACE(m) ? "c65" : "c68") != 0;
   if (!m->has_dsps && !HAS_ONE_DSP(m))
      ErrorLog("There is no 3D without c67.bin, the program of the DSPs.");
   if (!m->has_c68)
      ErrorLog("There are no controls without %s, the program of what reads them.", IS_RACE(m) ? "sys2mcpu.bin" : "c68.bin");

   for (i = 0; i < (size_t)m->mains; i++)
      order_words(m->program[i], PROGRAM_SIZE(i) / 2);
   order_words(m->data, DATA_SIZE / 2);
   order_words(m->more_data, DATA_SIZE / 2);
   order_words(m->sample_rom, SAMPLE_SIZE / 2);
   order_words(m->c67_program, C67_WORDS);
   m->point_mask = POINT_SIZE / 4 - 1;
   if (HAS_ONE_DSP(m))
   {
      /* Words of 16 bits, from the last one for the room that they need */
      m->point_mask    = 1;
      while ((m->point_mask + 1) * 2 < points && m->point_mask < POINT_SIZE / 4 - 1)
         m->point_mask = m->point_mask * 2 + 1;
      for (i = POINT_SIZE / 4; i-- > 0;)
         m->points[i]  = (UINT32)bytes[i * 2] << 8 | bytes[i * 2 + 1];
   }
   else
      for (i = 0; i < POINT_SIZE / 4; i++)
         m->points[i]  = (UINT32)bytes[i * 4 + 1] << 16 | (UINT32)bytes[i * 4 + 2] << 8 | bytes[i * 4 + 3];
   if (m->kind == SOLVALOU)
      m->program[MASTER][0x20CE6 / 2] = 0;
   return true;
}

/******************************************************************************
 Setup
******************************************************************************/

bool namco21_is_for(const game_t *game)
{
   return !strcmp(game->stepping, "S21");
}

static void init_mains(namco21_t *m)
{
   int i;

   for (i = 0; i < m->mains; i++)
   {
      namco21_main_t *cpu = &m->main[i];
      cpu->board          = m;
      cpu->index          = i;
      bus_init(&cpu->bus, cpu);
      cpu->bus.read8      = read8;
      cpu->bus.read16     = read16;
      cpu->bus.read32     = read32;
      cpu->bus.write8     = write8;
      cpu->bus.write16    = write16;
      cpu->bus.write32    = write32;
      cpu->bus.steady     = is_steady;
      cpu->bus.rom        = (const UINT8 *)m->program[i];
      cpu->bus.rom_size   = PROGRAM_SIZE(i);
      M68KInit(&cpu->bus, acknowledge_irq);
      M68KGetContext(&cpu->context);
   }
}

static void init_dsps(namco21_t *m)
{
   tms32025_bus_t *bus  = &m->dsp_bus[MASTER];
   int i;

   for (i = 0; i < 2; i++)
   {
      m->dsp_bus[i].object        = m;
      m->dsp_bus[i].read_program  = no_read;
      m->dsp_bus[i].read_data     = no_read;
      m->dsp_bus[i].write_data    = no_write;
      m->dsp_bus[i].bio           = slave_bio;
   }
   if (HAS_ONE_DSP(m))
   {
      bus->program[0]   = m->dsp_program[MASTER];
      for (i = 0; i < 8; i++)
         bus->data_read[8 + i] = &m->model_ram[i << TMS32025_PAGE_SHIFT];
      bus->write_program = driver_write_program;
      bus->read_data    = driver_read_data;
      bus->write_data   = driver_write_data;
      bus->read_io      = driver_read_io;
      bus->write_io     = driver_write_io;
      bus->bio          = driver_bio;
   }
   else
   {
      for (i = 0; i < 4; i++)
         bus->program[8 + i] = &m->dsp_program[MASTER][i << TMS32025_PAGE_SHIFT];
      for (i = 0; i < 8; i++)
         bus->data_read[8 + i] = &m->dsp_ram[i << TMS32025_PAGE_SHIFT];
      bus->write_program = master_write_program;
      bus->read_data    = master_read_data;
      bus->write_data   = master_write_data;
      bus->read_io      = master_read_io;
      bus->steady       = master_steady;
      bus->write_io     = master_write_io;
   }
   tms32025_init(&m->dsp[MASTER], bus, HAS_ONE_DSP(m) ? NULL : m->c67_program);

   bus                  = &m->dsp_bus[SLAVE];
   bus->program[8]      = m->dsp_program[SLAVE];
   bus->write_program   = slave_write_program;
   bus->read_io         = slave_read_io;
   bus->steady          = slave_steady;
   bus->write_io        = slave_write_io;
   tms32025_init(&m->dsp[SLAVE], bus, m->c67_program);
}

static void init_sound(namco21_t *m)
{
   int i;

   m->sound_bus.object = m;
   m->sound_bus.read   = sound_read;
   m->sound_bus.write  = sound_write;
   for (i = 0; i < 4; i++)
      m->sound_bus.page[12 + i] = &m->sound_program[i * 0x1000];
   for (i = 0; i < 2; i++)
      m->sound_bus.page[8 + i]  = &m->sound_ram[i * 0x1000];
   m6809_init(&m->sound, &m->sound_bus);
   c140_init(&m->c140, m->sample_rom, SAMPLE_SIZE / 2);
   ym2151_init(&m->ym);
   m->resampler.filter = m->filter;
   m->resampler.rows   = FILTER_ROWS;
   resampler_set_rates(&m->resampler, C140_RATE, YM_RATE);
}

static bool init_video(namco21_t *m)
{
   namco21_video_memory_t memory;

   m->video = (namco21_video_t *)malloc(sizeof(*m->video));
   if (!m->video)
      return false;
   memset(&memory, 0, sizeof(memory));
   memory.palette         = m->palette_ram;
   memory.palette_more    = m->palette_more;
   memory.sprite_ram      = m->sprite_ram;
   memory.sprite_position = m->state.sprite_position;
   memory.sprite_texels   = m->sprite_texels;
   memory.sprite_tiles    = SPRITE_SIZE / 0x100;
   memory.long_fades      = m->kind == SOLVALOU || HAS_ONE_DSP(m);
   memory.bitmap          = IS_RACE(m);
   memory.driver          = m->kind == DRIVERS_EYES;
   namco21_video_init(m->video, &memory);
   return true;
}

bool namco21_load(namco21_t *m, const game_t *game, rom_set_t *roms)
{
   const char *name = *game->parent ? game->parent : game->name;
   int i;

   m->game = *game;
   m->kind = -1;
   for (i = 0; i < (int)ARRAY_SIZE(names); i++)
      if (!strcmp(name, names[i]))
         m->kind = i;
   if (m->kind < 0)
   {
      ErrorLog("Namco System 21: '%s' is not a game that is known.", game->name);
      return false;
   }
   m->mains       = IS_RACE(m) ? 3 : 2;
   m->cycles      = IS_RACE(m) ? &cycles_race : &cycles_c67;
   m->sound_banks = (UINT32)MAX(rom_set_region_size(roms, "audiocpu") / BANK_SIZE, 1);
   m->memory      = (UINT8 *)calloc(1, divide_memory(m, NULL));
   if (m->memory)
      divide_memory(m, m->memory);
   if (!m->memory || !init_video(m))
   {
      ErrorLog("There is not enough memory for the Namco System 21.");
      return false;
   }
   if (!load_roms(m, roms))
      return false;

   m->c68_bus.object      = m;
   m->c68_bus.read        = c68_read;
   m->c68_bus.write       = c68_write;
   m->c68_bus.read_port   = c68_read_port;
   m->c68_bus.write_port  = c68_write_port;
   m->c68_bus.read_analog = c68_read_analog;
   m740_init(&m->c68, &m->c68_bus);
   m->c65_bus.object      = m;
   m->c65_bus.rom         = m->c65_program;
   m->c65_bus.read        = c65_read;
   m->c65_bus.write       = c65_write;
   hd63705_init(&m->c65, &m->c65_bus);
   init_mains(m);
   init_dsps(m);
   init_sound(m);
   m->buttons      = 0xFF;
   m->more_buttons = 0xFF;
   m->coins        = 0xFF;
   m->gearbox      = 0xFF;
   m->dips         = 0xFF;
   namco21_clear_nvram(m);

   InfoLog("Title:          %s", m->game.title);
   InfoLog("ROM Set:        %s", m->game.name);
   InfoLog("Developer:      %s", m->game.manufacturer);
   InfoLog("Year:           %u", m->game.year);
   InfoLog("Hardware:       Namco System 21");
   return true;
}

namco21_t *namco21_create(const config_t *config)
{
   namco21_t *m = (namco21_t *)calloc(1, sizeof(*m));
   if (m)
      m->config = config;
   return m;
}

void namco21_free(namco21_t *m)
{
   if (!m)
      return;
   net_ring_disconnect();
   if (running_board == m)
      running_board = NULL;
   tms32025_free(&m->dsp[MASTER]);
   tms32025_free(&m->dsp[SLAVE]);
   free(m->video);
   free(m->memory);
   free(m);
}
