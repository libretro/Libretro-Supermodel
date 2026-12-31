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
 * Bus.c
 *
 * The handlers of an address bus with nothing on it.
 */

#include <stddef.h>

#include "Bus.h"

static UINT8 open_read8(void *object, UINT32 addr)
{
   (void)object;
   (void)addr;
   return 0xFF;
}

static UINT16 open_read16(void *object, UINT32 addr)
{
   (void)object;
   (void)addr;
   return 0xFFFF;
}

static UINT32 open_read32(void *object, UINT32 addr)
{
   (void)object;
   (void)addr;
   return 0xFFFFFFFF;
}

static UINT64 open_read64(void *object, UINT32 addr)
{
   (void)object;
   (void)addr;
   return ~(UINT64)0;
}

static void open_write8(void *object, UINT32 addr, UINT8 data)
{
   (void)object;
   (void)addr;
   (void)data;
}

static void open_write16(void *object, UINT32 addr, UINT16 data)
{
   (void)object;
   (void)addr;
   (void)data;
}

static void open_write32(void *object, UINT32 addr, UINT32 data)
{
   (void)object;
   (void)addr;
   (void)data;
}

static void open_write64(void *object, UINT32 addr, UINT64 data)
{
   (void)object;
   (void)addr;
   (void)data;
}

void bus_init(bus_t *bus, void *object)
{
   bus->object    = object;
   bus->read8     = open_read8;
   bus->read16    = open_read16;
   bus->read32    = open_read32;
   bus->read64    = open_read64;
   bus->write8    = open_write8;
   bus->write16   = open_write16;
   bus->write32   = open_write32;
   bus->write64   = open_write64;
   bus->io_read8  = open_read8;
   bus->io_write8 = open_write8;
   bus->rom       = NULL;
   bus->rom_start = 0;
   bus->rom_size  = 0;
   bus->steady    = NULL;
}
