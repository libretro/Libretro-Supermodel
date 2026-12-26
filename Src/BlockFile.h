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
 * BlockFile.h
 *
 * Save states and NVRAM: a run of named blocks in memory. What a state holds
 * is written by one function per device, which also serves to measure it.
 *
 * A block is
 *    uint32   its size, all of this included
 *    uint32   size of the name, terminating 0 included
 *    uint32   size of the comment, terminating 0 included
 *    char[]   name
 *    char[]   comment
 *    uint8[]  data
 */

#ifndef INCLUDED_BLOCKFILE_H
#define INCLUDED_BLOCKFILE_H

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOCKFILE_MAX_BLOCKS 48
#define BLOCKFILE_MAX_STRING 1025

enum blockfile_mode
{
   BLOCKFILE_MEASURE = 0,       /* writes only count */
   BLOCKFILE_WRITE,             /* and existing blocks can be read and overwritten */
   BLOCKFILE_READ
};

typedef struct blockfile_block
{
   const char *name;            /* the string blockfile_new_block was given */
   size_t size;                 /* of the data */
} blockfile_block_t;

typedef struct blockfile
{
   uint8_t *data;
   size_t offset;               /* the next byte to be read or written */
   size_t capacity;
   size_t header;               /* start of the block being written */
   size_t data_start;           /* and of its data */
   size_t block_end;            /* end of the block being read */
   blockfile_block_t blocks[BLOCKFILE_MAX_BLOCKS];
   unsigned block_count;        /* blocks started, when measuring */
   enum blockfile_mode mode;
   bool error;                  /* something did not fit or was not there */
} blockfile_t;

void blockfile_measure(blockfile_t *file);
void blockfile_open_write(blockfile_t *file, void *data, size_t size);
void blockfile_open_read(blockfile_t *file, const void *data, size_t size);

/* Fills in the size of the last block. False if there was an error. */
bool blockfile_finish(blockfile_t *file);

/* Whether the file consists of exactly the blocks measured in @expected. The lists
 * end with NULL, or are NULL: the blocks named in @optional may be missing, those in
 * @former may be there although they are not expected, and those in @resized may be
 * missing or have another size, which is then the reader's to look at. */
bool blockfile_matches(const blockfile_t *file, const blockfile_t *expected,
      const char *const *optional, const char *const *former, const char *const *resized);

void blockfile_new_block(blockfile_t *file, const char *name, const char *comment);
void blockfile_write(blockfile_t *file, const void *data, size_t size);
void blockfile_write_string(blockfile_t *file, const char *string);

/* Goes to the data of a block */
bool blockfile_find_block(blockfile_t *file, const char *name);
/* Reads within the block. True if all of it was there; @data is left alone
 * otherwise. */
bool blockfile_read(blockfile_t *file, void *data, size_t size);
/* Reads a flag: any byte but 0 is true */
bool blockfile_read_bool(blockfile_t *file, bool *value);
/* The next @size bytes of the block where they are, which are then read. NULL if they
 * are not all there. They have no alignment. */
const uint8_t *blockfile_borrow(blockfile_t *file, size_t size);
/* What is left of the block that is read */
#define blockfile_left(file) ((file)->block_end - (file)->offset)

/* Reads when the file is read, and writes otherwise: for what is the same both ways */
void blockfile_transfer(blockfile_t *file, void *data, size_t size);
void blockfile_transfer_bool(blockfile_t *file, bool *value);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_BLOCKFILE_H */
