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
 * SoundBoard.c
 *
 * Model 3 sound board.
 *
 * Bank Switching
 * --------------
 * Banking is not fully understood. The low 2MB of the sample ROMs are
 * presumed not to be banked. From sounds that play right only with it, bit 4
 * of the control register (400001) selects the half of the sample ROM that is
 * seen at 800000-FFFFFF: the low 8 MB when clear, the high 8 MB when set.
 */

#include <stdlib.h>
#include <string.h>

#include <retro_inline.h>

#include "SoundBoard.h"
#include "OSD/Audio.h"
#include "OSD/Logger.h"

/* Offsets of memory regions within sound board's pool */
#define OFFSET_RAM1             0           /* 1 MB SCSP1 RAM */
#define OFFSET_RAM2             0x100000    /* 1 MB SCSP2 RAM */
#define OFFSET_MUSIC            0x200000    /* a frame of stereo music */
#define LENGTH_MUSIC            (2*sizeof(INT32)*SOUND_BOARD_MAX_FRAMES)
#define OFFSET_OUTPUT           (OFFSET_MUSIC + LENGTH_MUSIC)
#define LENGTH_OUTPUT           (2*sizeof(INT16)*SOUND_BOARD_MAX_FRAMES)    /* of each SCSP */

#define MEMORY_POOL_SIZE        (OFFSET_OUTPUT + 2 * LENGTH_OUTPUT)

/* The 68K runs at 11.2896 MHz, the SCSPs at twice that make a sample of 512 clocks */
#define CYCLES_PER_SAMPLE       256
/* Of the SCSPs compared to the music. There is an analog mixer behind them on the board, this
 * is by ear. */
#define SCSP_LEVEL              4
/* The most samples the 68K is ahead of what the SCSPs read of its RAM */
#define MAX_SLICE               32

#define UPDATE_ROM_BANKS(board) \
   ((board)->sample_bank = &(board)->sample_rom[((board)->ctrl_reg & 0x10) ? 0x800000 : 0x000000])


/******************************************************************************
 The 68K and the SCSPs
******************************************************************************/

#define SCSP_MONITOR            0x408

/* Runs the chips up to sample @to of the frame */
static void render(sound_board_t *board, int to)
{
   const int count = to - board->rendered;
   int i;

   if (count <= 0)
      return;
   for (i = 0; i < 2; i++)
   {
      /* Only the last sample is seen of what is watched */
      if (board->monitor[i].at >= 0 && board->monitor[i].at < to)
      {
         scsp_write(&board->scsp[i], SCSP_MONITOR, board->monitor[i].data, 0xFFFF);
         board->monitor[i].at = -1;
      }
   }
   scsp_run(&board->scsp[0], board->output[0] + 2 * board->rendered, count);
   scsp_run(&board->scsp[1], board->output[1] + 2 * board->rendered, count);
   board->rendered = to;
}

/* The sample the 68K is at */
static int position(const sound_board_t *board)
{
   return board->slice_start + (board->overrun + m68k_cycles_run()) / CYCLES_PER_SAMPLE;
}

/* And the one that the chips have to get to for it, which is not after the end of the slice */
static int rendered_position(const sound_board_t *board)
{
   const int now = position(board);

   return now < board->slice_end ? now : board->slice_end;
}

/* The 68K accesses a register: the chips get to the sample that it is at */
static void catch_up(sound_board_t *board)
{
   render(board, rendered_position(board));
}

/* It may have changed when the next interrupt comes, or whether there is one. */
static void interrupts_changed(sound_board_t *board)
{
   const int now  = position(board);
   const int left = board->slice_end - board->rendered;
   int next;

   M68KSetIRQ(board->scsp[0].irq);
   if (left <= 1)
      return;
   next = scsp_until_irq(&board->scsp[0], left);
   if (next < left)
   {
      /* The end of the slice comes closer, but not before now */
      const int end = board->rendered + next > now ? board->rendered + next : now + 1;
      if (end < board->slice_end)
      {
         m68k_modify_timeslice(-(board->slice_end - end) * CYCLES_PER_SAMPLE);
         board->slice_end = end;
      }
   }
}

