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
 * System32.c
 *
 * The Sega System 32 and System Multi 32: see System32.h.
 *
 * How the hardware works is what MAME found out (Aaron Giles and others), with the corrections of Supermodel's port of it.
 * Portions Copyright (c) the authors of those parts of MAME, used under the BSD 3-Clause License: see
 * Docs/THIRD_PARTY_NOTICES.txt.
 *
 * What the V60 has at which address, each of these again and again in its megabyte:
 *
 *    000000   program, 2 MB, half of which is at F00000 too     801000   its registers
 *    200000   RAM, 64 KB                                         810000   RAM that two boards have, 818000 which one it is
 *    300000   video RAM, 128 KB                                  A00000   RAM that the V25 has too, or a DSP
 *    400000   sprite RAM, 128 KB                                 C00000   controls, and 50 a converter for analog ones
 *    500000   registers of the sprites                           D00000   interrupts and timers
 *    600000   palette, 610000 the mixer                          D80000   a random number
 *    700000   RAM that the Z80 has too, 8 KB                     E00000   how long the bus takes
 *    800000   RAM of the communication board
 *
 * A Multi 32 has those of its second screen at 680000 and C80000, and twice the RAM.
 *
 * The Z80:
 *
 *    0000   its program, and at A000 a bank of it                80, 90   the YM3438
 *    C000   the RF5C68, or the MultiPCM                          A0, B0   the bank, or that of the samples
 *    E000   RAM that the V60 has too                             C0, D0   interrupts. F1 is only a byte.
 */

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "System32.h"

/* The board goes on in quarters of a line */
#define LINES            262
#define SLICES           4
#define SLICES_A_SECOND  (60 * LINES * SLICES)
#define BLANKING_LINE    SYSTEM32_HEIGHT

/* Clocks a second */
#define MAIN_CLOCKS(m)   ((m)->multi32 ? 20000000 : 16107950)
#define SOUND_CLOCKS(m)  ((m)->multi32 ? 8000000 : 8053975)
#define V25_CLOCKS       10000000
#define MULTIPCM_CLOCK   10000000

/* The RF5C68 makes 12500000 / 384 samples a second, the MultiPCM 10000000 / 224. That is so many to as many clocks of the
 * Z80, and for the resampler so many to those of a YM3438. */
#define PCM_SAMPLES(m)   ((m)->multi32 ? 5 : 15625)
#define PCM_CLOCKS(m)    ((m)->multi32 ? 896 : 3865908)
#define PCM_RATE(m)      ((m)->multi32 ? 45 : 187500)
#define YM_RATE(m)       ((m)->multi32 ? 56 : 322159)
#define FILTER_ROWS      513

#define PROGRAM_SIZE     0x200000
#define WORK_SIZE(m)     ((m)->multi32 ? 0x20000u : 0x10000u)
#define VIDEO_SIZE       (SYSTEM32_VIDEO_WORDS * sizeof(UINT16))
#define SPRITE_SIZE      (SYSTEM32_SPRITE_WORDS * sizeof(UINT16))
#define PALETTE_SIZE     (SYSTEM32_COLOURS * sizeof(UINT16))
#define MIXER_SIZE       (SYSTEM32_MIXER_WORDS * sizeof(UINT16))
#define SHARED_SIZE      0x2000
#define DUAL_SIZE        0x800
#define PROTECTION_SIZE  0x10000
#define SAMPLE_SIZE      0x400000

#define BIT(value, n)    ((value) >> (n) & 1)
#define HAS_BALLS(m)     ((m)->kind == SONIC)

/* The games that have something of their own */
enum
{
   OTHER = 0, AIR_RESCUE, ALIEN_3, ARABIAN_FIGHT, BURNING_RIVAL, DARK_EDGE, DRAGON_BALL, EXHAUST_NOTE, GOLDEN_AXE, HARD_DUNK,
   HOLOSSEUM, J_LEAGUE, OUTRUNNERS, RAD_MOBILE, RAD_RALLY, SLIP_STREAM, SONIC, SPIDER_MAN, STADIUM_CROSS, SUPER_LAP
};

static const struct { const char *name; int kind; } kinds[] =
{
   { "jleague",  J_LEAGUE },      { "jleagueo", J_LEAGUE },   /* not the others of their family */
   { "arescueu", AIR_RESCUE },    { "arescue",  AIR_RESCUE }, { "alien3",   ALIEN_3 },       { "arabfgt",  ARABIAN_FIGHT },
   { "brival",   BURNING_RIVAL }, { "darkedge", DARK_EDGE },  { "dbzvrvs",  DRAGON_BALL },   { "f1en",     EXHAUST_NOTE },
   { "ga2",      GOLDEN_AXE },    { "harddunk", HARD_DUNK },  { "holo",     HOLOSSEUM },     { "orunners", OUTRUNNERS },
   { "radm",     RAD_MOBILE },    { "radr",     RAD_RALLY },  { "slipstrm", SLIP_STREAM },   { "sonic",    SONIC },
   { "spidman",  SPIDER_MAN },    { "scross",   STADIUM_CROSS }, { "f1lap", SUPER_LAP }
};

static const char *const us_coins[] = { "ga2u", "arabfgtu", "spidmanu" };

/* What the opcodes of the V25 stand for, the others for nothing */
static const UINT8 opcodes_ga2[][2] =
{
   { 0x02, 0xEA }, { 0x05, 0x8B }, { 0x1F, 0xFA }, { 0x2A, 0x3B }, { 0x2C, 0x49 }, { 0x35, 0xE8 },
   { 0x38, 0x75 }, { 0x3D, 0x3A }, { 0x44, 0x8D }, { 0x4C, 0xBF }, { 0x4E, 0x88 }, { 0x53, 0x81 },
   { 0x70, 0x02 }, { 0x7F, 0xBC }, { 0x83, 0x8A }, { 0x8A, 0x83 }, { 0x9D, 0xB8 }, { 0x9E, 0x26 },
   { 0xAD, 0xB5 }, { 0xAF, 0xEB }, { 0xBB, 0xB2 }, { 0xC3, 0xC3 }, { 0xD8, 0xB9 }, { 0xD9, 0xBB },
   { 0xDB, 0x43 }, { 0xF2, 0x8E }, { 0xFB, 0xBE }, { 0xFD, 0x80 }
};

static const UINT8 opcodes_arabfgt[][2] =
{
   { 0x02, 0x43 }, { 0x06, 0x83 }, { 0x0A, 0xEA }, { 0x0D, 0xBC }, { 0x0E, 0x73 }, { 0x20, 0x3A },
   { 0x23, 0xBE }, { 0x2E, 0x80 }, { 0x31, 0xB5 }, { 0x37, 0x26 }, { 0x4B, 0xE8 }, { 0x4C, 0x8D },
   { 0x4E, 0x8B }, { 0x53, 0xFA }, { 0x55, 0x8A }, { 0x77, 0xBA }, { 0x78, 0x88 }, { 0x97, 0xBB },
   { 0xAD, 0x75 }, { 0xAF, 0xBF }, { 0xB8, 0x03 }, { 0xB9, 0x3B }, { 0xBA, 0x8E }, { 0xBB, 0x74 },
   { 0xBE, 0x81 }, { 0xC3, 0xC3 }, { 0xD7, 0xB9 }, { 0xD8, 0xB2 }, { 0xDD, 0x49 }, { 0xE8, 0xEB },
   { 0xFE, 0x02 }, { 0xFF, 0xB8 }
};

/* Interrupts of the V60 and of the Z80 */
enum { BLANKING_BEGINS = 0, BLANKING_ENDS, FROM_SOUND, TIMER_0, TIMER_1 };
enum { FROM_YM3438 = 0, FROM_MAIN };

static UINT64 timing_ticks(void)
{
   return (UINT64)cpu_features_get_perf_counter();
}

static INLINE void write_half(UINT16 *word, UINT32 data, UINT32 mask)
{
   *word = (UINT16)((*word & ~mask) | (data & mask));
}

static INLINE UINT16 get_word(const UINT8 *bytes)
{
   return (UINT16)(bytes[0] | bytes[1] << 8);
}

static INLINE void put_word(UINT8 *bytes, UINT32 data, UINT32 mask)
{
   if (mask & 0xFF)
      bytes[0] = (UINT8)data;
   if (mask & 0xFF00)
      bytes[1] = (UINT8)(data >> 8);
}

/* There is one V60, which is the board's from now on */
static void select_v60(system32_board_t *b)
{
   system32_t *m = b->machine;

   if (m->in_v60 == b->number)
      return;
   v60_exchange(m->other_v60);
   m->in_v60     = b->number;
}

/******************************************************************************
 Interrupts
******************************************************************************/

static void update_interrupt(system32_board_t *b)
{
   select_v60(b);
   v60_set_irq((b->state.interrupts[7] & ~b->state.interrupts[6] & 0x1F) != 0);
}

static void request(system32_board_t *b, int which)
{
   b->state.interrupts[7] |= (UINT8)(1 << which);
   update_interrupt(b);
}

static int acknowledge(void *object)
{
   const UINT8 *interrupts = ((const system32_board_t *)object)->state.interrupts;
   const unsigned on       = interrupts[7] & ~interrupts[6];
   int i;

   for (i = 0; i < 5; i++)
      if (BIT(on, i))
         return interrupts[i];
   return 0;
}

static void update_sound_interrupt(system32_board_t *b)
{
   system32_state_t *s = &b->state;
   const unsigned on   = s->sound_requests & ~s->sound_routes[3] & 7;
   int i;

   for (i = 0; i < 3; i++)
      if (BIT(on, i))
      {
         s->sound_vector = (UINT8)(i * 2);
         break;
      }
   z80_set_int(&b->z80, on != 0);
}

static void request_sound(system32_board_t *b, int which, bool on)
{
   system32_state_t *s = &b->state;
   int i;

   for (i = 0; i < 3; i++)
      if (s->sound_routes[i] == which)
         s->sound_requests = (UINT8)(on ? s->sound_requests | 1 << i : s->sound_requests & ~(1 << i));
   update_sound_interrupt(b);
}

static int acknowledge_sound(z80_t *z80)
{
   return ((const system32_board_t *)((const UINT8 *)z80 - offsetof(system32_board_t, z80)))->state.sound_vector;
}

/* Timer 0 counts 2048 clocks of the board, that are those of a V60, and timer 1 256 of 3.125 MHz */
static void start_timer(system32_board_t *b, int timer)
{
   system32_state_t *s  = &b->state;
   const INT64 count    = s->timer_counts[timer * 2] | (s->timer_counts[timer * 2 + 1] & 15) << 8;

   if (!count)
      return;
   if (timer)
      s->timers[timer]  = count * 0x100 * MAIN_CLOCKS(b->machine) / 3125000;
   else
      s->timers[timer]  = b->machine->multi32 ? count * 0xA00 : count * 0x800;
   /* run_main() takes off all of a run when it is over */
   s->timers[timer]    += v60_cycles_run();
}

