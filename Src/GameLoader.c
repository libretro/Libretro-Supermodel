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
 * GameLoader.c
 *
 * Finds out which game an archive has from Games.xml and reads its ROMs.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _MSC_VER
#include <strings.h>
#endif

#include <compat/posix_string.h>
#include <compat/strl.h>
#include <encodings/crc32.h>
#include <encodings/deflate.h>
#include <features/features_cpu.h>
#include <file/file_path.h>
#include <formats/rxml.h>
#include <retro_atomic.h>
#include <retro_miscellaneous.h>
#include <rthreads/rthreads.h>
#include <streams/file_stream.h>
#include <zip/rzip_archive.h>

#include "GameLoader.h"
#include "Model3/DriveBoard/DriveBoard.h"
#include "OSD/Logger.h"
#include "Sound/MPEG/MpegAudio.h"
#include "Util/Config.h"

#define NONE         (-1)
#define MAX_ZIPS     2          /* a game's and its parent's */
#define MAX_LAYOUT   8
#define MAX_READERS  8          /* threads that decompress, the caller's included */
#define THREAD_SIZE  0x100000   /* less than this is not worth a thread */
#define BLOCK_SIZE   0x8000     /* of a region, put together at once */
/* The largest archive to map where addresses have 32 bits */
#define MAX_MAPPED   (256 * 1024 * 1024)

/* A file of a region. Everything the XML names is a pointer into the document. */
struct rom_file
{
   const char *name;
   uint32_t    offset;
   uint32_t    crc32;
   uint32_t    damaged_crc32;   /* of an older dump that patches repair */
   int         next;            /* of the region's, or NONE */
   bool        has_crc32;
   bool        has_damaged;
   bool        found;
};

struct rom_region
{
   const char *name;
   const char *byte_layout;     /* where each byte of a stride comes from, or NULL */
   size_t      stride;
   size_t      chunk_size;
   size_t      size;            /* once the game is chosen */
   int         first_file;
   int         last_file;
   int         next;            /* of the game's, or NONE */
   bool        byte_swap;       /* swap the bytes of each half-word */
   bool        replaces;        /* has nothing of the parent's. Without files there is none. */
   bool        required;
};

struct rom_patch
{
   const char *region;
   const char *set;             /* NULL for one that is always applied */
   uint64_t    value;           /* big endian */
   uint64_t    expected;        /* what is there */
   uint32_t    offset;
   unsigned    bits;
   int         next;
   bool        has_expected;
   bool        active;
};

/* How much of a set of regions the archive has */
struct rom_presence
{
   unsigned required;
   unsigned found;
   bool     complete;
   bool     incomplete;         /* some of it is there */
};

struct game_definition
{
   game_t              info;
   int                 first_region;
   int                 first_merged;  /* a variant's own regions over its parent's */
   int                 first_patch;
   int                 parent;
   struct rom_presence own;
   struct rom_presence merged;
};

struct zip
{
   RFILE          *file;
   rzip_archive_t *archive;
   bool            shared;      /* several threads can read from it at once */
};

struct zipped_file
{
   const char *name;            /* the archive's */
   size_t      size;
   unsigned    zip;
   unsigned    order;
   uint32_t    index;
   uint32_t    crc32;
};

struct array
{
   void  *data;
   size_t count;
   size_t capacity;
};

struct rom_set
{
   rxml_document_t        *xml;
   const char             *xml_name;
   struct game_definition *games;     /* by name */
   struct rom_region      *regions;
   struct rom_file        *files;
   struct rom_patch       *patches;
   struct zipped_file     *zipped;    /* by CRC */
   struct array            game_array;
   struct array            region_array;
   struct array            file_array;
   struct array            patch_array;
   struct array            zipped_array;
   struct zip              zips[MAX_ZIPS];
   char                    zip_paths[MAX_ZIPS][PATH_MAX_LENGTH];
   unsigned                num_zips;
   int                     first_region;  /* of the chosen game */
   int                     first_patch;
};

/******************************************************************************
 Memory
******************************************************************************/

/* Another element at the end of an array, all of it zero. The index of it, or NONE. */
static int array_add(struct array *array, size_t size)
{
   if (array->count == array->capacity)
   {
      const size_t capacity = array->capacity ? array->capacity * 2 : 64;
      void *data            = realloc(array->data, capacity * size);
      if (!data)
         return NONE;
      array->data     = data;
      array->capacity = capacity;
   }
   memset((char*)array->data + array->count * size, 0, size);
   return (int)array->count++;
}

static int add_file(rom_set_t *set)
{
   const int index = array_add(&set->file_array, sizeof(*set->files));
   set->files      = (struct rom_file*)set->file_array.data;
   if (index != NONE)
      set->files[index].next = NONE;
   return index;
}

static int add_region(rom_set_t *set)
{
   const int index = array_add(&set->region_array, sizeof(*set->regions));
   set->regions    = (struct rom_region*)set->region_array.data;
   if (index != NONE)
   {
      set->regions[index].first_file = NONE;
      set->regions[index].last_file  = NONE;
      set->regions[index].next       = NONE;
   }
   return index;
}

static void append_file(rom_set_t *set, int region_index, int file)
{
   struct rom_region *region = &set->regions[region_index];
   if (region->last_file == NONE)
      region->first_file = file;
   else
      set->files[region->last_file].next = file;
   region->last_file = file;
}

static void append_region(rom_set_t *set, int *first, int region)
{
   while (*first != NONE)
      first = &set->regions[*first].next;
   *first = region;
}

static int find_region(const rom_set_t *set, int first, const char *name)
{
   while (first != NONE && strcmp(set->regions[first].name, name))
      first = set->regions[first].next;
   return first;
}

/******************************************************************************
 Archives
******************************************************************************/

/* What there is of the bytes, for an archive that is not mapped */
static int64_t read_zip(void *data, uint64_t offset, void *dest, size_t size)
{
   const struct zip *zip = (const struct zip*)data;
   size_t done           = 0;

   if (!zip->shared && filestream_seek(zip->file, (int64_t)offset,
            RETRO_VFS_SEEK_POSITION_START) < 0)
      return -1;
   while (done < size)
   {
      uint8_t *to         = (uint8_t*)dest + done;
      const int64_t left  = (int64_t)(size - done);
      const int64_t count = zip->shared
         ? filestream_read_at(zip->file, to, left, (int64_t)(offset + done))
         : filestream_read(zip->file, to, left);
      if (count < 0 || count > left)
         return -1;
      if (!count)
         break;
      done += (size_t)count;
   }
   return (int64_t)done;
}

static int compare_zipped(const void *a, const void *b)
{
   const struct zipped_file *x = (const struct zipped_file*)a;
   const struct zipped_file *y = (const struct zipped_file*)b;
   if (x->crc32 != y->crc32)
      return x->crc32 < y->crc32 ? -1 : 1;
   return x->order < y->order ? -1 : x->order > y->order;
}

