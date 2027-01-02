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
 * libretroMachine.c
 *
 * The machine of a game: see libretroMachine.h.
 */

#include <stdlib.h>

#include "libretroMachine.h"
#include "libretroSession.h"

machine_t *machine_create(const config_t *config, const game_t *game)
{
   machine_t *machine = (machine_t *)calloc(1, sizeof(*machine));

   if (!machine)
      return NULL;
   machine->game      = game;
   if (system32_is_for(game))
      machine->system32 = system32_create(config, game);
   else if (namco23_is_for(game))
      machine->namco23 = namco23_create(config);
   else if (namco22_is_for(game))
      machine->namco22 = namco22_create(config);
   else if (namco21_is_for(game))
      machine->namco21 = namco21_create(config);
   else if (model1_is_for(game))
      machine->model1 = model1_create(config);
   else if (model2_is_for(game))
      machine->model2 = model2_create(config);
   else
      machine->model3 = model3_create(config);
   if (machine->system32 || machine->namco23 || machine->namco22 || machine->namco21 || machine->model1 || machine->model2 || machine->model3)
      return machine;
   free(machine);
   return NULL;
}

void machine_free(machine_t *machine)
{
   if (!machine)
      return;
   system32_free(machine->system32);
   namco23_free(machine->namco23);
   namco22_free(machine->namco22);
   namco21_free(machine->namco21);
   model1_free(machine->model1);
   model2_free(machine->model2);
   model3_free(machine->model3);
   free(machine);
}

bool machine_start(machine_t *machine, rom_set_t *roms, inputs_t *inputs, outputs_t *outputs)
{
   if (machine->system32)
   {
      if (!system32_load(machine->system32, roms))
         return false;
      machine->system32->inputs  = inputs;
      machine->system32->outputs = outputs;
   }
   else if (machine->namco23)
   {
      if (!namco23_load(machine->namco23, machine->game, roms))
         return false;
      machine->namco23->inputs  = inputs;
      machine->namco23->outputs = outputs;
   }
   else if (machine->namco22)
   {
      if (!namco22_load(machine->namco22, machine->game, roms))
         return false;
      machine->namco22->inputs  = inputs;
      machine->namco22->outputs = outputs;
   }
   else if (machine->namco21)
   {
      if (!namco21_load(machine->namco21, machine->game, roms))
         return false;
      machine->namco21->inputs  = inputs;
      machine->namco21->outputs = outputs;
   }
   else if (machine->model1)
   {
      if (!model1_load(machine->model1, machine->game, roms))
         return false;
      machine->model1->inputs  = inputs;
      machine->model1->outputs = outputs;
   }
   else if (machine->model2)
   {
      if (!model2_load(machine->model2, machine->game, roms))
         return false;
      machine->model2->inputs  = inputs;
      machine->model2->outputs = outputs;
   }
   else
   {
      if (!model3_load(machine->model3, machine->game, roms))
         return false;
      machine->model3->inputs  = inputs;
      machine->model3->outputs = outputs;
   }
   machine_reset(machine);
   return true;
}

void machine_reset(machine_t *machine)
{
   if (machine->system32)
      system32_reset(machine->system32);
   else if (machine->namco23)
      namco23_reset(machine->namco23);
   else if (machine->namco22)
      namco22_reset(machine->namco22);
   else if (machine->namco21)
      namco21_reset(machine->namco21);
   else if (machine->model1)
      model1_reset(machine->model1);
   else if (machine->model2)
      model2_reset(machine->model2);
   else
      model3_reset(machine->model3);
}

bool machine_has_moved(const machine_t *machine)
{
   if (machine->namco23)
      return namco22_link_has_moved(&machine->namco23->link);
   if (machine->namco22)
      return namco22_link_has_moved(&machine->namco22->link);
   return machine->namco21 && namco22_link_has_moved(&machine->namco21->link);
}

void machine_wait(machine_t *machine)
{
   if (machine)
      model3_wait(machine->model3);
}

void machine_attach_renderers(machine_t *machine, render2d_t *render2d, render3d_t *render3d, super_aa_t *super_aa)
{
   if (machine->system32)                /* it draws without them */
      return;
   if (machine->namco23)
      namco23_attach_renderers(machine->namco23, render3d->real3d.object, super_aa);
   else if (machine->namco22)
      namco22_attach_renderers(machine->namco22, render3d->real3d.object, super_aa);
   else if (machine->namco21)
      namco21_attach_renderers(machine->namco21, render3d->real3d.object, super_aa);
   else if (machine->model1)
      model1_attach_renderers(machine->model1, render2d, render3d->real3d.object, super_aa);
   else if (machine->model2)
      model2_attach_renderers(machine->model2, render2d, render3d->real3d.object, super_aa);
   else
      model3_attach_renderers(machine->model3, render2d, &render3d->real3d, super_aa);
}

