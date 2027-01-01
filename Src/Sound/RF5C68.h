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
 * RF5C68.h
 *
 * Ricoh RF5C68: eight channels that play samples of 8 bits from 64 KB of RAM of its own, with outputs of 10 bits. A
 * sample takes 384 of its clocks.
 *
 * How it works is from MAME. Portions Copyright (c) Olivier Galibert and Aaron Giles, used under the BSD 3-Clause
 * License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_RF5C68_H
#define INCLUDED_RF5C68_H

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RF5C68_CHANNELS 8
#define RF5C68_CLOCKS   384              /* of its clock to a sample */

typedef struct rf5c68_channel
{
   UINT32 addr;                          /* in its RAM, 11 bits are a fraction */
   UINT16 step;
   UINT16 loop;
   UINT8 start;                          /* page of 256 */
   UINT8 volume;
   UINT8 pan;                            /* left in the lower bits, right in the upper ones */
   UINT8 on;
} rf5c68_channel_t;

/* All of it changes */
typedef struct rf5c68
{
   rf5c68_channel_t channels[RF5C68_CHANNELS];
   UINT8 channel;                        /* the one written to */
   UINT8 bank;                           /* of 4 KB, what there is of its RAM to see */
   UINT8 on;
   UINT8 unused;
   UINT8 ram[0x10000];
} rf5c68_t;

/* There is no reset: the registers stay as they are */
void rf5c68_init(rf5c68_t *chip);

/* The samples of before have been made. The 8 KB that there are of it: registers, and from 0x1000 on its RAM. */
UINT8 rf5c68_read(const rf5c68_t *chip, unsigned offset);
void rf5c68_write(rf5c68_t *chip, unsigned offset, UINT8 data);

/* Samples of 16 bits, of which it has the upper 10 */
void rf5c68_generate(rf5c68_t *chip, INT32 *left, INT32 *right, unsigned count);

void rf5c68_save_state(const rf5c68_t *chip, blockfile_t *file, const char *name);
void rf5c68_load_state(rf5c68_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_RF5C68_H */
