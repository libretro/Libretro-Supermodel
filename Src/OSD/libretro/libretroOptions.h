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
 * libretroOptions.h
 *
 * The core options: registering them, those that only some games have and which of
 * them the frontend shows, and what they are set to.
 */

#ifndef INCLUDED_LIBRETROOPTIONS_H
#define INCLUDED_LIBRETROOPTIONS_H

#include <boolean.h>
#include <retro_common_api.h>

#include "CoreOptionsTypes.h"
#include "Game.h"
#include "nvram_settings.h"

RETRO_BEGIN_DECLS

/* Gives them to the frontend. Belongs in retro_set_environment(). */
void options_register(void);
void options_deinit(void);

/* Reads those that every game has into g_options */
void options_read(void);

/* The game that is loaded, NULL for none. It has to stay where it is. */
void options_set_game(const game_t *game);

/* Shows the options that the game has and hides those of all others. True if any
 * has been shown or hidden since options_visibility_changed() was called. */
void options_update_visibility(void);
bool options_visibility_changed(void);

/* What the option for a setting of the game's NVRAM has. NULL without one. */
const char *options_nvram_value(enum nvram_setting setting);

/* The cabinets that the game can be linked with at most, 0 if it can't be */
unsigned options_max_cabinets(void);

/* The cabinets this one is linked with, itself included: those of the frontend's
 * session if there are others, or else what the option has. 1 is none. */
unsigned options_cabinets(void);

/* The role to set up in the NVRAM, for nvram_link_select(). NULL to leave it. */
const char *options_link_role(void);
/* The same for a game of the Model 2 or a Namco board, as nvram_model2_apply() takes it. NULL: to be left as it is. */
const char *options_cabinet_role(void);

/* The game, or the one it is a variant of */
bool options_game_is(const char *name);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROOPTIONS_H */