/* The file of an archive, mapped if it can be */
static bool open_zip_file(struct zip *zip, const char *path)
{
   const uint8_t *mapped = NULL;
   int64_t mapped_size   = 0;
   int64_t size;

   zip->file = filestream_open(path, RETRO_VFS_FILE_ACCESS_READ,
         RETRO_VFS_FILE_ACCESS_HINT_NONE);
   if (!zip->file)
      return false;
   size = filestream_get_size(zip->file);
   if (size <= 0)
      return false;
   if (sizeof(void*) >= 8 || size <= MAX_MAPPED)
      mapped = filestream_map(zip->file, &mapped_size);
   if (mapped && mapped_size != size)
      mapped = NULL;
   if (mapped)
      zip->shared = true;
   else
   {
      uint8_t byte;
      zip->shared = filestream_read_at(zip->file, &byte, 1, 0) == 1;
   }
   return rzip_archive_open(&zip->archive, mapped, (uint64_t)size, read_zip, zip) == RZIP_OK;
}

/* Opens the archive of the next path and adds what is in it to what there is */
static bool open_zip(rom_set_t *set)
{
   const unsigned number = set->num_zips++;
   const char *path      = set->zip_paths[number];
   struct zip *zip       = &set->zips[number];
   uint32_t count;
   uint32_t i;

   if (!open_zip_file(zip, path))
   {
      ErrorLog("Could not open '%s'.", path);
      return false;
   }
   if (rzip_archive_directory_offset(zip->archive) == UINT64_MAX)
   {
      ErrorLog("Unable to read the contents of '%s'.", path);
      return false;
   }

   count = rzip_archive_num_entries(zip->archive);
   for (i = 0; i < count; i++)
   {
      const rzip_entry_t *entry = rzip_archive_metadata(zip->archive, i);
      struct zipped_file *file;
      int index;

      if (entry->is_dir || entry->size > INT32_MAX)
         continue;
      index       = array_add(&set->zipped_array, sizeof(*set->zipped));
      set->zipped = (struct zipped_file*)set->zipped_array.data;
      if (index == NONE)
         return false;
      file        = &set->zipped[index];
      file->name  = entry->name;
      file->size  = (size_t)entry->size;
      file->zip   = number;
      file->order = (unsigned)index;
      file->index = i;
      file->crc32 = entry->crc;
   }

   qsort(set->zipped, set->zipped_array.count, sizeof(*set->zipped), compare_zipped);
   InfoLog("Opened %s.", path);
   return true;
}

/* The last of the files in the archives with this CRC */
static const struct zipped_file *find_crc32(const rom_set_t *set, uint32_t crc32)
{
   size_t first = 0;
   size_t end   = set->zipped_array.count;
   while (first < end)
   {
      const size_t middle = first + (end - first) / 2;
      if (set->zipped[middle].crc32 <= crc32)
         first = middle + 1;
      else
         end   = middle;
   }
   return first && set->zipped[first - 1].crc32 == crc32 ? &set->zipped[first - 1] : NULL;
}

/* The file in the archives by its CRC, or by its name if there is no CRC */
static const struct zipped_file *find_zipped(const rom_set_t *set, const struct rom_file *file)
{
   size_t i;
   if (file->has_crc32)
   {
      const struct zipped_file *zipped = find_crc32(set, file->crc32);
      if (!zipped && file->has_damaged)
         zipped = find_crc32(set, file->damaged_crc32);
      return zipped;
   }
   for (i = 0; i < set->zipped_array.count; i++)
      if (!strcasecmp(set->zipped[i].name, file->name))
         return &set->zipped[i];
   return NULL;
}

/******************************************************************************
 Games.xml
******************************************************************************/

struct name_value
{
   const char *name;
   uint32_t    value;
};

static const struct name_value audio_types[] = {
   { "Mono",                  GAME_AUDIO_MONO },
   { "Stereo",                GAME_AUDIO_STEREO_LR },
   { "StereoReversed",        GAME_AUDIO_STEREO_RL },
   { "QuadFrontRear",         GAME_AUDIO_QUAD_1_FLR_2_RLR },
   { "QuadFrontRearReversed", GAME_AUDIO_QUAD_1_FRL_2_RRL },
   { "QuadRearFront",         GAME_AUDIO_QUAD_1_RLR_2_FLR },
   { "QuadRearFrontReversed", GAME_AUDIO_QUAD_1_RRL_2_FRL },
   { "QuadMix",               GAME_AUDIO_QUAD_1_LR_2_FR_MIX },
   { NULL,                    GAME_AUDIO_MONO }
};

static const struct name_value drive_board_types[] = {
   { "Wheel",     DRIVE_BOARD_TYPE_WHEEL },
   { "Joystick",  DRIVE_BOARD_TYPE_JOYSTICK },
   { "Ski",       DRIVE_BOARD_TYPE_SKI },
   { "Billboard", DRIVE_BOARD_TYPE_BILLBOARD },
   { NULL,        DRIVE_BOARD_TYPE_NONE }
};

static const struct name_value input_types[] = {
   { "common",          GAME_INPUT_COMMON },
   { "vehicle",         GAME_INPUT_VEHICLE },
   { "vehicle2",        GAME_INPUT_VEHICLE2 },
   { "joystick1",       GAME_INPUT_JOYSTICK1 },
   { "joystick2",       GAME_INPUT_JOYSTICK2 },
   { "fighting",        GAME_INPUT_FIGHTING },
   { "four_players",    GAME_INPUT_PLAYERS4 },
   { "six_players",     GAME_INPUT_PLAYERS4 | GAME_INPUT_PLAYERS6 },
   { "vr4",             GAME_INPUT_VR4 },
   { "viewchange",      GAME_INPUT_VIEWCHANGE },
   { "shift4",          GAME_INPUT_SHIFT4 },
   { "shiftupdown",     GAME_INPUT_SHIFTUPDOWN },
   { "handbrake",       GAME_INPUT_HANDBRAKE },
   { "harley",          GAME_INPUT_HARLEY },
   { "gun1",            GAME_INPUT_GUN1 },
   { "gun2",            GAME_INPUT_GUN2 },
   { "gun_pedal",       GAME_INPUT_GUN_PEDAL },
   { "analog_joystick", GAME_INPUT_ANALOG_JOYSTICK },
   { "analog_joystick2", GAME_INPUT_ANALOG_JOYSTICK2 },
   { "two_sticks",      GAME_INPUT_ANALOG_JOYSTICK | GAME_INPUT_ANALOG_JOYSTICK2 | GAME_INPUT_TWO_STICKS },
   { "throttle",        GAME_INPUT_THROTTLE },
   { "throttle2",       GAME_INPUT_THROTTLE2 },
   { "flight_view4",    GAME_INPUT_FLIGHT_VIEW4 },
   { "height_lever",    GAME_INPUT_ANALOG_JOYSTICK },   /* its vertical axis, */
   { "desert_tank",     GAME_INPUT_ANALOG_JOYSTICK },   /* and its two triggers */
   { "twin_joysticks",  GAME_INPUT_TWIN_JOYSTICKS },
   { "soccer",          GAME_INPUT_SOCCER },
   { "spikeout",        GAME_INPUT_SPIKEOUT },
   { "analog_gun1",     GAME_INPUT_ANALOG_GUN1 },
   { "analog_gun2",     GAME_INPUT_ANALOG_GUN2 },
   { "ski",             GAME_INPUT_SKI },
   { "magtruck",        GAME_INPUT_MAGTRUCK },
   { "fishing",         GAME_INPUT_FISHING },
   { NULL,              0 }
};