static void run_timers(system32_board_t *b, int clocks)
{
   int i;

   for (i = 0; i < 2; i++)
   {
      INT64 *left = &b->state.timers[i];

      if (*left < 0)
         continue;
      *left      -= clocks;
      if (*left <= 0)
      {
         *left    = -1;
         request(b, TIMER_0 + i);
      }
   }
}

static void write_interrupts(system32_board_t *b, unsigned reg, UINT8 data)
{
   system32_state_t *s = &b->state;

   switch (reg)
   {
      case 6:
         s->interrupts[6]           = data;
         update_interrupt(b);
         break;
      case 7:
         s->interrupts[7]          &= data;
         update_interrupt(b);
         break;
      case 8:
      case 9:
      case 10:
      case 11:
         s->timer_counts[reg - 8]   = data;
         start_timer(b, (int)(reg - 8) >> 1);
         break;
      case 12:
      case 13:
      case 14:
      case 15:
         request_sound(b, FROM_MAIN, true);
         break;
      default:
         s->interrupts[reg]         = data;
         break;
   }
}

/******************************************************************************
 Controls and Outputs
******************************************************************************/

static UINT64 eeprom_clock(void *object)
{
   const system32_board_t *b = (const system32_board_t *)object;

   return b->state.clocks + (UINT64)(b->machine->in_v60 == b->number ? v60_cycles_run() : 0);
}

/* A Multi 32 has it at its second chip for the controls */
static void write_eeprom(system32_board_t *b, UINT8 data)
{
   eeprom_write(&b->eeprom, BIT(data, 5), BIT(data, 6), BIT(data, 7));
}

static UINT8 read_io_port(system32_board_t *b, int chip, unsigned port)
{
   if (port == 5)
      return (UINT8)((b->ports[chip][5] & 0x7F) | eeprom_read(&b->eeprom) << 7);
   return port < 5 && port != 3 ? b->ports[chip][port] : 0xFF;
}

static void write_io_port(system32_board_t *b, int chip, unsigned port, UINT8 data)
{
   const int kind     = b->machine->kind;
   outputs_t *outputs = b->number || chip ? NULL : b->machine->outputs;

   if (port == 3)
   {
      if (!b->machine->multi32)
         write_eeprom(b, data);
      if (outputs && (kind == RAD_MOBILE || kind == RAD_RALLY || kind == SUPER_LAP || kind == EXHAUST_NOTE || kind == AIR_RESCUE))
         outputs->values[OUTPUT_LAMP_START] = BIT(data, 2);
   }
   else if (port == 6 && outputs && kind == RAD_RALLY)
      outputs->values[OUTPUT_LAMP_LEADER]   = BIT(data, 1);
   else if (port == 6 && outputs && kind == RAD_MOBILE)       /* its lights, and the wiper */
   {
      outputs->values[OUTPUT_LAMP_VIEW1]    = BIT(data, 0);
      outputs->values[OUTPUT_LAMP_VIEW2]    = BIT(data, 1);
   }
   else if (port == 7)
   {
      if (chip)
         write_eeprom(b, data);
      else
         b->state.tile_bank = data;
   }
}

static void write_io_control(system32_board_t *b, int chip, UINT8 data)
{
   system32_state_t *s    = &b->state;

   s->io[chip].control    = data;
   s->display_on[chip]    = BIT(data, 1);
   if (chip)
      return;
   if (s->sound_held && BIT(data, 2))
   {
      z80_reset(&b->z80);
      z80_wait_end(&b->z80_wait);
      update_sound_interrupt(b);         /* the line stays as it is */
   }
   s->sound_held          = !BIT(data, 2);
}

static UINT8 read_io(system32_board_t *b, int chip, unsigned reg)
{
   const system32_io_t *io = &b->state.io[chip];

   if (reg < 8)
      return BIT(io->writes, reg) ? io->latches[reg] : read_io_port(b, chip, reg);
   if (reg < 12)
      return (UINT8)"SEGA"[reg - 8];
   return reg & 1 ? io->writes : io->control;
}

static void write_io(system32_board_t *b, int chip, unsigned reg, UINT8 data)
{
   system32_io_t *io = &b->state.io[chip];
   unsigned i;

   if (reg < 8)
   {
      if (BIT(io->writes, reg))
         write_io_port(b, chip, reg, data);
      io->latches[reg] = data;
   }
   else if (reg == 14)
      write_io_control(b, chip, data);
   else if (reg == 15)
   {
      for (i = 0; i < 8; i++)
         if (BIT(io->writes ^ data, i))
            write_io_port(b, chip, i, BIT(data, i) ? io->latches[i] : 0);
      io->writes       = data;
   }
}

/* Of its modes that of plain ports. Port C is two halves. */
static UINT8 read_ppi(const system32_board_t *b, unsigned reg)
{
   const system32_state_t *s = &b->state;
   const UINT8 control       = s->ppi_control;
   unsigned inputs;

   switch (reg)
   {
      case 0:  inputs = BIT(control, 4) ? 0xFF : 0;                                     break;
      case 1:  inputs = BIT(control, 1) ? 0xFF : 0;                                     break;
      case 2:  inputs = (BIT(control, 3) ? 0xF0u : 0) | (BIT(control, 0) ? 15u : 0);    break;
      default: return control;
   }
   return (UINT8)((b->more_ports[reg] & inputs) | (s->ppi[reg] & ~inputs));
}

static void write_ppi(system32_state_t *s, unsigned reg, UINT8 data)
{
   if (reg < 3)
      s->ppi[reg]      = data;
   else if (data & 0x80)
   {
      s->ppi_control   = data;
      memset(s->ppi, 0, sizeof(s->ppi));
   }
   else
   {
      const unsigned bit = data >> 1 & 7;
      s->ppi[2]        = (UINT8)((s->ppi[2] & ~(1u << bit)) | (data & 1u) << bit);
   }
}

/* 12 bits of a ball: the lower ones first, and x before y */
static UINT8 read_ball(const system32_state_t *s, unsigned reg)
{
   const system32_ball_t *ball = &s->balls[reg >> 2];
   const int count             = reg & 2 ? ball->y - ball->from_y : ball->x - ball->from_x;

   return (UINT8)((reg & 1 ? count >> 8 & 15 : count) & 0xFF);
}

/* The converter has a bit for each read, the highest one first */
static UINT16 read_controls_at(system32_board_t *b, UINT32 addr)
{
   const system32_t *m = b->machine;
   const int chip      = m->multi32 ? (int)BIT(addr, 19) : 0;
   const unsigned reg  = addr >> 1 & 0x3F;

   if (reg < 0x10)
      return 0xFF00 | read_io(b, chip, reg);
   if (chip)
      return 0xFFFF;
   if (m->has_ppi && reg >= 0x30 && reg < 0x34)
      return 0xFF00 | read_ppi(b, reg - 0x30);
   if (HAS_BALLS(m))
      return reg >= 0x20 && reg < 0x2C ? 0xFF00 | read_ball(&b->state, reg - 0x20) : 0xFFFF;
   if (reg >= 0x28 && reg < 0x2C)
   {
      const UINT16 data = (UINT16)(0xFF7F | (b->state.analog_shift & 0x80));
      b->state.analog_shift = (UINT8)(b->state.analog_shift << 1);
      return data;
   }
   return 0xFFFF;
}

static void write_controls_at(system32_board_t *b, UINT32 addr, UINT8 data)
{
   const system32_t *m = b->machine;
   system32_state_t *s = &b->state;
   const int chip      = m->multi32 ? (int)BIT(addr, 19) : 0;
   const unsigned reg  = addr >> 1 & 0x3F;

   if (reg < 0x10)
      write_io(b, chip, reg, data);
   else if (chip)
      return;
   else if (m->has_ppi && reg >= 0x30 && reg < 0x34)
      write_ppi(s, reg - 0x30, data);
   else if (m->multi32 && reg == 0x30)
      s->analog_bank   = data & 1;
   else if (HAS_BALLS(m))
   {
      if (reg >= 0x20 && reg < 0x2C)
      {
         system32_ball_t *ball = &s->balls[(reg - 0x20) >> 2];
         ball->from_x  = ball->x;
         ball->from_y  = ball->y;
      }
   }
   else if (reg >= 0x28 && reg < 0x2C)
   {
      /* The last two of a Multi 32 are those of one player or the other */
      const unsigned channel = reg & 3;
      s->analog_shift  = b->analog[m->multi32 && channel >= 2 && s->analog_bank ? channel + 4 : channel];
   }
}

/******************************************************************************
 The palette
******************************************************************************/

/* The upper half of it is the same again, with the lowest bits of a colour together: xBGRBBBBGGGGRRRR */
static INLINE UINT16 to_other_half(UINT32 colour)
{
   return (UINT16)((colour & 0x8000) | (colour << 4 & 0x4000) | (colour << 8 & 0x2000) | (colour << 12 & 0x1000)
         | (colour >> 3 & 0xF00) | (colour >> 2 & 0xF0) | (colour >> 1 & 15));
}

static INLINE UINT16 from_other_half(UINT32 colour)
{
   return (UINT16)((colour & 0x8000) | (colour >> 4 & 0x400) | (colour >> 8 & 0x20) | (colour >> 12 & 1)
         | (colour << 3 & 0x7800) | (colour << 2 & 0x3C0) | (colour << 1 & 0x1E));
}

static UINT16 read_palette(const system32_board_t *b, int screen, UINT32 index)
{
   const UINT16 colour = b->palette[screen][index & (SYSTEM32_COLOURS - 1)];

   return index & SYSTEM32_COLOURS ? to_other_half(colour) : colour;
}

static void write_palette(system32_board_t *b, int screen, UINT32 index, UINT32 data, UINT32 mask)
{
   /* With blending both halves of the colours get it */
   const int count = b->mixer[screen][0x4E / 2] & 0x880 ? 2 : 1;
   int i;

   for (i = 0; i < count; i++, index ^= 0x2000)
   {
      UINT16 *colour    = &b->palette[screen][index & (SYSTEM32_COLOURS - 1)];

      if (index & SYSTEM32_COLOURS)
      {
         UINT16 other   = to_other_half(*colour);

         write_half(&other, data, mask);
         *colour        = from_other_half(other);
      }
      else
         write_half(colour, data, mask);
   }
}

/******************************************************************************
 Protections
******************************************************************************/

static UINT16 work_word(const system32_board_t *b, UINT32 at)
{
   return get_word(&b->work_ram[at]);
}

static void set_work_word(system32_board_t *b, UINT32 at, UINT32 data)
{
   put_word(&b->work_ram[at], data, 0xFFFF);
}

/* SegaSonic: a chip that sees how many levels are done puts the next one there */
static void load_sonic_level(system32_board_t *b)
{
   const UINT32 done  = work_word(b, 0xE5C4);
   const UINT8 *order = &b->machine->program[0x263A + done * 2];

   set_work_word(b, 0xF06E, done ? (UINT32)(order[-1] | order[-2] << 8) : 7);
   set_work_word(b, 0xF0BC, 0);
   set_work_word(b, 0xF0BE, 0);
}

