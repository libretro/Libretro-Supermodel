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
 * Namco23.c
 *
 * See Namco23.h. What the main CPU has at which address, of 28 bits:
 *
 *   00000000  RAM                                  06820000  the C361's registers
 *   0100001C  the C435 reads a list                06A08000  mixer (C404) and gamma
 *   02000000  C417: the C435's word port, RAM      06A10000  palette
 *   04400000  RAM shared with the sub CPU          08000000  data ROM: two parts, each twice
 *   04C3FF00  reset of that, and its interrupt     0C000000  C412, 0C400000 C421: their memories
 *   06000000  RAM with a battery                   0C800000  C435: settings, 0CC00000 polygons
 *   06200000  C422 link, 06400000 its registers    0D000000  switches, interrupts, polygons
 *   06800000  text (C361)                          0E800000  serial port, 0FC00000 program ROM
 *
 * A Super System 23 Evolution 2 has 29 bits, and all but the RAM is 10000000 higher. A System 22.5 has the same
 * chips at other addresses, no C412 and C421, and fog and sprites as a Super System 22 has:
 *
 *   06080000  fog                                  06400000  text, 06420000 its registers
 *   06108000  mixer, 06110000 palette              0C000000  RAM with a battery
 *   06300000  the mixer's part of the sprites      0F000000  serial port, 0F200000 C422, 0F300000 its registers
 */

#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <retro_miscellaneous.h>

#include "Model3/DriveBoard/DriveBoard.h"
#include "Namco23.h"
#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "OSD/Video.h"

#define LINES          525
/* A line has 814 pixels, of which there are 25.6 million a second */
#define LINE_PIXELS    814
#define PIXEL_CLOCK    25600              /* in thousands, as those of the CPUs */
#define SUB_CLOCK      16934
#define SUB_CLOCK_REST 4                  /* tenths of these */
#define SAMPLE_STATES  192                /* of the sub CPU, for each sample of the C352 */
#define SERIAL_BIT     147                /* states of the sub CPU for a bit of JVS */

#define RAM_SIZE       0x1000000
#define DATA_SIZE      0x2000000
#define POINT_SIZE     0x2000000
#define SAMPLE_SIZE    0x1000000
#define SPRITE_SIZE    0x1000000
#define SUB_ROM_SIZE   0x80000
#define NVRAM_SIZE     0x10000
#define TEXT_SIZE      0x20000
#define PALETTE_SIZE   0x30000
#define C412_STENCIL   0x200000           /* words, of what the C412 has */
#define C412_FOG       0x220000
#define C412_WORDS     0x220200
#define C421_WORDS     0x88000
#define TILE_BYTES     0x400000           /* of the ROM with their numbers, */
#define TILE_TURNS     0x200000           /* and with how they are turned */

enum
{
   CAUSE_VBLANK  = 0x001,
   CAUSE_LINE    = 0x002,
   CAUSE_SUB     = 0x004,
   CAUSE_C435    = 0x008,
   CAUSE_LINK    = 0x010,
   CAUSE_SERIAL  = 0x020,
   CAUSE_LIST    = 0x040,                 /* of an Evolution 2: a list has been read, */
   CAUSE_FLUSHED = 0x080,                 /* or its end was in it */
   FLAG_LINE     = 0x100                  /* no interrupt: the C361 had one */
};

enum
{
   CONTROLS_GUN = 0,
   CONTROLS_STICKS,                       /* Panic Park */
   CONTROLS_BIKE,                         /* Downhill Bikers */
   CONTROLS_HORSE,                        /* the Final Furlongs */
   CONTROLS_RAFT,                         /* Rapid River */
   CONTROLS_GUNMEN,                       /* Gunmen Wars */
   CONTROLS_RACE_ON,
   CONTROLS_MOTOCROSS,                    /* Motocross Go! */
   CONTROLS_500GP,
   CONTROLS_FISHING                       /* Angler King */
};

/* Bit 6 of the DIP switches off is for the camera board, and without it the games that have one can do. Race On! can't,
 * and has bit 4 for a test of the motor of its wheel, which is off if the ROM of the board for that is there. Those with
 * controls that turn a cabinet take their middle from where they are when they first look, 11 seconds after a reset. */
static const struct board
{
   const char *name;
   int controls;
   enum namco23_board io;
   const char *io_region, *io_file;
   UINT16 dips;
   bool rests;
} boards[] =
{
   { "timecrs2", CONTROLS_GUN,     NAMCO23_BOARD_TSSIO, "tssio",  "tssioprog.ic3",  0xFF, false },
   { "timecrs2v2b", CONTROLS_GUN,  NAMCO23_BOARD_TSSIO, "tssio",  "tssioprog.ic3",  0xFF, false },
   { "crszone",  CONTROLS_GUN,     NAMCO23_BOARD_TSSIO, "csz1",   "csz1prg0a.8f",   0xFF, false },
   { "panicprk", CONTROLS_STICKS,  NAMCO23_BOARD_ASCA,  "asca3a", "asca-3a.ic14",   0xFF, false },
   { "downhill", CONTROLS_BIKE,    NAMCO23_BOARD_ASCA3, "asca3",  "asc3_io-c.ic14", 0xFF, false },
   { "finfurl",  CONTROLS_HORSE,   NAMCO23_BOARD_ASCA,  "asca1",  "asc1_io-a.ic13", 0xFF, true },
   { "finfurl2", CONTROLS_HORSE,   NAMCO23_BOARD_ASCA,  "asca3a", "asca-3a.ic14",   0xBF, true },
   { "rapidrvr", CONTROLS_RAFT,    NAMCO23_BOARD_ASCA,  "asca1",  "asc1_io-a.ic13", 0xFF, false },
   { "gunwars",  CONTROLS_GUNMEN,  NAMCO23_BOARD_ASCA,  "asca5",  "asc5_io-a.ic14", 0xBF, true },
   { "raceon",   CONTROLS_RACE_ON, NAMCO23_BOARD_ASCA,  "asca5",  "asc5_io-a.ic14", 0xEF, false },
   { "motoxgo",  CONTROLS_MOTOCROSS, NAMCO23_BOARD_ASCA, "asca3a", "asca-3a.ic14",  0xFF, false },
   { "500gp",    CONTROLS_500GP,   NAMCO23_BOARD_FCA1,  NULL,     NULL,             0xFF, false },
   { "aking",    CONTROLS_FISHING, NAMCO23_BOARD_FCA1,  NULL,     NULL,             0xFF, false }
};

static UINT64 timing_ticks(void)
{
   return (UINT64)cpu_features_get_perf_counter();
}

/* Bits of @data where @mask has them */
#define COMBINE(word, data, mask) ((word) = (UINT16)(((word) & ~(mask)) | ((data) & (mask))))

/******************************************************************************
 Interrupts
******************************************************************************/

static void update_irqs(namco23_t *m)
{
   const UINT32 causes = m->state.causes;

   if (m->evolution2)
   {
      r4650_set_irq(&m->main, 0, (causes & CAUSE_SERIAL) != 0);
      r4650_set_irq(&m->main, 1, (causes & (CAUSE_SUB | CAUSE_LINK)) != 0);
      r4650_set_irq(&m->main, 2, (causes & CAUSE_VBLANK) != 0);
      r4650_set_irq(&m->main, 3, (causes & (CAUSE_LINE | CAUSE_FLUSHED)) != 0);
      r4650_set_irq(&m->main, 4, (causes & CAUSE_LIST) != 0);
      return;
   }
   r4650_set_irq(&m->main, 0, (causes & CAUSE_VBLANK) != 0);
   r4650_set_irq(&m->main, 1, (causes & (CAUSE_LINE | CAUSE_SUB)) != 0);
   r4650_set_irq(&m->main, 2, (causes & CAUSE_C435) != 0);
   r4650_set_irq(&m->main, 3, (causes & CAUSE_LINK) != 0);
   r4650_set_irq(&m->main, 5, (causes & CAUSE_SERIAL) != 0);
}

static void set_cause(namco23_t *m, UINT32 cause, bool on)
{
   const UINT32 before = m->state.causes;

   m->state.causes = on ? before | cause : before & ~cause;
   if (m->state.causes != before)
      update_irqs(m);
}

/* An Evolution 2 tells the causes and forgets them */
static bool take_cause(namco23_t *m, UINT32 cause)
{
   const bool there = (m->state.causes & cause) != 0;
   set_cause(m, cause, false);
   return there;
}

static void geometry_interrupt(void *object, bool on)
{
   namco23_t *m = (namco23_t *)object;

   if (m->evolution2)
      return;
   m->state.list_waits = on;
   set_cause(m, CAUSE_C435, on);
}

static void geometry_flushed(void *object, bool on)
{
   namco23_t *m = (namco23_t *)object;

   if (m->evolution2)
      set_cause(m, CAUSE_FLUSHED, on);
}

/******************************************************************************
 The Chips of the Main CPU
******************************************************************************/

static UINT16 read16(void *object, UINT32 addr);

/* A list for the C435. When there is a command for an interrupt in it, it waits until that is acknowledged: the
 * CPU can have something else done first. */
