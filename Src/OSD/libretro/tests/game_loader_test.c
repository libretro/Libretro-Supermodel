/*
 * Tests of finding out which game an archive has and of putting its ROMs together
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "GameLoader.h"
#include "Model3/DriveBoard/DriveBoard.h"
#include "Sound/MPEG/MpegAudio.h"

static const char xml[] =
   "<?xml version=\"1.0\"?>\n<!-- games -->\n<games>\n"
   " <game name=\"base\">\n"
   "  <identity><title>One &amp; Two</title><year>1997</year></identity>\n"
   "  <hardware><stepping>1.5</stepping><mpeg_board>DSB1</mpeg_board><audio>Mono</audio>\n"
   "   <encryption_key>0x12345678</encryption_key><netboard>true</netboard>\n"
   "   <drive_board>Wheel</drive_board>\n"
   "   <inputs><input type=\"common\" /><input type=\"vehicle\" /></inputs></hardware>\n"
   "  <roms>\n"
   "   <region name=\"code\" stride=\"4\" chunk_size=\"2\" byte_swap=\"true\">\n"
   "    <file offset=\"0\" name=\"code0\" crc32=\"0x00000010\" />\n"
   "    <file offset=\"2\" name=\"code1\" crc32=\"0x00000011\" />\n"
   "   </region>\n"
   "   <region name=\"layout\" stride=\"4\" chunk_size=\"4\" byte_layout=\"3210\">\n"
   "    <file offset=\"0x4\" name=\"Layout\" />\n"
   "   </region>\n"
   "   <region name=\"extra\" stride=\"1\" chunk_size=\"1\" required=\"false\">\n"
   "    <file offset=\"0\" name=\"extra\" crc32=\"0x00000013\" />\n"
   "   </region>\n"
   "  </roms>\n"
   " </game>\n"
   " <game name=\"variant\" parent=\"base\">\n"
   "  <hardware><stepping>1.5</stepping></hardware>\n"
   "  <roms>\n"
   "   <patches><patch region=\"code\" bits=\"16\" offset=\"0x2\" value=\"0xABCD\" />\n"
   "    <patch region=\"code\" bits=\"32\" offset=\"0xFFFFFFFE\" value=\"0\" /></patches>\n"
   "   <region name=\"code\" stride=\"4\" chunk_size=\"2\" byte_swap=\"true\">\n"
   "    <file offset=\"2\" name=\"code1\" crc32=\"0x00000021\" />\n"
   "   </region>\n"
   "  </roms>\n"
   " </game>\n"
   /* one whose region takes the place of the parent's, and that has not all of them */
   " <game name=\"other\" parent=\"base\">\n"
   "  <roms><region name=\"code\" stride=\"1\" chunk_size=\"1\" merge=\"false\"><file offset=\"0\" name=\"own\" crc32=\"0x31\"/></region>\n"
   "  <region name=\"layout\" stride=\"4\" chunk_size=\"4\" merge=\"false\"/>\n"
   "  <patches><patchset name=\"a\"><patch region=\"code\" bits=\"8\" offset=\"0\" value=\"0x41\"/></patchset>\n"
   "  <patchset name=\"b\"><patch region=\"code\" bits=\"16\" offset=\"1\" expect=\"0x574E\" value=\"0x4243\"/></patchset>\n"
   "  <patchset name=\"c\"><patch region=\"code\" bits=\"8\" offset=\"1\" value=\"0x44\"/><patch region=\"code\" bits=\"8\" offset=\"2\" expect=\"0\" value=\"0x45\"/></patchset>\n"
   "  <patchset name=\"d\"><patch region=\"code\" bits=\"8\" offset=\"3\" expect=\"0\" value=\"0\"/></patchset>\n"
   "  </patches></roms></game>\n"
   /* one that an older dump, which a patch corrects, will do for as well */
   " <game name=\"repaired\">\n"
   "  <roms><patches><patch region=\"program\" bits=\"8\" offset=\"1\" value=\"0x6F\"/></patches>\n"
   "  <region name=\"program\" stride=\"1\" chunk_size=\"1\"><file offset=\"0\" name=\"program\" crc32=\"0x41\" damaged_crc32=\"0x42\"/></region>\n"
   "  </roms></game>\n"
   "</games>\n";

struct test_file
{
   const char *name;
   const char *data;
   uint32_t    crc32;
};

static const struct test_file code0   = { "code0", "abcdefgh", 0x10 };
static const struct test_file code1   = { "code1", "01234567", 0x11 };
static const struct test_file layout  = { "LAYOUT", "ABCDEFGH", 0x12 };
static const struct test_file extra   = { "extra", "xyz", 0x13 };
static const struct test_file variant = { "code1", "stuvwxyz", 0x21 };

static const struct test_file own     = { "own", "OWN", 0x31 };

static const struct test_file good    = { "program", "good", 0x41 };
static const struct test_file damaged = { "program", "gxod", 0x42 };

static unsigned failures;
static unsigned tracks;

