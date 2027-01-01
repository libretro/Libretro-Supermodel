/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 ** FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 ** details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * V60.h
 *
 * NEC V60 (uPD70615), the main processor of the Sega Model 1 and System 32.
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME, by way of
 * Supermodel's port of it. Portions Copyright (c) Farfetch'd and R. Belmont,
 * used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * There is one of them, and others take its place for a while (v60_exchange). An instruction takes 8 cycles, whichever it
 * is, unless it is told how many the bus takes. The bus
 * has 24 bits for addresses and 16 for data: only its 8 and 16-bit handlers are
 * called, the latter with even addresses. What is wider or not aligned is done
 * in parts, the lowest address first.
 */

#ifndef INCLUDED_V60_H
#define INCLUDED_V60_H

#include <stddef.h>

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Number of the interrupt that is taken */
typedef int (*v60_irq_ack_t)(void *object);

/* The memory and the IO space, either of which there may be none of: it reads as all ones */
void   v60_init(const bus_t *memory, const bus_t *io, v60_irq_ack_t irq_ack, void *object);
/* PSW, PC and some others get what they start with. The other registers and the lines stay. */
void   v60_reset(void);

/* It is a V70 (uPD70632). To a program that is another number in a register. After v60_init(). */
void   v60_set_v70(void);
/* From now on instructions take as long as they do with a bus that has cycles of so many clocks, for each of the 16
 * megabytes that there are. It can be changed by a handler of the bus. */
void   v60_set_bus_clocks(const UINT8 *clocks);

/* For boards that have two: what is in @other, of v60_get_size() bytes, is the one that all of these are for, and the one
 * that was is there. Before its v60_init() it has to be 0. Not while it runs. */
size_t v60_get_size(void);
void   v60_exchange(void *other);

/* Instructions that are wholly in there are read from @data and not from the bus. Another one
 * with the same start takes its place, and none does with a size of 0. They are not over each other. */
void   v60_set_fetch_region(UINT32 start, UINT32 size, const UINT8 *data);

/* @steady: whether reading an address of the memory again within a run gives the same, unless it is written, and does
 * nothing. Loops that only wait for something there are skipped then, to the same result. */
void   v60_skip_idle(bool (*steady)(void *object, UINT32 addr));

/* Runs for @cycles, up to an instruction more, or until v60_stop(). Gives how many it was. */
int    v60_run(int cycles);
/* How many it is so far, 0 outside of that */
int    v60_cycles_run(void);
/* No other instruction after this one. For the handlers of the bus, as is the next. */
void   v60_stop(void);
/* That as well, and if this is one that reads from the IO space, it is done again */
void   v60_stall(void);

/* While it is on, an interrupt is taken as soon as they are enabled. If the processor runs, the
 * line changes after the instruction, and that is the last one. */
void   v60_set_irq(bool on);

UINT32 v60_get_pc(void);
/* For tests: register @n of the 68, which are the 32 of a program, PC, PSW and the privileged ones */
UINT32 v60_get_register(unsigned n);
void   v60_set_register(unsigned n, UINT32 data);
/* It came to something that it can not do, and does nothing until it is reset */
bool   v60_has_crashed(void);

void   v60_save_state(blockfile_t *file, const char *name);
void   v60_load_state(blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_V60_H */