/* What some of these do that are in the program's RAM, when it writes there */
static void work_ram_written(system32_board_t *b, UINT32 addr)
{
   const system32_t *m = b->machine;

   if (m->kind == SONIC && addr == 0x20E5C4 && !strcmp(m->game.name, "sonic"))
      load_sonic_level(b);
   else if (m->kind == J_LEAGUE && addr == 0x20F700)          /* the other team */
      b->work_ram[0xF708] = m->program[(0x7BBC0 + work_word(b, 0xF700) * 2) & (PROGRAM_SIZE - 1)];
   else if (m->kind == J_LEAGUE && addr == 0x20F704)
      b->work_ram[0x16]   = b->work_ram[0xF704];
}

/* and others at each vertical blank */
static void run_protection(system32_board_t *b)
{
   UINT8 *ram = b->work_ram;

   if (b->machine->kind == DARK_EDGE)
   {
      set_work_word(b, 0xF072, 0);
      set_work_word(b, 0xF082, 0);
      if (ram[0xA12C] && !--ram[0xA12C])
         ram[0xA12E] = 1;
   }
   else if (b->machine->kind == SUPER_LAP && strcmp(b->machine->game.name, "f1lapt"))
   {
      ram[0xF7C6]    = 0;
      if (ram[0xEE81] == 0xFF)
         ram[0xEE81] = 0;
   }
}

/* Air Rescue has a DSP that is asked for a few things */
static UINT16 read_dsp(system32_state_t *s, unsigned index)
{
   if (index == 2 && s->dsp[0] == 3)
   {
      s->dsp[0] = 0x8000;
      s->dsp[1] = 1;
   }
   else if (index == 2 && s->dsp[0] == 6)
      s->dsp[0] = (UINT16)(s->dsp[1] * 4);
   return s->dsp[index];
}

static UINT8 protection_read(void *object, UINT32 addr)
{
   const system32_board_t *b = (const system32_board_t *)object;

   return (addr >> 16 & 15) == 1 ? b->dual_ram[addr & (DUAL_SIZE - 1)] : 0;
}

static void protection_write(void *object, UINT32 addr, UINT8 data)
{
   if ((addr >> 16 & 15) == 1)
      ((system32_board_t *)object)->dual_ram[addr & (DUAL_SIZE - 1)] = data;
}

/******************************************************************************
 The Bus of the V60
******************************************************************************/

/* Cycles of 3 to 5 clocks, by the codes that the program gives for each megabyte. With a V70 that is not done. */
static void set_bus_code(system32_board_t *b, unsigned index, UINT8 code)
{
   UINT8 clocks[16];
   int i;

   b->state.bus_codes[index] = code & 3;
   if (b->machine->multi32)
      return;
   for (i = 0; i < 16; i++)
      clocks[i]              = b->state.bus_codes[i] == 1 ? 3 : b->state.bus_codes[i] == 3 ? 5 : 4;
   v60_set_bus_clocks(clocks);
}

static UINT16 read_word(system32_board_t *b, UINT32 addr)
{
   system32_t *m       = b->machine;
   system32_state_t *s = &b->state;
   const int screen    = m->multi32 ? (int)BIT(addr, 19) : 0;

   switch (addr >> 20 & 15)
   {
      case 0x0:
      case 0x1:
         return get_word(&m->program[addr & (PROGRAM_SIZE - 2)]);
      case 0x2:
         return get_word(&b->work_ram[addr & (WORK_SIZE(m) - 2)]);
      case 0x3:
         return b->video_ram[addr >> 1 & (SYSTEM32_VIDEO_WORDS - 1)];
      case 0x4:
         return b->sprite_ram[addr >> 1 & (SYSTEM32_SPRITE_WORDS - 1)];
      case 0x5:
         return 0xFF00 | system32_video_read_control(&b->video, addr >> 1 & 7);
      case 0x6:
         if (addr & 0x10000)
            return b->mixer[screen][addr >> 1 & (SYSTEM32_MIXER_WORDS - 1)];
         return read_palette(b, screen, addr >> 1 & 0x7FFF);
      case 0x7:
         return get_word(&b->shared_ram[addr & (SHARED_SIZE - 2)]);
      case 0x8:
         addr &= 0xFFFFE;
         if (addr < 0x1000)
            return 0xFF00 | b->comm.state.ram[addr >> 1];
         if (addr < 0x1004)
            return 0xFF00 | system32_comm_read(&b->comm, addr >> 1 & 1);
         if (m->boards[1] && addr >= 0x10000 && addr < 0x11000)
            return m->link_ram[addr >> 1 & 0x7FF];
         if (m->boards[1] && addr >= 0x18000 && addr < 0x18004)
            return (UINT16)b->number;
         break;
      case 0xA:
         addr &= 0xFFFFE;
         if (m->has_v25 && addr < 0x1000)
            return 0xFF00 | b->dual_ram[addr >> 1];
         if (m->kind == AIR_RESCUE && !b->number && addr < 8)
            return read_dsp(s, addr >> 1);
         break;
      case 0xC:
         return read_controls_at(b, addr);
      case 0xD:                          /* registers of the interrupts can't be read */
         if (!(addr & 0x80000))
            break;
         s->random = s->random * 1664525 + 1013904223;
         return (UINT16)(s->random >> 16);
      case 0xF:
         return get_word(&m->program[addr & 0xFFFFE]);
   }
   return 0xFFFF;
}

static void write_word(system32_board_t *b, UINT32 addr, UINT32 data, UINT32 mask)
{
   system32_t *m       = b->machine;
   const int screen    = m->multi32 ? (int)BIT(addr, 19) : 0;
   const bool is_low   = (mask & 0xFF) != 0;

   switch (addr >> 20 & 15)
   {
      case 0x2:
         put_word(&b->work_ram[addr & (WORK_SIZE(m) - 2)], data, mask);
         if (m->kind == SONIC || m->kind == J_LEAGUE)
            work_ram_written(b, addr & 0xFFFFFE);
         break;
      case 0x3:
         write_half(&b->video_ram[addr >> 1 & (SYSTEM32_VIDEO_WORDS - 1)], data, mask);
         break;
      case 0x4:
         write_half(&b->sprite_ram[addr >> 1 & (SYSTEM32_SPRITE_WORDS - 1)], data, mask);
         break;
      case 0x5:
         if (is_low)
            system32_video_write_control(&b->video, addr >> 1 & 7, (UINT8)data);
         break;
      case 0x6:
         if (addr & 0x10000)
            write_half(&b->mixer[screen][addr >> 1 & (SYSTEM32_MIXER_WORDS - 1)], data, mask);
         else
            write_palette(b, screen, addr >> 1 & 0x7FFF, data, mask);
         break;
      case 0x7:
         put_word(&b->shared_ram[addr & (SHARED_SIZE - 2)], data, mask);
         z80_wait_end(&b->z80_wait);
         break;
      case 0x8:
         addr &= 0xFFFFE;
         if (addr < 0x1000 && is_low)
            b->comm.state.ram[addr >> 1] = (UINT8)data;
         else if (addr >= 0x1000 && addr < 0x1004 && is_low)
            system32_comm_write(&b->comm, addr >> 1 & 1, (UINT8)data);
         else if (m->boards[1] && addr >= 0x10000 && addr < 0x11000)
            write_half(&m->link_ram[addr >> 1 & 0x7FF], data, mask);
         break;
      case 0xA:
         addr &= 0xFFFFE;
         if (m->has_v25 && addr < 0x1000 && is_low)
            b->dual_ram[addr >> 1]       = (UINT8)data;
         else if (m->kind == AIR_RESCUE && !b->number && addr < 8)
            write_half(&b->state.dsp[addr >> 1], data, mask);
         else if (m->kind == DRAGON_BALL && addr < 0x80000)
            set_work_word(b, 0x80C8, work_word(b, 0x44));
         break;
      case 0xC:
         if (is_low)
            write_controls_at(b, addr, (UINT8)data);
         break;
      case 0xD:
         if (addr & 0x80000)
            break;
         if (is_low)
            write_interrupts(b, addr & 14, (UINT8)data);
         if (mask & 0xFF00)
            write_interrupts(b, (addr & 14) + 1, (UINT8)(data >> 8));
         break;
      case 0xE:
         if (addr & 0xFFFF0)
            break;
         if (is_low)
            set_bus_code(b, addr & 14, (UINT8)data);
         if (mask & 0xFF00)
            set_bus_code(b, (addr & 14) + 1, (UINT8)(data >> 8));
         break;
   }
}

static UINT16 read16(void *object, UINT32 addr)
{
   system32_board_t *b = (system32_board_t *)object;

   /* Burning Rival: some that a chip has written to */
   if (b->machine->kind == BURNING_RIVAL && ((addr & 0xFFFFF8) == 0x20BA00) && (addr & 6) != 2)
      return 0;
   return read_word(b, addr);
}

static UINT8 read8(void *object, UINT32 addr)
{
   return (UINT8)(read_word((system32_board_t *)object, addr & ~1u) >> (addr & 1) * 8);
}

static void write16(void *object, UINT32 addr, UINT16 data)
{
   write_word((system32_board_t *)object, addr, data, 0xFFFF);
}

static void write8(void *object, UINT32 addr, UINT8 data)
{
   const unsigned shift = (addr & 1) * 8;

   write_word((system32_board_t *)object, addr & ~1u, (UINT32)data << shift, 0xFFu << shift);
}

/* Memory: nothing else writes there while the V60 runs */
static bool is_steady(void *object, UINT32 addr)
{
   (void)object;
   return (addr >> 20 & 15) < 8 && (addr >> 20 & 15) != 5;
}

/******************************************************************************
 Sound
******************************************************************************/

/* The samples of the chips that begin until @until, in clocks of the Z80 */
static void make_ym(system32_board_t *b, UINT64 frames)
{
   system32_state_t *s = &b->state;
   const unsigned at   = s->ym_count;
   unsigned count, i;

   if (frames <= s->ym_frames)
      return;
   frames             -= s->ym_frames;
   count               = (unsigned)MIN(frames, SYSTEM32_SOUND_FRAMES - at);
   for (i = 0; i < (b->machine->multi32 ? 1u : 2u); i++)
      ym3438_generate(&b->ym[i], &b->ym_samples[i][0][at], &b->ym_samples[i][1][at], count);
   s->ym_frames       += frames;
   s->ym_count        += count;
}

static void make_pcm(system32_board_t *b, UINT64 frames)
{
   system32_state_t *s = &b->state;
   const unsigned at   = s->pcm_count;
   unsigned count;

   if (frames <= s->pcm_frames)
      return;
   frames             -= s->pcm_frames;
   count               = (unsigned)MIN(frames, SYSTEM32_SOUND_FRAMES - at);
   /* There is a speaker in each of the two cabinets, and they are crossed */
   if (b->machine->multi32)
      multipcm_generate(&b->multipcm, &b->pcm_samples[1][at], &b->pcm_samples[0][at], count);
   else
      rf5c68_generate(&b->rf5c68, &b->pcm_samples[0][at], &b->pcm_samples[1][at], count);
   s->pcm_frames      += frames;
   s->pcm_count       += count;
}

