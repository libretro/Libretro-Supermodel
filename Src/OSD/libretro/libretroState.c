/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * libretroState.c
 *
 * Save states. The frontend's is a standalone one with a checksum behind it.
 */

#include <stdlib.h>
#include <string.h>

#include <encodings/crc32.h>
#include <streams/file_stream.h>

#include "BlockFile.h"
#include "Network/net_board.h"
#include "OSD/Logger.h"
#include "Version.h"

#include "libretro_cbs.h"
#include "libretroSession.h"
#include "libretroState.h"

#define STATE_VERSION     6      /* the standalone emulator's */
#define STATE_BLOCK       "Supermodel Save State"
#define INTEGRITY_VERSION 1
#define UNCHECKED_VERSION 2
#define UNCHECKED_VALUE   0x4B455054   /* instead of the checksum */
#define SESSION_BLOCK     "Libretro Session"
#define INTEGRITY_BLOCK   "Libretro Save State Integrity"

/* What there is around the state of the machine */
enum state_layout
{
   LAYOUT_BARE = 0,        /* nothing: of the first builds of this core */
   LAYOUT_STANDALONE,      /* the version and the game */
   LAYOUT_LIBRETRO,        /* and the checksum of all that comes before it, at the end */
   LAYOUT_NONE
};

/* What the core has besides the machine and the inputs that the next frame depends on */
static void transfer_session(blockfile_t *file)
{
   blockfile_transfer(file, &session.audio_remainder, sizeof(session.audio_remainder));
   blockfile_transfer(file, &session.skip_counter, sizeof(session.skip_counter));
}

static void write_state(machine_t *machine, blockfile_t *file, enum state_layout layout)
{
   if (layout >= LAYOUT_STANDALONE)
   {
      const int32_t version = STATE_VERSION;

      blockfile_new_block(file, STATE_BLOCK, "Supermodel Version " SUPERMODEL_VERSION);
      blockfile_write(file, &version, sizeof(version));
      blockfile_write_string(file, machine->game->name);
   }
   machine_save_state(machine, file);
   if (layout == LAYOUT_LIBRETRO)
   {
      const uint32_t version  = INTEGRITY_VERSION;
      const uint32_t checksum = 0;

      blockfile_new_block(file, SESSION_BLOCK, "Src/OSD/libretro/libretroSession.c");
      transfer_session(file);
      inputs_save_state(session.inputs, file);

      blockfile_new_block(file, INTEGRITY_BLOCK, "Libretro state truncation and corruption detection");
      blockfile_write(file, &version, sizeof(version));
      blockfile_write(file, &checksum, sizeof(checksum));
   }
}

static uint32_t state_checksum(const void *data, size_t size)
{
   return encoding_crc32(0, (const uint8_t *)data, size);
}

size_t state_size(machine_t *machine)
{
   blockfile_t file;

   machine_wait(machine);
   blockfile_measure(&file);
   write_state(machine, &file, LAYOUT_LIBRETRO);
   return file.error ? 0 : file.offset;
}

bool state_save(machine_t *machine, void *data, size_t size, bool checked)
{
   blockfile_t file;
   uint32_t checksum = UNCHECKED_VALUE;
   uint32_t version  = UNCHECKED_VERSION;
   size_t end;

   machine_wait(machine);
   blockfile_open_write(&file, data, size);
   write_state(machine, &file, LAYOUT_LIBRETRO);
   if (!blockfile_finish(&file))
   {
      ErrorLog("[Supermodel] Failed to serialize complete Save State");
      return false;
   }
   end      = file.offset - sizeof(checksum);
   if (checked)
      checksum = state_checksum(data, end);
   else
      memcpy((uint8_t *)data + end - sizeof(version), &version, sizeof(version));
   memcpy((uint8_t *)data + end, &checksum, sizeof(checksum));
   return true;
}

static enum state_layout find_layout(machine_t *machine, const blockfile_t *file)
{
   /* States from before these were added are complete without them */
   static const char *const optional[] =
   {
      "WheelBoardServo", NET_BOARD_STATE_BLOCK, "Sound Board UART", "SCSP 1", "SCSP 2", "Sound Link",
      "Model 3 Outputs", PPC_INTERRUPT_BLOCK, "53C810 SCRIPTS", TILEGEN_FRAME_BLOCK, "Real3D Frame",
      "Sega 315-5881 Stream", "DriveBoard Z80", "DriveBoard.3", SESSION_BLOCK, INPUTS_STATE_BLOCK,
      INPUTS_WHEEL2_BLOCK, INPUTS_LEVER2_BLOCK, INPUTS_PLAYERS_BLOCK, "Model 2 Drive", "Model 2 Drive Z80", NAMCO21_PARTS_BLOCK,
      NAMCO23_FRAMES_BLOCK, NULL
   };
   /* No longer written, or not with these settings or ROMs */
   static const char *const former[]   = { "SCSP x 2", TILEGEN_FRAME_BLOCK, "DSB Music", "Model 2 Drive", "Model 2 Drive Z80", NULL };
   /* These had only a flag while the board was off, and one size for each word size */
   static const char *const resized[]  = { "DriveBoard.2", "DSB Music 2", NULL };
   int layout;

