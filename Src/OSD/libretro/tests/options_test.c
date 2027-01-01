/* The core options, as the frontend gets them, and the settings in the NVRAM of
 * every game. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <compat/strl.h>
#include <retro_miscellaneous.h>

#include "Graphics/RHI/rhi.h"
#include "libretro_cbs.h"
#include "libretroOptions.h"
#include "Model2/Model2Comm.h"
#include "net_link.h"
#include "net_packet.h"
#include "nvram_model2.h"
#include "nvram_namco22.h"
#include "nvram_settings.h"

static unsigned failures;
#define CHECK(what) do { if (!(what)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #what); failures++; } } while (0)

/* What the options need of the rest of the core */
const rhi_backend_t *g_rhi;
retro_environment_t environ_cb;
static unsigned cabinets = 1, cabinet_index;
unsigned net_link_cabinets(void) { return cabinets; }
unsigned net_link_index(void)    { return cabinet_index; }
static bool packet_active;
bool net_packet_active(void)       { return packet_active; }
uint16_t net_packet_local_id(void) { return 2; }
const char *model1_comm_family(const char *name, const char *parent)
{
   return !strcmp(name, "vr") || !strcmp(parent, "vr") ? "vr" : NULL;
}

const char *model2_comm_family(const char *name, const char *parent)
{
   return !strcmp(name, "daytona") || !strcmp(parent, "daytona") ? "daytona" : NULL;
}

const char *system32_comm_family(const char *name, const char *parent)
{
   return !strcmp(name, "radr") || !strcmp(parent, "radr") ? "radr" : NULL;
}

const char *namco22_link_family(const char *name, const char *parent)
{
   return !strcmp(name, "raverace") || !strcmp(parent, "raverace") ? "raverace" : NULL;
}

#define MAX_SHOWN 512
static const struct retro_core_option_v2_definition *options;
static signed char shown[MAX_SHOWN];
static const char *set_key, *set_value;
static unsigned version = 2;
static unsigned old_options;

static int find_option(const char *key)
{
   int i;
   for (i = 0; options[i].key; i++)
      if (!strcmp(options[i].key, key))
         return i;
   return -1;
}

static bool environment(unsigned command, void *data)
{
   switch (command)
   {
      case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
         *(unsigned *)data = version;
         return true;
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
         options = ((const struct retro_core_options_v2 *)data)->definitions;
         memset(shown, -1, sizeof(shown));
         return true;
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
      {
         const struct retro_core_option_definition *d = (const struct retro_core_option_definition *)data;
         for (old_options = 0; d[old_options].key; old_options++)
            CHECK(!strcmp(d[old_options].default_value, options[old_options].default_value));
         return true;
      }
      case RETRO_ENVIRONMENT_SET_VARIABLES:
      {
         const struct retro_variable *v = (const struct retro_variable *)data;
         for (old_options = 0; v[old_options].key; old_options++)
         {
            const char *values = strstr(v[old_options].value, "; ");
            const size_t length = strlen(options[old_options].default_value);
            CHECK(values && !strncmp(values + 2, options[old_options].default_value, length)
                  && (values[2 + length] == '|' || !values[2 + length]));
         }
         return true;
      }
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
      {
         const struct retro_core_option_display *d = (const struct retro_core_option_display *)data;
         const int i = find_option(d->key);
         CHECK(i >= 0);
         if (i >= 0)
            shown[i] = d->visible;
         return true;
      }
      case RETRO_ENVIRONMENT_GET_VARIABLE:
      {
         struct retro_variable *v = (struct retro_variable *)data;
         if (!set_key || strcmp(v->key, set_key))
            return false;
         v->value = set_value;
         return true;
      }
      default:
         return false;
   }
}

static int is_shown(const char *key)
{
   const int i = find_option(key);
   return i < 0 ? -2 : shown[i];
}

static void set_game(game_t *game, const char *name)
{
   unsigned i;

   memset(game, 0, sizeof(*game));
   strlcpy(game->name, name, sizeof(game->name));
   for (i = 0; i < nvram_game_count; i++)
      if (!strcmp(name, nvram_games[i].name) && nvram_games[i].parent)
         strlcpy(game->parent, nvram_games[i].parent, sizeof(game->parent));
}

