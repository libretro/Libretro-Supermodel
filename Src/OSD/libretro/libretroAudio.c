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
 * Audio output through libretro. Model 3 audio is 44.1 kHz in four channels,
 * mixed to stereo here.
 */

#include <stddef.h>
#include <stdint.h>

#include <retro_miscellaneous.h>
#include <retro_spsc.h>

#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "Types.h"
#include "libretro_cbs.h"

#define SAMPLE_RATE_M3    44100
#define MAX_SND_FREQ      75
#define MIN_SND_FREQ      45
#define BYTES_PER_SAMPLE  (2 * sizeof(INT16))

#define FADE_FRAMES       2048

/* Stereo frames on their way from the sound board, which may run in a thread of
 * its own, to the frontend. Neither side ever waits for the other. */
static retro_spsc_t audioQueue;
static AudioCallbackFPtr callback;      /* called when audio has been played */
static void *callbackData;
static int samples_per_frame_host = SAMPLE_RATE_M3 / 60;
static unsigned shortWrites;            /* frontend batch callbacks that accepted fewer frames than requested */
/* Mixer factors */
static float balanceFactorFrontLeft  = 1.0f;
static float balanceFactorFrontRight = 1.0f;
static float balanceFactorRearLeft   = 1.0f;
static float balanceFactorRearRight  = 1.0f;
static INT16 lastPlayedFrame[2];        /* faded out if the sound board falls behind */
static INT16 fade_buf[2 * FADE_FRAMES];
static bool audioQueueReady;
static bool flipGame;                   /* the game's channels are swapped */

void ResetLibretroAudio(void)
{
   /* Two silent packets, so that the frontend has something to play while
    * the sound board produces its first ones. */
   static const INT16 silence[2 * 1024];
   size_t bytes = 2 * samples_per_frame_host * BYTES_PER_SAMPLE;

   if (!audioQueueReady)
      return;

   retro_spsc_clear(&audioQueue);
   while (bytes > 0)
   {
      const size_t written = retro_spsc_write(&audioQueue, silence, MIN(bytes, sizeof(silence)));
      if (written == 0)
         break;
      bytes -= written;
   }
   lastPlayedFrame[0] = lastPlayedFrame[1] = 0;
}

void SetAudioCallback(AudioCallbackFPtr newCallback, void *newData)
{
   callback = newCallback;
   callbackData = newData;
}

static INT16 MixINT16(float x, float y)
{
   INT32 sum = (INT32)((x + y)*0.5f);
   if (sum > 32767)
      sum = 32767;
   if (sum < -32768)
      sum = -32768;
   return (INT16)sum;
}

void PlayCallback(unsigned len)
{
   size_t frames = len;
   bool frontend_short_write = false;

   if (!audio_batch_cb || !audioQueueReady)
      return;

   /* The frontend reads right out of the queue. What it does not accept stays
    * queued for the next call, and nothing is submitted after it. */
   while (frames > 0 && !frontend_short_write)
   {
      const void *data = NULL;
      const size_t queued = retro_spsc_peek_span(&audioQueue, &data) / BYTES_PER_SAMPLE;
      const size_t requested = MIN(frames, queued);
      const INT16 *samples = (const INT16 *)data;
      size_t accepted;

      if (requested == 0)
         break;

      accepted = audio_batch_cb(samples, requested);
      accepted = MIN(accepted, requested);
      if (accepted > 0)
      {
         lastPlayedFrame[0] = samples[2 * (accepted - 1)];
         lastPlayedFrame[1] = samples[2 * (accepted - 1) + 1];
         retro_spsc_skip(&audioQueue, accepted * BYTES_PER_SAMPLE);
      }
      frames -= accepted;
      frontend_short_write = accepted != requested;
   }

   if (!frontend_short_write && frames > 0)
   {
      /* The sound board has fallen behind. Fade to silence, which is less
       * jarring than a sudden stop. */
      const size_t requested = MIN(frames, FADE_FRAMES);
      size_t i;

      for (i = 0; i < requested; i++)
      {
         const float fade = 1.0f - (float)i / (float)requested;
         fade_buf[i*2]   = (INT16)(lastPlayedFrame[0] * fade);
         fade_buf[i*2+1] = (INT16)(lastPlayedFrame[1] * fade);
      }
      lastPlayedFrame[0] = lastPlayedFrame[1] = 0;
      frontend_short_write = audio_batch_cb(fade_buf, requested) < requested;
   }

   if (frontend_short_write)
      ++shortWrites;

   if (callback)
      callback(callbackData);
}

