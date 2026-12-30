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
 * Model1.c
 *
 * The Sega Model 1: see Model1.h.
 *
 * What the V60 sees:
 *
 *    000000  program ROM
 *    100000  data ROM, one of 8 banks
 *    200000  program ROM
 *    400000  RAM, battery backed
 *    500000  RAM
 *    600000  the two display lists
 *    680000  their control
 *    700000  tilemaps
 *    780000  their patterns
 *    900000  palette
 *    910000  colour tables
 *    B00000  communication board
 *    C00000  RAM of the I/O board
 *    C40000  the link to the sound board
 *    D00000  the coprocessor's RAM
 *    D80000  its FIFOs
 *    E00000  interrupts, banks and timers
 *    F80000  program ROM, which it starts from
 *
 * The coprocessor is in the IO space as well.
 */

#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "CPU/V60/V60.h"
#include "Model1.h"
#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "OSD/Video.h"
#include "OSD/libretro/CoreOptionsTypes.h"

/* 12.5 ns each */
#define MAIN_CYCLE      5             /* 16 MHz */
#define TGP_CYCLE       6             /* 40 / 3 MHz */
#define UART_CLOCK      (32 * MAIN_CYCLE)
#define LINE_CYCLES     656           /* the V60 has the clock of the pixels */
#define LINE_TIME       (LINE_CYCLES * MAIN_CYCLE)
#define LINES           424
#define AHEAD           (64 * MAIN_CYCLE)   /* how far a CPU may get ahead of the other */
#define TIMER_CYCLES    0x800
#define IO_BOARD_FRAMES 30

#define KB              1024
#define MB              (1024 * 1024)
#define BACKUP_SIZE     (64 * KB)
#define RAM_SIZE        (256 * KB)
#define LIST_SIZE       (64 * KB)
#define TILE_RAM_SIZE   (64 * KB)
#define CHAR_RAM_SIZE   (512 * KB)
#define PALETTE_SIZE    (16 * KB)
#define TABLES_SIZE     (48 * KB)
#define COPRO_RAM_SIZE  (32 * KB)
#define IO_RAM_SIZE     (2 * KB)
/* so much of the memory is part of the state */
#define STATE_SIZE      (BACKUP_SIZE + RAM_SIZE + 2 * LIST_SIZE + TILE_RAM_SIZE + CHAR_RAM_SIZE + PALETTE_SIZE + TABLES_SIZE \
      + COPRO_RAM_SIZE + IO_RAM_SIZE)
#define PROGRAM_SIZE    (3 * MB)
#define PROGRAM_UPPER   (2 * MB)      /* where the second part of it is */
#define BOOT_SIZE       (512 * KB)
#define DATA_SIZE       (8 * MB)
#define COPRO_PROGRAM   (8 * KB)
#define COPRO_TABLES    (256 * KB)
#define COPRO_DATA      (4 * MB)
#define POLYGON_SIZE    (16 * MB)
#define SOUND_SIZE      (512 * KB)
#define PCM_SIZE        (4 * MB)      /* of samples for each chip of the sound board */
#define MUSIC_PROGRAM_SIZE (128 * KB)
#define MEMORY_SIZE     (STATE_SIZE + PROGRAM_SIZE + BOOT_SIZE + DATA_SIZE + COPRO_PROGRAM + COPRO_TABLES + COPRO_DATA \
      + POLYGON_SIZE + SOUND_SIZE + 2 * PCM_SIZE + BACKUP_SIZE)

/* In the RAM of the I/O board */
#define IO_ANALOG       0x00          /* 8 of them */
#define IO_BUTTONS      0x08          /* 3, a pressed button is 0 */
#define IO_LAMPS        0x0F
#define IO_COMMAND      0x20          /* what the game wants. The board puts a 0 there once it is done, */
#define IO_READY        0x21          /* and has this here while it waits for one */
#define IO_IS_READY     0x40
#define IO_HEADSET      0x80          /* where the head of the player is, of NetMerc */
#define IO_EEPROM       0x100
#define IO_EEPROM_SIZE  (2 * MODEL1_EEPROM_WORDS)

enum irq_level
{
   IRQ_TIMER = 0,
   IRQ_VBLANK,
   IRQ_SOUND = 3
};

/* Which FIFO */
#define TO_COPRO        0
#define FROM_COPRO      1

#define COMBINE(old, data, mask) (((old) & ~(mask)) | ((data) & (mask)))

/* The host's, only for the timing overlay */
static UINT64 timing_ticks(void)
{
   return g_options.timing_overlay ? (UINT64)cpu_features_get_perf_counter() : 0;
}

/******************************************************************************
 Interrupts and timers
******************************************************************************/

static void request_irq(model1_t *m, enum irq_level level)
{
   if ((m->state.irq_mask >> level) & 1)
      return;
   m->state.irq_requests |= 1u << level;
   v60_set_irq(true);
}

static int take_irq(void *object)
{
   model1_state_t *s = &((model1_t*)object)->state;
   int level;

   for (level = 0; level < 8; level++)
      if ((s->irq_requests >> level) & 1)
      {
         s->irq_taken = (UINT8)level;
         break;
      }
   return s->irq_taken;
}

static void write_irq_control(model1_t *m, UINT8 data)
{
   model1_state_t *s = &m->state;

   if (data == 0x10)
      s->irq_requests = 0;
   else if (data == 0x20)             /* the last one is dealt with */
      s->irq_requests &= ~(1u << s->irq_taken);
   else
      return;
   if (!s->irq_requests)
      v60_set_irq(false);
}

/* The link to the sound board interrupts as long as it can send or has received */
static void check_uart(void *object)
{
   model1_t *m = (model1_t*)object;

   if (uart_can_send(&m->uart) || uart_has_received(&m->uart))
      request_irq(m, IRQ_SOUND);
}

static UINT16 read_timer(model1_t *m, unsigned timer)
{
   model1_state_t *s = &m->state;

   if (s->timer_period[timer])
      s->timer_value[timer] = (UINT16)(s->timer_left[timer] / TIMER_CYCLES);
   return s->timer_value[timer];
}

static void write_timer(model1_t *m, unsigned timer, UINT32 data, UINT32 mask)
{
   model1_state_t *s = &m->state;

   s->timer_period[timer] = (UINT16)COMBINE(s->timer_period[timer], data, mask);
   s->timer_left[timer]   = (INT32)s->timer_period[timer] * TIMER_CYCLES;
}

static void run_timers(model1_t *m, int cycles)
{
   model1_state_t *s = &m->state;
   int i;

   for (i = 0; i < 2; i++)
   {
      if (!s->timer_period[i])
         continue;
      s->timer_left[i] -= cycles;
      while (s->timer_left[i] <= 0)
      {
         request_irq(m, IRQ_TIMER);
         s->timer_left[i] += (INT32)s->timer_period[i] * TIMER_CYCLES;
      }
   }
}

static void set_bank(model1_t *m, unsigned bank)
{
   m->state.bank = (UINT8)(bank & 7);
   v60_set_fetch_region(0x100000, MB, &m->main_data[(size_t)m->state.bank * MB]);
}