static void read_list(namco23_t *m)
{
   namco23_state_t *s = &m->state;

   s->list_waits = false;
   while (s->list_position < s->list_end && !s->list_waits)
   {
      const UINT32 addr  = s->list_position & m->main.mask & ~1u;
      const UINT32 *page = m->main.read_page[addr >> 16];
      const UINT16 word  = page ? (UINT16)(page[(addr & 0xFFFF) >> 2] >> (addr & 2 ? 0 : 16)) : read16(m, addr);

      s->list_position += 2;
      namco23_geometry_write(m->geometry, word);
   }
   if (s->list_position >= s->list_end)
      s->list_end = 0;
}

static void start_list(namco23_t *m, UINT32 addr, UINT32 size)
{
   namco23_state_t *s = &m->state;

   while (s->list_end)                    /* one that waits has to be done with */
      read_list(m);
   s->list_position = addr;
   s->list_end      = addr + size;
   read_list(m);
}

static UINT16 *c412_word(namco23_t *m)
{
   return m->state.c412_address < C412_WORDS ? &m->c412_ram[m->state.c412_address] : NULL;
}

static UINT16 *c421_word(namco23_t *m)
{
   const UINT32 at = m->state.c421_address & 0xFFFFF;
   return at < C421_WORDS ? &m->c421_ram[at] : NULL;
}

static UINT16 read_c417(namco23_t *m, UINT32 reg)
{
   namco23_state_t *s = &m->state;
   const bool there   = s->point_address < POINT_SIZE / 4;

   switch (reg)
   {
      case 0x0:
         return (UINT16)((m->evolution2 ? 0 : 0x008E) | (s->c417_test ? 0x8000 : 0));
      case 0x2:
         return s->c417_address;
      case 0x6:
         s->c417_test = false;
         break;
      case 0x8:
         return m->c417_ram[s->c417_address];
      case 0xA:
         return (UINT16)(there ? m->point_rom[s->point_address] >> 16 : 0xFFFF);
      case 0xC:
         return (UINT16)(there ? m->point_rom[s->point_address++] : 0xFFFF);
   }
   return 0;
}

static void write_c417(namco23_t *m, UINT32 reg, UINT16 data, UINT16 mask)
{
   namco23_state_t *s = &m->state;

   switch (reg)
   {
      case 0x0:
         namco23_geometry_write(m->geometry, data);
         break;
      case 0x2:
         COMBINE(s->c417_address, data, mask);
         break;
      case 0x4:
         s->point_address = s->point_address << 16 | data;
         break;
      case 0x6:
         s->point_address = 0;
         s->c417_test     = true;
         break;
      case 0x8:
         COMBINE(m->c417_ram[s->c417_address], data, mask);
         break;
      case 0xE:                           /* the C435's interrupt is acknowledged */
         if (!(data & 1))
            break;
         set_cause(m, CAUSE_C435, false);
         if (s->list_end)
            read_list(m);
         break;
   }
}

static UINT16 read_c361(namco23_t *m, UINT32 reg)
{
   const UINT32 line = m->state.line;
   UINT16 flag;

   switch (reg)
   {
      case 0xA:                           /* lines since the blanking began */
         set_cause(m, CAUSE_LINE | FLAG_LINE, false);
         return (UINT16)((line + LINES - NAMCO23_HEIGHT) % LINES);
      case 0xC:
         flag = (m->state.causes & FLAG_LINE) || line >= NAMCO23_HEIGHT;
         set_cause(m, CAUSE_LINE | FLAG_LINE, false);
         return flag;
   }
   return 0;
}

static void write_c361(namco23_t *m, UINT32 reg, UINT16 data)
{
   switch (reg)
   {
      case 0x0:
         m->state.scroll_x   = data;
         break;
      case 0x2:
         m->state.scroll_y   = data;
         break;
      case 0x8:
         m->state.line_from  = data & 0x1FF;
         m->state.line_armed = true;
         break;
   }
}

/*
 * The DIP switches, which are off, but for number 2 where it says that there is no camera board. Bits 10 and 13
 * are the interrupts of the C361 and the link, 14 that of something else at the link's: they are 0 where there
 * is one, but for the first.
 */
static UINT16 read_switches(const namco23_t *m)
{
   const UINT32 causes = m->state.causes;

   return (UINT16)(m->dips | (causes & CAUSE_LINE ? 0x400 : 0) | (causes & CAUSE_LINK ? 0 : 0x2000) | 0x4000);
}

static UINT16 read_c412(namco23_t *m, UINT32 reg)
{
   const UINT16 *word;

   switch (reg)
   {
      case 0x00: return m->state.c412_control;   /* the games only clear the screen if it says that it runs */
      case 0x06: return 0x0002;
      case 0x10: return (UINT16)m->state.c412_address;
      case 0x12: return (UINT16)(m->state.c412_address >> 16);
      case 0x14:
         word = c412_word(m);
         return word ? *word : 0xFFFF;
      case 0x18:
         m->state.c412_status ^= 1;
         return m->state.c412_status;
   }
   return 0;
}

static void write_c412(namco23_t *m, UINT32 reg, UINT16 data, UINT16 mask)
{
   UINT16 *word;

   switch (reg)
   {
      case 0x00:                          /* 4: which table the fog has */
         COMBINE(m->state.c412_control, data, mask);
         break;
      case 0x04:                          /* 1: there is fog */
         COMBINE(m->state.c412_flags, data, mask);
         break;
      case 0x10:
         m->state.c412_address = (m->state.c412_address & ~(UINT32)mask) | (data & mask);
         break;
      case 0x12:
         m->state.c412_address = (m->state.c412_address & ~((UINT32)mask << 16)) | (UINT32)(data & mask) << 16;
         break;
      case 0x14:
         word = c412_word(m);
         if (word)
            COMBINE(*word, data, mask);
         m->state.c412_address++;
         break;
   }
}

static UINT16 read_c421(namco23_t *m, UINT32 reg)
{
   const UINT16 *word;

   switch (reg)
   {
      case 0:
         word = c421_word(m);
         return word ? *word : 0xFFFF;
      case 4: return (UINT16)(m->state.c421_address >> 16);
      case 6: return (UINT16)m->state.c421_address;
   }
   return 0;
}

static void write_c421(namco23_t *m, UINT32 reg, UINT16 data, UINT16 mask)
{
   UINT16 *word;

   switch (reg)
   {
      case 0:
         word = c421_word(m);
         if (word)
            COMBINE(*word, data, mask);
         m->state.c421_address += 2;
         break;
      case 4:
         m->state.c421_address = (m->state.c421_address & ~((UINT32)mask << 16)) | (UINT32)(data & mask) << 16;
         break;
      case 6:
         m->state.c421_address = (m->state.c421_address & ~(UINT32)mask) | (data & mask);
         break;
   }
}

static void run_sub_from(namco23_t *m, bool on)
{
   if (on)
      h83002_reset(&m->sub);
   m->state.sub_runs = on;
}

/******************************************************************************
 The Main CPU's Addresses
******************************************************************************/

/* Where a System 23 has what a System 22.5 has at this address, or somewhere that there is nothing */
static UINT32 move_address(UINT32 addr)
{
   static const struct { UINT32 start, size, to; } ranges[] =
   {
      { 0x06108000, 0x800,  0x06A08000 },
      { 0x06420000, 0x10,   0x06820000 },
      { 0x0F000000, 0x4,    0x0E800000 },
      { 0x0F200000, 0x4000, 0x06200000 },
      { 0x0F300000, 0x10,   0x06400000 }
   };
   unsigned i;

   for (i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++)
      if (addr - ranges[i].start < ranges[i].size)
         return ranges[i].to + (addr - ranges[i].start);
   if (addr < 0x06000000 || (addr >> 24) == 0x0D || addr >= 0x0FC00000)
      return addr;
   return 0x40000000;
}

/* The fog and the mixer's part of the sprites. False for what is somewhere else. */
static bool read_gorgon(namco23_t *m, UINT32 addr, UINT16 *data)
{
   if (addr - 0x06080000 < 0x10)
      *data = m->state.cz_registers[(addr & 0xF) >> 1];
   else if (addr - 0x06080200 < 0x200)
      *data = m->state.cz_banks[(m->state.cz_registers[5] & 3) * 0x100 + ((addr & 0x1FF) >> 1)];
   else
      return false;
   return true;
}

static bool write_gorgon(namco23_t *m, UINT32 addr, UINT16 data, UINT16 mask)
{
   namco23_state_t *s = &m->state;
   int bank;

   if (addr - 0x06080000 < 0x10)
      COMBINE(s->cz_registers[(addr & 0xF) >> 1], data, mask);
   else if (addr - 0x06080200 < 0x200)
   {
      for (bank = 0; bank < 4; bank++)    /* all that are not protected */
         if (!(s->cz_registers[4] >> (bank * 4) & 1))
            COMBINE(s->cz_banks[bank * 0x100 + (int)((addr & 0x1FF) >> 1)], data, mask);
   }
   else if (addr == 0x06300000)
      s->sprite_attribute = data >> 1;
   else if (addr == 0x06300002)
      s->sprite_attributes[s->sprite_attribute++ % (NAMCO23_MAX_SPRITES * 4)] = data;
   else
      return false;
   return true;
}

