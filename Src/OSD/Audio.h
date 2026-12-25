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

#define AUDIO_MAX_FRAMES 1024

extern INT16 audio_frames[2 * AUDIO_MAX_FRAMES];

/* Gives the frontend the first @frames of audio_frames */
void PlayAudio(unsigned frames);

/* Reports what the frontend did not take, if anything */
void CloseAudio(void);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_AUDIO_H */
