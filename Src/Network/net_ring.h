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
 * net_ring.h
 *
 * Cabinets that give each other what their boards have sent once a frame, over the link bus or
 * netplay, for boards that are wired to a ring. Everybody waits for what all have given, so
 * that they run in step.
 *
 * Over netplay they find each other without anybody who is in charge: each says of how many it
 * knows until all know of all. One that is late, as its frontend shows a menu, is waited for a
 * moment, and then the others go on with what they have until its part is there. One that has
 * left or does not come back is as a cable that was pulled: it is looked for again. On the link
 * bus all are there or not.
 */

#ifndef INCLUDED_NET_RING_H
#define INCLUDED_NET_RING_H

#include <boolean.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NET_RING_CABINETS 8

/* What is known of another cabinet */
typedef struct net_ring_node
{
   UINT32 ring;                       /* changes when it looks for others again */
   UINT16 id;                         /* the transport's */
   UINT8 is_complete;                 /* it knows of all */
   UINT8 age;                         /* frames since it was heard of */
} net_ring_node_t;

/* Goes into the state of the board, as the parts do */
typedef struct net_ring_state
{
   UINT8 is_linked;
   UINT8 said_complete;               /* to the others */
   UINT8 is_given;                    /* the part of this exchange, but not all of the others' are in */
   UINT8 unused;
   UINT32 late;                       /* frames since then */
   UINT32 ring;
   UINT32 exchanges;
   UINT32 hello_timer;
   UINT32 have[2];                    /* bits of the nodes whose parts are in, of this frame and the next */
   UINT32 num_nodes;                  /* the others, */
   net_ring_node_t nodes[NET_RING_CABINETS];
} net_ring_state_t;

/* Whose parts a cabinet gets: the ids are the order in the ring */
enum net_ring_wiring
{
   NET_RING_PREVIOUS = 0,             /* those of the one before it */
   NET_RING_FIRST,                    /* those of the first one, which gets none */
   NET_RING_ALL
};

typedef struct net_ring_calls
{
   /* What this one has sent since the last time, which it is rid of then. It has to stay as it is until the machine runs
    * again. Also called when nobody gets it, but not in each frame while somebody is late. */
   const UINT8 *(*give)(void *board, UINT32 *size);
   /* What another one gave. @is_previous: the one before this one in the ring */
   void (*take)(void *board, const UINT8 *data, UINT32 size, bool is_previous);
} net_ring_calls_t;

typedef struct net_ring
{
   net_ring_state_t state;

   /* Of the board, which sets them before it connects */
   const net_ring_calls_t *calls;
   void *board;
   const char *name;                  /* for messages */
   enum net_ring_wiring wiring;
   unsigned part_most;                /* bytes of a part */
   UINT8 *parts;                      /* two times one, or two times NET_RING_CABINETS - 1 for NET_RING_ALL */
   UINT32 *part_sizes;                /* the same number of them */

   unsigned cabinets;                 /* 1: it is alone */
   bool is_netplay;                   /* or on the link bus */
   bool was_lost;
   UINT16 self;                       /* the transport's id */
   UINT32 family;                     /* of games that can be linked */
   unsigned piece_at, piece_left;     /* of a part that comes in over the bus */
} net_ring_t;

/* Before a reset. @family: what games that can be linked have in common, or NULL. @cabinets: that are to be linked, 1 for
 * none. */
void net_ring_connect(net_ring_t *ring, const char *family, unsigned cabinets);
/* Before the board goes away */
void net_ring_disconnect(void);

/* This cabinet's number, from 0 on. Over netplay the host has 0, and it is only known once there is a session. */
unsigned net_ring_number(const net_ring_t *ring);

/* Once a frame. Over the link bus it is done between frames instead, without it. */
void net_ring_exchange(net_ring_t *ring);

/* The others are looked for again. @why: for the message if there were any */
void net_ring_unplug(net_ring_t *ring, const char *why);

/* After the state was loaded, @number: what it had as state.ring before. Over netplay it is unplugged, as the others have
 * not gone back with it. */
void net_ring_check_state(net_ring_t *ring, UINT32 number);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NET_RING_H */