void machine_detach_renderers(machine_t *machine)
{
   if (machine->system32)                /* it draws without them */
      return;
   if (machine->namco23)
      namco23_attach_renderers(machine->namco23, NULL, NULL);
   else if (machine->namco22)
      namco22_attach_renderers(machine->namco22, NULL, NULL);
   else if (machine->namco21)
      namco21_attach_renderers(machine->namco21, NULL, NULL);
   else if (machine->model1)
      model1_attach_renderers(machine->model1, NULL, NULL, NULL);
   else if (machine->model2)
      model2_attach_renderers(machine->model2, NULL, NULL, NULL);
   else
      model3_detach_renderers(machine->model3);
}

unsigned machine_frame_rate(const machine_t *machine)
{
   if (machine->system32)
      return SYSTEM32_FRAME_RATE;
   if (machine->namco21)
      return namco21_frame_rate(machine->namco21);
   return machine->namco23 ? NAMCO23_FRAME_RATE : machine->namco22 ? NAMCO22_FRAME_RATE : FRAME_RATE_NATIVE;
}

bool machine_picture_size(const machine_t *machine, unsigned *width, unsigned *height)
{
   const bool namco = machine->namco23 || machine->namco22;             /* the same */

   if (machine->system32)
   {
      *width  = machine->system32->width * system32_screens(machine->system32) * (unsigned)machine->system32->scale;
      *height = SYSTEM32_HEIGHT * (unsigned)machine->system32->scale;
      return true;
   }
   *width  = namco ? NAMCO22_WIDTH : 496;
   *height = namco ? NAMCO22_HEIGHT : machine->namco21 ? NAMCO21_HEIGHT : 384;
   return (machine->namco21 && !machine->namco21->uses_gpu) || (machine->namco23 && !machine->namco23->uses_gpu) || (machine->namco22 && !machine->namco22->uses_gpu);
}

void machine_picture_limit(const machine_t *machine, unsigned *width, unsigned *height)
{
   machine_picture_size(machine, width, height);
   if (machine->system32)
      *width = SYSTEM32_MAX_WIDTH * system32_screens(machine->system32) * (unsigned)machine->system32->scale;
}

void machine_set_scale(machine_t *machine, int scale)
{
   if (machine->system32)
      system32_set_scale(machine->system32, scale);
}

unsigned machine_screens(const machine_t *machine)
{
   return machine->system32 ? system32_screens(machine->system32) : 1;
}

void machine_use_gpu(machine_t *machine)
{
   if (machine->namco23)
      namco23_use_gpu(machine->namco23);
   else if (machine->namco22)
      namco22_use_gpu(machine->namco22);
   else if (machine->namco21)
      namco21_use_gpu(machine->namco21);
}

void machine_set_picture(machine_t *machine, void *pixels, size_t pitch, bool is_slow)
{
   if (machine->system32)
   {
      system32_set_picture(machine->system32, pixels, pitch);
      system32_set_slow_picture(machine->system32, is_slow);
   }
   else if (machine->namco23)
      namco23_set_picture(machine->namco23, pixels, pitch);
   else if (machine->namco22)
      namco22_set_picture(machine->namco22, pixels, pitch);
   else if (machine->namco21)
      namco21_set_picture(machine->namco21, pixels, pitch);
}

void machine_audio_rate(const machine_t *machine, unsigned frame_rate, unsigned *rate, unsigned *part)
{
   *rate    = 44100;                  /* the SCSP's */
   *part    = 1;
   if (machine->system32)
      system32_audio_rate(machine->system32, frame_rate, rate, part);
   else if (machine->namco23)
      namco23_audio_rate(frame_rate, rate, part);
   else if (machine->namco22)
      namco22_audio_rate(frame_rate, rate, part);
   else if (machine->namco21)
      namco21_audio_rate(machine->namco21, frame_rate, rate, part);
   else if (machine->model1)
      model1_audio_rate(machine->model1, rate, part);
   else if (machine->model2)
      model2_audio_rate(machine->model2, rate, part);
}

