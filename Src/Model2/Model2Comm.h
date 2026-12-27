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
 * Model2Comm.h
 *
 * The communication board of the Sega Model 2, which links cabinets to a ring.
 *
 * It is imitated, as MAME's m2comm does. Portions Copyright (c) Ariane Fugmann,
 * used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * A cabinet sends frames of a byte that tells what they are, and data:
 *
 *    FF  the master looks for others. Each counts the second byte up.
 *    FE  it has found so many: the ring is complete.
 *    FC  the master has a vertical blank.
 *    n   the part of the memory that cabinet n shares with the others.
 *
 * A cabinet alone has its output plugged into its own input, and that is what runs here
 * then.
 *
 * Others are not reached frame by frame, as each would wait for all before it. What a
 * cabinet sends has its own part first, and then what it got: the parts of the cabinets
 * before it, nearest first, each a frame older than the last. So everybody gives his part to all
 * the others once in a frame, and puts theirs where the ring would have left them. The
 * master looks for the others and numbers them as it would, once all are there.
 */

#ifndef INCLUDED_MODEL2COMM_H
#define INCLUDED_MODEL2COMM_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODEL2_COMM_RAM   0x4000
#define MODEL2_COMM_PART  0x800       /* the most of it that is a cabinet's own: Virtual-On has 700 */
#define MODEL2_COMM_FRAME 0x1001      /* the most bytes of one */
#define MODEL2_COMM_QUEUE 4           /* frames, a power of 2 */
#define MODEL2_COMM_CABINETS 8        /* with one that only watches */

enum model2_comm_link
{
   MODEL2_COMM_LOOKING = 0,
   MODEL2_COMM_LINKED,
   MODEL2_COMM_FAILED,
   MODEL2_COMM_JOINING                /* over netplay: some may not know yet that all are there */
};

/* What is known of a cabinet */
typedef struct model2_comm_node
{
   UINT16 id;                         /* the transport's */
   UINT8 role;
   UINT8 is_waiting;                  /* it looks for others */
} model2_comm_node_t;

/* All of it is the state */
typedef struct model2_comm_state
{
   UINT8 ram[MODEL2_COMM_RAM];        /* that the game has as well */
   UINT8 frame[MODEL2_COMM_FRAME + 3];
   UINT8 queue[MODEL2_COMM_QUEUE][MODEL2_COMM_FRAME + 3];
   UINT32 first, count;               /* of the queue */
   UINT32 timer;                      /* a master that is alone sends its frames as this gets to 1 and 0 */
   UINT8 enabled;
   UINT8 linked;                      /* enum model2_comm_link */
   UINT8 id, machines;
   UINT8 game_side, board_side;       /* of the RAM: which half each is at */
   UINT8 read_delay;

   /* With other cabinets */
   UINT8 is_pending;                  /* the game has not seen the last exchange */
   UINT32 ring;                       /* which one it is: the master counts */
   UINT32 exchanges;
   UINT32 have[2];                    /* bits of the nodes whose part is in, of this exchange and the next */
   UINT32 joined;                     /* that know of the ring */
   UINT32 hello_timer;
   UINT32 num_nodes;                  /* the others. Once there is a ring all, by their number in it, */
   UINT32 position;                   /* and this one's */
   UINT32 part_size;                  /* of the ring */
   model2_comm_node_t nodes[MODEL2_COMM_CABINETS];
   UINT8 parts[2][MODEL2_COMM_CABINETS][MODEL2_COMM_PART];
   UINT8 pending[MODEL2_COMM_CABINETS][MODEL2_COMM_PART];
} model2_comm_state_t;

typedef struct model2_comm
{
   model2_comm_state_t state;
   unsigned cabinets;                 /* 1: it is alone */
   bool is_netplay;                   /* or on the link bus */
   UINT16 self;                       /* the transport's id */
   UINT32 family;                     /* of games that can be linked */
   bool said_hello;                   /* over the link: in this frame */
   UINT8 *piece;                      /* where a part goes that comes in over the link, or NULL */
   unsigned piece_left;
   unsigned piece_node;
} model2_comm_t;

/* What games that can be linked have in common, or NULL if the game is none */
const char *model2_comm_family(const char *name, const char *parent);

/* Before a reset. @cabinets: that are to be linked, 1 for none. */
void model2_comm_connect(model2_comm_t *comm, const char *family, unsigned cabinets);
void model2_comm_reset(model2_comm_t *comm);
/* At the vertical blank */
void model2_comm_run(model2_comm_t *comm);

/* The two registers: 0 enables it, 1 has the sides */
UINT8 model2_comm_read(model2_comm_t *comm, unsigned reg);
void model2_comm_write(model2_comm_t *comm, unsigned reg, UINT8 data);

void model2_comm_save_state(const model2_comm_t *comm, blockfile_t *file);
void model2_comm_load_state(model2_comm_t *comm, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MODEL2COMM_H */