static uint32_t lookup_name(const struct name_value *values, const char *name)
{
   while (values->name && strcmp(values->name, name))
      values++;
   return values->value;
}

/* The next node with the name, this one included */
static rxml_node_t *find_node(rxml_node_t *node, const char *name)
{
   while (node && strcmp(node->name, name))
      node = node->next;
   return node;
}

/* The text of a child of a node, neither of which has to be there */
static const char *child_text(rxml_node_t *node, const char *name, const char *text)
{
   rxml_node_t *child = node ? find_node(node->children, name) : NULL;
   return child && child->data ? child->data : text;
}

static bool missing_attribute(const rom_set_t *set, rxml_node_t *node, const char *name)
{
   if (rxml_node_attrib(node, name))
      return false;
   ErrorLog("%s: <%s> tag is missing required attribute '%s'.", set->xml_name,
         node->name, name);
   return true;
}

static void read_game_info(game_t *game, rxml_node_t *node)
{
   rxml_node_t *identity = find_node(node->children, "identity");
   rxml_node_t *hardware = find_node(node->children, "hardware");
   rxml_node_t *inputs   = hardware ? find_node(hardware->children, "inputs") : NULL;
   rxml_node_t *input    = inputs ? find_node(inputs->children, "input") : NULL;
   const char *parent    = rxml_node_attrib(node, "parent");

   strlcpy(game->name, rxml_node_attrib(node, "name"), sizeof(game->name));
   strlcpy(game->parent, parent ? parent : "", sizeof(game->parent));
   strlcpy(game->title, child_text(identity, "title", "Unknown"), sizeof(game->title));
   strlcpy(game->version, child_text(identity, "version", ""), sizeof(game->version));
   strlcpy(game->manufacturer, child_text(identity, "manufacturer", "Unknown"),
         sizeof(game->manufacturer));
   strlcpy(game->stepping, child_text(hardware, "stepping", ""), sizeof(game->stepping));
   strlcpy(game->mpeg_board, child_text(hardware, "mpeg_board", ""),
         sizeof(game->mpeg_board));
   game->year             = (unsigned)config_parse_integer(child_text(identity, "year", "0"));
   game->audio            = (int)lookup_name(audio_types, child_text(hardware, "audio", "Stereo"));
   game->encryption_key   = (uint32_t)config_parse_integer(
         child_text(hardware, "encryption_key", "0"));
   game->netboard_present = config_parse_bool(child_text(hardware, "netboard", "0"));
   game->drive_board      = (int)lookup_name(drive_board_types,
         child_text(hardware, "drive_board", ""));
   game->inputs           = 0;
   for (; input; input = find_node(input->next, "input"))
   {
      const char *type = rxml_node_attrib(input, "type");
      if (type)
         game->inputs |= lookup_name(input_types, type);
   }
}

/* A region without its files. NONE if it makes no sense. */
static int read_region(rom_set_t *set, rxml_node_t *node)
{
   const char *name      = rxml_node_attrib(node, "name");
   const char *swap      = rxml_node_attrib(node, "byte_swap");
   const char *layout    = rxml_node_attrib(node, "byte_layout");
   const char *is_needed = rxml_node_attrib(node, "required");
   const char *is_merged = rxml_node_attrib(node, "merge");
   struct rom_region *region;
   size_t stride;
   size_t chunk_size;
   int index;

   /* every one that is missing gets logged */
   bool missing = missing_attribute(set, node, "stride");
   if (missing_attribute(set, node, "chunk_size") || missing)
      return NONE;
   if (swap && layout)
   {
      ErrorLog("%s: '%s' region has both 'byte_swap' and 'byte_layout' attributes. Use one or the other.",
            set->xml_name, name);
      return NONE;
   }
   stride     = (size_t)config_parse_integer(rxml_node_attrib(node, "stride"));
   chunk_size = (size_t)config_parse_integer(rxml_node_attrib(node, "chunk_size"));
   if (!stride || stride > 0x10000)
   {
      ErrorLog("%s: '%s' stride length must be greater than 0.", set->xml_name, name);
      return NONE;
   }
   if (!chunk_size || chunk_size > 0x10000)
   {
      ErrorLog("%s: '%s' chunk size must be greater than 0.", set->xml_name, name);
      return NONE;
   }

   index = add_region(set);
   if (index == NONE)
      return NONE;
   region              = &set->regions[index];
   region->name        = name;
   region->byte_layout = layout;
   region->byte_swap   = swap && config_parse_bool(swap);
   region->required    = !is_needed || config_parse_bool(is_needed);
   region->replaces    = is_merged && !config_parse_bool(is_merged);
   region->stride      = stride;
   region->chunk_size  = chunk_size;
   return index;
}

static void read_files(rom_set_t *set, int region, rxml_node_t *node)
{
   node = find_node(node->children, "file");
   for (; node; node = find_node(node->next, "file"))
   {
      const char *crc32   = rxml_node_attrib(node, "crc32");
      const char *damaged = rxml_node_attrib(node, "damaged_crc32");
      const bool missing = missing_attribute(set, node, "name");
      struct rom_file *file;
      int index;

      if (missing_attribute(set, node, "offset") || missing)
         continue;
      index = add_file(set);
      if (index == NONE)
         return;
      file            = &set->files[index];
      file->name      = rxml_node_attrib(node, "name");
      file->offset    = (uint32_t)config_parse_integer(rxml_node_attrib(node, "offset"));
      file->has_crc32 = crc32 != NULL;
      file->crc32     = crc32 ? (uint32_t)config_parse_integer(crc32) : 0;
      file->has_damaged   = damaged != NULL;
      file->damaged_crc32 = damaged ? (uint32_t)config_parse_integer(damaged) : 0;
      append_file(set, region, index);
   }
}

/* @name: that of the patch set they are of, or NULL */
static void read_patches(rom_set_t *set, int game, rxml_node_t *node, const char *name, bool active)
{
   for (node = node->children; node; node = node->next)
   {
      struct rom_patch *patch;
      unsigned bits;
      int index;

      if (!strcmp(node->name, "patchset"))
      {
         const char *on = rxml_node_attrib(node, "default");

         if (!name && !missing_attribute(set, node, "name"))
            read_patches(set, game, node, rxml_node_attrib(node, "name"), on && !strcmp(on, "on"));
         continue;
      }
      if (     missing_attribute(set, node, "region")
            || missing_attribute(set, node, "bits")
            || missing_attribute(set, node, "offset")
            || missing_attribute(set, node, "value"))
         continue;
      bits = (unsigned)config_parse_integer(rxml_node_attrib(node, "bits"));
      if (bits != 8 && bits != 16 && bits != 32 && bits != 64)
      {
         ErrorLog("%s: Ignoring ROM patch in '%s' with invalid bit length. Must be 8, 16, 32, or 64!",
               set->xml_name, set->games[game].info.name);
         continue;
      }

      index        = array_add(&set->patch_array, sizeof(*set->patches));
      set->patches = (struct rom_patch*)set->patch_array.data;
      if (index == NONE)
         return;
      patch         = &set->patches[index];
      patch->region = rxml_node_attrib(node, "region");
      patch->offset = (uint32_t)config_parse_integer(rxml_node_attrib(node, "offset"));
      patch->value  = config_parse_integer(rxml_node_attrib(node, "value"));
      patch->bits   = bits;
      patch->next   = NONE;
      patch->set    = name;
      patch->active = active;
      if (rxml_node_attrib(node, "expect"))
      {
         patch->expected     = config_parse_integer(rxml_node_attrib(node, "expect"));
         patch->has_expected = true;
      }
      {
         int *link = &set->games[game].first_patch;
         while (*link != NONE)
            link = &set->patches[*link].next;
         *link = index;
      }
   }
}

