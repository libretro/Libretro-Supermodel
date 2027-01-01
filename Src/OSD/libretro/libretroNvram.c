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
 * libretroNvram.c
 *
 * The NVRAM. The frontend's file is that of the standalone emulator.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <compat/msvc.h>
#include <compat/strl.h>
#include <encodings/crc32.h>
#include <file/file_path.h>
#include <retro_miscellaneous.h>
#include <streams/file_stream.h>

#include "BlockFile.h"
#include "OSD/Logger.h"
#include "Version.h"

#include "libretro_cbs.h"
#include "libretroInput.h"
#include "libretroNvram.h"
#include "libretroOptions.h"
#include "nvram_model2.h"
#include "nvram_namco22.h"
#include "nvram_settings.h"

#define NVRAM_FILE_VERSION 0
#define NVRAM_FILE_BLOCK   "Supermodel NVRAM State"

static uint8_t   nvram_file[NVRAM_FILE_SIZE];
static machine_t *machine;       /* NULL before the first frame */
static bool      saved;          /* it has its NVRAM, and the file is what is in it */
static uint32_t  selected;       /* a checksum of the settings that were written last */

/* Of a game of the Model 2 or a Namco board */
static struct
{
   const char *role;             /* that was written last */
   unsigned cabinets;
   bool due;                     /* the game has not set up its NVRAM yet */
   unsigned settled;             /* it has, and that was seen so often */
   bool restarted;               /* for it to end that */
} link_settings;

bool g_star_wars_invert_x = false;

void nvram_reset(void)
{
   memset(nvram_file, 0, sizeof(nvram_file));
   memset(&link_settings, 0, sizeof(link_settings));
   machine              = NULL;
   saved                = false;
   g_star_wars_invert_x = false;
}

static void nvram_write(void)
{
   const int32_t version = NVRAM_FILE_VERSION;
   blockfile_t file;

   machine_wait(machine);
   blockfile_open_write(&file, nvram_file, sizeof(nvram_file));
   blockfile_new_block(&file, NVRAM_FILE_BLOCK, "Supermodel Version " SUPERMODEL_VERSION);
   blockfile_write(&file, &version, sizeof(version));
   blockfile_write_string(&file, machine->game->name);
   machine_save_nvram(machine, &file);
   blockfile_finish(&file);
   memset(nvram_file + file.offset, 0, sizeof(nvram_file) - file.offset);
}

void *nvram_memory(void)
{
   if (saved)
      nvram_write();
   return nvram_file;
}

void nvram_stop(void)
{
   nvram_memory();
   machine              = NULL;
   saved                = false;
   g_star_wars_invert_x = false;
}

/* Gives the machine what is in the file. Older builds of this core had one that
 * started with the EEPROM. */
static bool nvram_read(const char *source, bool allow_old)
{
   int32_t version = -1;
   blockfile_t file;

   blockfile_open_read(&file, nvram_file, sizeof(nvram_file));
   if (blockfile_find_block(&file, NVRAM_FILE_BLOCK))
   {
      if (!blockfile_read(&file, &version, sizeof(version)) || version != NVRAM_FILE_VERSION)
      {
         ErrorLog("[Supermodel] Incompatible NVRAM format in %s", source);
         return false;
      }
      InfoLog("[Supermodel] Standalone-compatible NVRAM container found in %s", source);
   }
   else if (allow_old && blockfile_find_block(&file, "93C46"))
      InfoLog("[Supermodel] Legacy Libretro NVRAM container found in %s", source);
   else
   {
      ErrorLog("[Supermodel] Invalid NVRAM container in %s", source);
      return false;
   }
   machine_wait(machine);
   machine_load_nvram(machine, &file);
   return true;
}

