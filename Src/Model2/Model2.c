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
 * Model2.c
 *
 * The Sega Model 2: see Model2.h.
 *
 * What the i960 sees:
 *
 *    00000000  program ROM
 *    00200000  RAM
 *    00500000  work RAM
 *    00800000  the geometry engine
 *    00880000  the coprocessor
 *    00900000  buffer RAM, with the display list
 *    00980000  control of these, and the frame that is shown
 *    00E00000  how long each area has to wait
 *    00E80000  interrupts
 *    00F00000  timers
 *    01000000  tilemaps
 *    01800000  palette and colour tables
 *    01A00000  communication board
 *    01C00000  controls, on the first Model 2 through an I/O board
 *    01C80000  the link to the sound board
 *    01D00000  backup RAM
 *    01D80000  protection, if the game has some
 *    02000000  data ROM, the second half at 06000000 too
 *    10000000  the rasterizer
 *    11600000  a frame buffer to draw to
 *    12000000  textures
 *    12800000  their brightness
 */

#include <stdlib.h>
#include <string.h>

#include <features/features_cpu.h>
#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Model2.h"
#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "OSD/libretro/net_link.h"
#include "OSD/libretro/net_packet.h"
#include "OSD/Video.h"
#include "OSD/libretro/CoreOptionsTypes.h"

/* 1.25 ns each */
#define MAIN_CYCLE      32            /* 25 MHz */
#define TGP_CYCLE       48            /* 50 / 3 MHz */
#define SHARC_CYCLE     25            /* 32 MHz */
#define TGPX4_CYCLE     40            /* 20 MHz */
#define UART_CLOCK      1600          /* 500 kHz */
#define LINE_TIME       32800         /* 656 pixels at 16 MHz */
#define LINES           424
#define AHEAD           (64 * MAIN_CYCLE)   /* how far a CPU may get ahead of the other */

#define WAIT_CYCLES     3             /* for each wait that is set, as measured */
#define END_OF_LIST     0x07800F0F    /* a command of the geometry engine */
#define IO_BOARD_FRAMES 30
#define DRIVE_COMMAND   0x11          /* in the RAM of the I/O board, which passes it on */

#define KB              1024
#define MB              (1024 * 1024)
#define RAM_SIZE        (256 * KB)
#define WORK_RAM_SIZE   MB
#define BUFFER_RAM_SIZE (128 * KB)
#define COPRO_RAM_SIZE  (16 * KB)
#define TEXTURE_SIZE    (2 * MB)
#define SECURITY_SIZE   (64 * KB)
#define FRAME_SIZE      (512 * KB)
#define TILE_RAM_SIZE   (64 * KB)
#define CHAR_RAM_SIZE   (512 * KB)
#define PALETTE_SIZE    (16 * KB)
#define TABLES_SIZE     (48 * KB)
#define LUMA_SIZE       (32 * KB)
#define IO_RAM_SIZE     (2 * KB)
/* so much of the memory is part of the state */
#define STATE_SIZE      (RAM_SIZE + WORK_RAM_SIZE + BUFFER_RAM_SIZE + COPRO_RAM_SIZE + 2 * TEXTURE_SIZE + SECURITY_SIZE \
      + 2 * FRAME_SIZE + TILE_RAM_SIZE + CHAR_RAM_SIZE + PALETTE_SIZE + TABLES_SIZE + LUMA_SIZE + IO_RAM_SIZE + BACKUP_SIZE)
#define BACKUP_SIZE     (16 * KB)
#define PROGRAM_SIZE    (2 * MB)
#define DATA_SIZE       (32 * MB)
#define COPRO_TABLES    (256 * KB)
#define COPRO_DATA      (8 * MB)
#define POLYGON_SIZE    (32 * MB)
#define TEXTURE_ROM     (16 * MB)
#define SOUND_SIZE      (512 * KB)
#define SAMPLE_SIZE     (16 * MB)
#define PCM_SIZE        (4 * MB)      /* of samples for each chip of the first sound board */
#define PROTECTION_SIZE (2 * MB)
#define MUSIC_PROGRAM_SIZE (128 * KB)
#define MEMORY_SIZE     (STATE_SIZE + PROGRAM_SIZE + DATA_SIZE + COPRO_TABLES + COPRO_DATA + POLYGON_SIZE + TEXTURE_ROM \
      + SOUND_SIZE + SAMPLE_SIZE)

#define IO_EEPROM       0x100         /* in the RAM of the I/O board, 80 bytes of it are kept */
#define IO_EEPROM_SIZE  0x80

#define IRQ_VBLANK      0x001
#define IRQ_TIMER       0x004         /* and the next three bits */
#define IRQ_SOUND       0x400

/* Which FIFO */
#define TO_COPRO        0
#define FROM_COPRO      1

enum protection
{
   PROTECTION_NONE = 0,
   PROTECTION_5881,                   /* Sega's chip that decrypts */
   PROTECTION_0229,                   /* and one that decompresses: Dead or Alive */
   PROTECTION_MAXX,                   /* Daytona USA To The MAXX */
   PROTECTION_GTX                     /* Daytona USA GTX 2004 */
};

/******************************************************************************
 Memory
******************************************************************************/

#define COMBINE(old, data, mask) (((old) & ~(mask)) | ((data) & (mask)))

/* 16-bit words behind the 32-bit bus, the lower half first */
static INLINE UINT32 read_pair(const UINT16 *words)
{
   return words[0] | ((UINT32)words[1] << 16);
}

static INLINE void write_pair(UINT16 *words, UINT32 data, UINT32 mask)
{
   words[0] = (UINT16)COMBINE(words[0], data, mask);
   words[1] = (UINT16)COMBINE(words[1], data >> 16, mask >> 16);
}

/******************************************************************************
 Time
******************************************************************************/

/* The host's, only for the timing overlay */
static UINT64 timing_ticks(void)
{
   return g_options.timing_overlay ? (UINT64)cpu_features_get_perf_counter() : 0;
}

/* A CPU's, with what it has run now */
static INT64 time_of(const model2_t *m, int cpu)
{
   INT64 time = m->state.time[cpu];

   if (m->running == cpu)
   {
      if (cpu == MODEL2_MAIN)
         time += (INT64)i960_ran(&m->main_cpu) * MAIN_CYCLE;
      else if (m->sharc)
         time += (INT64)sharc_ran(m->sharc) * SHARC_CYCLE;
      else if (m->tgpx4)
         time += (INT64)mb86235_ran(m->tgpx4) * TGPX4_CYCLE;
      else
         time += (INT64)mb86233_ran(&m->copro) * TGP_CYCLE;
   }
   return time;
}

/******************************************************************************
 Interrupts and timers
******************************************************************************/

/* The four lines of the i960 */
static const UINT32 irq_lines[4] = { IRQ_VBLANK, 0x002, 0x3FC, 0xC00 };

static void update_irqs(model2_t *m)
{
   int i;

   for (i = 0; i < 4; i++)
      i960_set_irq(&m->main_cpu, i, (m->state.irq_requests & irq_lines[i]) != 0);
}

static void request_irq(model2_t *m, UINT32 irq)
{
   if (!(m->state.irq_enable & irq))
      return;
   m->state.irq_requests |= irq;
   update_irqs(m);
}

/* Lines have a level: one that has other requests than those that are acknowledged
 * interrupts once more */
static void acknowledge_irqs(model2_t *m, UINT32 keep)
{
   const UINT32 before    = m->state.irq_requests;
   int i;

   m->state.irq_requests &= keep;
   for (i = 0; i < 4; i++)
      if ((before & ~m->state.irq_requests & irq_lines[i]) && (m->state.irq_requests & irq_lines[i]))
         i960_set_irq(&m->main_cpu, i, false);
   update_irqs(m);
}

/* The link to the sound board interrupts as long as it can send or has received */
static void check_uart(void *object)
{
   model2_t *m = (model2_t*)object;

   if (uart_can_send(&m->uart) || uart_has_received(&m->uart))
      request_irq(m, IRQ_SOUND);
}

static void expire_timer(model2_t *m, int timer)
{
   request_irq(m, (UINT32)IRQ_TIMER << timer);
   m->state.timer_value[timer] = 0xFFFFF;
   m->state.timer_runs[timer]  = false;
}

static UINT32 read_timer(model2_t *m, int timer)
{
   model2_state_t *s = &m->state;

   if (s->timer_runs[timer])
   {
      const INT64 elapsed = (time_of(m, MODEL2_MAIN) - s->timer_start[timer]) / MAIN_CYCLE;

      if (elapsed >= (INT64)s->timer_count[timer])
         return 0xFFFFF;
      s->timer_value[timer] = s->timer_count[timer] - (UINT32)elapsed;
   }
   return s->timer_value[timer];
}

static void write_timer(model2_t *m, int timer, UINT32 data, UINT32 mask)
{
   model2_state_t *s     = &m->state;

   s->timer_value[timer] = COMBINE(s->timer_value[timer], data, mask);
   s->timer_count[timer] = s->timer_value[timer];
   s->timer_start[timer] = time_of(m, MODEL2_MAIN);
   s->timer_runs[timer]  = true;
   /* Over Rev stops timers so, with their interrupts off for a moment */
   if (!s->timer_count[timer])
      expire_timer(m, timer);
}

static void run_timers(model2_t *m)
{
   model2_state_t *s = &m->state;
   int i;

   for (i = 0; i < 4; i++)
      if (s->timer_runs[i] && s->time[MODEL2_MAIN] - s->timer_start[i] >= (INT64)s->timer_count[i] * MAIN_CYCLE)
         expire_timer(m, i);
}

/******************************************************************************
 The coprocessor
******************************************************************************/

/* One that has been waiting goes on at the time of the other */
static void wake(model2_t *m, int cpu, int by)
{
   const INT64 now       = time_of(m, by);

   m->state.halted[cpu]  = false;
   if (m->state.time[cpu] < now)
      m->state.time[cpu] = now;
   /* The SHARC does not wait itself, so that it may have been given a whole line. The i960
    * has to go on right away: Last Bronx waits for an answer to each command. */
   if (m->sharc && m->running == MODEL2_COPRO)
      sharc_end_run(m->sharc);
}

/* The SHARC has two pins to know whether there is something for it, or room */
static INLINE void update_pins(model2_t *m)
{
   if (!m->sharc)
      return;
   sharc_set_flag(m->sharc, 0, !m->state.fifos[TO_COPRO].count);
   sharc_set_flag(m->sharc, 1, m->state.fifos[FROM_COPRO].count >= m->fifo_words);
}

static INLINE UINT32 fifo_read(model2_t *m, int which)
{
   model2_fifo_t *fifo = &m->state.fifos[which];
   const int reader    = which == TO_COPRO ? MODEL2_COPRO : MODEL2_MAIN;
   UINT32 word;

   if (!fifo->count)
   {
      if (reader == MODEL2_COPRO && m->sharc)
         return 0;
      if (reader == MODEL2_COPRO && m->tgpx4)
         mb86235_stall(m->tgpx4);
      else if (reader == MODEL2_COPRO)
         mb86233_stall(&m->copro);
      else
         i960_stall(&m->main_cpu);
      fifo->reader_waits      = true;
      m->state.halted[reader] = true;
      return 0;
   }
   word        = fifo->words[fifo->first];
   fifo->first = (fifo->first + 1) & (MODEL2_FIFO_SIZE - 1);
   if (--fifo->count == m->fifo_words && fifo->writer_waits)
   {
      fifo->writer_waits = false;
      wake(m, reader ^ 1, reader);
   }
   update_pins(m);
   return word;
}

static INLINE void fifo_write(model2_t *m, int which, UINT32 word)
{
   model2_fifo_t *fifo = &m->state.fifos[which];
   const int writer    = which == TO_COPRO ? MODEL2_MAIN : MODEL2_COPRO;

   if (fifo->count >= MODEL2_FIFO_SIZE)
      return;
   fifo->words[(fifo->first + fifo->count++) & (MODEL2_FIFO_SIZE - 1)] = word;
   if (fifo->count > m->fifo_words)
   {
      if (!fifo->writer_waits && (writer == MODEL2_MAIN || !m->sharc))
      {
         fifo->writer_waits      = true;
         m->state.halted[writer] = true;
         if (writer == MODEL2_COPRO && m->tgpx4)
            mb86235_end_run(m->tgpx4);
         else if (writer == MODEL2_COPRO)
            mb86233_end_run(&m->copro);
      }
   }
   else if (fifo->reader_waits)
   {
      fifo->reader_waits = false;
      wake(m, writer ^ 1, writer);
   }
   update_pins(m);
}

/* Bit 31 is set for the program to be written */
static void write_copro_control(model2_t *m, UINT32 data, UINT32 mask)
{
   model2_state_t *s = &m->state;

   if ((data ^ s->copro_control) == 0x80000000)
   {
      if (data & 0x80000000)
      {
         s->copro_count = 0;
         /* The TGPx4 goes on */
         if (!m->tgpx4)
            s->copro_held = true;
         if (m->sharc)
            sharc_set_halt(m->sharc, true);
      }
      else
      {
         const INT64 now = time_of(m, MODEL2_MAIN);

         s->copro_held   = false;
         if (m->sharc)
            sharc_set_halt(m->sharc, false);
         else if (!m->tgpx4)
            mb86233_reset(&m->copro);
         if (s->time[MODEL2_COPRO] < now)
            s->time[MODEL2_COPRO] = now;
      }
   }
   s->copro_control = COMBINE(s->copro_control, data, mask);
}

static INLINE void write_copro(model2_t *m, UINT32 data)
{
   if (!(m->state.copro_control & 0x80000000))
      fifo_write(m, TO_COPRO, data);
   else if (m->sharc)
      sharc_write_host_dma(m->sharc, m->state.copro_count++, data & 0xFFFF);
   else if (m->tgpx4)
      m->tgpx4->state.program[m->state.copro_count++ & (MB86235_PROGRAM_WORDS - 1)] = data;
   else
      m->copro_program[m->state.copro_count++ & (COPRO_RAM_SIZE / 4 - 1)] = data;
}

