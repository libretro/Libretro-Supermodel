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
 * MpegAudio.c
 *
 * MPEG music playback and custom tracks.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

#include "MpegAudio.h"

#define MPEG_HEADER_SIZE 4

/* A file with custom music. Tracks of the same file share it. */
struct custom_file
{
   char *path;
   uint8_t *data;
   size_t size;
};

struct custom_track
{
   size_t file;                 /* index in custom_files */
   size_t file_start_offset;
   uint32_t rom_offset;         /* of the stream it replaces */
};

static struct custom_file *custom_files;
static struct custom_track *custom_tracks;
static size_t custom_file_count;
static size_t custom_track_count;


/***************************************************************************************************
 Custom MPEG Tracks
***************************************************************************************************/

void mpeg_audio_clear_custom_tracks(void)
{
   size_t i;

   for (i = 0; i < custom_file_count; i++)
   {
      free(custom_files[i].path);
      free(custom_files[i].data);
   }
   free(custom_files);
   free(custom_tracks);
   custom_files       = NULL;
   custom_tracks      = NULL;
   custom_file_count  = 0;
   custom_track_count = 0;
}

static const struct custom_track *find_custom_track(uint32_t rom_offset)
{
   size_t i;

   for (i = 0; i < custom_track_count; i++)
      if (custom_tracks[i].rom_offset == rom_offset)
         return &custom_tracks[i];
   return NULL;
}

enum mpeg_audio_custom_track mpeg_audio_add_custom_track(uint32_t rom_offset,
      const char *path, size_t file_start_offset)
{
   struct custom_track *tracks;
   size_t file;

   if (find_custom_track(rom_offset))
      return MPEG_AUDIO_TRACK_DUPLICATE;

   for (file = 0; file < custom_file_count; file++)
      if (!strcmp(custom_files[file].path, path))
         break;

   if (file == custom_file_count)
   {
      struct custom_file *files = (struct custom_file *)realloc(custom_files,
            (custom_file_count + 1) * sizeof(*files));
      size_t path_size          = strlen(path) + 1;
      void *data                = NULL;
      int64_t size              = 0;

      if (!files)
         return MPEG_AUDIO_TRACK_UNREADABLE;
      custom_files     = files;
      files[file].path = (char *)malloc(path_size);
      if (!files[file].path || !filestream_read_file(path, &data, &size))
      {
         free(files[file].path);
         return MPEG_AUDIO_TRACK_UNREADABLE;
      }
      memcpy(files[file].path, path, path_size);
      files[file].data = (uint8_t *)data;
      files[file].size = (size_t)size;
      custom_file_count++;
   }

   tracks = (struct custom_track *)realloc(custom_tracks,
         (custom_track_count + 1) * sizeof(*tracks));
   if (!tracks)
      return MPEG_AUDIO_TRACK_UNREADABLE;
   custom_tracks                                = tracks;
   tracks[custom_track_count].file              = file;
   tracks[custom_track_count].file_start_offset = file_start_offset;
   tracks[custom_track_count].rom_offset        = rom_offset;
   custom_track_count++;
   return MPEG_AUDIO_TRACK_ADDED;
}


/***************************************************************************************************
 MPEG Music Playback
***************************************************************************************************/

void mpeg_audio_set_memory(mpeg_audio_t *dec, const uint8_t *data, int offset, int length, bool loop)
{
   const struct custom_track *track = find_custom_track((uint32_t)offset);

   rmp3dec_init(&dec->mp3d);

   if (!track)
   {
      dec->buffer = data + offset;
      dec->size   = length;
      dec->custom = NULL;
   }
   else
   {
      const struct custom_file *file = &custom_files[track->file];
      size_t offset_in_file          = track->file_start_offset;

      /* Out of bounds: go to the start of the file */
      if (offset_in_file >= file->size)
         offset_in_file = 0;

      dec->buffer = file->data + offset_in_file;
      dec->size   = (int)(file->size - offset_in_file);
      dec->custom = file->data;
   }

   dec->pos         = 0;
   dec->num_samples = 0;
   dec->pcm_pos     = 0;
   dec->loop        = loop;
   dec->stopped     = false;
}

