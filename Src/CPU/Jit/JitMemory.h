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
 * JitMemory.h
 *
 * Memory for a recompiler's code, which can be written and run.
 */

#ifndef INCLUDED_JITMEMORY_H
#define INCLUDED_JITMEMORY_H

#include <stddef.h>

#include <boolean.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The Switch has one buffer for all. It is given out in parts of this size. */
#define JIT_MEMORY_PART (8 * 1024 * 1024)
#define JIT_MEMORY_MOST (32 * 1024 * 1024)

/* NULL if there is none. @distance: from where it is written to where it runs, which is the same but on the Switch. */
UINT8 *jit_memory_take(size_t size, ptrdiff_t *distance);
void jit_memory_give(UINT8 *code, size_t size);

/* A thread of an Apple of 64-bit ARM can either write to it or run it */
void jit_memory_writable(bool writable);

/* Code has been written from @start to @end, where it is written */
void jit_memory_publish(UINT8 *start, UINT8 *end, ptrdiff_t distance);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_JITMEMORY_H */
