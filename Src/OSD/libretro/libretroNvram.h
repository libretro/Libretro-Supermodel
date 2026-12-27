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
 * libretroNvram.h
 *
 * The NVRAM of the machine as the save RAM of the frontend, and what the core
 * options set up in it.
 */

#ifndef INCLUDED_LIBRETRONVRAM_H
#define INCLUDED_LIBRETRONVRAM_H

#include <stddef.h>
#include <boolean.h>
#include <retro_common_api.h>

#include "libretroMachine.h"

RETRO_BEGIN_DECLS

/* A backup RAM, an EEPROM and what a block file has around them */
#define NVRAM_FILE_SIZE (0x20000 + 2048)

/* Forgets the last game's */
void nvram_reset(void);

/* What the frontend keeps in its .srm file. Once the machine has its NVRAM this
 * brings it up to date first. */
void *nvram_memory(void);

/* Before the machine is gone. What it had stays in the file. */
void nvram_stop(void);

/* On the first frame, when the frontend has loaded its file: gives it to the
 * machine, or a .nv file of the standalone emulator, or a new one. Then what the
 * options have. */
void nvram_start(machine_t *machine, const char *save_directory);

/* Writes the settings that the options have into the NVRAM, or only if they are others than
 * the last ones: a state can have an NVRAM of its own. True if that changed anything, which
 * the game sees after a reset. */
bool nvram_apply_options(bool always);

/* To be called whenever something else has written the NVRAM: finds out which way
 * the yoke of Star Wars Trilogy goes (g_star_wars_invert_x), and brings the file up
 * to date */
void nvram_changed(void);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETRONVRAM_H */