static void test_definitions(void)
{
   unsigned i, k, v, count;

   environ_cb = environment;
   options_register();
   for (count = 0; options[count].key; count++);
   CHECK(count > 200 && count < MAX_SHOWN);
   /* The last one is there, so there was room for all */
   for (i = 0; i < nvram_game_count; i++)
   {
      game_t game;

      set_game(&game, nvram_games[i].name);
      for (k = 0; k < NVRAM_SETTINGS; k++)
      {
         char key[128];

         if (!nvram_setting_find(&game, (enum nvram_setting)k) || !nvram_games[i].defaults[k])
            continue;
         CHECK(nvram_setting_has(&game, (enum nvram_setting)k, nvram_games[i].defaults[k]));
         sprintf(key, "supermodel_nvram_%s_%s", game.name, nvram_setting_suffix((enum nvram_setting)k));
         CHECK(find_option(key) >= 0);
      }
   }
   for (i = 0; i < count; i++)
   {
      bool has_default = false;

      CHECK(*options[i].key && options[i].desc && *options[i].desc && options[i].info && options[i].category_key);
      CHECK(find_option(options[i].key) == (int)i);
      for (v = 0; options[i].values[v].value; v++)
      {
         CHECK(*options[i].values[v].value);
         CHECK(!options[i].values[v].label || *options[i].values[v].label);
         has_default |= !strcmp(options[i].values[v].value, options[i].default_value);
      }
      CHECK(has_default);
   }
   CHECK(find_option("supermodel_link_cable") > 0);

   for (version = 0; version < 2; version++)
   {
      old_options = 0;
      options_register();
      CHECK(old_options == count);
   }
   options_deinit();
   version = 2;
}

static void test_game_options(void)
{
   game_t game;

   options_register();
   options_set_game(NULL);
   options_update_visibility();
   CHECK(options_visibility_changed() && !options_visibility_changed());
   CHECK(is_shown("supermodel_network_cabinets_unsupported") == 1);
   CHECK(is_shown("supermodel_network_cabinets_scud") == 0);
   CHECK(options_cabinets() == 1 && !options_link_role() && !options_nvram_value(NVRAM_COUNTRY));

   set_game(&game, "scud");
   options_set_game(&game);
   options_update_visibility();
   CHECK(options_visibility_changed());
   CHECK(is_shown("supermodel_network_cabinets_unsupported") == 0);
   CHECK(is_shown("supermodel_network_cabinets_scud") == 1);
   CHECK(is_shown("supermodel_network_cabinets_scudplus") == 0);
   CHECK(is_shown("supermodel_nvram_scud_country") == 0);
   CHECK(is_shown("supermodel_offscreen_reload_shortcut") == 0);
   CHECK(is_shown("supermodel_debug_menu") == 0 && is_shown("supermodel_forest_course") == 0);
   set_game(&game, "srally2");
   options_set_game(&game);
   options_update_visibility();
   CHECK(is_shown("supermodel_debug_menu") == 0 && is_shown("supermodel_forest_course") == 1);
   set_game(&game, "scud");
   options_set_game(&game);
   options_update_visibility();
   options_visibility_changed();
   CHECK(is_shown("supermodel_debug_menu") == 0 && is_shown("supermodel_forest_course") == 0);
   CHECK(is_shown("supermodel_link_cable") == -1);
   CHECK(!strcmp(options_nvram_value(NVRAM_COUNTRY), "export"));
   options_update_visibility();
   CHECK(!options_visibility_changed());

   /* The link settings belong to the role while there is one */
   set_key   = "supermodel_nvram_settings";
   set_value = "enabled";
   options_update_visibility();
   CHECK(is_shown("supermodel_nvram_scud_country") == 1);
   CHECK(is_shown("supermodel_nvram_scud_link_mode") == 0);

   set_key   = "supermodel_network_cabinets_scud";
   set_value = "4";
   CHECK(options_cabinets() == 4);
   set_value = "9";
   CHECK(options_cabinets() == 1);

   /* The variants of a game of the Model 2 share theirs, and have no role in the NVRAM */
   memset(&game, 0, sizeof(game));
   strlcpy(game.name, "daytona93", sizeof(game.name));
   strlcpy(game.parent, "daytona", sizeof(game.parent));
   options_set_game(&game);
   CHECK(options_max_cabinets() == 8 && options_cabinets() == 1);
   set_key   = "supermodel_network_cabinets_daytona";
   set_value = "2";
   CHECK(options_cabinets() == 2 && !options_link_role());
   set_game(&game, "scud");
   options_set_game(&game);

   /* In a session the consoles' order goes before the option */
   set_key       = NULL;
   cabinets      = 3;
   cabinet_index = 1;
   options_read();
   CHECK(options_cabinets() == 3);
   CHECK(!strcmp(options_link_role(), "2"));
   g_options.link_cable = false;
   CHECK(options_cabinets() == 1 && !strcmp(options_link_role(), "0"));
   cabinets = 1;
   options_set_game(NULL);
}