/* In clocks of the Z80. While that is at a port it knows how far it is. */
static UINT64 sound_now(const system32_board_t *b)
{
   return b->state.sound_time + (UINT64)(b->at_port ? b->z80.ran : 0);
}

/* Those up to now, before something changes */
static void update_ym(system32_board_t *b)
{
   make_ym(b, (sound_now(b) + YM3438_CLOCKS - 1) / YM3438_CLOCKS);
}

static void update_pcm(system32_board_t *b)
{
   const UINT64 clocks = PCM_CLOCKS(b->machine);

   make_pcm(b, (sound_now(b) * PCM_SAMPLES(b->machine) + clocks - 1) / clocks);
}

/* Only the first one asks for interrupts */
static void update_ym_interrupt(system32_board_t *b)
{
   const UINT8 on = (b->ym[0].state.status & 3) != 0;

   if (on == b->state.ym_interrupts)
      return;
   b->state.ym_interrupts = on;
   request_sound(b, FROM_YM3438, on != 0);
}

static void run_ym_timers(system32_board_t *b)
{
   const UINT64 now = sound_now(b);
   int i;

   for (i = 0; i < (b->machine->multi32 ? 1 : 2); i++)
      if (ym3438_next_timer(&b->ym[i]) <= now)
      {
         update_ym(b);                   /* one can start a note */
         ym3438_run_timers(&b->ym[i], now);
      }
   update_ym_interrupt(b);
}

/* Half a megabyte for each half of the second one */
static void set_sample_bank(system32_board_t *b, UINT8 bank)
{
   const system32_t *m = b->machine;
   const UINT32 banks  = MAX(m->sample_size / MULTIPCM_PAGE, 1);

   b->state.pcm_bank   = bank;
   multipcm_set_page(&b->multipcm, 0, m->samples);
   multipcm_set_page(&b->multipcm, 1, m->samples + MULTIPCM_PAGE);
   multipcm_set_page(&b->multipcm, 2, m->samples + (bank & 7) % banks * MULTIPCM_PAGE);
   multipcm_set_page(&b->multipcm, 3, m->samples + (bank >> 3 & 7) % banks * MULTIPCM_PAGE);
}

static UINT8 sound_read(void *object, UINT32 addr)
{
   const system32_board_t *b = (const system32_board_t *)object;
   const system32_t *m       = b->machine;

   addr &= 0xFFFF;
   if (addr >= 0xE000)
      return b->shared_ram[addr & (SHARED_SIZE - 1)];
   if (addr >= 0xC000)
      return m->multi32 ? 0 : rf5c68_read(&b->rf5c68, addr & 0x1FFF);
   if (addr >= 0xA000)
      return m->sound_program[(b->state.bank * 0x2000 + (addr & 0x1FFF)) & (m->sound_size - 1)];
   return m->sound_program[addr];
}

static void sound_write(void *object, UINT32 addr, UINT8 data)
{
   system32_board_t *b = (system32_board_t *)object;

   addr &= 0xFFFF;
   if (addr >= 0xE000)
   {
      UINT8 *to = &b->shared_ram[addr & (SHARED_SIZE - 1)];

      if (*to != data)
         z80_wait_end(&b->z80_wait);
      *to       = data;
   }
   else if (addr >= 0xC000)
   {
      z80_wait_end(&b->z80_wait);
      update_pcm(b);
      if (!b->machine->multi32)
         rf5c68_write(&b->rf5c68, addr & 0x1FFF, data);
      else if (addr < 0xC003)
         multipcm_write(&b->multipcm, addr & 3, data);
   }
}

/* For how long the status of a chip is what it is now: until a timer ends, or what was written to it has arrived */
static UINT64 ym_stays(const system32_board_t *b, unsigned chip)
{
   const UINT64 now  = sound_now(b);
   const UINT64 busy = b->ym[chip].state.busy_end;
   UINT64 end        = MIN(ym3438_next_timer(&b->ym[0]), ym3438_next_timer(&b->ym[1]));

   if (busy > now)
      end            = MIN(end, busy);
   return end > now ? end - now : 0;
}

static UINT8 sound_read_port(void *object, UINT32 addr)
{
   system32_board_t *b = (system32_board_t *)object;
   const unsigned chip = BIT(addr, 4);

   addr &= 0xFF;
   if (addr >= 0x80 && addr < (b->machine->multi32 ? 0x90u : 0xA0u))
   {
      UINT8 data;

      b->at_port = true;
      run_ym_timers(b);
      data       = ym3438_read(&b->ym[chip], addr & 3, sound_now(b));
      z80_wait_port(&b->z80_wait, &b->z80, ym_stays(b, chip));
      b->at_port = false;
      return data;
   }
   return addr == 0xF1 ? b->state.sound_port : 0xFF;
}

static void write_port(system32_board_t *b, UINT32 addr, UINT8 data)
{
   system32_state_t *s = &b->state;

   switch (addr >> 4 & 15)
   {
      case 0x9:
         if (b->machine->multi32)
            break;
         /* fall through */
      case 0x8:
         run_ym_timers(b);
         update_ym(b);
         ym3438_write(&b->ym[BIT(addr, 4)], addr & 3, data, sound_now(b));
         update_ym_interrupt(b);
         break;
      case 0xA:
         s->bank             = (s->bank & ~0x3Fu) | (data & 0x3F);
         break;
      case 0xB:
         if (b->machine->multi32)
         {
            update_pcm(b);
            set_sample_bank(b, b->machine->kind == STADIUM_CROSS ? (UINT8)((data & 7) * 9) : data);
         }
         else
            s->bank          = (s->bank & 0x3F) | (data & 4u) << 4 | (data & 3u) << 7;
         break;
      case 0xC:
         if (addr & 1)
         {
            s->sound_requests &= data;
            update_sound_interrupt(b);
         }
         if (addr & 4)
            request(b, FROM_SOUND);
         break;
      case 0xD:
         if (addr & 8)
            break;
         s->sound_routes[addr & 3] = data;
         update_sound_interrupt(b);
         break;
      case 0xF:
         if ((addr & 15) == 1)
            s->sound_port    = data;
         break;
   }
}

static void sound_write_port(void *object, UINT32 addr, UINT8 data)
{
   system32_board_t *b = (system32_board_t *)object;

   z80_wait_end(&b->z80_wait);
   b->at_port = true;
   write_port(b, addr, data);
   b->at_port = false;
}

/* The sound goes at the rate of the YM3438, which makes a sample in 144 clocks. At other frame rates the samples are the
 * same, and play faster or slower. */
void system32_audio_rate(const system32_t *m, unsigned frame_rate, unsigned *rate, unsigned *part)
{
   if (frame_rate == SYSTEM32_FRAME_RATE)
   {
      *rate = SOUND_CLOCKS(m);
      *part = YM3438_CLOCKS;
   }
   else
   {
      *rate = (unsigned)((UINT64)frame_rate * SOUND_CLOCKS(m) / ((UINT64)60 * YM3438_CLOCKS * 1000));
      *part = 1000;
   }
}

/* Of each YM3438 0.3 and of the RF5C68 0.4, or 0.15 and 0.35 of the MultiPCM. A sixth of what the former have is a sample
 * of 9 bits. */
static void add_sound(system32_board_t *b, INT64 *sums, unsigned frames, int volume)
{
   const bool multi32    = b->machine->multi32;
   const INT64 ym_level  = AUDIO_FACTOR((INT64)volume * 262144, multi32 ? 2000 : 1000);
   const INT64 pcm_level = multi32 ? AUDIO_FACTOR((INT64)volume * 35, 10000) : AUDIO_FACTOR((INT64)volume * 4, 1000);
   const INT32 pcm_scale = multi32 ? 1 : 4096;          /* to 12 bits below 16 */
   system32_state_t *s   = &b->state;
   unsigned taken        = 0;
   unsigned i, k;

   update_ym(b);
   update_pcm(b);
   if (s->ym_count < frames)             /* by one or two */
      make_ym(b, s->ym_frames + (frames - s->ym_count));
   for (i = 0; i < frames; i++)
   {
      INT32 pcm[2];
      unsigned next;

      resampler_get(&b->resampler, pcm);
      for (next = resampler_advance(&b->resampler); next; next--, taken++)
      {
         if (taken >= s->pcm_count)
            make_pcm(b, s->pcm_frames + 1);
         resampler_put(&b->resampler, b->pcm_samples[0][taken] * pcm_scale,
               b->pcm_samples[1][taken] * pcm_scale);
      }
      for (k = 0; k < 2; k++)
      {
         const INT32 ym = b->ym_samples[0][k][i] + (multi32 ? 0 : b->ym_samples[1][k][i]);
         sums[i * 2 + k] += ym * ym_level + pcm[k] * pcm_level;
      }
   }

   /* Of what is left the newest, if there is more than can be kept */
   for (i = frames; s->ym_count - i > SYSTEM32_SOUND_LEFT; i++);
   s->ym_count          -= i;
   for (k = 0; k < 4; k++)
      memmove(b->ym_samples[k >> 1][k & 1], &b->ym_samples[k >> 1][k & 1][i], s->ym_count * sizeof(INT32));
   for (i = taken; s->pcm_count - i > SYSTEM32_SOUND_LEFT; i++);
   s->pcm_count         -= i;
   for (k = 0; k < 2; k++)
      memmove(b->pcm_samples[k], &b->pcm_samples[k][i], s->pcm_count * sizeof(INT32));
}

static void run_sound(system32_t *m, INT16 *audio, unsigned frames)
{
   const int volume    = MAX(0, MIN(200, config_get_int(m->config, "SoundVolume", 0)));
   const unsigned left = config_get_bool(m->config, "FlipStereo", false) ? 1 : 0;
   unsigned i;

   frames              = MIN(frames, SYSTEM32_SOUND_FRAMES - SYSTEM32_SOUND_LEFT);
   memset(m->sums, 0, frames * 2 * sizeof(*m->sums));
   for (i = 0; i < 2; i++)
      if (m->boards[i])
         add_sound(m->boards[i], m->sums, frames, volume);
   if (!config_get_bool(m->config, "EmulateSound", false))
      memset(audio, 0, frames * 2 * sizeof(*audio));
   else
      for (i = 0; i < frames * 2; i++)
         audio[i ^ left] = AUDIO_OUTPUT(m->sums[i]);
}

/******************************************************************************
 What the Player does
******************************************************************************/

/* A button in the place of @bit */
#define BUTTON(input, bit) ((input).value ? 1u << (bit) : 0)

static UINT8 axis(const input_t *input)
{
   return (UINT8)MAX(0, MIN(255, (int)input->value));
}

