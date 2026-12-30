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
 * net_port.h
 *
 * What the frontend's side calls of a board that links cabinets: that of the
 * Model 3 (net_board.h) or of the Model 2 (Model2/Model2Comm.h). It does so from
 * the thread that runs the core, and not while the main board runs.
 */

#ifndef INCLUDED_NET_PORT_H
#define INCLUDED_NET_PORT_H

#include <stddef.h>
#include <boolean.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NET_PORT_HEADER_SIZE 24

typedef struct net_port
{
   /* Netplay: a packet from the cabinet @sender */
   void (*receive)(void *board, const UINT8 *data, size_t size, UINT16 sender);
   /* One has left the session, which only the host is told. NULL: it is not needed */
   void (*leave)(void *board, UINT16 cabinet);

   /* The link bus, before the machine runs a frame. This cabinet is number @index
    * of @cabinets now.
    * begin starts it and gives the message to send first, of the size returned (0
    * for none) at most NET_PORT_HEADER_SIZE, and the segment that is to follow it.
    * take gets a message, and says where it goes if it is a piece of a segment.
    * end comes after the frame. */
   size_t (*begin)(void *board, unsigned cabinets, unsigned index, UINT8 *header, const UINT8 **segment,
         size_t *size);
   UINT8 *(*take)(void *board, const UINT8 *data, size_t size, UINT16 sender);
   void (*end)(void *board);

   /* It exchanges data with the others, or did and can't any more */
   bool (*is_ready)(const void *board);
   bool (*has_failed)(const void *board);
} net_port_t;

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NET_PORT_H */
