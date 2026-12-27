/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * libretroState.h
 *
 * Save states: those of the frontend, and those that the emulator writes itself,
 * which are the standalone one's.
 */

#ifndef INCLUDED_LIBRETROSTATE_H
#define INCLUDED_LIBRETROSTATE_H

#include <stddef.h>
#include <boolean.h>
#include <retro_common_api.h>

#include "libretroMachine.h"

RETRO_BEGIN_DECLS

/* Always the same for a game. 0 if there is something wrong. */
size_t state_size(machine_t *machine);
/* The checksum takes about as long as the rest. Without it a state is loaded unchecked. */
bool   state_save(machine_t *machine, void *data, size_t size, bool checksum);

/* Checks all of it first. The machine is only changed by a state that is whole and of
 * the same game. */
bool   state_load(machine_t *machine, const void *data, size_t size);

/* Both log how it went */
void   state_save_file(machine_t *machine, const char *path);
void   state_load_file(machine_t *machine, const char *path);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROSTATE_H */