/******************************************************************************
 The coprocessor
******************************************************************************/

/* One that has waited goes on when what it has waited for is there. The other one, @by, lets
 * it. */
static void wake(model1_t *m, int cpu, int by)
{
   model1_state_t *s = &m->state;

   if (!s->halted[cpu])
      return;
   s->halted[cpu]    = false;
   if (s->time[cpu] < s->time[by])
      s->time[cpu]   = s->time[by];
   if (by == MODEL1_MAIN)
      v60_stop();
   else
      mb86233_end_run(&m->copro);
}

static UINT32 fifo_read(model1_t *m, int which)
{
   model1_fifo_t *fifo = &m->state.fifos[which];
   const int reader    = which == TO_COPRO ? MODEL1_COPRO : MODEL1_MAIN;
   UINT32 word;

   if (!fifo->count)
   {
      if (reader == MODEL1_COPRO)
         mb86233_stall(&m->copro);
      else
         v60_stall();
      fifo->reader_waits      = true;
      m->state.halted[reader] = true;
      return 0;
   }
   word        = fifo->words[fifo->first];
   fifo->first = (fifo->first + 1) & (MODEL1_FIFO_SIZE - 1);
   if (--fifo->count == MODEL1_FIFO_WORDS && fifo->writer_waits)
   {
      fifo->writer_waits = false;
      wake(m, reader ^ 1, reader);
   }
   return word;
}

static void fifo_write(model1_t *m, int which, UINT32 word)
{
   model1_fifo_t *fifo = &m->state.fifos[which];
   const int writer    = which == TO_COPRO ? MODEL1_MAIN : MODEL1_COPRO;

   if (fifo->count >= MODEL1_FIFO_SIZE)
      return;
   fifo->words[(fifo->first + fifo->count++) & (MODEL1_FIFO_SIZE - 1)] = word;
   if (fifo->count > MODEL1_FIFO_WORDS)
   {
      if (fifo->writer_waits)
         return;
      fifo->writer_waits      = true;
      m->state.halted[writer] = true;
      if (writer == MODEL1_MAIN)
         v60_stop();
      else
         mb86233_end_run(&m->copro);
   }
   else if (fifo->reader_waits)
   {
      fifo->reader_waits = false;
      wake(m, writer ^ 1, writer);
   }
}

static UINT32 lookup_sincos(const model1_t *m, UINT32 which)
{
   const UINT32 angle = m->state.sincos + which * 0x4000;
   UINT32 index       = angle & 0x3FFF;

   if (angle & 0x4000)
      index           = index ? 0x4000 - index : 0x3FFF;
   return m->copro_tables[index] ^ ((angle & 0x8000) << 16);
}

/* The ROM has errors: the digits of the two halves of a word make up for each other, so that
 * their sums are even. The lower half is one too much where it has an E, and else the
 * upper half. */
static UINT32 correct_arctan(UINT32 angles)
{
   const UINT32 sum = (angles >> 16) + (angles & 0xFFFF);
   unsigned shift;

   for (shift = 0; shift < 12; shift += 4)
      if ((sum >> shift) & 1)
         angles    -= ((angles >> shift) & 15) == 14 ? 1u << shift : 0x10000u << shift;
   return angles;
}

static UINT32 lookup_arctan(const model1_t *m)
{
   const UINT32 *arg  = m->state.arctan;
   const bool minus_x = (arg[0] >> 31) != 0;
   const bool minus_y = (arg[1] >> 31) != 0;
   const bool steep   = (arg[2] >> 31) != 0;
   const UINT32 index = (arg[3] & 0xC000) ? 0x3FFF : arg[3] & 0x3FFF;
   UINT32 angle       = correct_arctan(m->copro_tables[0x4000 | index]);

   if (minus_x ^ minus_y ^ steep)
      angle         >>= 16;
   if (steep)
      angle          += 0x4000;
   if (steep ? minus_y : minus_x)
      angle          += 0x8000;
   return angle & 0xFFFF;
}

static UINT32 lookup_inverse(const model1_t *m, UINT32 which)
{
   const UINT32 arg      = m->state.inverse;
   const UINT32 value    = m->copro_tables[0x8000 | ((arg >> 9) & 0x3FFE) | which];
   const UINT32 exponent = ((value >> 23) + 0x7F - ((arg >> 23) & 0xFF)) & 0xFF;

   return ((value & 0x807FFFFF) | (exponent << 23)) ^ (arg & 0x80000000);
}

static UINT32 lookup_inverse_root(const model1_t *m, UINT32 which)
{
   const UINT32 arg      = m->state.inverse_root;
   const UINT32 value    = m->copro_tables[0xC000 | (0x2000 ^ (((arg >> 10) & 0x3FFE) | which))];
   const UINT32 exponent = ((value >> 23) + 0x3F - ((arg >> 24) & 0x7F)) & 0xFF;

   return ((value & 0x807FFFFF) | (exponent << 23)) & (which ? 0xFFFFFFFF : 0x7FFFFFFF);
}

/* The TGP goes through the RAM with four addresses. They may count up by 4, which is what a point
 * of a table has. */
static UINT32 *next_word(model1_t *m, UINT32 which)
{
   UINT32 *address = &m->state.copro_addresses[which];
   UINT32 *word    = &m->copro_ram[*address & (COPRO_RAM_SIZE / 4 - 1)];

   *address       += (*address & 0x40000) ? 4 : 1;
   return word;
}

static UINT32 copro_read_io(void *object, UINT32 addr)
{
   model1_t *m = (model1_t*)object;

   if (addr & 0x8000)
      return m->copro_data_mask ? m->copro_data[((m->state.data_bank & ~0x7FFFu) | (addr & 0x7FFF)) & m->copro_data_mask] : 0;
   switch (addr)
   {
      case 0x00:
      case 0x08:
      case 0x10:
      case 0x18:
         return m->state.copro_addresses[addr >> 3];
      case 0x01:
      case 0x09:
      case 0x11:
      case 0x19:
         return *next_word(m, addr >> 3);
      case 0x20:
      case 0x21:
      case 0x22:
      case 0x23:
         return lookup_sincos(m, addr & 3);
      case 0x24:
      case 0x25:
      case 0x26:
      case 0x27:
         return lookup_arctan(m);
      case 0x28:
      case 0x29:
         return lookup_inverse(m, addr & 1);
      case 0x2A:
      case 0x2B:
         return lookup_inverse_root(m, addr & 1);
      default:
         return 0;
   }
}

static void copro_write_io(void *object, UINT32 addr, UINT32 data)
{
   model1_t *m       = (model1_t*)object;
   model1_state_t *s = &m->state;

   switch (addr)
   {
      case 0x00:
      case 0x08:
      case 0x10:
      case 0x18:
         s->copro_addresses[addr >> 3] = data;
         break;
      case 0x01:
      case 0x09:
      case 0x11:
      case 0x19:
         *next_word(m, addr >> 3)      = data;
         break;
      case 0x20:
      case 0x21:
      case 0x22:
      case 0x23:
         s->sincos                     = data;
         break;
      case 0x24:
      case 0x25:
      case 0x26:
      case 0x27:
         s->arctan[addr & 3]           = data;
         break;
      case 0x28:
      case 0x29:
         s->inverse                    = data;
         break;
      case 0x2A:
      case 0x2B:
         s->inverse_root               = data;
         break;
      case 0x2E:
         s->data_bank                  = data;
         break;
      default:
         break;
   }
}

