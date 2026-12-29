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
#include "OSD/Outputs.h"
#include "Util/Config.h"
#include "Util/FrameTimings.h"

RETRO_BEGIN_DECLS

typedef struct machine
{
   const game_t *game;
   model3_t *model3;             /* one of these, NULL for the others */
   model2_t *model2;
   model1_t *model1;
} machine_t;

/* The one for a game, which has to stay there as do the settings. It has no ROMs yet.
 * NULL if there is no memory. */
machine_t *machine_create(const config_t *config, const game_t *game);
/* With NULL too */
void machine_free(machine_t *machine);

/* Gives it the game's ROMs and all that is around it, and resets it */
bool machine_start(machine_t *machine, rom_set_t *roms, inputs_t *inputs, outputs_t *outputs);
void machine_reset(machine_t *machine);

/* Before anything but a frame is done with it from outside: some boards have threads.
 * Nothing with NULL. */
void machine_wait(machine_t *machine);

/* Before the first frame, and before the renderers go away */
void machine_attach_renderers(machine_t *machine, render2d_t *render2d, render3d_t *render3d, super_aa_t *super_aa);
void machine_detach_renderers(machine_t *machine);

/* The rate of the audio is @rate / @part, in Hz: that of the chips of the game, for the
 * frontend to resample. Known once it has started. */
void machine_audio_rate(const machine_t *machine, unsigned *rate, unsigned *part);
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
