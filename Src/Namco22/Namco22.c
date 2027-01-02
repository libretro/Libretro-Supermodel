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
 * Namco22.c
 *
 * The Namco System 22: see Namco22.h.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Phil Stroffolino, hap, R.
 * Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * What the 68020 of a System 22 has at which address:
 *
 *    00000000   program ROM, 2 MB            58000000   EEPROM, 8 KB
 *    10000000   RAM, 128 KB, and again       60004000   RAM that the MCU has too, 32 KB
 *    18000000                                70000000   polygon RAM, 32K words of 24 bits
 *    20000000   key chip                     90010000   fog, 32 KB
 *    20010000   RAM of the C139, 16 KB       90020000   mixer
 *    20020000   and its registers            90028000   palette, 96 KB
 *    40000000   C383: interrupts, resets     90080000   characters, 128 KB
 *    50000000   DIP switches                 900A0000   registers of the text layer
 *
 * and that of a Super System 22, with 24 bits of address:
 *
 *    000000   program ROM, 4 MB              860000   spots, through a port
 *    400000   key chip                       880000   characters
 *    410000   RAM of the C139, 420000 regs   8A0000   registers of the text layer
 *    430000   gun                            900000   RAM to copy sprites from, 940000 regs
 *    440000   DIP switches                   980000   sprites, 9A0000 their attributes
 *    460000   EEPROM                         A04000   RAM that the MCU has too
 *    700000   C383                           C00000   polygon RAM
 *    800000   chips that are on              E00000   RAM, 256 KB
 *    810000   fog, 824000 mixer, 828000 palette
 *
 * The master DSP takes the display list apart. It has the polygon RAM at 8000-FFFF, 16 bits at a
 * time, and ports: for the points of models, for polygons it makes itself, for the program of the
 * slave, and to start the PDP, which goes through the display list too.
 */

#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Model3/DriveBoard/DriveBoard.h"
#include "Namco22.h"
#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "OSD/Video.h"

/* Lines of 814 pixels, at 25.6 MHz. The machine goes on in quarters of a line. */
#define LINES            525
#define SLICES           4

/* Cycles in such a quarter, as fractions: the 68020 has 24.576 MHz, the DSPs 40 MHz, and the MCU
 * 8.192 MHz */
#define MAIN_CYCLES      19536
#define MAIN_PART        100
#define DSP_CYCLES       10175
#define DSP_PART         32
#define MCU_CYCLES       6512
#define MCU_PART         100
/* The rate that the DSPs have serial interrupts at is not known. 100 Hz, in their clocks: */
#define SERIAL_CLOCKS    400000

/* The C352 makes a sample in as many cycles of the MCU */
#define SAMPLE_CYCLES    96

#define RAM_SIZE         0x20000
#define RAM_SIZE_SUPER   0x40000
#define PALETTE_SIZE     0x18000
#define CHARACTER_SIZE   0x20000
#define ATTRIBUTE_SIZE   0xA00
#define VICS_SIZE        0x10000
#define VICS_REGISTERS   0x80
#define SPOT_WORDS       0x800
#define EEPROM_SIZE      0x2000
#define MCU_ROM_SIZE     0x80000
#define TEXEL_SIZE       0x1000000
#define TILES            0x100000
#define POINT_SIZE       0x800000
#define SAMPLE_SIZE      0x1000000
#define DSP_ROM_WORDS    0x1000

/* Lines of the C383's interrupts, of which a Super System 22 has two at another place */
#define IRQ_SCI          2
#define IRQ_VBLANK(m)    ((m)->super ? 0u : 4u)
#define IRQ_POSITION(m)  ((m)->super ? 1u : 0u)

/* Its registers that hold the MCU in reset, and that the DSPs are controlled with */
#define SYSTEM_MCU(m)    ((m)->super ? 0x16u : 0x18u)
#define SYSTEM_DSPS(m)   ((m)->super ? 0x1Cu : 0x1Au)

/* What the next word for the slave is */
enum { UPLOAD_COMMAND, UPLOAD_ADDRESS, UPLOAD_WORDS };

enum
{
   CONTROLS_DRIVING,                /* System 22, with an I/O board */
   CONTROLS_CYBER_COMMANDO,
   CONTROLS_AQUA_JET,               /* Super System 22 */
   CONTROLS_AIR_COMBAT,
   CONTROLS_ALPINE,
   CONTROLS_ALPINE_SURFER,
   CONTROLS_ARMADILLO,
   CONTROLS_CYBER_CYCLES,
   CONTROLS_DIRT_DASH,
   CONTROLS_PROP_CYCLE,
   CONTROLS_TIME_CRISIS,
   CONTROLS_TOKYO_WARS
};

/* What is different from game to game */
struct board
{
   const char *name;
   int controls;
   int key_offset;                  /* -1 without a number */
   UINT16 key_number;
   int start_lamp;
   bool remapped;                   /* tiles of textures that are not turned are others */
};

static const struct board boards[] =
{
   { "ridgerac", CONTROLS_DRIVING,        -1,  0,      -1, true },
   { "ridgera2", CONTROLS_DRIVING,        0,   0x0172, -1, true },
   { "raverace", CONTROLS_DRIVING,        -1,  0,      -1, false },
   { "acedrive", CONTROLS_DRIVING,        3,   0x0173, -1, true },
   { "victlap",  CONTROLS_DRIVING,        2,   0x0188, -1, false },
   { "cybrcomm", CONTROLS_CYBER_COMMANDO, 1,   0x0185, -1, true },
   { "adillor",  CONTROLS_ARMADILLO,      -1,  0,      4,  false },
   { "airco22b", CONTROLS_AIR_COMBAT,     -1,  0,      1,  false },
   { "alpinerd", CONTROLS_ALPINE,         1,   0x0187, 4,  false },
   { "alpines",  CONTROLS_ALPINE_SURFER,  1,   0x01A9, 4,  false },
   { "alpinr2b", CONTROLS_ALPINE,         -1,  0,      4,  false },
   { "aquajet",  CONTROLS_AQUA_JET,       -1,  0,      4,  false },
   { "cybrcycc", CONTROLS_CYBER_CYCLES,   0xF, 0x0387, 9,  false },
   { "dirtdash", CONTROLS_DIRT_DASH,      0,   0x01A2, -1, false },
   { "propcycl", CONTROLS_PROP_CYCLE,     -1,  0,      2,  false },
   { "timecris", CONTROLS_TIME_CRISIS,    -1,  0,      -1, false },
   { "tokyowar", CONTROLS_TOKYO_WARS,     4,   0x01A8, 1,  false }
};

/* The wheel and pedals of the games with an I/O board: where they go from and to, and what that
 * board adds */
struct driving
{
   const char *name;
   UINT16 left, right, gas, brake;
   UINT16 add_wheel, add_gas, add_brake;
};

static const struct driving wheels[] =
{
   { "raverace", 0x280, 0xD80, 0x610, 0x610, 32,    992, 3008 },
   { "acedrive", 0x200, 0xE00, 0x480, 0x240, 2048,  992, 3008 },
   { "victlap",  0x200, 0xE00, 0x480, 0x240, 2048,  992, 3008 },
   { "",         0x280, 0xD80, 0x610, 0x610, 0x160, 884, 809 }
};

static UINT64 timing_ticks(void)
{
   return (UINT64)cpu_features_get_perf_counter();
}

/* Speakers that are elsewhere in the cabinet, at the outputs of the C352 for the rear: in halves of the level of those
 * in front. What Air Combat 22 has there is the front once more, for a subwoofer. */
struct own_speakers
{
   const char *name;
   INT32 levels[2];
};

static const struct own_speakers own_speakers[] =
{
   { "tokyowar", { 1, 2 } },        /* one that shakes the seat, and the crew's voices behind the head */
   { "cybrcycc", { 2, 0 } },        /* in the tank */
   { "aquajet",  { 2, 0 } },
   { "dirtdash", { 0, 1 } }         /* the road */
};

static bool is_game(const namco22_t *m, const char *name)
{
   return !strcmp(m->game.name, name) || !strcmp(m->game.parent, name);
}

static INLINE UINT32 get_long(const UINT8 *p)
{
   return (UINT32)p[0] << 24 | (UINT32)p[1] << 16 | (UINT32)p[2] << 8 | p[3];
}

static INLINE void put_long(UINT8 *p, UINT32 data, UINT32 mask)
{
   if (mask & 0xFF000000)
      p[0] = (UINT8)(data >> 24);
   if (mask & 0x00FF0000)
      p[1] = (UINT8)(data >> 16);
   if (mask & 0x0000FF00)
      p[2] = (UINT8)(data >> 8);
   if (mask & 0x000000FF)
      p[3] = (UINT8)data;
}

#define SIGNED24(v) ((INT32)((UINT32)(v) << 8) >> 8)

/* The whole cycles of what is to be run, of which the rest stays */
static int take_cycles(INT32 *credit, int cycles, int part)
{
   int whole;

   *credit += cycles;
   if (*credit < part)
      return 0;
   whole    = *credit / part;
   *credit -= whole * part;
   return whole;
}

/******************************************************************************
 Interrupts
******************************************************************************/

static int acknowledge_irq(int irq)
{
   (void)irq;
   return M68K_IRQ_AUTOVECTOR;      /* the line stays */
}

/* The 68020 gets to see it after the instruction */
static void update_irq(namco22_t *m)
{
   namco22_state_t *s = &m->state;
   int level          = 7;

   while (level && !(s->irq_levels >> level & 1))
      level--;
   if (level == s->irq_level)
      return;
   s->irq_level = (UINT8)level;
   if (m->main_runs)
      M68KEndTimeslice();
   else
      M68KSetIRQ(level);
}

static void set_level(namco22_t *m, unsigned level, bool on)
{
   if (!level)
      return;
   if (on)
      m->state.irq_levels |= (UINT8)(1u << level);
   else
      m->state.irq_levels &= (UINT8)~(1u << level);
   update_irq(m);
}

static void request_irq(namco22_t *m, unsigned line)
{
   if (!(m->state.irq_enabled >> line & 1))
      return;
   m->state.irq_requests |= (UINT8)(1u << line);
   set_level(m, m->state.system[line] & 7, true);
}

static void end_irq(namco22_t *m, unsigned line)
{
   m->state.irq_requests &= (UINT8)~(1u << line);
   set_level(m, m->state.system[line] & 7, false);
}

static void set_irq(namco22_t *m, unsigned line, UINT8 data)
{
   namco22_state_t *s   = &m->state;
   const unsigned level = s->system[line] & 7;
   const bool enabled   = m->super ? (data & 7) != 0 : (data & 0x10) != 0;

   if (enabled)
      s->irq_enabled |= (UINT8)(1u << line);
   else
      s->irq_enabled &= (UINT8)~(1u << line);
   if (!(s->irq_requests >> line & 1))
      return;
   if (!enabled)
      end_irq(m, line);
   else if (level != (data & 7u))
   {
      set_level(m, level, false);
      set_level(m, data & 7, true);
   }
}

/******************************************************************************
 The C383
******************************************************************************/

/* One that is held in reset does not run, and starts anew */
static void set_master(namco22_t *m, bool on)
{
   if (!m->has_dsps)
      return;
   if (on && !m->state.master_on)
      tms32025_reset(&m->master);
   m->state.master_on = on;
}

static void set_slave(namco22_t *m, bool on)
{
   if (!m->has_dsps)
      return;
   if (on && !m->state.slave_on)
      tms32025_reset(&m->slave);
   m->state.slave_on = on;
}

/* 0: both are off, 1: on, FF: the master is, for what is to be loaded */
static void control_dsps(namco22_t *m, UINT8 data)
{
   if (data != 0 && data != 1 && data != 0xFF)
      return;
   set_master(m, data != 0);
   if (data != 0xFF)
      set_slave(m, data != 0);
   m->state.dsp_irqs = data == 1;
}

static void write_system(namco22_t *m, unsigned reg, UINT8 data)
{
   const unsigned lines = m->super ? 4 : 5;

   reg &= 0x1F;
   if (reg < lines)
      set_irq(m, reg, data);
   else if (reg < 2 * lines)
      end_irq(m, reg - lines);
   else if (reg == SYSTEM_MCU(m))
      m37710_hold_reset(&m->mcu, !data || !m->has_mcu);
   else if (reg == SYSTEM_DSPS(m) && data != m->state.system[reg])
      control_dsps(m, data);
   m->state.system[reg] = data;
}

