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

INT16 audio_frames[2 * AUDIO_MAX_FRAMES];
static unsigned dropped;        /* frames the frontend did not accept */

void PlayAudio(unsigned frames)
{
   unsigned done = 0;

   if (!audio_batch_cb)
      return;

   /* The frontend is asked again for what it left, until it takes nothing */
   while (frames > 0)
   {
      const size_t accepted = audio_batch_cb(audio_frames + 2 * done, frames);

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
   dropped = 0;
}