static UINT16 read_scsp(sound_board_t *board, int chip, UINT32 addr, UINT16 mask)
{
   UINT16 data;

   if ((addr & 0xFFE) == SCSP_MONITOR)
   {
      /* Some sound programs look at it all the time. That takes no more than the slot. */
      const int now   = rendered_position(board);
      const int count = now - board->rendered;
      const int at    = board->monitor[chip].at;

      if (count > 0 && scsp_look_ahead(&board->scsp[chip],
               at >= 0 && at < now ? board->monitor[chip].data >> 11 : board->scsp[chip].monitor_slot, count, &data))
         return data;
   }
   catch_up(board);
   data = scsp_read(&board->scsp[chip], addr, mask);
   if (chip == 0)
      M68KSetIRQ(board->scsp[0].irq);     /* reading takes a MIDI byte */
   return data;
}

static void write_scsp(sound_board_t *board, int chip, UINT32 addr, UINT16 data, UINT16 mask)
{
   /* The sound programs do this all the time, and seldom look at what it shows. There is no
    * need to run the chips for it. The slot is in the upper byte, most write only that one. */
   if ((addr & 0xFFE) == SCSP_MONITOR)
   {
      const int now = rendered_position(board);

      if (!(mask & 0xFF00))
         return;
      if (board->monitor[chip].at >= 0 && board->monitor[chip].at < now)
         scsp_write(&board->scsp[chip], SCSP_MONITOR, board->monitor[chip].data, 0xFFFF);
      board->monitor[chip].at   = now;
      board->monitor[chip].data = data;
      return;
   }
   catch_up(board);
   scsp_write(&board->scsp[chip], addr, data, mask);
   if (chip == 0 && (addr & 0xFC0) == 0x400)
      interrupts_changed(board);
}

/* The RAM of the chips is that of the 68K, too: samples may be written while they are played, and
 * the ring buffers of the effects cleared or looked at */
static void share_ram(sound_board_t *board, int chip, unsigned uses)
{
   catch_up(board);
   if (uses & SCSP_PAGE_EFFECTS)
      scsp_flush(&board->scsp[chip]);
}

static INLINE void before_read(sound_board_t *board, int chip, UINT32 addr)
{
   const unsigned uses = SCSP_PAGE_USES(&board->scsp[chip], addr);

   if (uses & SCSP_PAGE_WRITES)
      share_ram(board, chip, uses);
}

static INLINE void before_write(sound_board_t *board, int chip, UINT32 addr)
{
   const unsigned uses = SCSP_PAGE_USES(&board->scsp[chip], addr);

   if (uses)
   {
      const int count = rendered_position(board) - board->rendered;

      /* Music is written long before it is played */
      if (count > 0 && ((uses & SCSP_PAGE_EFFECTS) || count > SCSP_MAX_BLOCK || scsp_plays_soon(&board->scsp[chip], addr)))
         share_ram(board, chip, uses);
      else if (count <= 0 && (uses & SCSP_PAGE_EFFECTS))
         scsp_flush(&board->scsp[chip]);
   }
}

/******************************************************************************
 68K Address Space Handlers
******************************************************************************/

static UINT8 sound_read8(void *object, UINT32 a)
{
   sound_board_t *board = (sound_board_t *)object;

   /* SCSP RAM 1 (master): 000000-0FFFFF, where most is */
   if (!(a & 0xF00000))
   {
      before_read(board, 0, a);
      return board->ram1[a^1];
   }

   switch ((a>>20)&0xF)
   {
   case 0x1:   /* SCSP registers (master): 100000-10FFFF, mirrored up to 1FFFFF */
      return (UINT8)(a & 1 ? read_scsp(board, 0, a, 0x00FF) : read_scsp(board, 0, a, 0xFF00) >> 8);

   case 0x2:   /* SCSP RAM 2 (slave): 200000-2FFFFF */
      before_read(board, 1, a);
      return board->ram2[(a&0x0FFFFF)^1];

   case 0x3:   /* SCSP registers (slave): 300000-30FFFF, mirrored up to 3FFFFF */
      return (UINT8)(a & 1 ? read_scsp(board, 1, a, 0x00FF) : read_scsp(board, 1, a, 0xFF00) >> 8);

   case 0x6:   /* Program ROM: 600000-67FFFF, mirrored up to 6FFFFF */
      return board->sound_rom[(a&0x07FFFF)^1];

   case 0x8:   /* Sample ROM bank: 800000-FFFFFF */
   case 0x9:
   case 0xA:
   case 0xB:
   case 0xC:
   case 0xD:
   case 0xE:
   case 0xF:
      return board->sample_bank[(a&0x7FFFFF)^1];
   }

   return 0;
}

