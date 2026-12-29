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
 * Namco22Link.h
 *
 * The C139, a serial chip that links cabinets, and its RAM of 8192 words of 9 bits: the
 * upper half is a ring that what comes in goes to. Here there is no other cabinet, so that what
 * is sent goes nowhere.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Phil Stroffolino, hap, R.
 * Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO22LINK_H
#define INCLUDED_NAMCO22LINK_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO22_LINK_WORDS 0x2000

typedef struct namco22_link
{
   UINT16 ram[NAMCO22_LINK_WORDS];
   UINT16 reg[8];
   UINT8 received;                  /* the game has not yet seen it */
   UINT8 sending;                   /* lines until it is done */
   UINT8 unused[2];
} namco22_link_t;

/* The RAM stays as it is */
void namco22_link_reset(namco22_link_t *link);

UINT16 namco22_link_read_ram(const namco22_link_t *link, unsigned index);
void namco22_link_write_ram(namco22_link_t *link, unsigned index, UINT32 data, UINT32 mask);
UINT16 namco22_link_read(const namco22_link_t *link, unsigned reg);
void namco22_link_write(namco22_link_t *link, unsigned reg, UINT32 data, UINT32 mask);

/* A line of the display. True if there is an interrupt to be requested: @irq_enabled says
 * whether it can be, otherwise it is still to come. */
bool namco22_link_run(namco22_link_t *link, bool irq_enabled);

void namco22_link_save_state(const namco22_link_t *link, blockfile_t *file);
void namco22_link_load_state(namco22_link_t *link, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO22LINK_H */