/* The other way around: what is in the middle stays there */
static UINT8 mirrored(const input_t *input)
{
   return (UINT8)MIN(0xFF, 0x100 - axis(input));
}

static unsigned read_stick(const inputs_t *in, int player)
{
   return BUTTON(in->down[player], 4) | BUTTON(in->up[player], 5) | BUTTON(in->right[player], 6) | BUTTON(in->left[player], 7);
}

/* Each board of Exhaust Note has a wheel. The second one is there without a player. */
static unsigned read_exhaust_note(system32_board_t *b, const inputs_t *in, unsigned *buttons)
{
   const int n        = b->number;

   b->analog[0]       = axis(n ? &in->steering2 : &in->steering);
   b->analog[1]       = axis(n ? &in->accelerator2 : &in->accelerator);
   b->analog[2]       = axis(n ? &in->brake2 : &in->brake);
   *buttons           = BUTTON(n ? in->gear_shift2_up : in->gear_shift_up, 0)
                      | BUTTON(n ? in->gear_shift2_down : in->gear_shift_down, 1);
   return (n ? 0 : BUTTON(in->service[0], 0) | BUTTON(in->test[0], 1)) | BUTTON(in->coin[n], 2) | BUTTON(in->start[n], 4);
}

/* and one of Air Rescue a stick. What moves that up and down is another lever. */
static unsigned read_air_rescue(system32_board_t *b, const inputs_t *in, unsigned *buttons)
{
   const int n        = b->number;

   b->analog[0]       = mirrored(n ? &in->analog_joy2_x : &in->analog_joy_x);
   b->analog[1]       = axis(n ? &in->analog_joy2_y : &in->analog_joy_y);
   b->analog[2]       = (UINT8)((n ? in->throttle2_up : in->throttle_up).value ? 0xFF
                      : (n ? in->throttle2_down : in->throttle_down).value ? 0 : 0x80);
   *buttons           = BUTTON(n ? in->analog_joy2_trigger1 : in->analog_joy_trigger1, 0)
                      | BUTTON(n ? in->analog_joy2_trigger2 : in->analog_joy_trigger2, 1);
   return (n ? 0 : BUTTON(in->service[0], 0) | BUTTON(in->test[0], 1)) | BUTTON(in->coin[n], 2);
}

/* Each gun of Jurassic Park is at a side of the seat. What aims where, from the left or from the top, with the settings
 * that the game comes with: only the middle half is used, and the other side of the screen is less of a turn away. */
static UINT8 aim_across(int player, int place)
{
   const int x     = (player ? 255 - place : place) * 320 / 255;
   const int angle = x <= 120 ? 0x40 + x * 2 / 3 : 0x90 + (x - 120) * 0x30 / 200;

   return (UINT8)(player ? 0x100 - angle : angle);
}

static UINT8 aim_down(int place)
{
   return (UINT8)(0x40 + place * 0x80 / 255);
}

static unsigned read_guns(system32_board_t *b, const inputs_t *in, unsigned coins, unsigned *buttons)
{
   const bool alien   = b->machine->kind == ALIEN_3;
   int i;

   for (i = 0; i < 2; i++)
   {
      const unsigned first  = BUTTON(in->analog_trigger_left[i], 0);
      const unsigned second = BUTTON(in->analog_trigger_right[i], 0);

      buttons[i]            = alien ? first | second << 1 : first | second;
      b->analog[i * 2]      = axis(&in->analog_gun_x[i]);
      b->analog[i * 2 + 1]  = (UINT8)(0xFF - axis(&in->analog_gun_y[i]));   /* 0 is the top */
      if (!alien)
      {
         b->analog[i * 2]     = aim_across(i, b->analog[i * 2]);
         b->analog[i * 2 + 1] = aim_down(b->analog[i * 2 + 1]);
      }
      else if (!b->analog[i * 2 + 1])
         b->analog[i * 2 + 1] = 1;
   }
   /* The coins are the other way around there, and nobody has to start */
   return alien ? (coins & 3) | BUTTON(in->coin[0], 3) | BUTTON(in->coin[1], 2) : coins;
}

static void read_wheel(system32_board_t *b, const inputs_t *in)
{
   b->analog[0]       = axis(&in->steering);
   b->analog[1]       = axis(&in->accelerator);
   b->analog[2]       = axis(&in->brake);
}

/* The balls go by how far the sticks were moved since the last frame, or turn on while a direction is held */
static void read_balls(system32_board_t *b, const inputs_t *in, unsigned *buttons)
{
   system32_state_t *s = &b->state;
   int i;

   for (i = 0; i < 2; i++)
   {
      const int x      = axis(i ? &in->analog_joy2_x : &in->analog_joy_x);
      const int y      = axis(i ? &in->analog_joy2_y : &in->analog_joy_y);
      const int dx     = (s->balls_known ? (x - s->ball_axis[i][0]) * 4 : 0) + (in->right[i].value ? 30 : 0) - (in->left[i].value ? 30 : 0);
      const int dy     = (s->balls_known ? (y - s->ball_axis[i][1]) * 4 : 0) + (in->down[i].value ? 30 : 0) - (in->up[i].value ? 30 : 0);

      s->balls[i].x       = (INT16)(s->balls[i].x - dx);
      s->balls[i].y       = (INT16)(s->balls[i].y + dy);
      s->ball_axis[i][0]  = x;
      s->ball_axis[i][1]  = y;
      buttons[i]          = BUTTON(in->punch[i], 0) | BUTTON(i ? in->analog_joy2_trigger1 : in->analog_joy_trigger1, 0);
   }
   s->balls_known      = 1;
}

/* Players 3 and 4, or 3 to 6 of Hard Dunk: the first three are at one screen, and the others at the other */
static unsigned read_more_stick(const inputs_t *in, int player)
{
   const int i = player - 3;

   return BUTTON(in->more_buttons[i][0], 0) | BUTTON(in->more_buttons[i][1], 1) | BUTTON(in->more_buttons[i][2], 2)
        | BUTTON(in->more_buttons[i][3], 3) | BUTTON(in->more_down[i], 4) | BUTTON(in->more_up[i], 5)
        | BUTTON(in->more_right[i], 6) | BUTTON(in->more_left[i], 7);
}

static void read_more_sticks(system32_board_t *b, const inputs_t *in)
{
   const int last   = b->machine->kind == HARD_DUNK ? 6 : 4;

   b->more_ports[0] = (UINT8)~read_more_stick(in, 3);
   b->more_ports[1] = (UINT8)~read_more_stick(in, last);
   b->more_ports[2] = (UINT8)~(BUTTON(in->more_start[0], 0) | BUTTON(in->more_start[last - 3], 1));
}

static void read_sticks(system32_board_t *b, const inputs_t *in, unsigned *buttons)
{
   const game_t *m    = &b->machine->game;
   const int kind     = b->machine->kind;
   int i;

   for (i = 0; i < 2; i++)
   {
      const unsigned first  = BUTTON(in->punch[i], 0);
      const unsigned second = BUTTON(in->kick[i], 1);

      buttons[i]      = read_stick(in, i);
      if (kind == DARK_EDGE)
         buttons[i]  |= (first | second) << 1;
      else
         buttons[i]  |= first | second | (kind == SPIDER_MAN ? 0 : BUTTON(in->guard[i], 2)) | (kind == HARD_DUNK ? BUTTON(in->escape[i], 3) : 0);
   }
   if (m->inputs & GAME_INPUT_PLAYERS4)
      read_more_sticks(b, in);
   else if (kind == DARK_EDGE)
      b->more_ports[1] = (UINT8)~(BUTTON(in->guard[0], 5) | BUTTON(in->escape[0], 4) | BUTTON(in->guard[1], 0) | BUTTON(in->escape[1], 1));
   else if (kind == BURNING_RIVAL)
      b->more_ports[1] = (UINT8)~(BUTTON(in->escape[0], 5) | BUTTON(in->escape[1], 0));
}

/* The coin and the start of the second player are at the second chip */
static unsigned read_multi32(system32_board_t *b, const inputs_t *in, unsigned coins, unsigned *buttons)
{
   const system32_t *m = b->machine;
   unsigned second     = BUTTON(in->coin[1], 2) | BUTTON(in->start[1], 4);

   b->ports[1][0]      = 0xFF;
   b->ports[1][1]      = 0xFF;
   if (m->game.inputs & GAME_INPUT_TWIN_JOYSTICKS)            /* Title Fight: a glove for each */
   {
      buttons[0]       = BUTTON(in->twin_joy_down1, 4) | BUTTON(in->twin_joy_up1, 5) | BUTTON(in->twin_joy_right1, 6)
                       | BUTTON(in->twin_joy_left1, 7);
      buttons[1]       = BUTTON(in->twin_joy_down2, 4) | BUTTON(in->twin_joy_up2, 5) | BUTTON(in->twin_joy_right2, 6)
                       | BUTTON(in->twin_joy_left2, 7);
      second          &= 15;
   }
   else if (m->kind == HARD_DUNK)
   {
      /* Each screen has its coins */
      const unsigned first = BUTTON(in->coin[0], 2) | BUTTON(in->coin[1], 2) | BUTTON(in->more_coin[0], 2);

      read_sticks(b, in, buttons);
      b->ports[1][0]   = (UINT8)~read_more_stick(in, 4);
      b->ports[1][1]   = (UINT8)~read_more_stick(in, 5);
      second           = BUTTON(in->more_coin[1], 2) | BUTTON(in->more_coin[2], 2) | BUTTON(in->more_coin[3], 2)
                       | BUTTON(in->more_start[1], 4) | BUTTON(in->more_start[2], 5);
      coins           |= first;
   }
   else if (m->kind == STADIUM_CROSS)
   {
      /* The wheelie is a switch that is on until it is pressed, and the brake is one too */
      buttons[0]       = BUTTON(in->vr[0], 0) | (in->vr[1].value ? 0 : 2) | (in->brake.value >= 0x40 ? 4 : 0);
      b->ports[1][0]   = (UINT8)~(BUTTON(in->vr_second[0], 0) | (in->vr_second[1].value ? 0 : 2) | (in->brake2.value >= 0x40 ? 4 : 0));
      b->analog[0]     = mirrored(&in->steering);
      b->analog[1]     = axis(&in->accelerator);
      b->analog[2]     = mirrored(&in->steering2);
      b->analog[3]     = axis(&in->accelerator2);
   }
   else
   {
      /* OutRunners: a button for the radio, and two for its stations */
      buttons[0]       = BUTTON(in->gear_shift_up, 0) | BUTTON(in->gear_shift_down, 1);
      buttons[1]       = BUTTON(in->vr[0], 0) | BUTTON(in->vr[1], 1) | BUTTON(in->vr[2], 2);
      b->ports[1][0]   = (UINT8)~(BUTTON(in->gear_shift2_up, 0) | BUTTON(in->gear_shift2_down, 1));
      b->ports[1][1]   = (UINT8)~(BUTTON(in->vr_second[0], 0) | BUTTON(in->vr_second[1], 1) | BUTTON(in->vr_second[2], 2));
      read_wheel(b, in);
      b->analog[3]     = axis(&in->steering2);
      b->analog[6]     = axis(&in->accelerator2);
      b->analog[7]     = axis(&in->brake2);
   }
   b->ports[1][4]      = (UINT8)~second;
   return coins & ~8u;
}