static UINT16 read16(void *object, UINT32 addr)
{
   namco23_t *m = (namco23_t *)object;
   UINT16 data;

   if (m->evolution2)
   {
      if (addr == 0x1F000000)             /* a serial port: it is empty */
         return 0x0002;
      if (addr < 0x10000000 || addr == 0x1F000002)
         return 0;
      addr -= 0x10000000;
   }
   else if (m->gorgon)
   {
      if (read_gorgon(m, addr, &data))
         return data;
      addr = move_address(addr);
   }

   switch (addr >> 20)
   {
      case 0x020:
         if (addr < 0x02000010)
            return read_c417(m, addr & 0xF);
         break;
      case 0x062:
         if (addr < 0x06204000)
            return namco22_link_read_ram(&m->link, (addr & 0x3FFF) >> 1);
         break;
      case 0x064:
         if (addr < 0x06400010)
            return namco22_link_read(&m->link, (addr & 0xF) >> 1);
         break;
      case 0x068:
         if (addr - 0x06820000 < 0x10)
            return read_c361(m, addr & 0xF);
         break;
      case 0x06A:
         if (addr - 0x06A08000 < 0x800)
            return m->state.mixer[(addr & 0x7FF) >> 1];
         break;
      case 0x0C0:
         if (addr < 0x0C000020)
            return read_c412(m, addr & 0x1F);
         break;
      case 0x0C4:
         if (addr < 0x0C400008)
            return read_c421(m, addr & 7);
         break;
      case 0x0D0:
         if (addr == 0x0D000002)
            return read_switches(m);
         if (addr == 0x0D000004 || addr == 0x0D000006)   /* of pads for its makers, which are not there */
            return 1;
         break;
      case 0x0E8:
         if (m->wheel.rom)
         {
            if (addr != 0x0E800000 && addr != 0x0E800002)
               break;
            data = namco23_wheel_read(&m->wheel, addr >> 1 & 1);
            set_cause(m, CAUSE_SERIAL, namco23_wheel_irq(&m->wheel));
            return data;
         }
         if (addr == 0x0E800000)          /* nothing comes in, all that goes out is gone */
         {
            set_cause(m, CAUSE_SERIAL, false);
            return 3;
         }
         break;
   }
   if (m->controls == CONTROLS_RACE_ON && addr >= NAMCO23_CAMERA_START && addr < NAMCO23_CAMERA_END)
      return namco23_camera_read(&m->camera, addr);
   return 0;
}

static void write_masked(namco23_t *m, UINT32 addr, UINT16 data, UINT16 mask)
{
   if (m->evolution2)
   {
      if (addr < 0x10000000)
         return;
      addr -= 0x10000000;
   }
   else if (m->gorgon)
   {
      if (write_gorgon(m, addr, data, mask))
         return;
      addr = move_address(addr);
   }

   switch (addr >> 20)
   {
      case 0x020:
         if (addr < 0x02000010)
            write_c417(m, addr & 0xF, data, mask);
         return;
      case 0x04C:
         if (addr == 0x04C3FF04)
            set_cause(m, CAUSE_SUB, false);
         else if (addr == 0x04C3FF0A)
            run_sub_from(m, data != 0);
         return;
      case 0x062:
         if (addr < 0x06204000)
            namco22_link_write_ram(&m->link, (addr & 0x3FFF) >> 1, data, mask);
         return;
      case 0x064:
         if (addr < 0x06400010)
            namco22_link_write(&m->link, (addr & 0xF) >> 1, data, mask);
         return;
      case 0x068:
         if (addr - 0x06820000 < 0x10)
            write_c361(m, addr & 0xF, data);
         return;
      case 0x06A:
         if (addr - 0x06A08000 < 0x800)
            COMBINE(m->state.mixer[(addr & 0x7FF) >> 1], data, mask);
         return;
      case 0x0C0:
         if (addr < 0x0C000020)
            write_c412(m, addr & 0x1F, data, mask);
         return;
      case 0x0C4:
         if (addr < 0x0C400008)
            write_c421(m, addr & 7, data, mask);
         return;
      case 0x0C8:
         if (addr == 0x0C800010)
            namco23_geometry_restart(m->geometry);
         else if (addr == 0x0C800016)
            namco23_geometry_write_setting(m->geometry, data);
         return;
      case 0x0CC:
         if (addr == 0x0CC00000)
            namco23_geometry_write_direct(m->geometry, data);
         else if (addr == 0x0CC00002)
            namco23_geometry_open_direct(m->geometry, data);
         return;
      case 0x0D0:
         if (addr == 0x0D000008)
            set_cause(m, CAUSE_LINK, false);
         else if (addr == 0x0D00000A && m->state.blanking)
         {
            m->state.blanking = false;
            set_cause(m, CAUSE_VBLANK, false);
         }
         else if (addr == 0x0D00000C)
            namco23_geometry_write_control(m->geometry, data);
         return;
      case 0x0E8:
         if (m->wheel.rom)
         {
            if (addr != 0x0E800000 && addr != 0x0E800002)
               return;
            namco23_wheel_write(&m->wheel, addr >> 1 & 1, (UINT8)data);
            set_cause(m, CAUSE_SERIAL, namco23_wheel_irq(&m->wheel));
         }
         else if (addr == 0x0E800002)
            set_cause(m, CAUSE_SERIAL, true);
         return;
   }
   if (m->controls == CONTROLS_RACE_ON && addr >= NAMCO23_CAMERA_START && addr < NAMCO23_CAMERA_END)
      namco23_camera_write(&m->camera, addr, data, mask);
}

static UINT8 read8(void *object, UINT32 addr)
{
   const UINT16 word = read16(object, addr & ~1u);
   return (UINT8)(addr & 1 ? word : word >> 8);
}

static void write8(void *object, UINT32 addr, UINT8 data)
{
   if (addr & 1)
      write_masked((namco23_t *)object, addr & ~1u, data, 0x00FF);
   else
      write_masked((namco23_t *)object, addr, (UINT16)(data << 8), 0xFF00);
}

static void write16(void *object, UINT32 addr, UINT16 data)
{
   write_masked((namco23_t *)object, addr, data, 0xFFFF);
}

static UINT32 read32(void *object, UINT32 addr)
{
   namco23_t *m = (namco23_t *)object;
   UINT32 high;

   if (m->evolution2)
      switch (addr)
      {
         case 0x100000A8:
            high = take_cause(m, CAUSE_SUB) ? 1 : 0;
            return high | (take_cause(m, CAUSE_LINK) ? 2 : 0);
         case 0x100000B0:
            high = take_cause(m, CAUSE_FLUSHED) ? 1 : 0;
            return high | (take_cause(m, CAUSE_LINE) ? 2 : 0);
         case 0x100000B4:
            return take_cause(m, CAUSE_LIST) ? 2 : 0;
         case 0x1040001C:
            return m->state.causes & CAUSE_LIST ? 1 : 0;
      }
   else if (addr == 0x01000028)           /* the C435 has nothing to read */
      return m->state.list_end ? 0 : 1;
   high = read16(m, addr);
   return high << 16 | read16(m, addr + 2);
}

static void write32(void *object, UINT32 addr, UINT32 data)
{
   namco23_t *m       = (namco23_t *)object;
   namco23_state_t *s = &m->state;

   if (m->evolution2)
      switch (addr)
      {
         case 0x10000080:
            set_cause(m, CAUSE_VBLANK, false);
            return;
         case 0x10400000:
            s->list_address = data;
            return;
         case 0x1040000C:
            s->list_size    = data;
            start_list(m, s->list_address, data);
            set_cause(m, CAUSE_LIST, true);
            return;
      }
   else
      switch (addr)
      {
         case 0x0100001C:
            s->list_address = data;
            return;
         case 0x01000020:
            s->list_size    = data;
            return;
         case 0x01000024:
            if (data & 1)
               start_list(m, s->list_address, s->list_size);
            return;
         case 0x01000060:
            namco23_geometry_restart(m->geometry);
            return;
         case 0x0100005C:
            if (m->super)
               set_cause(m, CAUSE_LINE, false);
            else if (m->gorgon)
               namco23_geometry_sprite_mode(m->geometry, (data & 1) != 0);
            return;
      }
   write_masked(m, addr, (UINT16)(data >> 16), 0xFFFF);
   write_masked(m, addr + 2, (UINT16)data, 0xFFFF);
}

/* The line that the picture is at only changes from one run to the next */
static bool is_steady(void *object, UINT32 addr)
{
   addr &= 0x0FFFFFFF;
   if (((const namco23_t *)object)->gorgon)
      addr = move_address(addr);
   return addr == 0x0682000A || addr == 0x0682000C;
}

/******************************************************************************
 The Sub CPU

 It has its program from 0, RAM that it shares from 080000, the C352 from 280000, and at 300020 the
 interrupt of the main CPU. Its first serial port goes to the board with the controls, the second to
 a clock and to a chip that keeps settings, which nothing is done with here.
******************************************************************************/

static void make_sound(namco23_t *m, unsigned frames)
{
   frames = MIN(frames, NAMCO23_SOUND_FRAMES - m->sound_count);
   c352_render(&m->c352, &m->sound[m->sound_count * C352_OUTPUTS], frames);
   m->sound_count        += frames;
   m->state.sound_frames += frames;
}