/******************************************************************************
 Points, and the PDP
******************************************************************************/

static UINT32 point_ram_start(const namco22_t *m)
{
   return m->super ? 0xF80000 : 0xF00000;
}

static UINT32 read_point(const namco22_t *m, UINT32 addr)
{
   addr &= 0xFFFFFF;
   if (addr < POINT_SIZE / 4)
      return (UINT32)m->point_rom[addr];
   addr -= point_ram_start(m);
   return addr < NAMCO22_POINT_RAM ? (UINT32)SIGNED24(m->point_ram[addr]) : 0xFFFFFFFF;
}

static void write_point(namco22_t *m, UINT32 addr, UINT32 data)
{
   addr = (addr & 0xFFFFFF) - point_ram_start(m);
   if (addr < NAMCO22_POINT_RAM)
      m->point_ram[addr] = data & 0xFFFFFF;
}

#define LIST_WORD(addr)             (m->polygon_ram[(addr) & 0x7FFF])
#define SET_LIST_WORD(addr, data)   (m->polygon_ram[(addr) & 0x7FFF] = (UINT32)SIGNED24(data))

/*
 * Corners, each of which goes to all the places in the point RAM where it is used. A table has how
 * many these are, and then for each field that many addresses. Fields are, by bits of the word:
 * brightness, u and v, x and y and z, and three more. The first two leave what they share a word
 * with.
 */
static unsigned scatter(namco22_t *m, unsigned at)
{
   static const UINT8 words[4] = { 1, 2, 3, 3 };
   const unsigned fields       = LIST_WORD(at) & 0xF;
   unsigned count              = LIST_WORD(at + 1) & 0xFFFF;
   UINT32 *table               = &m->state.pdp_table;

   at += 2;
   while (count--)
   {
      const unsigned uses = read_point(m, (*table)++) & 0xFFFF;
      unsigned field, use, i;

      for (field = 0; field < 4; field++)
      {
         if (!(fields >> field & 1))
            continue;
         for (use = 0; use < uses; use++)
         {
            const UINT32 to = read_point(m, (*table)++);
            for (i = 0; i < words[field]; i++)
            {
               const UINT32 value = LIST_WORD(at + i) & 0xFFFF;
               const UINT32 old   = read_point(m, to + i);
               if (field == 0)
                  write_point(m, to, (old & 0xFFFF) | (value & 0xFF) << 16);
               else if (field == 1)
                  write_point(m, to + i, (old & 0xFF0000) | value);
               else
                  write_point(m, to + i, (UINT32)(INT32)(INT16)value);
            }
         }
         at += words[field];
      }
   }
   return at;
}

/*
 * The PDP goes through the display list, for commands of its own: these move words between that and
 * the point RAM. The end of what the master DSP has written so far is a jump to itself, where it
 * waits until that is another.
 */
static void run_pdp(namco22_t *m, unsigned at)
{
   namco22_state_t *s = &m->state;
   int guard;

   s->pdp_waits = 0;
   for (guard = 0; guard < 0x8000; guard++)
   {
      unsigned command, count, start;
      UINT32 from, to;

      at     &= 0x7FFF;
      start   = at;
      command = LIST_WORD(at++) & 0xFFFF;
      switch (command)
      {
         case 0xFFF0:               /* nothing */
            break;
         case 0xFFF5:               /* a word to the point RAM, */
            write_point(m, LIST_WORD(at), LIST_WORD(at + 1));
            at += 2;
            break;
         case 0xFFF6:               /* and one from there */
            SET_LIST_WORD(LIST_WORD(at + 1), read_point(m, LIST_WORD(at)));
            at += 2;
            break;
         case 0xFFF7:               /* several: within the list, */
         case 0xFFFA:               /* from the point RAM, */
         case 0xFFFC:               /* and within that */
            from  = LIST_WORD(at);
            to    = LIST_WORD(at + 1);
            count = LIST_WORD(at + 2) & 0xFFFF;
            at   += 3;
            for (; count; count--, from++, to++)
            {
               const UINT32 word = command == 0xFFF7 ? LIST_WORD(from) : read_point(m, from);
               if (command == 0xFFFC)
                  write_point(m, to, word);
               else
                  SET_LIST_WORD(to, word);
            }
            break;
         case 0xFFF8:
            s->pdp_table = LIST_WORD(at++) & 0xFFFFFF;
            break;
         case 0xFFF9:
            at = scatter(m, at);
            break;
         case 0xFFFB:               /* several that are here */
            to    = LIST_WORD(at);
            count = LIST_WORD(at + 1) & 0xFFFF;
            for (at += 2; count; count--)
               write_point(m, to++, LIST_WORD(at++));
            break;
         case 0xFFFD:               /* those for other chips */
            at += 1 + (LIST_WORD(at) & 0xFFFF);
            break;
         case 0xFFFE:
            at++;
            break;
         case 0xFFFF:
            at = LIST_WORD(at) & 0x7FFF;
            if (at == start)
            {
               s->pdp_waits    = 1;
               s->pdp_waits_at = (UINT16)start;
               return;
            }
            break;
         default:                   /* what the slave DSP is for */
            count = LIST_WORD(at) & 0xFFFF;
            if (command >= 0xFFF0 || (count != 0x15 && count != 0x10 && count != 0x0A && count != 0x0D))
               return;
            at += 1 + count;
            break;
      }
   }
}

/* The jump that the PDP waits at goes somewhere else, or it is no more */
static INLINE void list_changed(namco22_t *m, unsigned index)
{
   namco22_state_t *s = &m->state;

   if (!s->pdp_waits)
      return;
   if (index == s->pdp_waits_at)
   {
      if ((LIST_WORD(index) & 0xFFFF) != 0xFFFF)
         s->pdp_waits = 0;
   }
   else if (index == ((s->pdp_waits_at + 1u) & 0x7FFF) && (LIST_WORD(index) & 0x7FFF) != s->pdp_waits_at)
      run_pdp(m, s->pdp_waits_at);
}

/******************************************************************************
 The Master DSP
******************************************************************************/

/* The display list is 24 bits wide. A port says which 16 of them are meant, or that both halves
 * are, one after the other. */
static UINT16 master_read_data(void *object, UINT32 addr)
{
   namco22_t *m = (namco22_t *)object;
   UINT32 word;

   if (addr < 0x8000)
      return 0;
   word = LIST_WORD(addr);
   switch (m->state.dsp_bank & 3)
   {
      case 0:
         return (UINT16)word;
      case 1:
         return (UINT16)(word >> 16);
      case 2:
         m->state.dsp_latch = (UINT16)(word >> 16);
         return (UINT16)word;
   }
   return 0;
}

static void master_write_data(void *object, UINT32 addr, UINT32 data)
{
   namco22_t *m = (namco22_t *)object;
   UINT32 *word;

   if (addr < 0x8000)
      return;
   word = &LIST_WORD(addr);
   switch (m->state.dsp_bank & 3)
   {
      case 0:
         *word = (*word & 0xFFFF0000) | (data & 0xFFFF);
         break;
      case 1:
         *word = (*word & 0xFFFF) | data << 16;
         break;
      case 2:
         *word = (UINT32)m->state.dsp_latch << 16 | (data & 0xFFFF);
         break;
   }
   list_changed(m, addr & 0x7FFF);
}

static UINT16 master_read_io(void *object, UINT32 port)
{
   namco22_t *m       = (namco22_t *)object;
   namco22_state_t *s = &m->state;

   switch (port)
   {
      case 0x0:
         s->point_data = read_point(m, s->point_address++);
         return (UINT16)s->point_data;
      case 0x1:
         return (UINT16)(0x8000 | (s->point_data >> 16 & 0xFF));
      case 0x2:                     /* starts the PDP */
         s->pdp_frame = s->frame + (s->line >= NAMCO22_HEIGHT ? 1 : 0);
         s->pdp_ran   = 1;
         s->bio       = 1;
         if (m->super)
            run_pdp(m, LIST_WORD(0x7FFF) & 0xFFFF);
         return 0;
      case 0x3:
         s->bio       = 0;
         s->upload    = UPLOAD_COMMAND;
         return 0;
      case 0x9:                     /* a chip has done what it was told to */
         return 0x63;
   }
   return 0;
}

/* Commands for the slave, and its program */
static void write_upload(namco22_t *m, UINT32 data)
{
   namco22_state_t *s = &m->state;

   if (s->upload == UPLOAD_ADDRESS)
   {
      s->upload_address = (UINT16)data;
      s->upload         = UPLOAD_WORDS;
   }
   else if (s->upload == UPLOAD_WORDS)
   {
      tms32025_program_written(&m->slave, 0x8000 + (s->upload_address & 0x1FFFu));
      m->slave_ram[s->upload_address++ & 0x1FFF] = (UINT16)data;
   }
   else if (data == 0x00)
      set_slave(m, false);
   else if (data == 0x01)
      s->upload = UPLOAD_ADDRESS;
   else if (data == 0x03 || data == 0x10)
      set_slave(m, true);
}

static void master_write_io(void *object, UINT32 port, UINT32 data)
{
   namco22_t *m       = (namco22_t *)object;
   namco22_state_t *s = &m->state;

   switch (port)
   {
      case 0x0:
         s->point_data    = (s->point_data & 0xFFFF0000) | (data & 0xFFFF);
         write_point(m, s->point_address++, s->point_data);
         break;
      case 0x1:
         s->point_data    = (s->point_data & 0xFFFF) | data << 16;
         break;
      case 0x3:
         s->point_address = s->point_address << 16 | (data & 0xFFFF);
         break;
      case 0x7:
         write_upload(m, data & 0xFFFF);
         break;
      case 0x8:
         s->direct_count  = 0;
         s->refreshed     = 1;
         break;
      case 0xC:
         if (s->direct_count >= NAMCO22_DIRECT_WORDS)
            break;
         s->direct[s->direct_count++] = (UINT16)data;
         if (s->direct_count == NAMCO22_DIRECT_WORDS)
            namco22_polygons_add(m->polygons, s->direct);
         break;
      case 0xD:
         s->dsp_bank      = (UINT16)data;
         break;
   }
}

/* All but the ones that go on in the points, start the PDP or begin an upload */
static bool master_steady(void *object, UINT32 port)
{
   (void)object;
   return port == 1 || port > 3;
}

static bool master_bio(void *object)
{
   return ((namco22_t *)object)->state.bio != 0;
}

static UINT16 master_receive(void *object)
{
   return ((namco22_t *)object)->state.serial;
}

/******************************************************************************
 The Slave DSP
******************************************************************************/

static UINT16 slave_read_data(void *object, UINT32 addr)
{
   const namco22_t *m = (const namco22_t *)object;
   return addr >= 0x8000 && addr < 0xA000 ? m->slave_ram[addr - 0x8000] : 0;
}

static void slave_write_data(void *object, UINT32 addr, UINT32 data)
{
   namco22_t *m = (namco22_t *)object;
   if (addr >= 0x8000 && addr < 0xA000)
   {
      m->slave_ram[addr - 0x8000] = (UINT16)data;
      tms32025_program_written(&m->slave, addr);
   }
}

static UINT16 slave_read_io(void *object, UINT32 port)
{
   (void)object;
   return port == 3 ? 0x10 : 0;
}

static bool slave_steady(void *object, UINT32 port)
{
   (void)object;
   (void)port;
   return true;
}

static bool slave_bio(void *object)
{
   (void)object;
   return true;
}

