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
 * Namco23Camera.h
 *
 * The GMEN board of Race On!, which has an SH-2 and a camera for the picture of the player. There is no SH-2 here,
 * only its side of what it and the main CPU say to each other through 64 KB of RAM, and the pictures are grey.
 */

#ifndef INCLUDED_NAMCO23CAMERA_H
#define INCLUDED_NAMCO23CAMERA_H

#include <boolean.h>

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The addresses that it has */
#define NAMCO23_CAMERA_START 0x0E400000
#define NAMCO23_CAMERA_END   0x0E800000

typedef struct namco23_camera
{
   UINT16 ram[0x8000];
   UINT16 mode;                          /* 0 off, 3 with a new picture for every frame */
   UINT8 loading;                        /* it waits for its program */
   UINT8 unused;
   UINT32 clock;                         /* the FireWire's since the program is there, in 64ths */
   UINT16 cabinet;                       /* which of the linked ones it is */
   UINT16 unused_too;
} namco23_camera_t;

void namco23_camera_reset(namco23_camera_t *c);
void namco23_camera_vblank(namco23_camera_t *c);
UINT16 namco23_camera_read(namco23_camera_t *c, UINT32 addr);
void namco23_camera_write(namco23_camera_t *c, UINT32 addr, UINT16 data, UINT16 mask);

void namco23_camera_save_state(const namco23_camera_t *c, blockfile_t *file);
void namco23_camera_load_state(namco23_camera_t *c, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO23CAMERA_H */