   for (layout = LAYOUT_LIBRETRO; layout >= LAYOUT_BARE; layout--)
   {
      blockfile_t expected;

      blockfile_measure(&expected);
      write_state(machine, &expected, (enum state_layout)layout);
      if (blockfile_finish(&expected) && blockfile_matches(file, &expected, optional, former, resized))
         return (enum state_layout)layout;
   }
   return LAYOUT_NONE;
}

static bool check_game(machine_t *machine, blockfile_t *file)
{
   const size_t length = strlen(machine->game->name) + 1;
   char name[sizeof(machine->game->name)];
   int32_t version = -1;

   if (  !blockfile_find_block(file, STATE_BLOCK)
      || !blockfile_read(file, &version, sizeof(version)) || version != STATE_VERSION
      || !blockfile_read(file, name, length) || memcmp(name, machine->game->name, length))
   {
      ErrorLog("[Supermodel] Save State version or ROM set does not match the running content");
      return false;
   }
   return true;
}

static bool check_integrity(blockfile_t *file)
{
   uint32_t version  = 0;
   uint32_t checksum = 0;
   size_t end;

   if (  !blockfile_find_block(file, INTEGRITY_BLOCK)
      || !blockfile_read(file, &version, sizeof(version))
      || (version != INTEGRITY_VERSION && version != UNCHECKED_VERSION))
      return false;
   end = file->offset;
   if (!blockfile_read(file, &checksum, sizeof(checksum)))
      return false;
   if (version == UNCHECKED_VERSION)
      return checksum == UNCHECKED_VALUE;
   if (checksum != state_checksum(file->data, end))
   {
      ErrorLog("[Supermodel] Save State checksum mismatch; state is truncated or corrupt");
      return false;
   }
   return true;
}

bool state_load(machine_t *machine, const void *data, size_t size)
{
   blockfile_t file;

   machine_wait(machine);
   blockfile_open_read(&file, data, size);
   switch (find_layout(machine, &file))
   {
      case LAYOUT_LIBRETRO:
         if (!check_game(machine, &file) || !check_integrity(&file))
            return false;
         break;
      case LAYOUT_STANDALONE:
         if (!check_game(machine, &file))
            return false;
         InfoLog("[Supermodel] Loading standalone-compatible Save State without Libretro checksum");
         break;
      case LAYOUT_BARE:
         log_cb(RETRO_LOG_WARN,
               "[Supermodel] Loading legacy Libretro Save State without version or ROM-set metadata\n");
         break;
      default:
         ErrorLog("[Supermodel] Save State has an invalid or incompatible block layout");
         return false;
   }
   machine_load_state(machine, &file);
   if (blockfile_find_block(&file, SESSION_BLOCK))
   {
      transfer_session(&file);
      session.audio_remainder %= (uint64_t)session.frame_rate * session.audio_rate_part;
   }
   inputs_load_state(session.inputs, &file);
   if (file.error)
   {
      ErrorLog("[Supermodel] Save State data ended unexpectedly while loading");
      return false;
   }
   return true;
}

void state_save_file(machine_t *machine, const char *path)
{
   blockfile_t file;
   size_t size;
   void *data;
   bool ok = false;

   machine_wait(machine);
   blockfile_measure(&file);
   write_state(machine, &file, LAYOUT_STANDALONE);
   size = file.offset;
   if ((data = malloc(size)))
   {
      blockfile_open_write(&file, data, size);
      write_state(machine, &file, LAYOUT_STANDALONE);
      ok = blockfile_finish(&file) && filestream_write_file(path, data, (int64_t)size);
      free(data);
   }
   if (ok)
      InfoLog("Saved state to '%s'.", path);
   else
      ErrorLog("Unable to save state to '%s'.", path);
}

void state_load_file(machine_t *machine, const char *path)
{
   int64_t size = 0;
   void *data   = NULL;

   if (!filestream_read_file(path, &data, &size) || size <= 0)
   {
      ErrorLog("Unable to load state from '%s'.", path);
      free(data);
      return;
   }
   if (state_load(machine, data, (size_t)size))
      InfoLog("Loaded state from '%s'.", path);
   else
      ErrorLog("'%s' is not a save state that can be loaded.", path);
   free(data);
}
