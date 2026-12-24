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
 * 53C810.h
 *
 * NCR 53C810 SCSI controller: its registers and the SCRIPTS instructions the
 * games use, which only copy memory.
 */

#ifndef INCLUDED_53C810_H
#define INCLUDED_53C810_H

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "IRQ.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCSI_REGISTERS 0x60

typedef struct scsi
{
   const bus_t *bus;            /* big endian: DMA, and SCRIPTS instructions */
   irq_t *irq;
   unsigned irq_bit;            /* what it raises */
   /* These registers are kept here and not in regs[] */
   UINT32 temp;                 /* TEMP */
   UINT32 dsp;                  /* DSP: address of the next instruction */
   UINT32 dsps;                 /* DSPS: its second word */
   UINT32 dbc;                  /* DBC: byte counter (24 bits) */
   UINT8 dcmd;                  /* DCMD: command */
   UINT8 dcntl;                 /* DCNTL: DMA control */
   UINT8 dmode;                 /* DMODE: DMA mode */
   UINT8 dstat;                 /* DSTAT: DMA status */
   UINT8 dien;                  /* DIEN: DMA interrupt enable */
   UINT8 istat;                 /* ISTAT: interrupt status */
   UINT8 base_address;          /* top byte of where the game wants the controller */
   bool halt;                   /* stopped by an interrupt instruction */
   UINT8 regs[SCSI_REGISTERS];
} scsi_t;

void scsi_init(scsi_t *scsi, const bus_t *bus, irq_t *irq, unsigned irq_bit);
void scsi_reset(scsi_t *scsi);

UINT8 scsi_read(scsi_t *scsi, unsigned reg);
void scsi_write(scsi_t *scsi, unsigned reg, UINT8 data);

/* PCI configuration space, see PCI.h */
UINT32 scsi_pci_read(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset);
void scsi_pci_write(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset, UINT32 data);

void scsi_save_state(const scsi_t *scsi, blockfile_t *file);
void scsi_load_state(scsi_t *scsi, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_53C810_H */
