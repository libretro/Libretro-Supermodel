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
 * nvram_model2.h
 *
 * The link settings of games of the Sega Model 1, Model 2 and System 32, where they keep them in
 * their EEPROM or backup RAM. It is only written to if it has what is known of the game, with the right
 * checksum: once the game has set it up, that is.
 */

#ifndef INCLUDED_NVRAM_MODEL2_H
#define INCLUDED_NVRAM_MODEL2_H

#include <stdint.h>
#include <boolean.h>
#include <retro_common_api.h>

#include "nvram_settings.h"

RETRO_BEGIN_DECLS

/* What a cabinet is that only watches */
#define NVRAM_ROLE_RELAY "r"
/* Alone: no cabinet that waits for others. A role that a game can have alone stays. */
#define NVRAM_ROLE_ALONE "0"

/* @family: see model1_comm_family(), model2_comm_family() and system32_comm_family(). The cabinets that a game can tell apart, 0 if its settings
 * are not known, and what it calls one that only watches, or NULL. */
unsigned nvram_model2_roles(const char *family);
const char *nvram_model2_relay(const char *family);

/* Whether it has settings that are right. The other arguments are as below. */
bool nvram_model2_is_set_up(const char *family, const uint16_t *eeprom, const uint8_t *backup_ram);

/* F1 Super Lap only says what version the settings are of when it is started the next time, and sets them up again then */
bool nvram_model2_is_finished(const char *family, const uint16_t *eeprom);

/* @role: one of the two above, "1" for the master or "2" and up for the others, of
 * @cabinets. NVRAM_INVALID: it is not set up yet, or not by a game that is known.
 * @eeprom: NVRAM_EEPROM_WORDS. @backup_ram: 16 KB, or 64 of the Model 1. The System 32 has none. */
enum nvram_result nvram_model2_apply(const char *family, const char *role, unsigned cabinets, uint16_t *eeprom,
      uint8_t *backup_ram);

RETRO_END_DECLS

#endif  /* INCLUDED_NVRAM_MODEL2_H */
