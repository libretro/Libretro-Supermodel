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
 * libretroAudio.c
 *
 * Audio output through libretro: stereo, a video frame's worth with every video
 * frame, at the rate of the machine's chips.
 */

#include <stddef.h>

#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "libretro_cbs.h"

INT32 audio_frames[2 * AUDIO_MAX_FRAMES];
/* What the frontend gets of it */
static union
{
   float f32[2 * AUDIO_MAX_FRAMES];
   INT16 s16[2 * AUDIO_MAX_FRAMES];
} converted;
static retro_audio_sample_batch_float_t batch_float;   /* NULL if the frontend has none */
static unsigned dropped;        /* frames the frontend did not accept */

void OpenAudio(void)
{
   struct retro_audio_sample_float_callback callback;

   callback.batch = NULL;
   batch_float    = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_SAMPLE_BATCH_FLOAT, &callback))
      batch_float = callback.batch;
   InfoLog("[Supermodel] Audio output: %s.", batch_float ? "floating point" : "16 bits");
}

/* The only rounding is that to what the frontend takes: to the nearest, and with 16 bits away
 * from 0 */
static void convert(unsigned frames)
{
   unsigned i;

   if (batch_float)
   {
      for (i = 0; i < 2 * frames; i++)
         converted.f32[i]   = (float)audio_frames[i] * (1.0f / AUDIO_ONE);
   }
   else
   {
      for (i = 0; i < 2 * frames; i++)
      {
         const INT32 value  = audio_frames[i];
         const INT32 rounded = value < 0 ? -((-value + 2048) >> 12) : (value + 2048) >> 12;

         converted.s16[i]   = (INT16)(rounded > 32767 ? 32767 : rounded);
      }
   }
}

void PlayAudio(unsigned frames)
{
   unsigned done = 0;

   if (!batch_float && !audio_batch_cb)
      return;
   convert(frames);

   /* The frontend is asked again for what it left, until it takes nothing */
   while (frames > 0)
   {
      const size_t accepted = batch_float ? batch_float(converted.f32 + 2 * done, frames)
         : audio_batch_cb(converted.s16 + 2 * done, frames);

      if (accepted == 0 || accepted > frames)
         break;
      done   += (unsigned)accepted;
      frames -= (unsigned)accepted;
   }
   dropped += frames;
}

void CloseAudio(void)
{
   if (dropped > 0)
      InfoLog("[Supermodel] The audio frontend did not accept %u frame(s).", dropped);
   dropped     = 0;
   batch_float = NULL;
}