static void check(bool passed, const char *what, int line)
{
   if (passed)
      return;
   printf("line %d: %s\n", line, what);
   failures++;
}

#define CHECK(x) check(x, #x, __LINE__)

void mpeg_audio_clear_custom_tracks(void)
{
   tracks = 0;
}

enum mpeg_audio_custom_track mpeg_audio_add_custom_track(uint32_t rom_offset,
      const char *path, size_t file_offset)
{
   CHECK(rom_offset == 0x1000 && !strcmp(path, "a.mp3") && file_offset == 16);
   tracks++;
   return MPEG_AUDIO_TRACK_ADDED;
}

static void put(FILE *file, uint32_t value, unsigned bytes)
{
   for (; bytes--; value >>= 8)
      fputc((int)(value & 0xFF), file);
}

static void put_header(FILE *file, const struct test_file *entry)
{
   const uint32_t size = (uint32_t)strlen(entry->data);
   put(file, 20, 2);
   put(file, 0, 8);              /* stored */
   put(file, entry->crc32, 4);
   put(file, size, 4);
   put(file, size, 4);
   put(file, (uint32_t)strlen(entry->name), 2);
   put(file, 0, 2);
}

/* An archive of the files, whose CRCs are not those of what is in them */
static void write_zip(const char *path, const struct test_file *const *files)
{
   FILE *file = fopen(path, "wb");
   uint32_t offsets[8];
   uint32_t directory;
   uint32_t end;
   unsigned count;
   unsigned i;

   if (!file)
      exit(1);
   for (count = 0; files[count]; count++)
   {
      offsets[count] = (uint32_t)ftell(file);
      put(file, 0x04034B50, 4);
      put_header(file, files[count]);
      fputs(files[count]->name, file);
      fputs(files[count]->data, file);
   }
   directory = (uint32_t)ftell(file);
   for (i = 0; i < count; i++)
   {
      put(file, 0x02014B50, 4);
      put(file, 20, 2);
      put_header(file, files[i]);
      put(file, 0, 10);
      put(file, offsets[i], 4);
      fputs(files[i]->name, file);
   }
   end = (uint32_t)ftell(file);
   put(file, 0x06054B50, 4);
   put(file, 0, 4);
   put(file, count, 2);
   put(file, count, 2);
   put(file, end - directory, 4);
   put(file, directory, 4);
   put(file, 0, 2);
   fclose(file);
}

static rom_set_t *open_set(game_t *game, const char *path)
{
   char *text = (char*)malloc(sizeof(xml));
   if (!text)
      exit(1);
   memcpy(text, xml, sizeof(xml));
   return rom_set_open(game, text, sizeof(xml) - 1, "test.xml", path);
}

static bool region_is(rom_set_t *set, const char *region, size_t capacity,
      const char *data, size_t size)
{
   uint8_t buffer[32];
   size_t i;
   memset(buffer, 0, sizeof(buffer));
   if (!rom_set_read_region(set, region, buffer, capacity) || memcmp(buffer, data, size))
      return false;
   for (i = size; i < sizeof(buffer); i++)
      if (buffer[i])
         return false;
   return true;
}