static void read_controls(system32_board_t *b)
{
   const system32_t *m = b->machine;
   const inputs_t *in  = m->inputs;
   unsigned buttons[2] = { 0, 0 };
   unsigned coins;

   if (!in)
      return;
   coins = BUTTON(in->service[0], 0) | BUTTON(in->test[0], 1) | BUTTON(in->coin[0], 2) | BUTTON(in->coin[1], 3)
         | BUTTON(in->start[0], 4) | BUTTON(in->start[1], 5);
   if (m->multi32)
      coins            = read_multi32(b, in, coins, buttons);
   else if (m->kind == AIR_RESCUE)
      coins            = read_air_rescue(b, in, buttons);
   else if (m->kind == EXHAUST_NOTE)
      coins            = read_exhaust_note(b, in, buttons);
   else if (m->game.inputs & (GAME_INPUT_ANALOG_GUN1 | GAME_INPUT_ANALOG_GUN2))
      coins            = read_guns(b, in, coins, buttons);
   else if (HAS_BALLS(m))
      read_balls(b, in, buttons);
   else if (m->game.inputs & GAME_INPUT_VEHICLE)
   {
      coins           &= ~0x20u;
      read_wheel(b, in);
      if (m->kind == SUPER_LAP)
         buttons[0]    = BUTTON(in->gear_shift_up, 0) | BUTTON(in->gear_shift_down, 1) | BUTTON(in->vr[0], 2);
      else if (m->kind == RAD_MOBILE)                         /* the lights and the wiper */
         buttons[0]    = BUTTON(in->vr[0], 1) | BUTTON(in->vr[1], 2);
      else
      {
         /* Rad Rally and Slip Stream have a lever with two places */
         b->state.high_gear = in->gear_shift_down.value ? 0 : in->gear_shift_up.value ? 1 : b->state.high_gear;
         buttons[0]    = b->state.high_gear;
      }
   }
   else
      read_sticks(b, in, buttons);
   /* Players 3 and 4 have their own in the US, and share those of the others elsewhere */
   if (m->has_us_coins)
   {
      b->more_ports[2] = (UINT8)((b->more_ports[2] & ~12) | (~(BUTTON(in->coin[0], 3) | BUTTON(in->coin[1], 2)) & 12));
      coins            = (coins & ~12u) | BUTTON(in->more_coin[0], 3) | BUTTON(in->more_coin[1], 2);
   }
   else if (!m->multi32 && (m->game.inputs & GAME_INPUT_PLAYERS4))
      coins           |= BUTTON(in->more_coin[0], 2) | BUTTON(in->more_coin[1], 3);
   b->ports[0][0]      = (UINT8)~buttons[0];
   b->ports[0][1]      = (UINT8)~buttons[1];
   b->ports[0][4]      = (UINT8)~coins;
}

/******************************************************************************
 A Frame
******************************************************************************/

/* How many whole ones there are in a slice, the rest is for the next */
static int take_clocks(INT64 *credit, INT32 clocks)
{
   int whole;

   *credit += clocks;
   if (*credit < 0)
      return 0;
   whole    = (int)(*credit / SLICES_A_SECOND);
   *credit -= (INT64)whole * SLICES_A_SECOND;
   return whole;
}

/* What an instruction takes too long is taken off the next time */
static void run_main(system32_board_t *b)
{
   system32_state_t *s = &b->state;
   int left            = take_clocks(&s->main_credit, MAIN_CLOCKS(b->machine));
   int i;

   select_v60(b);
   while (left > 0)
   {
      int run          = left;
      int done;

      for (i = 0; i < 2; i++)
         if (s->timers[i] > 0 && s->timers[i] < run)
            run        = (int)s->timers[i];
      done             = v60_run(run);
      s->clocks       += (UINT64)done;
      run_timers(b, done);
      left            -= done;
      if (done <= 0 || v60_has_crashed())
         left          = MIN(left, 0);
   }
   s->main_credit     += (INT64)left * SLICES_A_SECOND;
}

static void run_slice(system32_board_t *b)
{
   system32_state_t *s = &b->state;
   int clocks;

   run_main(b);
   clocks              = take_clocks(&s->sound_credit, SOUND_CLOCKS(b->machine));
   run_ym_timers(b);
   if (!s->sound_held)
   {
      /* An instruction can go on for longer */
      const int ran    = MAX(z80_wait_run(&b->z80_wait, &b->z80, clocks), clocks);

      s->sound_credit -= (INT64)(ran - clocks) * SLICES_A_SECOND;
      clocks           = ran;
   }
   s->sound_time      += (UINT64)clocks;
   if (b->machine->has_v25)
      v25_run(&b->v25, take_clocks(&s->v25_credit, V25_CLOCKS));
}

/* The screens next to each other, and that of Holosseum upside down, which has a mirror */
static void draw(system32_t *m)
{
   const unsigned screens = system32_screens(m);
   unsigned i;

   if (!m->picture)
      return;
   for (i = 0; i < screens; i++)
   {
      system32_board_t *b = m->boards[m->multi32 ? 0 : i];
      const int screen    = m->multi32 ? (int)i : 0;
      UINT32 *to          = m->picture + i * m->width * (unsigned)m->scale;

      if (m->kind == HOLOSSEUM)
         system32_video_draw(&b->video, screen, (UINT32 *)((UINT8 *)to + m->pitch * (size_t)(SYSTEM32_HEIGHT * m->scale - 1)), 0 - m->pitch, m->width,
               b->state.display_on[screen] != 0, b->state.tile_bank);
      else
         system32_video_draw(&b->video, screen, to, m->pitch, m->width, b->state.display_on[screen] != 0, b->state.tile_bank);
   }
}

static void begin_line(system32_board_t *b, int line)
{
   system32_video_poll_sprites(&b->video);
   if (line == 0 && b->state.frame)
      request(b, BLANKING_ENDS);
   else if (line == 1)
      system32_video_run_sprites(&b->video);
   else if (line == BLANKING_LINE)
   {
      request(b, BLANKING_BEGINS);
      run_protection(b);
      if (!b->number)
         system32_comm_run(&b->comm);
      b->state.frame++;
   }
}

/* A frame ends when the vertical blank begins, which is when it is drawn */
void system32_run_frame(system32_t *m, INT16 *audio, unsigned audio_frames)
{
   const UINT64 start = timing_ticks();
   UINT64 before, drawn;
   int i, k, n;

   for (n = 0; n < 2; n++)
      if (m->boards[n])
         read_controls(m->boards[n]);
   for (i = 0; i < LINES; i++)
   {
      const int line  = (BLANKING_LINE + i) % LINES;

      for (n = 0; i && n < 2; n++)
         if (m->boards[n])
            begin_line(m->boards[n], line);
      for (k = 0; k < SLICES; k++)
         for (n = 0; n < 2; n++)
            if (m->boards[n])
               run_slice(m->boards[n]);
   }
   before             = timing_ticks();
   draw(m);
   drawn              = timing_ticks();
   for (n = 0; n < 2; n++)
      if (m->boards[n])
         begin_line(m->boards[n], BLANKING_LINE);
   m->width           = system32_video_width(&m->boards[0]->video);
   run_sound(m, audio, audio_frames);
   m->timings.ppc     = before - start;
   m->timings.render  = drawn - before;
   m->timings.frame   = timing_ticks() - start;
}

void system32_set_picture(system32_t *m, void *pixels, size_t pitch)
{
   m->picture = (UINT32 *)pixels;
   m->pitch   = pitch;
}

void system32_set_slow_picture(system32_t *m, bool is_slow)
{
   int i;

   for (i = 0; i < 2; i++)
      if (m->boards[i])
         m->boards[i]->video.is_slow_to_read = is_slow;
}

void system32_set_scale(system32_t *m, int scale)
{
   int i;

   m->scale = MAX(1, MIN(SYSTEM32_MAX_SCALE, scale));
   /* There is little to do without a scale */
   if (m->scale > 1 && !m->bands.count && config_get_bool(m->config, "MultiThreaded", false))
      board_bands_start(&m->bands, -1);
   for (i = 0; i < 2; i++)
      if (m->boards[i] && !system32_video_set_scale(&m->boards[i]->video, m->scale))
      {
         ErrorLog("There is not enough memory to draw the System 32 at %i times its size.", m->scale);
         system32_set_scale(m, 1);
         return;
      }
}

unsigned system32_screens(const system32_t *m)
{
   return m->multi32 || m->kind == EXHAUST_NOTE || m->kind == AIR_RESCUE ? 2 : 1;
}

/******************************************************************************
 States
******************************************************************************/

/* The second board has blocks of its own */
#define BLOCK(b, name) ((b)->number ? "System 32 Second " name : "System 32 " name)

static void save_board(system32_board_t *b, blockfile_t *file)
{
   const system32_t *m = b->machine;
   INT32 samples[6][SYSTEM32_SOUND_LEFT];
   int i;

   for (i = 0; i < 6; i++)
      memcpy(samples[i], i < 4 ? b->ym_samples[i >> 1][i & 1] : b->pcm_samples[i & 1], sizeof(samples[i]));
   blockfile_new_block(file, BLOCK(b, "Board"), "");
   blockfile_write(file, b->memory, b->memory_size);
   blockfile_write(file, &b->state, sizeof(b->state));
   blockfile_write(file, samples, sizeof(samples));
   blockfile_write(file, b->resampler.history, sizeof(b->resampler.history));
   blockfile_write(file, &b->resampler.newest, sizeof(b->resampler.newest));
   blockfile_write(file, &b->resampler.phase, sizeof(b->resampler.phase));
   blockfile_write(file, &b->eeprom.ready, sizeof(b->eeprom.ready));
   select_v60(b);
   v60_save_state(file, BLOCK(b, "V60"));
   z80_save_state(&b->z80, file, BLOCK(b, "Z80"));
   ym3438_save_state(&b->ym[0], file, BLOCK(b, "YM3438 1"));
   if (m->multi32)
      multipcm_save_state(&b->multipcm, file, BLOCK(b, "MultiPCM"));
   else
   {
      ym3438_save_state(&b->ym[1], file, BLOCK(b, "YM3438 2"));
      rf5c68_save_state(&b->rf5c68, file, BLOCK(b, "RF5C68"));
   }
   if (m->has_v25)
      v25_save_state(&b->v25, file, BLOCK(b, "V25"));
   system32_video_save_state(&b->video, file, BLOCK(b, "Video"));
   system32_comm_save_state(&b->comm, file, BLOCK(b, "Comm"));
   eeprom_save_state(&b->eeprom, file, BLOCK(b, "EEPROM"));
}

