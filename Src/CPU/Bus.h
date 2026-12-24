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
 * Bus.h
 *
 * An address bus: handlers for accesses of 8 to 64 bits, and for the 8-bit
 * accesses of a separate IO space. Addresses have 32 bits and are aligned to
 * the size of the access. The byte order is up to the machine.
 */

#ifndef INCLUDED_BUS_H
#define INCLUDED_BUS_H

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bus
{
   void *object;                /* what the handlers are called with */
   UINT8 (*read8)(void *object, UINT32 addr);
   UINT16 (*read16)(void *object, UINT32 addr);
   UINT32 (*read32)(void *object, UINT32 addr);
   UINT64 (*read64)(void *object, UINT32 addr);
   void (*write8)(void *object, UINT32 addr, UINT8 data);
   void (*write16)(void *object, UINT32 addr, UINT16 data);
   void (*write32)(void *object, UINT32 addr, UINT32 data);
   void (*write64)(void *object, UINT32 addr, UINT64 data);
   UINT8 (*io_read8)(void *object, UINT32 addr);
   void (*io_write8)(void *object, UINT32 addr, UINT8 data);
} bus_t;

/* An empty bus: reads give all ones and writes go nowhere. The machine then
 * sets the handlers it has. */
void bus_init(bus_t *bus, void *object);

#define bus_read8(bus, addr)          ((bus)->read8((bus)->object, addr))
#define bus_read16(bus, addr)         ((bus)->read16((bus)->object, addr))
#define bus_read32(bus, addr)         ((bus)->read32((bus)->object, addr))
#define bus_read64(bus, addr)         ((bus)->read64((bus)->object, addr))
#define bus_write8(bus, addr, data)   ((bus)->write8((bus)->object, addr, data))
#define bus_write16(bus, addr, data)  ((bus)->write16((bus)->object, addr, data))
#define bus_write32(bus, addr, data)  ((bus)->write32((bus)->object, addr, data))
#define bus_write64(bus, addr, data)  ((bus)->write64((bus)->object, addr, data))
#define bus_io_read8(bus, addr)        ((bus)->io_read8((bus)->object, addr))
#define bus_io_write8(bus, addr, data) ((bus)->io_write8((bus)->object, addr, data))

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
/* Handlers that call the methods of a class, for the units that are C++ */
#define BUS_CLASS_READ(Class, name, type, Method) \
	static type name(void *object, UINT32 addr) { return ((Class *)object)->Method(addr); }
#define BUS_CLASS_WRITE(Class, name, type, Method) \
	static void name(void *object, UINT32 addr, type data) { ((Class *)object)->Method(addr, data); }
#endif

#endif	/* INCLUDED_BUS_H */