int main(void)
{
   static const struct test_file *const base_files[]    = { &code0, &code1, &layout, &extra, NULL };
   static const struct test_file *const no_extra[]      = { &code0, &code1, &layout, NULL };
   static const struct test_file *const incomplete[]    = { &code0, &layout, &extra, NULL };
   static const struct test_file *const variant_files[] = { &variant, NULL };
   /* two files of one name, the CRC says which it is */
   static const struct test_file *const both[]          = { &code1, &code0, &layout, &variant, NULL };
   static const struct test_file *const own_files[]     = { &own, NULL };
   static const struct test_file *const all_files[]     = { &code0, &code1, &layout, &extra, &variant, &own, NULL };
   static const struct test_file *const good_files[]    = { &good, NULL };
   static const struct test_file *const damaged_files[] = { &damaged, NULL };
   static const char music[] =
      "<games><game name=\"other\"><track mpeg_rom_start_offset=\"0\" filepath=\"b\"/></game>"
      "<game name=\"base\"><track filepath=\"c\"/>"
      "<track mpeg_rom_start_offset=\"0x1000\" file_start_offset=\"16\" filepath=\"a.mp3\"/></game></games>";
   game_t game;
   rom_set_t *set;
   FILE *file;

   write_zip("test_any.zip", base_files);
   set = open_set(&game, "test_any.zip");
   CHECK(set != NULL);
   CHECK(!strcmp(game.name, "base") && !*game.parent);
   CHECK(!strcmp(game.title, "One & Two") && !strcmp(game.manufacturer, "Unknown"));
   CHECK(game.year == 1997 && !strcmp(game.stepping, "1.5") && !strcmp(game.mpeg_board, "DSB1"));
   CHECK(game.audio == GAME_AUDIO_MONO && game.encryption_key == 0x12345678);
   CHECK(game.netboard_present && game.drive_board == DRIVE_BOARD_TYPE_WHEEL);
   CHECK(game.inputs == (GAME_INPUT_COMMON | GAME_INPUT_VEHICLE));
   if (set)
   {
      CHECK(rom_set_region_size(set, "code") == 16);
      CHECK(rom_set_region_size(set, "layout") == 12);
      CHECK(rom_set_region_size(set, "none") == 0);
      CHECK(region_is(set, "code", 32, "ba10dc32fe54hg76", 16));
      CHECK(region_is(set, "code", 6, "ba10dc", 6));
      CHECK(region_is(set, "layout", 32, "\0\0\0\0DCBAHGFE", 12));
      /* as much of a chunk as there is room for, and only whole strides in order */
      CHECK(region_is(set, "layout", 10, "\0\0\0\0DCBAEF", 10));
      CHECK(region_is(set, "extra", 32, "xyz", 3));
      CHECK(region_is(set, "none", 32, "", 0));
   }
   rom_set_close(set);

   write_zip("test_any.zip", own_files);
   write_zip("base.zip", base_files);
   set = open_set(&game, "test_any.zip");
   CHECK(set && !strcmp(game.name, "other"));
   if (set)
   {
      CHECK(rom_set_region_size(set, "code") == 3 && !rom_set_region_size(set, "layout"));
      CHECK(region_is(set, "code", 32, "OWN", 3));
      /* Patches that can be chosen, and what does not find the ROM that it is for */
      CHECK(!rom_set_choose_patches(set, "e", true));
      CHECK(rom_set_choose_patches(set, "a", true));
      CHECK(region_is(set, "code", 32, "AWN", 3));
      CHECK(rom_set_choose_patches(set, "c", true) && rom_set_choose_patches(set, "d", true));
      CHECK(region_is(set, "code", 32, "AWN", 3));
      CHECK(rom_set_choose_patches(set, "a", false) && rom_set_choose_patches(set, "b", true));
      CHECK(region_is(set, "code", 32, "OBC", 3));
      CHECK(!rom_set_region_size(set, "extra"));   /* nothing that it needs is the parent's */
   }
   rom_set_close(set);

   /* One with all of them is for the game that it has the name of */
   write_zip("base.zip", all_files);
   set = open_set(&game, "base.zip");
   CHECK(set && !strcmp(game.name, "base"));
   rom_set_close(set);
   remove("base.zip");
   write_zip("Variant.zip", all_files);
   set = open_set(&game, "Variant.zip");
   CHECK(set && !strcmp(game.name, "variant"));
   rom_set_close(set);
   remove("Variant.zip");

   write_zip("test_any.zip", no_extra);
   set = open_set(&game, "test_any.zip");
   CHECK(set && !rom_set_region_size(set, "extra"));
   rom_set_close(set);

   write_zip("test_any.zip", incomplete);
   set = open_set(&game, "test_any.zip");
   CHECK(!set && !*game.name);
   rom_set_close(set);

   /* A variant alone needs its parent's archive next to it */
   write_zip("test_any.zip", variant_files);
   remove("base.zip");
   set = open_set(&game, "test_any.zip");
   CHECK(!set);
   rom_set_close(set);
   write_zip("base.zip", base_files);
   set = open_set(&game, "test_any.zip");
   CHECK(set && !strcmp(game.name, "variant") && !strcmp(game.parent, "base"));
   if (set)
   {
      CHECK(region_is(set, "code", 32, "ba\xAB\xCD" "dcvufexwhgzy", 16));
      CHECK(region_is(set, "extra", 32, "xyz", 3));
   }
   rom_set_close(set);

   write_zip("test_any.zip", both);
   set = open_set(&game, "test_any.zip");
   CHECK(set && !strcmp(game.name, "variant"));
   if (set)
      CHECK(region_is(set, "code", 32, "ba\xAB\xCD" "dcvufexwhgzy", 16));
   rom_set_close(set);

   write_zip("test_any.zip", good_files);
   set = open_set(&game, "test_any.zip");
   CHECK(set && !strcmp(game.name, "repaired") && region_is(set, "program", 32, "good", 4));
   rom_set_close(set);
   write_zip("test_any.zip", damaged_files);
   set = open_set(&game, "test_any.zip");
   CHECK(set && !strcmp(game.name, "repaired") && region_is(set, "program", 32, "good", 4));
   rom_set_close(set);

   file = fopen("test_any.xml", "wb");
   if (!file)
      return 1;
   fputs(music, file);
   fclose(file);
   memset(&game, 0, sizeof(game));
   strcpy(game.name, "base");
   load_custom_music("test_any.xml", &game);
   CHECK(!tracks);
   strcpy(game.mpeg_board, "DSB1");
   load_custom_music("test_any.xml", &game);
   CHECK(tracks == 1);

   remove("test_any.xml");
   remove("test_any.zip");
   remove("base.zip");
   printf(failures ? "%u failures\n" : "game loader: ok\n", failures);
   return failures != 0;
}