static int find_game(const rom_set_t *set, const char *name)
{
   size_t i;
   for (i = 0; i < set->game_array.count; i++)
      if (!strcmp(set->games[i].info.name, name))
         return (int)i;
   return NONE;
}

static void read_game(rom_set_t *set, rxml_node_t *node)
{
   const char *name = rxml_node_attrib(node, "name");
   rxml_node_t *roms;
   int game;

   if (!name)
      return;
   if (find_game(set, name) != NONE)
   {
      ErrorLog("%s: Ignoring redefinition of game '%s'.", set->xml_name, name);
      return;
   }
   game       = array_add(&set->game_array, sizeof(*set->games));
   set->games = (struct game_definition*)set->game_array.data;
   if (game == NONE)
      return;
   set->games[game].first_region = NONE;
   set->games[game].first_merged = NONE;
   set->games[game].first_patch  = NONE;
   set->games[game].parent       = NONE;
   read_game_info(&set->games[game].info, node);

   roms = find_node(node->children, "roms");
   for (; roms; roms = find_node(roms->next, "roms"))
   {
      rxml_node_t *child;
      for (child = roms->children; child; child = child->next)
      {
         if (!strcmp(child->name, "patches"))
            read_patches(set, game, child, NULL, true);
         else if (!strcmp(child->name, "region") && !missing_attribute(set, child, "name"))
         {
            /* Several tags for a region are taken together */
            const char *region_name = rxml_node_attrib(child, "name");
            int region              = find_region(set, set->games[game].first_region, region_name);
            const bool is_new       = region == NONE;

            if (is_new)
               region = read_region(set, child);
            if (region == NONE)
               continue;
            read_files(set, region, child);
            if (set->regions[region].first_file == NONE && !set->regions[region].replaces)
               ErrorLog("%s: No files defined in region '%s' of '%s'.", set->xml_name,
                     region_name, name);
            else if (is_new)
               append_region(set, &set->games[game].first_region, region);
         }
      }
   }
   if (set->games[game].first_region == NONE)
      ErrorLog("%s: No ROM regions defined for '%s'.", set->xml_name, name);
}

/* The files of a region, over those of another at the same offsets */
static void merge_files(rom_set_t *set, int region, int source)
{
   int file;
   for (file = set->regions[source].first_file; file != NONE; file = set->files[file].next)
   {
      int target = set->regions[region].first_file;
      while (target != NONE && set->files[target].offset != set->files[file].offset)
         target = set->files[target].next;
      if (target != NONE)
      {
         const int next         = set->files[target].next;
         set->files[target]      = set->files[file];
         set->files[target].next = next;
      }
      else
      {
         target = add_file(set);
         if (target == NONE)
            return;
         set->files[target]      = set->files[file];
         set->files[target].next = NONE;
         append_file(set, region, target);
      }
   }
}

static int copy_region(rom_set_t *set, int source)
{
   const int region = add_region(set);
   int file;
   if (region == NONE)
      return NONE;
   set->regions[region]            = set->regions[source];
   set->regions[region].first_file = NONE;
   set->regions[region].last_file  = NONE;
   set->regions[region].next       = NONE;
   for (file = set->regions[source].first_file; file != NONE; file = set->files[file].next)
   {
      const int copy = add_file(set);
      if (copy == NONE)
         return NONE;
      set->files[copy]      = set->files[file];
      set->files[copy].next = NONE;
      append_file(set, region, copy);
   }
   return region;
}

/* A variant has its parent's ROMs but for those it has others for */
static void merge_with_parent(rom_set_t *set, int index)
{
   struct game_definition *game = &set->games[index];
   const int parent             = game->parent;
   int region;

   for (region = parent == NONE ? NONE : set->games[parent].first_region;
         region != NONE; region = set->regions[region].next)
   {
      const char *name = set->regions[region].name;
      const int own    = find_region(set, game->first_region, name);
      int merged;

      if (own != NONE && set->regions[own].replaces)
         continue;
      merged = copy_region(set, region);
      if (merged == NONE)
         return;
      if (own != NONE)
      {
         const struct rom_region *a = &set->regions[merged];
         const struct rom_region *b = &set->regions[own];
         if (     a->stride != b->stride || a->chunk_size != b->chunk_size
               || a->byte_swap != b->byte_swap
               || strcmp(a->byte_layout ? a->byte_layout : "", b->byte_layout ? b->byte_layout : ""))
            ErrorLog("%s: Attributes of region '%s' in parent '%s' and child '%s' do not match.",
                  set->xml_name, name, game->info.parent, game->info.name);
         merge_files(set, merged, own);
      }
      append_region(set, &game->first_merged, merged);
   }
   for (region = game->first_region; region != NONE; region = set->regions[region].next)
   {
      if (     set->regions[region].first_file != NONE
            && find_region(set, game->first_merged, set->regions[region].name) == NONE)
      {
         const int merged = copy_region(set, region);
         if (merged == NONE)
            return;
         append_region(set, &game->first_merged, merged);
      }
   }
}

static bool read_games(rom_set_t *set)
{
   rxml_node_t *root = find_node(rxml_root_node(set->xml), "games");
   rxml_node_t *node = root ? find_node(root->children, "game") : NULL;
   size_t i;

   for (; node; node = find_node(node->next, "game"))
      read_game(set, node);
   if (!set->game_array.count)
   {
      ErrorLog("%s: No games defined.", set->xml_name);
      return false;
   }

   for (i = 0; i < set->game_array.count; i++)
      if (*set->games[i].info.parent)
         set->games[i].parent = find_game(set, set->games[i].info.parent);
   for (i = 0; i < set->game_array.count; i++)
   {
      const int parent = set->games[i].parent;
      if (parent != NONE && *set->games[parent].info.parent)
         ErrorLog("%s: Parent ROM set '%s' also has parent defined, which is not allowed.",
               set->xml_name, set->games[parent].info.name);
      if (*set->games[i].info.parent)
         merge_with_parent(set, (int)i);
   }
   return true;
}

/******************************************************************************
 Which Game It Is
******************************************************************************/

static bool same_file(const struct rom_file *a, const struct rom_file *b)
{
   return a->has_crc32 ? a->crc32 == b->crc32 : !strcasecmp(a->name, b->name);
}

/* Goes through the files of the regions a game can't do without */
struct file_walk
{
   int region;
   int file;
};

