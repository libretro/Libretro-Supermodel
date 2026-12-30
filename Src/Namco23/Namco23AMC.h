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
 * Namco23AMC.h
 *
 * Namco's AMC, the second of the boards that Motocross Go! has for its controls: the last one on the JVS line, with an
 * MB90611A and the motor of the handlebar.
 *
 * How the hardware works is what MAME found out (smf), as Supermodel's NamcoAMC has it. Used under the BSD 3-Clause
 * License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO23AMC_H
#define INCLUDED_NAMCO23AMC_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/F2MC16/MB90611A.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAMCO23_AMC_ROM   0x20000
#define NAMCO23_AMC_CLOCK 4915200
#define NAMCO23_AMC_FORCE 63             /* the most */

/* All of it is the state */
typedef struct namco23_amc_state
{
   INT32 credit;                         /* parts of a cycle that are left, for who runs it */
   UINT8 drives;                         /* it has the line to itself */
   UINT8 ready;                          /* it has an address, as another wire shows */
   UINT8 motor;                          /* bit 0 is off, and bit 1 to the right */
   UINT8 lamps;
   UINT8 ram[0x10000];                   /* FC0000 to FCFFFF */
} namco23_amc_state_t;

typedef struct namco23_amc
{
   namco23_amc_state_t state;
   mb90611a_t chip;
   mb90611a_pins_t pins;
   const UINT8 *rom;                     /* NULL: there is no board */
   void *object;                         /* what this is called with, for each byte that is sent */
   void (*send)(void *object, UINT8 data);
} namco23_amc_t;

/* @rom: NAMCO23_AMC_ROM bytes. It has to stay. */
void namco23_amc_init(namco23_amc_t *amc, const UINT8 *rom, void *object, void (*send)(void *object, UINT8 data));
void namco23_amc_reset(namco23_amc_t *amc);
void namco23_amc_run(namco23_amc_t *amc, int cycles);
void namco23_amc_receive(namco23_amc_t *amc, UINT8 data);

/* Less than 0 is to the left */
int namco23_amc_get_force(const namco23_amc_t *amc);

void namco23_amc_save_state(const namco23_amc_t *amc, blockfile_t *file);
void namco23_amc_load_state(namco23_amc_t *amc, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO23AMC_H */
