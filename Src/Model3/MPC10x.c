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
 * MPC10x.c
 *
 * Motorola MPC105 and MPC106 PCI bridge and memory controllers.
 */

#include <string.h>

#include "MPC10x.h"
#include "OSD/Logger.h"

typedef struct mpc10x_value
{
   UINT8 reg;
   UINT32 value;
} mpc10x_value_t;

static const mpc10x_value_t mpc105_values[] =
{
   { 0x00, 0x00011057 },        /* device ID and vendor ID (Motorola) */
   { 0x04, 0x00800006 },        /* PCI command and PCI status */
   { 0x08, 0x00060000 },        /* class code and revision ID */
   { 0xA8, 0x0010FF00 },        /* processor interface config. 1 */
   { 0xAC, 0x060C000C },        /* processor interface config. 2 */
   { 0xB8, 0x04000000 },        /* to do: check manual */
   { 0xF0, 0x0000FF02 },        /* memory control config. 1 */
   { 0xF4, 0x00030000 },        /* memory control config. 2 */
   { 0xFC, 0x00000010 }         /* memory control config. 4 */
};

static const mpc10x_value_t mpc106_values[] =
{
   { 0x00, 0x00021057 },
   { 0x04, 0x00800006 },
   { 0x08, 0x00060000 },
   { 0x0C, 0x00000800 },        /* cache line size */
   { 0x70, 0x00CD0000 },        /* output driver control */
   { 0xA8, 0x0010FF00 },
   { 0xAC, 0x060C000C },
   { 0xB8, 0x04000000 },
   { 0xC0, 0x00000100 },        /* error enabling 1 */
   { 0xE0, 0x00420FFF },        /* emulation support configuration 1 */
   { 0xE8, 0x00200000 },        /* emulation support configuration 2 */
   { 0xF0, 0x0000FF02 },
   { 0xF4, 0x00030000 },
   { 0xFC, 0x00000010 }
};

void mpc10x_write_address(mpc10x_t *bridge, UINT32 data)
{
   /* A PCI device's register number is six bits further up. Whether the
    * bridge's own is limited to 0x3F as well is not clear from the manual. */
   bridge->pci_bus      = (data >> 8) & 0xFF;
   bridge->pci_device   = (data >> 19) & 0x1F;
   bridge->pci_function = (data >> 16) & 7;
   bridge->pci_reg      = data >> 24;
   if (bridge->pci_bus)
      DebugLog("Multiple PCI buses detected!\n");
}

UINT32 mpc10x_read_data(const mpc10x_t *bridge, unsigned bits, unsigned offset)
{
   UINT32 data = 0;
   unsigned i;

   if (bridge->pci_device)
      return pci_bus_read(bridge->bus, bridge->pci_device, (bridge->pci_reg >> 2) & 0x3C, bits, offset);
   for (i = 0; i < bits / 8; i++)
      data = (data << 8) | bridge->regs[(bridge->pci_reg + offset + i) & 0xFF];
   return data;
}

void mpc10x_write_data(mpc10x_t *bridge, unsigned bits, unsigned offset, UINT32 data)
{
   unsigned i;

   if (bridge->pci_device)
   {
      pci_bus_write(bridge->bus, bridge->pci_device, (bridge->pci_reg >> 2) & 0x3C, bits, offset, data);
      return;
   }
   for (i = 0; i < bits / 8; i++)
      bridge->regs[(bridge->pci_reg + offset + i) & 0xFF] = (UINT8)(data >> (bits - 8 - i * 8));
}

void mpc10x_write_register(mpc10x_t *bridge, unsigned reg, UINT8 data)
{
   reg &= 0xFF;
   bridge->regs[reg] = data;
   if (reg == 0xA8 && (data & 0x20))
      ErrorLog("MPC10x little endian mode not yet implemented!");
}

void mpc10x_reset(mpc10x_t *bridge)
{
   const mpc10x_value_t *v = mpc105_values;
   unsigned count          = sizeof(mpc105_values) / sizeof(mpc105_values[0]);

   if (bridge->model == 0x106)
   {
      v     = mpc106_values;
      count = sizeof(mpc106_values) / sizeof(mpc106_values[0]);
   }
   memset(bridge->regs, 0, sizeof(bridge->regs));
   for (; count; count--, v++)
   {
      bridge->regs[v->reg]     = (UINT8)v->value;
      bridge->regs[v->reg + 1] = (UINT8)(v->value >> 8);
      bridge->regs[v->reg + 2] = (UINT8)(v->value >> 16);
      bridge->regs[v->reg + 3] = (UINT8)(v->value >> 24);
   }
   bridge->pci_bus      = 0;
   bridge->pci_device   = 0;
   bridge->pci_function = 0;
   bridge->pci_reg      = 0;
   DebugLog("MPC%X reset\n", bridge->model);
}

void mpc10x_set_model(mpc10x_t *bridge, int model)
{
   if (model != 0x105 && model != 0x106)
   {
      ErrorLog("Invalid MPC10x model number (%X).", model);
      model = 0x105;
   }
   bridge->model = model;
}

void mpc10x_init(mpc10x_t *bridge, const pci_bus_t *bus)
{
   bridge->bus   = bus;
   bridge->model = 0x105;
   mpc10x_reset(bridge);
}

void mpc10x_save_state(const mpc10x_t *bridge, blockfile_t *file)
{
   blockfile_new_block(file, "MPC10x", "Src/Model3/MPC10x.cpp");
   blockfile_write(file, bridge->regs, sizeof(bridge->regs));
   blockfile_write(file, &bridge->pci_bus, sizeof(bridge->pci_bus));
   blockfile_write(file, &bridge->pci_device, sizeof(bridge->pci_device));
   blockfile_write(file, &bridge->pci_function, sizeof(bridge->pci_function));
   blockfile_write(file, &bridge->pci_reg, sizeof(bridge->pci_reg));
}

void mpc10x_load_state(mpc10x_t *bridge, blockfile_t *file)
{
   if (!blockfile_find_block(file, "MPC10x"))
   {
      ErrorLog("Unable to load MPC%X state. Save state file is corrupt.", bridge->model);
      return;
   }
   blockfile_read(file, bridge->regs, sizeof(bridge->regs));
   blockfile_read(file, &bridge->pci_bus, sizeof(bridge->pci_bus));
   blockfile_read(file, &bridge->pci_device, sizeof(bridge->pci_device));
   blockfile_read(file, &bridge->pci_function, sizeof(bridge->pci_function));
   blockfile_read(file, &bridge->pci_reg, sizeof(bridge->pci_reg));
}
