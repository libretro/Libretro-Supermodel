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
 * MPC10x.h
 *
 * Motorola MPC105 and MPC106 PCI bridge and memory controllers.
 */

#ifndef INCLUDED_MPC10X_H
#define INCLUDED_MPC10X_H

#include "BlockFile.h"
#include "PCI.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mpc10x
{
   const pci_bus_t *bus;
   int model;                   /* 0x105 or 0x106 */
   /* the PCI configuration address that was set */
   unsigned pci_bus;            /* 8 bits */
   unsigned pci_device;         /* 5 bits */
   unsigned pci_function;       /* 3 bits */
   unsigned pci_reg;            /* 8 bits */
   UINT8 regs[256];             /* little endian */
} mpc10x_t;

/* An MPC105 on @bus */
void mpc10x_init(mpc10x_t *bridge, const pci_bus_t *bus);
void mpc10x_set_model(mpc10x_t *bridge, int model);
/* The registers of the model that is set */
void mpc10x_reset(mpc10x_t *bridge);

/* The address register, which is little endian */
void mpc10x_write_address(mpc10x_t *bridge, UINT32 data);
/* The data at that address, which the bridge itself has as device 0. @bits is
 * the width of the access, @offset the byte within the register. */
UINT32 mpc10x_read_data(const mpc10x_t *bridge, unsigned bits, unsigned offset);
void mpc10x_write_data(mpc10x_t *bridge, unsigned bits, unsigned offset, UINT32 data);
/* Writes the bridge's registers directly */
void mpc10x_write_register(mpc10x_t *bridge, unsigned reg, UINT8 data);

void mpc10x_save_state(const mpc10x_t *bridge, blockfile_t *file);
void mpc10x_load_state(mpc10x_t *bridge, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MPC10X_H */