static UINT32 copro_read_data(void *object, UINT32 addr)
{
   return addr == 0x100 ? fifo_read((model1_t*)object, TO_COPRO) : 0;
}

static void copro_write_data(void *object, UINT32 addr, UINT32 data)
{
   if (addr == 0x400)
      fifo_write((model1_t*)object, FROM_COPRO, data);
}

static UINT32 copro_read_port(void *object, UINT32 port)
{
   (void)object;
   (void)port;
   return 0;
}

static void copro_write_port(void *object, UINT32 port, UINT32 data)
{
   (void)object;
   (void)port;
   (void)data;
}

/* The V60's side. Its bus has 16 bits, so that a word is two accesses, the lower half first. */
static void next_copro_address(model1_t *m)
{
   if (m->state.copro_address & 0x8000)
      m->state.copro_address++;
}

static UINT16 read_copro(model1_t *m, UINT32 addr)
{
   model1_state_t *s = &m->state;
   const bool upper  = (addr & 2) != 0;
   UINT32 word;

   switch (addr & 0xFE0000)
   {
      case 0xD00000:
         return s->copro_address;
      case 0xD20000:
         word         = m->copro_ram[s->copro_address & (COPRO_RAM_SIZE / 4 - 1)];
         if (upper)
            next_copro_address(m);
         return (UINT16)(upper ? word >> 16 : word);
      case 0xD80000:
         if (!upper)
            s->fifo_read = fifo_read(m, FROM_COPRO);
         return (UINT16)(upper ? s->fifo_read >> 16 : s->fifo_read);
      default:                        /* with DC0000, what the FIFOs are like: always ready */
         return 0xFFFF;
   }
}

static void write_copro(model1_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   model1_state_t *s   = &m->state;
   const unsigned half = (addr >> 1) & 1;

   switch (addr & 0xFE0000)
   {
      case 0xD00000:
         s->copro_address    = (UINT16)COMBINE(s->copro_address, data, mask);
         break;
      case 0xD20000:
         s->copro_word[half] = (UINT16)COMBINE(s->copro_word[half], data, mask);
         if (half)
         {
            m->copro_ram[s->copro_address & (COPRO_RAM_SIZE / 4 - 1)] = s->copro_word[0] | ((UINT32)s->copro_word[1] << 16);
            next_copro_address(m);
         }
         break;
      case 0xD80000:
         if (half)
         {
            s->fifo_write    = (s->fifo_write & 0xFFFF) | (data << 16);
            fifo_write(m, TO_COPRO, s->fifo_write);
         }
         else
            s->fifo_write    = (s->fifo_write & 0xFFFF0000) | (data & 0xFFFF);
         break;
      default:
         break;
   }
}

/******************************************************************************
 Memory
******************************************************************************/

/* The tilemaps have red in the lowest bits. Without bit 15 a colour is half as bright. */
static void update_colour(model1_t *m, unsigned index)
{
   const UINT32 colour  = m->palette_ram[index];
   const unsigned shift = (colour & 0x8000) ? 0 : 1;
   const UINT32 red     = colour & 31, green = (colour >> 5) & 31, blue = (colour >> 10) & 31;

   m->palette[index]    = 0xFF000000 | ((red << 3 | red >> 2) >> shift) | ((green << 3 | green >> 2) >> shift << 8)
      | ((blue << 3 | blue >> 2) >> shift << 16);
}

static INLINE void write_word(UINT16 *word, UINT32 data, UINT32 mask)
{
   *word = (UINT16)COMBINE(*word, data, mask);
}

static UINT16 read_control(model1_t *m, UINT32 addr)
{
   switch (addr & 0xFFFFE)
   {
      case 0x2:
         return 0xFF00 | m->state.irq_mask;
      case 0xC:
      case 0xE:
         return read_timer(m, (addr >> 1) & 1);
      default:
         return 0xFFFF;
   }
}

static void write_control(model1_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   switch (addr & 0xFFFFE)
   {
      case 0x0:
         if (mask & 0xFF)
            write_irq_control(m, (UINT8)data);
         break;
      case 0x2:
         if (mask & 0xFF)
         {
            m->state.irq_mask = (UINT8)data;
            check_uart(m);
         }
         break;
      case 0x4:                       /* which ROM, and its bank. No game has more than one of the others. */
         if ((mask & 0xFF) && (data & 15) == 1)
            set_bank(m, (data >> 4) & 7);
         break;
      case 0x6:
         write_word(&m->state.timer_mode, data, mask);
         break;
      case 0x8:
      case 0xA:
         write_timer(m, (addr >> 1) & 1, data, mask);
         break;
      default:
         break;
   }
}

static UINT16 read16(void *object, UINT32 addr)
{
   model1_t *m      = (model1_t*)object;
   const UINT8 *rom = NULL;

   addr &= 0xFFFFFE;
   switch (addr >> 20)
   {
      case 0x0:
      case 0x2:
         rom = &m->program[addr];
         break;
      case 0x1:
         rom = &m->main_data[(size_t)m->state.bank * MB + (addr & 0xFFFFF)];
         break;
      case 0x4:
         if (addr < 0x400000 + BACKUP_SIZE)
            return m->backup_ram[(addr & 0xFFFF) / 2];
         break;
      case 0x5:
         if (addr < 0x500000 + RAM_SIZE)
            return m->ram[(addr & 0x3FFFF) / 2];
         break;
      case 0x6:
         if (addr < 0x600000 + 2 * LIST_SIZE)
            return m->lists[(addr >> 16) & 1][(addr & 0xFFFF) / 2];
         if ((addr & 0xFFFFC) == 0x80000)
            return model1_geometry_read(m->geometry, (addr >> 1) & 1);
         break;
      case 0x7:
         if (addr < 0x700000 + TILE_RAM_SIZE)
            return m->tile_ram[(addr & 0xFFFF) / 2];
         if (addr >= 0x780000)
            return m->char_ram[(addr & 0x7FFFF) / 2];
         break;
      case 0x9:
         if (addr < 0x900000 + PALETTE_SIZE)
            return m->palette_ram[(addr & 0x3FFF) / 2];
         if (addr >= 0x910000 && addr < 0x910000 + TABLES_SIZE)
            return m->colour_tables[(addr & 0xFFFF) / 2];
         break;
      case 0xB:
         if (!m->game.netboard_present)
            break;
         if (addr < 0xB00000 + MODEL1_COMM_RAM)
            return (UINT16)(m->comm.state.ram[addr & 0xFFF] | (m->comm.state.ram[(addr & 0xFFF) + 1] << 8));
         if ((addr & 0xFFFFC) == 0x01000)
            return 0xFF00 | model1_comm_read(&m->comm, (addr >> 1) & 1);
         break;
      case 0xC:                       /* these are at the lower half of the bus */
         if (addr < 0xC00000 + 2 * IO_RAM_SIZE)
            return 0xFF00 | m->io_ram[(addr & 0xFFF) / 2];
         if ((addr & 0xFFFFC) == 0x40000)
            return 0xFF00 | uart_read(&m->uart, (addr >> 1) & 1);
         break;
      case 0xD:
         return read_copro(m, addr);
      case 0xE:
         return read_control(m, addr);
      case 0xF:
         if (addr >= 0xF80000)
            rom = &m->boot[addr & 0x7FFFF];
         break;
      default:
         break;
   }
   return rom ? (UINT16)(rom[0] | (rom[1] << 8)) : 0xFFFF;
}

