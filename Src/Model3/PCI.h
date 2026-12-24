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
 * PCI.h
 *
 * The PCI bus, as far as configuration space goes: it passes accesses on to the
 * devices attached to it.
 *
 * References
 * ----------
 * 1. "MPC106 PCI/Bridge/Memory Controller User's Manual" (MPC106UM/D Rev.1)
 *    Sec.7.4.5 describes the PCI configuration space header.
 */

#ifndef INCLUDED_PCI_H
#define INCLUDED_PCI_H

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PCI_MAX_DEVICES 4

/* Handlers of a device's configuration space.
 *    device   its number, as one object may be several
 *    reg      register, a multiple of 4
 *    bits     width of the access: 8, 16 or 32
 *    offset   byte within the register, aligned to the width
 * Data is big endian and as wide as the access. */
typedef UINT32 (*pci_read_t)(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset);
typedef void (*pci_write_t)(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset, UINT32 data);

typedef struct pci_device
{
   void *object;
   pci_read_t read;
   pci_write_t write;
   unsigned device;
} pci_device_t;

typedef struct pci_bus
{
   pci_device_t devices[PCI_MAX_DEVICES];
   unsigned count;
} pci_bus_t;

void pci_bus_init(pci_bus_t *bus);
void pci_bus_attach(pci_bus_t *bus, unsigned device, void *object, pci_read_t read, pci_write_t write);

/* 0 where there is no device */
UINT32 pci_bus_read(const pci_bus_t *bus, unsigned device, unsigned reg, unsigned bits, unsigned offset);
void pci_bus_write(const pci_bus_t *bus, unsigned device, unsigned reg, unsigned bits, unsigned offset, UINT32 data);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_PCI_H */