static struct rom_file *walk_files(rom_set_t *set, struct file_walk *walk)
{
   if (walk->file != NONE)
      walk->file = set->files[walk->file].next;
   while (walk->file == NONE)
   {
      if (walk->region == NONE)
         return NULL;
      if (set->regions[walk->region].required)
         walk->file = set->regions[walk->region].first_file;
      walk->region = set->regions[walk->region].next;
   }
   return &set->files[walk->file];
}

/* How many of a game's files that are there are the other's too */
static unsigned count_shared(rom_set_t *set, int regions, int other_regions)
{
   struct file_walk walk;
   const struct rom_file *file;
   unsigned count = 0;

   walk.region = regions;
   walk.file   = NONE;
   while ((file = walk_files(set, &walk)))
   {
      struct file_walk other_walk;
      const struct rom_file *other;
      if (!file->found)
         continue;
      other_walk.region = other_regions;
      other_walk.file   = NONE;
      while ((other = walk_files(set, &other_walk)))
      {
         if (other->found && same_file(file, other))
         {
            count++;
            break;
         }
      }
   }
   return count;
}

/* Finds which games the archive has all or some of */
static void identify_games(rom_set_t *set, bool merged)
{
   const size_t count = set->game_array.count;
   size_t i;
   size_t j;

#define PRESENCE(game) (merged ? &(game)->merged : &(game)->own)
#define REGIONS(game)  (merged ? (game)->first_merged : (game)->first_region)

   for (i = 0; i < count; i++)
   {
      struct game_definition *game  = &set->games[i];
      struct rom_presence *presence = PRESENCE(game);
      struct file_walk walk;
      struct rom_file *file;

      walk.region = REGIONS(game);
      walk.file   = NONE;
      while ((file = walk_files(set, &walk)))
      {
         file->found = find_zipped(set, file) != NULL;
         presence->required++;
         if (file->found)
            presence->found++;
      }
      presence->complete   = presence->found && presence->found == presence->required;
      presence->incomplete = presence->found && !presence->complete;
   }

   /*
    * Some variants share files, so that part of one seems to be there when it is
    * another. When all that is there of a game is what it shares with one that
    * more is there of, it is not the game that is meant.
    */
   for (i = 0; i < count; i++)
   {
      struct game_definition *game = &set->games[i];
      const unsigned found         = PRESENCE(game)->found;
      if (!found)
         continue;
      for (j = 0; j < count; j++)
      {
         struct game_definition *other = &set->games[j];
         const unsigned other_found    = PRESENCE(other)->found;
         if (i == j || !other_found || other_found == found)
            continue;
         if (count_shared(set, REGIONS(game), REGIONS(other)) == other_found)
         {
            PRESENCE(other)->complete   = false;
            PRESENCE(other)->incomplete = false;
         }
      }
   }
#undef PRESENCE
#undef REGIONS
}

static void log_missing_files(rom_set_t *set, const struct game_definition *game,
      const char *zip_path)
{
   struct file_walk walk;
   const struct rom_file *file;

   walk.region = game->first_region;
   walk.file   = NONE;
   while ((file = walk_files(set, &walk)))
      if (!file->found)
         ErrorLog("'%s' (CRC32 0x%08x) not found in '%s' for game '%s'.",
               file->name, file->crc32, zip_path, game->info.name);
   ErrorLog("Ignoring game '%s' in '%s' because it is missing files.",
         game->info.name, zip_path);
}

/*
 * The complete game that the archive is named after: one with a game and all its
 * variants has the name of the game, and that of a variant has its own
 */
static int find_named_game(const rom_set_t *set, const char *zip_path)
{
   char name[64];
   size_t i;

   strlcpy(name, path_basename(zip_path), sizeof(name));
   path_remove_extension(name);
   for (i = 0; i < set->game_array.count; i++)
   {
      const struct game_definition *game = &set->games[i];
      if (     !strcasecmp(game->info.name, name)
            && (game->merged.complete || (game->own.complete && !*game->info.parent)))
         return (int)i;
   }
   return NONE;
}

/*
 * First choice is the game that the archive is named after, then a variant that is
 * there with all it needs of its parent, then one whose parent has to be opened too,
 * then any other game. Among several it is the one that the XML file has first. NONE
 * if there is no game.
 */
static int choose_game(rom_set_t *set, const char *zip_path, bool *needs_parent)
{
   const size_t count  = set->game_array.count;
   int complete_merged = NONE;
   int incomplete      = NONE;
   int complete        = NONE;
   int chosen;
   unsigned candidates = 0;
   char names[512];
   size_t i;

   *needs_parent = false;
   identify_games(set, false);
   identify_games(set, true);
   chosen        = find_named_game(set, zip_path);
   if (chosen != NONE)
      return chosen;

   for (i = 0; i < count; i++)
   {
      struct game_definition *game = &set->games[i];
      if (game->merged.complete && game->parent != NONE)
      {
         /* It is used, so what is missing of the parent is not */
         set->games[game->parent].own.complete   = false;
         set->games[game->parent].own.incomplete = false;
      }
   }

   names[0] = '\0';
   for (i = count; i-- > 0;)
   {
      struct game_definition *game = &set->games[i];
      const bool is_variant        = *game->info.parent != '\0';
      if (game->merged.complete)
         complete_merged = (int)i;
      else if (is_variant && (game->own.complete || game->own.incomplete))
         incomplete      = (int)i;
      else if (!is_variant && game->own.complete)
         complete        = (int)i;
   }
   for (i = 0; i < count; i++)
   {
      struct game_definition *game = &set->games[i];
      const bool is_variant        = *game->info.parent != '\0';
      if (     game->merged.complete || game->own.complete
            || (is_variant && game->own.incomplete))
      {
         if (candidates++)
            strlcat(names, ", ", sizeof(names));
         strlcat(names, game->info.name, sizeof(names));
      }
      else if (game->own.incomplete)
         log_missing_files(set, game, zip_path);
   }

   if (complete_merged != NONE)
      chosen = complete_merged;
   else if (incomplete != NONE)
   {
      chosen        = incomplete;
      *needs_parent = true;
   }
   else
      chosen = complete;

   if (chosen == NONE)
      ErrorLog("No complete game found in '%s'.", zip_path);
   else if (candidates > 1)
      ErrorLog("Multiple games found in '%s' (%s). Loading '%s'.", zip_path, names,
            set->games[chosen].info.name);
   return chosen;
}

/******************************************************************************
 ROMs
******************************************************************************/

/* Files need not be next to each other: a region is as large as where the last
 * of them ends */
static bool measure_region(rom_set_t *set, struct rom_region *region)
{
   bool complete = true;
   size_t size   = 0;
   int index;

   for (index = region->first_file; index != NONE; index = set->files[index].next)
   {
      const struct rom_file *file      = &set->files[index];
      const struct zipped_file *zipped = find_zipped(set, file);
      size_t chunks;
      size_t end;

      if (!zipped)
      {
         const char *second = set->num_zips > 1 ? "' or '" : "";
         if (file->has_crc32)
            ErrorLog("'%s' with CRC32 0x%08x not found in '%s%s%s'.", file->name,
                  file->crc32, set->zip_paths[0], second, set->zip_paths[1]);
         else
            ErrorLog("'%s' not found in '%s%s%s'.", file->name, set->zip_paths[0],
                  second, set->zip_paths[1]);
         complete = false;
         continue;
      }
      chunks = zipped->size / region->chunk_size;
      if (!chunks || zipped->size % region->chunk_size)
      {
         ErrorLog("File '%s' in '%s' is not sized in %u-byte chunks.", zipped->name,
               set->zip_paths[zipped->zip], (unsigned)region->chunk_size);
         complete = false;
         continue;
      }
      end = file->offset + region->stride * (chunks - 1) + region->chunk_size;
      if (size < end)
         size = end;
   }
   region->size = complete ? size : 0;
   return complete;
}