/* The samples up to now */
static void update_sound(namco23_t *m)
{
   const UINT64 now = (m->state.sub_time + (UINT64)h83002_elapsed(&m->sub)) / SAMPLE_STATES;
   if (now > m->state.sound_frames)
      make_sound(m, (unsigned)(now - m->state.sound_frames));
}

static UINT16 sub_read16(void *object, UINT32 addr)
{
   namco23_t *m = (namco23_t *)object;

   if (addr - 0x80000 < 0x10000)
      return (UINT16)(m->shared_ram[(addr & 0xFFFF) >> 2] >> (addr & 2 ? 0 : 16));
   if (addr - 0x280000 < 0x8000)
   {
      update_sound(m);
      return c352_read(&m->c352, (addr & 0x7FFF) >> 1);
   }
   if (addr - 0x300000 < 0x40)
      return 0;
   return 0xFFFF;
}

/* While it runs, no other processor does */
static bool sub_steady(void *object, UINT32 addr)
{
   (void)object;
   return addr - 0x80000 < 0x10000;
}

static UINT8 sub_read8(void *object, UINT32 addr)
{
   const UINT16 word = sub_read16(object, addr & ~1u);
   return (UINT8)(addr & 1 ? word : word >> 8);
}

static void sub_write_masked(namco23_t *m, UINT32 addr, UINT16 data, UINT16 mask)
{
   if (addr - 0x80000 < 0x10000)
   {
      const int shift = addr & 2 ? 0 : 16;
      UINT32 *word    = &m->shared_ram[(addr & 0xFFFF) >> 2];
      *word           = (*word & ~((UINT32)mask << shift)) | (UINT32)(data & mask) << shift;
      r4650_written(&m->main, 0x04400000 + (m->evolution2 ? 0x10000000 : 0) + (addr & 0xFFFF));
   }
   else if (addr - 0x280000 < 0x8000)
   {
      update_sound(m);
      c352_write(&m->c352, (addr & 0x7FFF) >> 1, data, mask);
   }
   else if (addr == 0x300020 && mask == 0xFFFF && data == 0x3170)
      set_cause(m, CAUSE_SUB, true);
}

static void sub_write8(void *object, UINT32 addr, UINT8 data)
{
   if (addr & 1)
      sub_write_masked((namco23_t *)object, addr & ~1u, data, 0x00FF);
   else
      sub_write_masked((namco23_t *)object, addr, (UINT16)(data << 8), 0xFF00);
}

static void sub_write16(void *object, UINT32 addr, UINT16 data)
{
   sub_write_masked((namco23_t *)object, addr, data, 0xFFFF);
}

static UINT8 sub_read_port(void *object, unsigned port)
{
   const namco23_t *m = (const namco23_t *)object;

   switch (port)
   {
      case 0x6: return (UINT8)(0xFD | (m->io.ready ? 0 : 0x02));         /* a wire of the controls' board */
      case 0x7: return m->evolution2 ? 0x80 : 0;
      case 0x8: return m->state.port8;
      case 0xA: return m->state.port_a;
      case 0xB: return m->state.port_b;
   }
   return 0xFF;
}

static UINT8 decimal(INT32 value)
{
   return (UINT8)(value / 10 << 4 | value % 10);
}

/* Bit 5 of port B is for one of the chips at the second serial port, and bit 0 of port A says which */
static void choose_chip(namco23_t *m)
{
   namco23_state_t *s  = &m->state;
   const bool on       = (s->port_b & 0x20) != 0;
   const bool clock_on = on && (s->port_a & 1);

   if (clock_on && !s->clock_on)          /* the time that it is now */
   {
      s->clock_bit = 0;
      s->clock[0]  = decimal(m->clock.second);
      s->clock[1]  = decimal(m->clock.minute);
      s->clock[2]  = decimal(m->clock.hour);
      s->clock[3]  = (UINT8)(m->clock.weekday ? m->clock.weekday : 7);
      s->clock[4]  = decimal(m->clock.day);
      s->clock[5]  = decimal(m->clock.month + 1);
      s->clock[6]  = decimal(m->clock.year % 100);
   }
   s->clock_on    = clock_on;
   s->settings_on = on && !clock_on;
}

static void sub_write_port(void *object, unsigned port, UINT8 data)
{
   namco23_t *m = (namco23_t *)object;

   if (port == 0x8)
      m->state.port8 = (UINT8)((data & ~0x02) | (m->state.port8 & 0x02));
   else if (port == 0xA)
   {
      m->state.port_a = data;
      choose_chip(m);
   }
   else if (port == 0xB)
   {
      m->state.port_b = (UINT8)((m->state.port_b & 0xC0) | (data & 0x3F));
      choose_chip(m);
   }
}

static UINT16 sub_read_analog(void *object, unsigned channel)
{
   (void)object;
   (void)channel;
   return 0;
}

/* Whoever sends has the line to itself, and all the others hear it */
static void sub_serial_out(void *object, unsigned channel, UINT8 data)
{
   namco23_t *m = (namco23_t *)object;

   if (channel || !(m->state.port_b & 1))
      return;
   namco23_io_receive(&m->io, data);
   if (m->amc.rom)
      namco23_amc_receive(&m->amc, data);
}

static void io_serial_out(void *object, UINT8 data)
{
   namco23_t *m = (namco23_t *)object;

   if (!(m->state.port_b & 1))
      h83002_serial_in(&m->sub, 0, data);
   if (m->amc.rom)
      namco23_amc_receive(&m->amc, data);
}

static void amc_serial_out(void *object, UINT8 data)
{
   namco23_t *m = (namco23_t *)object;

   if (!(m->state.port_b & 1))
      h83002_serial_in(&m->sub, 0, data);
   namco23_io_receive(&m->io, data);
}

/* Eight bits of the time, of which the lowest comes first. The day of the week has only 4. */
static UINT8 sub_serial_clocked(void *object, unsigned channel, int data)
{
   namco23_state_t *s = &((namco23_t *)object)->state;
   unsigned bits      = 0;
   int i;

   (void)data;
   if (channel != 1 || !s->clock_on)
      return 0xFF;
   for (i = 0; i < 8; i++)
   {
      if (s->clock_bit >= 56)             /* the last bit stays */
         bits |= (unsigned)(s->clock[6] >> 7) << i;
      else
      {
         bits |= (unsigned)(s->clock[s->clock_bit >> 3] >> (s->clock_bit & 7) & 1) << i;
         if (++s->clock_bit == 28)
            s->clock_bit += 4;
      }
   }
   return (UINT8)bits;
}

void namco23_audio_rate(unsigned frame_rate, unsigned *rate, unsigned *part)
{
   if (frame_rate == NAMCO23_FRAME_RATE)
   {
      *rate = 88200;
      *part = 1;
   }
   else
   {
      /* 1472.349 samples a frame */
      *rate = (unsigned)((UINT64)frame_rate * 1472349 / 1000000);
      *part = 1000;
   }
}

/* Both speakers have the front and the rear outputs of their side */
static void run_sound(namco23_t *m, INT16 *audio, unsigned audio_frames)
{
   const int volume     = MAX(0, MIN(200, config_get_int(m->config, "SoundVolume", 0)));
   const unsigned left  = config_get_bool(m->config, "FlipStereo", false) ? 1 : 0;
   const INT64 factor   = AUDIO_FACTOR(volume, 100);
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
         unsigned k;
         for (k = 0; k < 2; k++)
         {
            const INT64 sample = AUDIO_PRODUCT((samples[k] + samples[k + 2]) * factor);
            audio[i * 2 + (k ^ left)] = (INT16)MAX(-32768, MIN(32767, sample));
         }
      }

   /* Of what is left the newest, if there is more than can be kept */
   i               = m->sound_count - audio_frames;
   m->sound_count  = MIN(i, NAMCO23_SOUND_LEFT);
   memmove(m->sound, &m->sound[(audio_frames + i - m->sound_count) * C352_OUTPUTS],
         m->sound_count * C352_OUTPUTS * sizeof(*m->sound));
}

/******************************************************************************
 Controls
******************************************************************************/

/* An axis of 8 bits on one of 10 */
static UINT16 scale_axis(int value)
{
   value = MAX(0, MIN(0xFF, value));
   return (UINT16)(value << 2 | value >> 6);
}

/* Downhill Bikers' handlebar and Race On!'s wheel: the games have 0 as the other end */
static UINT16 scale_steering(int value)
{
   return (UINT16)(0x200 + (MAX(0, MIN(0xFF, value)) - 0x80) * 0x1FF / 0x80);
}

static UINT16 scale_long_axis(int value)
{
   value = MAX(0, MIN(0xFF, value));
   return (UINT16)(0x0100 + value * (0xFFFF - 0x0100) / 0xFF);
}

