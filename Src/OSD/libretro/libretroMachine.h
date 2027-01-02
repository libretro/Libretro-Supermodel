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
 * libretroMachine.h
 *
 * The machine of a game, whichever it is.
 */

#ifndef INCLUDED_LIBRETROMACHINE_H
#define INCLUDED_LIBRETROMACHINE_H

#include <boolean.h>
#include <retro_common_api.h>

#include "BlockFile.h"
#include "Game.h"
#include "GameLoader.h"
#include "Graphics/Render2D.h"
#include "Graphics/Render3D.h"
#include "Inputs/Inputs.h"
#include "Model1/Model1.h"
#include "Model2/Model2.h"
#include "Model3/Model3.h"
#include "Namco21/Namco21.h"
#include "Namco22/Namco22.h"
#include "Namco23/Namco23.h"
#include "OSD/Outputs.h"
#include "System32/System32.h"
#include "Util/Config.h"
#include "Util/FrameTimings.h"

RETRO_BEGIN_DECLS

typedef struct machine
{
   const game_t *game;
   model3_t *model3;             /* one of these, NULL for the others */
   model2_t *model2;
   model1_t *model1;
   namco21_t *namco21;
   namco22_t *namco22;
   namco23_t *namco23;
   system32_t *system32;
} machine_t;

/* The one for a game, which has to stay there as do the settings. It has no ROMs yet.
 * NULL if there is no memory. */
machine_t *machine_create(const config_t *config, const game_t *game);
/* With NULL too */
void machine_free(machine_t *machine);

/* Gives it the game's ROMs and all that is around it, and resets it */
bool machine_start(machine_t *machine, rom_set_t *roms, inputs_t *inputs, outputs_t *outputs);
void machine_reset(machine_t *machine);

/* Which of the linked cabinets it is was not known yet, or is not true any more: it has to be reset, as the wires
 * that tell the game are only looked at then */
bool machine_has_moved(const machine_t *machine);

/* Before anything but a frame is done with it from outside: some boards have threads.
 * Nothing with NULL. */
void machine_wait(machine_t *machine);

/* Before the first frame, and before the renderers go away */
void machine_attach_renderers(machine_t *machine, render2d_t *render2d, render3d_t *render3d, super_aa_t *super_aa);
void machine_detach_renderers(machine_t *machine);

/* Frames a second of the board, in millionths */
unsigned machine_frame_rate(const machine_t *machine);

/* The size of the picture. Some machines draw it without a GPU, and then nothing that has to do with renderers does
 * anything: true for these, */
bool machine_picture_size(const machine_t *machine, unsigned *width, unsigned *height);
/* until this one is told to have a GPU do it. Before it starts. */
void machine_use_gpu(machine_t *machine);
/* The most that it can be with the scale it has now */
void machine_picture_limit(const machine_t *machine, unsigned *width, unsigned *height);
/* How many times as large a picture that is drawn without a GPU is. Most machines can't do that: it stays as it is. */
void machine_set_scale(machine_t *machine, int scale);
/* Screens that are next to each other in it, each of them 4:3 */
unsigned machine_screens(const machine_t *machine);
/* Where that goes, in pixels of 0xXXRRGGBB and rows of @pitch bytes. NULL if a frame is not to be seen. */
void machine_set_picture(machine_t *machine, void *pixels, size_t pitch, bool is_slow);

/* The rate of the audio is @rate / @part, in Hz: that of the chips of the game, for the
 * frontend to resample. Known once it has started, for so many frames a second. */
void machine_audio_rate(const machine_t *machine, unsigned frame_rate, unsigned *rate, unsigned *part);
/* The audio is stereo, see OSD/Audio.h */
void machine_run_frame(machine_t *machine, bool skip_render, INT16 *audio, unsigned audio_frames);
/* The last one again */
void machine_render_frame(machine_t *machine);
const frame_timings_t *machine_timings(const machine_t *machine);

void machine_save_state(machine_t *machine, blockfile_t *file);
void machine_load_state(machine_t *machine, blockfile_t *file);
void machine_save_nvram(machine_t *machine, blockfile_t *file);
void machine_load_nvram(machine_t *machine, blockfile_t *file);
void machine_clear_nvram(machine_t *machine);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROMACHINE_H */
