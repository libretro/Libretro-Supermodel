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
#include "nvram_settings.h"

static unsigned failures;
#define CHECK(what) do { if (!(what)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #what); failures++; } } while (0)

/* What the options need of the rest of the core */
const rhi_backend_t *g_rhi;
retro_environment_t environ_cb;
static unsigned cabinets = 1, cabinet_index;
unsigned net_link_cabinets(void) { return cabinets; }
unsigned net_link_index(void)    { return cabinet_index; }
const char *model2_comm_family(const char *name, const char *parent)
{
   return !strcmp(name, "daytona") || !strcmp(parent, "daytona") ? "daytona" : NULL;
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

int main(void)
{
   test_definitions();
   test_game_options();
   test_nvram();
   if (failures)
   {
      printf("options: %u failed\n", failures);
      return 1;
   }
   printf("options: ok\n");
   return 0;
}