static UINT16 sound_read16(void *object, UINT32 a)
{
   sound_board_t *board = (sound_board_t *)object;
   UINT16 d = 0;

   if (!(a & 0xF00000))
   {
      before_read(board, 0, a);
      memcpy(&d, &board->ram1[a], sizeof(d));
      return d;
   }

   switch ((a>>20)&0xF)
   {
   case 0x1:
      return read_scsp(board, 0, a, 0xFFFF);

   case 0x2:
      before_read(board, 1, a);
      memcpy(&d, &board->ram2[a&0x0FFFFF], sizeof(d));
      break;

   case 0x3:
      return read_scsp(board, 1, a, 0xFFFF);

   case 0x6:
      memcpy(&d, &board->sound_rom[a&0x07FFFF], sizeof(d));
      break;

   case 0x8:
   case 0x9:
   case 0xA:
   case 0xB:
   case 0xC:
   case 0xD:
   case 0xE:
   case 0xF:
      memcpy(&d, &board->sample_bank[a&0x7FFFFF], sizeof(d));
      break;
   }

   return d;
}

static UINT32 sound_read32(void *object, UINT32 a)
{
   sound_board_t *board = (sound_board_t *)object;
   UINT16 hi = 0, lo = 0;

   switch ((a>>20)&0xF)
   {
   case 0x0:
      before_read(board, 0, a);
      before_read(board, 0, a + 2);
      memcpy(&hi, &board->ram1[a], sizeof(hi));
      memcpy(&lo, &board->ram1[a+2], sizeof(lo));
      break;

   case 0x1:
      hi = read_scsp(board, 0, a, 0xFFFF);
      lo = read_scsp(board, 0, a + 2, 0xFFFF);
      break;

   case 0x2:
      before_read(board, 1, a);
      before_read(board, 1, a + 2);
      memcpy(&hi, &board->ram2[a&0x0FFFFF], sizeof(hi));
      memcpy(&lo, &board->ram2[(a+2)&0x0FFFFF], sizeof(lo));
      break;

   case 0x3:
      hi = read_scsp(board, 1, a, 0xFFFF);
      lo = read_scsp(board, 1, a + 2, 0xFFFF);
      break;

   case 0x6:
      memcpy(&hi, &board->sound_rom[a&0x07FFFF], sizeof(hi));
      memcpy(&lo, &board->sound_rom[(a+2)&0x07FFFF], sizeof(lo));
      break;

   case 0x8:
   case 0x9:
   case 0xA:
   case 0xB:
   case 0xC:
   case 0xD:
   case 0xE:
   case 0xF:
      memcpy(&hi, &board->sample_bank[a&0x7FFFFF], sizeof(hi));
      memcpy(&lo, &board->sample_bank[(a+2)&0x7FFFFF], sizeof(lo));
      break;
   }

   return ((UINT32)hi<<16)|lo;
}