void system32_save_state(system32_t *m, blockfile_t *file)
{
   int i;

   for (i = 0; i < 2; i++)
      if (m->boards[i])
         save_board(m->boards[i], file);
   blockfile_new_block(file, "System 32 Link", "");
   blockfile_write(file, m->link_ram, sizeof(m->link_ram));
   blockfile_write(file, &m->width, sizeof(m->width));
}

static void load_board(system32_board_t *b, blockfile_t *file)
{
   const system32_t *m = b->machine;
   system32_state_t *s = &b->state;
   INT32 samples[6][SYSTEM32_SOUND_LEFT];
   int i;

   if (!blockfile_find_block(file, BLOCK(b, "Board")))
   {
      ErrorLog("Unable to load the state of a System 32.");
      return;
   }
   memset(samples, 0, sizeof(samples));
   blockfile_read(file, b->memory, b->memory_size);
   blockfile_read(file, s, sizeof(*s));
   blockfile_read(file, samples, sizeof(samples));
   blockfile_read(file, b->resampler.history, sizeof(b->resampler.history));
   blockfile_read(file, &b->resampler.newest, sizeof(b->resampler.newest));
   blockfile_read(file, &b->resampler.phase, sizeof(b->resampler.phase));
   blockfile_read(file, &b->eeprom.ready, sizeof(b->eeprom.ready));
   for (i = 0; i < 6; i++)
      memcpy(i < 4 ? b->ym_samples[i >> 1][i & 1] : b->pcm_samples[i & 1], samples[i], sizeof(samples[i]));
   /* One that came from elsewhere could have anything in it */
   s->ym_count         = MIN(s->ym_count, SYSTEM32_SOUND_LEFT);
   s->pcm_count        = MIN(s->pcm_count, SYSTEM32_SOUND_LEFT);
   s->main_credit     %= (INT64)SLICES_A_SECOND * 0x1000000;
   s->sound_credit    %= (INT64)SLICES_A_SECOND * 0x10000;
   s->v25_credit      %= SLICES_A_SECOND;
   s->bank            &= 0x1FF;
   s->high_gear       &= 1;
   b->resampler.newest = (int)((unsigned)b->resampler.newest % RESAMPLER_TAPS);
   b->resampler.phase %= YM_RATE(m);

   select_v60(b);
   if (!m->multi32)
      set_bus_code(b, 0, s->bus_codes[0]);
   v60_load_state(file, BLOCK(b, "V60"));
   z80_load_state(&b->z80, file, BLOCK(b, "Z80"));
   z80_wait_end(&b->z80_wait);
   ym3438_load_state(&b->ym[0], file, BLOCK(b, "YM3438 1"));
   if (m->multi32)
   {
      multipcm_load_state(&b->multipcm, file, BLOCK(b, "MultiPCM"));
      set_sample_bank(b, s->pcm_bank);
   }
   else
   {
      ym3438_load_state(&b->ym[1], file, BLOCK(b, "YM3438 2"));
      rf5c68_load_state(&b->rf5c68, file, BLOCK(b, "RF5C68"));
   }
   if (m->has_v25)
      v25_load_state(&b->v25, file, BLOCK(b, "V25"));
   system32_video_load_state(&b->video, file, BLOCK(b, "Video"));
   system32_comm_load_state(&b->comm, file, BLOCK(b, "Comm"));
   eeprom_load_state(&b->eeprom, file, BLOCK(b, "EEPROM"));
   update_interrupt(b);
   update_sound_interrupt(b);
}

void system32_load_state(system32_t *m, blockfile_t *file)
{
   int i;

   for (i = 0; i < 2; i++)
      if (m->boards[i])
         load_board(m->boards[i], file);
   if (!blockfile_find_block(file, "System 32 Link"))
      return;
   blockfile_read(file, m->link_ram, sizeof(m->link_ram));
   blockfile_read(file, &m->width, sizeof(m->width));
   if (m->width != SYSTEM32_WIDTH)
      m->width = SYSTEM32_MAX_WIDTH;
}

void system32_save_nvram(system32_t *m, blockfile_t *file)
{
   int i;

   for (i = 0; i < 2; i++)
      if (m->boards[i])
         eeprom_save_state(&m->boards[i]->eeprom, file, BLOCK(m->boards[i], "EEPROM"));
}

void system32_load_nvram(system32_t *m, blockfile_t *file)
{
   int i;

   for (i = 0; i < 2; i++)
      if (m->boards[i])
         eeprom_load_state(&m->boards[i]->eeprom, file, BLOCK(m->boards[i], "EEPROM"));
}

void system32_clear_nvram(system32_t *m)
{
   int i;

   for (i = 0; i < 2; i++)
      if (m->boards[i])
      {
         eeprom_clear(&m->boards[i]->eeprom);
         if (m->has_default_eeprom)
            memcpy(m->boards[i]->eeprom.regs, m->default_eeprom, sizeof(m->default_eeprom));
      }
}

void system32_clear_ram(system32_t *m)
{
   int i;

   for (i = 0; i < 2; i++)
      if (m->boards[i])
         memset(m->boards[i]->work_ram, 0, m->multi32 ? 0x20000 : 0x10000);
}

/******************************************************************************
 Reset
******************************************************************************/

static void reset_board(system32_board_t *b)
{
   /* What the games set these to, as it is not known what they begin with */
   static const UINT8 bus_codes[16] = { 0, 0, 3, 2, 2, 0, 0, 2, 0, 0, 0, 0, 3, 2, 0, 0 };
   const system32_t *m  = b->machine;
   system32_state_t *s  = &b->state;
   unsigned i;
   int chip;

   memset(s->interrupts, 0xFF, sizeof(s->interrupts));
   memset(s->timer_counts, 0xFF, sizeof(s->timer_counts));
   memset(s->io, 0, sizeof(s->io));
   memset(s->balls, 0, sizeof(s->balls));
   memset(s->ppi, 0, sizeof(s->ppi));
   s->timers[0]         = -1;
   s->timers[1]         = -1;
   s->sound_requests    = 0;
   s->sound_vector      = 0;
   s->ym_interrupts     = 0;
   s->analog_bank       = 0;
   s->analog_shift      = 0;
   s->balls_known       = 0;
   s->high_gear         = 0;
   s->bank              = 0;
   s->main_credit       = 0;
   s->sound_credit      = 0;
   s->v25_credit        = 0;
   s->ppi_control       = 0x9B;          /* all of them are read */
   for (chip = 0; chip < (m->multi32 ? 2 : 1); chip++)
   {
      for (i = 0; i < 8; i++)
         write_io_port(b, chip, i, 0);
      write_io_control(b, chip, 0);
   }

   select_v60(b);
   v60_set_irq(false);
   for (i = 0; i < 16; i++)
      set_bus_code(b, i, bus_codes[i]);
   v60_reset();
   z80_reset(&b->z80);
   z80_wait_end(&b->z80_wait);
   z80_set_int(&b->z80, false);
   if (m->has_v25)
      v25_reset(&b->v25);
   ym3438_reset(&b->ym[0]);
   ym3438_reset(&b->ym[1]);
   if (m->multi32)
   {
      multipcm_reset(&b->multipcm);
      set_sample_bank(b, 0);
   }
   system32_video_reset(&b->video);
   eeprom_reset(&b->eeprom);
   system32_comm_reset(&b->comm);
}

/* The RAM stays */
void system32_reset(system32_t *m)
{
   int i;

   if (m->game.netboard_present)
      system32_comm_connect(&m->boards[0]->comm, system32_comm_family(m->game.name, m->game.parent),
            config_get_bool(m->config, "Network", false) ? config_get_unsigned(m->config, "NetworkCabinets", 1) : 1);
   for (i = 0; i < 2; i++)
      if (m->boards[i])
         reset_board(m->boards[i]);
}

/******************************************************************************
 ROMs
******************************************************************************/

/* Twice for all of them: without memory it only adds up what is needed */
static void *take(UINT8 *memory, size_t *at, size_t size)
{
   void *taken = memory ? memory + *at : NULL;
   *at        += (size + 15) & ~(size_t)15;
   return taken;
}

/* The next power of 2 */
static size_t round_up(size_t size, size_t least, size_t most)
{
   while (least < size && least < most)
      least *= 2;
   return least;
}

static size_t divide_roms(system32_t *m, UINT8 *memory, size_t tiles, size_t sprites)
{
   size_t at        = 0;

   m->program       = (UINT8 *)take(memory, &at, PROGRAM_SIZE);
   m->sound_program = (UINT8 *)take(memory, &at, m->sound_size);
   m->sprites       = (UINT32 *)take(memory, &at, sprites);
   m->protection    = (UINT8 *)take(memory, &at, m->has_v25 ? PROTECTION_SIZE : 0);
   m->samples       = (UINT8 *)take(memory, &at, m->multi32 ? SAMPLE_SIZE : 0);
   m->filter        = (INT32 (*)[RESAMPLER_TAPS])take(memory, &at, FILTER_ROWS * sizeof(*m->filter));
   m->tiles         = (UINT8 *)take(memory, &at, tiles * 2);
   return at;
}

/* One that is not as large as its place is there again and again */
static void fill_up(UINT8 *rom, size_t size, size_t place)
{
   if (!size)
   {
      memset(rom, 0xFF, place);
      return;
   }
   for (; size < place; size *= 2)
      memcpy(&rom[size], rom, MIN(size, place - size));
}

/* The V25 has its address lines mixed up */
static bool load_protection(system32_t *m, rom_set_t *roms)
{
   static const UINT8 lines[16] = { 0, 1, 6, 9, 8, 2, 10, 5, 7, 3, 4, 13, 12, 15, 11, 14 };
   UINT8 *mixed = (UINT8 *)malloc(PROTECTION_SIZE);
   bool ok      = mixed && rom_set_load_region(roms, "mcu", mixed, PROTECTION_SIZE, 1, true);
   UINT32 i;

   for (i = 0; ok && i < PROTECTION_SIZE; i++)
   {
      UINT32 from = 0;
      int k;

      for (k = 0; k < 16; k++)
         from |= (UINT32)BIT(i, lines[k]) << k;
      m->protection[i] = mixed[from];
   }
   free(mixed);
   return ok;
}

