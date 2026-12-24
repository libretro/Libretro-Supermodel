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
 * Z80CTC.h
 *
 * The Z80's counter/timer chip, as far as the drive boards need it.
 * Reference: http://www.z80.info/zip/z80ctc.pdf
 */

#ifndef INCLUDED_Z80CTC_H
#define INCLUDED_Z80CTC_H

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define Z80CTC_CHANNELS 4

/* Save states have this as it is: 12 bytes, the last one unused */
typedef struct z80ctc_channel
{
   UINT8 control;               /* last control word */
   UINT8 time_constant;         /* reload value, 0 stands for 256 */
   UINT16 counter;              /* counts down */
   UINT8 interrupt_enabled;
   UINT8 counter_mode;          /* a timer otherwise */
   UINT8 prescaler_256;         /* 16 otherwise */
   UINT8 trigger_rising;
   UINT8 manual_trigger;
   UINT8 waiting_for_time_constant;
   UINT8 running;
   UINT8 unused;
} z80ctc_channel_t;

typedef struct z80ctc
{
   z80ctc_channel_t channels[Z80CTC_CHANNELS];
} z80ctc_t;

void z80ctc_reset(z80ctc_t *ctc);
void z80ctc_write(z80ctc_t *ctc, unsigned channel, UINT8 data);
#define z80ctc_running(ctc, channel) ((ctc)->channels[channel].running != 0)

/* Interrupts per second of a channel, whose input is at @input_frequency. 0 if
 * it gives none. */
UINT32 z80ctc_frequency(const z80ctc_t *ctc, unsigned channel, UINT32 input_frequency);

/* Within the caller's block */
void z80ctc_save_state(const z80ctc_t *ctc, blockfile_t *file);
void z80ctc_load_state(z80ctc_t *ctc, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_Z80CTC_H */