/* Every value of every setting can be written over what the game starts with, and is
 * the same the second time */
static void test_nvram(void)
{
   static uint8_t backup_ram[NVRAM_BACKUP_RAM_SIZE];
   unsigned i, k, v;

   for (i = 0; i < nvram_game_count; i++)
   {
      const uint16_t *factory = nvram_factory_eeprom(nvram_games[i].name);
      uint16_t eeprom[NVRAM_EEPROM_WORDS];
      nvram_selection_t selection;
      game_t game;

      set_game(&game, nvram_games[i].name);
      if (!factory)
         continue;
      memcpy(eeprom, factory, sizeof(eeprom));
      memset(&selection, 0, sizeof(selection));
      CHECK(nvram_apply(&game, eeprom, backup_ram, &selection) == NVRAM_UNCHANGED);
      CHECK(!memcmp(eeprom, factory, sizeof(eeprom)));
      for (k = 0; k < NVRAM_SETTINGS; k++)
      {
         const nvram_setting_info_t *info = nvram_setting_find(&game, (enum nvram_setting)k);

         for (v = 0; info && v < info->count; v++)
         {
            memset(&selection, 0, sizeof(selection));
            selection.values[k] = info->values[v].key;
            CHECK(nvram_apply(&game, eeprom, backup_ram, &selection) >= NVRAM_UNCHANGED);
            CHECK(nvram_apply(&game, eeprom, backup_ram, &selection) == NVRAM_UNCHANGED);
         }
      }
      if (nvram_link_roles(&game))
      {
         memset(&selection, 0, sizeof(selection));
         CHECK(nvram_link_select(&game, "0", &selection) && nvram_link_select(&game, "1", &selection)
               && nvram_link_select(&game, "2", &selection) && !nvram_link_select(&game, "17", &selection));
         CHECK(nvram_link_select(&game, "r", &selection) == nvram_link_has_relay(&game));
      }
      eeprom[0] ^= 1;
      memset(&selection, 0, sizeof(selection));
      selection.calibrate = true;
      CHECK(nvram_apply(&game, eeprom, backup_ram, &selection) ==
            (!strcmp(game.parent, "vf3") || !strcmp(game.name, "vf3") || !strncmp(game.name, "fvipers2", 8)
             ? NVRAM_UNCHANGED : NVRAM_INVALID));
   }
}

