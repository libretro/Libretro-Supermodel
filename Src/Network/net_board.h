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
 * net_board.h
 *
 * The network board, simulated: what the main board sees of it, and the ring
 * of cabinets it is part of. Every cabinet gives one segment of its
 * communication RAM a frame and gets those of all the others.
 */

#ifndef INCLUDED_NET_BOARD_H
#define INCLUDED_NET_BOARD_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NET_BOARD_MAX_CABINETS 17
#define NET_BOARD_STATE_BLOCK  "Net Board"

enum net_board_state
{
   NET_BOARD_START = 0,
   NET_BOARD_INIT,
   NET_BOARD_TESTING,      /* looks for the other cabinets */
   NET_BOARD_READY,        /* exchanges segments */
   NET_BOARD_ERROR
};

struct net_board_family;

/* A cabinet of the ring */
typedef struct net_board_node
{
   UINT16 id;              /* the transport's */
   UINT16 role;            /* what its game has set; 0 is the master */
} net_board_node_t;

typedef struct net_board
{
   UINT8 *ram;                            /* 64 KB, the board's program and settings */
   UINT8 *buffer;                         /* 128 KB, the two banks of communication RAM */
   UINT8 *comm;                           /* the bank the board has */
   UINT8 *external;                       /* the bank the main board has */
   const struct net_board_family *family; /* NULL if the game's board is not known */
   UINT32 received[2];                    /* cabinets whose segment is in, of this exchange and the next */
   net_board_node_t nodes[NET_BOARD_MAX_CABINETS]; /* the peers; from READY on all, in ring order */
   unsigned node_count;
   unsigned cabinets;
   unsigned hello_interval;
   unsigned ready_delay;
   enum net_board_state state;
   UINT16 irq2_ack;
   UINT16 status0;
   UINT16 status1;
   UINT16 counter;                        /* exchanges done */
   UINT16 segment_size;
   UINT16 role;
   UINT16 index;                          /* in the ring */
   bool attached;
   bool running;
   bool transport;                        /* there is a way to other cabinets */
   bool hello_reply;                      /* a peer has asked for a hello */
} net_board_t;

/* @name, @parent: the game's. @cabinets: 1 closes the ring on this one. The
 * board stays detached if it is not @connected or the game has none. */
void net_board_init(net_board_t *board, UINT8 *ram, UINT8 *buffer, const char *name,
      const char *parent, bool connected, unsigned cabinets);
void net_board_reset(net_board_t *board);
void net_board_run_frame(net_board_t *board);

/* The size of the state does not depend on whether the board is connected, only
 * on the game having one. Loading leaves connections as they are: a link that
 * the state had and that is not there now is an error for the game to see. The
 * board stays as it is while it is linked through netplay, as its peers do. */
void net_board_save_state(const net_board_t *board, blockfile_t *file);
void net_board_load_state(net_board_t *board, blockfile_t *file);

/* A packet from the cabinet @sender. Its segment goes straight to its place in
 * the ring. Not while the main board runs. */
void net_board_receive(net_board_t *board, const UINT8 *data, size_t size, UINT16 sender);

UINT16 net_board_read_register(net_board_t *board, unsigned reg);
void net_board_write_register(net_board_t *board, unsigned reg, UINT16 data);

#define net_board_running(board) ((board)->attached && (board)->running)

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NET_BOARD_H */
