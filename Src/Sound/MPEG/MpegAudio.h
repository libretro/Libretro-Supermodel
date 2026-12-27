/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2024 The Supermodel Team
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
 * MpegAudio.h
 *
 * The music of the Digital Sound Board: an MPEG audio stream in its ROM, or
 * the custom track that replaces it, decoded a frame of samples at a time.
 */

#ifndef INCLUDED_MPEGAUDIO_H
#define INCLUDED_MPEGAUDIO_H

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>
#include <formats/rmp3.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mpeg_audio
{
   const uint8_t *buffer;       /* the stream, NULL before the first one */
   const uint8_t *custom;       /* the custom track's file, NULL when playing from the ROM */
   rmp3dec mp3d;
   rmp3dec_frame_info info;     /* of the frame in pcm */
   int32_t pcm[RMP3_MAX_SAMPLES_PER_FRAME];   /* 16 bits, and 12 below */
   int size;
   int pos;                     /* in the stream, of the next frame */
   int num_samples;             /* in pcm, per channel */
   int pcm_pos;                 /* of the next sample to play, counted by the caller */
   bool loop;
   bool stopped;
} mpeg_audio_t;

enum mpeg_audio_custom_track
{
   MPEG_AUDIO_TRACK_ADDED = 0,
   MPEG_AUDIO_TRACK_DUPLICATE,  /* the ROM offset has a track already */
   MPEG_AUDIO_TRACK_UNREADABLE
};

/* Custom tracks play in place of the streams that start at their ROM offset.
 * They are shared by all decoders and loaded before the machine runs. */
void mpeg_audio_clear_custom_tracks(void);
enum mpeg_audio_custom_track mpeg_audio_add_custom_track(uint32_t rom_offset,
      const char *path, size_t file_start_offset);

/* Starts a stream of @length bytes at @offset of the ROM @data */
void mpeg_audio_set_memory(mpeg_audio_t *dec, const uint8_t *data, int offset, int length, bool loop);
/* Moves the start and the end of the stream that is playing, which goes on
 * from where it is */
void mpeg_audio_update_memory(mpeg_audio_t *dec, const uint8_t *data, int offset, int length, bool loop);
/* Goes on at @pos of the stream, which plays from the ROM @data of @rom_size bytes or from a
 * custom track. It ends if that is outside of what it plays from. */
void mpeg_audio_set_position(mpeg_audio_t *dec, const uint8_t *data, int rom_size, int pos);
/*
 * Decodes the next frame into pcm, for the caller to take and to count in
 * pcm_pos. False if the stream is stopped or has ended: there is nothing in
 * pcm then.
 */
bool mpeg_audio_next_frame(mpeg_audio_t *dec);

#ifdef __cplusplus
}
#endif

#endif
