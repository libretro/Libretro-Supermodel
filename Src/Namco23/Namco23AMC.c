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
 * Namco23AMC.c
 *
 * See Namco23AMC.h
 */

#include <string.h>

#include "Namco23AMC.h"

#define JVS_UART 1                       /* the first one, for a PC, is not connected */
#define MOTOR    1                       /* the pulse generator */

static UINT8 read_memory(void *object, UINT32 addr)
{
   const namco23_amc_t *amc = (const namco23_amc_t *)object;
   return addr >> 16 == 0xFC ? amc->state.ram[addr & 0xFFFF] : 0xFF;
}

static void write_memory(void *object, UINT32 addr, UINT8 data)
{
   namco23_amc_t *amc = (namco23_amc_t *)object;

   if (addr >> 16 == 0xFC)
      amc->state.ram[addr & 0xFFFF] = data;
   else if (addr == 0xC8)
      amc->state.lamps              = data;
}

/* Port 2 has the wires of the next board, which is not there. 3 has switches and 7 DIP switches, all of them off. */
static UINT8 read_port(void *object, unsigned port)
{
   (void)object;
   return port == 2 ? 0xDF : 0xFF;
}

static void write_port(void *object, unsigned port, UINT8 data)
{
   namco23_amc_t *amc    = (namco23_amc_t *)object;

   if (port == 2)
      amc->state.ready   = data >> 4 & 1;
   else if (port == 8)
      amc->state.motor   = data & 3;
   else if (port == 9)
      amc->state.drives  = data >> 2 & 1;
}

static UINT16 read_analog(void *object, unsigned channel)
{
   (void)object;
   (void)channel;
   return 0;
}

static void serial_out(void *object, unsigned channel, UINT8 data)
{
   namco23_amc_t *amc = (namco23_amc_t *)object;

   if (channel == JVS_UART && amc->state.drives)
      amc->send(amc->object, data);
}

void namco23_amc_init(namco23_amc_t *amc, const UINT8 *rom, void *object, void (*send)(void *object, UINT8 data))
{
   amc->rom              = rom;
   amc->object           = object;
   amc->send             = send;
   amc->pins.object      = amc;
   amc->pins.read        = read_memory;
   amc->pins.write       = write_memory;
   amc->pins.read_port   = read_port;
   amc->pins.write_port  = write_port;
   amc->pins.read_analog = read_analog;
   amc->pins.serial_out  = serial_out;
   mb90611a_init(&amc->chip, &amc->pins, rom, NAMCO23_AMC_ROM);
}

void namco23_amc_reset(namco23_amc_t *amc)
{
   memset(&amc->state, 0, sizeof(amc->state));
   mb90611a_reset(&amc->chip);
}

void namco23_amc_run(namco23_amc_t *amc, int cycles)
{
   mb90611a_run(&amc->chip, cycles);
}

void namco23_amc_receive(namco23_amc_t *amc, UINT8 data)
{
   if (!amc->state.drives)
      mb90611a_serial_in(&amc->chip, JVS_UART, data);
}

int namco23_amc_get_force(const namco23_amc_t *amc)
{
   const int force = (int)mb90611a_get_pulse(&amc->chip, MOTOR);
   return amc->state.motor & 1 ? 0 : amc->state.motor & 2 ? force : -force;
}

void namco23_amc_save_state(const namco23_amc_t *amc, blockfile_t *file)
{
   blockfile_new_block(file, "Namco System 23 AMC", "");
   blockfile_write(file, &amc->state, sizeof(amc->state));
   mb90611a_save_state(&amc->chip, file);
}

void namco23_amc_load_state(namco23_amc_t *amc, blockfile_t *file)
{
   if (blockfile_find_block(file, "Namco System 23 AMC"))
      blockfile_read(file, &amc->state, sizeof(amc->state));
   mb90611a_load_state(&amc->chip, file);
}