static UINT32 lookup_sincos(const model2_t *m, UINT32 which)
{
   const UINT32 angle = m->state.sincos + which * 0x4000;
   UINT32 index       = angle & 0x3FFF;

   if (angle & 0x4000)
      index           = index ? 0x4000 - index : 0x3FFF;
   return m->copro_tables[index] ^ ((angle & 0x8000) << 16);
}

static UINT32 lookup_arctan(const model2_t *m)
{
   const UINT32 *arg   = m->state.arctan;
   const bool minus_x  = (arg[0] >> 31) != 0;
   const bool minus_y  = (arg[1] >> 31) != 0;
   const bool steep    = (arg[0] & 0x7FFFFFFF) <= (arg[1] & 0x7FFFFFFF);
   const UINT32 shift  = (0x88 - (arg[3] >> 23)) & 0xFF;
   UINT32 index        = shift <= 0x17 ? ((arg[3] & 0x7FFFFF) | 0x800000) >> shift : 0;
   UINT32 angle;

   if (index == 0x4000)
      index            = 0x3FFF;
   angle               = m->copro_tables[(index | 0x4000) & 0xFFFF];
   if (minus_x ^ minus_y ^ steep)
      angle          >>= 16;
   if (steep)
      angle           += 0x4000;
   if (steep ? minus_y : minus_x)
      angle           += 0x8000;
   return angle & 0xFFFF;
}

static UINT32 lookup_inverse(const model2_t *m, UINT32 which)
{
   const UINT32 arg      = m->state.inverse;
   const UINT32 value    = m->copro_tables[0x8000 | ((arg >> 9) & 0x3FFE) | which];
   const UINT32 exponent = ((value >> 23) + 0x7F - ((arg >> 23) & 0xFF)) & 0xFF;

   return (value & 0x007FFFFF) | (exponent << 23) | (which ? arg & 0x80000000 : 0);
}

static UINT32 lookup_inverse_root(const model2_t *m, UINT32 which)
{
   const UINT32 arg      = m->state.inverse_root;
   const UINT32 value    = m->copro_tables[0xC000 | (0x2000 ^ (((arg >> 10) & 0x3FFE) | which))];
   const UINT32 exponent = ((value >> 23) + 0x3F - ((arg >> 24) & 0x7F)) & 0xFF;

   return (value & (which ? 0x807FFFFF : 0x007FFFFF)) | ((exponent << 23) & (which ? 0xFFFFFFFF : 0x7FFFFFFF));
}