static void sound_write8(void *object, UINT32 a, UINT8 d)
{
   sound_board_t *board = (sound_board_t *)object;

   if (!(a & 0xF00000))
   {
      before_write(board, 0, a);
      board->ram1[a^1] = d;
      return;
   }

   switch ((a>>20)&0xF)
   {
   case 0x1:
      if (a & 1)
         write_scsp(board, 0, a, d, 0x00FF);
      else
         write_scsp(board, 0, a, (UINT16)(d << 8), 0xFF00);
      break;

   case 0x2:
      before_write(board, 1, a);
      board->ram2[(a&0x0FFFFF)^1] = d;
      break;

   case 0x3:
      if (a & 1)
         write_scsp(board, 1, a, d, 0x00FF);
      else
         write_scsp(board, 1, a, (UINT16)(d << 8), 0xFF00);
      break;

   default:
      if (a == 0x400001)
      {
         board->ctrl_reg = d;
         UPDATE_ROM_BANKS(board);
      }
      break;
   }
}

static void sound_write16(void *object, UINT32 a, UINT16 d)
{
   sound_board_t *board = (sound_board_t *)object;

   switch ((a>>20)&0xF)
   {
   case 0x0:
      before_write(board, 0, a);
      memcpy(&board->ram1[a], &d, sizeof(d));
      break;

   case 0x1:
      write_scsp(board, 0, a, d, 0xFFFF);
      break;

   case 0x2:
      before_write(board, 1, a);
      memcpy(&board->ram2[a&0x0FFFFF], &d, sizeof(d));
      break;

   case 0x3:
      write_scsp(board, 1, a, d, 0xFFFF);
      break;
   }
}

static void sound_write32(void *object, UINT32 a, UINT32 d)
{
   sound_board_t *board = (sound_board_t *)object;
   UINT16 hi = (UINT16)(d>>16), lo = (UINT16)d;

   switch ((a>>20)&0xF)
   {
   case 0x0:
      before_write(board, 0, a);
      before_write(board, 0, a + 2);
      memcpy(&board->ram1[a], &hi, sizeof(hi));
      memcpy(&board->ram1[a+2], &lo, sizeof(lo));
      break;

   case 0x1:
      write_scsp(board, 0, a, hi, 0xFFFF);
      write_scsp(board, 0, a + 2, lo, 0xFFFF);
      break;

   case 0x2:
      before_write(board, 1, a);
      before_write(board, 1, a + 2);
      memcpy(&board->ram2[a&0x0FFFFF], &hi, sizeof(hi));
      memcpy(&board->ram2[(a+2)&0x0FFFFF], &lo, sizeof(lo));
      break;

   case 0x3:
      write_scsp(board, 1, a, hi, 0xFFFF);
      write_scsp(board, 1, a + 2, lo, 0xFFFF);
      break;
   }
}

/* Interrupts are autovectored and stay until the SCSP takes them back */
static int irq_ack(int irqLevel)
{
   (void)irqLevel;
   return M68K_IRQ_AUTOVECTOR;
}


/******************************************************************************
 Sound Board Interface
******************************************************************************/

void sound_board_write_midi(sound_board_t *board, UINT8 data, UINT32 time)
{
   if (board->dsb)
      dsb_send_command(board->dsb, data, time);
   if (board->queued == SOUND_BOARD_QUEUE)
   {
      ErrorLog("Too many commands for the sound board.");
      return;
   }
   board->queue[board->queued].time   = time;
   board->queue[board->queued++].data = data;
}

/*
 * The 68K runs up to where something happens that it has not brought about: a byte from the
 * main board or a timer of the SCSP. In between the chips follow it.
 */