/* The gun sees nothing at the edges, which is where it is when it does not point at the display */
static void aim_gun(const inputs_t *in, namco23_controls_t *c)
{
   const int x = MAX(150, MIN(651, in->gun_x[0].value));
   const int y = MAX(80, MIN(465, in->gun_y[0].value));

   if (x == 150 || x == 651 || y == 80 || y == 465)
      return;
   c->switches |= NAMCO23_SW_GUN;
   c->gun_x     = (UINT16)(91 + (x - 150) * 733 / (651 - 150));
   c->gun_y     = (UINT16)(38 + (y - 80) * 247 / (465 - 80));
}

static void read_controls(namco23_t *m)
{
   const inputs_t *in = m->inputs;
   namco23_state_t *s = &m->state;
   const bool rests   = s->rest_frames > 0;
   namco23_controls_t c;
   int i, x, y;

   if (s->rest_frames)
      s->rest_frames--;
   if (!in)
      return;
   memset(&c, 0, sizeof(c));
   for (i = 0; i < 8; i++)
      c.analog[i] = m->io.board == NAMCO23_BOARD_FCA1 ? 0x8000 : 0x200;
   if (in->test[0].value && !s->test_pressed)
      s->test ^= 1;
   s->test_pressed = in->test[0].value != 0;

#define SWITCH(input, name) if ((input).value) c.switches |= NAMCO23_SW_##name
   if (s->test)
      c.switches |= NAMCO23_SW_TEST;
   SWITCH(in->coin[0], COIN1);
   SWITCH(in->coin[1], COIN2);
   SWITCH(in->service[0], SERVICE);
   SWITCH(in->service[1], UP);
   SWITCH(in->test[1], DOWN);
   if (namco22_link_place(&m->link))
      c.switches |= NAMCO23_SW_LINK_RIGHT;
   switch (m->controls)
   {
      case CONTROLS_GUN:
         SWITCH(in->start[0], ENTER);
         SWITCH(in->trigger[0], TRIGGER);
         SWITCH(in->gun_pedal, PEDAL);
         aim_gun(in, &c);
         if (m->evolution2)               /* the motor of the gun is never seen to stand still */
            c.switches |= NAMCO23_SW_MOTOR;
         break;
      case CONTROLS_STICKS:
         SWITCH(in->start[0], START1);
         SWITCH(in->start[1], START2);
         SWITCH(in->analog_joy_trigger1, ENTER);
         c.analog[0] = scale_axis(in->analog_joy_x.value);
         c.analog[1] = scale_axis(in->analog_joy2_x.value);
         break;
      case CONTROLS_BIKE:
         SWITCH(in->start[0], ENTER);
         SWITCH(in->start[1], START);
         c.analog[6] = scale_steering(in->steering.value);
         if (in->brake.value >= 0x40)
            c.switches |= NAMCO23_SW_BRAKE_LEFT | NAMCO23_SW_BRAKE_RIGHT;
         s->turned    += (UINT32)(in->accelerator.value * 8 * 256 / 0xFF);
         c.counters[0] = (UINT16)(s->turned >> 8);
         break;
      case CONTROLS_HORSE:                /* it rocks and turns its head, and there is a whip at each side */
         SWITCH(in->start[0], ENTER);
         SWITCH(in->analog_joy_trigger1, START1);
         SWITCH(in->analog_joy_trigger2, START2);
         x = rests ? 0x80 : MAX(0, MIN(0xFF, in->analog_joy_x.value));
         y = rests ? 0x80 : in->analog_joy_y.value;
         c.analog[0] = scale_axis(y);
         c.analog[1] = (UINT16)(0x200 - (x - 0x80) * 0xC0 / 0x80);
         break;
      case CONTROLS_RAFT:                 /* a paddle, whose middle is 0 */
         SWITCH(in->start[0], START1);
         SWITCH(in->start[1], ENTER);
         x = MAX(0, MIN(0xFF, 0x100 - in->analog_joy_y.value)) - 0x80;
         y = MAX(0, MIN(0xFF, in->analog_joy_x.value)) - 0x80;
         c.analog[0] = (UINT16)(x * 0xCD / 0x80 & 0x3FF);
         c.analog[1] = (UINT16)(y * 0xCD / 0x80 & 0x3FF);
         break;
      case CONTROLS_GUNMEN:               /* what the player stands on slides, and the gun turns */
      {
         int axes[3];
         axes[0] = in->analog_joy_x.value;
         axes[1] = in->analog_joy_y.value;
         axes[2] = in->analog_joy2_x.value;
         for (i = 0; i < 3; i++)
         {
            const int moved = rests ? 0 : (MAX(0, MIN(0xFF, axes[i])) - 0x80) * 400 / 0x80;
            c.analog[i]     = (UINT16)(i < 2 ? 0x200 - moved : 0x200 + moved);
         }
         SWITCH(in->start[0], ENTER);
         SWITCH(in->analog_joy_trigger1, BRAKE_RIGHT);
         break;
      }
      case CONTROLS_RACE_ON:
         SWITCH(in->start[0], ENTER);
         SWITCH(in->view_change, START1);
         c.analog[0] = scale_steering(in->steering.value);
         namco23_wheel_turn(&m->wheel, c.analog[0]);
         c.analog[1] = (UINT16)(1020 - in->accelerator.value * (1020 - 636) / 0xFF);
         c.analog[2] = (UINT16)(1020 - in->brake.value * (1020 - 636) / 0xFF);
         break;
      case CONTROLS_MOTOCROSS:            /* the handlebar, the throttle, the brake, and how the bike leans */
         SWITCH(in->start[0], ENTER);
         SWITCH(in->view_change, START1);
         c.analog[0] = scale_axis(in->steering.value);
         c.analog[1] = (UINT16)(0x200 + MAX(0, MIN(0xFF, in->accelerator.value)) * 0x1FF / 0xFF);
         c.analog[2] = (UINT16)(0x200 - MAX(0, MIN(0xFF, in->brake.value)) * 0x200 / 0xFF);
         c.analog[3] = scale_axis(in->analog_joy_x.value);
         break;
      case CONTROLS_500GP:
         SWITCH(in->start[0], START1);
         SWITCH(in->gear_shift_up, UP);
         SWITCH(in->gear_shift_down, DOWN);
         SWITCH(in->view_change, VIEW);
         c.switches |= NAMCO23_SW_START2;                /* the cabinet: a standard one */
         c.analog[0] = scale_long_axis(in->accelerator.value);
         c.analog[1] = scale_long_axis(in->brake.value);
         c.analog[2] = scale_long_axis(in->steering.value);
         break;
      case CONTROLS_FISHING:              /* the arm that holds the rod, the rod, and the reel */
         SWITCH(in->start[0], CAST);
         SWITCH(in->start[1], START1);               /* the operator's */
         SWITCH(in->fishing_cast, CAST);
         SWITCH(in->fishing_select, DOWN);
         c.analog[0]   = scale_long_axis(0xFF - in->fishing_stick_x.value);
         c.analog[1]   = scale_long_axis(in->fishing_stick_y.value);
         c.analog[2]   = scale_long_axis(in->fishing_rod_x.value);
         c.analog[3]   = scale_long_axis(in->fishing_rod_y.value);
         s->reel       = (UINT16)(s->reel + in->fishing_reel.value * 8 / 0xFF);
         c.counters[0] = s->reel;
         break;
   }
#undef SWITCH
   namco23_io_set_controls(&m->io, &c);
}

/* The seat of Rapid River stands on a cylinder at each corner, with a sensor that says how high that is. The game
 * waits for them. Two are the other way round. */
static void move_raft(namco23_t *m)
{
   namco23_state_t *s = &m->state;
   int i;

   if (++s->raft_lines >= 79)             /* 200 times a second */
   {
      s->raft_lines = 0;
      for (i = 0; i < 4; i++)
         s->raft[i] = (UINT16)(m->io.outputs >> (7 - i) & 1 ? MIN(0x1100, s->raft[i] + 0x280) : MAX(0x40, s->raft[i] - 0x280));
   }
   for (i = 0; i < 4; i++)
      m->io.controls.analog[2 + i] = (UINT16)((i == 1 || i == 2 ? 0x10000 - s->raft[i] : s->raft[i]) >> 6);
}

/******************************************************************************
 A Frame
******************************************************************************/

/* @clock: in hundreds of cycles a second. Returns those of @pixels of a line, and keeps the parts
 * that are left. */
static int count_cycles(INT32 *credit, UINT32 clock, UINT32 pixels)
{
   const INT64 sum = *credit + (INT64)clock * pixels;
   const INT64 all = sum / (PIXEL_CLOCK * 10);

   *credit = (INT32)(sum - all * (PIXEL_CLOCK * 10));
   return (int)all;
}

/* The board for the motor of Race On!'s wheel, and what the player feels of it */
static void run_wheel(namco23_t *m)
{
   namco23_wheel_state_t *s = &m->wheel.state;
   const int bits           = count_cycles(&s->bit_credit, NAMCO23_WHEEL_BITS / 100, LINE_PIXELS);
   const int cycles         = count_cycles(&s->cycle_credit, NAMCO23_WHEEL_CLOCK / 100, LINE_PIXELS);

   namco23_wheel_run(&m->wheel, bits, cycles, (m->io.outputs & 0x80) != 0);
   set_cause(m, CAUSE_SERIAL, namco23_wheel_irq(&m->wheel));
}

