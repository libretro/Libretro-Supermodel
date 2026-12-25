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
 * nvram_settings.h
 *
 * What the operator of a machine can set up in its test menu, for the games whose
 * NVRAM is known: which settings a game has, what they can be, and how they are
 * written into its EEPROM and backup RAM.
 */

#ifndef INCLUDED_NVRAM_SETTINGS_H
#define INCLUDED_NVRAM_SETTINGS_H

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>
#include <retro_common_api.h>

#include "Game.h"

RETRO_BEGIN_DECLS

#define NVRAM_EEPROM_WORDS    64
#define NVRAM_BACKUP_RAM_SIZE 0x20000

enum nvram_setting
{
   NVRAM_COUNTRY = 0,
   NVRAM_DIFFICULTY,
   NVRAM_LINK_MODE,
   NVRAM_LINK_ID,
   NVRAM_CABINET,
   NVRAM_SPECIAL_CAR,
   NVRAM_DISPLAY_TYPE,
   NVRAM_CHRISTMAS_MODE,
   NVRAM_VOCAL,
   NVRAM_LEVER_FEEDBACK,
   NVRAM_DEFAULT_VIEW,
   NVRAM_CALIBRATION,
   NVRAM_SETTINGS
};

typedef struct nvram_value
{
   const char *key;
   const char *label;
   uint16_t    stored;
} nvram_value_t;

typedef struct nvram_setting_info
{
   const char          *label;
   const char          *description;
   const nvram_value_t *values;
   unsigned             count;
} nvram_setting_info_t;

/*
 * A released ROM set whose settings have been checked. Variants have entries of
 * their own. Prototypes and location tests are left out. The defaults are those of
 * the frontend's options: the country is Export or else USA, the others are what
 * the game has or something safe. NULL is for settings it does not have.
 */
typedef struct nvram_game
{
   const char *name;
   const char *parent;
   const char *defaults[NVRAM_SETTINGS];
} nvram_game_t;

extern const nvram_game_t nvram_games[];
extern const unsigned     nvram_game_count;

/* The value to give each setting, NULL to leave it as it is */
typedef struct nvram_selection
{
   const char *values[NVRAM_SETTINGS];
   bool        calibrate;       /* give the analog controls their full range */
} nvram_selection_t;

enum nvram_result
{
   NVRAM_UNSUPPORTED = 0,       /* nothing to do */
   NVRAM_INVALID,               /* it is not laid out as this game's are */
   NVRAM_UNCHANGED,
   NVRAM_CHANGED
};

/* What the key of a setting's option ends with */
const char *nvram_setting_suffix(enum nvram_setting setting);

/* NULL if the game does not have it */
const nvram_setting_info_t *nvram_setting_find(const game_t *game, enum nvram_setting setting);
const char *nvram_setting_default(const game_t *game, enum nvram_setting setting);
bool nvram_setting_has(const game_t *game, enum nvram_setting setting, const char *value);

/*
 * The cabinets a game can tell apart when they are linked, 0 if it can't be told
 * its role, and whether one more can only watch. This has nothing to do with there
 * being a network board, or how many cabinets it takes.
 */
unsigned nvram_link_roles(const game_t *game);
bool     nvram_link_has_relay(const game_t *game);

/* Selects a role: "0" not linked, "1" the master, "2" and up the others, "r" the one
 * that watches. False, with nothing selected, if the game has no such role. */
bool nvram_link_select(const game_t *game, const char *role, nvram_selection_t *selection);

bool nvram_selection_any(const nvram_selection_t *selection);

/* Whether this is the EEPROM of a Star Wars Trilogy, and whether of the Upright cabinet */
bool nvram_is_star_wars(const uint16_t *eeprom);
#define nvram_star_wars_upright(eeprom) (!((eeprom)[12] & 0x0400))

/* Writes the selection where it is in the NVRAM, and the new checksum */
enum nvram_result nvram_apply(const game_t *game, uint16_t *eeprom, uint8_t *backup_ram,
      const nvram_selection_t *selection);

/* What the EEPROM of a ROM set has when the game has set it up for the first time.
 * NULL if there is none here. */
const uint16_t *nvram_factory_eeprom(const char *name);

RETRO_END_DECLS

#endif  /* INCLUDED_NVRAM_SETTINGS_H */