static void run_board(sound_board_t *board, int frames)
{
   int sent = 0;
   int i;

   board->rendered      = 0;
   /* An interrupt that is pending already puts its frame on the stack before there is a slice */
   board->slice_start   = 0;
   board->slice_end     = 0;
   board->monitor[0].at = -1;
   board->monitor[1].at = -1;
   while (board->rendered < frames)
   {
      const int now = board->rendered;
      int next      = now + MAX_SLICE < frames ? now + MAX_SLICE : frames;
      int cycles;

      while (sent < board->queued)
      {
         const UINT32 time = board->queue[sent].time;
         const int at      = time < 65536 ? (int)((time * (UINT32)frames) >> 16) : frames;

         if (at > now)
         {
            if (at < next)
               next = at;
            break;
         }
         /* It waits if the 68K has not taken the ones before yet */
         if (!scsp_midi_in(&board->scsp[0], board->queue[sent].data))
         {
            next = now + 1;
            break;
         }
         sent++;
      }
      M68KSetIRQ(board->scsp[0].irq);

      board->slice_start = now;
      board->slice_end   = now + scsp_until_irq(&board->scsp[0], next - now);
      cycles             = (board->slice_end - now) * CYCLES_PER_SAMPLE - board->overrun;
      if (cycles > 0)
      {
         const int ran  = M68KRun(cycles);
         /* It may have been given less in the meantime */
         board->overrun = ran + board->overrun - (board->slice_end - now) * CYCLES_PER_SAMPLE;
      }
      else
         board->overrun = -cycles;
      render(board, board->slice_end);
   }

   scsp_flush(&board->scsp[0]);
   scsp_flush(&board->scsp[1]);
   for (i = 0; i < 2; i++)
      if (board->monitor[i].at >= 0)
         scsp_write(&board->scsp[i], SCSP_MONITOR, board->monitor[i].data, 0xFFFF);

   /* What has not arrived yet does in the next frame */
   board->queued -= sent;
   memmove(board->queue, board->queue + sent, (size_t)board->queued * sizeof(board->queue[0]));
   for (sent = 0; sent < board->queued; sent++)
      board->queue[sent].time = board->queue[sent].time > 65536 ? board->queue[sent].time - 65536 : 0;
}

void sound_board_run_frame(sound_board_t *board, INT16 *out, unsigned frames,
      int sound_volume, int music_volume, bool flip_stereo)
{
   /* The sound volume setting is for the SCSPs only, the DSB has its own */
   const int volume   = sound_volume < 0 ? 0 : (sound_volume > 200 ? 200 : sound_volume);
   const int first    = flip_stereo != board->flip_game ? 1 : 0;
   const INT16 *front = board->output[0];
   const INT16 *rear  = board->output[1];
   int side;

   if (frames > SOUND_BOARD_MAX_FRAMES)
      frames = SOUND_BOARD_MAX_FRAMES;

   if (board->dsb)
      dsb_run_frame(board->dsb, board->music, (int)frames, music_volume);

   M68KSetContext(&board->m68k);
   run_board(board, (int)frames);
   M68KGetContext(&board->m68k);

   /* The four channels and the music become the stereo output */
   for (side = 0; side < 2; side++)
   {
      /* The SCSPs' samples have 16 bits, the 12 that they lack are in the factor */
      const INT64 from_front = (INT64)board->gains[SOUND_GAIN_FRONT + side] * volume * SCSP_LEVEL * 4096;
      const INT64 from_rear  = (INT64)board->gains[SOUND_GAIN_REAR + side] * volume * SCSP_LEVEL * 4096;
      const INT64 front_factor = AUDIO_FACTOR(from_front, 65536 * 100);
      const INT64 rear_factor  = AUDIO_FACTOR(from_rear, 65536 * 100);
      const INT64 music_factor = AUDIO_FACTOR(board->gains[SOUND_GAIN_MUSIC + side], 65536);
      INT16 *to                = out + (side ^ first);
      unsigned i;

      if (board->dsb)
      {
         for (i = 0; i < frames; i++)
         {
            const INT64 sum = front[2 * i + side] * front_factor + rear[2 * i + side] * rear_factor
                  + board->music[2 * i + side] * music_factor;

            to[2 * i]       = AUDIO_OUTPUT(sum);
         }
      }
      else
      {
         for (i = 0; i < frames; i++)
         {
            const INT64 sum = front[2 * i + side] * front_factor + rear[2 * i + side] * rear_factor;

            to[2 * i]       = AUDIO_OUTPUT(sum);
         }
      }
   }
}

void sound_board_reset(sound_board_t *board)
{
   memcpy(board->ram1, board->sound_rom, 16);   /* 68K vector table */
   board->ctrl_reg = 0;                         /* default banks */
   UPDATE_ROM_BANKS(board);
   M68KSetContext(&board->m68k);
   M68KReset();
   M68KGetContext(&board->m68k);
   scsp_init(&board->scsp[0], (UINT16 *)board->ram1);
   scsp_init(&board->scsp[1], (UINT16 *)board->ram2);
   board->overrun   = 0;
   board->queued    = 0;
   if (board->dsb)
      dsb_reset(board->dsb);
}