void mpeg_audio_update_memory(mpeg_audio_t *dec, const uint8_t *data, int offset, int length, bool loop)
{
   const struct custom_track *track = find_custom_track((uint32_t)offset);

   if (!track)
   {
      /* The position stays relative to the new start */
      dec->pos    = dec->pos - (int)(data + offset - dec->buffer);
      dec->buffer = data + offset;
      dec->size   = length;
   }
   else
   {
      /*
       * This usually sets a loop point. The custom track of this ROM offset
       * has to be in the file that is playing; nothing happens otherwise. The
       * stream always goes on to the end of the file: the ends of ROM streams
       * mean nothing in it.
       */
      const struct custom_file *file = &custom_files[track->file];

      if (file->data == dec->custom)
      {
         size_t offset_in_file = track->file_start_offset;

         if (offset_in_file >= file->size)
            offset_in_file = 0;

         dec->pos    = dec->pos - (int)(file->data + offset_in_file - dec->buffer);
         dec->buffer = file->data + offset_in_file;
         dec->size   = (int)(file->size - offset_in_file);
      }
   }

   dec->loop = loop;
}

static int16_t to_int16(float sample)
{
   float scaled = sample * 32768.0f;

   scaled = (scaled < 32767.0f) ? scaled : 32767.0f;
   scaled = (-32768.0f < scaled) ? scaled : -32768.0f;
   return (int16_t)lrintf(scaled);
}

/* Gives what is left of the decoded frame */
static int flush_buffer(mpeg_audio_t *dec, int16_t **left, int16_t **right, int count)
{
   int channels = dec->info.channels;
   int16_t *l   = *left;
   int16_t *r   = *right;
   int i        = dec->pcm_pos;

   for (; i < (dec->num_samples * channels) && count; i += channels)
   {
      *l++ = to_int16(dec->pcm[i]);
      *r++ = to_int16(dec->pcm[i + channels - 1]);
      count--;
   }

   dec->pcm_pos = i;
   *left        = l;
   *right       = r;
   return count;
}

/* Whether the stream goes on with a frame like the last one */
static bool in_sync(const mpeg_audio_t *dec)
{
   const uint8_t *last = dec->mp3d.header;
   const uint8_t *next = dec->buffer + dec->pos;

   if (dec->size - dec->pos < MPEG_HEADER_SIZE)
      return false;

   /* Same version, layer and sample rate. The bit rate may only not change from or to a free one */
   return last[0] == 0xff && next[0] == 0xff && ((last[1] ^ next[1]) & 0xfe) == 0 && ((last[2] ^ next[2]) & 0x0c) == 0
      && ((last[2] & 0xf0) == 0) == ((next[2] & 0xf0) == 0) && (next[2] & 0xf0) != 0xf0;
}

void mpeg_audio_decode(mpeg_audio_t *dec, int16_t *left, int16_t *right, int count)
{
   bool restarted = false;

   if (dec->stopped || !dec->buffer)
   {
      memset(left, 0, (size_t)count * sizeof(*left));
      memset(right, 0, (size_t)count * sizeof(*right));
      return;
   }

   count = flush_buffer(dec, &left, &right, count);

   while (count)
   {
      /* Loops that start on a frame play on without a gap, anywhere else the decoder has to start afresh */
      if (!in_sync(dec))
         rmp3dec_init(&dec->mp3d);

      dec->num_samples = rmp3dec_decode_f32(&dec->mp3d, dec->buffer + dec->pos,
            dec->size - dec->pos, dec->pcm, &dec->info);
      dec->pos        += dec->info.frame_bytes;
      dec->pcm_pos     = 0;

      count = flush_buffer(dec, &left, &right, count);

      /* No progress means that there is no whole frame left */
      if (dec->pos >= dec->size - MPEG_HEADER_SIZE || dec->info.frame_bytes == 0)
      {
         /* A loop has to give something each time around */
         if (dec->loop && !(restarted && dec->num_samples == 0))
         {
            dec->pos  = 0;
            restarted = true;
         }
         else
         {
            memset(left, 0, (size_t)count * sizeof(*left));
            memset(right, 0, (size_t)count * sizeof(*right));
            count = 0;
         }
      }
   }
}
