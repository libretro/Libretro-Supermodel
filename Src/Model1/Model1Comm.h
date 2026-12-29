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
 * Model1Comm.h
 *
 * The communication board of the Sega Model 1, which links cabinets to a ring.
 *
 * It is imitated, as MAME's m1comm does. Portions Copyright (c) Ariane Fugmann,
 * used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * A cabinet sends frames of a byte that tells what they are, and data:
 *
 *    FF  the master looks for others. Each counts the second byte up.
 *    FE  it has found so many: the ring is complete.
 *    FD  what the master has to say to all: 10 bytes
 *    FC  the master has a vertical blank.
 *    n   the part of cabinet n, which each puts where it is for that one.
 *
 * What is here is a cabinet alone: its output is plugged into its own input.
 */

#ifndef INCLUDED_MODEL1COMM_H
#define INCLUDED_MODEL1COMM_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODEL1_COMM_RAM   0x1000
#define MODEL1_COMM_PART  0x1C4       /* the bytes that are a cabinet's own */
#define MODEL1_COMM_QUEUE 8           /* frames, a power of 2 */

/* All of it is the state */
typedef struct model1_comm
{
   UINT8 ram[MODEL1_COMM_RAM];        /* that the game has as well */
   UINT8 frame[MODEL1_COMM_PART + 4];
   UINT8 queue[MODEL1_COMM_QUEUE][MODEL1_COMM_PART + 4];
   UINT32 first, count;               /* of the queue */
   UINT32 timer;                      /* the master sends its frames as this gets to 1 and 0 */
   UINT8 enabled;
   UINT8 linked;
   UINT8 id, machines;
   UINT8 game_side, board_side;       /* of the RAM: which half each is at */
   UINT8 unused[2];
} model1_comm_t;

void model1_comm_reset(model1_comm_t *comm);

/* The registers: 0 turns the board on, 1 tells about the sides */
UINT8 model1_comm_read(const model1_comm_t *comm, unsigned reg);
void model1_comm_write(model1_comm_t *comm, unsigned reg, UINT8 data);

/* At each vertical blank */
void model1_comm_run(model1_comm_t *comm);

void model1_comm_save_state(const model1_comm_t *comm, blockfile_t *file);
void model1_comm_load_state(model1_comm_t *comm, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL1COMM_H */
