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
 * upper half is a ring that what comes in goes to. The System 23 has the same as C422.
 *
 * Cabinets make a ring: what one sends goes to the next, and the game passes on what is for
 * others. Cabinets with a board for each of three screens have one that sends and two that
 * only listen.
 *
 * All that a chip sends in a frame reaches the others when it is over: see net_ring.h.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Phil Stroffolino, hap, R.
 * Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO22LINK_H
#define INCLUDED_NAMCO22LINK_H

#include <boolean.h>

#include "BlockFile.h"
#include "Network/net_ring.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO22_LINK_WORDS    0x2000
#define NAMCO22_LINK_BLOCK    0x2000  /* the most bytes that a chip sends in a frame */

/* Where a cabinet is on the cable: 0 is the first */
enum namco22_link_wiring
{
   NAMCO22_LINK_RING = 0,
   NAMCO22_LINK_SIDES,                /* a ring in which each has a side that it is wired for */
   NAMCO22_LINK_SCREENS               /* the first sends, and the others listen: left and right */
};

/* All of it is the state. Data are blocks of what was sent at once: each has the number of its words in front of it,
 * all little endian. */
typedef struct namco22_link_state
{
   UINT16 ram[NAMCO22_LINK_WORDS];
   UINT16 reg[8];
   UINT8 received;                    /* the game has not yet seen it */
   UINT8 sending;                     /* lines until it is done */
   UINT8 requests;                    /* an interrupt, until its cause was looked at */
   UINT8 unused;
   UINT32 sent_size;
   UINT32 waiting_from, waiting_size; /* until the chip has received them */
   UINT32 part_sizes[2];
   UINT8 sent[NAMCO22_LINK_BLOCK];
   UINT8 parts[2][NAMCO22_LINK_BLOCK];
   UINT8 waiting[2 * NAMCO22_LINK_BLOCK];
} namco22_link_state_t;

typedef struct namco22_link
{
   namco22_link_state_t state;
   net_ring_t ring;
   enum namco22_link_wiring wiring;
   unsigned place;                    /* where it is wired, from the last reset on */
} namco22_link_t;

/* What games that can be linked have in common, or NULL if the game is none */
const char *namco22_link_family(const char *name, const char *parent);

/* Before a reset. @cabinets: that are to be linked, 1 for none. */
void namco22_link_connect(namco22_link_t *link, const char *name, const char *parent, unsigned cabinets);
/* The RAM stays as it is */
void namco22_link_reset(namco22_link_t *link);

/* This cabinet's place: 0 is the first, or it is alone. With sides or screens the machine has to be reset when it was
 * wired for another one. */
#define namco22_link_place(link) ((link)->place)
bool namco22_link_has_moved(const namco22_link_t *link);

UINT16 namco22_link_read_ram(const namco22_link_t *link, unsigned index);
void namco22_link_write_ram(namco22_link_t *link, unsigned index, UINT32 data, UINT32 mask);
UINT16 namco22_link_read(const namco22_link_t *link, unsigned reg);
void namco22_link_write(namco22_link_t *link, unsigned reg, UINT32 data, UINT32 mask);

/* A line of the display. True if there is an interrupt to be requested: @irq_enabled says
 * whether it can be, otherwise it is still to come. */
bool namco22_link_run(namco22_link_t *link, bool irq_enabled);
/* Where the interrupt is a level, it stays until this ends */
#define namco22_link_requests(link) ((link)->state.requests != 0)

/* Once a frame, at the vertical blank: what was sent goes to the others, and theirs comes in */
void namco22_link_exchange(namco22_link_t *link);

void namco22_link_save_state(const namco22_link_t *link, blockfile_t *file);
void namco22_link_load_state(namco22_link_t *link, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO22LINK_H */
