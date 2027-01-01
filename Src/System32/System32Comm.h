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
 * System32Comm.h
 *
 * The communication board of the Sega System 32, which links cabinets to a ring.
 *
 * It is imitated, as MAME's s32comm does. Portions Copyright (c) Ariane Fugmann, used under the BSD 3-Clause License: see
 * Docs/THIRD_PARTY_NOTICES.txt.
 *
 * It works as that of the Model 1 (Model1Comm.h): the same kinds of frames, but the program on the board decides where
 * things are in the 2 KB of RAM that the game has too, and there are three of them. Every board has its RAM and its
 * registers, and only the games that have such a program run a link.
 */

#ifndef INCLUDED_SYSTEM32COMM_H
#define INCLUDED_SYSTEM32COMM_H

#include <boolean.h>

#include "BlockFile.h"
#include "Network/net_ring.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYSTEM32_COMM_RAM   0x800
#define SYSTEM32_COMM_PART  0xE0      /* the most bytes that are a cabinet's own */
#define SYSTEM32_COMM_QUEUE 8         /* frames, a power of 2 */
#define SYSTEM32_COMM_BLOCK 0x140     /* the most bytes that go to others in a frame: a few short ones and a part */

/* All of it is the state */
typedef struct system32_comm_state
{
   UINT8 ram[SYSTEM32_COMM_RAM];      /* that the game has as well */
   UINT8 frame[SYSTEM32_COMM_PART + 4];
   UINT8 queue[SYSTEM32_COMM_QUEUE][SYSTEM32_COMM_PART + 4];
   UINT32 first, count;               /* of the queue */
   UINT32 timer;                      /* the master sends its frames as this gets to 1 and 0 */
   UINT8 enabled;
   UINT8 linked;                      /* 0 not yet, 1 it is, 2 not any more until the game turns the board on again */
   UINT8 id, machines;
   UINT8 side;                        /* of the RAM, that the game is at */
   UINT8 unused[3];

   /* With other cabinets: frames without what is not used of them, one after another */
   UINT32 sent_size;
   UINT32 looking_size;               /* of these, at the start: that look for others. The rest is new in each frame. */
   UINT32 part_sizes[2 * (NET_RING_CABINETS - 1)];
   UINT8 sent[SYSTEM32_COMM_BLOCK];
   UINT8 parts[2 * (NET_RING_CABINETS - 1)][SYSTEM32_COMM_BLOCK];
} system32_comm_state_t;

struct system32_comm_program;

typedef struct system32_comm
{
   system32_comm_state_t state;
   const struct system32_comm_program *program;   /* NULL: no link */
   net_ring_t ring;
} system32_comm_t;

/* What games that can be linked have in common, or NULL if the game is none */
const char *system32_comm_family(const char *name, const char *parent);

/* Before a reset. @family: NULL for no link. @cabinets: that are to be linked, 1 for none. */
void system32_comm_connect(system32_comm_t *comm, const char *family, unsigned cabinets);
/* The RAM stays */
void system32_comm_reset(system32_comm_t *comm);

/* The registers: 0 turns the board on, 1 tells about the sides */
UINT8 system32_comm_read(const system32_comm_t *comm, unsigned reg);
void system32_comm_write(system32_comm_t *comm, unsigned reg, UINT8 data);

/* At each vertical blank */
void system32_comm_run(system32_comm_t *comm);

/* @name: the block's */
void system32_comm_save_state(const system32_comm_t *comm, blockfile_t *file, const char *name);
void system32_comm_load_state(system32_comm_t *comm, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_SYSTEM32COMM_H */
