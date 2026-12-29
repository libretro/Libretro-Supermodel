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
 * Audio output: the stereo frames of a video frame, which the sound board
 * writes and the frontend then takes from where they are.
 */

#ifndef INCLUDED_AUDIO_H
#define INCLUDED_AUDIO_H

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A C352 makes 1424.5 in a frame */
#define AUDIO_MAX_FRAMES 2048

/* All of the audio is in integers, so that it is the same on all machines. What is still to be
 * mixed has 12 bits below a step of the 16 bits of the output, and this is the loudest. */
#define AUDIO_ONE (1 << 27)

/* A factor for it, of @number / @of, and a sum of products with those, rounded */
#define AUDIO_FACTOR(number, of) ((((INT64)(number) << 24) + (of) / 2) / (of))
#define AUDIO_PRODUCT(sum)       (((sum) + (1 << 23)) >> 24)

/* Such a sum as a sample of the output: the last step of a mixer, and the only one that rounds
 * to 16 bits */
#define AUDIO_STEPS(sum)         (((sum) + ((INT64)1 << 35)) >> 36)
#define AUDIO_OUTPUT(sum)        ((INT16)(AUDIO_STEPS(sum) > 32767 ? 32767 : (AUDIO_STEPS(sum) < -32768 ? -32768 : AUDIO_STEPS(sum))))

extern INT16 audio_frames[2 * AUDIO_MAX_FRAMES];

/* Gives the frontend the first @frames of audio_frames */
void PlayAudio(unsigned frames);

/* Reports what the frontend did not take, if anything */
void CloseAudio(void);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_AUDIO_H */