/* A file on its way from an archive to its region */
struct part
{
   const struct zipped_file *zipped;
   rzip_archive_t           *archive;
   const uint8_t            *data;    /* all of it, or NULL while it is not there */
   uint8_t                  *buffer;  /* where to decompress it to */
   size_t                    offset;
   int                       result;  /* of rzip_archive.h */
   bool                      direct;  /* the buffer is its place in the region */
};

/* Threads take the parts of a region one after the other, then its blocks */
struct region_read
{
   const struct rom_region *region;
   struct part             *parts;
   uint8_t                 *dest;
   size_t                   size;
   size_t                   block_size;
   uint8_t                  layout[MAX_LAYOUT];
   int                      num_parts;
   void                   (*job)(struct region_read *read, int number, void **inflater);
   int                      num_jobs;
   retro_atomic_int_t       next;
};

static void unpack_part(struct region_read *read, int number, void **inflater)
{
   struct part *part = &read->parts[number];
   size_t size;

   if (part->data)   /* it is not compressed */
   {
      part->result = encoding_crc32(0, part->data, part->zipped->size) == part->zipped->crc32
         ? RZIP_OK : RZIP_ERROR_CRC;
      return;
   }
   part->result = rzip_archive_extract_into_reuse(part->archive, part->zipped->index,
         part->buffer, part->zipped->size, &size, inflater);
   part->data   = part->buffer;
}

/* The chunks of a part that begin in a block of the region */
static void copy_chunks(const struct region_read *read, const struct part *part,
      size_t begin, size_t end)
{
   const size_t chunk_size = read->region->chunk_size;
   const size_t stride     = read->region->stride;
   const size_t chunks     = part->zipped->size / chunk_size;
   const size_t first      = part->offset >= begin ? 0
      : (begin - part->offset + stride - 1) / stride;
   const uint8_t *src      = part->data + first * chunk_size;
   uint8_t *dest;
   size_t count;

   if (chunk_size == stride)
   {
      const size_t from = part->offset > begin ? part->offset : begin;
      const size_t to   = part->offset + part->zipped->size < end
         ? part->offset + part->zipped->size : end;
      if (from < to)
         memcpy(read->dest + from, part->data + (from - part->offset), to - from);
      return;
   }
   if (first >= chunks || part->offset >= end)
      return;
   dest = read->dest + part->offset + first * stride;
   if (dest >= read->dest + end)
      return;
   count = ((size_t)(read->dest + end - dest) + stride - 1) / stride;
   if (count > chunks - first)
      count = chunks - first;
   /* All or nothing of a chunk at the end of the region */
   while (count && (size_t)(read->dest + read->size - dest) < (count - 1) * stride + chunk_size)
      count--;

   if (chunk_size == 2)
   {
      for (; count; count--, src += 2, dest += stride)
      {
         dest[0] = src[0];
         dest[1] = src[1];
      }
   }
   else
   {
      for (; count; count--, src += chunk_size, dest += stride)
         memcpy(dest, src, chunk_size);
   }
}

/* Puts the bytes of each stride in the order of the layout */
static void apply_layout(const struct region_read *read, uint8_t *data, size_t size)
{
   const size_t stride = read->region->stride;
   size_t offset;
   size_t i;

   if (read->region->byte_swap)
   {
      for (offset = 0; offset + 2 <= size; offset += 2)
      {
         const uint8_t first = data[offset];
         data[offset]        = data[offset + 1];
         data[offset + 1]    = first;
      }
   }
   else if (read->region->byte_layout)
   {
      for (offset = 0; offset + stride <= size; offset += stride)
      {
         uint8_t bytes[MAX_LAYOUT];
         memcpy(bytes, data + offset, stride);
         for (i = 0; i < stride; i++)
            data[offset + i] = bytes[read->layout[i]];
      }
   }
}

static void finish_block(struct region_read *read, int number, void **inflater)
{
   const size_t begin = (size_t)number * read->block_size;
   const size_t end   = read->size - begin < read->block_size
      ? read->size : begin + read->block_size;
   int i;

   (void)inflater;
   for (i = 0; i < read->num_parts; i++)
      if (!read->parts[i].direct)
         copy_chunks(read, &read->parts[i], begin, end);
   apply_layout(read, read->dest + begin, end - begin);
}

static void do_jobs(void *data)
{
   struct region_read *read = (struct region_read*)data;
   void *inflater           = NULL;
   int number;

   while ((number = retro_atomic_fetch_add_int(&read->next, 1)) < read->num_jobs)
      read->job(read, number, &inflater);
   if (inflater)
      rinflate_free(inflater);
}

static void share_jobs(struct region_read *read, int num_threads,
      void (*job)(struct region_read *read, int number, void **inflater), int num_jobs)
{
   sthread_t *threads[MAX_READERS - 1];
   int started = 0;

   read->job      = job;
   read->num_jobs = num_jobs;
   retro_atomic_int_init(&read->next, 0);
   if (num_threads > num_jobs)
      num_threads = num_jobs;
   while (started < num_threads - 1 && (threads[started] = sthread_create(do_jobs, read)))
      started++;
   do_jobs(read);
   while (started)
      sthread_join(threads[--started]);
}

static bool check_layout(const struct rom_region *region, uint8_t *layout)
{
   const size_t stride = region->stride;
   unsigned used       = 0;
   size_t i;

   if (region->byte_swap)
   {
      /* a region of single bytes is of half-words all the same */
      if (stride > 1 && (stride & 1))
      {
         ErrorLog("Region '%s' has an odd stride, so its bytes can't be swapped.", region->name);
         return false;
      }
      return true;
   }
   if (!region->byte_layout)
      return true;

   if (strlen(region->byte_layout) != stride)
   {
      ErrorLog("Byte layout of '%s' region does not match the stride length (%u bytes but should be %u bytes).",
            region->name, (unsigned)strlen(region->byte_layout), (unsigned)stride);
      return false;
   }
   if (stride > MAX_LAYOUT)
   {
      ErrorLog("Region '%s' has stride larger than %d (%u), which is currently unsupported.",
            region->name, MAX_LAYOUT, (unsigned)stride);
      return false;
   }
   for (i = 0; i < stride; i++)
   {
      if (!isdigit((unsigned char)region->byte_layout[i]))
      {
         ErrorLog("Byte layout of '%s' region contains non-numeric characters. Use single-digit byte indices only.",
               region->name);
         return false;
      }
      layout[i] = (uint8_t)(region->byte_layout[i] - '0');
      used     |= 1u << layout[i];
   }
   if (used != (1u << stride) - 1)
   {
      ErrorLog("Byte layout of '%s' region must specify all byte offsets exactly once.",
            region->name);
      return false;
   }
   return true;
}