void sound_board_save_state(sound_board_t *board, blockfile_t *file)
{
   blockfile_new_block(file, "Sound Board", "Src/Model3/SoundBoard.cpp");
   blockfile_write(file, board->ram1, 0x100000);
   blockfile_write(file, board->ram2, 0x100000);
   blockfile_write(file, &board->ctrl_reg, sizeof(board->ctrl_reg));

   M68KSetContext(&board->m68k);
   M68KSaveState(file, "Sound Board 68K");
   scsp_save_state(&board->scsp[0], file, "SCSP 1");
   scsp_save_state(&board->scsp[1], file, "SCSP 2");
   blockfile_new_block(file, "Sound Link", "Src/Model3/SoundBoard.c");
   blockfile_write(file, &board->overrun, sizeof(board->overrun));
   blockfile_write(file, &board->queued, sizeof(board->queued));
   blockfile_write(file, board->queue, sizeof(board->queue));
   if (board->dsb)
      dsb_save_state(board->dsb, file);
}

/*
 * States of before had other SCSPs. Their registers are the same, so that the program goes on
 * with what it has set up. What was playing has stopped.
 */
static void write_registers(scsp_t *chip, UINT32 addr, const UINT16 *data, int count)
{
   int i;
   for (i = 0; i < count; i++)
      scsp_write(chip, addr + (UINT32)i * 2, data[i], 0xFFFF);
}