static bool load_roms(system32_t *m, rom_set_t *roms)
{
   const size_t tiles   = round_up(rom_set_region_size(roms, "tiles"), 0x20000, SYSTEM32_TILE_ROM);
   const size_t sprites = round_up(rom_set_region_size(roms, "sprites"), 0x400000, SYSTEM32_SPRITE_ROM);
   const size_t eeprom  = rom_set_region_size(roms, "eeprom");
   UINT8 words[128];
   UINT8 *packed;
   size_t i;

   m->has_v25     = rom_set_region_size(roms, "mcu") != 0;
   m->tile_mask   = (UINT32)(tiles / 128 - 1);
   m->sprite_banks = (UINT32)(sprites >> 22);
   m->sound_size  = (UINT32)round_up(rom_set_region_size(roms, "soundcpu"), 0x10000, 0x400000);
   m->roms        = (UINT8 *)malloc(divide_roms(m, NULL, tiles, sprites));
   if (!m->roms)
   {
      ErrorLog("There is not enough memory for the System 32.");
      return false;
   }
   divide_roms(m, m->roms, tiles, sprites);
   packed         = m->tiles + tiles;    /* the second half of where they are wanted, which is read before it is written */
   memset(m->program, 0xFF, PROGRAM_SIZE);
   memset(m->sound_program, 0xFF, m->sound_size);
   memset(m->sprites, 0xFF, sprites);
   memset(packed, 0xFF, tiles);
   if (     !rom_set_load_region(roms, "maincpu", m->program, PROGRAM_SIZE, 1, true)
         || !rom_set_load_region(roms, "maincpu_data", &m->program[PROGRAM_SIZE / 2], PROGRAM_SIZE / 2, 1, false)
         || !rom_set_load_region(roms, "soundcpu", m->sound_program, m->sound_size, 1, true)
         || !rom_set_load_region(roms, "tiles", packed, tiles, 1, false)
         || !rom_set_load_region(roms, "sprites", m->sprites, sprites, 1, false)
         || (m->has_v25 && !load_protection(m, roms)))
      return false;
   if (m->multi32)
   {
      memset(m->samples, 0xFF, SAMPLE_SIZE);
      if (!rom_set_load_region(roms, "pcm", m->samples, SAMPLE_SIZE, 1, true))
         return false;
      m->sample_size = SAMPLE_SIZE;
   }
   if (eeprom >= sizeof(words))
   {
      if (!rom_set_load_region(roms, "eeprom", words, sizeof(words), 1, false))
         return false;
      for (i = 0; i < 64; i++)
         m->default_eeprom[i] = (UINT16)(words[i * 2] << 8 | words[i * 2 + 1]);
      m->has_default_eeprom   = true;
   }

   system32_video_unpack(m->tiles, packed, tiles);
   fill_up((UINT8 *)m->sprites, round_up(rom_set_region_size(roms, "sprites"), 1, sprites), sprites);
   for (i = 0; i < sprites / 4; i++)
   {
      const UINT8 *bytes = (const UINT8 *)&m->sprites[i];
      m->sprites[i]      = (UINT32)bytes[0] << 24 | (UINT32)bytes[1] << 16 | (UINT32)bytes[2] << 8 | bytes[3];
   }
   return true;
}

/******************************************************************************
 Setup
******************************************************************************/

bool system32_is_for(const game_t *game)
{
   return !strcmp(game->stepping, "S32") || !strcmp(game->stepping, "M32");
}

static size_t divide_memory(system32_board_t *b, UINT8 *memory)
{
   size_t at          = 0;
   const int screens  = b->machine->multi32 ? 2 : 1;
   int i;

   b->work_ram        = (UINT8 *)take(memory, &at, WORK_SIZE(b->machine));
   b->video_ram       = (UINT16 *)take(memory, &at, VIDEO_SIZE);
   b->sprite_ram      = (UINT16 *)take(memory, &at, SPRITE_SIZE);
   b->shared_ram      = (UINT8 *)take(memory, &at, SHARED_SIZE);
   b->dual_ram        = (UINT8 *)take(memory, &at, DUAL_SIZE);
   for (i = 0; i < screens; i++)
   {
      b->palette[i]   = (UINT16 *)take(memory, &at, PALETTE_SIZE);
      b->mixer[i]     = (UINT16 *)take(memory, &at, MIXER_SIZE);
   }
   return at;
}

static void init_sound(system32_board_t *b)
{
   system32_t *m             = b->machine;

   bus_init(&b->sound_bus, b);
   b->sound_bus.read8        = sound_read;
   b->sound_bus.write8       = sound_write;
   b->sound_bus.io_read8     = sound_read_port;
   b->sound_bus.io_write8    = sound_write_port;
   b->sound_bus.rom          = m->sound_program;
   b->sound_bus.rom_size     = 0xA000;
   z80_init(&b->z80, &b->sound_bus, acknowledge_sound);
   ym3438_init(&b->ym[0], 1);
   ym3438_init(&b->ym[1], 1);
   rf5c68_init(&b->rf5c68);
   multipcm_init(&b->multipcm, MULTIPCM_CLOCK);
   b->resampler.filter       = m->filter;
   b->resampler.rows         = FILTER_ROWS;
   resampler_set_rates(&b->resampler, PCM_RATE(m), YM_RATE(m));
}

static bool init_video(system32_board_t *b)
{
   system32_t *m       = b->machine;
   system32_video_memory_t memory;

   memory.video_ram    = b->video_ram;
   memory.sprite_ram   = b->sprite_ram;
   memory.palette[0]   = b->palette[0];
   memory.palette[1]   = b->palette[1];
   memory.mixer[0]     = b->mixer[0];
   memory.mixer[1]     = b->mixer[1];
   memory.tiles        = m->tiles;
   memory.sprites      = m->sprites;
   memory.tile_mask    = m->tile_mask;
   memory.sprite_banks = m->sprite_banks;
   memory.multi32      = m->multi32;
   if (!system32_video_init(&b->video, &memory))
      return false;
   b->video.bands      = &b->machine->bands;
   return true;
}

/* How long the EEPROM takes, in clocks of the V60: 1750, 8000 and 1000 us */
static void init_eeprom(system32_board_t *b)
{
   const UINT64 clocks       = (UINT64)MAIN_CLOCKS(b->machine);

   eeprom_init(&b->eeprom);
   b->eeprom_times.clock     = eeprom_clock;
   b->eeprom_times.object    = b;
   b->eeprom_times.write     = (clocks * 1750 + 999999) / 1000000;
   b->eeprom_times.write_all = (clocks * 8000 + 999999) / 1000000;
   b->eeprom_times.erase     = (clocks * 1000 + 999999) / 1000000;
   b->eeprom_times.erase_all = b->eeprom_times.write_all;
   b->eeprom.times           = &b->eeprom_times;
}

static system32_board_t *create_board(system32_t *m, int number)
{
   system32_board_t *b = (system32_board_t *)calloc(1, sizeof(*b));
   int i;

   if (!b)
      return NULL;
   m->boards[number]   = b;
   b->machine          = m;
   b->number           = number;
   b->memory_size      = divide_memory(b, NULL);
   b->memory           = (UINT8 *)calloc(1, b->memory_size);
   if (!b->memory)
      return NULL;
   divide_memory(b, b->memory);
   b->video_ram[0xFF80] = 0x8000;
   for (i = 0; i < (m->multi32 ? 2 : 1); i++)
      memset(b->mixer[i], 0xFF, MIXER_SIZE);
   if (!init_video(b))
      return NULL;
   b->state.random     = number ? ~0x9D14ABD7u : 0x9D14ABD7u;
   b->state.sound_held = 1;
   memset(b->ports, 0xFF, sizeof(b->ports));
   memset(b->more_ports, 0xFF, sizeof(b->more_ports));
   memset(b->analog, m->kind == DRAGON_BALL ? 0xFF : 0x80, sizeof(b->analog));

   bus_init(&b->bus, b);
   b->bus.read8        = read8;
   b->bus.read16       = read16;
   b->bus.write8       = write8;
   b->bus.write16      = write16;
   select_v60(b);
   v60_init(&b->bus, NULL, acknowledge, b);
   if (m->multi32)
      v60_set_v70();
   v60_set_fetch_region(0, PROGRAM_SIZE, m->program);
   v60_set_fetch_region(0xF00000, PROGRAM_SIZE / 2, m->program);
   v60_skip_idle(is_steady);

   if (m->has_v25)
   {
      bus_init(&b->protection_bus, b);
      b->protection_bus.read8  = protection_read;
      b->protection_bus.write8 = protection_write;
      v25_init(&b->v25, &b->protection_bus, m->opcodes);
      b->v25.pages[0]          = m->protection;
      b->v25.pages[15]         = m->protection;
   }
   init_sound(b);
   init_eeprom(b);
   return b;
}

static void set_opcodes(system32_t *m)
{
   const bool arabian_fight = m->kind == ARABIAN_FIGHT;
   const UINT8 (*pairs)[2]  = arabian_fight ? opcodes_arabfgt : opcodes_ga2;
   const size_t count       = arabian_fight ? ARRAY_SIZE(opcodes_arabfgt) : ARRAY_SIZE(opcodes_ga2);
   size_t i;

   for (i = 0; i < count; i++)
      m->opcodes[pairs[i][0]] = pairs[i][1];
}

bool system32_load(system32_t *m, rom_set_t *roms)
{
   unsigned i;

   if (!load_roms(m, roms))
      return false;
   set_opcodes(m);
   m->has_ppi         = m->has_v25 || m->kind == BURNING_RIVAL || m->kind == DARK_EDGE || m->kind == HARD_DUNK || m->kind == SPIDER_MAN;
   for (i = 0; i < ARRAY_SIZE(us_coins); i++)
      if (!strcmp(m->game.name, us_coins[i]))
         m->has_us_coins = true;
   m->other_v60       = calloc(1, v60_get_size());
   if (!m->other_v60 || !create_board(m, 0) || (!m->multi32 && system32_screens(m) == 2 && !create_board(m, 1)))
   {
      ErrorLog("There is not enough memory for the System 32.");
      return false;
   }
   system32_clear_nvram(m);
   system32_set_scale(m, m->scale);

   InfoLog("Title:          %s", m->game.title);
   InfoLog("ROM Set:        %s", m->game.name);
   InfoLog("Developer:      %s", m->game.manufacturer);
   InfoLog("Year:           %u", m->game.year);
   InfoLog("Hardware:       Sega System %s%s", m->multi32 ? "Multi 32" : "32", m->boards[1] ? ", two boards" : "");
   return true;
}

static int find_kind(const char *name)
{
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(kinds); i++)
      if (!strcmp(name, kinds[i].name))
         return kinds[i].kind;
   return OTHER;
}

system32_t *system32_create(const config_t *config, const game_t *game)
{
   system32_t *m = (system32_t *)calloc(1, sizeof(*m));

   if (!m)
      return NULL;
   m->config     = config;
   m->game       = *game;
   m->multi32    = !strcmp(game->stepping, "M32");
   m->width      = SYSTEM32_MAX_WIDTH;
   m->scale      = 1;
   m->kind       = find_kind(game->name);
   if (!m->kind)
      m->kind    = find_kind(game->parent);
   return m;
}

void system32_free(system32_t *m)
{
   int i;

   if (!m)
      return;
   net_ring_disconnect();
   board_bands_stop(&m->bands);
   for (i = 0; i < 2; i++)
      if (m->boards[i])
      {
         system32_video_free(&m->boards[i]->video);
         free(m->boards[i]->memory);
         free(m->boards[i]);
      }
   free(m->other_v60);
   free(m->roms);
   free(m);
}