static UINT32 copro_read_io(void *object, UINT32 addr)
{
   model2_t *m       = (model2_t*)object;
   const UINT32 bank = m->state.copro_bank;

   /* A window to other memory hides the tables */
   if (bank & 0xC00000)
   {
      if (bank & 0x800000)
         return m->copro_data[((bank & 0xFF0000) | addr) & (COPRO_DATA / 4 - 1)];
      return m->buffer_ram[addr & (BUFFER_RAM_SIZE / 4 - 1)];
   }
   switch (addr)
   {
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
   model2_t *m       = (model2_t*)object;
   model2_state_t *s = &m->state;

   if (s->copro_bank & 0xC00000)
   {
      if (s->copro_bank & 0x400000)
         m->buffer_ram[addr & (BUFFER_RAM_SIZE / 4 - 1)] = data;
      return;
   }
   switch (addr)
   {
      case 0x20:
      case 0x21:
      case 0x22:
      case 0x23:
         s->sincos            = data;
         break;
      case 0x24:
      case 0x25:
      case 0x26:
      case 0x27:
         s->arctan[addr & 3]  = data;
         m->copro.inputs[0]   = (s->arctan[0] & 0x7FFFFFFF) <= (s->arctan[1] & 0x7FFFFFFF);
         break;
      case 0x28:
      case 0x29:
         s->inverse           = data;
         break;
      case 0x2A:
      case 0x2B:
         s->inverse_root      = data;
         break;
      default:
         break;
   }
}

static UINT32 copro_read_port(void *object, UINT32 port)
{
   return port == 1 ? fifo_read((model2_t*)object, TO_COPRO) : 0;
}

static void copro_write_port(void *object, UINT32 port, UINT32 data)
{
   model2_t *m = (model2_t*)object;

   if (port == 2)
      fifo_write(m, FROM_COPRO, data);
   else if (port == 3)
      m->state.copro_bank = data;
}

/* The data memory of the SHARC, outside of the chip */
static UINT32 sharc_read(void *object, UINT32 addr)
{
   model2_t *m = (model2_t*)object;

   if (addr < 0x00400000 || addr >= 0x01E00000)
      return 0;
   if (addr < 0x00C00000)
      return fifo_read(m, TO_COPRO);
   if (addr >= 0x01C00000)
      return m->copro_data[addr & (COPRO_DATA / 4 - 1)];
   return addr >= 0x01400000 ? m->buffer_ram[addr & (BUFFER_RAM_SIZE / 4 - 1)] : 0;
}

static void sharc_write(void *object, UINT32 addr, UINT32 data)
{
   model2_t *m = (model2_t*)object;

   if (addr >= 0x00C00000 && addr < 0x01400000)
      fifo_write(m, FROM_COPRO, data);
   else if (addr >= 0x01400000 && addr < 0x01C00000)
      m->buffer_ram[addr & (BUFFER_RAM_SIZE / 4 - 1)] = data;
}

/* And what is around the TGPx4 */
static UINT32 tgpx4_read(void *object, UINT32 addr)
{
   const model2_t *m = (const model2_t*)object;

   if (addr >= 0x400000 && addr < 0x800000)
      return m->buffer_ram[addr & (BUFFER_RAM_SIZE / 4 - 1)];
   return addr >= 0x800000 && addr < 0xA00000 ? m->copro_data[addr & (COPRO_DATA / 4 - 1)] : 0;
}

static void tgpx4_write(void *object, UINT32 addr, UINT32 data)
{
   if (addr >= 0x400000 && addr < 0x800000)
      ((model2_t*)object)->buffer_ram[addr & (BUFFER_RAM_SIZE / 4 - 1)] = data;
}

static UINT32 tgpx4_read_fifo(void *object)
{
   return fifo_read((model2_t*)object, TO_COPRO);
}

static void tgpx4_write_fifo(void *object, UINT32 data)
{
   fifo_write((model2_t*)object, FROM_COPRO, data);
}

static UINT32 tgpx4_test_fifos(void *object)
{
   const model2_t *m   = (const model2_t*)object;
   const UINT32 input  = m->state.fifos[TO_COPRO].count;
   const UINT32 output = m->state.fifos[FROM_COPRO].count;

   return (input ? 0 : MB86235_INPUT_EMPTY) | (input >= m->fifo_words ? MB86235_INPUT_FULL : 0)
      | (output ? 0 : MB86235_OUTPUT_EMPTY) | (output >= m->fifo_words ? MB86235_OUTPUT_FULL : 0);
}

static void tgpx4_clear_fifos(void *object, bool input, bool output)
{
   model2_t *m = (model2_t*)object;
   int i;

   for (i = 0; i < 2; i++)
   {
      model2_fifo_t *fifo = &m->state.fifos[i];

      if (!(i == TO_COPRO ? input : output))
         continue;
      fifo->count           = 0;
      if (fifo->writer_waits)
      {
         fifo->writer_waits = false;
         wake(m, i == TO_COPRO ? MODEL2_MAIN : MODEL2_COPRO, MODEL2_COPRO);
      }
   }
}

/******************************************************************************
 The geometry engine
******************************************************************************/

static INLINE void write_display_list(model2_t *m, UINT32 data)
{
   m->buffer_ram[(m->state.geo_write / 4) & (BUFFER_RAM_SIZE / 4 - 1)] = data;
   m->state.geo_write += 4;
}

static void write_geometry(model2_t *m, UINT32 addr, UINT32 data)
{
   if (addr < 0x1000)
   {
      const UINT32 function = (addr >> 4) & 0x3F;

      if (addr < 0x400 && ((addr & 15) == 4 || (addr & 15) == 8))
         return;                      /* how many words a function has: for the program of the 2B */
      if (data & 0x80000000)
         write_display_list(m, (data & 0x800FFFFF) | (function << 23));
      else if (!(addr & 15))
      {
         /* The eye, if there is more than one: Sega Rally has some on its car selection */
         const UINT32 eye = (addr & 0xC00) && function == 1 ? ((addr >> 10) & 3) << 29 : 0;

         write_display_list(m, (data & 0x000FFFFF) | (function << 23) | eye);
      }
   }
   else if (addr == 0x1008)
      m->state.geo_write = data & 0xFFFFF;
   else if (addr == 0x3008)
      m->state.geo_read  = data & 0xFFFFF;
}

/******************************************************************************
 Palette
******************************************************************************/

/* The colours of the tilemaps are looked up at the brightness 40 */
static void update_colour(model2_t *m, unsigned index)
{
   const UINT32 colour   = m->palette_ram[index];
   const UINT16 *tables  = m->colour_tables;
   const UINT32 red      = m->gamma[tables[0x0040 + ((colour & 31) << 8)] & 0xFF];
   const UINT32 green    = m->gamma[tables[0x2040 + (((colour >> 5) & 31) << 8)] & 0xFF];
   const UINT32 blue     = m->gamma[tables[0x4040 + (((colour >> 10) & 31) << 8)] & 0xFF];

   const UINT32 pixel    = 0xFF000000 | (blue << 16) | (green << 8) | red;

   if (m->palette[index] != pixel)
   {
      m->palette[index]  = pixel;
      model2_tilemap_wrote_colour(&m->tilemap, index);
   }
}

static void write_palette(model2_t *m, UINT32 index, UINT32 data, UINT32 mask)
{
   UINT16 *words       = &m->palette_ram[index];
   const UINT32 before = read_pair(words);

   write_pair(words, data, mask);
   if (read_pair(words) == before)
      return;
   if (index < 0x1000)
   {
      update_colour(m, index);
      update_colour(m, index + 1);
   }
   else if (index < 0x1000 + MODEL2_COLOURS)
   {
      m->colour_changed[index - 0x1000]     = true;
      m->colour_changed[index - 0x1000 + 1] = true;
      m->colours_changed                    = true;
   }
}

/* The memory of the tilemaps */
static void write_tilemap(model2_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   const bool is_pattern = (addr & 0x80000) != 0;
   const UINT32 index    = (is_pattern ? addr & 0x7FFFF : addr & 0xFFFF) / 2;
   UINT16 *words         = is_pattern ? &m->char_ram[index] : &m->tile_ram[index];
   const UINT32 before   = read_pair(words);

   write_pair(words, data, mask);
   if (read_pair(words) == before)
      return;
   if (is_pattern)
      model2_tilemap_wrote_pattern(&m->tilemap, index);
   else
      model2_tilemap_wrote_tile(&m->tilemap, index);
}

static void all_colours_changed(model2_t *m)
{
   memset(m->colour_changed, 1, sizeof(m->colour_changed));
   m->colours_changed  = true;
}

static void write_colour_table(model2_t *m, UINT32 index, UINT32 data, UINT32 mask)
{
   UINT16 *words       = &m->colour_tables[index];
   const UINT32 before = read_pair(words);

   write_pair(words, data, mask);
   if (read_pair(words) == before)
      return;
   if ((index & 0xFE) == 0x40)
      m->palette_changed = true;
   if ((index & 0xFF) < 64)
      all_colours_changed(m);
}

/******************************************************************************
 Controls

 The I/O chip has seven ports of 8 bits, two serial channels and eight analog
 inputs.
******************************************************************************/

static void set_lamps(model2_t *m, UINT8 lamps)
{
   if (m->outputs)
      m->outputs->values[OUTPUT_RAW_LAMPS] = lamps;
}

/* The motion board of the Manx TT is only asked whether it is there. It is slow to
 * start, which goes by the commands it gets. That of the skis then tells about its DIP
 * switches, or that somebody stands on them and that there is no error. */
static UINT8 read_slider(const model2_t *m)
{
   if (m->state.slider_commands < 20)
      return m->state.slider_commands < 10 ? 0xCF : 0xCE;
   if (m->skis)
      return m->state.ski_command == 1 ? 0xCF : 0xFF;
   return 0xCD;
}

/* The board of Rail Chase 2 that moves the seat: of the last command, which has a digit in
 * either half, it says that it has been done */
static UINT8 read_seat(const model2_t *m)
{
   static const UINT8 commands[4] = { 0x0E, 0x0D, 0x0B, 0x07 };
   const UINT8 command            = m->state.io_ports[4];
   UINT8 value                    = 0xFF;
   int i;

   for (i = 0; i < 4; i++)
      if (command == commands[i] || command == commands[i] << 4)
         value &= (UINT8)~(1 << i);
   return value;
}

static UINT8 read_io(model2_t *m, unsigned reg)
{
   model2_state_t *s = &m->state;

   if (reg < 7)
   {
      if (!(s->io_config & (1 << reg)))
         return s->io_ports[reg];
      switch (reg)
      {
         case 1:
            if (s->port_b_eeprom)
               return (UINT8)(0xD0 | (eeprom_read(&m->eeprom) & 1) << 5 | (m->buttons[0] & 15));
            return m->buttons[0];
         case 2:
            return m->buttons[1];
         case 3:
            if (m->drive && model2_drive_replies(m->drive))
               return model2_drive_read(m->drive);
            return m->slider ? read_slider(m) : m->seat ? read_seat(m) : m->buttons[2];
         default:                     /* 6 has DIP switches, all off */
            return 0xFF;
      }
   }
   switch (reg)
   {
      case 12:                        /* the light guns, a byte at a time */
         if (s->serial_mux < 8)
            return (UINT8)(m->guns[s->serial_mux >> 1] >> (s->serial_mux & 1) * 8);
         return 0xFC | m->guns_off_screen;
      case 13:                        /* the serial channels are ready */
         return 0x0C;
      case 15:
      {
         const UINT8 value = m->analog[s->adc_channel];

         s->adc_channel    = (s->adc_channel + 1) & 7;
         return value;
      }
      default:
         return 0xFF;
   }
}

static void write_io(model2_t *m, unsigned reg, UINT8 data)
{
   model2_state_t *s = &m->state;

   switch (reg)
   {
      case 0:
         s->port_b_eeprom = data & 1;
         eeprom_write(&m->eeprom, (data >> 6) & 1, (data >> 7) & 1, (data >> 5) & 1);
         break;
      case 4:
         if (s->slider_commands < 20)
            s->slider_commands++;
         if (data >> 4 == 0x0D)
            s->ski_command = data & 7;
         if (m->drive)
            model2_drive_write(m->drive, data);
         if (m->outputs)
            m->outputs->values[OUTPUT_RAW_DRIVE] = data;
         break;
      case 5:
         set_lamps(m, data);
         break;
      case 8:
         s->io_config   = data;
         break;
      case 10:
         s->serial_mux  = data;
         break;
      case 15:
         s->adc_channel = data & 7;
         break;
      default:
         break;
   }
   if (reg < 7)
      s->io_ports[reg] = data;
}

/* The I/O board of the first Model 2 has a CPU, which puts the controls into RAM */
static void run_io_board(model2_t *m)
{
   UINT8 *ram = m->io_ram;
   int i;

   memcpy(ram, m->analog, sizeof(m->analog));
   memcpy(&ram[0x08], m->buttons, sizeof(m->buttons));
   memset(&ram[0x0B], 0xFF, 4);       /* DIP switches, and buttons that no game has */
   set_lamps(m, ram[0x0F]);
   if (m->game.inputs & (GAME_INPUT_GUN1 | GAME_INPUT_GUN2))
   {
      for (i = 0; i < 8; i++)
         ram[0x80 + i] = (UINT8)(m->guns[i >> 1] >> (i & 1) * 8);
      ram[0x88]        = 0xFC | m->guns_off_screen;
   }
   if (m->state.io_board_boot)
   {
      m->state.io_board_boot--;
      ram[0x21]        = 0;
      return;
   }
   ram[0x20]           = 0;           /* a command is done as soon as it is there */
   ram[0x21]           = 0x40;
}

/******************************************************************************
 Protection
******************************************************************************/

static UINT16 read_encrypted(void *object, UINT32 addr)
{
   const model2_t *m = (const model2_t*)object;
   const UINT32 word = m->security_ram[(addr >> 1) & (SECURITY_SIZE / 4 - 1)] >> ((addr & 1) * 16);

   return (UINT16)((word << 8) | ((word >> 8) & 0xFF));
}

static UINT32 read_crypto(model2_t *m, UINT32 addr, UINT32 mask)
{
   UINT16 word;

   if (addr < 0x01D90000)
      return m->security_ram[(addr & 0xFFFF) / 4];
   if ((addr & 0xFFFF) != 0x0C || !(mask & 0xFFFF0000))
      return 0;                       /* it is not busy */
   if (m->state.crypto_first)
   {
      m->state.crypto_first = false;
      return 0;
   }
   word = crypto_decrypt(&m->crypto);
   return ((UINT32)(word & 0xFF) << 24) | ((UINT32)(word >> 8) << 16);
}

static void write_crypto(model2_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   if (addr < 0x01D90000)
   {
      UINT32 *word = &m->security_ram[(addr & 0xFFFF) / 4];

      *word        = COMBINE(*word, data, mask);
      return;
   }
   switch (addr & 0xFFFF)
   {
      case 0x08:
         if (mask & 0x0000FFFF)
            crypto_set_address_low(&m->crypto, (UINT16)data);
         if (mask & 0xFFFF0000)
            crypto_set_address_high(&m->crypto, 0);
         m->state.crypto_first = true;
         break;
      case 0x0C:
         if (mask & 0x0000FFFF)
            crypto_set_subkey(&m->crypto, (UINT16)data);
         break;
      default:
         break;
   }
}

/* The source of the decompressor is in 32 KB of RAM, whose last words are its registers */
#define SOURCE_WORDS 0x2000

static UINT32 read_decompressor(model2_t *m, UINT32 addr, UINT32 mask)
{
   UINT32 data = 0;

   if (addr >= 0x01D88000)
      return 0;
   if (addr == 0x01D87FF8)
   {
      if (mask & 0x0000FFFF)
         data  = decompressor_read(&m->decompressor, m->security_ram, SOURCE_WORDS - 1);
      if (mask & 0xFFFF0000)
         data |= (UINT32)decompressor_read(&m->decompressor, m->security_ram, SOURCE_WORDS - 1) << 16;
      return data;
   }
   if (addr == 0x01D8400C)
   {
      m->state.protection ^= 1;
      return m->state.protection ? 0xFFFF : 0xFFF0;
   }
   return m->security_ram[(addr & 0x7FFF) / 4];
}

static void write_decompressor(model2_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   if (addr >= 0x01D88000)
      return;
   if (addr == 0x01D87FF0)
      decompressor_set_source(&m->decompressor, data, mask);
   else if (addr == 0x01D87FF4)
   {
      if (mask & 0x0000FFFF)
         decompressor_write_table(&m->decompressor, false, (UINT16)data);
      if (mask & 0xFFFF0000)
         decompressor_write_table(&m->decompressor, true, (UINT16)(data >> 16));
   }
   else
   {
      UINT32 *word = &m->security_ram[(addr & 0x7FFF) / 4];

      *word        = COMBINE(*word, data, mask);
   }
}

/* Daytona USA To The MAXX */
static UINT32 read_maxx(model2_t *m, UINT32 addr, UINT32 mask)
{
   const UINT32 offset = addr & 0xFFFF;

   if (offset < 0x20 && mask == 0xFFFF0000)
   {
      m->state.protection = (m->state.protection + 1) & 15;
      return !m->state.protection ? 0x00070000 : (m->state.protection & 2) ? 0 : 0x00040000;
   }
   return m->program[(0x40000 + offset) / 4];
}

/* Daytona USA GTX 2004: which addresses are read selects what is there */
static UINT32 read_gtx(model2_t *m, UINT32 addr, UINT32 mask)
{
   UINT32 data = 0;
   int i;

   for (i = 0; i < 4; i++)
   {
      const UINT32 offset = (addr & 0xFFFFF) + (UINT32)i;

      if (!(mask & (0xFFu << (i * 8))))
         continue;
      if (offset == 0xFFFFC)
         m->state.protection = 2;
      else if (offset == 0xFF00C || offset == 0xF0003)
         m->state.protection = 0;
      else if (offset == 0xFF000)
         m->state.protection = 1;
      data |= (UINT32)(m->state.protection < 2 && m->protection_rom
            ? m->protection_rom[m->state.protection * MB + offset] : 0xFF) << (i * 8);
   }
   return data;
}

/******************************************************************************
 The address space of the i960

 Only what is not memory comes here, the rest is mapped. Addresses are those of
 words, and the mask has the bytes that are accessed.
******************************************************************************/

/* Whether a burst goes through memory there, and not all of it to the same port */
static bool is_burst(void *object, UINT32 addr)
{
   const bool is_b = ((const model2_t*)object)->board >= MODEL2_B;

   if (addr < 0x00900000)
      return addr < 0x00800000 || (!is_b && addr >= 0x00804000 && addr < 0x00884000);
   if (addr < 0x01200000)
      return addr < 0x00980000 || (addr >= 0x01000000 && ((addr & 0x80000) || !(addr & 0x40000)));
   if (addr >= 0x01A00000 && addr < 0x01A20000)
      return (addr & 0xFFFF) < MODEL2_COMM_RAM;
   return (addr >= 0x01800000 && addr < 0x0181C000) || (addr >= 0x01D00000 && addr < 0x01D04000)
      || (addr >= 0x02000000 && addr < 0x07000000) || (addr >= 0x11600000 && addr < 0x11700000)
      || (is_b ? addr >= 0x11000000 && addr < 0x11410000 : addr >= 0x12000000 && addr < 0x12820000);
}

/* The 2B and 2C have the memories of the textures elsewhere, and all bits of a word are
 * written at once */
static UINT32 *texture_word(model2_t *m, UINT32 addr)
{
   /* The 2B has half of the memory */
   return &m->texture_ram[(addr >> 21) & 1][(addr & (m->board == MODEL2_B ? TEXTURE_SIZE / 2 - 1 : TEXTURE_SIZE - 1)) / 4];
}

static UINT32 read_texture_memory(model2_t *m, UINT32 addr)
{
   if (m->board < MODEL2_B || addr >= 0x11410000)
      return 0;
   if (addr < 0x11400000)
      return *texture_word(m, addr);
   addr = (addr & 0xFFFC) / 2;
   return m->luma_ram[addr] | (UINT32)m->luma_ram[addr + 1] << 16;
}

static void write_luma(model2_t *m, unsigned index, UINT8 data)
{
   if (m->luma_ram[index] == data)
      return;
   m->luma_ram[index]      = data;
   m->tables.lumas_changed = true;
}

static void write_texture_memory(model2_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   if (m->board < MODEL2_B || addr >= 0x11410000)
      return;
   if (addr < 0x11400000)
   {
      UINT32 *word        = texture_word(m, addr);
      const UINT32 before = *word;

      *word               = COMBINE(before, data, mask);
      if (*word != before)
         m->tables.sheet_changed[(addr >> 21) & 1][(word - m->texture_ram[(addr >> 21) & 1]) / (MODEL2_ROW / 4)] = true;
      return;
   }
   addr = (addr & 0xFFFC) / 2;
   if (mask & 0x000000FF)
      write_luma(m, addr, (UINT8)data);
   if (mask & 0x00FF0000)
      write_luma(m, addr + 1, (UINT8)(data >> 16));
}

static UINT32 read_control(model2_t *m, UINT32 addr, UINT32 mask)
{
   model2_state_t *s = &m->state;

   switch (addr)
   {
      case 0x00980000:
         return s->copro_control;
      case 0x00980004:
         return s->fifos[FROM_COPRO].count ? 0 : 1;
      case 0x00980014:                /* the 2B and 2C: the program is there */
         return m->board >= MODEL2_B && !s->copro_count ? 0xFFFFFFFF : 0;
      case 0x009C0000:
      case 0x009C0004:
         return m->board == MODEL2_B && (mask & 0xFF) ? uart_read(&m->uart, (addr >> 2) & 1) : 0;
      case 0x0098000C:                /* which half of the buffer RAM games write to */
         return ((s->render_mode & 4 ? s->vblank_frame << 2 : s->vblank_frame << 1) & 4) | (s->video_control & 3);
      case 0x00980030:
         return 0x48415400;
      case 0x00980034:
         return 0x4F4B4100;
      case 0x00980038:
         return 0x4B415A00;
      case 0x0098003C:
         return 0x4B544D00;
      case 0x00E80000:
         return s->irq_requests;
      case 0x00E80004:
         return s->irq_enable;
      case 0x00F00000:
      case 0x00F00004:
      case 0x00F00008:
      case 0x00F0000C:
         return read_timer(m, (addr >> 2) & 3);
      default:
         if (addr >= 0x00E00000 && addr < 0x00E00000 + sizeof(s->waits))
         {
            UINT32 word;

            memcpy(&word, &s->waits[addr & 0x3F], sizeof(word));
            return word;
         }
         return 0;
   }
}

/* What neither the main CPU nor the coprocessor change unless the former writes something: which
 * buffer is written to, and the interrupts */
static bool is_steady(void *object, UINT32 addr)
{
   (void)object;
   return addr == 0x0098000C || addr == 0x00E80000;
}

static UINT32 read_word(model2_t *m, UINT32 addr, UINT32 mask)
{
   i960_t *cpu = &m->main_cpu;
   UINT32 data = 0;

   switch (addr >> 20)
   {
      case 0x002:
         return m->protection == PROTECTION_MAXX && (addr & 0xF0000) == 0x40000 ? read_maxx(m, addr, mask) : 0;
      case 0x008:
         if (addr >= 0x00884000 && addr < 0x00888000)
            return fifo_read(m, FROM_COPRO);
         if ((addr & 0x7FFFFF) < 0x4000)
            return (addr & 0x3FFF) == 0x2008 ? m->state.geo_write : (addr & 0x3FFF) == 0x3008 ? m->state.geo_read : 0;
         return (addr & 0x7FFFFF) < 0x8000 ? 0xFFFFFFFF : 0;
      case 0x009:
      case 0x00E:
      case 0x00F:
         return read_control(m, addr, mask);
      case 0x010:
      case 0x011:
         if (!(addr & 0xE0000))
            return read_pair(&m->tile_ram[(addr & 0xFFFF) / 2]);
         return (addr & 0x80000) ? read_pair(&m->char_ram[(addr & 0x7FFFF) / 2]) : 0;
      case 0x018:
         i960_wait(cpu, m->area_waits[MODEL2_AREA_PALETTE]);
         if ((addr & 0xFFFFF) < PALETTE_SIZE)
            return read_pair(&m->palette_ram[(addr & 0x3FFF) / 2]);
         if (addr >= 0x01810000 && addr < 0x01810000 + TABLES_SIZE)
            return read_pair(&m->colour_tables[(addr & 0xFFFF) / 2]);
         return 0;
      case 0x01A:
         i960_wait(cpu, m->area_waits[MODEL2_AREA_COMM]);
         if (addr >= 0x01A20000)
            return 0;
         addr &= 0xFFFF;
         if (addr < MODEL2_COMM_RAM)
         {
            const UINT8 *ram = &m->comm.state.ram[addr];

            return ram[0] | ((UINT32)ram[1] << 8) | ((UINT32)ram[2] << 16) | ((UINT32)ram[3] << 24);
         }
         if (addr != MODEL2_COMM_RAM)
            return 0;
         if (mask & 0x000000FF)
            data  = model2_comm_read(&m->comm, 0);
         if (mask & 0x00FF0000)
            data |= (UINT32)model2_comm_read(&m->comm, 1) << 16;
         return data;
      case 0x01C:
         if (addr >= 0x01C80000)
         {
            i960_wait(cpu, m->area_waits[MODEL2_AREA_SOUND]);
            if (addr != 0x01C80000)
               return 0;
            if (mask & 0x000000FF)
               data  = uart_read(&m->uart, 0);
            if (mask & 0x00FF0000)
               data |= (UINT32)uart_read(&m->uart, 1) << 16;
            return data;
         }
         i960_wait(cpu, m->area_waits[MODEL2_AREA_IO]);
         addr &= 0xFFFFF;
         if (m->board == MODEL2_ORIGINAL)
         {
            if (addr >= 0x1000)
               return 0;
            if (mask & 0x000000FF)
               data  = m->io_ram[addr / 2];
            if (mask & 0x00FF0000)
               data |= (UINT32)m->io_ram[addr / 2 + 1] << 16;
         }
         else if (addr < 0x20)
         {
            if (mask & 0x000000FF)
               data  = read_io(m, addr / 2);
            if (mask & 0x00FF0000)
               data |= (UINT32)read_io(m, addr / 2 + 1) << 16;
         }
         return data;
      case 0x01D:
         i960_wait(cpu, m->area_waits[addr < 0x01D80000 ? MODEL2_AREA_BACKUP : MODEL2_AREA_SECURITY]);
         if (m->protection == PROTECTION_0229 && addr >= 0x01D80000)
            return read_decompressor(m, addr, mask);
         return m->protection == PROTECTION_5881 && addr >= 0x01D80000 && addr < 0x01DA0000 ? read_crypto(m, addr, mask) : 0;
      case 0x02C:
         i960_wait(cpu, m->area_waits[MODEL2_AREA_DATA_ROM]);
         return read_gtx(m, addr, mask);
      case 0x100:
      case 0x101:
         return m->state.render_mode;
      case 0x104:
      case 0x105:
         return model2_video_num_polygons(m->video);
      case 0x110:
      case 0x111:
      case 0x112:
      case 0x113:
      case 0x114:
         return read_texture_memory(m, addr);
      case 0x116:
         return read_pair(&m->frame_buffer[(addr >> 19) & 1][(addr & 0x7FFFF) / 2]);
      case 0x120:
      case 0x121:
      case 0x122:
      case 0x123:
      case 0x124:
      case 0x125:
      case 0x126:
      case 0x127:
         if (m->board >= MODEL2_B)
            return 0;
         return m->texture_ram[(addr >> 22) & 1][(addr & (TEXTURE_SIZE - 1)) / 4];
      case 0x128:
         return addr < 0x12820000 && m->board < MODEL2_B ? m->luma_ram[(addr & 0x1FFFF) / 4] : 0;
      default:
         DebugLog("Model 2: %08X: no memory at %08X\n", m->main_cpu.pip, addr);
         return 0;
   }
}

static int wait_cycles(const model2_t *m, unsigned area)
{
   const UINT8 setting = m->state.waits[area];

   if (setting & 0x40)                /* DRAM */
      return 0;
   switch (setting & 0x3F)
   {
      case 0x02:
         return WAIT_CYCLES;
      case 0x04:
         return 2 * WAIT_CYCLES;
      case 0x08:
         return 3 * WAIT_CYCLES;
      case 0x10:
         return 4 * WAIT_CYCLES;
      default:
         return 0;
   }
}

static void update_waits(model2_t *m)
{
   i960_t *cpu                         = &m->main_cpu;

   i960_set_waits(cpu, 0x00000000, PROGRAM_SIZE, wait_cycles(m, 0x00));
   i960_set_waits(cpu, 0x00900000, 0x80000, wait_cycles(m, 0x04));
   i960_set_waits(cpu, 0x00500000, WORK_RAM_SIZE, wait_cycles(m, 0x08));
   i960_set_waits(cpu, 0x01D00000, BACKUP_SIZE, wait_cycles(m, 0x2C));
   i960_set_waits(cpu, 0x02000000, DATA_SIZE, wait_cycles(m, 0x34));
   i960_set_waits(cpu, 0x06000000, DATA_SIZE / 2, wait_cycles(m, 0x34));
   m->area_waits[MODEL2_AREA_PALETTE]  = wait_cycles(m, 0x1C);
   m->area_waits[MODEL2_AREA_COMM]     = wait_cycles(m, 0x20);
   m->area_waits[MODEL2_AREA_IO]       = wait_cycles(m, 0x24);
   m->area_waits[MODEL2_AREA_SOUND]    = wait_cycles(m, 0x28);
   m->area_waits[MODEL2_AREA_BACKUP]   = wait_cycles(m, 0x2C);
   m->area_waits[MODEL2_AREA_SECURITY] = wait_cycles(m, 0x30);
   m->area_waits[MODEL2_AREA_DATA_ROM] = wait_cycles(m, 0x34);
}

static void write_control(model2_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   model2_state_t *s = &m->state;

   switch (addr)
   {
      case 0x00980000:
         write_copro_control(m, data, mask);
         break;
      case 0x00980008:
         s->geo_control   = data;
         break;
      case 0x0098000C:
         s->video_control = COMBINE(s->video_control, data, mask);
         break;
      case 0x00E80000:
         acknowledge_irqs(m, data);
         break;
      case 0x00E80004:
         /* It takes a moment for one that is there already to come through: Virtua Cop 2
          * needs it to not lose what it sends to the sound board */
         s->irq_enable    = COMBINE(s->irq_enable, data, mask);
         i960_call_after(&m->main_cpu, 2, check_uart);
         break;
      case 0x00F00000:
      case 0x00F00004:
      case 0x00F00008:
      case 0x00F0000C:
         write_timer(m, (addr >> 2) & 3, data, mask);
         break;
      case 0x009C0000:
      case 0x009C0004:
         if (m->board == MODEL2_B && (mask & 0xFF))
            uart_write(&m->uart, (addr >> 2) & 1, (UINT8)data);
         break;
      default:
         if (addr >= 0x00E00000 && addr < 0x00E00000 + sizeof(s->waits))
         {
            UINT32 word;

            memcpy(&word, &s->waits[addr & 0x3F], sizeof(word));
            word          = COMBINE(word, data, mask);
            memcpy(&s->waits[addr & 0x3F], &word, sizeof(word));
            update_waits(m);
         }
         break;
   }
}

static void write_word(model2_t *m, UINT32 addr, UINT32 data, UINT32 mask)
{
   i960_t *cpu = &m->main_cpu;

   switch (addr >> 20)
   {
      case 0x008:
         addr &= 0xFFFFF;
         if (addr < 0x4000)
            write_geometry(m, addr, data);
         else if (addr < 0x8000)
         {
            /* The program of the engine, which is not run, or its input */
            if (!(m->state.geo_control & 0x80000000))
               write_display_list(m, data);
         }
         else if (addr >= 0x80000 && addr < 0x84000)
            fifo_write(m, TO_COPRO, (data & 0x800FFFFF) | (((addr >> 4) & 0xFF) << 23));
         else if (addr >= 0x84000 && addr < 0x88000)
            write_copro(m, data);
         else if (m->sharc && addr >= 0xC0000 && addr < 0xC1000)
            sharc_write_host(m->sharc, (addr & 0xFFF) / 4, data);
         break;
      case 0x009:
      case 0x00E:
      case 0x00F:
         write_control(m, addr, data, mask);
         break;
      case 0x010:
      case 0x011:
         if ((addr & 0x80000) || !(addr & 0xE0000))
            write_tilemap(m, addr, data, mask);
         /* They tell where the 3D is, too */
         else if ((addr & 0xFFFFF) == 0x40000 && (mask & 0xFFFF))
            model2_video_set_hsync(m->video, (UINT16)data);
         else if ((addr & 0xFFFFF) == 0x60000 && (mask & 0xFFFF))
            model2_video_set_vsync(m->video, (UINT16)data);
         break;
      case 0x018:
         if (addr < 0x0181C000)
            i960_wait(cpu, m->area_waits[MODEL2_AREA_PALETTE]);
         if ((addr & 0xFFFFF) < PALETTE_SIZE)
            write_palette(m, (addr & 0x3FFF) / 2, data, mask);
         else if (addr >= 0x01810000 && addr < 0x01810000 + TABLES_SIZE)
            write_colour_table(m, (addr & 0xFFFF) / 2, data, mask);
         else if (addr == 0x0181C000)
            model2_video_set_z_clip(m->video, (UINT8)data);
         break;
      case 0x01A:
         i960_wait(cpu, m->area_waits[MODEL2_AREA_COMM]);
         if (addr >= 0x01A20000)
            break;
         addr &= 0xFFFF;
         if (addr < MODEL2_COMM_RAM)
         {
            int i;

            for (i = 0; i < 4; i++, mask >>= 8, data >>= 8)
               if (mask & 0xFF)
                  m->comm.state.ram[addr + i] = (UINT8)data;
         }
         else if (addr == MODEL2_COMM_RAM)
         {
            if (mask & 0x000000FF)
               model2_comm_write(&m->comm, 0, (UINT8)data);
            if (mask & 0x00FF0000)
               model2_comm_write(&m->comm, 1, (UINT8)(data >> 16));
         }
         break;
      case 0x01C:
         if (addr >= 0x01C80000)
         {
            i960_wait(cpu, m->area_waits[MODEL2_AREA_SOUND]);
            if (addr != 0x01C80000)
               break;
            if (mask & 0x000000FF)
               uart_write(&m->uart, 0, (UINT8)data);
            if (mask & 0x00FF0000)
               uart_write(&m->uart, 1, (UINT8)(data >> 16));
            break;
         }
         i960_wait(cpu, m->area_waits[MODEL2_AREA_IO]);
         addr &= 0xFFFFF;
         if (m->board == MODEL2_ORIGINAL)
         {
            if (addr >= 0x1000)
               break;
            if (mask & 0x000000FF)
               m->io_ram[addr / 2]     = (UINT8)data;
            if (mask & 0x00FF0000)
               m->io_ram[addr / 2 + 1] = (UINT8)(data >> 16);
            if (m->drive && (addr & ~3) == (DRIVE_COMMAND & ~1) * 2)
               model2_drive_write(m->drive, m->io_ram[DRIVE_COMMAND]);
         }
         else if (addr < 0x20)
         {
            if (mask & 0x000000FF)
               write_io(m, addr / 2, (UINT8)data);
            if (mask & 0x00FF0000)
               write_io(m, addr / 2 + 1, (UINT8)(data >> 16));
         }
         break;
      case 0x01D:
         i960_wait(cpu, m->area_waits[addr < 0x01D80000 ? MODEL2_AREA_BACKUP : MODEL2_AREA_SECURITY]);
         if (m->protection == PROTECTION_5881 && addr >= 0x01D80000 && addr < 0x01DA0000)
            write_crypto(m, addr, data, mask);
         else if (m->protection == PROTECTION_0229 && addr >= 0x01D80000)
            write_decompressor(m, addr, data, mask);
         break;
      case 0x100:
      case 0x101:
         m->state.render_mode = data & 0x4005;
         break;
      case 0x110:
      case 0x111:
      case 0x112:
      case 0x113:
      case 0x114:
         write_texture_memory(m, addr, data, mask);
         break;
      case 0x116:
         write_pair(&m->frame_buffer[(addr >> 19) & 1][(addr & 0x7FFFF) / 2], data, mask);
         break;
      case 0x120:
      case 0x121:
      case 0x122:
      case 0x123:
      case 0x124:
      case 0x125:
      case 0x126:
      case 0x127:
      {
         /* The lower half of a word is written to an address, the upper half to the next */
         const int sheet      = (addr >> 22) & 1;
         const UINT32 offset  = (addr & (TEXTURE_SIZE - 1)) / 4;
         UINT32 *word         = &m->texture_ram[sheet][offset >> 1];
         const UINT32 before  = *word;

         if (m->board >= MODEL2_B)
            break;
         *word                = offset & 1 ? (before & 0x0000FFFF) | (data << 16) : (before & 0xFFFF0000) | (data & 0xFFFF);
         if (*word != before)
            m->tables.sheet_changed[sheet][offset / (MODEL2_ROW / 2)] = true;
         break;
      }
      case 0x128:
         if (addr < 0x12820000 && (mask & 0xFF) && m->board < MODEL2_B)
            write_luma(m, (addr & 0x1FFFF) / 4, (UINT8)data);
         break;
      default:
         /* To the ROMs: it takes as long as reading them. Last Bronx does so. */
         if (addr < PROGRAM_SIZE)
            i960_wait(cpu, wait_cycles(m, 0x00));
         else if ((addr >= 0x02000000 && addr < 0x04000000) || (addr >= 0x06000000 && addr < 0x07000000))
            i960_wait(cpu, m->area_waits[MODEL2_AREA_DATA_ROM]);
         else
            DebugLog("Model 2: %08X: no memory at %08X for %08X\n", m->main_cpu.pip, addr, data);
         break;
   }
}

static UINT8 read8(void *object, UINT32 addr)
{
   const unsigned shift = (addr & 3) * 8;

   return (UINT8)(read_word((model2_t*)object, addr & ~3u, 0xFFu << shift) >> shift);
}

static UINT16 read16(void *object, UINT32 addr)
{
   const unsigned shift = (addr & 2) * 8;

   return (UINT16)(read_word((model2_t*)object, addr & ~3u, 0xFFFFu << shift) >> shift);
}

static UINT32 read32(void *object, UINT32 addr)
{
   return read_word((model2_t*)object, addr & ~3u, 0xFFFFFFFF);
}

static void write8(void *object, UINT32 addr, UINT8 data)
{
   const unsigned shift = (addr & 3) * 8;

   write_word((model2_t*)object, addr & ~3u, (UINT32)data << shift, 0xFFu << shift);
}

static void write16(void *object, UINT32 addr, UINT16 data)
{
   const unsigned shift = (addr & 2) * 8;

   write_word((model2_t*)object, addr & ~3u, (UINT32)data << shift, 0xFFFFu << shift);
}

static void write32(void *object, UINT32 addr, UINT32 data)
{
   write_word((model2_t*)object, addr & ~3u, data, 0xFFFFFFFF);
}

static void map_memory(model2_t *m)
{
   i960_t *cpu = &m->main_cpu;

   i960_map(cpu, 0x00000000, PROGRAM_SIZE, PROGRAM_SIZE - 1, m->program, NULL);
   i960_map(cpu, 0x00200000, RAM_SIZE, RAM_SIZE - 1, m->ram, m->ram);
   i960_map(cpu, 0x00500000, WORK_RAM_SIZE, WORK_RAM_SIZE - 1, m->work_ram, m->work_ram);
   i960_map(cpu, 0x00900000, 0x80000, BUFFER_RAM_SIZE - 1, m->buffer_ram, m->buffer_ram);
   i960_share(cpu, 0x00900000);
   i960_map(cpu, 0x01D00000, BACKUP_SIZE, BACKUP_SIZE - 1, m->backup_ram, m->backup_ram);
   if (m->protection == PROTECTION_GTX)
   {
      i960_map(cpu, 0x02000000, 12 * MB, DATA_SIZE - 1, m->main_data, NULL);
      i960_map(cpu, 0x02D00000, DATA_SIZE - 13 * MB, DATA_SIZE - 1, m->main_data + 13 * MB / 4, NULL);
   }
   else
      i960_map(cpu, 0x02000000, DATA_SIZE, DATA_SIZE - 1, m->main_data, NULL);
   i960_map(cpu, 0x06000000, DATA_SIZE / 2, DATA_SIZE / 2 - 1, m->main_data + DATA_SIZE / 8, NULL);
}

/******************************************************************************
 The controls of the games
******************************************************************************/

enum controls
{
   CONTROLS_FIGHTING = 0,             /* two joysticks with four buttons each */
   CONTROLS_DAYTONA,
   CONTROLS_DESERT,
   CONTROLS_RALLY,
   CONTROLS_BIKE,
   CONTROLS_FLIGHT,
   CONTROLS_GUN,
   CONTROLS_SOCCER,
   CONTROLS_TWIN_STICKS,
   CONTROLS_RACING,                   /* two views, and gears up and down */
   CONTROLS_MOUNTED_GUN,
   CONTROLS_SLED,
   CONTROLS_SKI,
   CONTROLS_JET_SKI,
   CONTROLS_WATER_SKI,
   CONTROLS_SKATEBOARD
};

static const struct
{
   const char *game;
   int controls;
} controls_of_games[] =
{
   { "daytona",   CONTROLS_DAYTONA },
   { "desert",    CONTROLS_DESERT },
   { "vcop",      CONTROLS_GUN },
   { "vcop2",     CONTROLS_GUN },
   { "manxtt",    CONTROLS_BIKE },
   { "motoraid",  CONTROLS_BIKE },
   { "srallyc",   CONTROLS_RALLY },
   { "skytargt",  CONTROLS_FLIGHT },
   { "vstriker",  CONTROLS_SOCCER },
   { "von",       CONTROLS_TWIN_STICKS },
   { "indy500",   CONTROLS_RACING },
   { "sgt24h",    CONTROLS_RACING },
   { "overrev",   CONTROLS_RACING },
   { "gunblade",  CONTROLS_MOUNTED_GUN },
   { "rchase2",   CONTROLS_MOUNTED_GUN },
   { "powsled",   CONTROLS_SLED },
   { "hotd",      CONTROLS_GUN },
   { "stcc",      CONTROLS_RACING },
   { "bel",       CONTROLS_MOUNTED_GUN },
   { "skisuprg",  CONTROLS_SKI },
   { "waverunr",  CONTROLS_JET_SKI },
   { "segawski",  CONTROLS_WATER_SKI },
   { "topskatr",  CONTROLS_SKATEBOARD }
};

static int clamped(int value, int low, int high)
{
   return value < low ? low : value > high ? high : value;
}

static bool is_game(const model2_t *m, const char *name)
{
   return !strcmp(m->game.name, name) || !strcmp(m->game.parent, name);
}

static INLINE UINT8 pressed(const input_t *input, unsigned bit)
{
   return (UINT8)(input->value ? 1u << bit : 0);
}

static UINT8 joystick(const inputs_t *in, int player)
{
   return pressed(&in->down[player], 4) | pressed(&in->up[player], 5) | pressed(&in->right[player], 6) | pressed(&in->left[player], 7);
}

/* The start button is another in some games */
static void move_start(UINT8 *buttons, unsigned bit)
{
   if (buttons[0] & 0x10)
      buttons[0] = (UINT8)((buttons[0] & ~0x10) | (1u << bit));
}

/* The guns see other ranges in each game. One that is close to the side of the
 * screen is off it. */
static void read_guns(model2_t *m, UINT8 *buttons)
{
   static const struct
   {
      INT16 left[2], right[2], top[2], bottom;
   } ranges[3] =
   {
      { { 131, 128 }, { 630, 627 }, { 36, 39 }, 425 }, { { 137, 134 }, { 630, 627 }, { 36, 36 }, 425 },
      { { 173, 163 }, { 596, 596 }, { 87, 87 }, 380 }
   };
   const inputs_t *in = m->inputs;
   const int which    = is_game(m, "vcop2") ? 1 : is_game(m, "hotd") ? 2 : 0;
   int i;

   for (i = 0; i < 2; i++)
   {
      const int left  = ranges[which].left[i];
      const int right = ranges[which].right[i];
      const int top   = ranges[which].top[i];
      const int x     = clamped(in->gun_x[i].value, 150, 651);
      const int y     = clamped(in->gun_y[i].value, 80, 465);
      const bool off  = in->gun_offscreen[i].value || x <= 175 || x >= 626 || y <= 99 || y >= 446;

      if (!(m->game.inputs & (i ? GAME_INPUT_GUN2 : GAME_INPUT_GUN1)))
         continue;
      m->guns[i * 2]     = (UINT16)(top + (y - 80) * (ranges[which].bottom - top) / 385);
      m->guns[i * 2 + 1] = (UINT16)(left + (x - 150) * (right - left) / 501);
      m->guns_off_screen = (UINT8)((m->guns_off_screen & ~(1 << i)) | (off ? 1 << i : 0));
      if (in->gun_trigger[i].value || in->trigger[i].value || in->gun_offscreen[i].value)
         buttons[1]     |= (UINT8)(1 << i);
      if (i)
         buttons[0]     |= pressed(&in->start[1], 5);
   }
}

/* A gun on a stick has less range than its potentiometers, and an other one in each game */
static UINT8 gun_position(int value, int low, int high)
{
   return (UINT8)(low + (value * (high - low) + (high > low ? 127 : -127)) / 255);
}

static void read_mounted_guns(model2_t *m, UINT8 *buttons)
{
   const inputs_t *in = m->inputs;
   int i;

   buttons[0]        |= pressed(&in->start[1], 5);
   for (i = 0; i < 2; i++)
   {
      const int x     = in->analog_gun_x[i].value;
      const int y     = in->analog_gun_y[i].value;

      buttons[1]     |= pressed(&in->analog_trigger_left[i], i) | pressed(&in->analog_trigger_right[i], 4 + i);
      if (!strcmp(m->game.name, "rchase2a"))
      {
         m->analog[1 - i] = (UINT8)x;
         m->analog[3 - i] = (UINT8)y;
      }
      else if (is_game(m, "rchase2"))
      {
         m->analog[1 - i] = i ? gun_position(x, 0xC7, 0x34) : gun_position(x, 0xCA, 0x3A);
         m->analog[3 - i] = gun_position(y, 0xCB, 0x1C);
      }
      else
      {
         m->analog[i]     = i ? gun_position(x, 0x00, 0x96) : gun_position(x, 0x69, 0xFF);
         m->analog[2 + i] = gun_position(y, 0x11, 0xAE);
      }
   }
}

static void read_controls(model2_t *m)
{
   static const UINT8 gears[5] = { 0, 2, 1, 6, 5 };
   const inputs_t *in          = m->inputs;
   UINT8 buttons[3]            = { 0, 0, 0 };
   UINT8 active_high           = 0;
   int i;

   memset(m->analog, 0xFF, sizeof(m->analog));
   if (!in)
   {
      memset(m->buttons, 0xFF, sizeof(m->buttons));
      return;
   }
   buttons[0] = pressed(&in->coin[0], 0) | pressed(&in->coin[1], 1) | pressed(&in->test[0], 2) | pressed(&in->service[0], 3)
      | pressed(&in->start[0], 4);
   switch (m->controls)
   {
      case CONTROLS_DAYTONA:
         m->analog[0] = (UINT8)(0x20 + in->steering.value * 0xC0 / 255);
         m->analog[1] = (UINT8)(0x20 + in->accelerator.value * 0xC0 / 255);
         m->analog[2] = (UINT8)(0x20 + in->brake.value * 0xC0 / 255);
         buttons[0]  |= pressed(&in->vr[0], 5) | pressed(&in->vr[1], 6) | pressed(&in->vr[2], 7);
         buttons[1]  |= pressed(&in->vr[3], 0);
         break;
      case CONTROLS_DESERT:           /* the shifter has two gears */
         m->analog[0] = (UINT8)in->steering.value;
         m->analog[1] = (UINT8)in->accelerator.value;
         /* The barrel: as far as the lever of the cabinet goes */
         m->analog[2] = (UINT8)clamped(in->analog_joy_y.value, 0x15, 0xD2);
         buttons[0]  |= pressed(&in->vr[0], 5) | pressed(&in->vr[1], 6) | pressed(&in->vr[2], 7);
         if (in->gear_shift_up.value && !in->gear_shift_up.previous)
            m->state.gear ^= 1;
         buttons[1]  |= (UINT8)(m->state.gear & 1) | pressed(&in->analog_joy_trigger1, 4) | pressed(&in->analog_joy_trigger2, 5);
         break;
      case CONTROLS_RALLY:
         m->analog[0] = (UINT8)in->steering.value;
         m->analog[1] = (UINT8)in->accelerator.value;
         m->analog[2] = (UINT8)in->brake.value;
         move_start(buttons, 6);
         buttons[0]  |= pressed(&in->vr[0], 5);
         break;
      case CONTROLS_BIKE:
         m->analog[0] = (UINT8)in->accelerator.value;
         m->analog[1] = (UINT8)in->brake.value;
         m->analog[2] = (UINT8)(0xFF - in->steering.value);
         move_start(buttons, 6);
         if (is_game(m, "motoraid"))  /* punch and kick */
            buttons[1] |= pressed(&in->punch[0], 4) | pressed(&in->kick[0], 5);
         else
            buttons[1] |= pressed(&in->gear_shift_up, 4) | pressed(&in->gear_shift_down, 5);
         break;
      case CONTROLS_FLIGHT:
         m->analog[0] = (UINT8)in->analog_joy_y.value;
         m->analog[2] = (UINT8)(0xFF - in->analog_joy_x.value);
         move_start(buttons, 6);
         buttons[0]  |= pressed(&in->view_change, 5);
         buttons[1]  |= pressed(&in->analog_joy_trigger1, 4) | pressed(&in->analog_joy_trigger2, 5);
         break;
      case CONTROLS_GUN:
         read_guns(m, buttons);
         break;
      case CONTROLS_SOCCER:
         buttons[0]  |= pressed(&in->start[1], 5);
         for (i = 0; i < 2; i++)
            buttons[1 + i] |= pressed(&in->long_pass[i], 0) | pressed(&in->shoot[i], 1) | pressed(&in->short_pass[i], 2) | joystick(in, i);
         break;
      case CONTROLS_TWIN_STICKS:
         buttons[1]  |= pressed(&in->twin_joy_shot1, 0) | pressed(&in->twin_joy_turbo1, 1) | pressed(&in->twin_joy_down1, 4)
            | pressed(&in->twin_joy_up1, 5) | pressed(&in->twin_joy_right1, 6) | pressed(&in->twin_joy_left1, 7);
         buttons[2]  |= pressed(&in->twin_joy_shot2, 0) | pressed(&in->twin_joy_turbo2, 1) | pressed(&in->twin_joy_down2, 4)
            | pressed(&in->twin_joy_up2, 5) | pressed(&in->twin_joy_right2, 6) | pressed(&in->twin_joy_left2, 7);
         break;
      case CONTROLS_RACING:           /* the pedals of two of the games are the other way round */
      {
         const UINT8 released = is_game(m, "indy500") || is_game(m, "stcc") ? 0 : 0xFF;

         m->analog[0] = (UINT8)in->steering.value;
         m->analog[1] = (UINT8)(in->accelerator.value ^ released);
         m->analog[2] = (UINT8)(in->brake.value ^ released);
         move_start(buttons, 6);
         buttons[1]  |= pressed(&in->vr[0], 0) | pressed(&in->vr[1], 1) | pressed(&in->gear_shift_up, 4) | pressed(&in->gear_shift_down, 5);
         break;
      }
      case CONTROLS_MOUNTED_GUN:
         read_mounted_guns(m, buttons);
         break;
      case CONTROLS_SLED:             /* the pedals of the first sled, and two buttons of each */
         m->analog[1] = (UINT8)in->accelerator.value;
         m->analog[3] = (UINT8)in->brake.value;
         buttons[0]  |= pressed(&in->escape[0], 7);
         buttons[1]  |= pressed(&in->punch[0], 0) | pressed(&in->kick[0], 1) | pressed(&in->punch[1], 2) | pressed(&in->kick[1], 3);
         break;
      case CONTROLS_SKI:              /* there is no button to start, that is one of the three */
         m->analog[0] = (UINT8)in->ski_y.value;
         m->analog[1] = (UINT8)in->ski_x.value;
         buttons[0]   = (UINT8)((buttons[0] & ~0x10) | pressed(&in->ski_select1, 6) | pressed(&in->ski_select2, 7)
               | pressed(&in->ski_select3, 4) | pressed(&in->ski_poll_right, 5));
         buttons[1]  |= pressed(&in->ski_poll_left, 0);
         break;
      case CONTROLS_JET_SKI:          /* the handle bar, how the machine leans, throttle and pitch */
         m->analog[0] = (UINT8)in->steering.value;
         m->analog[1] = (UINT8)in->analog_joy_x.value;
         m->analog[2] = (UINT8)(0xFF - in->accelerator.value);
         m->analog[3] = (UINT8)(0xFF - in->analog_joy_y.value);
         move_start(buttons, 6);
         buttons[1]  |= pressed(&in->view_change, 0);
         buttons[2]  |= 0x08;         /* a sensor for safety */
         break;
      case CONTROLS_WATER_SKI:
         m->analog[0] = (UINT8)in->analog_joy_x.value;
         buttons[0]   = (UINT8)((buttons[0] & ~0x10) | pressed(&in->down[0], 6));
         buttons[1]  |= pressed(&in->guard[0], 0) | pressed(&in->start[0], 0) | pressed(&in->up[0], 1) | pressed(&in->punch[0], 2)
            | pressed(&in->kick[0], 3);
         break;
      case CONTROLS_SKATEBOARD:       /* jumps are with the front or the tail */
         m->analog[0] = (UINT8)in->analog_joy_x.value;
         m->analog[1] = (UINT8)in->analog_joy_y.value;
         buttons[0]   = (UINT8)((buttons[0] & ~0x10) | pressed(&in->start[0], 6) | pressed(&in->right[0], 4) | pressed(&in->left[0], 7)
               | pressed(&in->punch[0], 5));
         buttons[1]  |= pressed(&in->kick[0], 0);
         break;
      default:
         buttons[0]  |= pressed(&in->start[1], 5);
         for (i = 0; i < 2; i++)
            buttons[1 + i] |= pressed(&in->punch[i], 0) | pressed(&in->kick[i], 1) | pressed(&in->guard[i], 2)
               | pressed(&in->escape[i], 3) | joystick(in, i);
         /* How far the bat is swung */
         if (is_game(m, "dynabb") || is_game(m, "dynabb97"))
            for (i = 0; i < 2; i++)
               m->analog[i] = in->guard[i].value ? 0xFF : 0;
         break;
   }

   /* It stays in gear */
   if (m->game.inputs & GAME_INPUT_SHIFT4)
   {
      if (in->gear_shift4.value < 5)
         m->state.gear = (UINT8)in->gear_shift4.value;
      buttons[1]      |= (UINT8)(gears[m->state.gear % 5] << 4);
      active_high      = 0x70;
   }
   for (i = 0; i < 3; i++)
      m->buttons[i]    = (UINT8)~buttons[i];
   m->buttons[1]      ^= active_high;
}

/******************************************************************************
 A frame
******************************************************************************/

/* Runs both CPUs up to the end of a line. The one that is behind goes first. */
/* While the main CPU does nothing but wait it may be run to the end of the line at once: the coprocessor
 * has nothing to do with it. Timers expire at the end of a run, so that there must be none until then. */
static bool waits_for_line(const model2_t *m)
{
   const model2_state_t *s = &m->state;
   int i;

   if (!m->main_cpu.waits)
      return false;
   for (i = 0; i < 4; i++)
      if (s->timer_runs[i] && s->timer_start[i] + (INT64)s->timer_count[i] * MAIN_CYCLE <= s->line_end)
         return false;
   return true;
}

static void run_cpus(model2_t *m)
{
   model2_state_t *s = &m->state;

   for (;;)
   {
      const bool main_ready  = !s->halted[MODEL2_MAIN] && s->time[MODEL2_MAIN] < s->line_end;
      const bool copro_ready = !s->halted[MODEL2_COPRO] && !s->copro_held && s->time[MODEL2_COPRO] < s->line_end;
      const bool is_main     = main_ready && (!copro_ready || s->time[MODEL2_MAIN] <= s->time[MODEL2_COPRO]);
      const int cpu          = is_main ? MODEL2_MAIN : MODEL2_COPRO;
      const int cycle        = is_main ? MAIN_CYCLE : m->sharc ? SHARC_CYCLE : m->tgpx4 ? TGPX4_CYCLE : TGP_CYCLE;
      INT64 end              = s->line_end;
      int cycles, ran;

      if (!main_ready && !copro_ready)
         break;
      if (main_ready && copro_ready && end > s->time[cpu ^ 1] + AHEAD && !(is_main && waits_for_line(m)))
         end       = s->time[cpu ^ 1] + AHEAD;
      cycles       = (int)((end - s->time[cpu] + cycle - 1) / cycle);
      if (cycles < 1)
         cycles    = 1;
      m->running   = cpu;
      ran          = is_main ? i960_run(&m->main_cpu, cycles) : m->sharc ? sharc_run(m->sharc, cycles)
         : m->tgpx4 ? mb86235_run(m->tgpx4, cycles) : mb86233_run(&m->copro, cycles);
      m->running   = MODEL2_NUM_CPUS;
      s->time[cpu] += (INT64)(ran > 0 ? ran : 1) * cycle;
      if (is_main)
         run_timers(m);
   }

   /* One that has nothing to do waits */
   if (s->halted[MODEL2_MAIN] && s->time[MODEL2_MAIN] < s->line_end)
      s->time[MODEL2_MAIN]  = s->line_end;
   if ((s->halted[MODEL2_COPRO] || s->copro_held) && s->time[MODEL2_COPRO] < s->line_end)
      s->time[MODEL2_COPRO] = s->line_end;
   run_timers(m);
}

static void run_line(model2_t *m)
{
   model2_state_t *s = &m->state;

   s->line_end      += LINE_TIME;
   run_cpus(m);
   s->uart_time     += LINE_TIME;
   uart_run(&m->uart, s->uart_time / UART_CLOCK);
   s->uart_time     %= UART_CLOCK;
}

/* The layers are as the 2D of the Model 3, which begins two pixels above and to the
 * left of the display */
#define LAYER_ROW(m, layer, line) (&(m)->layers[layer].data[((line) + 2) * TILEGEN_WIDTH + 2])

/* A layer has other pixels from the row @first to @last. The renderer only gets those,
 * if it has all of what was there before. */
static void change_layer(tilegen_buffer_t *layer, int first, int last)
{
   if (first > last)
      return;
   layer->base      = layer->version;
   layer->first_row = first;
   layer->num_rows  = last - first + 1;
   if (!++layer->version)
      layer->version = 1;
}

/* Games change tilemaps while the frame is shown. Most lines are as in the last one. */
static void draw_line(model2_t *m, unsigned line)
{
   UINT32 behind[MODEL2_WIDTH], front[MODEL2_WIDTH];

   if (m->palette_changed)
   {
      unsigned i;

      for (i = 0; i < ARRAY_SIZE(m->palette); i++)
         update_colour(m, i);
      m->palette_changed = false;
   }
   if (!model2_tilemap_draw_line(&m->tilemap, line, behind, front))
      return;
   if (!m->render3d || memcmp(LAYER_ROW(m, 0, line), behind, sizeof(behind)))
   {
      memcpy(LAYER_ROW(m, 0, line), behind, sizeof(behind));
      m->first_changed[0] = MIN(m->first_changed[0], (int)line + 2);
      m->last_changed[0]  = (int)line + 2;
   }
   if (memcmp(LAYER_ROW(m, 1, line), front, sizeof(front)))
   {
      unsigned i;

      memcpy(LAYER_ROW(m, 1, line), front, sizeof(front));
      for (i = 0; i < MODEL2_WIDTH && !front[i]; i++);
      m->line_used[line]  = i < MODEL2_WIDTH;
      m->first_changed[1] = MIN(m->first_changed[1], (int)line + 2);
      m->last_changed[1]  = (int)line + 2;
   }
}

/* Before the first line, and after the last */
static void begin_layers(model2_t *m)
{
   m->first_changed[0] = m->first_changed[1] = TILEGEN_HEIGHT;
   m->last_changed[0]  = m->last_changed[1]  = 0;
}

static void end_layers(model2_t *m)
{
   unsigned line;

   change_layer(&m->layers[0], m->first_changed[0], m->last_changed[0]);
   change_layer(&m->layers[1], m->first_changed[1], m->last_changed[1]);
   m->layers[0].used = true;
   for (line = 0; line < MODEL2_HEIGHT && !m->line_used[line]; line++);
   m->layers[1].used = line < MODEL2_HEIGHT;
}

/* What the i960 has drawn itself takes the place of the 3D and all behind it */
static void draw_frame_buffer(model2_t *m)
{
   const UINT16 *pixels = m->frame_buffer[(m->state.frame - 1) & 1];
   const UINT16 *tables = m->colour_tables;
   int x_offset, y_offset, x, y;

   model2_video_get_offset(m->video, &x_offset, &y_offset);
   for (y = 0; y < MODEL2_HEIGHT; y++)
   {
      UINT32 *row = LAYER_ROW(m, 0, y);

      for (x = 0; x < MODEL2_WIDTH; x++)
      {
         const UINT32 colour = pixels[(UINT32)(x - x_offset + (y + 512 - MODEL2_HEIGHT - y_offset) * 512) & (FRAME_SIZE / 2 - 1)];
         const UINT32 red    = m->gamma[tables[0x0040 + (((colour >> 5) & 31) << 8)] & 0xFF];
         const UINT32 green  = m->gamma[tables[0x2040 + (((colour >> 10) & 31) << 8)] & 0xFF];
         const UINT32 blue   = m->gamma[tables[0x4040 + ((colour & 31) << 8)] & 0xFF];

         row[x]              = 0xFF000000 | (blue << 16) | (green << 8) | red;
      }
   }
   m->first_changed[0] = 2;
   m->last_changed[0]  = MODEL2_HEIGHT + 1;
   model2_tilemap_forget(&m->tilemap);
}

/* Without a GPU: the 3D, and the tilemaps in front of it, over what is behind */
static void draw_picture(model2_t *m)
{
   int x, y;

   model2_tilemap_forget(&m->tilemap);
   if (!(m->state.render_mode & 1))
      model2_video_draw(m->video, LAYER_ROW(m, 0, 0), TILEGEN_WIDTH);
   for (y = 0; y < MODEL2_HEIGHT; y++)
   {
      const UINT32 *front = LAYER_ROW(m, 1, y);
      UINT32 *row         = LAYER_ROW(m, 0, y);

      for (x = 0; m->line_used[y] && x < MODEL2_WIDTH; x++)
         row[x]           = front[x] ? front[x] : row[x];
   }
}

/* The colours that are other ones, for the GPU */
static void update_colours(model2_t *m)
{
   unsigned i;

   for (i = 0; m->colours_changed && i < MODEL2_COLOURS; i++)
      if (m->colour_changed[i])
      {
         model2_video_colours(m->video, i, m->tables.colours[i]);
         m->tables.colour_changed[i / (MODEL2_COLOURS / MODEL2_COLOUR_ROWS)] = true;
         m->colour_changed[i] = false;
      }
   m->colours_changed = false;
}

void model2_render_frame(model2_t *m)
{
   const UINT64 start  = timing_ticks();
   const bool has_3d   = m->render3d && !(m->state.render_mode & 1);
   render2d_t *layers  = m->render2d;

   if (layers && m->layers[0].used)
   {
      render2d_attach_draw_buffers(layers, &m->layers[0], m->render3d ? &m->layers[1] : NULL);
      render2d_set_wide_background(layers, m->render3d && config_get_bool(m->config, "WideBackground", false));
      if (has_3d)
      {
         update_colours(m);
         model2_render_begin(m->render3d);
      }
      render2d_pre_render_frame(layers);
      render2d_render_frame_bottom(layers);
      if (has_3d)
         model2_render_draw(m->render3d);
      if (m->render3d)
         render2d_render_frame_top(layers);
      super_aa_draw(m->super_aa);
   }
   if (layers)
      video_end_frame();
   m->timings.render   = timing_ticks() - start;
}

void model2_attach_renderers(model2_t *m, render2d_t *render2d, void *render3d, super_aa_t *super_aa)
{
   m->render2d         = render2d;
   m->render3d         = render3d;
   m->super_aa         = super_aa;
   model2_tilemap_forget(&m->tilemap);
   if (render3d)
      model2_render_attach(render3d, m->video, &m->tables);
   all_colours_changed(m);
}

/* The second board of a deluxe cabinet, for a frame of the first one's */
static void add_second_board(model2_t *m, INT16 *audio, unsigned audio_frames, int volume, bool flip)
{
   model2_second_sound_t *s = m->second_sound;
   /* As many samples as the output takes */
   const unsigned count     = (s->resampler.phase + audio_frames * s->resampler.from) / s->resampler.to;
   const INT32 *next        = s->samples;
   unsigned i;

   model1_sound_run_frame(m->model1_sound, NULL, s->samples, count, volume, flip);
   for (i = 0; i < audio_frames * 2; i += 2)
   {
      INT32 both[2];
      INT64 l, r;
      unsigned k;

      resampler_get(&s->resampler, both);
      l                     = ((INT64)audio[i] * 4096 + both[0]) * AUDIO_FACTOR(1, 1);
      r                     = ((INT64)audio[i + 1] * 4096 + both[1]) * AUDIO_FACTOR(1, 1);
      audio[i]              = AUDIO_OUTPUT(l);
      audio[i + 1]          = AUDIO_OUTPUT(r);
      for (k = resampler_advance(&s->resampler); k; k--, next += 2)
         resampler_put(&s->resampler, next[0], next[1]);
   }
}

static void run_sound(model2_t *m, INT16 *audio, unsigned audio_frames)
{
   /* Set when content is loaded. Without it the frame is silent. */
   const bool emulate = config_get_bool(m->config, "EmulateSound", false);
   const int volume   = config_get_int(m->config, "SoundVolume", 0);
   const bool flip    = config_get_bool(m->config, "FlipStereo", false);

   if (emulate && m->has_sound)
      sound_board_run_frame(&m->sound_board, audio, audio_frames, volume, config_get_int(m->config, "MusicVolume", 0), flip);
   else if (emulate && m->model1_sound && !m->second_sound)
      model1_sound_run_frame(m->model1_sound, audio, NULL, audio_frames, volume, flip);
   else
      memset(audio, 0, audio_frames * 2 * sizeof(*audio));
   if (emulate && m->second_sound)
      add_second_board(m, audio, audio_frames, volume, flip);
}

void model2_audio_rate(const model2_t *m, unsigned *rate, unsigned *part)
{
   const bool is_first = m->model1_sound && !m->second_sound;

   *rate = is_first ? MODEL1_SOUND_RATE : 44100;
   *part = is_first ? MODEL1_SOUND_RATE_PART : 1;
}

void model2_run_frame(model2_t *m, bool skip_render, INT16 *audio, unsigned audio_frames)
{
   model2_state_t *s  = &m->state;
   const UINT64 start = timing_ticks();

   read_controls(m);
   if (m->board == MODEL2_ORIGINAL)
      run_io_board(m);
   begin_layers(m);
   for (s->line = 0; s->line < LINES; s->line++)
   {
      if (s->line == MODEL2_HEIGHT)
      {
         model2_comm_run(&m->comm);
         s->vblank_frame = s->frame;
         if (!(s->video_control & 1) || !(s->frame & 1))
            model2_video_parse(m->video, s->geo_read);
         request_irq(m, IRQ_VBLANK);
      }
      if (s->line < MODEL2_HEIGHT)
         draw_line(m, s->line);
      run_line(m);
   }
   s->frame++;
   if (s->render_mode & 1)
      draw_frame_buffer(m);
   m->timings.ppc   = timing_ticks() - start;
   if (!m->render3d && !skip_render)
      draw_picture(m);
   end_layers(m);
   if (!skip_render)
      model2_render_frame(m);
   if (m->drive)
      model2_drive_run_frame(m->drive);
   run_sound(m, audio, audio_frames);
   m->timings.frame = timing_ticks() - start;
}

/******************************************************************************
 States
******************************************************************************/

void model2_save_state(model2_t *m, blockfile_t *file)
{
   i960_flush_delayed(&m->main_cpu);
   blockfile_new_block(file, "Model 2", "");
   blockfile_write(file, m->memory, STATE_SIZE);
   blockfile_write(file, &m->state, sizeof(m->state));
   i960_save_state(&m->main_cpu, file, "Model 2 i960");
   if (m->sharc)
      sharc_save_state(m->sharc, file, "Model 2 SHARC");
   else if (m->tgpx4)
      mb86235_save_state(m->tgpx4, file, "Model 2 TGPx4");
   else
      mb86233_save_state(&m->copro, file, "Model 2 TGP");
   model2_video_save_state(m->video, file);
   uart_save_state(&m->uart, file, "UART");
   model2_comm_save_state(&m->comm, file);
   eeprom_save_state(&m->eeprom, file);
   if (m->protection == PROTECTION_5881)
      crypto_save_state(&m->crypto, file);
   if (m->protection == PROTECTION_0229)
      decompressor_save_state(&m->decompressor, file);
   if (m->has_sound)
      sound_board_save_state(&m->sound_board, file);
   if (m->model1_sound)
      model1_sound_save_state(m->model1_sound, file);
   if (m->second_sound)
   {
      const resampler_t *r = &m->second_sound->resampler;

      blockfile_new_block(file, "Model 2 Second Sound", "");
      blockfile_write(file, r->history, sizeof(r->history));
      blockfile_write(file, &r->newest, sizeof(r->newest));
      blockfile_write(file, &r->phase, sizeof(r->phase));
   }
   if (m->drive)
      model2_drive_save_state(m->drive, file);
}

void model2_load_state(model2_t *m, blockfile_t *file)
{
   model2_state_t *s = &m->state;
   int i;

   if (!blockfile_find_block(file, "Model 2"))
   {
      ErrorLog("Unable to load Model 2 state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, m->memory, STATE_SIZE);
   blockfile_read(file, s, sizeof(*s));
   for (i = 0; i < 2; i++)
   {
      s->fifos[i].first &= MODEL2_FIFO_SIZE - 1;
      if (s->fifos[i].count > MODEL2_FIFO_SIZE)
         s->fifos[i].count = 0;
   }
   s->adc_channel   &= 7;
   i960_load_state(&m->main_cpu, file, "Model 2 i960");
   if (m->sharc)
      sharc_load_state(m->sharc, file, "Model 2 SHARC");
   else if (m->tgpx4)
      mb86235_load_state(m->tgpx4, file, "Model 2 TGPx4");
   else
      mb86233_load_state(&m->copro, file, "Model 2 TGP");
   model2_video_load_state(m->video, file);
   uart_load_state(&m->uart, file, "UART");
   model2_comm_load_state(&m->comm, file);
   eeprom_load_state(&m->eeprom, file);
   if (m->protection == PROTECTION_5881)
      crypto_load_state(&m->crypto, file);
   if (m->protection == PROTECTION_0229)
      decompressor_load_state(&m->decompressor, file);
   if (m->has_sound)
      sound_board_load_state(&m->sound_board, file);
   if (m->model1_sound)
      model1_sound_load_state(m->model1_sound, file);
   if (m->second_sound && blockfile_find_block(file, "Model 2 Second Sound"))
   {
      resampler_t *r = &m->second_sound->resampler;

      blockfile_read(file, r->history, sizeof(r->history));
      blockfile_read(file, &r->newest, sizeof(r->newest));
      blockfile_read(file, &r->phase, sizeof(r->phase));
      r->newest     &= RESAMPLER_TAPS - 1;
      r->phase      %= r->to;
   }
   if (m->drive)
      model2_drive_load_state(m->drive, file);
   update_waits(m);
   memset(m->tables.sheet_changed, 1, sizeof(m->tables.sheet_changed));
   m->tables.lumas_changed = true;
   m->palette_changed      = true;
   all_colours_changed(m);
   model2_tilemap_forget(&m->tilemap);

   /* The frame that is shown */
   begin_layers(m);
   for (i = 0; i < MODEL2_HEIGHT; i++)
      draw_line(m, (unsigned)i);
   if (s->render_mode & 1)
      draw_frame_buffer(m);
   if (!m->render3d)
      draw_picture(m);
   end_layers(m);
}

void model2_save_nvram(model2_t *m, blockfile_t *file)
{
   blockfile_new_block(file, "Model 2 NVRAM", "");
   blockfile_write(file, m->backup_ram, BACKUP_SIZE);
   blockfile_write(file, &m->io_ram[IO_EEPROM], IO_EEPROM_SIZE);
   eeprom_save_state(&m->eeprom, file);
}

void model2_load_nvram(model2_t *m, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Model 2 NVRAM"))
   {
      ErrorLog("Unable to load Model 2 NVRAM. Save file is corrupt.");
      return;
   }
   blockfile_read(file, m->backup_ram, BACKUP_SIZE);
   blockfile_read(file, &m->io_ram[IO_EEPROM], IO_EEPROM_SIZE);
   eeprom_load_state(&m->eeprom, file);
}

void model2_clear_nvram(model2_t *m)
{
   memset(m->backup_ram, 0xFF, BACKUP_SIZE);
   memset(&m->io_ram[IO_EEPROM], 0xFF, IO_EEPROM_SIZE);
   eeprom_clear(&m->eeprom);
}

void model2_get_eeprom(const model2_t *m, UINT16 *words)
{
   const UINT8 *bytes = (const UINT8*)m->io_ram + IO_EEPROM;
   int i;

   for (i = 0; i < IO_EEPROM_SIZE / 2; i++)
      words[i]        = m->board == MODEL2_ORIGINAL ? (UINT16)(bytes[2 * i] | bytes[2 * i + 1] << 8) : m->eeprom.regs[i];
}

void model2_set_eeprom(model2_t *m, const UINT16 *words)
{
   UINT8 *bytes = (UINT8*)m->io_ram + IO_EEPROM;
   int i;

   for (i = 0; i < IO_EEPROM_SIZE / 2; i++)
      if (m->board == MODEL2_ORIGINAL)
      {
         bytes[2 * i]     = (UINT8)words[i];
         bytes[2 * i + 1] = (UINT8)(words[i] >> 8);
      }
      else
         m->eeprom.regs[i] = words[i];
}

/******************************************************************************
 The machine
******************************************************************************/

void model2_clear_ram(model2_t *m)
{
   /* The second half is ROM on the first board */
   memset(m->ram, 0, m->board == MODEL2_ORIGINAL ? RAM_SIZE / 2 : RAM_SIZE);
   memset(m->work_ram, 0, WORK_RAM_SIZE);
}

void model2_reset(model2_t *m)
{
   model2_state_t *s = &m->state;
   int i;

   memset(s, 0, sizeof(*s));
   for (i = 0; i < 4; i++)
      s->timer_value[i] = 0xFFFFF;
   memset(s->io_ports, 0xFF, sizeof(s->io_ports));
   s->io_config      = 0xFF;
   s->copro_held     = true;
   s->crypto_first   = true;
   s->io_board_boot  = IO_BOARD_FRAMES;
   for (i = 0; i < BUFFER_RAM_SIZE / 4; i++)
      m->buffer_ram[i] = END_OF_LIST;

   m->running        = MODEL2_NUM_CPUS;
   i960_reset(&m->main_cpu);
   mb86233_reset(&m->copro);
   if (m->sharc)
   {
      sharc_reset(m->sharc);
      sharc_set_halt(m->sharc, true);
      update_pins(m);
   }
   if (m->tgpx4)
      mb86235_init(m->tgpx4, &m->tgpx4_ports);
   model2_video_reset(m->video);
   uart_reset(&m->uart);
   model2_comm_connect(&m->comm, model2_comm_family(m->game.name, m->game.parent),
         config_get_bool(m->config, "Network", false) ? config_get_unsigned(m->config, "NetworkCabinets", 1) : 1);
   model2_comm_reset(&m->comm);
   eeprom_reset(&m->eeprom);
   if (m->protection == PROTECTION_5881)
      crypto_reset(&m->crypto);
   decompressor_reset(&m->decompressor);
   if (m->has_sound)
      sound_board_reset(&m->sound_board);
   if (m->model1_sound)
      model1_sound_reset(m->model1_sound);
   if (m->second_sound)
   {
      memset(m->second_sound->resampler.history, 0, sizeof(m->second_sound->resampler.history));
      m->second_sound->resampler.newest = 0;
      m->second_sound->resampler.phase  = 0;
   }
   if (m->drive)
      model2_drive_reset(m->drive, config_get_bool(m->config, "ForceFeedback", false),
            config_get_unsigned(m->config, "ForceFeedbackStrength", 5));
   update_waits(m);
   update_irqs(m);
   memset(m->tables.sheet_changed, 1, sizeof(m->tables.sheet_changed));
   m->tables.lumas_changed = true;
   m->palette_changed      = true;
   all_colours_changed(m);
   model2_tilemap_forget(&m->tilemap);
}

/* A byte for the sound board, in the frame that it runs next */
static void send_to_sound(void *object, UINT8 data)
{
   model2_t *m       = (model2_t*)object;
   const UINT32 time = (UINT32)(((m->state.line * 2 + 1) << 15) / LINES);

   if (m->has_sound)
      sound_board_write_midi(&m->sound_board, data, time);
   if (m->model1_sound)
      model1_sound_write(m->model1_sound, data, time);
}

/* and what it answers */
static void receive_from_sound(void *object, UINT8 data)
{
   uart_receive(&((model2_t*)object)->uart, data);
}

/* ROMs are in the order that a little endian CPU has bytes in */
static void swap_words(void *data, size_t size, size_t word)
{
#ifdef MSB_FIRST
   UINT8 *bytes = (UINT8*)data;
   size_t i, k;

   for (i = 0; i + word <= size; i += word)
      for (k = 0; k < word / 2; k++)
      {
         const UINT8 byte            = bytes[i + k];

         bytes[i + k]                = bytes[i + word - 1 - k];
         bytes[i + word - 1 - k]     = byte;
      }
#else
   (void)data;
   (void)size;
   (void)word;
#endif
}

static bool load_region(rom_set_t *roms, const char *region, void *data, size_t capacity, size_t word)
{
   if (!rom_set_read_region(roms, region, (uint8_t*)data, capacity))
      return false;
   if (word > 1)
      swap_words(data, capacity, word);
   return true;
}

static bool load_needed_region(rom_set_t *roms, const char *region, void *data, size_t capacity, size_t word)
{
   if (!rom_set_region_size(roms, region))
   {
      ErrorLog("ROM region '%s' is missing.", region);
      return false;
   }
   return load_region(roms, region, data, capacity, word);
}

/* Some games write over their interrupt table, which they branch around here */
static void patch_program(model2_t *m)
{
   if (is_game(m, "zerogun"))
      m->program[0x700 / 4] = 0x08000004;
   if (is_game(m, "pltkids"))
      m->program[0x730 / 4] = 0x08000004;
   /* Power Sled has three boards in a cabinet. This one is the relay's, made the main one. */
   if (!strcmp(m->game.name, "powsledm"))
   {
      m->program[0x1571C / 4] = (m->program[0x1571C / 4] & 0xFFFFFF00) | 0x01;
      m->program[0x1584C / 4] = (m->program[0x1584C / 4] & 0xFFFFFF00) | 0x89;
      m->program[0x1585C / 4] = (m->program[0x1585C / 4] & 0xFFFF00FF) | 0xFD00;
   }
}

static bool load_roms(model2_t *m, rom_set_t *roms)
{
   const size_t samples = rom_set_region_size(roms, "samples");

   memset(m->texture_rom, 0xFF, TEXTURE_ROM);
   if (     !load_needed_region(roms, "program", m->program, PROGRAM_SIZE, 4)
         || !load_needed_region(roms, "main_data", m->main_data, DATA_SIZE, 4)
         || !(m->board >= MODEL2_B || load_needed_region(roms, "copro_tables", m->copro_tables, COPRO_TABLES, 4))
         || !load_needed_region(roms, "polygons", m->polygon_rom, POLYGON_SIZE, 4)
         || !load_region(roms, "copro_data", m->copro_data, COPRO_DATA, 4)
         || !load_region(roms, "textures", m->texture_rom, TEXTURE_ROM, 2)
         || !load_region(roms, "sound_program", m->sound_rom, SOUND_SIZE, 2)
         || !load_region(roms, "samples", m->sample_rom, SAMPLE_SIZE, 2))
      return false;
   if (samples && samples <= SAMPLE_SIZE / 2)
      memcpy(m->sample_rom + SAMPLE_SIZE / 2, m->sample_rom, SAMPLE_SIZE / 2);
   patch_program(m);
   return true;
}

static void *take(UINT8 **memory, size_t size)
{
   UINT8 *data = *memory;

   *memory    += size;
   return data;
}

static bool allocate_memory(model2_t *m)
{
   UINT8 *next = (UINT8*)calloc(1, MEMORY_SIZE);
   int i;

   if (!next)
   {
      ErrorLog("Insufficient memory for the Model 2 (needs %d MB).", MEMORY_SIZE / MB);
      return false;
   }
   m->memory          = next;
   m->ram             = (UINT32*)take(&next, RAM_SIZE);
   m->work_ram        = (UINT32*)take(&next, WORK_RAM_SIZE);
   m->buffer_ram      = (UINT32*)take(&next, BUFFER_RAM_SIZE);
   m->copro_program   = (UINT32*)take(&next, COPRO_RAM_SIZE);
   m->security_ram    = (UINT32*)take(&next, SECURITY_SIZE);
   for (i = 0; i < 2; i++)
   {
      m->texture_ram[i]  = (UINT32*)take(&next, TEXTURE_SIZE);
      m->frame_buffer[i] = (UINT16*)take(&next, FRAME_SIZE);
   }
   m->tile_ram        = (UINT16*)take(&next, TILE_RAM_SIZE);
   m->char_ram        = (UINT16*)take(&next, CHAR_RAM_SIZE);
   m->palette_ram     = (UINT16*)take(&next, PALETTE_SIZE);
   m->colour_tables   = (UINT16*)take(&next, TABLES_SIZE);
   m->luma_ram        = (UINT8*)take(&next, LUMA_SIZE);
   m->io_ram          = (UINT8*)take(&next, IO_RAM_SIZE);
   m->backup_ram      = (UINT32*)take(&next, BACKUP_SIZE);
   m->program         = (UINT32*)take(&next, PROGRAM_SIZE);
   m->main_data       = (UINT32*)take(&next, DATA_SIZE);
   m->copro_tables    = (UINT32*)take(&next, COPRO_TABLES);
   m->copro_data      = (UINT32*)take(&next, COPRO_DATA);
   m->polygon_rom     = (UINT32*)take(&next, POLYGON_SIZE);
   m->texture_rom     = (UINT16*)take(&next, TEXTURE_ROM);
   m->sound_rom       = (UINT8*)take(&next, SOUND_SIZE);
   m->sample_rom      = (UINT8*)take(&next, SAMPLE_SIZE);
   return true;
}

static bool init_video(model2_t *m, const rom_set_t *roms)
{
   const size_t polygons   = rom_set_region_size(roms, "polygons");
   model2_memory_t memory;
   unsigned features       = 0;
   UINT32 words;
   int i;

   /* Black is not 0, and what is darker is black as well */
   for (i = 0; i < 256; i++)
      m->gamma[i]          = (UINT8)(i < 64 ? 0 : (i - 64) * 255 / 191);
   for (words = 1; words * 4 < polygons && words < POLYGON_SIZE / 4; )
      words              <<= 1;
   memory.buffer_ram       = m->buffer_ram;
   memory.palette_ram      = m->palette_ram;
   memory.colour_tables    = m->colour_tables;
   memory.luma_ram         = m->luma_ram;
   memory.sheets[0]        = m->texture_ram[0];
   memory.sheets[1]        = m->texture_ram[1];
   memory.gamma            = m->gamma;
   memory.polygon_rom      = m->polygon_rom;
   memory.texture_rom      = m->texture_rom;
   memory.polygon_rom_mask = words - 1;
   memory.texture_rom_mask = TEXTURE_ROM / 2 - 1;
   m->tables.sheets[0]     = m->texture_ram[0];
   m->tables.sheets[1]     = m->texture_ram[1];
   m->tables.lumas         = m->luma_ram;
   m->tilemap.tile_ram     = m->tile_ram;
   m->tilemap.char_ram     = m->char_ram;
   m->tilemap.palette      = m->palette;
   m->tilemap.tile_mask    = 0x3FFF;
   if (m->board >= MODEL2_B)
      features            |= MODEL2_INDEXED_LIGHTS;
   if (is_game(m, "lastbrnx"))
      features            |= MODEL2_MESHES;
   if (is_game(m, "topskatr"))
      features            |= MODEL2_TWO_MATRICES;
   m->video                = model2_video_new(&memory, features);
   if (!m->video)
      ErrorLog("Insufficient memory for the video of the Model 2.");
   else
      model2_video_set_quads(m->video, config_get_bool(m->config, "QuadRendering", false));
   return m->video != NULL;
}

static bool init_protection(model2_t *m, rom_set_t *roms)
{
   if (m->game.encryption_key)
   {
      m->protection = PROTECTION_5881;
      crypto_init(&m->crypto, m->game.encryption_key, m, read_encrypted);
   }
   else if (is_game(m, "doa"))
      m->protection = PROTECTION_0229;
   else if (!strcmp(m->game.name, "daytonam"))
      m->protection = PROTECTION_MAXX;
   else if (!strcmp(m->game.name, "daytonagtx"))
   {
      m->protection = PROTECTION_GTX;
      if (!rom_set_region_size(roms, "prot_data"))
         return true;
      if (!(m->protection_rom = (UINT8*)malloc(PROTECTION_SIZE)))
         return false;
      memset(m->protection_rom, 0xFF, PROTECTION_SIZE);
      return rom_set_read_region(roms, "prot_data", m->protection_rom, PROTECTION_SIZE);
   }
   return true;
}

static bool init_model1_sound(model2_t *m, rom_set_t *roms, const char *region, UINT8 *program, UINT8 *samples)
{
   if (!rom_set_region_size(roms, region))
      return true;
   if (     !load_region(roms, region, program, SOUND_SIZE, 2)
         || !load_region(roms, "mpcm1", samples, PCM_SIZE, 1)
         || !load_region(roms, "mpcm2", samples + PCM_SIZE, PCM_SIZE, 1))
      return false;
   if (!(m->model1_sound = (model1_sound_t*)malloc(sizeof(*m->model1_sound))))
      return false;
   model1_sound_init(m->model1_sound, program, samples, samples + PCM_SIZE, m, receive_from_sound);
   return true;
}

/* The board for MPEG music, as games of the Model 3 have it */
static bool init_music(model2_t *m, rom_set_t *roms)
{
   const bool is_type2 = !strcmp(m->game.mpeg_board, "DSB2");

   if (!rom_set_region_size(roms, "mpeg_program") || !(is_type2 || !strcmp(m->game.mpeg_board, "DSB1")))
      return true;
   if (     !(m->music_rom = (UINT8*)calloc(1, DSB_MPEG_ROM_SIZE + MUSIC_PROGRAM_SIZE))
         || !load_region(roms, "mpeg_music", m->music_rom, DSB_MPEG_ROM_SIZE, 1)
         || !load_region(roms, "mpeg_program", m->music_rom + DSB_MPEG_ROM_SIZE, MUSIC_PROGRAM_SIZE, is_type2 ? 2 : 1))
      return false;
   m->dsb = dsb_create(is_type2 ? DSB_TYPE_2 : DSB_TYPE_1, m->music_rom + DSB_MPEG_ROM_SIZE, m->music_rom,
         config_get_bool(m->config, "EmulateDSB", false));
   return m->dsb != NULL;
}

static bool init_sound(model2_t *m, rom_set_t *roms)
{
   UINT8 *program;

   if (m->board == MODEL2_ORIGINAL)
      return init_model1_sound(m, roms, "sound_program", m->sound_rom, m->sample_rom);
   if (rom_set_region_size(roms, "m1_sound_program"))
   {
      /* A deluxe cabinet, which has both */
      if (!(m->second_sound = (model2_second_sound_t*)calloc(1, sizeof(*m->second_sound) + SOUND_SIZE + 2 * PCM_SIZE)))
         return false;
      m->second_sound->resampler.filter = m->second_sound->filter;
      m->second_sound->resampler.rows   = MODEL2_SOUND_ROWS;
      resampler_set_rates(&m->second_sound->resampler, 3125, MODEL2_SOUND_ROWS);
      program                           = (UINT8*)(m->second_sound + 1);
      if (!init_model1_sound(m, roms, "m1_sound_program", program, program + SOUND_SIZE))
         return false;
   }
   if (!rom_set_region_size(roms, "sound_program"))
      return true;
   if (!init_music(m, roms))
      return false;
   m->has_sound = sound_board_init(&m->sound_board, m->sound_rom, m->sample_rom, config_get_float(m->config, "Balance", 0.0f),
         config_get_float(m->config, "BalanceLeftRight", 0.0f), config_get_float(m->config, "BalanceFrontRear", 0.0f));
   if (!m->has_sound)
      return false;
   m->sound_board.dsb = m->dsb;
   return true;
}

static UINT8 wheel_position(void *object, unsigned axis)
{
   const model2_t *m = (const model2_t*)object;

   (void)axis;
   return m->inputs ? (UINT8)m->inputs->steering.value : 0x80;
}

static void wheel_effect(void *object, unsigned axis, int effect, float force)
{
   model2_t *m = (model2_t*)object;

   (void)axis;
   if (m->inputs)
      inputs_effect(m->inputs, &m->inputs->steering, effect, force);
}

/* The board of the wheel. Games do without if its ROM is not there. */
static bool init_drive(model2_t *m, rom_set_t *roms)
{
   drive_board_host_t host;

   if (m->game.drive_board != DRIVE_BOARD_TYPE_WHEEL || !rom_set_region_size(roms, "driveboard_program"))
      return true;
   m->drive      = (model2_drive_t*)calloc(1, sizeof(*m->drive));
   if (!m->drive)
      return false;
   if (!rom_set_read_region(roms, "driveboard_program", m->drive->rom, sizeof(m->drive->rom)))
   {
      free(m->drive);
      m->drive   = NULL;
      return true;
   }
   memset(&host, 0, sizeof(host));
   host.object   = m;
   host.position = wheel_position;
   host.effect   = wheel_effect;
   model2_drive_init(m->drive, m->board >= MODEL2_B ? MODEL2_DRIVE_CTC : MODEL2_DRIVE_TIMED, &host);
   return true;
}

static int board_of(const game_t *game)
{
   if (!strcmp(game->stepping, "2"))
      return MODEL2_ORIGINAL;
   if (!strcmp(game->stepping, "2A"))
      return MODEL2_A;
   if (!strcmp(game->stepping, "2B"))
      return MODEL2_B;
   if (!strcmp(game->stepping, "2C"))
      return MODEL2_C;
   return -1;
}

bool model2_is_for(const game_t *game)
{
   return game->stepping[0] == '2' && !strchr(game->stepping, '.');
}

bool model2_load(model2_t *m, const game_t *game, rom_set_t *roms)
{
   unsigned i;

   m->game           = *game;
   m->board          = board_of(game);
   if (m->board < 0)
   {
      ErrorLog("'%s' is a game for the Model %s, which is not supported yet.", game->title, game->stepping);
      return false;
   }
   for (i = 0; i < ARRAY_SIZE(controls_of_games); i++)
      if (is_game(m, controls_of_games[i].game))
         m->controls = controls_of_games[i].controls;
   m->skis           = is_game(m, "skisuprg");
   m->slider         = m->skis || is_game(m, "manxtt");
   m->seat           = is_game(m, "rchase2");
   m->fifo_words     = 8;
   if (m->board == MODEL2_B)
   {
      m->fifo_words  = 16;
      m->sharc       = (sharc_t*)malloc(sizeof(*m->sharc));
      if (!m->sharc)
         return false;
      m->sharc_ports.object = m;
      m->sharc_ports.read   = sharc_read;
      m->sharc_ports.write  = sharc_write;
      sharc_init(m->sharc, &m->sharc_ports);
   }
   if (m->board == MODEL2_C)
   {
      m->tgpx4       = (mb86235_t*)malloc(sizeof(*m->tgpx4));
      if (!m->tgpx4)
         return false;
      m->tgpx4_ports.object      = m;
      m->tgpx4_ports.read        = tgpx4_read;
      m->tgpx4_ports.write       = tgpx4_write;
      m->tgpx4_ports.read_fifo   = tgpx4_read_fifo;
      m->tgpx4_ports.write_fifo  = tgpx4_write_fifo;
      m->tgpx4_ports.test_fifos  = tgpx4_test_fifos;
      m->tgpx4_ports.clear_fifos = tgpx4_clear_fifos;
      mb86235_init(m->tgpx4, &m->tgpx4_ports);
   }

   if (!allocate_memory(m) || !load_roms(m, roms) || !init_protection(m, roms) || !init_video(m, roms) || !init_sound(m, roms)
         || !init_drive(m, roms))
      return false;
   bus_init(&m->bus, m);
   m->bus.read8      = read8;
   m->bus.read16     = read16;
   m->bus.read32     = read32;
   m->bus.write8     = write8;
   m->bus.write16    = write16;
   m->bus.write32    = write32;
   i960_init(&m->main_cpu, &m->bus, is_burst);
   m->main_cpu.steady = is_steady;
   if (m->board == MODEL2_ORIGINAL)   /* the upper half of its RAM is ROM */
      memcpy(&m->ram[RAM_SIZE / 8], &m->program[0x20000 / 4], RAM_SIZE / 2);
   map_memory(m);
   m->copro_ports.object     = m;
   m->copro_ports.read_io    = copro_read_io;
   m->copro_ports.write_io   = copro_write_io;
   m->copro_ports.read_port  = copro_read_port;
   m->copro_ports.write_port = copro_write_port;
   mb86233_init(&m->copro, &m->copro_ports, m->copro_program, COPRO_RAM_SIZE / 4);
   uart_init(&m->uart, m, send_to_sound, check_uart);
   eeprom_init(&m->eeprom);
   model2_clear_nvram(m);

   InfoLog("Title:          %s%s%s%s", game->title, *game->version ? " (" : "", game->version, *game->version ? ")" : "");
   InfoLog("ROM Set:        %s", game->name);
   InfoLog("Developer:      %s", game->manufacturer);
   InfoLog("Year:           %u", game->year);
   InfoLog("Hardware:       Model %s", game->stepping);
   if (m->drive)
      InfoLog("Extra Hardware: Drive Board");
   return true;
}

model2_t *model2_create(const config_t *config)
{
   model2_t *m  = (model2_t*)calloc(1, sizeof(*m));

   if (!m)
      return NULL;
   m->config    = config;
   m->running   = MODEL2_NUM_CPUS;
   m->guns[0]   = 0x0E9;
   m->guns[1]   = 0x180;
   m->guns[2]   = 0x0E9;
   m->guns[3]   = 0x17B;
   return m;
}

void model2_free(model2_t *m)
{
   if (!m)
      return;
   net_packet_connect(NULL, NULL, 1);
   net_link_connect(NULL, NULL);
   if (m->has_sound)
      free(m->sound_board.memory_pool);
   free(m->sharc);
   free(m->tgpx4);
   free(m->dsb);
   free(m->music_rom);
   free(m->model1_sound);
   free(m->second_sound);
   free(m->drive);
   model2_video_free(m->video);
   free(m->protection_rom);
   free(m->memory);
   free(m);
}