static void load_old_state(sound_board_t *board, blockfile_t *file)
{
   UINT8 other[512];      /* what there is no use for */
   UINT16 words[512];
   int i, slot;

   if (!blockfile_find_block(file, "SCSP x 2"))
   {
      ErrorLog("Unable to load SCSP state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, other, 314);
   for (i = 0; i < 2; i++)
   {
      scsp_t *chip = &board->scsp[i];
      UINT16 common[24];

      scsp_init(chip, chip->ram);
      blockfile_read(file, common, sizeof(common));
      blockfile_read(file, other, 2);
      for (slot = 0; slot < SCSP_SLOTS; slot++)
      {
         blockfile_read(file, words, 32);
         words[0] &= ~0x1800;
         write_registers(chip, (UINT32)slot * 0x20, words, 12);
         blockfile_read(file, other, 71);
      }
      blockfile_read(file, other, 8);
      blockfile_read(file, words, 128);
      write_registers(chip, 0x700, words, 64);
      blockfile_read(file, words, 64);
      write_registers(chip, 0x780, words, 32);
      blockfile_read(file, words, 1024);
      write_registers(chip, 0x800, words, 512);
      blockfile_read(file, other, 512);                           /* TEMP */
      blockfile_read(file, other, 128 + 4 + 64 + 4 + 32 + 1 + 4);

      write_registers(chip, 0x400, common, 2);
      write_registers(chip, 0x418, common + 0x18 / 2, 4);         /* timers and their enable bits */
      write_registers(chip, 0x424, common + 0x24 / 2, 3);
   }
}

void sound_board_load_state(sound_board_t *board, blockfile_t *file)
{
   if (!blockfile_find_block(file, "Sound Board"))
   {
      ErrorLog("Unable to load sound board state. Save state file is corrupt.");
      return;
   }

   blockfile_read(file, board->ram1, 0x100000);
   blockfile_read(file, board->ram2, 0x100000);
   blockfile_read(file, &board->ctrl_reg, sizeof(board->ctrl_reg));
   UPDATE_ROM_BANKS(board);

   M68KSetContext(&board->m68k);   /* the context's callbacks are kept */
   M68KLoadState(file, "Sound Board 68K");
   M68KGetContext(&board->m68k);
   if (     !scsp_load_state(&board->scsp[0], file, "SCSP 1")
         || !scsp_load_state(&board->scsp[1], file, "SCSP 2"))
      load_old_state(board, file);
   board->overrun   = 0;
   board->queued    = 0;
   if (blockfile_find_block(file, "Sound Link"))
   {
      blockfile_read(file, &board->overrun, sizeof(board->overrun));
         blockfile_read(file, &board->queued, sizeof(board->queued));
      blockfile_read(file, board->queue, sizeof(board->queue));
      if (board->queued < 0 || board->queued > SOUND_BOARD_QUEUE)
         board->queued = 0;
      if (board->overrun < 0 || board->overrun > 0x10000)
         board->overrun = 0;
   }
   if (board->dsb)
      dsb_load_state(board->dsb, file);
}

/* The balances are settings, which are not that exact */
static INT32 to_gain(float gain)
{
   return (INT32)(gain * 65536.0f + 0.5f);
}

bool sound_board_init(sound_board_t *board, const UINT8 *sound_rom, const UINT8 *sample_rom,
      float balance, float balance_left_right, float balance_front_rear)
{
   float left, right, front, rear;

   memset(board, 0, sizeof(*board));

   board->sound_rom  = sound_rom;
   board->sample_rom = sample_rom;
   UPDATE_ROM_BANKS(board);

   board->memory_pool = (UINT8 *)calloc(1, MEMORY_POOL_SIZE);
   if (!board->memory_pool)
      return false;

   board->ram1  = &board->memory_pool[OFFSET_RAM1];
   board->ram2  = &board->memory_pool[OFFSET_RAM2];
   board->music = (INT32 *)&board->memory_pool[OFFSET_MUSIC];
   board->output[0] = (INT16 *)&board->memory_pool[OFFSET_OUTPUT];
   board->output[1] = (INT16 *)&board->memory_pool[OFFSET_OUTPUT + LENGTH_OUTPUT];

   /* A balance takes from one side and leaves the other as it is. The music
    * plays on the front channels, whatever the balance of the SCSPs. */
   balance            = (balance < -100.f ? -100.f : (balance > 100.f ? 100.f : balance)) * 0.01f;
   balance_left_right = (balance_left_right < -100.f ? -100.f : (balance_left_right > 100.f ? 100.f : balance_left_right)) * 0.01f;
   balance_front_rear = (balance_front_rear < -100.f ? -100.f : (balance_front_rear > 100.f ? 100.f : balance_front_rear)) * 0.01f;
   left  = 0.5f * (balance_left_right < 0.f ? 1.f + balance_left_right : 1.f);
   right = 0.5f * (balance_left_right > 0.f ? 1.f - balance_left_right : 1.f);
   front = balance_front_rear < 0.f ? 1.f + balance_front_rear : 1.f;
   rear  = balance_front_rear > 0.f ? 1.f - balance_front_rear : 1.f;
   board->gains[SOUND_GAIN_MUSIC]     = to_gain(left * front);
   board->gains[SOUND_GAIN_MUSIC + 1] = to_gain(right * front);
   board->gains[SOUND_GAIN_FRONT]     = to_gain(left * front * (1.0f + balance));
   board->gains[SOUND_GAIN_FRONT + 1] = to_gain(right * front * (1.0f + balance));
   board->gains[SOUND_GAIN_REAR]      = to_gain(left * rear * (1.0f - balance));
   board->gains[SOUND_GAIN_REAR + 1]  = to_gain(right * rear * (1.0f - balance));

   bus_init(&board->bus, board);
   board->bus.read8   = sound_read8;
   board->bus.read16  = sound_read16;
   board->bus.read32  = sound_read32;
   board->bus.write8  = sound_write8;
   board->bus.write16 = sound_write16;
   board->bus.write32 = sound_write32;
   board->bus.rom       = board->sound_rom;
   board->bus.rom_start = 0x600000;
   board->bus.rom_size  = board->sound_rom ? 0x80000 : 0;
   M68KInit(&board->bus, irq_ack);
   M68KGetContext(&board->m68k);

   scsp_init(&board->scsp[0], (UINT16 *)board->ram1);
   scsp_init(&board->scsp[1], (UINT16 *)board->ram2);

   return true;
}