static void write_bus(model1_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   UINT16 *word;
   UINT32 index;
   UINT16 before;

   addr &= 0xFFFFFE;
   switch (addr >> 20)
   {
      case 0x4:
         if (addr < 0x400000 + BACKUP_SIZE)
            write_word(&m->backup_ram[(addr & 0xFFFF) / 2], data, mask);
         break;
      case 0x5:
         if (addr < 0x500000 + RAM_SIZE)
            write_word(&m->ram[(addr & 0x3FFFF) / 2], data, mask);
         break;
      case 0x6:
         if (addr < 0x600000 + 2 * LIST_SIZE)
            write_word(&m->lists[(addr >> 16) & 1][(addr & 0xFFFF) / 2], data, mask);
         else if ((addr & 0xFFFFC) == 0x80000)
            model1_geometry_write(m->geometry, (addr >> 1) & 1, (UINT16)data, (UINT16)mask);
         break;
      case 0x7:
         if (addr >= 0x780000)
         {
            index  = (addr & 0x7FFFF) / 2;
            word   = &m->char_ram[index];
            before = *word;
            write_word(word, data, mask);
            if (*word != before)
               model2_tilemap_wrote_pattern(&m->tilemap, index);
         }
         else if (addr < 0x700000 + TILE_RAM_SIZE)
         {
            index  = (addr & 0xFFFF) / 2;
            word   = &m->tile_ram[index];
            before = *word;
            write_word(word, data, mask);
            if (*word != before)
               model2_tilemap_wrote_tile(&m->tilemap, index);
         }
         break;
      case 0x9:
         if (addr < 0x900000 + PALETTE_SIZE)
         {
            index  = (addr & 0x3FFF) / 2;
            word   = &m->palette_ram[index];
            before = *word;
            write_word(word, data, mask);
            if (*word != before && index < ARRAY_SIZE(m->palette))
            {
               update_colour(m, index);
               model2_tilemap_wrote_colour(&m->tilemap, index);
            }
         }
         else if (addr >= 0x910000 && addr < 0x910000 + TABLES_SIZE)
            write_word(&m->colour_tables[(addr & 0xFFFF) / 2], data, mask);
         break;
      case 0xB:
         if (!m->game.netboard_present)
            break;
         if (addr < 0xB00000 + MODEL1_COMM_RAM)
         {
            if (mask & 0xFF)
               m->comm.state.ram[addr & 0xFFF]       = (UINT8)data;
            if (mask & 0xFF00)
               m->comm.state.ram[(addr & 0xFFF) + 1] = (UINT8)(data >> 8);
         }
         else if ((addr & 0xFFFFC) == 0x01000 && (mask & 0xFF))
            model1_comm_write(&m->comm, (addr >> 1) & 1, (UINT8)data);
         break;
      case 0xC:
         if (!(mask & 0xFF))
            break;
         if (addr < 0xC00000 + 2 * IO_RAM_SIZE)
            m->io_ram[(addr & 0xFFF) / 2] = (UINT8)data;
         else if ((addr & 0xFFFFC) == 0x40000)
         {
            uart_write(&m->uart, (addr >> 1) & 1, (UINT8)data);
            check_uart(m);
         }
         break;
      case 0xD:
         write_copro(m, addr, data, mask);
         break;
      case 0xE:
         write_control(m, addr, data, mask);
         break;
      default:
         break;
   }
}

/* Whether read16() only reads memory there, which nothing but the V60 changes while it runs */
static bool is_steady(void *object, UINT32 addr)
{
   (void)object;
   switch (addr >> 20)
   {
      case 0x0:
      case 0x1:
      case 0x2:
      case 0x4:
      case 0x5:
      case 0x7:
      case 0x9:
         return true;
      case 0x6:
         return addr < 0x600000 + 2 * LIST_SIZE;
      case 0xC:
         return addr < 0xC00000 + 2 * IO_RAM_SIZE;
      case 0xF:
         return addr >= 0xF80000;
      default:
         return false;
   }
}

static UINT8 read8(void *object, UINT32 addr)
{
   return (UINT8)(read16(object, addr) >> ((addr & 1) * 8));
}

static void write8(void *object, UINT32 addr, UINT8 data)
{
   const unsigned shift = (addr & 1) * 8;

   write_bus((model1_t*)object, addr, (UINT32)data << shift, 0xFFu << shift);
}

static void write16(void *object, UINT32 addr, UINT16 data)
{
   write_bus((model1_t*)object, addr, data, 0xFFFF);
}

static UINT8 io_read8(void *object, UINT32 addr)
{
   return (UINT8)(read_copro((model1_t*)object, addr) >> ((addr & 1) * 8));
}

static UINT16 io_read16(void *object, UINT32 addr)
{
   return read_copro((model1_t*)object, addr);
}

static void io_write8(void *object, UINT32 addr, UINT8 data)
{
   const unsigned shift = (addr & 1) * 8;

   write_copro((model1_t*)object, addr, (UINT32)data << shift, 0xFFu << shift);
}

static void io_write16(void *object, UINT32 addr, UINT16 data)
{
   write_copro((model1_t*)object, addr, data, 0xFFFF);
}

/******************************************************************************
 Controls
******************************************************************************/

enum controls
{
   CONTROLS_OTHER = 0,                /* a car, or a joystick for each player */
   CONTROLS_WING_WAR,
   CONTROLS_STAR_WARS,
   CONTROLS_NET_MERC
};

static bool is_game(const model1_t *m, const char *name)
{
   return !strcmp(m->game.name, name) || !strcmp(m->game.parent, name);
}

static INLINE UINT8 pressed(const input_t *input, unsigned bit)
{
   return (UINT8)(input->value ? 1u << bit : 0);
}

/* A pedal or lever is never all the way at 0, which games take for one that is not plugged in */
static UINT8 at_least_1(const input_t *input)
{
   return (UINT8)(input->value > 1 ? input->value : 1);
}

/* The lever stays where the buttons have moved it to, until its axis does something */
#define THROTTLE_STEP  5
#define THROTTLE_NOISE 4