/* NVRAM as the games have left it, and the checksum they give it with another role */
static void test_model2_roles(void)
{
   static const struct
   {
      const char *family, *role;
      unsigned cabinets, at;
      uint16_t checksum;
      uint16_t words[30];
   } samples[] =
   {
      { "indy500", "4", 4, 4, 0x7469,
         { 0x3353, 0x4132, 0x0907, 0x0000, 0x3077, 0x0000, 0x0066, 0x0000,
           0x020B, 0x0101, 0x0000, 0x0001, 0x0200, 0x0001, 0x0302, 0x0001,
           0x4000, 0xC080, 0x8040, 0x40C0, 0xC080, 0x0080 } },
      { "manxtt", "2", 2, 0, 0x7D84,
         { 0x562C, 0x0038, 0x0002, 0x0000, 0x0001, 0x0100, 0x0000, 0x0101,
           0x0101, 0x0202, 0x0202, 0x0101, 0x0101, 0x2000, 0x20E0, 0x80E0,
           0xE020, 0xFFFF, 0xFFF2, 0xFFFF, 0x0001, 0x0001, 0x0000, 0x0000,
           0x0001, 0x0001, 0x0001, 0xFFFF } },
      { "overrev", "2", 2, 4, 0x0EAB,
         { 0x3353, 0x4132, 0x4906, 0x0000, 0xEE9E, 0x0000, 0x0003, 0x0000,
           0x0000, 0x0101, 0x0001, 0x0102, 0x0000, 0x0000, 0x0000, 0xFF80,
           0x8000, 0x00FF, 0xFF80, 0x0000, 0x0202, 0x0201, 0x0301, 0x0203,
           0x0206, 0x0102, 0x0003, 0x0201, 0x0102, 0x0001 } },
      { "sgt24h", "3", 2, 4, 0x05D9,
         { 0x3353, 0x4132, 0x4906, 0x0000, 0x05D8, 0x0000, 0x0000, 0x0000,
           0xAD85, 0x0001, 0x0000, 0x0200, 0x0200, 0x0100, 0x3000, 0xD080,
           0x8048, 0x48C8, 0xC880, 0x0000 } },
      { "skisuprg", "4", 4, 4, 0xE0BE,
         { 0x3353, 0x4132, 0x1941, 0x0000, 0x3798, 0x0000, 0x0066, 0x0000,
           0x000B, 0x0102, 0x0001, 0x0101, 0x0000, 0x0A28, 0x0A0A, 0x010A,
           0x0001, 0x0101, 0x0001, 0xFF80, 0x8000, 0x00FF, 0xFF80, 0x0000 } },
      { "stcc", "8", 8, 4, 0x6DCA,
         { 0x4553, 0x4147, 0x5453, 0x6243, 0x407B, 0xFFFF, 0x0001, 0x0000,
           0x0021, 0xFFF1, 0xFF50, 0xFFFF, 0x0002, 0xFFFC, 0x0001, 0x0001,
           0x0001, 0x0000, 0x0001, 0x0001, 0x0009 } }
   };
   static uint8_t backup_ram[0x4000];
   uint16_t eeprom[NVRAM_EEPROM_WORDS], before[NVRAM_EEPROM_WORDS];
   unsigned i, k;
   game_t game;

   for (i = 0; i < ARRAY_SIZE(samples); i++)
   {
      const char *family = samples[i].family;

      for (k = 0; k < NVRAM_EEPROM_WORDS; k++)
         eeprom[k] = k < ARRAY_SIZE(samples[i].words) ? samples[i].words[k] : 0;
      /* Of this one the checksum has the FFs behind it, too */
      for (k = !strcmp(family, "stcc") ? 21 : NVRAM_EEPROM_WORDS; k < NVRAM_EEPROM_WORDS; k++)
         eeprom[k] = 0xFFFF;
      CHECK(nvram_model2_is_set_up(family, eeprom, backup_ram));
      CHECK(nvram_model2_apply(family, samples[i].role, samples[i].cabinets, eeprom, backup_ram) == NVRAM_CHANGED);
      CHECK(eeprom[samples[i].at] == samples[i].checksum);
      CHECK(nvram_model2_is_set_up(family, eeprom, backup_ram));
      CHECK(nvram_model2_apply(family, samples[i].role, samples[i].cabinets, eeprom, backup_ram) == NVRAM_UNCHANGED);
      /* Off the link, and once more */
      CHECK(nvram_model2_apply(family, NVRAM_ROLE_ALONE, 1, eeprom, backup_ram) == NVRAM_CHANGED);
      CHECK(nvram_model2_apply(family, NVRAM_ROLE_ALONE, 1, eeprom, backup_ram) == NVRAM_UNCHANGED);
      CHECK(nvram_model2_apply(family, "9", 9, eeprom, backup_ram) == NVRAM_UNSUPPORTED);
      /* What is not right is left alone */
      eeprom[samples[i].at + 6] ^= 0x0100;
      memcpy(before, eeprom, sizeof(before));
      CHECK(nvram_model2_apply(family, "2", 2, eeprom, backup_ram) == NVRAM_INVALID);
      CHECK(!memcmp(before, eeprom, sizeof(before)));
   }
   CHECK(!nvram_model2_roles("scud") && nvram_model2_roles("von") == 2 && !strcmp(nvram_model2_relay("motoraid"), "Live"));

   /* Which role it is */
   memset(&game, 0, sizeof(game));
   strlcpy(game.name, "daytona93", sizeof(game.name));
   strlcpy(game.parent, "daytona", sizeof(game.parent));
   options_set_game(&game);
   set_key       = NULL;
   cabinets      = 1;
   options_read();
   CHECK(!strcmp(options_cabinet_role(), NVRAM_ROLE_ALONE) && !options_link_role());
   set_key       = "supermodel_network_cabinets_daytona";
   set_value     = "3";
   CHECK(!options_cabinet_role());     /* netplay is not on yet */
   packet_active = true;
   CHECK(!strcmp(options_cabinet_role(), "3"));
   packet_active = false;
   cabinets      = 4;
   cabinet_index = 0;
   CHECK(!strcmp(options_cabinet_role(), "1"));
   cabinet_index = 3;
   CHECK(!strcmp(options_cabinet_role(), "4"));
   strlcpy(game.name, "raveracej", sizeof(game.name));
   strlcpy(game.parent, "raverace", sizeof(game.parent));
   options_set_game(&game);
   CHECK(!strcmp(options_cabinet_role(), "4") && options_max_cabinets() == 8);
   g_options.link_cable = false;
   CHECK(!strcmp(options_cabinet_role(), NVRAM_ROLE_ALONE));
   set_key       = NULL;
   cabinets      = 1;
   options_read();
   options_set_game(NULL);
}