void machine_run_frame(machine_t *machine, bool skip_render, INT16 *audio, unsigned audio_frames)
{
   if (machine->system32)
      system32_run_frame(machine->system32, audio, audio_frames);
   else if (machine->namco23)
      namco23_run_frame(machine->namco23, skip_render, audio, audio_frames);
   else if (machine->namco22)
      namco22_run_frame(machine->namco22, skip_render, audio, audio_frames);
   else if (machine->namco21)
      namco21_run_frame(machine->namco21, skip_render, audio, audio_frames);
   else if (machine->model1)
      model1_run_frame(machine->model1, skip_render, audio, audio_frames);
   else if (machine->model2)
      model2_run_frame(machine->model2, skip_render, audio, audio_frames);
   else
      model3_run_frame(machine->model3, skip_render, audio, audio_frames);
}

void machine_render_frame(machine_t *machine)
{
   if (machine->system32)                /* it draws without them */
      return;
   if (machine->namco23)
      namco23_render_frame(machine->namco23);
   else if (machine->namco22)
      namco22_render_frame(machine->namco22);
   else if (machine->namco21)
      namco21_render_frame(machine->namco21);
   else if (machine->model1)
      model1_render_frame(machine->model1);
   else if (machine->model2)
      model2_render_frame(machine->model2);
   else
      model3_render_frame(machine->model3);
}

const frame_timings_t *machine_timings(const machine_t *machine)
{
   if (machine->system32)
      return &machine->system32->timings;
   if (machine->namco23)
      return &machine->namco23->timings;
   if (machine->namco22)
      return &machine->namco22->timings;
   if (machine->namco21)
      return &machine->namco21->timings;
   return machine->model1 ? &machine->model1->timings : machine->model2 ? &machine->model2->timings : &machine->model3->timings;
}

void machine_save_state(machine_t *machine, blockfile_t *file)
{
   if (machine->system32)
      system32_save_state(machine->system32, file);
   else if (machine->namco23)
      namco23_save_state(machine->namco23, file);
   else if (machine->namco22)
      namco22_save_state(machine->namco22, file);
   else if (machine->namco21)
      namco21_save_state(machine->namco21, file);
   else if (machine->model1)
      model1_save_state(machine->model1, file);
   else if (machine->model2)
      model2_save_state(machine->model2, file);
   else
      model3_save_state(machine->model3, file);
}

void machine_load_state(machine_t *machine, blockfile_t *file)
{
   if (machine->system32)
      system32_load_state(machine->system32, file);
   else if (machine->namco23)
      namco23_load_state(machine->namco23, file);
   else if (machine->namco22)
      namco22_load_state(machine->namco22, file);
   else if (machine->namco21)
      namco21_load_state(machine->namco21, file);
   else if (machine->model1)
      model1_load_state(machine->model1, file);
   else if (machine->model2)
      model2_load_state(machine->model2, file);
   else
      model3_load_state(machine->model3, file);
}

void machine_save_nvram(machine_t *machine, blockfile_t *file)
{
   if (machine->system32)
      system32_save_nvram(machine->system32, file);
   else if (machine->namco23)
      namco23_save_nvram(machine->namco23, file);
   else if (machine->namco22)
      namco22_save_nvram(machine->namco22, file);
   else if (machine->namco21)
      namco21_save_nvram(machine->namco21, file);
   else if (machine->model1)
      model1_save_nvram(machine->model1, file);
   else if (machine->model2)
      model2_save_nvram(machine->model2, file);
   else
      model3_save_nvram(machine->model3, file);
}

void machine_load_nvram(machine_t *machine, blockfile_t *file)
{
   if (machine->system32)
      system32_load_nvram(machine->system32, file);
   else if (machine->namco23)
      namco23_load_nvram(machine->namco23, file);
   else if (machine->namco22)
      namco22_load_nvram(machine->namco22, file);
   else if (machine->namco21)
      namco21_load_nvram(machine->namco21, file);
   else if (machine->model1)
      model1_load_nvram(machine->model1, file);
   else if (machine->model2)
      model2_load_nvram(machine->model2, file);
   else
      model3_load_nvram(machine->model3, file);
}

void machine_clear_nvram(machine_t *machine)
{
   if (machine->system32)
      system32_clear_nvram(machine->system32);
   else if (machine->namco23)
      namco23_clear_nvram(machine->namco23);
   else if (machine->namco22)
      namco22_clear_nvram(machine->namco22);
   else if (machine->namco21)
      namco21_clear_nvram(machine->namco21);
   else if (machine->model1)
      model1_clear_nvram(machine->model1);
   else if (machine->model2)
      model2_clear_nvram(machine->model2);
   else
      model3_clear_nvram(machine->model3);
}