static int read_throttle(model1_t *m)
{
   model1_state_t *s  = &m->state;
   const inputs_t *in = m->inputs;
   const int axis     = in->throttle.value;
   int throttle       = s->throttle;

   if (in->throttle_up.value || in->throttle_down.value)
   {
      throttle           += in->throttle_up.value ? THROTTLE_STEP : 0;
      throttle           -= in->throttle_down.value ? THROTTLE_STEP : 0;
      s->throttle_axis    = (UINT8)axis;
      s->throttle_follows = false;
   }
   else if (s->throttle_follows || abs(axis - s->throttle_axis) > THROTTLE_NOISE)
   {
      throttle            = axis;
      s->throttle_follows = true;
   }
   s->throttle            = (UINT8)(throttle < 0 ? 0 : throttle > 255 ? 255 : throttle);
   return s->throttle;
}

static void read_flight(model1_t *m, UINT8 *analog, UINT8 *buttons)
{
   const inputs_t *in = m->inputs;
   const int x        = in->analog_joy_x.value;
   const int y        = in->analog_joy_y.value;

   switch (m->controls)
   {
      case CONTROLS_NET_MERC:         /* what is in the hand of the player */
         analog[0]    = (UINT8)x;
         analog[1]    = 0x80;
         analog[2]    = (UINT8)(0xFF - y);
         buttons[1]  |= pressed(&in->analog_joy_trigger1, 0) | pressed(&in->analog_joy_trigger2, 1) | pressed(&in->analog_joy_event1, 2);
         break;
      case CONTROLS_STAR_WARS:        /* the pilot, and the gunner behind */
         analog[0]    = (UINT8)(227 - x * 200 / 255);
         analog[1]    = (UINT8)(27 + y * 200 / 255);
         analog[2]    = (UINT8)(200 - read_throttle(m) * 172 / 255);
         analog[4]    = (UINT8)(227 - in->analog_joy2_x.value * 200 / 255);
         analog[5]    = (UINT8)(27 + in->analog_joy2_y.value * 200 / 255);
         buttons[0]  |= pressed(&in->start[1], 5);
         buttons[1]  |= pressed(&in->analog_joy_trigger1, 0) | pressed(&in->analog_joy_trigger2, 1) | pressed(&in->analog_joy_event1, 4)
            | pressed(&in->analog_joy2_trigger1, 2) | pressed(&in->analog_joy2_trigger2, 3);
         break;
      default:
         analog[0]    = (UINT8)(0xFF - x);
         analog[1]    = (UINT8)y;
         analog[2]    = (UINT8)MAX(read_throttle(m), 1);
         buttons[0]  |= pressed(&in->flight_view[0], 5) | pressed(&in->flight_view[1], 6) | pressed(&in->flight_view[2], 7);
         buttons[1]  |= pressed(&in->flight_view[3], 0) | pressed(&in->analog_joy_trigger1, 4) | pressed(&in->analog_joy_trigger2, 5)
            | pressed(&in->analog_joy_event1, 6);
         break;
   }
}

static void read_controls(model1_t *m)
{
   const inputs_t *in = m->inputs;
   UINT8 *analog      = &m->io_ram[IO_ANALOG];
   UINT8 buttons[3]   = { 0, 0, 0 };
   int i;

   if (!in)
      return;
   memset(analog, 0, 8);
   buttons[0] = pressed(&in->coin[0], 0) | pressed(&in->coin[1], 1) | pressed(&in->test[0], 2) | pressed(&in->service[0], 3)
      | pressed(&in->start[0], 4);
   if (m->game.inputs & GAME_INPUT_FIGHTING)
   {
      buttons[0] |= pressed(&in->start[1], 5);
      for (i = 0; i < 2; i++)
         buttons[1 + i] = pressed(&in->punch[i], 0) | pressed(&in->kick[i], 1) | pressed(&in->guard[i], 2) | pressed(&in->down[i], 4)
            | pressed(&in->up[i], 5) | pressed(&in->right[i], 6) | pressed(&in->left[i], 7);
   }
   if (m->game.inputs & GAME_INPUT_VEHICLE)
   {
      analog[0]   = (UINT8)in->steering.value;
      analog[1]   = at_least_1(&in->accelerator);
      analog[2]   = at_least_1(&in->brake);
      buttons[0] |= pressed(&in->vr[0], 5) | pressed(&in->vr[1], 6) | pressed(&in->vr[2], 7);
      buttons[1] |= pressed(&in->vr[3], 0) | pressed(&in->gear_shift_down, 4) | pressed(&in->gear_shift_up, 5);
   }
   if (m->game.inputs & GAME_INPUT_ANALOG_JOYSTICK)
      read_flight(m, analog, buttons);
   for (i = 0; i < 3; i++)
      m->io_ram[IO_BUTTONS + i] = (UINT8)~buttons[i];
}

/* What the program of the I/O board does. It takes some time to start, which the sound board
 * needs as well: Virtua Fighter has something to say to that right after this one is there. */
static void run_io_board(model1_t *m)
{
   const bool is_there    = !m->state.io_board_boot;

   read_controls(m);
   if (m->outputs)
      m->outputs->values[OUTPUT_RAW_LAMPS] = is_there ? m->io_ram[IO_LAMPS] : 0;
   if (!is_there)
      m->state.io_board_boot--;
   else
      m->io_ram[IO_COMMAND] = 0;      /* there is one to say hello and one for the settings, which are here already */
   m->io_ram[IO_READY]    = is_there ? IO_IS_READY : 0;
}

/******************************************************************************
 A frame
******************************************************************************/

/* The CPU that is behind is the next one to run */
static void run_line(model1_t *m)
{
   model1_state_t *s = &m->state;
   int i;

   s->line_end      += LINE_TIME;
   for (;;)
   {
      const bool main_ready  = !s->halted[MODEL1_MAIN] && s->time[MODEL1_MAIN] < s->line_end;
      const bool copro_ready = !s->halted[MODEL1_COPRO] && s->time[MODEL1_COPRO] < s->line_end;
      const bool is_main     = main_ready && (!copro_ready || s->time[MODEL1_MAIN] <= s->time[MODEL1_COPRO]);
      const int cpu          = is_main ? MODEL1_MAIN : MODEL1_COPRO;
      const int cycle        = is_main ? MAIN_CYCLE : TGP_CYCLE;
      INT64 end              = s->line_end;
      int cycles, ran;

      if (!main_ready && !copro_ready)
         break;
      if (main_ready && copro_ready && end > s->time[cpu ^ 1] + AHEAD)
         end        = s->time[cpu ^ 1] + AHEAD;
      cycles        = (int)((end - s->time[cpu] + cycle - 1) / cycle);
      if (cycles < 1)
         cycles     = 1;
      m->running    = cpu;
      ran           = is_main ? v60_run(cycles) : mb86233_run(&m->copro, cycles);
      m->running    = MODEL1_NUM_CPUS;
      s->time[cpu] += (INT64)(ran > 0 ? ran : 1) * cycle;
   }

   /* One that waits has nothing to do */
   for (i = 0; i < MODEL1_NUM_CPUS; i++)
      if (s->halted[i] && s->time[i] < s->line_end)
         s->time[i] = s->line_end;
   run_timers(m, LINE_CYCLES);
   s->uart_time    += LINE_TIME;
   uart_run(&m->uart, s->uart_time / UART_CLOCK);
   s->uart_time    %= UART_CLOCK;
}