/* Reads the files of a region to where their chunks go */
static bool read_files_of_region(rom_set_t *set, const struct rom_region *region,
      uint8_t *dest, size_t size)
{
   struct region_read read;
   uint8_t *buffer    = NULL;
   size_t buffer_size = 0;
   size_t total       = 0;
   size_t direct_end  = 0;
   bool shared        = true;
   bool in_blocks     = true;
   bool complete      = true;
   int num_threads    = 1;
   int index;
   int i;

   if (!check_layout(region, read.layout))
      return false;
   read.region    = region;
   read.dest      = dest;
   read.size      = size;
   read.num_parts = 0;
   for (index = region->first_file; index != NONE; index = set->files[index].next)
      read.num_parts++;
   read.parts = (struct part*)calloc(read.num_parts, sizeof(*read.parts));
   if (!read.parts)
      return false;

   for (i = 0, index = region->first_file; index != NONE; index = set->files[index].next, i++)
   {
      struct part *part     = &read.parts[i];
      const struct zip *zip;
      size_t size_there     = 0;

      part->zipped  = find_zipped(set, &set->files[index]);
      part->offset  = set->files[index].offset;
      zip           = &set->zips[part->zipped->zip];
      part->archive = zip->archive;
      /* Also finds out where it is in the archive, which is not for the threads to do */
      rzip_archive_entry(part->archive, part->zipped->index);
      if (region->chunk_size == region->stride && part->offset >= direct_end
            && part->offset <= size && part->zipped->size <= size - part->offset)
      {
         part->direct = true;
         part->buffer = dest + part->offset;
         direct_end   = part->offset + part->zipped->size;
      }
      else
      {
         part->data = rzip_archive_entry_view(part->archive, part->zipped->index, &size_there);
         if (!part->data)
            buffer_size += part->zipped->size;
         if (part->offset % region->stride + region->chunk_size > region->stride)
            in_blocks = false;
      }
      total += part->zipped->size;
      shared = shared && zip->shared;
   }

   if (total >= THREAD_SIZE)
   {
      num_threads = (int)cpu_features_get_core_amount();
      if (num_threads > MAX_READERS)
         num_threads = MAX_READERS;
   }
   if (buffer_size && !(buffer = (uint8_t*)malloc(buffer_size)))
   {
      ErrorLog("Not enough memory to read ROM region '%s'.", region->name);
      free(read.parts);
      return false;
   }
   for (i = 0, buffer_size = 0; i < read.num_parts; i++)
   {
      struct part *part = &read.parts[i];
      if (part->data || part->direct)
         continue;
      part->buffer = buffer + buffer_size;
      buffer_size += part->zipped->size;
   }

   share_jobs(&read, shared ? num_threads : 1, unpack_part, read.num_parts);
   for (i = 0; i < read.num_parts; i++)
   {
      const struct part *part = &read.parts[i];
      const char *path        = set->zip_paths[part->zipped->zip];
      if (part->result == RZIP_ERROR_CRC)
         ErrorLog("CRC error reading '%s' from '%s'. File may be corrupt.",
               part->zipped->name, path);
      else if (part->result != RZIP_OK)
      {
         ErrorLog("Unable to read '%s' from '%s'. Is zip file corrupt?",
               part->zipped->name, path);
         complete = false;
      }
   }
   if (complete && size)
   {
      /* Of whole strides, and of an even number of them */
      const size_t strides = region->stride * 2;
      read.block_size      = in_blocks
         ? (BLOCK_SIZE + strides - 1) / strides * strides : size;
      share_jobs(&read, num_threads, finish_block,
            (int)((size + read.block_size - 1) / read.block_size));
   }
   free(buffer);
   free(read.parts);
   return complete;
}

bool rom_set_choose_patches(rom_set_t *set, const char *name, bool active)
{
   bool found = false;
   int index;

   for (index = set->first_patch; index != NONE; index = set->patches[index].next)
      if (set->patches[index].set && !strcmp(set->patches[index].set, name))
      {
         set->patches[index].active = active;
         found                      = true;
      }
   return found;
}

/* A patch that does not find what it is for turns off all of its set, which may be for
 * another version of the game */
static void check_patches(rom_set_t *set, const char *region, const uint8_t *data, size_t size)
{
   int index;

   for (index = set->first_patch; index != NONE; index = set->patches[index].next)
   {
      const struct rom_patch *patch = &set->patches[index];
      const unsigned bytes          = patch->bits / 8;
      uint64_t value                = 0;
      unsigned i;

      if (!patch->active || !patch->has_expected || strcmp(patch->region, region))
         continue;
      if (size >= bytes && patch->offset <= size - bytes)
      {
         for (i = 0; i < bytes; i++)
            value = value << 8 | data[patch->offset + i];
         if (value == patch->expected)
            continue;
      }
      ErrorLog("Ignored the patches '%s': the ROM has something else at offset 0x%x.",
            patch->set ? patch->set : "", patch->offset);
      if (patch->set)
         rom_set_choose_patches(set, patch->set, false);
      else
         set->patches[index].active = false;
   }
}

static void apply_patches(const rom_set_t *set, const char *region, uint8_t *data,
      size_t size)
{
   int index;
   for (index = set->first_patch; index != NONE; index = set->patches[index].next)
   {
      const struct rom_patch *patch = &set->patches[index];
      const unsigned bytes          = patch->bits / 8;
      uint64_t value                = patch->value;
      unsigned i;

      if (!patch->active || strcmp(patch->region, region))
         continue;
      if (size < bytes || patch->offset > size - bytes)
      {
         ErrorLog("Ignored ROM patch to offset 0x%x in region 0x%x bytes long.",
               patch->offset, (unsigned)size);
         continue;
      }
      for (i = bytes; i-- > 0; value >>= 8)
         data[patch->offset + i] = (uint8_t)value;
   }
}

size_t rom_set_region_size(const rom_set_t *set, const char *region)
{
   const int index = find_region(set, set->first_region, region);
   return index == NONE ? 0 : set->regions[index].size;
}

bool rom_set_read_region(rom_set_t *set, const char *name, uint8_t *dest, size_t capacity)
{
   const int index = find_region(set, set->first_region, name);
   struct rom_region *region;
   size_t size;
   bool complete;

   if (index == NONE || !set->regions[index].size)
      return true;
   region = &set->regions[index];
   size   = region->size < capacity ? region->size : capacity;

   complete = read_files_of_region(set, region, dest, size);
   if (complete)
   {
      check_patches(set, name, dest, size);
      apply_patches(set, name, dest, size);
      return true;
   }

   region->size = 0;
   memset(dest, 0, size);
   if (!region->required)
      ErrorLog("Optional ROM region '%s' could not be loaded.", name);
   return !region->required;
}

/* ROMs are in the order that a little endian CPU has bytes in */
static void swap_words(void *data, size_t size, size_t word)
{
#ifdef MSB_FIRST
   uint8_t *bytes = (uint8_t*)data;
   size_t i, k;

   for (i = 0; i + word <= size; i += word)
      for (k = 0; k < word / 2; k++)
      {
         const uint8_t byte          = bytes[i + k];

         bytes[i + k]                = bytes[i + word - 1 - k];
         bytes[i + word - 1 - k]     = byte;
      }
#else
   (void)data;
   (void)size;
   (void)word;
#endif
}