/* Motocross Go!'s is on the second board of its controls */
static void run_amc(namco23_t *m)
{
   namco23_amc_run(&m->amc, count_cycles(&m->amc.state.credit, NAMCO23_AMC_CLOCK / 100, LINE_PIXELS));
   m->io.next_ready = m->amc.state.ready != 0;
}

static void push_wheel(namco23_t *m)
{
   const int force = m->amc.rom ? namco23_amc_get_force(&m->amc) : namco23_wheel_take_force(&m->wheel);
   const int most  = m->amc.rom ? NAMCO23_AMC_FORCE : NAMCO23_WHEEL_FORCE;

   if (force == m->force)
      return;
   m->force        = force;
   if (m->inputs)
      inputs_effect(m->inputs, &m->inputs->steering, DRIVE_EFFECT_CONSTANT_FORCE, (float)force / most);
}

static void run_sub(namco23_t *m, UINT32 pixels)
{
   namco23_state_t *s = &m->state;
   int states         = count_cycles(&s->sub_credit, SUB_CLOCK * 10 + SUB_CLOCK_REST, pixels);

   if (states <= 0)
      return;
   if (s->sub_runs)
   {
      const int done = h83002_run(&m->sub, states);
      s->sub_credit -= (done - states) * PIXEL_CLOCK * 10;
      states         = done;
   }
   s->sub_time += (UINT64)states;
}

static void begin_line(namco23_t *m)
{
   namco23_state_t *s = &m->state;

   if (namco22_link_run(&m->link, true))
      set_cause(m, CAUSE_LINK, true);
   if (s->line == NAMCO23_HEIGHT)
   {
      s->blanking = true;
      s->port_b  |= 0x80;
      namco23_camera_vblank(&m->camera);
      set_cause(m, CAUSE_VBLANK, true);
      if (s->sub_runs)
         h83002_trigger_adc(&m->sub);
   }
   else if (!s->line)
   {
      s->port_b  &= 0x7F;
      set_cause(m, CAUSE_VBLANK, false);
   }
   /* The C361 counts lines in twos from the beginning of the blanking. 1FF takes an interrupt away. */
   if (s->line_armed)
   {
      const bool clears = s->line_from == 0x1FF;
      const UINT32 at   = clears ? 0x1FF : 2 * s->line_from >= LINES ? LINES : ((UINT32)s->line_from * 2 + NAMCO23_HEIGHT) % LINES;
      if (s->line == at)
      {
         s->line_armed = false;
         set_cause(m, CAUSE_LINE | FLAG_LINE, !clears);
      }
   }
   if (s->line < NAMCO23_HEIGHT)
      s->scrolls[s->line] = s->scroll_x;
}

static void run_line(namco23_t *m)
{
   namco23_state_t *s = &m->state;
   int cycles;

   begin_line(m);
   cycles          = count_cycles(&s->main_credit, m->main_clock, LINE_PIXELS);
   s->main_credit -= (r4650_run(&m->main, cycles) - cycles) * PIXEL_CLOCK * 10;
   if (m->gorgon)                         /* the sub CPU has the blanking as an interrupt, */
   {
      const bool blanking = s->line >= NAMCO23_HEIGHT;
      h83002_set_irq(&m->sub, 1, blanking);
      s->port8 = (UINT8)(blanking ? s->port8 & ~0x02 : s->port8 | 0x02);
      run_sub(m, LINE_PIXELS);
   }
   else                                   /* or a pulse in each of the first 72 lines */
   {
      if (s->line < 72)
      {
         h83002_set_irq(&m->sub, 1, true);
         s->port8 &= (UINT8)~0x02;
      }
      run_sub(m, 32);
      h83002_set_irq(&m->sub, 1, false);
      s->port8 |= 0x02;
      run_sub(m, LINE_PIXELS - 32);
   }
   if (m->controls == CONTROLS_RAFT)
      move_raft(m);
   if (m->wheel.rom)
      run_wheel(m);
   if (m->io.board != NAMCO23_BOARD_NONE)
   {
      const UINT32 clock = m->io.board == NAMCO23_BOARD_FCA1 ? NAMCO23_JVS_BITS / 100 : NAMCO23_IO_CLOCK / 100;
      const int time     = count_cycles(&s->io_credit, clock, LINE_PIXELS);
      s->io_credit      -= (namco23_io_run(&m->io, time) - time) * PIXEL_CLOCK * 10;
   }
   if (m->amc.rom)
      run_amc(m);
}

/* A game changes it for the next scene while the last picture of one is still to be drawn: it is that of the frame
 * before. */
static void set_fog(namco23_t *m)
{
   const namco23_state_t *s = &m->state;

   if (m->gorgon)
      namco23_geometry_set_fog_banks(m->geometry, s->cz_banks, s->cz_registers);
   else
      namco23_geometry_set_fog(m->geometry, s->c412_flags & 1 ? &m->c412_ram[C412_FOG + (s->c412_control & 4 ? 0x100 : 0)] : NULL);
}

static void draw_frame(namco23_t *m)
{
   const UINT64 start     = timing_ticks();
   const bool skip        = !m->pixels && (m->skips || !m->render);

   m->scene.frame = namco23_geometry_finish(m->geometry, m->render ? namco23_render_extension(m->render) : 0, skip);
   set_fog(m);
   if (m->pixels)
      namco23_picture_draw(m->picture, &m->bands, m->geometry, m->scene.frame, m->pixels, m->pitch);
   else if (!skip)
   {
      namco23_picture_prepare(m->picture, m->geometry, m->scene.frame);
      namco23_render_frame(m);
   }
   m->timings.render = timing_ticks() - start;
}

void namco23_set_picture(namco23_t *m, void *pixels, size_t pitch)
{
   m->pixels = (UINT32 *)pixels;
   m->pitch  = pitch;
}

void namco23_use_gpu(namco23_t *m)
{
   m->uses_gpu = true;
}

void namco23_attach_renderers(namco23_t *m, void *render, super_aa_t *super_aa)
{
   m->render   = render;
   m->super_aa = super_aa;
   if (render)
   {
      m->scene.picture = m->picture;
      namco23_render_attach(render, &m->scene);
   }
}

void namco23_render_frame(namco23_t *m)
{
   if (!m->render)
      return;
   namco23_render_draw(m->render);
   super_aa_draw(m->super_aa);
   video_end_frame();
}

/* From one blanking to the next, before which the frame is drawn */
void namco23_run_frame(namco23_t *m, bool skip_render, INT16 *audio, unsigned audio_frames)
{
   const UINT64 start = timing_ticks();
   unsigned i;

   m->skips = skip_render;
   r4650_use_jit(&m->main, r4650_get_jit_enabled());
   read_controls(m);
   for (i = 0; i < LINES; i++)
   {
      m->state.line = (NAMCO23_HEIGHT + i) % LINES;
      run_line(m);
   }
   namco22_link_exchange(&m->link);
   if (m->wheel.rom || m->amc.rom)
      push_wheel(m);
   m->timings.ppc = timing_ticks() - start;
   draw_frame(m);
   rtc_run_frame(&m->clock);
   run_sound(m, audio, audio_frames);
   m->timings.frame = timing_ticks() - start;
}

/******************************************************************************
 States
******************************************************************************/

/* The memories that change, which are the first */
static size_t state_size(const namco23_t *m)
{
   return (size_t)((const UINT8 *)m->nvram + NVRAM_SIZE - m->memory);
}

void namco23_save_state(namco23_t *m, blockfile_t *file)
{
   const UINT32 left = m->sound_count;

   blockfile_new_block(file, "Namco System 23", "");
   blockfile_write(file, m->memory, state_size(m));
   blockfile_write(file, &m->state, sizeof(m->state));
   blockfile_write(file, &left, sizeof(left));
   blockfile_write(file, m->sound, NAMCO23_SOUND_LEFT * C352_OUTPUTS * sizeof(*m->sound));
   r4650_save_state(&m->main, file, "Namco System 23 R4650");
   h83002_save_state(&m->sub, file, "Namco System 23 H8/3002");
   c352_save_state(&m->c352, file, "Namco System 23 C352");
   namco23_io_save_state(&m->io, file);
   namco22_link_save_state(&m->link, file);
   if (m->controls == CONTROLS_RACE_ON)
      namco23_camera_save_state(&m->camera, file);
   if (m->wheel.rom)
      namco23_wheel_save_state(&m->wheel, file);
   if (m->amc.rom)
      namco23_amc_save_state(&m->amc, file);
   namco23_geometry_save_state(m->geometry, file);
   rtc_save_state(&m->clock, file);
}

