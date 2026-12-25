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
#include <file/file_path.h>
#include <formats/rxml.h>
#include <retro_miscellaneous.h>
#include <streams/file_stream.h>

#include "GameLoader.h"
#include "Model3/DriveBoard/DriveBoard.h"
#include "OSD/Logger.h"
#include "Pkgs/unzip.h"
#include "Sound/MPEG/MpegAudio.h"
#include "Util/Config.h"

#define NONE         (-1)
#define MAX_ZIPS     2          /* a game's and its parent's */
#define COPY_SIZE    0x10000
#define MAX_LAYOUT   8

/* A file of a region. Everything the XML names is a pointer into the document. */
struct rom_file
{
   const char *name;
   uint32_t    offset;
   uint32_t    crc32;
   int         next;            /* of the region's, or NONE */
   bool        has_crc32;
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
   bool        required;
};

struct rom_patch
{
   const char *region;
   uint64_t    value;           /* big endian */
   uint32_t    offset;
   unsigned    bits;
   int         next;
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

struct zipped_file
{
   char          *name;
   unz64_file_pos pos;
   size_t         size;
   unsigned       zip;
   unsigned       order;
   uint32_t       crc32;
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
   unzFile                 zips[MAX_ZIPS];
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

static voidpf ZCALLBACK zip_open(voidpf opaque, const void *path, int mode)
{
   (void)opaque;
   (void)mode;
   return filestream_open((const char*)path, RETRO_VFS_FILE_ACCESS_READ,
         RETRO_VFS_FILE_ACCESS_HINT_NONE);
}

static uLong ZCALLBACK zip_read(voidpf opaque, voidpf stream, void *data, uLong size)
{
   const int64_t count = filestream_read((RFILE*)stream, data, (int64_t)size);
   (void)opaque;
   return count < 0 ? 0 : (uLong)count;
}

static uLong ZCALLBACK zip_write(voidpf opaque, voidpf stream, const void *data, uLong size)
{
   (void)opaque;
   (void)stream;
   (void)data;
   (void)size;
   return 0;
}

static ZPOS64_T ZCALLBACK zip_tell(voidpf opaque, voidpf stream)
{
   (void)opaque;
   return (ZPOS64_T)filestream_tell((RFILE*)stream);
}

static long ZCALLBACK zip_seek(voidpf opaque, voidpf stream, ZPOS64_T offset, int origin)
{
   int position = RETRO_VFS_SEEK_POSITION_START;
   (void)opaque;
   if (origin == ZLIB_FILEFUNC_SEEK_CUR)
      position = RETRO_VFS_SEEK_POSITION_CURRENT;
   else if (origin == ZLIB_FILEFUNC_SEEK_END)
      position = RETRO_VFS_SEEK_POSITION_END;
   return filestream_seek((RFILE*)stream, (int64_t)offset, position) < 0 ? -1 : 0;
}

static int ZCALLBACK zip_close(voidpf opaque, voidpf stream)
{
   (void)opaque;
   return filestream_close((RFILE*)stream);
}

static int ZCALLBACK zip_error(voidpf opaque, voidpf stream)
{
   (void)opaque;
   (void)stream;
   return 0;
}

static int compare_zipped(const void *a, const void *b)
{
   const struct zipped_file *x = (const struct zipped_file*)a;
   const struct zipped_file *y = (const struct zipped_file*)b;
   if (x->crc32 != y->crc32)
      return x->crc32 < y->crc32 ? -1 : 1;
   return x->order < y->order ? -1 : x->order > y->order;
}

/* Opens the archive of the next path and adds what is in it to what there is */
static bool open_zip(rom_set_t *set)
{
   zlib_filefunc64_def io;
   const unsigned zip = set->num_zips;
   const char *path   = set->zip_paths[zip];
   unzFile handle;
   int result;

   io.zopen64_file = zip_open;
   io.zread_file   = zip_read;
   io.zwrite_file  = zip_write;
   io.ztell64_file = zip_tell;
   io.zseek64_file = zip_seek;
   io.zclose_file  = zip_close;
   io.zerror_file  = zip_error;
   io.opaque       = NULL;

   handle = unzOpen2_64(path, &io);
   if (!handle)
   {
      ErrorLog("Could not open '%s'.", path);
      return false;
   }
   set->zips[zip] = handle;
   set->num_zips++;

   for (result = unzGoToFirstFile(handle); result == UNZ_OK; result = unzGoToNextFile(handle))
   {
      unz_file_info64 info;
      char name[256];
      struct zipped_file *file;
      size_t length;
      int index;

      if (unzGetCurrentFileInfo64(handle, &info, name, sizeof(name) - 1,
               NULL, 0, NULL, 0) != UNZ_OK)
         continue;
      name[sizeof(name) - 1] = '\0';
      index       = array_add(&set->zipped_array, sizeof(*set->zipped));
      set->zipped = (struct zipped_file*)set->zipped_array.data;
      if (index == NONE)
         return false;
      file        = &set->zipped[index];
      length      = strlen(name) + 1;
      file->zip   = zip;
      file->order = (unsigned)index;
      file->size  = (size_t)info.uncompressed_size;
      file->crc32 = (uint32_t)info.crc;
      file->name  = (char*)malloc(length);
      if (!file->name)
         return false;
      memcpy(file->name, name, length);
      if (unzGetFilePos64(handle, &file->pos) != UNZ_OK)
         return false;
   }
   if (result != UNZ_END_OF_LIST_OF_FILE)
   {
      ErrorLog("Unable to read the contents of '%s' (code 0x%x).", path, result);
      return false;
   }

   qsort(set->zipped, set->zipped_array.count, sizeof(*set->zipped), compare_zipped);
   InfoLog("Opened %s.", path);
   return true;
}

/* The file in the archives by its CRC, or by its name if there is no CRC */
static const struct zipped_file *find_zipped(const rom_set_t *set, const struct rom_file *file)
{
   size_t i;
   if (file->has_crc32)
   {
      /* the last of those with the CRC */
      size_t first = 0;
      size_t end   = set->zipped_array.count;
      while (first < end)
      {
         const size_t middle = first + (end - first) / 2;
         if (set->zipped[middle].crc32 <= file->crc32)
            first = middle + 1;
         else
            end   = middle;
      }
      return first && set->zipped[first - 1].crc32 == file->crc32
         ? &set->zipped[first - 1] : NULL;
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
   { "joystick1",       GAME_INPUT_JOYSTICK1 },
   { "joystick2",       GAME_INPUT_JOYSTICK2 },
   { "fighting",        GAME_INPUT_FIGHTING },
   { "vr4",             GAME_INPUT_VR4 },
   { "viewchange",      GAME_INPUT_VIEWCHANGE },
   { "shift4",          GAME_INPUT_SHIFT4 },
   { "shiftupdown",     GAME_INPUT_SHIFTUPDOWN },
   { "handbrake",       GAME_INPUT_HANDBRAKE },
   { "harley",          GAME_INPUT_HARLEY },
   { "gun1",            GAME_INPUT_GUN1 },
   { "gun2",            GAME_INPUT_GUN2 },
   { "analog_joystick", GAME_INPUT_ANALOG_JOYSTICK },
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
   region->stride      = stride;
   region->chunk_size  = chunk_size;
   return index;
}

static void read_files(rom_set_t *set, int region, rxml_node_t *node)
{
   node = find_node(node->children, "file");
   for (; node; node = find_node(node->next, "file"))
   {
      const char *crc32 = rxml_node_attrib(node, "crc32");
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
      append_file(set, region, index);
   }
}

static void read_patches(rom_set_t *set, int game, rxml_node_t *node)
{
   for (node = node->children; node; node = node->next)
   {
      struct rom_patch *patch;
      unsigned bits;
      int index;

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
            read_patches(set, game, child);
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
            if (set->regions[region].first_file == NONE)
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
      const int merged = copy_region(set, region);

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
      if (find_region(set, game->first_merged, set->regions[region].name) == NONE)
      {
         const int merged = copy_region(set, region);
         if (merged == NONE)
            return;
         append_region(set, &game->first_merged, merged);
      }
   }
}

static int compare_games(const void *a, const void *b)
{
   return strcmp(((const struct game_definition*)a)->info.name,
         ((const struct game_definition*)b)->info.name);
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
   qsort(set->games, set->game_array.count, sizeof(*set->games), compare_games);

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
 * First choice is a variant that is there with all it needs of its parent, then
 * one whose parent has to be opened too, then any other game. NONE if there is
 * no game.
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
      ErrorLog("No complete Model 3 games found in '%s'.", zip_path);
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

/* Reads a file of the archives to where its chunks go */
static bool read_file(rom_set_t *set, const struct rom_region *region,
      const struct rom_file *file, uint8_t *dest, size_t capacity)
{
   const struct zipped_file *zipped = find_zipped(set, file);
   const char *zip_path             = set->zip_paths[zipped->zip];
   const unzFile zip                = set->zips[zipped->zip];
   const size_t chunk_size          = region->chunk_size;
   const size_t stride              = region->stride;
   size_t offset                    = file->offset;
   size_t left                      = zipped->size;
   bool complete                    = true;
   unz64_file_pos pos               = zipped->pos;

   if (unzGoToFilePos64(zip, &pos) != UNZ_OK || unzOpenCurrentFile(zip) != UNZ_OK)
   {
      ErrorLog("Unable to read '%s' from '%s'. Is zip file corrupt?", zipped->name, zip_path);
      return false;
   }

   if (chunk_size == stride)
   {
      if (offset > capacity)
         left = 0;
      else if (left > capacity - offset)
         left = capacity - offset;
      complete = unzReadCurrentFile(zip, dest + offset, (unsigned)left) == (int)left;
   }
   else
   {
      const size_t buffer_size = COPY_SIZE / chunk_size * chunk_size;
      uint8_t *buffer          = (uint8_t*)malloc(buffer_size);
      complete                 = buffer != NULL;
      while (complete && left)
      {
         const size_t size = left < buffer_size ? left : buffer_size;
         const uint8_t *src = buffer;
         const uint8_t *end = buffer + size;
         complete           = unzReadCurrentFile(zip, buffer, (unsigned)size) == (int)size;
         if (!complete)
            break;
         left -= size;
         if (chunk_size == 2)
         {
            for (; src < end && offset + 2 <= capacity; src += 2, offset += stride)
            {
               dest[offset]     = src[0];
               dest[offset + 1] = src[1];
            }
         }
         else
         {
            for (; src < end && offset + chunk_size <= capacity;
                  src += chunk_size, offset += stride)
               memcpy(dest + offset, src, chunk_size);
         }
      }
      free(buffer);
   }

   if (!complete)
      ErrorLog("Unable to read '%s' from '%s'. Is zip file corrupt?", zipped->name, zip_path);
   if (unzCloseCurrentFile(zip) == UNZ_CRCERROR)
      ErrorLog("CRC error reading '%s' from '%s'. File may be corrupt.", zipped->name, zip_path);
   return complete;
}

/* Puts the bytes of each stride in the order of the layout */
static bool apply_layout(const struct rom_region *region, uint8_t *data, size_t size)
{
   const size_t stride = region->byte_layout ? region->stride : 2;
   uint8_t from[MAX_LAYOUT];
   unsigned used = 0;
   size_t offset;
   size_t i;

   if (region->byte_swap)
   {
      /* a region of single bytes is of half-words all the same */
      if (region->stride > 1 && (region->stride & 1))
      {
         ErrorLog("Region '%s' has an odd stride, so its bytes can't be swapped.", region->name);
         return false;
      }
      for (offset = 0; offset + 2 <= size; offset += 2)
      {
         const uint8_t first = data[offset];
         data[offset]        = data[offset + 1];
         data[offset + 1]    = first;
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
      from[i] = (uint8_t)(region->byte_layout[i] - '0');
      used   |= 1u << from[i];
   }
   if (used != (1u << stride) - 1)
   {
      ErrorLog("Byte layout of '%s' region must specify all byte offsets exactly once.",
            region->name);
      return false;
   }

   for (offset = 0; offset + stride <= size; offset += stride)
   {
      uint8_t bytes[MAX_LAYOUT];
      memcpy(bytes, data + offset, stride);
      for (i = 0; i < stride; i++)
         data[offset + i] = bytes[from[i]];
   }
   return true;
}

static void apply_patches(const rom_set_t *set, const char *region, uint8_t *data,
      size_t capacity)
{
   int index;
   for (index = set->first_patch; index != NONE; index = set->patches[index].next)
   {
      const struct rom_patch *patch = &set->patches[index];
      const unsigned bytes          = patch->bits / 8;
      uint64_t value                = patch->value;
      unsigned i;

      if (strcmp(patch->region, region))
         continue;
      if (capacity < bytes || patch->offset > capacity - bytes)
      {
         ErrorLog("Ignored ROM patch to offset 0x%x in region 0x%x bytes long.",
               patch->offset, (unsigned)capacity);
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
   bool complete = true;
   int file;

   if (index == NONE || !set->regions[index].size)
      return true;
   region = &set->regions[index];
   size   = region->size < capacity ? region->size : capacity;

   for (file = region->first_file; complete && file != NONE; file = set->files[file].next)
      complete = read_file(set, region, &set->files[file], dest, size);
   if (complete)
      complete = apply_layout(region, dest, size);
   if (complete)
   {
      apply_patches(set, name, dest, capacity);
      return true;
   }

   region->size = 0;
   memset(dest, 0, size);
   if (!region->required)
      ErrorLog("Optional ROM region '%s' could not be loaded.", name);
   return !region->required;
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
      unzClose(set->zips[i]);
   for (i = 0; i < set->zipped_array.count; i++)
      free(set->zipped[i].name);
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
