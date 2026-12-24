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
 * PCI.c
 *
 * The PCI bus.
 */

#include <stddef.h>

#include "PCI.h"

#include "OSD/Logger.h"

static const pci_device_t *pci_bus_find(const pci_bus_t *bus, unsigned device)
{
   unsigned i;

   for (i = 0; i < bus->count; i++)
   {
      if (bus->devices[i].device == device)
         return &bus->devices[i];
   }
   return NULL;
}

void pci_bus_init(pci_bus_t *bus)
{
   bus->count = 0;
}

void pci_bus_attach(pci_bus_t *bus, unsigned device, void *object, pci_read_t read, pci_write_t write)
{
   pci_device_t *d;

   if (bus->count == PCI_MAX_DEVICES)
   {
      ErrorLog("No room for PCI device %u.", device);
      return;
   }
   d         = &bus->devices[bus->count++];
   d->object = object;
   d->read   = read;
   d->write  = write;
   d->device = device;
}

UINT32 pci_bus_read(const pci_bus_t *bus, unsigned device, unsigned reg, unsigned bits, unsigned offset)
{
   const pci_device_t *d = pci_bus_find(bus, device);

   if (d)
      return d->read(d->object, device, reg, bits, offset);
   DebugLog("PCI read request for unknown device (device=%u, reg=%X)\n", device, reg);
   return 0;
}

void pci_bus_write(const pci_bus_t *bus, unsigned device, unsigned reg, unsigned bits, unsigned offset, UINT32 data)
{
   const pci_device_t *d = pci_bus_find(bus, device);

   if (d)
      d->write(d->object, device, reg, bits, offset, data);
   else
      DebugLog("PCI write request for unknown device (device=%u, reg=%X, data=%X)\n", device, reg, data);
}
