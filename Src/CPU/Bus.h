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

typedef struct bus
{
   void *object;                /* what the handlers are called with */
   UINT8 (*read8)(void *object, UINT32 addr);
   UINT32 (*read32)(void *object, UINT32 addr);
   void (*write8)(void *object, UINT32 addr, UINT8 data);
   void (*write32)(void *object, UINT32 addr, UINT32 data);
} bus_t;

#define bus_read8(bus, addr)          ((bus)->read8((bus)->object, addr))
#define bus_read32(bus, addr)         ((bus)->read32((bus)->object, addr))
#define bus_write8(bus, addr, data)   ((bus)->write8((bus)->object, addr, data))
#define bus_write32(bus, addr, data)  ((bus)->write32((bus)->object, addr, data))

#ifdef __cplusplus
/* The same as a class, for the units that are C++ */
class IBus
{
public:
	virtual UINT8	Read8(UINT32 /*addr*/)	{ return 0xFF; }
	virtual UINT16	Read16(UINT32 /*addr*/)	{ return 0xFFFF; }
	virtual UINT32	Read32(UINT32 /*addr*/)	{ return 0xFFFFFFFF; }
	virtual UINT64	Read64(UINT32 /*addr*/)	{ return 0xFFFFFFFFFFFFFFFFULL; }

	virtual void	Write8(UINT32 /*addr*/, UINT8 /*data*/)		{}
	virtual void	Write16(UINT32 /*addr*/, UINT16 /*data*/)	{}
	virtual void	Write32(UINT32 /*addr*/, UINT32 /*data*/)	{}
	virtual void	Write64(UINT32 /*addr*/, UINT64 /*data*/)	{}

	virtual UINT8	IORead8(UINT32 /*addr*/)	{ return 0xFF; }
	virtual void	IOWrite8(UINT32 /*addr*/, UINT8 /*data*/)	{}
};
#endif

#endif	/* INCLUDED_BUS_H */
