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
 * 93C46.h
 *
 * 93C46 serial EEPROM.
 */

#ifndef INCLUDED_93C46_H
#define INCLUDED_93C46_H

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EEPROM_BLOCK "93C46"

/* Times of a board that wants the chip as it is: how long it takes to change a word or all of them. Without these
 * it is ready after a few reads, and a word that was read is followed by the next one. */
typedef struct eeprom_times
{
   UINT64 (*clock)(void *object);
   void *object;
   UINT64 write, write_all, erase, erase_all;
} eeprom_times_t;

typedef struct eeprom
{
   UINT16 regs[64];
   unsigned cs, clk, di, data_out;      /* pins */
   UINT32 bits_out;                     /* to be shifted out, the next one lowest */
   UINT32 bits_in;                      /* shifted in so far */
   int out_count;                       /* bits shifted out of the word */
   unsigned addr;                       /* of the word being read */
   int busy;                            /* reads of the ready bit until it is set */
   bool receiving;                      /* a command, rather than sending data */
   bool locked;                         /* against writes */
   const eeprom_times_t *times;         /* or NULL */
   UINT64 ready;                        /* when a change is done. It is not in the state's block. */
} eeprom_t;

/* As from the factory: all bits set, locked */
void eeprom_init(eeprom_t *eeprom);
/* Sets all bits */
void eeprom_clear(eeprom_t *eeprom);
/* Resets the logic and locks the memory, which keeps its contents */
void eeprom_reset(eeprom_t *eeprom);

/* Drives chip select, clock and data in, each 0 or 1 */
void eeprom_write(eeprom_t *eeprom, unsigned cs, unsigned clk, unsigned di);
/* The data out pin, 0 or 1 */
unsigned eeprom_read(eeprom_t *eeprom);

/* @name: the block's, which is EEPROM_BLOCK but for a second one */
void eeprom_save_state(const eeprom_t *eeprom, blockfile_t *file, const char *name);
void eeprom_load_state(eeprom_t *eeprom, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_93C46_H */