bool rom_set_load_region(rom_set_t *set, const char *name, void *dest, size_t capacity, size_t word, bool needed)
{
   if (needed && !rom_set_region_size(set, name))
   {
      ErrorLog("ROM region '%s' is missing.", name);
      return false;
   }
   if (!rom_set_read_region(set, name, (uint8_t*)dest, capacity))
      return false;
   if (word > 1)
      swap_words(dest, capacity, word);
   return true;
}

/******************************************************************************
 ROM Sets
******************************************************************************/

static void log_definition(const rom_set_t *set, const char *game)
{
   int region;
   InfoLog("%s:", game);
   for (region = set->first_region; region != NONE; region = set->regions[region].next)
   {
      const struct rom_region *r = &set->regions[region];
      int file;
      InfoLog("  %s: stride=%u, chunk size=%u, byte layout=%s", r->name,
            (unsigned)r->stride, (unsigned)r->chunk_size,
            r->byte_swap ? "swapped" : r->byte_layout ? r->byte_layout : "");
      for (file = r->first_file; file != NONE; file = set->files[file].next)
         InfoLog("    %s, crc32=0x%08x, offset=0x%08x", set->files[file].name,
               set->files[file].crc32, set->files[file].offset);
   }
}

static bool open_game(rom_set_t *set, game_t *game, const char *zip_path)
{
   const struct game_definition *definition;
   bool needs_parent;
   bool complete = true;
   int chosen;
   int index;

   strlcpy(set->zip_paths[0], zip_path, sizeof(set->zip_paths[0]));
   if (!read_games(set) || !open_zip(set))
      return false;
   chosen = choose_game(set, zip_path, &needs_parent);
   if (chosen == NONE)
      return false;
   definition        = &set->games[chosen];
   set->first_region = *definition->info.parent
      ? definition->first_merged : definition->first_region;
   set->first_patch  = definition->first_patch;

   if (needs_parent)
   {
      char *path       = set->zip_paths[1];
      size_t directory = strlen(zip_path);
      while (directory && zip_path[directory - 1] != '/' && zip_path[directory - 1] != '\\')
         directory--;
      if (directory >= sizeof(set->zip_paths[1]))
         return false;
      memcpy(path, zip_path, directory);
      path[directory] = '\0';
      strlcat(path, definition->info.parent, sizeof(set->zip_paths[1]));
      strlcat(path, ".zip", sizeof(set->zip_paths[1]));
      if (!open_zip(set))
      {
         ErrorLog("Expected to find parent ROM set of '%s' at '%s'.",
               definition->info.name, path);
         return false;
      }
   }

   log_definition(set, definition->info.name);
   for (index = set->first_region; index != NONE; index = set->regions[index].next)
   {
      struct rom_region *region = &set->regions[index];
      if (measure_region(set, region))
         continue;
      if (region->required)
         complete = false;
      else
         ErrorLog("Optional ROM region '%s' in '%s' could not be loaded.",
               region->name, definition->info.name);
   }
   for (index = set->first_patch; index != NONE; index = set->patches[index].next)
      if (find_region(set, set->first_region, set->patches[index].region) == NONE)
         ErrorLog("%s: Ignoring ROM patch for undefined region '%s' in '%s'.",
               set->xml_name, set->patches[index].region, definition->info.name);
   if (complete)
      *game = definition->info;
   return complete;
}

rom_set_t *rom_set_open(game_t *game, char *xml, size_t xml_size,
      const char *xml_name, const char *zip_path)
{
   rom_set_t *set = (rom_set_t*)calloc(1, sizeof(*set));

   memset(game, 0, sizeof(*game));
   if (!set)
   {
      free(xml);
      return NULL;
   }
   set->xml_name = xml_name;
   set->xml      = rxml_load_document_owned(xml, xml_size);
   if (!set->xml)
      ErrorLog("Game and ROM set definitions could not be parsed from '%s'!", xml_name);
   else if (open_game(set, game, zip_path))
      return set;
   rom_set_close(set);
   return NULL;
}

void rom_set_close(rom_set_t *set)
{
   size_t i;
   if (!set)
      return;
   for (i = 0; i < set->num_zips; i++)
   {
      rzip_archive_close(set->zips[i].archive);
      if (set->zips[i].file)
         filestream_close(set->zips[i].file);
   }
   free(set->zipped_array.data);
   free(set->patch_array.data);
   free(set->file_array.data);
   free(set->region_array.data);
   free(set->game_array.data);
   if (set->xml)
      rxml_free_document(set->xml);
   free(set);
}

/******************************************************************************
 Custom Music
******************************************************************************/

static void load_track(rxml_node_t *node, const char *xml_path, const char *game)
{
   const char *rom_offset  = rxml_node_attrib(node, "mpeg_rom_start_offset");
   const char *file_offset = rxml_node_attrib(node, "file_start_offset");
   const char *path        = rxml_node_attrib(node, "filepath");
   uint32_t offset;

   if (!rom_offset || !path)
   {
      ErrorLog("%s: Track in '%s' is missing '%s' attribute and will be ignored.",
            xml_path, game, rom_offset ? "filepath" : "mpeg_rom_start_offset");
      return;
   }
   offset = (uint32_t)config_parse_integer(rom_offset);
   switch (mpeg_audio_add_custom_track(offset, path,
            file_offset ? (size_t)config_parse_integer(file_offset) : 0))
   {
      case MPEG_AUDIO_TRACK_ADDED:
         InfoLog("Loaded custom track: %s.", path);
         break;
      case MPEG_AUDIO_TRACK_DUPLICATE:
         ErrorLog("%s: Multiple tracks defined for '%s' MPEG ROM offset 0x%08x. Only the first will be used.",
               xml_path, game, offset);
         break;
      case MPEG_AUDIO_TRACK_UNREADABLE:
         ErrorLog("Unable to load music track from disk: %s.", path);
         break;
   }
}

void load_custom_music(const char *xml_path, const game_t *game)
{
   rxml_document_t *xml;
   rxml_node_t *node;
   void *text   = NULL;
   int64_t size = 0;

   mpeg_audio_clear_custom_tracks();

   /* Without an MPEG board there is nothing to replace, and the file is optional */
   if (!*game->mpeg_board || !filestream_exists(xml_path))
      return;
   if (!filestream_read_file(xml_path, &text, &size))
      return;
   xml = rxml_load_document_owned((char*)text, (size_t)size);
   if (!xml)
   {
      ErrorLog("Custom music configuration file could not be loaded. Original game tracks will be used.");
      return;
   }

   node = find_node(rxml_root_node(xml), "games");
   node = node ? find_node(node->children, "game") : NULL;
   for (; node; node = find_node(node->next, "game"))
   {
      const char *name = rxml_node_attrib(node, "name");
      rxml_node_t *track;
      if (!name || strcmp(name, game->name))
         continue;
      for (track = find_node(node->children, "track"); track;
            track = find_node(track->next, "track"))
         load_track(track, xml_path, game->name);
   }
   rxml_free_document(xml);
}