static void slave_transmit(void *object, UINT32 data)
{
   ((namco22_t *)object)->state.serial_next = (UINT16)data;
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

static void run_dsps(namco22_t *m)
{
   namco22_state_t *s = &m->state;
   const int clocks   = take_cycles(&s->dsp_credit[0], DSP_CYCLES, DSP_PART);
   const int slave    = take_cycles(&s->dsp_credit[1], DSP_CYCLES, DSP_PART);

   s->serial_left -= clocks;
   if (s->serial_left <= 0)
   {
      s->serial_left += SERIAL_CLOCKS;
      if (s->dsp_irqs)
      {
         s->serial = s->serial_next;
         tms32025_interrupt(&m->master, TMS32025_RINT);
         tms32025_interrupt(&m->master, TMS32025_XINT);
         tms32025_interrupt(&m->slave, TMS32025_RINT);
         tms32025_interrupt(&m->slave, TMS32025_XINT);
      }
   }
   if (s->master_on && clocks > 0)
      s->dsp_credit[0] -= (tms32025_run(&m->master, clocks) - clocks) * DSP_PART;
   if (s->slave_on && slave > 0)
      s->dsp_credit[1] -= (tms32025_run(&m->slave, slave) - slave) * DSP_PART;
}

/******************************************************************************
 Registers of the Text Layer, the Key Chip
******************************************************************************/

/* Where the beam is, and which frame this is */
static UINT16 read_text_register(const namco22_t *m, unsigned reg)
{
   if (reg == 5)
      return (UINT16)(0x8000 | m->state.line);
   if (reg == 7)
      return (UINT16)m->state.frame;
   return m->state.text_registers[reg & 7];
}

/* The interrupt comes at a line that is counted in twos from the end of the display */
static void find_position_line(namco22_t *m)
{
   const unsigned line = m->state.text_registers[4] * 2u;
   m->state.position_line = line < LINES ? (int)((line + NAMCO22_HEIGHT) % LINES) : -1;
}

static void write_text_register(namco22_t *m, unsigned reg, UINT32 data, UINT32 mask)
{
   UINT16 *word = &m->state.text_registers[reg & 7];

   if ((reg & 7) == 0)
      namco22_video_scroll(&m->video, m->state.line, m->state.frame);
   *word = (UINT16)((*word & ~mask) | (data & mask));
   if ((reg & 7) == 4)
      find_position_line(m);
}

/* A number that the game wants to see, and random ones everywhere else */
static UINT16 read_key(namco22_t *m, unsigned index)
{
   namco22_state_t *s = &m->state;
   const UINT16 last  = s->keycus;

   if (m->key_offset >= 0 && index == (unsigned)m->key_offset)
      return m->key_number;
   if (m->controls == CONTROLS_AIR_COMBAT)
      return 0;
   do
   {
      s->random = s->random * 1664525u + 1013904223u;
      s->keycus = (UINT16)(s->random >> 16);
   } while (s->keycus == last);
   return s->keycus;
}

/******************************************************************************
 What both Buses have
******************************************************************************/

/* The bus is 32 bits wide, and @mask has the bytes of it that are meant. Chips with 16 bits are asked
 * for their halves. */
#define READ_HALVES(result, read) \
   do { \
      result = 0; \
      if (mask & 0xFFFF0000) \
      { \
         const unsigned index = (addr & 0xFFFF) >> 1; \
         result = (UINT32)(read) << 16; \
      } \
      if (mask & 0x0000FFFF) \
      { \
         const unsigned index = ((addr & 0xFFFF) >> 1) + 1; \
         result |= (UINT32)(read); \
      } \
   } while (0)

#define WRITE_HALVES(write) \
   do { \
      if (mask & 0xFFFF0000) \
      { \
         const unsigned index = (addr & 0xFFFF) >> 1; \
         const UINT32 half    = data >> 16; \
         const UINT32 bits    = mask >> 16; \
         write; \
      } \
      if (mask & 0x0000FFFF) \
      { \
         const unsigned index = ((addr & 0xFFFF) >> 1) + 1; \
         const UINT32 half    = data & 0xFFFF; \
         const UINT32 bits    = mask & 0xFFFF; \
         write; \
      } \
   } while (0)

static INLINE void write_half(UINT16 *word, UINT32 data, UINT32 mask)
{
   *word = (UINT16)((*word & ~mask) | (data & mask));
}

static UINT32 read_program(const namco22_t *m, UINT32 addr)
{
   const UINT16 *words = &m->program[(addr & m->program_mask) >> 1];
   return (UINT32)words[0] << 16 | words[1];
}

static UINT32 read_system(const namco22_t *m, UINT32 addr)
{
   return get_long(&m->state.system[addr & 0x1C]);
}

static void write_system_long(namco22_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   int i;
   for (i = 0; i < 4; i++)
      if (mask >> (24 - 8 * i) & 0xFF)
         write_system(m, (addr & 0x1C) + (unsigned)i, (UINT8)(data >> (24 - 8 * i)));
}

/* 24 bits, of which the upper byte brings its sign */
static void write_list(namco22_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   UINT32 *word = &LIST_WORD(addr >> 2);

   if (mask & 0x00FF0000)
   {
      mask |= 0xFF000000;
      data  = (UINT32)SIGNED24(data);
   }
   *word = (*word & ~mask) | (data & mask);
   list_changed(m, addr >> 2 & 0x7FFF);
}

/******************************************************************************
 The Bus of a System 22
******************************************************************************/

static UINT32 read_bus(namco22_t *m, UINT32 addr, UINT32 mask)
{
   UINT32 value;

   switch (addr >> 24)
   {
      case 0x00:
         return addr < 0x200000 ? read_program(m, addr) : 0;
      case 0x10:
      case 0x18:
         return (addr & 0xFFFFFF) < RAM_SIZE ? get_long(&m->ram[addr & (RAM_SIZE - 1)]) : 0;
      case 0x20:
         if ((addr & 0xFFFFFF) < 0x10)
         {
            READ_HALVES(value, read_key(m, index));
            return value;
         }
         if ((addr & 0xFFFFFF) >= 0x10000 && (addr & 0xFFFFFF) < 0x14000)
         {
            READ_HALVES(value, namco22_link_read_ram(&m->link, index));
            return value;
         }
         if ((addr & 0xFFFFFF) >= 0x20000 && (addr & 0xFFFFFF) < 0x20010)
         {
            READ_HALVES(value, namco22_link_read(&m->link, index));
            return value;
         }
         return 0;
      case 0x40:
         return (addr & 0xFFFFFF) < 0x20 ? read_system(m, addr) : 0;
      case 0x50:                    /* switches that are off, and no pads of developers */
         if ((addr & 0xFFFFFF) < 4)
         {
            /* The boards of the three-monitor Ridge Racer have one for their screen */
            static const UINT32 screens[3] = { 0xFFFDFFFF, 0xFFFEFFFF, 0xFFFFFFFF };
            return strcmp(m->game.name, "ridgerac3m") ? 0xFFFFFFFF : screens[MIN(namco22_link_place(&m->link), 2)];
         }
         return (addr & 0xFFFFFC) == 8 ? 0x00010001 & mask : 0;
      case 0x58:
         return (addr & 0xFFFFFF) < EEPROM_SIZE ? get_long(&m->eeprom[addr & (EEPROM_SIZE - 1)]) : 0;
      case 0x60:
         if ((addr & 0xFFFFFF) < 0x4000 || (addr & 0xFFFFFF) >= 0xC000)
            return 0;
         value = ((addr & 0xFFFFFF) - 0x4000) >> 1;
         return (UINT32)m->shared_ram[value] << 16 | m->shared_ram[value + 1];
      case 0x70:
         return (addr & 0xFFFFFF) < 0x20000 ? LIST_WORD(addr >> 2) | 0xFF000000 : 0;
      case 0x90:
         addr &= 0xFFFFFF;
         if (addr >= 0x10000 && addr < 0x18000)
            return get_long(&m->fog_ram[addr - 0x10000]);
         if (addr >= 0x20000 && addr < 0x28000)
            return get_long(&m->mixer_ram[addr - 0x20000]);
         if (addr >= 0x28000 && addr < 0x40000)
            return get_long(&m->palette_ram[addr - 0x28000]);
         if (addr >= 0x80000 && addr < 0xA0000)
            return get_long(&m->character_ram[addr - 0x80000]);
         if (addr >= 0xA0000 && addr < 0xA0010)
         {
            READ_HALVES(value, read_text_register(m, index));
            return value;
         }
         return 0;
   }
   return 0;
}

static void write_bus(namco22_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   switch (addr >> 24)
   {
      case 0x10:
      case 0x18:
         if ((addr & 0xFFFFFF) < RAM_SIZE)
            put_long(&m->ram[addr & (RAM_SIZE - 1)], data, mask);
         break;
      case 0x20:
         if ((addr & 0xFFFFFF) >= 0x10000 && (addr & 0xFFFFFF) < 0x14000)
            WRITE_HALVES(namco22_link_write_ram(&m->link, index, half, bits));
         else if ((addr & 0xFFFFFF) >= 0x20000 && (addr & 0xFFFFFF) < 0x20010)
            WRITE_HALVES(namco22_link_write(&m->link, index, half, bits));
         break;
      case 0x40:
         if ((addr & 0xFFFFFF) < 0x20)
            write_system_long(m, addr, data, mask);
         break;
      case 0x58:
         if ((addr & 0xFFFFFF) < EEPROM_SIZE)
            put_long(&m->eeprom[addr & (EEPROM_SIZE - 1)], data, mask);
         break;
      case 0x60:
         if ((addr & 0xFFFFFF) >= 0x4000 && (addr & 0xFFFFFF) < 0xC000)
            WRITE_HALVES(write_half(&m->shared_ram[index - 0x2000], half, bits));
         break;
      case 0x70:
         if ((addr & 0xFFFFFF) < 0x20000)
            write_list(m, addr, data, mask);
         break;
      case 0x90:
         addr &= 0xFFFFFF;
         if (addr >= 0x10000 && addr < 0x18000)
            put_long(&m->fog_ram[addr - 0x10000], data, mask);
         else if (addr >= 0x20000 && addr < 0x28000)
            put_long(&m->mixer_ram[addr - 0x20000], data, mask);
         else if (addr >= 0x28000 && addr < 0x40000)
            put_long(&m->palette_ram[addr - 0x28000], data, mask);
         else if (addr >= 0x80000 && addr < 0xA0000)
            put_long(&m->character_ram[addr - 0x80000], data, mask);
         else if (addr >= 0xA0000 && addr < 0xA0010)
            WRITE_HALVES(write_text_register(m, index, half, bits));
         break;
   }
}

/******************************************************************************
 The Bus of a Super System 22
******************************************************************************/

/* A bank of the fog, by the register that says which */
static UINT16 *fog_words(namco22_t *m, unsigned bank, UINT32 addr)
{
   return &m->state.cz_banks[bank * NAMCO22_CZ_WORDS + ((addr & 0x1FC) >> 1)];
}

static UINT16 read_spot(namco22_t *m, unsigned index)
{
   UINT16 value;
   if (index != 2)
      return 0;
   value = m->spot_ram[m->state.spot_address >> 1 & (SPOT_WORDS - 1)];
   m->state.spot_address = (UINT16)(m->state.spot_address + 2);
   return value;
}

static void write_spot(namco22_t *m, unsigned index, UINT32 data, UINT32 mask)
{
   if (index == 0)
      write_half(&m->state.spot_address, data, mask);
   else if (index == 1)
   {
      write_half(&m->spot_ram[m->state.spot_address >> 1 & (SPOT_WORDS - 1)], data, mask);
      m->state.spot_address = (UINT16)(m->state.spot_address + 2);
   }
   else if (index == 3)
      write_half(&m->state.spot_enable, data, mask);
}

static void write_fog_register(namco22_t *m, unsigned index, UINT32 data, UINT32 mask)
{
   UINT16 *word     = &m->state.cz_registers[index & 7];
   const UINT16 old = *word;
   unsigned bank;

   write_half(word, data, mask);
   if ((index & 7) == 4)            /* the tables go the other way around */
      for (bank = 0; bank < NAMCO22_CZ_BANKS; bank++)
         if ((old ^ *word) >> (bank * 4) & 2)
            namco22_polygons_change_fog(m->polygons, bank);
}

static void write_fog(namco22_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   unsigned bank;

   for (bank = 0; bank < NAMCO22_CZ_BANKS; bank++)
   {
      UINT16 *words;
      UINT32 old, value;

      if (m->state.cz_registers[4] >> (bank * 4) & 1)
         continue;                  /* it is not to be written */
      words    = fog_words(m, bank, addr);
      old      = (UINT32)words[0] << 16 | words[1];
      value    = (old & ~mask) | (data & mask);
      if (value == old)
         continue;
      words[0] = (UINT16)(value >> 16);
      words[1] = (UINT16)value;
      namco22_polygons_change_fog(m->polygons, bank);
   }
}

static UINT32 read_bus_super(namco22_t *m, UINT32 addr, UINT32 mask)
{
   UINT32 value;

   addr &= 0xFFFFFF;
   if (addr < 0x400000)
   {
      if (m->controls == CONTROLS_ALPINE_SURFER && addr >= 0x200000)
         addr += 0x200000 * m->state.bank;
      return read_program(m, addr);
   }
   if (addr >= 0xE00000)
      return addr < 0xE00000 + RAM_SIZE_SUPER ? get_long(&m->ram[addr - 0xE00000]) : 0;
   if (addr >= 0xC00000)
      return addr < 0xC20000 ? LIST_WORD(addr >> 2) | 0xFF000000 : 0;
   if (addr >= 0xA04000)
   {
      if (addr >= 0xA0C000)
         return 0;
      value = (addr - 0xA04000) >> 1;
      return (UINT32)m->shared_ram[value] << 16 | m->shared_ram[value + 1];
   }
   switch (addr >> 16)
   {
      case 0x40:
         if (addr < 0x400020)
         {
            READ_HALVES(value, read_key(m, index));
            return value;
         }
         break;
      case 0x41:
         if (addr < 0x414000)
         {
            READ_HALVES(value, namco22_link_read_ram(&m->link, index));
            return value;
         }
         break;
      case 0x42:
         if (addr < 0x420010)
         {
            READ_HALVES(value, namco22_link_read(&m->link, index));
            return value;
         }
         break;
      case 0x43:                    /* x, and y twice */
         if (m->controls == CONTROLS_TIME_CRISIS && addr < 0x43000C)
            return (UINT32)m->gun[addr >= 0x430004] << 16;
         break;
      case 0x44:
         return addr < 0x440004 ? 0xFFFFFFFF : 0;
      case 0x45:
         return addr == 0x450008 ? 0x00010001 & mask : 0;
      case 0x46:                    /* every other byte */
         if (addr < 0x464000)
         {
            const UINT8 *bytes = &m->eeprom[(addr & 0x3FFC) >> 1];
            return (UINT32)bytes[0] << 24 | (UINT32)bytes[1] << 8 | 0x00FF00FF;
         }
         break;
      case 0x70:
         return addr < 0x700020 ? read_system(m, addr) : 0;
      case 0x81:
         if (addr < 0x810010)
         {
            READ_HALVES(value, m->state.cz_registers[index & 7]);
            return value;
         }
         if (addr >= 0x810200 && addr < 0x810400)
         {
            const UINT16 *words = fog_words(m, m->state.cz_registers[5] & 3, addr);
            return (UINT32)words[0] << 16 | words[1];
         }
         break;
      case 0x82:
      case 0x83:
         if (addr >= 0x824000 && addr < 0x824400)
            return get_long(&m->mixer_ram[addr - 0x824000]);
         if (addr >= 0x828000)
            return get_long(&m->palette_ram[addr - 0x828000]);
         break;
      case 0x86:
         if (addr < 0x860008)
         {
            READ_HALVES(value, read_spot(m, index));
            return value;
         }
         break;
      case 0x88:
      case 0x89:
         return get_long(&m->character_ram[addr - 0x880000]);
      case 0x8A:
         if (addr < 0x8A0010)
         {
            READ_HALVES(value, read_text_register(m, index));
            return value;
         }
         break;
      case 0x90:
         return get_long(&m->vics_ram[addr - 0x900000]);
      case 0x94:                    /* the first is its status */
         return addr > 0x940000 && addr < 0x940000 + VICS_REGISTERS ? get_long(&m->vics_registers[addr - 0x940000]) : 0;
      case 0x98:
         return addr < 0x988000 ? get_long(&m->sprite_ram[addr - 0x980000]) : 0;
      case 0x9A:
         return addr < 0x9A0000 + ATTRIBUTE_SIZE ? get_long(&m->sprite_attributes[addr - 0x9A0000]) : 0;
   }
   return 0;
}

static void write_bus_super(namco22_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   addr &= 0xFFFFFF;
   if (addr >= 0xE00000)
   {
      if (addr < 0xE00000 + RAM_SIZE_SUPER)
         put_long(&m->ram[addr - 0xE00000], data, mask);
      return;
   }
   if (addr >= 0xC00000)
   {
      if (addr < 0xC20000)
         write_list(m, addr, data, mask);
      return;
   }
   switch (addr >> 16)
   {
      case 0x30:
         if (m->controls == CONTROLS_ALPINE_SURFER && addr == 0x300000)
            m->state.bank = MIN(data & 3, 2);
         break;
      case 0x41:
         if (addr < 0x414000)
            WRITE_HALVES(namco22_link_write_ram(&m->link, index, half, bits));
         break;
      case 0x42:
         if (addr < 0x420010)
            WRITE_HALVES(namco22_link_write(&m->link, index, half, bits));
         break;
      case 0x46:
         if (addr < 0x464000)
         {
            UINT8 *bytes = &m->eeprom[(addr & 0x3FFC) >> 1];
            if (mask & 0xFF000000)
               bytes[0] = (UINT8)(data >> 24);
            if (mask & 0x0000FF00)
               bytes[1] = (UINT8)(data >> 8);
         }
         break;
      case 0x70:
         if (addr < 0x700020)
            write_system_long(m, addr, data, mask);
         break;
      case 0x80:
         if (addr >= 0x800004)
            break;
         if (mask & 0x00FF0000)
            m->state.chip_select = (UINT8)(data >> 24);
         else if (mask & 0xFF000000)
            m->state.chip_select = 0;
         break;
      case 0x81:
         if (addr < 0x810010)
            WRITE_HALVES(write_fog_register(m, index, half, bits));
         else if (addr >= 0x810200 && addr < 0x810400)
            write_fog(m, addr, data, mask);
         break;
      case 0x82:
      case 0x83:
         if (addr >= 0x824000 && addr < 0x824400)
            put_long(&m->mixer_ram[addr - 0x824000], data, mask);
         else if (addr >= 0x828000)
            put_long(&m->palette_ram[addr - 0x828000], data, mask);
         break;
      case 0x86:
         if (addr < 0x860008)
            WRITE_HALVES(write_spot(m, index, half, bits));
         break;
      case 0x88:
      case 0x89:
         put_long(&m->character_ram[addr - 0x880000], data, mask);
         break;
      case 0x8A:
         if (addr < 0x8A0010)
            WRITE_HALVES(write_text_register(m, index, half, bits));
         break;
      case 0x90:
         put_long(&m->vics_ram[addr - 0x900000], data, mask);
         break;
      case 0x94:
         if (addr < 0x940000 + VICS_REGISTERS)
            put_long(&m->vics_registers[addr - 0x940000], data, mask);
         break;
      case 0x98:
         if (addr < 0x988000)
            put_long(&m->sprite_ram[addr - 0x980000], data, mask);
         break;
      case 0x9A:
         if (addr < 0x9A0000 + ATTRIBUTE_SIZE)
            put_long(&m->sprite_attributes[addr - 0x9A0000], data, mask);
         break;
      case 0xA0:
         if (addr >= 0xA04000 && addr < 0xA0C000)
            WRITE_HALVES(write_half(&m->shared_ram[index - 0x2000], half, bits));
         break;
   }
}

/******************************************************************************
 The 68020
******************************************************************************/

/* RAM is what is asked for most. NULL if it is not that, or goes past its end. */
static INLINE UINT8 *find_ram(const namco22_t *m, UINT32 addr)
{
   if (m->super)
   {
      addr = (addr & 0xFFFFFF) - 0xE00000;
      return addr <= RAM_SIZE_SUPER - 4 ? &m->ram[addr] : NULL;
   }
   addr = (addr & ~0x08000000u) - 0x10000000;
   return addr <= RAM_SIZE - 4 ? &m->ram[addr] : NULL;
}

/* See bus_t. The registers are those that do no more than to keep what is written, as the watchdog's. */
static bool is_steady(void *object, UINT32 addr, bool writes)
{
   const namco22_t *m = (const namco22_t *)object;

   if (writes)
   {
      const UINT32 reg = m->super ? (addr & 0xFFFFFF) - 0x700000 : addr - 0x40000000;
      return reg < 0x20 && reg >= 10 && reg != SYSTEM_MCU(m) && reg != SYSTEM_DSPS(m);
   }
   if (find_ram(m, addr))
      return true;
   addr = m->super ? (addr & 0xFFFFFF) - 0xA04000 : addr - 0x60004000;
   return addr < 0x8000;            /* what is shared with the MCU */
}

static UINT32 read_long(namco22_t *m, UINT32 addr, UINT32 mask)
{
   return m->super ? read_bus_super(m, addr, mask) : read_bus(m, addr, mask);
}

static void write_long(namco22_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   if (m->super)
      write_bus_super(m, addr, data, mask);
   else
      write_bus(m, addr, data, mask);
}

static UINT8 read8(void *object, UINT32 addr)
{
   namco22_t *m         = (namco22_t *)object;
   const UINT8 *ram     = find_ram(m, addr);
   const unsigned shift = 24 - 8 * (addr & 3);
   return ram ? *ram : (UINT8)(read_long(m, addr & ~3u, 0xFFu << shift) >> shift);
}

static UINT16 read16(void *object, UINT32 addr)
{
   namco22_t *m     = (namco22_t *)object;
   const UINT8 *ram = find_ram(m, addr);
   unsigned shift;

   if (ram)
      return (UINT16)(ram[0] << 8 | ram[1]);
   if ((addr & 3) == 3)
   {
      const unsigned high = read8(m, addr);
      return (UINT16)(high << 8 | read8(m, addr + 1));
   }
   shift = 16 - 8 * (addr & 3);
   return (UINT16)(read_long(m, addr & ~3u, 0xFFFFu << shift) >> shift);
}

static UINT32 read32(void *object, UINT32 addr)
{
   namco22_t *m         = (namco22_t *)object;
   const UINT8 *ram     = find_ram(m, addr);
   const unsigned shift = 8 * (addr & 3);
   UINT32 high;

   if (ram)
      return get_long(ram);
   if (!shift)
      return read_long(m, addr, 0xFFFFFFFF);
   addr &= ~3u;
   high  = read_long(m, addr, 0xFFFFFFFFu >> shift) << shift;
   return high | read_long(m, addr + 4, ~(0xFFFFFFFFu >> shift)) >> (32 - shift);
}

static void write8(void *object, UINT32 addr, UINT8 data)
{
   namco22_t *m         = (namco22_t *)object;
   UINT8 *ram           = find_ram(m, addr);
   const unsigned shift = 24 - 8 * (addr & 3);

   if (ram)
      *ram = data;
   else
      write_long(m, addr & ~3u, (UINT32)data << shift, 0xFFu << shift);
}

static void write16(void *object, UINT32 addr, UINT16 data)
{
   namco22_t *m = (namco22_t *)object;
   UINT8 *ram   = find_ram(m, addr);

   if (ram)
   {
      ram[0] = (UINT8)(data >> 8);
      ram[1] = (UINT8)data;
   }
   else if ((addr & 3) == 3)
   {
      write8(m, addr, (UINT8)(data >> 8));
      write8(m, addr + 1, (UINT8)data);
   }
   else
   {
      const unsigned shift = 16 - 8 * (addr & 3);
      write_long(m, addr & ~3u, (UINT32)data << shift, 0xFFFFu << shift);
   }
}

static void write32(void *object, UINT32 addr, UINT32 data)
{
   namco22_t *m         = (namco22_t *)object;
   UINT8 *ram           = find_ram(m, addr);
   const unsigned shift = 8 * (addr & 3);

   if (ram)
      put_long(ram, data, 0xFFFFFFFF);
   else if (!shift)
      write_long(m, addr, data, 0xFFFFFFFF);
   else
   {
      addr &= ~3u;
      write_long(m, addr, data >> shift, 0xFFFFFFFFu >> shift);
      write_long(m, addr + 4, data << (32 - shift), ~(0xFFFFFFFFu >> shift));
   }
}

static void run_main(namco22_t *m)
{
   int cycles = take_cycles(&m->state.main_credit, MAIN_CYCLES, MAIN_PART);

   while (cycles > 0)
   {
      int used;
      m->main_runs = true;
      used         = M68KRun(cycles);
      m->main_runs = false;
      M68KSetIRQ(m->state.irq_level);
      cycles -= MAX(used, 1);
   }
   m->state.main_credit += cycles * MAIN_PART;
}

/******************************************************************************
 The MCU and the Sound
******************************************************************************/

static void make_sound(namco22_t *m, unsigned frames)
{
   INT16 *out;
   unsigned i;

   frames = MIN(frames, NAMCO22_SOUND_FRAMES - m->sound_count);
   out    = &m->sound[m->sound_count * C352_OUTPUTS];
   c352_render(&m->c352, out, frames);
   m->sound_count        += frames;
   m->state.sound_frames += frames;
   for (i = 0; i < C352_OUTPUTS; i++)
   {
      const INT32 gain = (INT32)m->gains[i];
      unsigned k;
      if (gain != 0x10000)
         for (k = 0; k < frames; k++)
            out[k * C352_OUTPUTS + i] = (INT16)((out[k * C352_OUTPUTS + i] * gain + 0x8000) >> 16);
   }
}

/* The samples up to now */
static void update_sound(namco22_t *m)
{
   const UINT64 now = m37710_time(&m->mcu) / SAMPLE_CYCLES;
   if (now > m->state.sound_frames)
      make_sound(m, (unsigned)(now - m->state.sound_frames));
}

/* The MB87078 of a Super System 22: steps of half a decibel */
static const UINT16 half_decibels[64] =
{
   1744, 1847, 1957, 2072, 2195, 2325, 2463, 2609,
   2764, 2927, 3101, 3285, 3479, 3685, 3904, 4135,
   4380, 4640, 4915, 5206, 5514, 5841, 6187, 6554,
   6942, 7353, 7789, 8250, 8739, 9257, 9806, 10387,
   11002, 11654, 12345, 13076, 13851, 14672, 15541, 16462,
   17437, 18471, 19565, 20724, 21952, 23253, 24631, 26090,
   27636, 29274, 31008, 32846, 34792, 36854, 39037, 41350,
   43801, 46396, 49145, 52057, 55142, 58409, 61870, 65535,
};

static void update_gains(namco22_t *m)
{
   int i;
   for (i = 0; i < 4; i++)
   {
      const unsigned volume = m->state.volumes[i];
      UINT32 *gain          = &m->gains[3 - i];

      if (!(volume & 0x40))
         *gain = 0;
      else if (volume & 0x100)
         *gain = 1646;                /* -32 dB */
      else if ((volume & 0x80) || (volume & 0x3F) == 0x3F)
         *gain = 0x10000;
      else
         *gain = half_decibels[volume & 0x3F];
   }
}

static void write_volume(namco22_t *m, unsigned reg, UINT8 data)
{
   namco22_state_t *s = &m->state;

   if (reg & 1)
   {
      s->volume_control = data & 0x1F;
      return;
   }
   update_sound(m);
   s->volumes[s->volume_control & 3] = (UINT16)((s->volume_control << 4 & 0x1C0) | (data & 0x3F));
   update_gains(m);
}

static UINT16 mcu_read16(void *object, UINT32 addr)
{
   namco22_t *m = (namco22_t *)object;

   addr &= 0xFFFFFE;
   if (addr >= 0x4000 && addr < 0xC000)
      return m->shared_ram[(addr - 0x4000) >> 1];
   if (addr >= 0x2000 && addr < 0x3000)
   {
      update_sound(m);
      return c352_read(&m->c352, (addr - 0x2000) >> 1);
   }
   if (addr >= 0x200000 && addr < 0x200000 + MCU_ROM_SIZE)
      addr -= 0x200000;
   else if (!m->super || addr < 0xC000 || addr > 0xFFFF)
      return 0;
   return (UINT16)(m->mcu_rom[addr] | m->mcu_rom[addr + 1] << 8);
}

static void mcu_write(namco22_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   addr &= 0xFFFFFE;
   if (addr >= 0x4000 && addr < 0xC000)
      write_half(&m->shared_ram[(addr - 0x4000) >> 1], data, mask);
   else if (addr >= 0x2000 && addr < 0x3000)
   {
      update_sound(m);
      c352_write(&m->c352, (addr - 0x2000) >> 1, (UINT16)data, (UINT16)mask);
   }
   else if (m->super && (addr & 0xFFFFFC) == 0x308000 && (mask & 0xFF))
      write_volume(m, (addr - 0x308000) >> 1, (UINT8)data);
}

static UINT8 mcu_read8(void *object, UINT32 addr)
{
   return (UINT8)(mcu_read16(object, addr) >> (addr & 1 ? 8 : 0));
}

static void mcu_write16(void *object, UINT32 addr, UINT16 data)
{
   mcu_write((namco22_t *)object, addr, data, 0xFFFF);
}

static void mcu_write8(void *object, UINT32 addr, UINT8 data)
{
   const unsigned shift = addr & 1 ? 8 : 0;
   mcu_write((namco22_t *)object, addr, (UINT32)data << shift, 0xFFu << shift);
}

/* The C74 is told by port 4 that it is the one for the sound. That of a Super System 22 has the controls:
 * bit 3 of port 4 is the half of the buttons that port 5 has, and bits 5 and 6 are when that has
 * something for lamps and motors. */
static UINT8 mcu_read_port(void *object, unsigned port)
{
   const namco22_t *m = (const namco22_t *)object;

   if (!m->super)
      return port == 4 ? 0x10 : 0xFF;
   if (port == 4)
      return m->state.mcu_control;
   if (port == 5)
      return (UINT8)(m->state.mcu_control & 8 ? m->buttons : m->buttons >> 8);
   return port == 6 ? 0 : 0xFF;
}

/* The steps of the skis are let loose or held, which takes half a second */
static void move_motor(namco22_t *m)
{
   namco22_state_t *s = &m->state;
   const bool loose   = (s->mcu_outputs & 6) == 6;

   if (!(s->mcu_outputs & 4) || s->motor != (loose ? 2 : 1))
      return;
   s->motor        = 0;
   s->motor_next   = loose ? 1 : 2;
   s->motor_frames = 30;
}

/*
 * The motor of the wheel gets a byte each frame, in which bit 1 is on for a turn to the right, and bits 2 to 7 are how
 * weak it is, with the lowest bit at the top. It means nothing as long as the relay is off: it starts with 0, which is
 * as strong as can be, and Rave Racer leaves the last one there at the end of a race.
 */
static void turn_wheel(namco22_t *m, UINT8 command, bool on)
{
   int force = 0;
   int i;

   if (on)
   {
      for (i = 0; i < 6; i++)
         force = force << 1 | (~command >> (2 + i) & 1);
      if (!(command & 2))
         force = -force;
   }
   if (force == m->force)
      return;
   m->force = force;
   if (m->inputs)
      inputs_effect(m->inputs, &m->inputs->steering, DRIVE_EFFECT_CONSTANT_FORCE, (float)force / 63.0f);
}

static void mcu_send(void *object, unsigned uart, UINT8 data)
{
   namco22_t *m = (namco22_t *)object;
   if (!uart && m->controls == CONTROLS_DIRT_DASH)
      turn_wheel(m, data, m->state.wheel_relay != 0);
}

static void mcu_write_port(void *object, unsigned port, UINT8 data)
{
   namco22_t *m       = (namco22_t *)object;
   namco22_state_t *s = &m->state;
   unsigned risen;

   if (!m->super)
      return;
   if (port == 5)
      s->mcu_outputs = data;
   if (port != 4)
      return;
   risen          = data & ~(unsigned)s->mcu_control;
   s->mcu_control = data;
   if ((risen & 0x20) && (m->controls == CONTROLS_ALPINE || m->controls == CONTROLS_ALPINE_SURFER))
      move_motor(m);
   if ((risen & 0x20) && m->controls == CONTROLS_DIRT_DASH)
   {
      s->wheel_relay = s->mcu_outputs >> 1 & 1;
      if (!s->wheel_relay)
         turn_wheel(m, 0, false);
   }
   if (!m->outputs)
      return;
   if (risen & 0x20)
      m->outputs->values[OUTPUT_RAW_LAMPS] = s->mcu_outputs;
   if (m->start_lamp >= 0 && (risen & (m->start_lamp < 8 ? 0x20 : 0x40)))
      m->outputs->values[OUTPUT_LAMP_START] = s->mcu_outputs >> (m->start_lamp & 7) & 1;
}

static UINT16 mcu_read_analog(void *object, unsigned channel)
{
   const namco22_t *m = (const namco22_t *)object;
   return m->super && channel < 4 ? m->analog[channel] : 0;
}

static void run_mcu(namco22_t *m)
{
   const int cycles = take_cycles(&m->state.mcu_credit, MCU_CYCLES, MCU_PART);
   if (cycles > 0)
      m->state.mcu_credit -= (m37710_run(&m->mcu, cycles) - cycles) * MCU_PART;
}

void namco22_audio_rate(unsigned frame_rate, unsigned *rate, unsigned *part)
{
   if (frame_rate == NAMCO22_FRAME_RATE)
   {
      *rate = 256000;
      *part = 3;
   }
   else
   {
      /* 2849 / 2 samples a frame */
      *rate = (unsigned)((UINT64)frame_rate * 2849 / 2000);
      *part = 1000;
   }
}

/* The front of the C352, to which the speakers in the back are added where a cabinet has them. Others have speakers of
 * their own at those outputs, which are in the middle. */
static void run_sound(namco22_t *m, INT16 *audio, unsigned audio_frames)
{
   const int volume     = MAX(0, MIN(200, config_get_int(m->config, "SoundVolume", 0)));
   const unsigned left  = config_get_bool(m->config, "FlipStereo", false) ? 1 : 0;
   const bool rear      = m->game.audio == GAME_AUDIO_QUAD_1_FLR_2_RLR;
   const INT64 factor   = AUDIO_FACTOR(volume, rear ? 400 : 200);
   const INT16 *samples = m->sound;
   unsigned i;

   update_sound(m);
   if (m->sound_count < audio_frames)
      make_sound(m, audio_frames - m->sound_count);
   audio_frames = MIN(audio_frames, m->sound_count);
   if (!config_get_bool(m->config, "EmulateSound", false))
      memset(audio, 0, audio_frames * 2 * sizeof(*audio));
   else
      for (i = 0; i < audio_frames; i++, samples += C352_OUTPUTS)
      {
         const INT32 own = samples[2] * m->own_speaker[0] + samples[3] * m->own_speaker[1];
         INT32 sums[2];             /* in halves */
         unsigned k;
         sums[0] = 2 * (samples[0] + (rear ? samples[2] : 0)) + own;
         sums[1] = 2 * (samples[1] + (rear ? samples[3] : 0)) + own;
         for (k = 0; k < 2; k++)
         {
            const INT64 sample = AUDIO_PRODUCT(sums[k] * factor);
            audio[i * 2 + (k ^ left)] = (INT16)MAX(-32768, MIN(32767, sample));
         }
      }

   /* Of what is left the newest, if there is more than can be kept */
   i               = m->sound_count - audio_frames;
   m->sound_count  = MIN(i, NAMCO22_SOUND_LEFT);
   memmove(m->sound, &m->sound[(audio_frames + i - m->sound_count) * C352_OUTPUTS],
         m->sound_count * C352_OUTPUTS * sizeof(*m->sound));
}

/******************************************************************************
 Controls
******************************************************************************/

/* A button in the place of @bit, 0 for one that is pressed */
#define BUTTON(input, bit) ((input).value ? 1u << (bit) : 0)

/* An axis, of which 80 is the middle, with other ends */
static UINT16 scale_axis(int value, int low, int middle, int high)
{
   return (UINT16)(value <= 0x80 ? low + value * (middle - low) / 0x80 : middle + (value - 0x80) * (high - middle) / 0x7F);
}

static UINT16 scale_pedal(int value, int most)
{
   return (UINT16)(value * most / 0xFF);
}

static void read_driving(namco22_t *m, unsigned *pressed)
{
   const inputs_t *in         = m->inputs;
   const struct driving *wheel = wheels;

   while (*wheel->name && !is_game(m, wheel->name))
      wheel++;
   *pressed |= BUTTON(in->gear_shift_down, 0) | BUTTON(in->gear_shift_up, 1) | 1u << 8;
   m->analog[0] = (UINT16)(wheel->left + in->steering.value * (wheel->right - wheel->left) / 0xFF + wheel->add_wheel);
   m->analog[1] = (UINT16)(scale_pedal(in->accelerator.value, wheel->gas) + wheel->add_gas);
   m->analog[2] = (UINT16)(scale_pedal(in->brake.value, wheel->brake) + wheel->add_brake);
}

/* The gun sees nothing at the edges, which is where it is when it does not point at the display */
static void aim_gun(namco22_t *m)
{
   const inputs_t *in = m->inputs;
   const int x        = MAX(150, MIN(651, in->gun_x[0].value));
   const int y        = MAX(80, MIN(465, in->gun_y[0].value));

   m->gun[0] = 0;
   m->gun[1] = 0;
   if (x == 150 || x == 651 || y == 80 || y == 465)
      return;
   m->gun[0] = (UINT16)(68 + (x - 150) * 626 / (651 - 150));
   m->gun[1] = (UINT16)(43 + (y - 80) * 241 / (465 - 80));
}

static void read_controls(namco22_t *m)
{
   const inputs_t *in = m->inputs;
   unsigned pressed   = 0;
   int x, y, x2, y2, gas, brake, wheel;

   if (!in)
      return;
   x     = in->analog_joy_x.value;
   y     = in->analog_joy_y.value;
   x2    = in->analog_joy2_x.value;
   y2    = in->analog_joy2_y.value;
   wheel = in->steering.value;
   gas   = in->accelerator.value;
   brake = in->brake.value;

   if (in->test[0].value && !m->state.test_pressed)
      m->state.test = !m->state.test;
   m->state.test_pressed = in->test[0].value != 0;

   memset(m->analog, 0, sizeof(m->analog));
   if (m->super)
      pressed = BUTTON(in->coin[0], 0) | BUTTON(in->service[0], 2) | (m->state.test ? 8u : 0);
   else
      pressed = BUTTON(in->view_change, 6) | BUTTON(in->coin[1], 9) | BUTTON(in->service[0], 11) | BUTTON(in->coin[0], 12)
         | (m->state.test ? 1u << 10 : 0);

   switch (m->controls)
   {
      case CONTROLS_DRIVING:
         read_driving(m, &pressed);
         break;
      case CONTROLS_CYBER_COMMANDO:
         pressed     |= BUTTON(in->analog_joy_trigger1, 0) | BUTTON(in->analog_joy_trigger2, 1);
         m->analog[0] = (UINT16)((0x47 + scale_pedal(y2, 0x70)) * 0x10);
         m->analog[1] = (UINT16)((0x47 + scale_pedal(y, 0x70)) * 0x10);
         m->analog[2] = (UINT16)((0x47 + scale_pedal(x2, 0x70)) * 0x10);
         m->analog[3] = (UINT16)((0x47 + scale_pedal(x, 0x70)) * 0x10);
         break;
      case CONTROLS_AQUA_JET:       /* all of it goes the other way */
         pressed     |= BUTTON(in->start[0], 4);
         m->analog[0] = scale_axis(wheel, 0x3F8, 0x1FC, 0);
         m->analog[1] = (UINT16)(0x1FC - scale_pedal(gas, 0x1FC - 0xE0));
         m->analog[2] = scale_axis(y, 0x3F8, 0x1FC, 0);
         break;
      case CONTROLS_AIR_COMBAT:     /* the last is a throttle that goes back to its middle */
         pressed     |= BUTTON(in->analog_joy_trigger2, 4) | BUTTON(in->analog_joy_trigger1, 5) | BUTTON(in->start[0], 6);
         m->analog[0] = scale_axis(x, 0x100, 0x200, 0x300);
         m->analog[1] = scale_axis(y, 0x100, 0x200, 0x300);
         m->analog[2] = scale_axis(y2, 0x100, 0x200, 0x300);
         break;
      case CONTROLS_ALPINE:
      case CONTROLS_ALPINE_SURFER:
         pressed     |= (in->start[0].value || in->ski_select2.value ? 1u << 4 : 0) | BUTTON(in->ski_select1, 5) | BUTTON(in->ski_select3, 6)
            | (~(unsigned)m->state.motor & 3) << 7;
         m->analog[0] = scale_axis(m->controls == CONTROLS_ALPINE ? 0xFF - in->ski_x.value : in->ski_x.value, 0x080, 0x200, 0x380);
         m->analog[1] = scale_axis(in->ski_y.value, 0x080, 0x200, 0x380);
         break;
      case CONTROLS_ARMADILLO:      /* how far the stick is pushed is how fast the ball goes */
         pressed      |= BUTTON(in->start[0], 8);
         m->turning[0] = MAX(-127, MIN(127, x - 0x80));
         m->turning[1] = MAX(-127, MIN(127, 0x80 - y));
         break;
      case CONTROLS_CYBER_CYCLES:
         pressed     |= in->start[0].value || in->view_change.value ? 1u << 4 : 0;
         m->analog[0] = scale_axis(wheel, 0x004, 0x200, 0x3FC);
         m->analog[1] = scale_pedal(gas, 0x300);
         m->analog[2] = scale_pedal(brake, 0x100);
         break;
      case CONTROLS_DIRT_DASH:
         pressed     |= BUTTON(in->view_change, 4) | BUTTON(in->gear_shift_up, 5) | BUTTON(in->gear_shift_down, 6) | 1u << 9;
         m->analog[0] = scale_axis(wheel, 0x001, 0x200, 0x3FF);
         m->analog[1] = scale_pedal(gas, 0x140);
         m->analog[2] = scale_pedal(brake, 0x100);
         break;
      case CONTROLS_PROP_CYCLE:     /* pedals go backwards with the brake */
         pressed      |= BUTTON(in->start[0], 8);
         m->analog[0]  = scale_axis(0xFF - x, 0x0BF, 0x1FF, 0x33F);
         m->analog[1]  = scale_axis(y, 0x0BF, 0x1FF, 0x33F);
         m->turning[0] = (gas - brake) * 127 / 255;
         break;
      case CONTROLS_TIME_CRISIS:
         pressed     |= BUTTON(in->gun_trigger[0], 4) | BUTTON(in->gun_pedal, 5);
         aim_gun(m);
         break;
      case CONTROLS_TOKYO_WARS:
         pressed     |= (in->start[0].value || in->view_change.value ? 1u << 4 : 0) | BUTTON(in->analog_joy_trigger1, 5)
            | BUTTON(in->analog_joy_trigger2, 6);
         m->analog[0] = scale_axis(wheel, 0x100, 0x200, 0x300);
         m->analog[2] = scale_pedal(gas, 0x100);
         m->analog[3] = scale_pedal(brake, 0x100);
         break;
   }
   m->buttons = (UINT16)~pressed;
}

/*
 * The MCU sends the I/O board as many bytes from 40 on as 2A says, the first of which is for the motor of the wheel. Bit
 * 3 at 20 is its relay, which takes a moment to close: Rave Racer has it on a frame before its first byte is there. That
 * only has a motor if its test mode says so, under CHECK.
 */
static void run_wheel(namco22_t *m)
{
   const UINT16 *ram = m->shared_ram;
   const bool sent   = m->state.system[SYSTEM_MCU(m)] && (ram[0x2A / 2] & 0xF);
   const UINT8 relay = (UINT8)(ram[0x20 / 2] >> 3 & 1);

   turn_wheel(m, (UINT8)ram[0x40 / 2], sent && relay && m->state.wheel_relay);
   m->state.wheel_relay = relay;
}

/* The I/O board of a System 22 has a C74 too, whose program is not run. It tells about the controls and
 * counts coins. */
static void run_io_board(namco22_t *m)
{
   namco22_state_t *s     = &m->state;
   UINT16 *ram            = m->shared_ram;
   const UINT8 coins      = (UINT8)((m->buttons >> 12 & 1) | (m->buttons >> 8 & 2));
   const unsigned dropped = s->coins & ~(unsigned)coins;

   if (m->wheel_motor)
      run_wheel(m);
   if (!s->system[SYSTEM_MCU(m)])
      return;
   ram[0x30 / 2] = m->buttons;
   memcpy(&ram[0x32 / 2], m->analog, (m->controls == CONTROLS_CYBER_COMMANDO ? 4 : 3) * sizeof(*ram));
   s->credits[0] = (UINT16)(s->credits[0] + (dropped & 1));
   s->credits[1] = (UINT16)(s->credits[1] + (dropped >> 1 & 1));
   s->coins      = coins;
   ram[0x3A / 2] = (UINT16)(s->credits[0] << 8 | s->credits[1]);
   if (m->outputs && m->controls != CONTROLS_CYBER_COMMANDO)
      m->outputs->values[OUTPUT_RAW_LAMPS] = (UINT8)ram[0x20 / 2];
}

/******************************************************************************
 Things that Turn
******************************************************************************/

/* A line is 814 of these, a microsecond 25.6. The sensors are looked at every 20 milliseconds. */
#define OPTICAL_LINE   8140
#define OPTICAL_US     256
#define OPTICAL_UPDATE (20000 * OPTICAL_US)

/* One that turns already has its next pulse no later than it would */
static void set_turning(namco22_optical_t *o, INT32 period, unsigned timer, bool up)
{
   o->left   = period && o->period ? MIN(period, o->left) : period;
   o->period = period;
   o->timer  = (UINT8)timer;
   o->up     = up;
}

/* The pedal gives a pulse every 750 + 100000 / speed microseconds. The sensors of the ball are at 45 degrees
 * to it, and give 20 + 1250 * speed a second, where 1 is the fastest. */
static void read_optical(namco22_t *m)
{
   namco22_optical_t *o = m->state.optical;
   const int x          = m->turning[0];
   const int y          = m->turning[1];
   int i;

   if (m->controls == CONTROLS_PROP_CYCLE)
   {
      set_turning(&o[0], x ? 750 * OPTICAL_US + 100000 * OPTICAL_US / abs(x) : 0, 3, x < 0);
      return;
   }
   for (i = 0; i < 2; i++)
   {
      const int speed  = i ? x - y : y + x;
      /* in 65536ths: 46341 is one half times the root of 2 */
      const INT32 part = (INT32)((INT64)abs(speed) * 46341 / 127);
      const INT64 rate = 20 * 65536 + 1250 * (INT64)part;     /* pulses in 65536 seconds */

      if (part * 1250 > 65536)
         set_turning(&o[i], (INT32)((INT64)1000000 * OPTICAL_US * 65536 / rate), i ? 2 : 3, i ? speed <= 0 : speed >= 0);
      else
         set_turning(&o[i], 0, i ? 2 : 3, false);
   }
}

static void run_optical(namco22_t *m)
{
   namco22_state_t *s = &m->state;
   int i;

   s->optical_left -= OPTICAL_LINE;
   if (s->optical_left <= 0)
   {
      s->optical_left += OPTICAL_UPDATE;
      read_optical(m);
   }
   for (i = 0; i < 2; i++)
   {
      namco22_optical_t *o = &s->optical[i];
      if (!o->period)
         continue;
      for (o->left -= OPTICAL_LINE; o->left <= 0; o->left += o->period)
      {
         m37710_set_line(&m->mcu, o->timer == 2 ? M37710_TA2OUT : M37710_TA3OUT, o->up != 0);
         m37710_set_line(&m->mcu, o->timer == 2 ? M37710_TA2IN : M37710_TA3IN, true);
      }
   }
}

/******************************************************************************
 The Picture
******************************************************************************/

/* The C374 has its sprites copied: up to four blocks, of which bits 28 to 31 say that there is one, bit 24
 * that it is for the attributes, and the lower half its size */
static void copy_sprites(namco22_t *m)
{
   unsigned at;

   for (at = 0x40; at < VICS_REGISTERS; at += 0x10)
   {
      const UINT32 control = get_long(&m->vics_registers[at]);
      const UINT32 from    = get_long(&m->vics_registers[at + 8]) & 0xFFFE;
      const UINT32 to      = get_long(&m->vics_registers[at + 12]) & 0xFFFE;
      const bool other     = (control & 0x1000000) != 0;
      const UINT32 room    = other ? ATTRIBUTE_SIZE : 0x8000;
      UINT32 size          = control & 0xFFFE;

      if (!(control & 0xF0000000) || to >= room)
         continue;
      size = MIN(size, VICS_SIZE - from);
      size = MIN(size, room - to);
      memcpy(&(other ? m->sprite_attributes : m->sprite_ram)[to], &m->vics_ram[from], size);
      m->vics_registers[at] &= 0x0F;
   }
}

#define BAND_LINES 32

/* No line of it has to do with another: several threads can draw bands of them */
static void draw_band(void *data, int band, int thread)
{
   namco22_t *m     = (namco22_t *)data;
   const int top    = band * BAND_LINES;
   const int bottom = top + BAND_LINES;

   namco22_video_begin_lines(&m->video, top, bottom);
   namco22_polygons_draw_lines(m->polygons, thread, top, bottom);
   namco22_video_end_lines(&m->video, m->picture, m->pitch, top, bottom);
}

/* At the start of the vertical blanking. The display list is drawn again and again until the master has begun a
 * new frame after the PDP was started. */
static void draw_frame(namco22_t *m)
{
   namco22_state_t *s = &m->state;
   const UINT64 start = timing_ticks();
   const bool skip    = !m->picture && (m->skips || !m->render);
   const bool spots   = m->super && (s->spot_enable & 1) && (s->chip_select & 0xC0);
   unsigned layers    = NAMCO22_LAYER_POLYGONS;

   if (s->frame > s->pdp_frame && s->refreshed)
      s->pdp_ran = 0;
   s->refreshed = 0;
   namco22_video_scroll(&m->video, NAMCO22_HEIGHT, s->frame);
   if (m->picture)
      namco22_video_begin(&m->video, s->frame, m->super, spots);
   else if (!skip)
      namco22_video_prepare(&m->video, s->frame, m->super, spots);
   if (m->super)
   {
      layers = m->mixer_ram[0x1F];
      if (layers & NAMCO22_LAYER_SPRITES)
         namco22_polygons_add_sprites(m->polygons);
   }
   if ((layers & NAMCO22_LAYER_POLYGONS) && s->pdp_ran && s->slave_on)
      namco22_polygons_run_list(m->polygons);
   namco22_polygons_draw(m->polygons, skip);
   if (m->picture)
      board_bands_run(&m->bands, draw_band, m, NAMCO22_HEIGHT / BAND_LINES);
   else if (!skip)
      namco22_render_frame(m);
   if (m->super)
      copy_sprites(m);
   m->timings.render = timing_ticks() - start;
}

void namco22_set_picture(namco22_t *m, void *pixels, size_t pitch)
{
   m->picture = (UINT32 *)pixels;
   m->pitch   = pitch;
}

void namco22_use_gpu(namco22_t *m)
{
   m->uses_gpu = true;
}

void namco22_attach_renderers(namco22_t *m, void *render, super_aa_t *super_aa)
{
   m->render   = render;
   m->super_aa = super_aa;
   if (render)
   {
      m->scene.polygons = m->polygons;
      m->scene.video    = &m->video;
      m->scene.super    = m->super;
      namco22_render_attach(render, &m->scene);
   }
}

void namco22_render_frame(namco22_t *m)
{
   if (!m->render)
      return;
   namco22_render_draw(m->render);
   super_aa_draw(m->super_aa);
   video_end_frame();
}

/******************************************************************************
 A Frame
******************************************************************************/

static void begin_line(namco22_t *m)
{
   namco22_state_t *s = &m->state;

   if (!s->line)
      s->frame++;
   if (namco22_link_run(&m->link, (s->irq_enabled >> IRQ_SCI & 1) != 0))
      request_irq(m, IRQ_SCI);
   if (s->line == NAMCO22_HEIGHT)
   {
      draw_frame(m);
      if (!m->super)
         run_io_board(m);
      request_irq(m, IRQ_VBLANK(m));
      if (s->dsp_irqs && s->master_on)
         tms32025_interrupt(&m->master, TMS32025_INT0);
   }
   if ((INT32)s->line == s->position_line)
      request_irq(m, IRQ_POSITION(m));
   if (!m->super)
      return;
   if (s->line == NAMCO22_HEIGHT)
      m37710_set_line(&m->mcu, M37710_INT0, true);
   else if (s->line == NAMCO22_HEIGHT / 2)
      m37710_set_line(&m->mcu, M37710_INT2, true);
   if (m->controls == CONTROLS_PROP_CYCLE || m->controls == CONTROLS_ARMADILLO)
      run_optical(m);
}

/* From one blanking to the next, whose beginning draws the frame */
void namco22_run_frame(namco22_t *m, bool skip, INT16 *audio, unsigned audio_frames)
{
   namco22_state_t *s = &m->state;
   const UINT64 start = timing_ticks();
   unsigned i, k;

   m->skips = skip;
   tms32025_use_jit(&m->master, tms32025_get_jit_enabled());
   tms32025_use_jit(&m->slave, tms32025_get_jit_enabled());
   if (s->motor_frames > 0 && !--s->motor_frames)
      s->motor = s->motor_next;
   read_controls(m);
   M68KSetContext(&m->main);
   for (i = 0; i < LINES; i++)
   {
      s->line = (NAMCO22_HEIGHT + i) % LINES;
      if (i)
         begin_line(m);
      for (k = 0; k < SLICES; k++)
      {
         run_main(m);
         run_dsps(m);
         run_mcu(m);
      }
   }
   s->line        = NAMCO22_HEIGHT;
   m->timings.ppc = timing_ticks() - start;
   begin_line(m);
   namco22_link_exchange(&m->link);
   M68KGetContext(&m->main);
   run_sound(m, audio, audio_frames);
   m->timings.frame = timing_ticks() - start;
}

/******************************************************************************
 States
******************************************************************************/

/* The memories that change, which are the first */
static size_t state_size(const namco22_t *m)
{
   return (size_t)(m->eeprom + EEPROM_SIZE - m->memory);
}

void namco22_save_state(namco22_t *m, blockfile_t *file)
{
   const UINT32 left = m->sound_count;

   blockfile_new_block(file, "Namco System 22", "");
   blockfile_write(file, m->memory, state_size(m));
   blockfile_write(file, &m->state, sizeof(m->state));
   blockfile_write(file, &left, sizeof(left));
   blockfile_write(file, m->sound, NAMCO22_SOUND_LEFT * C352_OUTPUTS * sizeof(*m->sound));
   M68KSetContext(&m->main);
   M68KSaveState(file, "Namco System 22 68020");
   tms32025_save_state(&m->master, file, "Namco System 22 Master DSP");
   tms32025_save_state(&m->slave, file, "Namco System 22 Slave DSP");
   m37710_save_state(&m->mcu, file, "Namco System 22 MCU");
   c352_save_state(&m->c352, file, "Namco System 22 C352");
   namco22_link_save_state(&m->link, file);
   namco22_video_save_state(&m->video, file);
   namco22_polygons_save_state(m->polygons, file);
}

void namco22_load_state(namco22_t *m, blockfile_t *file)
{
   UINT32 left = 0;

   if (!blockfile_find_block(file, "Namco System 22"))
   {
      ErrorLog("Unable to load the state of a Namco System 22.");
      return;
   }
   blockfile_read(file, m->memory, state_size(m));
   blockfile_read(file, &m->state, sizeof(m->state));
   blockfile_read(file, &left, sizeof(left));
   blockfile_read(file, m->sound, NAMCO22_SOUND_LEFT * C352_OUTPUTS * sizeof(*m->sound));
   m->sound_count        = MIN(left, NAMCO22_SOUND_LEFT);
   m->state.direct_count = MIN(m->state.direct_count, NAMCO22_DIRECT_WORDS);
   m->state.bank         = MIN(m->state.bank, 2);
   m->state.line        %= LINES;
   M68KSetContext(&m->main);
   M68KLoadState(file, "Namco System 22 68020");
   M68KGetContext(&m->main);
   tms32025_load_state(&m->master, file, "Namco System 22 Master DSP");
   tms32025_load_state(&m->slave, file, "Namco System 22 Slave DSP");
   m37710_load_state(&m->mcu, file, "Namco System 22 MCU");
   c352_load_state(&m->c352, file, "Namco System 22 C352");
   namco22_link_load_state(&m->link, file);
   namco22_video_load_state(&m->video, file);
   namco22_polygons_load_state(m->polygons, file);
   update_gains(m);
}

void namco22_save_nvram(namco22_t *m, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 22 EEPROM", "");
   blockfile_write(file, m->eeprom, EEPROM_SIZE);
}

void namco22_load_nvram(namco22_t *m, blockfile_t *file)
{
   if (blockfile_find_block(file, "Namco System 22 EEPROM"))
      blockfile_read(file, m->eeprom, EEPROM_SIZE);
}

void namco22_clear_nvram(namco22_t *m)
{
   memcpy(m->eeprom, m->default_eeprom, EEPROM_SIZE);
}

/******************************************************************************
 Reset
******************************************************************************/

/* The RAM stays, and so does the switch for the test mode */
void namco22_reset(namco22_t *m)
{
   namco22_state_t *s = &m->state;
   int i;

   memset(s->system, 0, sizeof(s->system));
   memset(s->optical, 0, sizeof(s->optical));
   s->irq_requests   = 0;
   s->irq_enabled    = 0;
   s->irq_levels     = 0;
   s->irq_level      = 0;
   s->main_credit    = 0;
   s->dsp_credit[0]  = 0;
   s->dsp_credit[1]  = 0;
   s->mcu_credit     = 0;
   s->serial_left    = SERIAL_CLOCKS;
   s->master_on      = 0;
   s->slave_on       = 0;
   s->dsp_irqs       = 0;
   s->bio            = 0;
   s->upload         = UPLOAD_COMMAND;
   s->pdp_waits      = 0;
   s->pdp_table      = 0;
   s->volume_control = 0;
   s->mcu_control    = 0;
   s->mcu_outputs    = 0;
   s->wheel_relay    = 0;
   s->motor          = 2;
   s->motor_next     = 2;
   s->motor_frames   = 0;
   s->optical_left   = OPTICAL_UPDATE;
   s->bank           = 0;
   s->chip_select    = 0;
   s->spot_enable    = 0;
   s->spot_address   = 0;
   for (i = 0; i < 4; i++)
      s->volumes[i]  = 0x7F;        /* all of it */
   s->position_line  = -1;
   update_gains(m);
   m->force          = 0;
   if (m->inputs)
      inputs_effect(m->inputs, &m->inputs->steering, DRIVE_EFFECT_STOP, 0.0f);

   namco22_link_connect(&m->link, m->game.name, m->game.parent,
         config_get_bool(m->config, "Network", false) ? config_get_unsigned(m->config, "NetworkCabinets", 1) : 1);
   namco22_link_reset(&m->link);
   namco22_video_reset(&m->video);
   m37710_reset(&m->mcu);
   m37710_hold_reset(&m->mcu, true);
   c352_reset(&m->c352);
   s->sound_frames   = m37710_time(&m->mcu) / SAMPLE_CYCLES;
   m->sound_count    = 0;

   M68KSetContext(&m->main);
   M68KSetIRQ(0);
   M68KReset();
   M68KGetContext(&m->main);
}

/******************************************************************************
 ROMs
******************************************************************************/

static void *take(UINT8 **memory, size_t size)
{
   void *taken = *memory;
   if (*memory)
      *memory += (size + 15) & ~(size_t)15;
   return taken;
}

/* Twice: without memory it only adds up what is needed */
static size_t divide_memory(namco22_t *m, UINT8 *memory, size_t program_size)
{
   static UINT8 origin[16];
   UINT8 *at = memory ? memory : origin;
   UINT8 *start = at;

   m->ram               = (UINT8 *)take(&at, RAM_SIZE_SUPER);
   m->polygon_ram       = (UINT32 *)take(&at, NAMCO22_POLYGON_WORDS * sizeof(UINT32));
   m->point_ram         = (UINT32 *)take(&at, NAMCO22_POINT_RAM * sizeof(UINT32));
   m->shared_ram        = (UINT16 *)take(&at, 0x8000);
   m->master_ram        = (UINT16 *)take(&at, 0x10000);
   m->slave_ram         = (UINT16 *)take(&at, 0x4000);
   m->palette_ram       = (UINT8 *)take(&at, PALETTE_SIZE);
   m->character_ram     = (UINT8 *)take(&at, CHARACTER_SIZE);
   m->mixer_ram         = (UINT8 *)take(&at, 0x8000);
   m->fog_ram           = (UINT8 *)take(&at, 0x8000);
   if (m->super)
   {
      m->sprite_ram        = m->fog_ram;
      m->sprite_attributes = (UINT8 *)take(&at, ATTRIBUTE_SIZE);
      m->vics_ram          = (UINT8 *)take(&at, VICS_SIZE);
      m->vics_registers    = (UINT8 *)take(&at, VICS_REGISTERS);
      m->spot_ram          = (UINT16 *)take(&at, SPOT_WORDS * sizeof(UINT16));
   }
   m->eeprom            = (UINT8 *)take(&at, EEPROM_SIZE);
   m->default_eeprom    = (UINT8 *)take(&at, EEPROM_SIZE);
   m->program           = (UINT16 *)take(&at, program_size);
   m->mcu_rom           = (UINT8 *)take(&at, MCU_ROM_SIZE);
   m->texels            = (UINT8 *)take(&at, TEXEL_SIZE);
   m->tiles             = (UINT16 *)take(&at, TILES * sizeof(UINT16));
   m->tile_attributes   = (UINT8 *)take(&at, TILES / 2);
   m->point_rom         = (INT32 *)take(&at, POINT_SIZE);
   m->sample_rom        = (UINT8 *)take(&at, SAMPLE_SIZE);
   if (m->super)
      m->sprite_texels  = (UINT8 *)take(&at, TEXEL_SIZE);
   m->gamma             = (UINT8 *)take(&at, 0x300);
   m->dsp_program       = (UINT16 *)take(&at, DSP_ROM_WORDS * sizeof(UINT16));
   m->mcu_program       = (UINT8 *)take(&at, M37710_ROM_SIZE);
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

static bool load_roms(namco22_t *m, rom_set_t *roms, bool remapped, size_t program_size)
{
   const size_t sprites = rom_set_region_size(roms, "sprite");
   size_t i;

   if (     !rom_set_load_region(roms, "maincpu", m->program, program_size, 1, true)
         || !rom_set_load_region(roms, "mcu", m->mcu_rom, MCU_ROM_SIZE, 1, true)
         || !rom_set_load_region(roms, "textile", m->texels, TEXEL_SIZE, 1, true)
         || !rom_set_load_region(roms, "texture_tiles", m->tiles, TILES * sizeof(UINT16), 2, true)
         || !rom_set_load_region(roms, "texture_attributes", m->tile_attributes, TILES / 2, 1, true)
         || !rom_set_load_region(roms, "pointrom", m->point_rom, POINT_SIZE, 1, true)
         || !rom_set_load_region(roms, "c352", m->sample_rom, SAMPLE_SIZE, 1, true)
         || !rom_set_load_region(roms, "c352_swapped", m->sample_rom, SAMPLE_SIZE, 1, false)
         || !rom_set_load_region(roms, "gamma_proms", m->gamma, 0x300, 1, !m->super)
         || !rom_set_load_region(roms, "eeprom", m->default_eeprom, EEPROM_SIZE, 1, false)
         || !rom_set_load_region(roms, "c71", m->dsp_program, DSP_ROM_WORDS * sizeof(UINT16), 1, false)
         || !rom_set_load_region(roms, "c74", m->mcu_program, M37710_ROM_SIZE, 1, false))
      return false;
   if (m->super)
   {
      if (!rom_set_load_region(roms, "sprite", m->sprite_texels, TEXEL_SIZE, 1, true))
         return false;
      if (sprites < TEXEL_SIZE)     /* transparent */
         memset(m->sprite_texels + sprites, 0xFF, TEXEL_SIZE - sprites);
   }
   if (!rom_set_region_size(roms, "eeprom"))
      memset(m->default_eeprom, 0xFF, EEPROM_SIZE);

   m->has_dsps = rom_set_region_size(roms, "c71") != 0;
   m->has_mcu  = m->super || rom_set_region_size(roms, "c74") != 0;
   if (!m->has_dsps)
      ErrorLog("There is no 3D without c71.bin, the program of the DSPs.");
   if (!m->has_mcu)
      ErrorLog("There is no sound without c74.bin, the program of the sound MCU.");

   order_words(m->program, program_size / 2);
   order_words(m->dsp_program, DSP_ROM_WORDS);
   for (i = 0; i < POINT_SIZE / 4; i++)
      m->point_rom[i] = SIGNED24(get_long((const UINT8 *)&m->point_rom[i]));
   if (remapped)
      for (i = 0; i < TILES; i++)
         if (!(m->tile_attributes[i >> 1] >> (i & 1 ? 0 : 4) & 1))
            m->tiles[i] = (UINT16)((m->tiles[i] & 0x3FFF) | 0x8000);
   return true;
}

/******************************************************************************
 Setup
******************************************************************************/

bool namco22_is_for(const game_t *game)
{
   return !strcmp(game->stepping, "S22") || !strcmp(game->stepping, "SS22");
}

static void init_chips(namco22_t *m)
{
   int i;

   m->bus.object           = m;
   m->bus.read8            = read8;
   m->bus.read16           = read16;
   m->bus.read32           = read32;
   m->bus.write8           = write8;
   m->bus.write16          = write16;
   m->bus.write32          = write32;
   m->bus.steady           = is_steady;
   m->bus.rom              = (const UINT8 *)m->program;
   /* But for the part of it that is a bank */
   m->bus.rom_size         = MIN(m->program_mask + 1, m->controls == CONTROLS_ALPINE_SURFER ? 0x200000 : 0x400000);
   M68KInit(&m->bus, acknowledge_irq);
   M68KSetCPUType(m->super ? M68K_CPU_TYPE_68EC020 : M68K_CPU_TYPE_68020);
   M68KGetContext(&m->main);

   m->master_bus.object        = m;
   m->master_bus.read_program  = no_read;
   m->master_bus.write_program = no_write;
   m->master_bus.read_data     = master_read_data;
   m->master_bus.write_data    = master_write_data;
   m->master_bus.read_io       = master_read_io;
   m->master_bus.write_io      = master_write_io;
   m->master_bus.bio           = master_bio;
   m->master_bus.steady        = master_steady;
   m->master_bus.receive       = master_receive;
   for (i = 1; i < 8; i++)
      m->master_bus.data[i]    = &m->master_ram[i << TMS32025_PAGE_SHIFT];
   for (i = 4; i < 8; i++)
      m->master_bus.program[i] = &m->master_ram[i << TMS32025_PAGE_SHIFT];

   m->slave_bus.object         = m;
   m->slave_bus.read_program   = no_read;
   m->slave_bus.write_program  = no_write;
   m->slave_bus.read_data      = slave_read_data;
   m->slave_bus.write_data     = slave_write_data;
   m->slave_bus.read_io        = slave_read_io;
   m->slave_bus.write_io       = no_write;
   m->slave_bus.bio            = slave_bio;
   m->slave_bus.steady         = slave_steady;
   m->slave_bus.transmit       = slave_transmit;
   for (i = 8; i < 10; i++)
      m->slave_bus.program[i]  = &m->slave_ram[(i - 8) << TMS32025_PAGE_SHIFT];
   tms32025_init(&m->master, &m->master_bus, m->dsp_program);
   tms32025_init(&m->slave, &m->slave_bus, m->dsp_program);

   m->mcu_bus.object           = m;
   m->mcu_bus.read8            = mcu_read8;
   m->mcu_bus.read16           = mcu_read16;
   m->mcu_bus.write8           = mcu_write8;
   m->mcu_bus.write16          = mcu_write16;
   m->mcu_ports.object         = m;
   m->mcu_ports.read           = mcu_read_port;
   m->mcu_ports.write          = mcu_write_port;
   m->mcu_ports.read_analog    = mcu_read_analog;
   m->mcu_ports.send           = mcu_send;
   m37710_init(&m->mcu, m->super ? M37710_M37710S4 : M37710_M37702M2, &m->mcu_bus, &m->mcu_ports, m->mcu_program);
   c352_init(&m->c352, m->sample_rom, SAMPLE_SIZE);
}

static bool init_video(namco22_t *m)
{
   namco22_video_memory_t video;
   namco22_polygons_memory_t polygons;

   memset(&video, 0, sizeof(video));
   video.characters  = m->character_ram;
   video.palette     = m->palette_ram;
   video.mixer       = m->mixer_ram;
   video.attributes  = m->state.text_registers;
   video.gamma       = m->gamma;
   video.spots       = m->spot_ram;
   if (!namco22_video_init(&m->video, &video))
      return false;

   memset(&polygons, 0, sizeof(polygons));
   polygons.polygon_ram       = m->polygon_ram;
   polygons.point_rom         = m->point_rom;
   polygons.point_rom_words   = POINT_SIZE / 4;
   polygons.point_ram         = m->point_ram;
   polygons.point_ram_start   = point_ram_start(m);
   polygons.texels            = m->texels;
   polygons.tiles             = m->tiles;
   polygons.tile_attributes   = m->tile_attributes;
   polygons.mixer             = m->mixer_ram;
   polygons.fog               = m->fog_ram;
   polygons.super             = m->super;
   polygons.cz_attributes     = m->state.cz_registers;
   polygons.cz_banks          = m->state.cz_banks;
   polygons.sprite_texels     = m->sprite_texels;
   polygons.sprite_ram        = m->sprite_ram;
   polygons.sprite_attributes = m->sprite_attributes;
   m->polygons = namco22_polygons_create(&polygons, &m->video);
   if (!m->polygons)
      return false;
   namco22_polygons_skip_commands(m->polygons, is_game(m, "alpinr2b"));
   return true;
}

bool namco22_load(namco22_t *m, const game_t *game, rom_set_t *roms)
{
   const struct board *board = NULL;
   size_t program_size, i;

   m->game  = *game;
   m->super = !strcmp(game->stepping, "SS22");
   for (i = 0; i < ARRAY_SIZE(boards); i++)
      if (is_game(m, boards[i].name))
         board = &boards[i];
   if (!board)
   {
      ErrorLog("Namco System 22: '%s' is not a game that is known.", game->name);
      return false;
   }
   m->controls     = board->controls;
   m->key_offset   = board->key_offset;
   m->key_number   = board->key_number;
   m->start_lamp   = board->start_lamp;
   m->wheel_motor  = is_game(m, "raverace") || is_game(m, "acedrive") || is_game(m, "victlap");

   program_size    = !m->super ? 0x200000 : rom_set_region_size(roms, "maincpu") > 0x400000 ? 0x800000 : 0x400000;
   m->program_mask = (UINT32)program_size - 1;
   m->memory       = (UINT8 *)calloc(1, divide_memory(m, NULL, program_size));
   if (!m->memory)
   {
      ErrorLog("There is not enough memory for the Namco System 22.");
      return false;
   }
   divide_memory(m, m->memory, program_size);
   if (!load_roms(m, roms, board->remapped, program_size))
      return false;
   init_chips(m);
   if (!init_video(m))
   {
      ErrorLog("There is not enough memory for the Namco System 22.");
      return false;
   }
   for (i = 0; i < NAMCO22_POLYGON_WORDS; i++)
      m->polygon_ram[i] = 0xCCCCCCCC;
   for (i = 0; i < ARRAY_SIZE(own_speakers); i++)
      if (is_game(m, own_speakers[i].name))
         memcpy(m->own_speaker, own_speakers[i].levels, sizeof(m->own_speaker));
   m->state.random  = 0x9D14ABD7;
   m->buttons       = 0xFFFF;
   namco22_clear_nvram(m);

   InfoLog("Title:          %s", m->game.title);
   InfoLog("ROM Set:        %s", m->game.name);
   InfoLog("Developer:      %s", m->game.manufacturer);
   InfoLog("Year:           %u", m->game.year);
   InfoLog("Hardware:       Namco %sSystem 22", m->super ? "Super " : "");
   return true;
}

namco22_t *namco22_create(const config_t *config)
{
   namco22_t *m = (namco22_t *)calloc(1, sizeof(*m));
   if (!m)
      return NULL;
   m->config = config;
   if (config_get_bool(config, "MultiThreaded", false))
      board_bands_start(&m->bands, -1);
   return m;
}

void namco22_free(namco22_t *m)
{
   if (!m)
      return;
   net_ring_disconnect();
   board_bands_stop(&m->bands);
   tms32025_free(&m->master);
   tms32025_free(&m->slave);
   namco22_polygons_free(m->polygons);
   namco22_video_free(&m->video);
   free(m->memory);
   free(m);
}