static void MixChannels(unsigned numSamples, const float *leftFrontBuffer, const float *rightFrontBuffer,
      const float *leftRearBuffer, const float *rightRearBuffer, INT16 *p, bool flipStereo)
{
   unsigned i;

   if (flipGame)
      flipStereo = !flipStereo;

   for (i = 0; i < numSamples; i++)
   {
      INT16 leftvalue  = MixINT16(leftFrontBuffer[i] * balanceFactorFrontLeft, leftRearBuffer[i] * balanceFactorRearLeft);
      INT16 rightvalue = MixINT16(rightFrontBuffer[i]*balanceFactorFrontRight, rightRearBuffer[i]*balanceFactorRearRight);

      if (flipStereo)
      {
         *p++ = rightvalue;
         *p++ = leftvalue;
      }
      else
      {
         *p++ = leftvalue;
         *p++ = rightvalue;
      }
   }
}

bool OpenAudio(float balancelr, float balancefr, float soundFreq_Hz, bool flip_stereo)
{
   flipGame = flip_stereo;

   balancelr  = MAX(-100.f, MIN(100.f, balancelr));
   balancelr *= 0.01f;
   balancefr  = MAX(-100.f, MIN(100.f, balancefr));
   balancefr *= 0.01f;

   balanceFactorFrontLeft  = (balancelr < 0.f ? 1.f + balancelr : 1.f) * (balancefr < 0 ? 1.f + balancefr : 1.f);
   balanceFactorFrontRight = (balancelr > 0.f ? 1.f - balancelr : 1.f) * (balancefr < 0 ? 1.f + balancefr : 1.f);
   balanceFactorRearLeft   = (balancelr < 0.f ? 1.f + balancelr : 1.f) * (balancefr > 0 ? 1.f - balancefr : 1.f);
   balanceFactorRearRight  = (balancelr > 0.f ? 1.f - balancelr : 1.f) * (balancefr > 0 ? 1.f - balancefr : 1.f);

   if (soundFreq_Hz > MAX_SND_FREQ) soundFreq_Hz = MAX_SND_FREQ;
   if (soundFreq_Hz < MIN_SND_FREQ) soundFreq_Hz = MIN_SND_FREQ;
   samples_per_frame_host = (INT32)(SAMPLE_RATE_M3 / soundFreq_Hz);

   if (audioQueueReady)
      retro_spsc_free(&audioQueue);
   audioQueueReady = retro_spsc_init(&audioQueue, 8192 * BYTES_PER_SAMPLE);
   if (!audioQueueReady)
      return false;
   ResetLibretroAudio();
   shortWrites = 0;

   return true;
}

bool OutputAudio(unsigned numSamples, const float *leftFrontBuffer, const float *rightFrontBuffer,
      const float *leftRearBuffer, const float *rightRearBuffer, bool flipStereo)
{
   size_t room, queued;
   unsigned done;

   if (!audioQueueReady)
      return true;

   if (numSamples > (unsigned)samples_per_frame_host)
      numSamples = samples_per_frame_host;

   /* Without room for all of it the packet is dropped */
   room = retro_spsc_write_avail(&audioQueue);
   if (room < numSamples * BYTES_PER_SAMPLE)
      return true;

   /* Mix straight into the queue, in two parts if it wraps around */
   for (done = 0; done < numSamples; )
   {
      void *dest = NULL;
      const size_t span = retro_spsc_write_begin(&audioQueue, &dest) / BYTES_PER_SAMPLE;
      const unsigned count = (unsigned)MIN((size_t)(numSamples - done), span);

      if (count == 0)
         break;
      MixChannels(count, leftFrontBuffer + done, rightFrontBuffer + done,
            leftRearBuffer + done, rightRearBuffer + done, (INT16 *)dest, flipStereo);
      retro_spsc_write_end(&audioQueue, count * BYTES_PER_SAMPLE);
      done += count;
   }

   /* Three packets are enough: one for the frame at hand, one for the next, and
    * one in case the sound board's thread is late. More would only add latency. */
   queued = audioQueue.capacity - room + numSamples * BYTES_PER_SAMPLE;
   return queued >= 3 * (size_t)samples_per_frame_host * BYTES_PER_SAMPLE;
}

void CloseAudio(void)
{
   if (audioQueueReady)
      retro_spsc_free(&audioQueue);
   audioQueueReady = false;

   if (shortWrites > 0)
      InfoLog("[Supermodel] Audio frontend reported %u partial batch submission(s); unaccepted frames were kept for the next one.",
            shortWrites);
}
