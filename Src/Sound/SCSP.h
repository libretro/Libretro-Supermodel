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
 * SCSP.h
 *
 * The two SCSPs (Sega Custom Sound Processor) of the sound board and the
 * 68K that programs them. The first chip is the master: it has the timers,
 * the interrupts and the MIDI port.
 */

#ifndef INCLUDED_SCSP_H
#define INCLUDED_SCSP_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_SCSP 2

/*
 * @ram1, @ram2: the 1 MB of sound RAM of each chip, in the byte order of the
 * host. The 68K context of the sound board has to be the active one when the
 * chips are used.
 */
void SCSP_Init(UINT8 *ram1, UINT8 *ram2, bool legacy_dsp);

/* Register accesses of the 68K. @chip: 0 is the master */
void SCSP_w8(int chip, UINT32 addr, UINT8 val);
void SCSP_w16(int chip, UINT32 addr, UINT16 val);
void SCSP_w32(int chip, UINT32 addr, UINT32 val);
UINT8 SCSP_r8(int chip, UINT32 addr);
UINT16 SCSP_r16(int chip, UINT32 addr);
/* Long reads give nothing */
#define SCSP_r32(chip, addr) 0xffffffffu

/* A byte from the main board. Its thread is the only one to call this. */
void SCSP_MidiIn(UINT8 val);

/* What the output is mixed from, each with a gain for the left and the right channel */
enum
{
   SCSP_GAIN_FRONT = 0,     /* the master's output */
   SCSP_GAIN_REAR  = 2,     /* the slave's */
   SCSP_GAIN_MUSIC = 4,
   SCSP_GAINS      = 6
};

/*
 * Runs the chips and the 68K for @length samples at 44.1 kHz and writes them
 * to @out as stereo frames of 16 bits. A chip's own output is 16 bits, or 18
 * bits at four times the level. @music: stereo frames to mix in, or NULL.
 * @flip_stereo: the right channel comes first.
 */
void SCSP_Update(INT16 *out, const float *music, int length, const float *gains, bool flip_stereo);

void SCSP_SaveState(blockfile_t *StateFile);
void SCSP_LoadState(blockfile_t *StateFile);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_SCSP_H */
