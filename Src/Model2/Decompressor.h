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
 * Decompressor.h
 *
 * Sega's 317-0229, a chip that decrypts and decompresses: the protection of Dead or
 * Alive, which looks at a text that comes out of it.
 *
 * How it works is from MAME (David Haywood, Samuel Neves, Peter Wilhelmsen, Morten
 * Shearman Kirkegaard). Portions Copyright (c) David Haywood, Samuel Neves, Peter
 * Wilhelmsen and Morten Shearman Kirkegaard, used under the BSD 3-Clause License: see
 * Docs/THIRD_PARTY_NOTICES.txt.
 *
 * The bytes have codes of up to 12 bits. The game writes tables of what the codes of each
 * length begin with, and of the bytes in their order.
 */

#ifndef INCLUDED_DECOMPRESSOR_H
#define INCLUDED_DECOMPRESSOR_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DECOMPRESSOR_CODES 12
#define DECOMPRESSOR_BYTES 256

typedef struct decompressor
{
   UINT32 source;                     /* the address of the next word */
   UINT16 codes[DECOMPRESSOR_CODES][2];   /* length and first byte, and the first code */
   UINT16 num_codes;                  /* halves of these that have been written */
   UINT16 num_bytes;
   UINT16 word;                       /* what is left of the last one: the lower @bits of it */
   UINT8 bits;
   UINT8 writes_bytes;                /* or else codes */
   UINT8 failed;
   UINT8 begins;                      /* what is read next is not data yet */
   UINT8 unused[2];
   UINT8 bytes[DECOMPRESSOR_BYTES];
} decompressor_t;

void decompressor_reset(decompressor_t *chip);

void decompressor_set_source(decompressor_t *chip, UINT32 data, UINT32 mask);
/* What the tables get: @is_data is false for which one it is */
void decompressor_write_table(decompressor_t *chip, bool is_data, UINT16 data);

/* Two bytes, the first one in the upper half. The source is in @memory, which has 16-bit words
 * in 32-bit ones, the lower half first. @mask: for the address, of the 32-bit words. */
UINT16 decompressor_read(decompressor_t *chip, const UINT32 *memory, UINT32 mask);

void decompressor_save_state(const decompressor_t *chip, blockfile_t *file);
void decompressor_load_state(decompressor_t *chip, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_DECOMPRESSOR_H */