/* The screen is that at the end of the vertical blank */
static void draw_layers(model1_t *m, bool skip_render)
{
   int first, last;
   unsigned line;

   model2_layers_begin(&m->layers);
   for (line = 0; line < MODEL1_HEIGHT; line++)
      model2_layers_draw_line(&m->layers, &m->tilemap, line, m->render3d != NULL);
   if (m->render3d)
   {
      /* What of the 3D is in front of all is only seen where the tilemaps are dark. They get holes
       * there, so that it can be drawn along with the rest, before them. */
      model1_geometry_make_holes(m->geometry, MODEL2_LAYER_ROW(&m->layers, 1, 0), TILEGEN_WIDTH, &first, &last);
      if (first <= last)
      {
         model2_layers_change(&m->layers, 1, first, last);
         model2_tilemap_forget(&m->tilemap);
      }
   }
   else if (!skip_render)
   {
      UINT32 *picture = MODEL2_LAYER_ROW(&m->layers, 0, 0);

      model1_geometry_draw(m->geometry, MODEL1_BELOW, picture, TILEGEN_WIDTH);
      model2_layers_join(&m->layers);
      model1_geometry_draw(m->geometry, MODEL1_ABOVE, picture, TILEGEN_WIDTH);
      model2_tilemap_forget(&m->tilemap);
   }
   model2_layers_end(&m->layers);
}

void model1_render_frame(model1_t *m)
{
   const UINT64 start  = timing_ticks();
   render2d_t *layers  = m->render2d;

   if (layers && m->layers.buffers[0].used)
   {
      render2d_attach_draw_buffers(layers, &m->layers.buffers[0], m->render3d ? &m->layers.buffers[1] : NULL);
      render2d_set_wide_background(layers, m->render3d && config_get_bool(m->config, "WideBackground", false));
      if (m->render3d)
         model2_render_begin(m->render3d);
      render2d_pre_render_frame(layers);
      render2d_render_frame_bottom(layers);
      if (m->render3d)
      {
         model2_render_draw(m->render3d);
         render2d_render_frame_top(layers);
      }
      super_aa_draw(m->super_aa);
   }
   if (layers)
      video_end_frame();
   m->timings.render   = timing_ticks() - start;
}

static unsigned build_polygons(void *object, const model2_vertex_t **vertices, bool *changed)
{
   return model1_geometry_build((model1_geometry_t*)object, vertices, changed);
}

static void set_extension(void *object, int pixels)
{
   model1_geometry_set_extension((model1_geometry_t*)object, pixels);
}

void model1_attach_renderers(model1_t *m, render2d_t *render2d, void *render3d, super_aa_t *super_aa)
{
   m->render2d         = render2d;
   m->render3d         = render3d;
   m->super_aa         = super_aa;
   model2_tilemap_forget(&m->tilemap);
   if (render3d)
   {
      model2_polygons_t polygons;

      polygons.object        = m->geometry;
      polygons.build         = build_polygons;
      polygons.set_extension = set_extension;
      model2_render_attach(render3d, &polygons, &m->tables);
   }
}

static void run_sound(model1_t *m, INT16 *audio, unsigned audio_frames)
{
   const int volume = config_get_int(m->config, "SoundVolume", 0);
   const bool flip  = config_get_bool(m->config, "FlipStereo", false);

   /* Set when content is loaded. Without it the frame is silent. */
   if (!m->sound || !config_get_bool(m->config, "EmulateSound", false))
      memset(audio, 0, audio_frames * 2 * sizeof(*audio));
   else if (m->dsb)
   {
      dsb_run_frame(m->dsb, m->music, (int)audio_frames, config_get_int(m->config, "MusicVolume", 0));
      model1_sound_mixer_run_frame(m->sound_mixer, m->sound, m->music, audio, audio_frames, volume, flip);
   }
   else
      model1_sound_run_frame(m->sound, audio, NULL, audio_frames, volume, flip);
}

void model1_audio_rate(const model1_t *m, unsigned *rate, unsigned *part)
{
   *rate = m->sound && !m->dsb ? MODEL1_SOUND_RATE : 44100;
   *part = m->sound && !m->dsb ? MODEL1_SOUND_RATE_PART : 1;
}

void model1_run_frame(model1_t *m, bool skip_render, INT16 *audio, unsigned audio_frames)
{
   model1_state_t *s  = &m->state;
   const UINT64 start = timing_ticks();

   run_io_board(m);
   for (s->line = 0; s->line < LINES; s->line++)
   {
      if (s->line == MODEL1_HEIGHT)
      {
         model1_geometry_vblank(m->geometry, s->frame);
         request_irq(m, IRQ_VBLANK);
         if (m->game.netboard_present)
            model1_comm_run(&m->comm);
      }
      run_line(m);
   }
   m->timings.ppc   = timing_ticks() - start;
   model1_geometry_run(m->geometry, s->frame);
   s->frame++;
   draw_layers(m, skip_render);
   if (!skip_render)
      model1_render_frame(m);
   run_sound(m, audio, audio_frames);
   m->timings.frame = timing_ticks() - start;
}

/******************************************************************************
 States
******************************************************************************/

void model1_save_state(model1_t *m, blockfile_t *file)
{
   blockfile_new_block(file, "Model 1", "");
   blockfile_write(file, m->memory, STATE_SIZE);
   blockfile_write(file, &m->state, sizeof(m->state));
   v60_save_state(file, "Model 1 V60");
   mb86233_save_state(&m->copro, file, "Model 1 TGP");
   model1_geometry_save_state(m->geometry, file);
   uart_save_state(&m->uart, file, "UART");
   if (m->game.netboard_present)
      model1_comm_save_state(&m->comm, file);
   if (m->sound)
      model1_sound_save_state(m->sound, file);
   if (m->dsb)
   {
      dsb_save_state(m->dsb, file);
      model1_sound_mixer_save_state(m->sound_mixer, file, "Model 1 Sound Mixer");
   }
}

