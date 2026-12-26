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
 * BlockFile.c
 *
 * Save states and NVRAM as named blocks in memory.
 */

#include <string.h>

#include "BlockFile.h"

typedef struct block_info
{
   const char *name;
   size_t data;
   size_t end;
} block_info_t;

static void blockfile_open(blockfile_t *file, void *data, size_t size, enum blockfile_mode mode)
{
   file->data        = (uint8_t *)data;
   file->offset      = 0;
   file->capacity    = size;
   file->header      = 0;
   file->data_start  = 0;
   file->block_end   = size;
   file->block_count = 0;
   file->mode        = mode;
   file->error       = !data && size;
}

void blockfile_measure(blockfile_t *file)
{
   blockfile_open(file, NULL, 0, BLOCKFILE_MEASURE);
}

void blockfile_open_write(blockfile_t *file, void *data, size_t size)
{
   blockfile_open(file, data, size, BLOCKFILE_WRITE);
}

void blockfile_open_read(blockfile_t *file, const void *data, size_t size)
{
   blockfile_open(file, (void *)data, size, BLOCKFILE_READ);
}

/* Takes the header at @start apart. False if it is not a sound one. */
static bool blockfile_parse(const blockfile_t *file, size_t start, block_info_t *info)
{
   uint32_t head[3];            /* sizes of the block, its name and its comment */
   const char *name;

   if (!file->data || start > file->capacity || file->capacity - start < sizeof(head))
      return false;
   memcpy(head, file->data + start, sizeof(head));
   if (     head[0] < sizeof(head) || head[0] > file->capacity - start
         || !head[1] || head[1] > BLOCKFILE_MAX_STRING
         || !head[2] || head[2] > BLOCKFILE_MAX_STRING
         || head[1] + head[2] > head[0] - sizeof(head))
      return false;
   name = (const char *)file->data + start + sizeof(head);
   if (name[head[1] - 1] || name[head[1] + head[2] - 1])
      return false;
   info->name = name;
   info->data = start + sizeof(head) + head[1] + head[2];
   info->end  = start + head[0];
   return true;
}

/* Completes the block that was being written */
static void blockfile_close_block(blockfile_t *file)
{
   if (file->mode == BLOCKFILE_MEASURE)
   {
      if (file->block_count)
         file->blocks[file->block_count - 1].size = file->offset - file->data_start;
   }
   else if (file->offset)
   {
      size_t size = file->offset - file->header;
      uint32_t stored = (uint32_t)size;

      if (stored != size || file->capacity - file->header < sizeof(stored))
         file->error = true;
      else
         memcpy(file->data + file->header, &stored, sizeof(stored));
   }
}

bool blockfile_finish(blockfile_t *file)
{
   if (file->mode == BLOCKFILE_READ)
      file->error = true;
   if (!file->error)
      blockfile_close_block(file);
   return !file->error;
}

static bool is_listed(const char *const *list, const char *name)
{
   for (; list && *list; list++)
      if (!strcmp(*list, name))
         return true;
   return false;
}

bool blockfile_matches(const blockfile_t *file, const blockfile_t *expected,
      const char *const *optional, const char *const *former, const char *const *resized)
{
   block_info_t info;
   size_t start = 0;
   unsigned i;

   for (i = 0; i < expected->block_count; i++)
   {
      const blockfile_block_t *block = &expected->blocks[i];

      while (blockfile_parse(file, start, &info) && strcmp(info.name, block->name)
            && is_listed(former, info.name))
         start = info.end;
      if (blockfile_parse(file, start, &info) && !strcmp(info.name, block->name))
      {
         if (info.end - info.data != block->size && !is_listed(resized, block->name))
            return false;
         start = info.end;
         continue;
      }
      if (!is_listed(optional, block->name) && !is_listed(resized, block->name))
         return false;
   }
   return start == file->capacity;
}

void blockfile_write(blockfile_t *file, const void *data, size_t size)
{
   if (file->mode == BLOCKFILE_MEASURE)
   {
      file->offset += size;
      return;
   }
   if (file->error || file->mode != BLOCKFILE_WRITE || size > file->capacity - file->offset)
   {
      file->error = true;
      return;
   }
   memcpy(file->data + file->offset, data, size);
   file->offset += size;
}

void blockfile_write_string(blockfile_t *file, const char *string)
{
   blockfile_write(file, string, strlen(string) + 1);
}

void blockfile_new_block(blockfile_t *file, const char *name, const char *comment)
{
   uint32_t head[3];
   size_t name_size    = strlen(name) + 1;
   size_t comment_size = strlen(comment) + 1;

   if (file->error || file->mode == BLOCKFILE_READ || name_size < 2
         || name_size > BLOCKFILE_MAX_STRING || comment_size > BLOCKFILE_MAX_STRING
         || (file->mode == BLOCKFILE_MEASURE && file->block_count == BLOCKFILE_MAX_BLOCKS))
   {
      file->error = true;
      return;
   }
   blockfile_close_block(file);
   file->header = file->offset;
   head[0]      = 0;
   head[1]      = (uint32_t)name_size;
   head[2]      = (uint32_t)comment_size;
   blockfile_write(file, head, sizeof(head));
   blockfile_write(file, name, name_size);
   blockfile_write(file, comment, comment_size);
   file->data_start = file->offset;
   if (file->mode == BLOCKFILE_MEASURE)
   {
      file->blocks[file->block_count].name = name;
      file->blocks[file->block_count].size = 0;
      file->block_count++;
   }
}

bool blockfile_find_block(blockfile_t *file, const char *name)
{
   block_info_t info;
   size_t start = 0;

   if (file->error)
      return false;
   while (start < file->capacity && blockfile_parse(file, start, &info))
   {
      if (!strcmp(info.name, name))
      {
         file->offset    = info.data;
         file->block_end = info.end;
         return true;
      }
      start = info.end;
   }
   return false;
}

const uint8_t *blockfile_borrow(blockfile_t *file, size_t size)
{
   const uint8_t *data;

   if (     file->error || file->mode == BLOCKFILE_MEASURE
         || file->offset > file->block_end || size > file->block_end - file->offset)
   {
      file->error = true;
      return NULL;
   }
   data          = file->data + file->offset;
   file->offset += size;
   return data;
}

bool blockfile_read(blockfile_t *file, void *data, size_t size)
{
   const uint8_t *from = blockfile_borrow(file, size);

   if (!from)
      return false;
   memcpy(data, from, size);
   return true;
}

bool blockfile_read_bool(blockfile_t *file, bool *value)
{
   uint8_t byte;

   if (!blockfile_read(file, &byte, sizeof(byte)))
      return false;
   *value = byte != 0;
   return true;
}

void blockfile_transfer(blockfile_t *file, void *data, size_t size)
{
   if (file->mode == BLOCKFILE_READ)
      blockfile_read(file, data, size);
   else
      blockfile_write(file, data, size);
}

void blockfile_transfer_bool(blockfile_t *file, bool *value)
{
   uint8_t byte = *value;

   blockfile_transfer(file, &byte, sizeof(byte));
   *value = byte != 0;
}