/* The settings of the System 32 as the games have set them up */
static void test_system32_roles(void)
{
   static const struct
   {
      const char *family, *role;
      unsigned at;
      uint16_t checksum;              /* what the game gives it with that role */
      unsigned setting, copy;         /* where it is, */
      uint16_t value;
      unsigned first, distance;       /* and how far the copy is from the words that have one */
      uint16_t words[34];
   } samples[] =
   {
      { "orunners", "1", 4, 0x3D3D, 17, 47, 0x0000, 4, 30,
         { 0x3353, 0x4132, 0x87F3, 0x0000, 0x647B, 0x0001, 0x0000, 0x0000, 0x0101, 0x0001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
           0x0000, 0x0100, 0x0001, 0x0001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0003, 0x0000, 0x0000, 0x0000, 0xFF00, 0xFF00,
           0xFF00, 0xFF00, 0xFF00, 0xFF00 } },
      { "radr", "3", 4, 0x3CEB, 14, 46, 0x0300, 0, 32,
         { 0x4553, 0x4147, 0x0003, 0x0001, 0xB137, 0x0000, 0x0000, 0x0000, 0x01FF, 0x0101, 0x0100, 0x0001, 0x0001, 0x0000, 0x0200,
           0x0000, 0x7507, 0x0707, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
           0x0003, 0x0000 } },
      { "scrossa", "2", 4, 0x6138, 19, 49, 0x0000, 4, 30,
         { 0x3353, 0x4132, 0x59C4, 0x0000, 0x745E, 0x0002, 0x0000, 0x0403, 0x0001, 0x0100, 0x0101, 0x0000, 0x0000, 0x40C0, 0x00FF,
           0x40C0, 0x00FF, 0x00FF, 0x00FF, 0x0100 } },
      { "f1lap", "8", 4, 0xFB66, 18, 48, 0x0802, 4, 30,
         { 0x3353, 0x4132, 0xDA5E, 0x0000, 0x7E75, 0x0001, 0x0000, 0x0000, 0x01FF, 0x0101, 0x0000, 0x0001, 0x0001, 0x0000, 0x0000,
           0x0000, 0x4507, 0x0000, 0x0202, 0x8218, 0x0001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
           0x0000, 0x0000, 0xFFFF, 0xFFFF } }
   };
   uint16_t eeprom[NVRAM_EEPROM_WORDS];
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(samples); i++)
   {
      const char *family      = samples[i].family;
      const unsigned first    = samples[i].first;
      const unsigned distance = samples[i].distance;

      memset(eeprom, 0xFF, sizeof(eeprom));
      memcpy(&eeprom[0], samples[i].words, (first + distance) * sizeof(eeprom[0]));
      memcpy(&eeprom[first + distance], &eeprom[first], distance * sizeof(eeprom[0]));
      CHECK(nvram_model2_is_set_up(family, eeprom, NULL));
      CHECK(nvram_model2_apply(family, samples[i].role, 4, eeprom, NULL) == NVRAM_CHANGED);
      CHECK(eeprom[samples[i].setting] == samples[i].value && eeprom[samples[i].copy] == samples[i].value);
      CHECK(eeprom[samples[i].at] == samples[i].checksum);
      CHECK(nvram_model2_is_set_up(family, eeprom, NULL));
      CHECK(nvram_model2_apply(family, samples[i].role, 4, eeprom, NULL) == NVRAM_UNCHANGED);
      CHECK(nvram_model2_apply(family, NVRAM_ROLE_ALONE, 1, eeprom, NULL) == NVRAM_CHANGED);
      CHECK(nvram_model2_apply(family, NVRAM_ROLE_ALONE, 1, eeprom, NULL) == NVRAM_UNCHANGED);
      CHECK(nvram_model2_apply(family, "9", 9, eeprom, NULL) == NVRAM_UNSUPPORTED);
      if (!strcmp(family, "f1lap"))
      {
         CHECK(nvram_model2_apply(family, NVRAM_ROLE_RELAY, 3, eeprom, NULL) == NVRAM_CHANGED);
         CHECK(eeprom[4] == 0x6FD3 && !eeprom[18] && nvram_model2_is_finished(family, eeprom));
         eeprom[2] = 0;
         CHECK(nvram_model2_is_set_up(family, eeprom, NULL) && !nvram_model2_is_finished(family, eeprom));
         CHECK(nvram_model2_apply(family, "2", 2, eeprom, NULL) == NVRAM_INVALID);
         eeprom[2] = 0xDA5E;
      }
      eeprom[samples[i].setting] ^= 0x0400;
      CHECK(nvram_model2_apply(family, "2", 2, eeprom, NULL) == NVRAM_INVALID);
   }
}