void model1_load_state(model1_t *m, blockfile_t *file)
{
   model1_state_t *s = &m->state;
   unsigned i;

   if (!blockfile_find_block(file, "Model 1"))
   {
      ErrorLog("Unable to load Model 1 state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, m->memory, STATE_SIZE);
   blockfile_read(file, s, sizeof(*s));
   for (i = 0; i < 2; i++)
   {
      s->fifos[i].first &= MODEL1_FIFO_SIZE - 1;
      if (s->fifos[i].count > MODEL1_FIFO_SIZE)
         s->fifos[i].count = 0;
   }
   s->irq_taken     &= 7;
   v60_load_state(file, "Model 1 V60");
   mb86233_load_state(&m->copro, file, "Model 1 TGP");
   model1_geometry_load_state(m->geometry, file);
   uart_load_state(&m->uart, file, "UART");
   if (m->game.netboard_present)
      model1_comm_load_state(&m->comm, file);
   if (m->sound)
      model1_sound_load_state(m->sound, file);
   if (m->dsb)
   {
      dsb_load_state(m->dsb, file);
      model1_sound_mixer_load_state(m->sound_mixer, file, "Model 1 Sound Mixer");
   }
   set_bank(m, s->bank);
   for (i = 0; i < ARRAY_SIZE(m->palette); i++)
      update_colour(m, i);
   model2_tilemap_forget(&m->tilemap);

   /* The frame that is shown */
   model1_geometry_show(m->geometry, s->frame - 1);
   draw_layers(m, false);
}

void model1_save_nvram(model1_t *m, blockfile_t *file)
{
   blockfile_new_block(file, "Model 1 NVRAM", "");
   blockfile_write(file, m->backup_ram, BACKUP_SIZE);
   blockfile_write(file, &m->io_ram[IO_EEPROM], IO_EEPROM_SIZE);
}

void model1_load_nvram(model1_t *m, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Model 1 NVRAM"))
   {
      ErrorLog("Unable to load Model 1 NVRAM. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, m->backup_ram, BACKUP_SIZE);
   blockfile_read(file, &m->io_ram[IO_EEPROM], IO_EEPROM_SIZE);
}

void model1_get_eeprom(const model1_t *m, UINT16 *words)
{
   unsigned i;

   for (i = 0; i < MODEL1_EEPROM_WORDS; i++)
      words[i] = (UINT16)(m->io_ram[IO_EEPROM + 2 * i] | (m->io_ram[IO_EEPROM + 2 * i + 1] << 8));
}

void model1_set_eeprom(model1_t *m, const UINT16 *words)
{
   unsigned i;

   for (i = 0; i < MODEL1_EEPROM_WORDS; i++)
   {
      m->io_ram[IO_EEPROM + 2 * i]     = (UINT8)words[i];
      m->io_ram[IO_EEPROM + 2 * i + 1] = (UINT8)(words[i] >> 8);
   }
}

/* Virtua Fighter takes other contents than this for its records */
void model1_clear_nvram(model1_t *m)
{
   memset(m->backup_ram, 0xFF, BACKUP_SIZE);
   if (m->has_nvram)
      memcpy(m->backup_ram, m->default_nvram, BACKUP_SIZE);
   memset(&m->io_ram[IO_EEPROM], 0xFF, IO_EEPROM_SIZE);
}

/******************************************************************************
 The machine
******************************************************************************/

/* NetMerc has a tracker for the head: x, y and z, and three angles of 1 / 8192. This is somebody
 * who looks ahead. */
static void set_headset(model1_t *m)
{
   static const UINT16 pose[6] = { 0, 0, 0, 12868, 25736, 12868 };
   int i;

   for (i = 0; i < 6; i++)
   {
      m->io_ram[IO_HEADSET + 2 * i]     = (UINT8)pose[i];
      m->io_ram[IO_HEADSET + 2 * i + 1] = (UINT8)(pose[i] >> 8);
   }
}

void model1_reset(model1_t *m)
{
   model1_state_t *s = &m->state;

   memset(s, 0, sizeof(*s));
   s->irq_mask       = 0xFF;
   s->io_board_boot  = IO_BOARD_FRAMES;
   m->running        = MODEL1_NUM_CPUS;
   memset(m->copro_ram, 0, COPRO_RAM_SIZE);
   if (m->controls == CONTROLS_NET_MERC)
      set_headset(m);
   v60_set_irq(false);
   v60_reset();
   set_bank(m, 0);
   mb86233_reset(&m->copro);
   model1_geometry_reset(m->geometry);
   uart_reset(&m->uart);
   model1_comm_connect(&m->comm, m->game.netboard_present ? model1_comm_family(m->game.name, m->game.parent) : NULL,
         config_get_bool(m->config, "Network", false) ? config_get_unsigned(m->config, "NetworkCabinets", 1) : 1);
   model1_comm_reset(&m->comm);
   if (m->sound)
      model1_sound_reset(m->sound);
   if (m->dsb)
   {
      dsb_reset(m->dsb);
      model1_sound_mixer_reset(m->sound_mixer);
   }
   model2_tilemap_forget(&m->tilemap);
}

/* A byte for the sound board, in the frame that it runs next */
static void send_to_sound(void *object, UINT8 data)
{
   model1_t *m = (model1_t*)object;

   if (m->sound)
      model1_sound_write(m->sound, data, (UINT32)(((m->state.line * 2 + 1) << 15) / LINES));
}

/* and what it answers. The MPEG board hears it as well. */
static void receive_from_sound(void *object, UINT8 data)
{
   model1_t *m = (model1_t*)object;

   uart_receive(&m->uart, data);
   if (m->dsb)
      dsb_send_command(m->dsb, data, model1_sound_time(m->sound));
}

static void *take(UINT8 **memory, size_t size)
{
   UINT8 *data = *memory;

   *memory    += size;
   return data;
}

static bool allocate_memory(model1_t *m)
{
   UINT8 *next = (UINT8*)calloc(1, MEMORY_SIZE);

   if (!next)
   {
      ErrorLog("Insufficient memory for the Model 1 (needs %d MB).", MEMORY_SIZE / MB);
      return false;
   }
   m->memory        = next;
   m->backup_ram    = (UINT16*)take(&next, BACKUP_SIZE);
   m->ram           = (UINT16*)take(&next, RAM_SIZE);
   m->lists[0]      = (UINT16*)take(&next, LIST_SIZE);
   m->lists[1]      = (UINT16*)take(&next, LIST_SIZE);
   m->tile_ram      = (UINT16*)take(&next, TILE_RAM_SIZE);
   m->char_ram      = (UINT16*)take(&next, CHAR_RAM_SIZE);
   m->palette_ram   = (UINT16*)take(&next, PALETTE_SIZE);
   m->colour_tables = (UINT16*)take(&next, TABLES_SIZE);
   m->copro_ram     = (UINT32*)take(&next, COPRO_RAM_SIZE);
   m->io_ram        = (UINT8*)take(&next, IO_RAM_SIZE);
   m->program       = (UINT8*)take(&next, PROGRAM_SIZE);
   m->boot          = (UINT8*)take(&next, BOOT_SIZE);
   m->main_data     = (UINT8*)take(&next, DATA_SIZE);
   m->copro_program = (UINT32*)take(&next, COPRO_PROGRAM);
   m->copro_tables  = (UINT32*)take(&next, COPRO_TABLES);
   m->copro_data    = (UINT32*)take(&next, COPRO_DATA);
   m->polygon_rom   = (UINT32*)take(&next, POLYGON_SIZE);
   m->sound_rom     = (UINT8*)take(&next, SOUND_SIZE);
   m->sample_rom    = (UINT8*)take(&next, 2 * PCM_SIZE);
   m->default_nvram = (UINT8*)take(&next, BACKUP_SIZE);
   return true;
}

static bool load_roms(model1_t *m, rom_set_t *roms)
{
   const size_t data = rom_set_region_size(roms, "copro_data");
   UINT32 words;

   memset(m->program, 0xFF, PROGRAM_SIZE);
   memset(m->boot, 0xFF, BOOT_SIZE);
   memset(m->main_data, 0xFF, DATA_SIZE);
   m->has_nvram      = rom_set_region_size(roms, "default_nvram") != 0;
   for (words = 1; words * 4 < data && words < COPRO_DATA / 4; )
      words        <<= 1;
   m->copro_data_mask = data ? words - 1 : 0;
   return rom_set_load_region(roms, "rom_low", m->program, MB, 1, false)
       && rom_set_load_region(roms, "rom_main", m->program + PROGRAM_UPPER, MB, 1, false)
       && rom_set_load_region(roms, "rom_data", m->main_data, DATA_SIZE, 1, false)
       && rom_set_load_region(roms, "rom_boot", m->boot, BOOT_SIZE, 1, true)
       && rom_set_load_region(roms, "tgp_program", m->copro_program, COPRO_PROGRAM, 4, true)
       && rom_set_load_region(roms, "copro_tables", m->copro_tables, COPRO_TABLES, 4, true)
       && rom_set_load_region(roms, "polygons", m->polygon_rom, POLYGON_SIZE, 4, true)
       && rom_set_load_region(roms, "copro_data", m->copro_data, COPRO_DATA, 4, false)
       && rom_set_load_region(roms, "default_nvram", m->default_nvram, BACKUP_SIZE, 2, false);
}

/* The board for MPEG music that Star Wars Arcade has, as games of the Model 3 */
static bool init_music(model1_t *m, rom_set_t *roms)
{
   if (!rom_set_region_size(roms, "mpeg_program") || strcmp(m->game.mpeg_board, "DSB1"))
      return true;
   if (     !(m->music_rom = (UINT8*)calloc(1, DSB_MPEG_ROM_SIZE + MUSIC_PROGRAM_SIZE))
         || !(m->sound_mixer = (model1_sound_mixer_t*)malloc(sizeof(*m->sound_mixer)))
         || !rom_set_load_region(roms, "mpeg_music", m->music_rom, DSB_MPEG_ROM_SIZE, 1, false)
         || !rom_set_load_region(roms, "mpeg_program", m->music_rom + DSB_MPEG_ROM_SIZE, MUSIC_PROGRAM_SIZE, 1, false))
      return false;
   model1_sound_mixer_init(m->sound_mixer);
   m->dsb = dsb_create(DSB_TYPE_1, m->music_rom + DSB_MPEG_ROM_SIZE, m->music_rom, config_get_bool(m->config, "EmulateDSB", false));
   return m->dsb != NULL;
}

static bool init_sound(model1_t *m, rom_set_t *roms)
{
   if (!rom_set_region_size(roms, "sound_program"))
      return true;
   if (     !rom_set_load_region(roms, "sound_program", m->sound_rom, SOUND_SIZE, 2, false)
         || !rom_set_load_region(roms, "mpcm1", m->sample_rom, PCM_SIZE, 1, false)
         || !rom_set_load_region(roms, "mpcm2", m->sample_rom + PCM_SIZE, PCM_SIZE, 1, false)
         || !(m->sound = (model1_sound_t*)malloc(sizeof(*m->sound))))
      return false;
   model1_sound_init(m->sound, m->sound_rom, m->sample_rom, m->sample_rom + PCM_SIZE, m, receive_from_sound);
   return init_music(m, roms);
}

static bool init_video(model1_t *m)
{
   model1_memory_t memory;
   unsigned i;

   memory.lists[0]      = m->lists[0];
   memory.lists[1]      = m->lists[1];
   memory.palette_ram   = m->palette_ram;
   memory.colour_tables = m->colour_tables;
   memory.polygon_rom   = m->polygon_rom;
   m->geometry          = model1_geometry_new(&memory);
   if (!m->geometry)
   {
      ErrorLog("Insufficient memory for the video of the Model 1.");
      return false;
   }
   m->tilemap.tile_ram  = m->tile_ram;
   m->tilemap.char_ram  = m->char_ram;
   m->tilemap.palette   = m->palette;
   m->tilemap.tile_mask = 0x3FFF;
   for (i = 0; i < ARRAY_SIZE(m->palette); i++)
      update_colour(m, i);
   /* The renderer of the Model 2 looks up what colours are, 64 levels of 1024. Here they are all
    * that there can be. */
   model1_geometry_colours(m->tables.colours[0]);
   return true;
}

bool model1_is_for(const game_t *game)
{
   return !strcmp(game->stepping, "1");
}

bool model1_load(model1_t *m, const game_t *game, rom_set_t *roms)
{
   m->game          = *game;
   m->controls      = !(game->inputs & GAME_INPUT_ANALOG_JOYSTICK) ? CONTROLS_OTHER : is_game(m, "wingwar") ? CONTROLS_WING_WAR
      : is_game(m, "netmerc") ? CONTROLS_NET_MERC : CONTROLS_STAR_WARS;
   if (!allocate_memory(m) || !load_roms(m, roms) || !init_video(m) || !init_sound(m, roms))
      return false;

   bus_init(&m->bus, m);
   m->bus.read8       = read8;
   m->bus.read16      = read16;
   m->bus.write8      = write8;
   m->bus.write16     = write16;
   bus_init(&m->io_bus, m);
   m->io_bus.read8    = io_read8;
   m->io_bus.read16   = io_read16;
   m->io_bus.write8   = io_write8;
   m->io_bus.write16  = io_write16;
   v60_init(&m->bus, &m->io_bus, take_irq, m);
   v60_skip_idle(is_steady);
   v60_set_fetch_region(0x000000, MB, m->program);
   v60_set_fetch_region(0x200000, MB, m->program + PROGRAM_UPPER);
   v60_set_fetch_region(0xF80000, BOOT_SIZE, m->boot);
   m->copro_ports.object     = m;
   m->copro_ports.read_io    = copro_read_io;
   m->copro_ports.write_io   = copro_write_io;
   m->copro_ports.read_port  = copro_read_port;
   m->copro_ports.write_port = copro_write_port;
   m->copro_ports.read_data  = copro_read_data;
   m->copro_ports.write_data = copro_write_data;
   mb86233_init(&m->copro, &m->copro_ports, m->copro_program, COPRO_PROGRAM / 4);
   uart_init(&m->uart, m, send_to_sound, check_uart);
   memset(m->io_ram, 0xFF, IO_RAM_SIZE);
   model1_clear_nvram(m);

   InfoLog("Title:          %s%s%s%s", game->title, *game->version ? " (" : "", game->version, *game->version ? ")" : "");
   InfoLog("ROM Set:        %s", game->name);
   InfoLog("Developer:      %s", game->manufacturer);
   InfoLog("Year:           %u", game->year);
   InfoLog("Hardware:       Model 1");
   if (m->dsb)
      InfoLog("Extra Hardware: Digital Sound Board (Type 1)");
   return true;
}

model1_t *model1_create(const config_t *config)
{
   model1_t *m = (model1_t*)calloc(1, sizeof(*m));

   if (!m)
      return NULL;
   m->config   = config;
   m->running  = MODEL1_NUM_CPUS;
   return m;
}

void model1_free(model1_t *m)
{
   if (!m)
      return;
   net_ring_disconnect();
   free(m->sound);
   free(m->sound_mixer);
   free(m->dsb);
   free(m->music_rom);
   model1_geometry_free(m->geometry);
   free(m->memory);
   free(m);
}
