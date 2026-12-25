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

#include "SoundBoard.h"
#include "OSD/Logger.h"

/* Offsets of memory regions within sound board's pool */
#define OFFSET_RAM1             0           /* 1 MB SCSP1 RAM */
#define OFFSET_RAM2             0x100000    /* 1 MB SCSP2 RAM */
#define OFFSET_MUSIC            0x200000    /* a frame of stereo music */
#define LENGTH_MUSIC            (2*sizeof(float)*SOUND_BOARD_MAX_FRAMES)

#define MEMORY_POOL_SIZE        (0x100000 + 0x100000 + LENGTH_MUSIC)

#define UPDATE_ROM_BANKS(board) \
   ((board)->sample_bank = &(board)->sample_rom[((board)->ctrl_reg & 0x10) ? 0x800000 : 0x000000])


/******************************************************************************
 68K Address Space Handlers
******************************************************************************/

static UINT8 sound_read8(void *object, UINT32 a)
{
   sound_board_t *board = (sound_board_t *)object;

   switch ((a>>20)&0xF)
   {
   case 0x0:   /* SCSP RAM 1 (master): 000000-0FFFFF */
      return board->ram1[a^1];

   case 0x1:   /* SCSP registers (master): 100000-10FFFF, mirrored up to 1FFFFF */
      return SCSP_r8(0, a);

   case 0x2:   /* SCSP RAM 2 (slave): 200000-2FFFFF */
      return board->ram2[(a&0x0FFFFF)^1];

   case 0x3:   /* SCSP registers (slave): 300000-30FFFF, mirrored up to 3FFFFF */
      return SCSP_r8(1, a);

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

   switch ((a>>20)&0xF)
   {
   case 0x0:
      memcpy(&d, &board->ram1[a], sizeof(d));
      break;

   case 0x1:
      return SCSP_r16(0, a);

   case 0x2:
      memcpy(&d, &board->ram2[a&0x0FFFFF], sizeof(d));
      break;

   case 0x3:
      return SCSP_r16(1, a);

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
      memcpy(&hi, &board->ram1[a], sizeof(hi));
      memcpy(&lo, &board->ram1[a+2], sizeof(lo));
      break;

   case 0x1:
      return SCSP_r32(0, a);

   case 0x2:
      memcpy(&hi, &board->ram2[a&0x0FFFFF], sizeof(hi));
      memcpy(&lo, &board->ram2[(a+2)&0x0FFFFF], sizeof(lo));
      break;

   case 0x3:
      return SCSP_r32(1, a);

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

   switch ((a>>20)&0xF)
   {
   case 0x0:
      board->ram1[a^1] = d;
      break;

   case 0x1:
      SCSP_w8(0, a, d);
      break;

   case 0x2:
      board->ram2[(a&0x0FFFFF)^1] = d;
      break;

   case 0x3:
      SCSP_w8(1, a, d);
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
      memcpy(&board->ram1[a], &d, sizeof(d));
      break;

   case 0x1:
      SCSP_w16(0, a, d);
      break;

   case 0x2:
      memcpy(&board->ram2[a&0x0FFFFF], &d, sizeof(d));
      break;

   case 0x3:
      SCSP_w16(1, a, d);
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
      memcpy(&board->ram1[a], &hi, sizeof(hi));
      memcpy(&board->ram1[a+2], &lo, sizeof(lo));
      break;

   case 0x1:
      SCSP_w32(0, a, d);
      break;

   case 0x2:
      memcpy(&board->ram2[a&0x0FFFFF], &hi, sizeof(hi));
      memcpy(&board->ram2[(a+2)&0x0FFFFF], &lo, sizeof(lo));
      break;

   case 0x3:
      SCSP_w32(1, a, d);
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

void sound_board_write_midi(sound_board_t *board, UINT8 data)
{
   SCSP_MidiIn(data);
   if (board->dsb)
      dsb_send_command(board->dsb, data);
}

void sound_board_run_frame(sound_board_t *board, INT16 *out, unsigned frames,
      int sound_volume, int music_volume, bool flip_stereo)
{
   /* The sound volume setting is for the SCSPs only, the DSB has its own */
   const float soundVol = (float)(sound_volume < 0 ? 0 : (sound_volume > 200 ? 200 : sound_volume)) * (1.0f / 100.0f);
   float gains[SCSP_GAINS];

   gains[SCSP_GAIN_FRONT]     = board->gains[SCSP_GAIN_FRONT] * soundVol;
   gains[SCSP_GAIN_FRONT + 1] = board->gains[SCSP_GAIN_FRONT + 1] * soundVol;
   gains[SCSP_GAIN_REAR]      = board->gains[SCSP_GAIN_REAR] * soundVol;
   gains[SCSP_GAIN_REAR + 1]  = board->gains[SCSP_GAIN_REAR + 1] * soundVol;
   gains[SCSP_GAIN_MUSIC]     = board->gains[SCSP_GAIN_MUSIC];
   gains[SCSP_GAIN_MUSIC + 1] = board->gains[SCSP_GAIN_MUSIC + 1];

   if (frames > SOUND_BOARD_MAX_FRAMES)
      frames = SOUND_BOARD_MAX_FRAMES;

   if (board->dsb)
      dsb_run_frame(board->dsb, board->music, (int)frames, music_volume);

   /* The SCSPs mix the frame where the frontend takes it from */
   M68KSetContext(&board->m68k);
   SCSP_Update(out, board->dsb ? board->music : NULL, (int)frames, gains, flip_stereo != board->flip_game);
   M68KGetContext(&board->m68k);
}

void sound_board_reset(sound_board_t *board)
{
   memcpy(board->ram1, board->sound_rom, 16);   /* 68K vector table */
   board->ctrl_reg = 0;                         /* default banks */
   UPDATE_ROM_BANKS(board);
   M68KSetContext(&board->m68k);
   M68KReset();
   M68KGetContext(&board->m68k);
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
   SCSP_SaveState(file);
   if (board->dsb)
      dsb_save_state(board->dsb, file);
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
   SCSP_LoadState(file);
   if (board->dsb)
      dsb_load_state(board->dsb, file);
}

bool sound_board_init(sound_board_t *board, const UINT8 *sound_rom, const UINT8 *sample_rom,
      float balance, float balance_left_right, float balance_front_rear, bool legacy_dsp)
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
   board->music = (float *)&board->memory_pool[OFFSET_MUSIC];

   /* A balance takes from one side and leaves the other as it is. The music
    * plays on the front channels, whatever the balance of the SCSPs. */
   balance            = (balance < -100.f ? -100.f : (balance > 100.f ? 100.f : balance)) * 0.01f;
   balance_left_right = (balance_left_right < -100.f ? -100.f : (balance_left_right > 100.f ? 100.f : balance_left_right)) * 0.01f;
   balance_front_rear = (balance_front_rear < -100.f ? -100.f : (balance_front_rear > 100.f ? 100.f : balance_front_rear)) * 0.01f;
   left  = 0.5f * (balance_left_right < 0.f ? 1.f + balance_left_right : 1.f);
   right = 0.5f * (balance_left_right > 0.f ? 1.f - balance_left_right : 1.f);
   front = balance_front_rear < 0.f ? 1.f + balance_front_rear : 1.f;
   rear  = balance_front_rear > 0.f ? 1.f - balance_front_rear : 1.f;
   board->gains[SCSP_GAIN_MUSIC]     = left * front;
   board->gains[SCSP_GAIN_MUSIC + 1] = right * front;
   board->gains[SCSP_GAIN_FRONT]     = left * front * (1.0f + balance);
   board->gains[SCSP_GAIN_FRONT + 1] = right * front * (1.0f + balance);
   board->gains[SCSP_GAIN_REAR]      = left * rear * (1.0f - balance);
   board->gains[SCSP_GAIN_REAR + 1]  = right * rear * (1.0f - balance);

   bus_init(&board->bus, board);
   board->bus.read8   = sound_read8;
   board->bus.read16  = sound_read16;
   board->bus.read32  = sound_read32;
   board->bus.write8  = sound_write8;
   board->bus.write16 = sound_write16;
   board->bus.write32 = sound_write32;
   M68KInit(&board->bus, irq_ack);
   M68KGetContext(&board->m68k);

   SCSP_Init(board->ram1, board->ram2, legacy_dsp);

   return true;
}
