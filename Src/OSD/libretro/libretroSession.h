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
 * libretroSession.h
 *
 * A game that runs: its files and settings, the machine, the renderers and what the
 * player does with it. There is one at a time.
 */

#ifndef INCLUDED_LIBRETROSESSION_H
#define INCLUDED_LIBRETROSESSION_H

#include <stdint.h>
#include <boolean.h>
#include <retro_common_api.h>

#include "Game.h"
#include "Inputs/Inputs.h"
#include "libretroMachine.h"

RETRO_BEGIN_DECLS


/* In millionths of a hertz. 60 Hz is what displays have, the other is the Model 3's. */
#define FRAME_RATE_60_HZ    60000000
#define FRAME_RATE_NATIVE   57524160

typedef struct session
{
   machine_t *machine;           /* NULL without a game */
   inputs_t *inputs;             /* the same */
   game_t    game;
   unsigned  frame_rate;         /* FRAME_RATE_*, from the game being loaded on */

   /* The picture, and the 4:3 area of the game in the middle of it. In pixels of the
    * output, which are drawn @aa times as wide and high. */
   unsigned  width, height;
   unsigned  view_width, view_height;
   int       aa;

   /* Between frames: what is left of a sample, in the units of next_audio_frames(), and how
    * many frames were skipped since the last one that was shown */
   uint64_t  audio_remainder;
   unsigned  audio_rate, audio_rate_part;     /* the rate is one by the other, in Hz */
   unsigned  skip_counter;

   /* What the last frame took, while the timing overlay is on */
   uint64_t  engine_ticks;
   uint64_t  audio_ticks;
} session_t;

extern session_t session;

/* Where the files are. Those of the first directory are put there if they are missing. */
void session_set_paths(const char *system_directory, const char *save_directory);

/* Finds out what game it is and gets its settings. Then there is a machine, but not one
 * that can run before session_start(). session_end() has to follow in any case. */
bool session_load(const char *path);
bool session_start(void);
void session_end(void);

void session_reset(void);

/* The state that Supermodel.ini has a game start with, if there is one. Once it has its NVRAM. */
void session_load_first_state(void);

/* With a new context, and before it goes away */
bool session_create_renderers(void);
void session_free_renderers(void);

/* After ui_init() */
void session_create_crosshairs(void);

/* The renderers are only created again if this changes anything. False if they can't be. */
bool session_resize(unsigned view_width, unsigned view_height, unsigned width, unsigned height);
/* If that is another one than before session_resize() has to come next */
void session_set_widescreen(bool enabled, bool wide_background);

/* The framebuffer to draw to, which can be another one every frame. Only for OpenGL. */
void session_set_target(unsigned framebuffer);

/* Runs a frame and gives the frontend its audio */
void session_run(bool skip_render);
/* The same for a machine that draws without a GPU: to these rows of @pitch bytes, or NULL for a frame that is not
 * to be seen */
void session_run_picture(void *pixels, size_t pitch, bool is_slow);
bool session_is_paused(void);

/* Settings that change while a game runs */
void session_set_crosshairs(unsigned players);
void session_set_network(unsigned cabinets);
void session_set_volumes(int sound, int music);
void session_set_driving_layout(void);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROSESSION_H */