void namco23_load_state(namco23_t *m, blockfile_t *file)
{
   UINT32 left = 0;

   if (!blockfile_find_block(file, "Namco System 23"))
   {
      ErrorLog("Unable to load the state of a Namco System 23.");
      return;
   }
   blockfile_read(file, m->memory, state_size(m));
   blockfile_read(file, &m->state, sizeof(m->state));
   blockfile_read(file, &left, sizeof(left));
   blockfile_read(file, m->sound, NAMCO23_SOUND_LEFT * C352_OUTPUTS * sizeof(*m->sound));
   m->sound_count     = MIN(left, NAMCO23_SOUND_LEFT);
   m->state.line     %= LINES;
   m->state.clock_bit = MIN(m->state.clock_bit, 56);
   r4650_load_state(&m->main, file, "Namco System 23 R4650");
   h83002_load_state(&m->sub, file, "Namco System 23 H8/3002");
   c352_load_state(&m->c352, file, "Namco System 23 C352");
   namco23_io_load_state(&m->io, file);
   namco22_link_load_state(&m->link, file);
   if (m->controls == CONTROLS_RACE_ON)
      namco23_camera_load_state(&m->camera, file);
   if (m->wheel.rom)
      namco23_wheel_load_state(&m->wheel, file);
   if (m->amc.rom)
   {
      namco23_amc_load_state(&m->amc, file);
      m->io.next_ready = m->amc.state.ready != 0;
   }
   namco23_geometry_load_state(m->geometry, file);
   set_fog(m);
   rtc_load_state(&m->clock, file);
}

void namco23_save_nvram(namco23_t *m, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 23 NVRAM", "");
   blockfile_write(file, m->nvram, NVRAM_SIZE);
}

void namco23_load_nvram(namco23_t *m, blockfile_t *file)
{
   if (blockfile_find_block(file, "Namco System 23 NVRAM"))
      blockfile_read(file, m->nvram, NVRAM_SIZE);
}

void namco23_clear_nvram(namco23_t *m)
{
   memcpy(m->nvram, m->default_nvram, NVRAM_SIZE);
}

/******************************************************************************
 Reset
******************************************************************************/