/* A .nv file into nvram_file. False if there is none, or none that can be read. */
static bool nvram_find_native(const char *save_directory, bool read)
{
   /* The second is where earlier builds looked for it */
   static const char *const directories[] = { "", "supermodel/Saves" };
   char name[sizeof(machine->game->name) + 4];
   char directory[PATH_MAX_LENGTH];
   char path[PATH_MAX_LENGTH];
   RFILE *file = NULL;
   int64_t size;
   unsigned i;

   strlcpy(name, machine->game->name, sizeof(name));
   strlcat(name, ".nv", sizeof(name));
   for (i = 0; i < ARRAY_SIZE(directories) && !file; i++)
   {
      if (*directories[i])
         fill_pathname_join(directory, save_directory, directories[i], sizeof(directory));
      else
         strlcpy(directory, save_directory, sizeof(directory));
      fill_pathname_join(path, directory, name, sizeof(path));
      file = filestream_open(path, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
   }
   if (!file)
      return false;
   if (!read)
   {
      filestream_close(file);
      log_cb(RETRO_LOG_WARN,
            "[Supermodel] Both .srm save RAM and native .nv found; using .srm and ignoring %s\n", path);
      return true;
   }

   InfoLog("[Supermodel] No frontend .srm data; importing native NVRAM from %s", path);
   size = filestream_get_size(file);
   if (size <= 0 || size > (int64_t)sizeof(nvram_file))
      ErrorLog("[Supermodel] Native NVRAM has invalid size (%ld bytes): %s", (long)size, path);
   else if (filestream_read(file, nvram_file, size) != size)
      ErrorLog("[Supermodel] Unable to read native NVRAM: %s", path);
   else if (nvram_read("native .nv file", false))
   {
      filestream_close(file);
      return true;
   }
   filestream_close(file);
   log_cb(RETRO_LOG_WARN, "[Supermodel] Native .nv is invalid; ignoring it and initializing new .srm save RAM\n");
   return false;
}

/* Settings go straight into the machine's memories */
static enum nvram_result nvram_select(const nvram_selection_t *selection, const char *source)
{
   enum nvram_result result;

   if (!nvram_selection_any(selection) || !machine->model3)
      return NVRAM_UNSUPPORTED;
   machine_wait(machine);
   result = nvram_apply(machine->game, machine->model3->eeprom.regs, machine->model3->backup_ram, selection);
   if (result == NVRAM_INVALID)
      log_cb(RETRO_LOG_WARN, "[Supermodel] %s skipped: unexpected NVRAM layout for %s\n", source, machine->game->name);
   return result;
}

/*
 * A new NVRAM: what the game leaves in its EEPROM after its first start, so that
 * there is something to set up, and then a cabinet on its own. The Star Wars
 * Trilogy is the Upright, and analog controls have their full range.
 */
static void nvram_create(void)
{
   static const char *const analog[] =
   {
      "lamachin", "lostwsga", "oceanhun", "oceanhuna", "swtrilgy", "swtrilgya"
   };
   const game_t *game     = machine->game;
   const uint16_t *eeprom = nvram_factory_eeprom(game->name);
   nvram_selection_t selection;
   enum nvram_result result;
   unsigned i;

   if (!g_options.initial_nvram_setup || !eeprom || !machine->model3)
      return;
   machine_wait(machine);
   memcpy(machine->model3->eeprom.regs, eeprom, sizeof(machine->model3->eeprom.regs));

   memset(&selection, 0, sizeof(selection));
   if (nvram_setting_find(game, NVRAM_COUNTRY))
      selection.values[NVRAM_COUNTRY]   = nvram_setting_default(game, NVRAM_COUNTRY);
   if (nvram_setting_find(game, NVRAM_LINK_MODE))
      selection.values[NVRAM_LINK_MODE] = nvram_setting_default(game, NVRAM_LINK_MODE);
   for (i = 0; i < ARRAY_SIZE(analog); i++)
      selection.calibrate |= !strcmp(game->name, analog[i]);
   if (!strcmp(game->name, "swtrilgy") || !strcmp(game->name, "swtrilgya"))
      selection.values[NVRAM_CABINET]   = "upright";

   result = nvram_select(&selection, "automatic initial NVRAM setup");
   if (result == NVRAM_CHANGED || result == NVRAM_UNCHANGED)
      InfoLog("[Supermodel] Applied automatic initial NVRAM setup for %s", game->name);
}

static uint32_t selection_checksum(const nvram_selection_t *selection)
{
   uint32_t checksum = 0;
   unsigned i;

   for (i = 0; i < NVRAM_SETTINGS; i++)
   {
      const char *value = selection->values[i] ? selection->values[i] : "";
      checksum          = encoding_crc32(checksum, (const uint8_t *)value, strlen(value) + 1);
   }
   return checksum;
}

/* How often a new NVRAM has to be right before it is touched: the game still fills the rest */
#define SETTLED 6

static bool set_up_namco22(bool always)
{
   const game_t *game      = machine->game;
   const char *role        = options_cabinet_role();
   const unsigned cabinets = g_options.network_cabinets;
   const char *family      = namco22_link_family(game->name, game->parent);
   enum nvram_result result;

   /* With any number it can be played alone */
   if (!role || !strcmp(role, NVRAM_ROLE_ALONE))
      return false;
   if (!always && !link_settings.due && link_settings.role && !strcmp(role, link_settings.role))
      return false;
   /* It is right when all of it is there, but the game may still write the rest of the EEPROM */
   if (link_settings.due && !always && ++link_settings.settled < SETTLED)
      return false;
   result                  = nvram_namco22_apply(family, (unsigned)atoi(role), machine->namco22->eeprom);
   link_settings.role      = role;
   link_settings.cabinets  = cabinets;
   link_settings.settled   = 0;
   link_settings.due       = result == NVRAM_INVALID;
   if (result != NVRAM_CHANGED)
      return false;
   InfoLog("[Supermodel] %s is cabinet %s of %u", game->name, role, cabinets);
   return true;
}

/* The Model 1 and the System 32 too */
static bool set_up_model2(bool always)
{
   const game_t *game      = machine->game;
   model1_t *model1        = machine->model1;
   model2_t *m             = machine->model2;
   eeprom_t *s32_eeprom    = machine->system32 ? &machine->system32->boards[0]->eeprom : NULL;
   const char *role        = options_cabinet_role();
   const unsigned cabinets = g_options.network_cabinets;
   const char *family      = model1     ? model1_comm_family(game->name, game->parent)
                           : s32_eeprom ? system32_comm_family(game->name, game->parent)
                           :              model2_comm_family(game->name, game->parent);
   uint8_t *backup_ram     = model1 ? (uint8_t *)model1->backup_ram : m ? (uint8_t *)m->backup_ram : NULL;
   uint16_t eeprom[NVRAM_EEPROM_WORDS];
   enum nvram_result result;
   bool is_new;

   if (!role)
      return false;
   if (!always && !link_settings.due && link_settings.role && !strcmp(role, link_settings.role) && cabinets == link_settings.cabinets)
      return false;
   if (model1)
      model1_get_eeprom(model1, eeprom);
   else if (s32_eeprom)
      memcpy(eeprom, s32_eeprom->regs, sizeof(eeprom));
   else
      model2_get_eeprom(m, eeprom);
   if (link_settings.due && !always)
   {
      if (!nvram_model2_is_set_up(family, eeprom, backup_ram))
         link_settings.settled = 0;
      else
         link_settings.settled++;
      if (link_settings.settled < SETTLED)
         return false;
      if (!nvram_model2_is_finished(family, eeprom))
      {
         const bool restarts     = !link_settings.restarted;
         link_settings.restarted = true;
         return restarts;
      }
   }
   is_new                  = link_settings.due;
   result                  = nvram_model2_apply(family, role, cabinets, eeprom, backup_ram);
   link_settings.role      = role;
   link_settings.cabinets  = cabinets;
   link_settings.settled   = 0;
   /* A new one has nothing that waits for other cabinets */
   link_settings.due       = result == NVRAM_INVALID && strcmp(role, NVRAM_ROLE_ALONE);
   /* One that has just been set up has looked for the others before they had their roles */
   if (result != NVRAM_CHANGED)
      return is_new && result == NVRAM_UNCHANGED;
   if (model1)
      model1_set_eeprom(model1, eeprom);
   else if (s32_eeprom)
   {
      memcpy(s32_eeprom->regs, eeprom, sizeof(eeprom));
      system32_clear_ram(machine->system32);
   }
   else
   {
      model2_set_eeprom(m, eeprom);
      model2_clear_ram(m);
   }
   InfoLog("[Supermodel] Link settings of %s: cabinet %s of %u", game->name, role, cabinets);
   return true;
}

/* The settings and the role that the options have */
static bool nvram_set_up(bool always)
{
   const game_t *game = machine->game;
   const char *role   = options_link_role();
   nvram_selection_t selection;
   uint32_t checksum;
   unsigned i;

   if (machine->namco21 || machine->namco23)
      return false;
   if (machine->model1 || machine->model2 || machine->system32)
      return set_up_model2(always);
   if (machine->namco22)
      return set_up_namco22(always);
   memset(&selection, 0, sizeof(selection));
   if (g_options.nvram_settings_enabled)
      for (i = 0; i < NVRAM_SETTINGS; i++)
         selection.values[i] = options_nvram_value((enum nvram_setting)i);
   /* The role goes before the settings, and does not need them to be on */
   if (role)
      nvram_link_select(game, role, &selection);
   checksum = selection_checksum(&selection);
   if (!always && checksum == selected)
      return false;
   selected = checksum;
   if (nvram_select(&selection, "game-aware NVRAM settings") != NVRAM_CHANGED)
      return false;
   InfoLog("[Supermodel] Applied configured NVRAM settings for %s", game->name);
   return true;
}

void nvram_start(machine_t *m, const char *save_directory)
{
   bool filled = false;
   unsigned i;

   for (i = 0; i < 16; i++)
      filled |= nvram_file[i] != 0;
   machine = m;

   if (filled)
   {
      InfoLog("[Supermodel] Loading NVRAM from frontend .srm save RAM");
      nvram_find_native(save_directory, false);
      /* One that can't be read is left alone */
      saved = nvram_read("frontend .srm save RAM", true);
   }
   else
   {
      if (!nvram_find_native(save_directory, true))
      {
         InfoLog("[Supermodel] No NVRAM data found, using defaults");
         nvram_create();
      }
      saved = true;
   }
   nvram_set_up(true);
   nvram_changed();
}

bool nvram_apply_options(bool always)
{
   return saved && nvram_set_up(always);
}

/* The Upright has the horizontal axis wired the other way round */
void nvram_changed(void)
{
   const bool inverted  = g_star_wars_invert_x;

   g_star_wars_invert_x = false;
   /* Some frontends only look at the file, without asking for it again */
   if (saved)
      nvram_write();
   if (!machine || !options_game_is("swtrilgy"))
      return;
   machine_wait(machine);
   if (!nvram_is_star_wars(machine->model3->eeprom.regs))
   {
      log_cb(RETRO_LOG_WARN, "[Supermodel] Unable to read Star Wars cabinet type\n");
      return;
   }
   g_star_wars_invert_x = nvram_star_wars_upright(machine->model3->eeprom.regs);
   if (g_star_wars_invert_x == inverted)
      return;      /* states can be loaded in every frame */
   InfoLog("[Supermodel] Star Wars cabinet: %s; analog X %s", g_star_wars_invert_x ? "Upright" : "Deluxe",
         g_star_wars_invert_x && g_options.star_wars_upright_x_inversion ? "inverted" : "normal");
}
