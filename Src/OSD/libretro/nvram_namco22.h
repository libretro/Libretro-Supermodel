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
 * nvram_namco22.h
 *
 * The number that linked cabinets of the Namco System 22 have to have, each its own, where a
 * game keeps it in its EEPROM. It is only written to if it has what is known of the game,
 * with the right checksum: once the game has set it up, that is.
 */

#ifndef INCLUDED_NVRAM_NAMCO22_H
#define INCLUDED_NVRAM_NAMCO22_H

#include <stdint.h>
#include <retro_common_api.h>

#include "nvram_settings.h"

RETRO_BEGIN_DECLS

/* @family: see namco22_link_family(). How many numbers there are, 0 if it is not known where they go. */
unsigned nvram_namco22_numbers(const char *family);

/* @number: from 1 on. A cabinet that gets another one also gets the car with it, which can then be changed in the test
 * menu. NVRAM_INVALID: it is not set up yet, or not by a game that is known. @eeprom: 8 KB. */
enum nvram_result nvram_namco22_apply(const char *family, unsigned number, uint8_t *eeprom);

RETRO_END_DECLS

#endif  /* INCLUDED_NVRAM_NAMCO22_H */
