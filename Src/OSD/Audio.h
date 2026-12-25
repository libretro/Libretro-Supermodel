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
 * Audio.h
 *
 * Audio output: what the sound board produces, on its way to the frontend.
 */

#ifndef INCLUDED_AUDIO_H
#define INCLUDED_AUDIO_H

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*AudioCallbackFPtr)(void *data);

/* @callback is called whenever audio has been played, by the thread that plays it */
void SetAudioCallback(AudioCallbackFPtr callback, void *data);

/*
 * The balances go from -100 to 100; @sound_freq is the number of video frames
 * per second. @flip_stereo: the game has its left and right channels swapped.
 * Fails if there is no memory.
 */
bool OpenAudio(float balance_left_right, float balance_front_rear, float sound_freq, bool flip_stereo);
void CloseAudio(void);

/* Empties the output, for a machine that starts afresh. The sound board must not be running. */
void ResetLibretroAudio(void);

/*
 * Mixes a chunk of the four channels down to stereo and queues it for the
 * frontend. Returns whether the queue holds all that it should.
 */
bool OutputAudio(unsigned numSamples, const float* leftFrontBuffer, const float* rightFrontBuffer, const float* leftRearBuffer, const float* rightRearBuffer, bool flipStereo);

/* Gives the frontend @frames stereo frames */
void PlayCallback(unsigned frames);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_AUDIO_H */