/* The RAM stays, and so do the time and the switch for the test mode */
void namco23_reset(namco23_t *m)
{
   namco23_state_t *s = &m->state;

   s->causes           = 0;
   s->blanking         = false;
   s->line_from        = 0;
   s->line_armed       = false;
   s->c417_test        = false;
   s->c417_address     = 0;
   s->point_address    = 0;
   s->c412_address     = 0;
   s->c412_control     = 0;
   s->c412_flags       = 0;
   s->c421_address     = 0;
   s->list_address     = 0;
   s->list_size        = 0;
   s->list_position    = 0;
   s->list_end         = 0;
   s->list_waits       = false;
   s->sprite_attribute = 0;
   memset(s->sprite_attributes, 0, sizeof(s->sprite_attributes));
   memset(s->cz_registers, 0, sizeof(s->cz_registers));
   memset(s->cz_banks, 0, sizeof(s->cz_banks));
   memset(s->raft, 0, sizeof(s->raft));
   s->raft_lines       = 0;
   s->rest_frames      = m->rests ? 900 : 0;
   s->sub_runs         = false;
   s->main_credit      = 0;
   s->sub_credit       = 0;
   s->io_credit        = 0;
   s->port8            = 0x02;
   s->port_a           = 0;
   s->port_b           = 0x50;

   namco22_link_connect(&m->link, m->game.name, m->game.parent,
         config_get_bool(m->config, "Network", false) ? config_get_unsigned(m->config, "NetworkCabinets", 1) : 1);
   namco22_link_reset(&m->link);
   namco23_camera_reset(&m->camera);
   namco23_wheel_reset(&m->wheel);
   m->force            = 0;
   r4650_reset(&m->main);
   h83002_reset(&m->sub);
   namco23_io_reset(&m->io);
   if (m->amc.rom)
      namco23_amc_reset(&m->amc);
   m->io.next_ready    = false;
   c352_reset(&m->c352);
   s->sound_frames     = s->sub_time / SAMPLE_STATES;
   m->sound_count      = 0;
   namco23_geometry_reset(m->geometry);
   update_irqs(m);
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

/* It is on the line behind the other board */
static bool has_amc(const namco23_t *m)
{
   return m->controls == CONTROLS_MOTOCROSS && m->io.board != NAMCO23_BOARD_NONE;
}

static size_t program_size(const namco23_t *m)
{
   return m->evolution2 ? 0x800000 : 0x400000;
}

/* Without memory it only adds up what is needed */
static size_t divide_memory(namco23_t *m, UINT8 *memory)
{
   static UINT8 origin[16];
   UINT8 *start = memory ? memory : origin;
   UINT8 *at    = start;

   m->ram              = (UINT32 *)take(&at, RAM_SIZE);
   m->shared_ram       = (UINT32 *)take(&at, 0x10000);
   m->text_ram         = (UINT32 *)take(&at, TEXT_SIZE);
   m->palette_ram      = (UINT32 *)take(&at, PALETTE_SIZE);
   m->c417_ram         = (UINT16 *)take(&at, 0x10000 * sizeof(UINT16));
   m->c412_ram         = (UINT16 *)take(&at, C412_WORDS * sizeof(UINT16));
   m->c421_ram         = (UINT16 *)take(&at, C421_WORDS * sizeof(UINT16));
   m->nvram            = (UINT32 *)take(&at, NVRAM_SIZE);
   m->default_nvram    = (UINT32 *)take(&at, NVRAM_SIZE);
   m->program          = (UINT32 *)take(&at, program_size(m));
   m->data             = (UINT32 *)take(&at, DATA_SIZE);
   m->point_rom        = (UINT32 *)take(&at, POINT_SIZE);
   m->tiles            = (UINT32 *)take(&at, TILE_BYTES / 2 * sizeof(UINT32));
   m->texels           = (UINT8 *)take(&at, NAMCO23_TEXELS);
   m->sample_rom       = (UINT8 *)take(&at, SAMPLE_SIZE);
   m->sub_program      = (UINT8 *)take(&at, SUB_ROM_SIZE);
   m->io_program       = (UINT8 *)take(&at, NAMCO23_IO_ROM);
   if (m->gorgon)
      m->sprite_texels = (UINT8 *)take(&at, SPRITE_SIZE);
   if (m->controls == CONTROLS_RACE_ON)
      m->wheel_program = (UINT8 *)take(&at, NAMCO23_WHEEL_ROM);
   if (m->controls == CONTROLS_MOTOCROSS)
      m->amc_program   = (UINT8 *)take(&at, NAMCO23_AMC_ROM);
   return (size_t)(at - start);
}

/* Of bytes of which the high one comes first. @swapped: in each half of a word it is the other way round. */
static void order_words(UINT32 *words, size_t size, bool swapped)
{
   size_t i;

   for (i = 0; i < size / 4; i++)
   {
      const UINT8 *b = (const UINT8 *)&words[i];
      words[i]       = swapped
         ? (UINT32)b[1] << 24 | (UINT32)b[0] << 16 | (UINT32)b[3] << 8 | b[2]
         : (UINT32)b[0] << 24 | (UINT32)b[1] << 16 | (UINT32)b[2] << 8 | b[3];
   }
}

/* The number of a tile has 17 bits, of which the high one is with how it is turned */
static bool load_tiles(namco23_t *m, rom_set_t *roms)
{
   const size_t size  = rom_set_region_size(roms, "textilemapl");
   const UINT32 count = (UINT32)(MIN(size, TILE_BYTES) / 2);
   UINT8 *numbers     = (UINT8 *)calloc(1, TILE_BYTES + TILE_TURNS);
   UINT8 *turns       = numbers + TILE_BYTES;
   UINT32 i;
   bool loaded;

   if (!numbers)
      return false;
   loaded = rom_set_load_region(roms, "textilemapl", numbers, TILE_BYTES, 1, true)
      && rom_set_load_region(roms, "textilemaph", turns, TILE_TURNS, 1, true);
   for (i = 0; loaded && i < count; i++)
   {
      const UINT32 turn = turns[i >> 1] >> (i & 1 ? 0 : 4) & 15;
      m->tiles[i]       = ((turn & 1) << 16 | (UINT32)numbers[2 * i + 1] << 8 | numbers[2 * i]) << 8 | (turn >> 1) << 29;
   }
   m->tile_mask = (count - 1) & ~(UINT32)0xFF;
   free(numbers);
   return loaded;
}

static bool load_filled(rom_set_t *roms, const char *region, UINT8 *to, size_t size)
{
   const size_t there = rom_set_region_size(roms, region);

   if (!rom_set_load_region(roms, region, to, size, 1, true))
      return false;
   if (there < size)
      memset(to + there, 0xFF, size - there);
   return true;
}

static bool load_roms(namco23_t *m, rom_set_t *roms, const struct board *board)
{
   size_t i;

   if (     !rom_set_load_region(roms, "maincpu", m->program, program_size(m), 1, true)
         || !rom_set_load_region(roms, "data", m->data, DATA_SIZE, 1, true)
         || !rom_set_load_region(roms, "pointrom", m->point_rom, POINT_SIZE, 1, true)
         || !rom_set_load_region(roms, "subcpu", m->sub_program, SUB_ROM_SIZE, 1, true)
         || !rom_set_load_region(roms, "c352", m->sample_rom, SAMPLE_SIZE, 1, true)
         || !rom_set_load_region(roms, "nvram", m->default_nvram, NVRAM_SIZE, 1, false)
         || !load_filled(roms, "textile", m->texels, NAMCO23_TEXELS)
         || (m->gorgon && !load_filled(roms, "sprites", m->sprite_texels, SPRITE_SIZE))
         || !load_tiles(m, roms))
      return false;
   order_words(m->program, program_size(m), m->evolution2);
   order_words(m->data, DATA_SIZE, false);
   order_words(m->point_rom, POINT_SIZE, true);
   for (i = 0; i < SUB_ROM_SIZE; i += 2)
   {
      const UINT8 other     = m->sub_program[i];
      m->sub_program[i]     = m->sub_program[i + 1];
      m->sub_program[i + 1] = other;
   }
   for (i = 0; i < NVRAM_SIZE / 4; i++)   /* its low byte comes first */
   {
      const UINT8 *b      = (const UINT8 *)&m->default_nvram[i];
      m->default_nvram[i] = (UINT32)b[3] << 24 | (UINT32)b[2] << 16 | (UINT32)b[1] << 8 | b[0];
   }

   m->io.board = board->io;
   if (board->io_region)
   {
      const char *region = board->io_region;
      if (!strcmp(region, "asca5") && !rom_set_region_size(roms, region))                /* the same board */
         region = "asca3a";
      if (!rom_set_region_size(roms, region) || !rom_set_load_region(roms, region, m->io_program, NAMCO23_IO_ROM, 1, false))
      {
         ErrorLog("There are no controls without %s, the program of the board that has them.", board->io_file);
         m->io.board = NAMCO23_BOARD_NONE;
      }
   }
   if (m->controls == CONTROLS_RACE_ON && m->io.board != NAMCO23_BOARD_NONE && rom_set_region_size(roms, "str") == NAMCO23_WHEEL_ROM
         && rom_set_load_region(roms, "str", m->wheel_program, NAMCO23_WHEEL_ROM, 1, false))
   {
      m->wheel.rom = m->wheel_program;
      m->dips     |= 0x10;
   }
   if (has_amc(m) && !rom_set_load_region(roms, "amc", m->amc_program, NAMCO23_AMC_ROM, 1, false))
      return false;
   return true;
}

/******************************************************************************
 Setup
******************************************************************************/

/* "S23", "SS23", "SS23E2" and "S22.5" */
bool namco23_is_for(const game_t *game)
{
   return !strcmp(game->stepping, "S23") || !strcmp(game->stepping, "SS23") || !strcmp(game->stepping, "SS23E2")
      || !strcmp(game->stepping, "S22.5");
}

static void init_chips(namco23_t *m)
{
   const UINT32 up = m->evolution2 ? 0x10000000 : 0;
   int i;

   bus_init(&m->bus, m);
   m->bus.read8   = read8;
   m->bus.read16  = read16;
   m->bus.read32  = read32;
   m->bus.write8  = write8;
   m->bus.write16 = write16;
   m->bus.write32 = write32;
   r4650_init(&m->main, &m->bus, is_steady, m->evolution2);
   r4650_map(&m->main, 0x00000000, RAM_SIZE, m->ram, true);
   r4650_map(&m->main, up + 0x04400000, 0x10000, m->shared_ram, true);
   if (m->gorgon)
   {
      r4650_map(&m->main, 0x06110000, PALETTE_SIZE, m->palette_ram, true);
      r4650_map(&m->main, 0x06400000, TEXT_SIZE, m->text_ram, true);
      r4650_map(&m->main, 0x08000000, 0x800000, m->data, false);
      r4650_map(&m->main, 0x0C000000, NVRAM_SIZE, m->nvram, true);
   }
   else
   {
      r4650_map(&m->main, up + 0x06000000, NVRAM_SIZE, m->nvram, true);
      r4650_map(&m->main, up + 0x06800000, TEXT_SIZE, m->text_ram, true);
      r4650_map(&m->main, up + 0x06A10000, PALETTE_SIZE, m->palette_ram, true);
      for (i = 0; i < 4; i++)
         r4650_map(&m->main, up + 0x08000000 + (UINT32)i * 0x1000000, 0x1000000, m->data + (i >> 1) * (0x1000000 / 4), false);
   }
   r4650_map(&m->main, m->evolution2 ? 0x1F800000 : 0x0FC00000, (UINT32)program_size(m), m->program, false);

   bus_init(&m->sub_bus, m);
   m->sub_bus.read8           = sub_read8;
   m->sub_bus.read16          = sub_read16;
   m->sub_bus.write8          = sub_write8;
   m->sub_bus.write16         = sub_write16;
   m->sub_pins.object         = m;
   m->sub_pins.read_port      = sub_read_port;
   m->sub_pins.write_port     = sub_write_port;
   m->sub_pins.read_analog    = sub_read_analog;
   m->sub_pins.serial_out     = sub_serial_out;
   m->sub_pins.serial_clocked = sub_serial_clocked;
   h83002_init(&m->sub, &m->sub_bus, &m->sub_pins, m->sub_program, SUB_ROM_SIZE, SERIAL_BIT, 0);
   h83002_skip_idle(&m->sub, sub_steady);
   namco23_io_init(&m->io, m->io.board, m->io_program, m, io_serial_out);
   if (has_amc(m))
   {
      namco23_amc_init(&m->amc, m->amc_program, m, amc_serial_out);
      m->io.has_next = true;
   }
   c352_init(&m->c352, m->sample_rom, SAMPLE_SIZE);
   m->c352.rear_as_front = true;         /* run_sound() adds them */
   rtc_init(&m->clock);
   rtc_set_frame_rate(&m->clock, NAMCO23_FRAME_RATE / 1000000.0f);
}

static bool init_video(namco23_t *m)
{
   namco23_geometry_memory_t geometry;
   namco23_picture_memory_t picture;

   memset(&geometry, 0, sizeof(geometry));
   geometry.point_rom         = m->point_rom;
   geometry.point_words       = POINT_SIZE / 4;
   geometry.mixer             = m->state.mixer;
   geometry.sprite_attributes = m->gorgon ? m->state.sprite_attributes : NULL;
   geometry.is_super          = m->evolution2 || !strcmp(m->game.stepping, "SS23");
   geometry.object            = m;
   geometry.interrupt         = geometry_interrupt;
   geometry.flushed           = geometry_flushed;
   m->geometry = namco23_geometry_create(&geometry);

   memset(&picture, 0, sizeof(picture));
   picture.texels        = m->texels;
   picture.tiles         = m->tiles;
   picture.tile_mask     = m->tile_mask;
   picture.stencil       = &m->c412_ram[C412_STENCIL];
   picture.mixer         = m->state.mixer;
   picture.palette       = m->palette_ram;
   picture.text          = m->text_ram;
   picture.sprite_texels = m->sprite_texels;
   picture.scroll_x      = m->state.scrolls;
   picture.scroll_y      = &m->state.scroll_y;
   m->picture = namco23_picture_create(&picture);
   return m->geometry && m->picture;
}

bool namco23_load(namco23_t *m, const game_t *game, rom_set_t *roms)
{
   const struct board *board = NULL;
   size_t i;

   m->game       = *game;
   m->super      = !strcmp(game->stepping, "SS23");
   m->evolution2 = !strcmp(game->stepping, "SS23E2");
   m->gorgon     = !strcmp(game->stepping, "S22.5");
   for (i = 0; i < sizeof(boards) / sizeof(boards[0]); i++)
      if (!strcmp(game->name, boards[i].name) || !strcmp(game->parent, boards[i].name))
         board = &boards[i];
   if (!board)
   {
      ErrorLog("Namco System 23: '%s' is not a game that is known.", game->name);
      return false;
   }
   m->controls   = board->controls;
   m->rests      = board->rests;
   m->dips       = board->dips;
   /* 169.344 MHz, 203.2128 or 135.4752 */
   m->main_clock = m->evolution2 ? 2032128 : m->gorgon ? 1354752 : 1693440;
   m->memory     = (UINT8 *)calloc(1, divide_memory(m, NULL));
   if (!m->memory)
   {
      ErrorLog("There is not enough memory for the Namco System 23.");
      return false;
   }
   divide_memory(m, m->memory);
   if (!load_roms(m, roms, board))
      return false;
   init_chips(m);
   if (!init_video(m))
   {
      ErrorLog("There is not enough memory for the Namco System 23.");
      return false;
   }
   namco23_clear_nvram(m);

   InfoLog("Title:          %s", m->game.title);
   InfoLog("ROM Set:        %s", m->game.name);
   InfoLog("Developer:      %s", m->game.manufacturer);
   InfoLog("Year:           %u", m->game.year);
   InfoLog("Hardware:       Namco %s", m->gorgon ? "System 22.5" : m->evolution2 ? "Super System 23 Evolution 2"
         : m->super ? "Super System 23" : "System 23");
   return true;
}

namco23_t *namco23_create(const config_t *config)
{
   namco23_t *m = (namco23_t *)calloc(1, sizeof(*m));
   if (!m)
      return NULL;
   m->config = config;
   if (config_get_bool(config, "MultiThreaded", false))
      board_bands_start(&m->bands, -1);
   return m;
}

void namco23_free(namco23_t *m)
{
   if (!m)
      return;
   net_ring_disconnect();
   board_bands_stop(&m->bands);
   r4650_free(&m->main);
   namco23_geometry_free(m->geometry);
   namco23_picture_free(m->picture);
   free(m->memory);
   free(m);
}
