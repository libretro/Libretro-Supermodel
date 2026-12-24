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
 * JTAG.h
 *
 * The JTAG chain of the video board: the Real3D's ASICs and its 3D-RAM.
 */

#ifndef INCLUDED_JTAG_H
#define INCLUDED_JTAG_H

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define JTAG_MAX_DEVICES 17

enum jtag_asic
{
   JTAG_MERCURY = 0,
   JTAG_VENUS,
   JTAG_EARTH,
   JTAG_MARS,
   JTAG_JUPITER,
   JTAG_ASIC_KINDS,
   JTAG_3DRAM = JTAG_ASIC_KINDS
};

/* An ASIC's mode word was written. Of ASICs that are there more than once only
 * the first one counts. */
typedef void (*jtag_modeword_t)(void *object, enum jtag_asic asic, UINT32 data);

typedef struct jtag_device
{
   UINT32 shift;                /* the next bit out is the lowest */
   UINT32 shift_size;           /* 1 to 32 */
   UINT32 id_code;              /* these two are the ASICs' */
   UINT32 modeword;
   UINT8 instruction;
} jtag_device_t;

typedef struct jtag
{
   jtag_device_t devices[JTAG_MAX_DEVICES];
   jtag_modeword_t modeword;
   void *object;
   UINT32 count;                /* devices on the board */
   INT32 state;                 /* of the controller */
   bool tck;
   bool tdo;
} jtag_t;

void jtag_init(jtag_t *jtag, void *object, jtag_modeword_t modeword);
/* The board's version: 0x10, 0x15, 0x20 or 0x21 */
void jtag_set_stepping(jtag_t *jtag, int stepping);
void jtag_reset(jtag_t *jtag);

/* The pins */
void jtag_write(jtag_t *jtag, bool tck, bool tms, bool tdi, bool trst);
#define jtag_read(jtag) ((jtag)->tdo)

void jtag_save_state(const jtag_t *jtag, blockfile_t *file);
void jtag_load_state(jtag_t *jtag, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_JTAG_H */