/* The settings of the Model 1 as the games have set them up: in the EEPROM of the I/O board, and as a copy of that in the
 * backup RAM */
static void test_model1_roles(void)
{
   static const uint8_t virtua_racing[128] =
   {
      0x53, 0x45, 0x47, 0x41, 0x1C, 0x82, 0x01, 0x00, 0x8A, 0xEB, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x01, 0x01, 0x01, 0x00, 0x01, 0x01, 0xFF, 0xFF, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01
   };
   static const uint8_t wing_war[128] =
   {
      0x53, 0x33, 0x32, 0x41, 0x46, 0x30, 0x00, 0x00, 0x42, 0x5E, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x01, 0x01, 0x01, 0x00, 0x02, 0x02, 0x00, 0x02, 0x00, 0x05, 0x02, 0x04, 0x01, 0x04, 0x00, 0xFF,
      0x00, 0xFF, 0x00, 0xFF, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x42, 0x5E, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x00,
      0x02, 0x02, 0x00, 0x02, 0x00, 0x05, 0x02, 0x04, 0x01, 0x04, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF,
      0x00, 0x01
   };
   static uint8_t backup_ram[0x10000];
   uint16_t eeprom[NVRAM_EEPROM_WORDS];
   unsigned game, i;

   for (game = 0; game < 2; game++)
   {
      const uint8_t *data = game ? wing_war : virtua_racing;
      const char *family  = game ? "wingwar" : "vr";
      uint8_t *copy       = &backup_ram[game ? 0xF800 : 0xDC80];

      for (i = 0; i < NVRAM_EEPROM_WORDS; i++)
         eeprom[i]        = (uint16_t)(data[2 * i] | data[2 * i + 1] << 8);
      CHECK(nvram_model2_apply(family, "1", 2, eeprom, backup_ram) == NVRAM_INVALID);
      memcpy(copy, data, 128);
      CHECK(nvram_model2_is_set_up(family, eeprom, backup_ram));
      CHECK(nvram_model2_apply(family, NVRAM_ROLE_ALONE, 1, eeprom, backup_ram) == NVRAM_UNCHANGED);
      CHECK(nvram_model2_apply(family, "2", 2, eeprom, backup_ram) == NVRAM_CHANGED);
      CHECK(nvram_model2_is_set_up(family, eeprom, backup_ram));
      for (i = 0; i < NVRAM_EEPROM_WORDS; i++)
         CHECK(eeprom[i] == (copy[2 * i] | copy[2 * i + 1] << 8));
      /* As the Test menu has it, apart from the number of times that Wing War has written it */
      if (game)
         CHECK(copy[0x24] == 1 && copy[0x25] == 2 && copy[0x60] == 1 && copy[0x61] == 2);
      else
         CHECK(copy[0x0C] == 2 && copy[8] == 0xE7 && copy[9] == 0x5A);
      CHECK(nvram_model2_apply(family, NVRAM_ROLE_ALONE, 1, eeprom, backup_ram) == NVRAM_CHANGED);
   }
   CHECK(nvram_model2_roles("vr") == 8 && nvram_model2_roles("wingwar") == 2 && !strcmp(nvram_model2_relay("vr"), "Live"));
}

