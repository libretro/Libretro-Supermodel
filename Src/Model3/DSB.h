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
 * DSB.h
 *
 * Sega Digital Sound Board (MPEG audio): type 1 with a Z80, type 2 with a
 * 68K. The sound board passes it the MIDI commands and runs it each frame.
 */

#ifndef INCLUDED_DSB_H
#define INCLUDED_DSB_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DSB_MPEG_ROM_SIZE 0x1000000

enum dsb_type
{
   DSB_TYPE_1 = 1,
   DSB_TYPE_2
};

typedef struct dsb dsb_t;

/*
 * @prog_rom: the program of the board's CPU; of type 2 in the byte order of
 * the host. @mpeg_rom: the music. Without @emulate the board is silent.
 * Returns NULL if there is no memory; the board is freed with free().
 */
dsb_t *dsb_create(enum dsb_type type, const UINT8 *prog_rom, const UINT8 *mpeg_rom, bool emulate);
void dsb_reset(dsb_t *dsb);

/* A command byte from the main board that arrives at @time of 65536 of the next frame, or
 * after it. Not while the board is running. */
void dsb_send_command(dsb_t *dsb, UINT8 data, UINT32 time);

/*
 * Runs the board for the time of @frames samples at 44.1 kHz and writes as
 * many stereo frames of its music to @music, as OSD/Audio.h has them. @music_volume: percent, 0 to 200.
 */
void dsb_run_frame(dsb_t *dsb, INT32 *music, int frames, int music_volume);

void dsb_save_state(dsb_t *dsb, blockfile_t *file);
void dsb_load_state(dsb_t *dsb, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_DSB_H */