/* The settings of games as they are when they have set them up, and what they have themselves with another number */
static void test_namco22_numbers(void)
{
   static const uint8_t rave_racer[] =
   {
      0x00, 0x00, 0x04, 0x04, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
      0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 'V',  '1',  '5',  '4',  0xFE, 0xFF
   };
   static const uint8_t ridge_racer_2[] =
   {
      0x03, 0x02, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3F, 0x3F, 0x3F, 0x3F, 0x00,
      0x04, 0x04, 0x04, 0x04, 0x04, 0x02, 0x03, 0x03, 0x03, 0x03, 0x00, 0x00, 0x00, 0x00, 0x6A, 0x6D
   };
   static uint8_t eeprom[0x2000];

   memset(eeprom, 0xFF, sizeof(eeprom));
   CHECK(nvram_namco22_apply("raverace", 2, eeprom) == NVRAM_INVALID && nvram_namco22_apply("ridgera2", 2, eeprom) == NVRAM_INVALID);
   memset(eeprom, 0, sizeof(eeprom));
   CHECK(nvram_namco22_apply("raverace", 2, eeprom) == NVRAM_INVALID && nvram_namco22_apply("ridgera2", 2, eeprom) == NVRAM_INVALID);
   memcpy(&eeprom[0x2C0], rave_racer, sizeof(rave_racer));
   memcpy(&eeprom[0x700], ridge_racer_2, sizeof(ridge_racer_2));

   CHECK(nvram_namco22_apply("raverace", 1, eeprom) == NVRAM_UNCHANGED);
   CHECK(nvram_namco22_apply("raverace", 2, eeprom) == NVRAM_CHANGED);
   CHECK(eeprom[0x2C0] == 1 && eeprom[0x2C1] == 1 && eeprom[0x2DE] == 0xFE && eeprom[0x2DF] == 0xFD);
   /* Another car stays */
   eeprom[0x2C1] = 0;
   eeprom[0x2DF] = 0xFE;
   CHECK(nvram_namco22_apply("raverace", 2, eeprom) == NVRAM_UNCHANGED && !eeprom[0x2C1]);
   eeprom[0x2C4]++;
   CHECK(nvram_namco22_apply("raverace", 1, eeprom) == NVRAM_INVALID);

   CHECK(nvram_namco22_apply("ridgera2", 3, eeprom) == NVRAM_CHANGED);
   CHECK(eeprom[0x71C] == 2 && eeprom[0x71D] == 2 && eeprom[0x71E] == 0x68 && eeprom[0x71F] == 0x6B);
   CHECK(nvram_namco22_apply("ridgera2", 20, eeprom) == NVRAM_CHANGED && eeprom[0x71C] == 7);
   CHECK(nvram_namco22_numbers("ridgera2") == 8 && !nvram_namco22_numbers("tokyowar") && !nvram_namco22_numbers(NULL));
}

int main(void)
{
   test_definitions();
   test_game_options();
   test_nvram();
   test_model2_roles();
   test_model1_roles();
   test_system32_roles();
   test_namco22_numbers();
   if (failures)
   {
      printf("options: %u failed\n", failures);
      return 1;
   }
   printf("options: ok\n");
   return 0;
}
