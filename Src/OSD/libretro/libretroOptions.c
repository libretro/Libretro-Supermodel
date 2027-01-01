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
 * libretroOptions.c
 *
 * The core options. Besides those in libretro_core_options.h there is one for every
 * setting of every game in nvram_settings.c, and two for the games that can be
 * linked. The frontend is only shown those of the game that is loaded.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <compat/msvc.h>
#include <compat/strl.h>
#include <retro_miscellaneous.h>

#include "Graphics/RHI/rhi.h"
#include "Model1/Model1Comm.h"
#include "System32/System32Comm.h"
#include "Model2/Model2Comm.h"
#include "Namco22/Namco22Link.h"
#include "Network/net_board.h"

#include "libretro_cbs.h"
#include "libretro_core_options.h"
#include "libretroOptions.h"
#include "net_link.h"
#include "net_packet.h"
#include "nvram_model2.h"
#include "nvram_namco22.h"

/******************************************************************************
 The definitions
******************************************************************************/

/* Room for all of them. Memory that is not used is never touched. */
#define MAX_DEFINITIONS 384
#define MAX_TEXT        0x8000
#define MAX_CABINETS    17

/* What an option is about that not every game has */
enum option_kind
{
   OPTION_LINK_CABINETS = NVRAM_SETTINGS,   /* below are the settings */
   OPTION_LINK_ROLE,
   OPTION_LOST_WORLD,
   OPTION_OF_SET                            /* of one ROM set, not of its variants */
};

typedef struct option_link
{
   const char *name;
   unsigned    max_cabinets;
} option_link_t;

/* The games that can be linked and with how many cabinets, one that only watches
 * included */
static const option_link_t option_links[] =
{
   { "daytona2",   17 },
   { "dayto2pe",   17 },
   { "dirtdvls",   5 },
   { "dirtdvlsu",  5 },
   { "dirtdvlsau", 5 },
   { "dirtdvlsj",  5 },
   { "dirtdvlsg",  5 },
   { "harley",     4 },
   { "harleya",    4 },
   { "lemans24",   5 },
   { "scud",       8 },
   { "scudau",     8 },
   { "scudplus",   8 },
   { "scudplusa",  8 },
   { "skichamp",   4 },
   { "spikeout",   4 },
   { "spikeofe",   4 },
   { "srally2",    5 },
   { "von2",       5 },
   { "von254g",    5 },
   { "von2a",      5 },
   { "von2o",      5 },
   /* Of the Model 2, for all variants */
   { "daytona",    8 },
   { "indy500",    8 },
   { "manxtt",     8 },
   { "motoraid",   5 },
   { "overrev",    4 },
   { "powsled",    8 },
   { "sgt24h",     4 },
   { "skisuprg",   4 },
   { "srallyc",    5 },
   { "stcc",       8 },
   { "von",        2 },
   { "waverunr",   4 },
   /* Of the Model 1 */
   { "vformula",   8 },
   { "vr",         8 },
   { "wingwar",    2 },
   /* Of the System 32 */
   { "f1lap",      8 },
   { "orunners",   4 },
   { "radr",       4 },
   { "scrossa",    4 },
   /* Of the Namco boards */
   { "acedrive",   8 },
   { "cybrcomm",   8 },
   { "cybrcycc",   8 },
   { "driveyes",   3 },
   { "raverace",   8 },
   { "ridgera2",   8 },
   { "ridgerac3m", 3 },
   { "timecrs2",   2 },
   { "tokyowar",   8 },
   { "victlap",    8 }
};

/* The game and the kind of a definition that is not always shown */
typedef struct option_owner
{
   const char *game;       /* NULL for the games that have no such option */
   short       kind;       /* enum nvram_setting or enum option_kind, -1 for the rest */
   short       shown;      /* what the frontend was told, -1 for nothing */
} option_owner_t;

static struct retro_core_option_v2_definition definitions[MAX_DEFINITIONS + 1];
static option_owner_t owners[MAX_DEFINITIONS];
static unsigned definition_count;

static char     text_pool[MAX_TEXT];
static size_t   text_used;
static const char *numbers[MAX_CABINETS + 1];

/* The definitions as older frontends take them */
static void *legacy_options;

static const game_t *loaded_game;
static bool visibility_changed;

/* What games of the Model 1, the Model 2, the System 32 and the Namco boards are called that can be linked with the one that is loaded, or
 * NULL */
static const char *link_family(void)
{
   const char *family = loaded_game ? model2_comm_family(loaded_game->name, loaded_game->parent) : NULL;

   if (!family && loaded_game)
      family          = model1_comm_family(loaded_game->name, loaded_game->parent);
   if (!family && loaded_game)
      family          = system32_comm_family(loaded_game->name, loaded_game->parent);
   if (!family && loaded_game)
      family          = namco22_link_family(loaded_game->name, loaded_game->parent);
   return family;
}

/* The cabinets that these can tell apart, 0 if their settings are not known */
static unsigned known_numbers(const char *family)
{
   const unsigned roles = nvram_model2_roles(family);
   return roles ? roles : nvram_namco22_numbers(family);
}

/* Whether what there is for @name is for the game that is loaded */
static bool is_for_game(const char *name)
{
   const char *family;

   if (!name || !loaded_game)
      return false;
   if (!strcmp(name, loaded_game->name))
      return true;
   family = link_family();
   return family && !strcmp(name, family);
}

struct CoreOptions g_options =
{
   true,                         /* initial_nvram_setup */
   false,                        /* nvram_settings_enabled */
   1.0f,                         /* resolution_multiplier */
   ASPECT_RATIO_AUTO,
   false,                        /* widescreen */
   false,                        /* wide_background */
   2,                            /* upscale_mode */
   false,                        /* no_white_flash */
   false,                        /* forest_course */
   false,                        /* debug_menu */
   AV_TIMING_60_HZ,
   CROSSHAIRS_AUTOMATIC,
   true,                         /* force_feedback */
   false,                        /* steering_progressive */
   100,                          /* steering_output_range */
   1000,                         /* accelerator_output_range_per_mille */
   1000,                         /* brake_output_range_per_mille */
   100,                          /* sound_volume */
   100,                          /* music_volume */
   true,                         /* service_on_sticks */
   0,                            /* ppc_frequency */
   0,                            /* frameskip */
   EMULATION_MULTI_THREADED_GPU,
   true,                         /* sound_enable */
#ifdef PPC_JIT
   true,                         /* jit_enable */
#else
   false,                        /* jit_enable */
#endif
   false,                        /* timing_overlay */
   DRIVING_LAYOUT_H_GATE,
   GUN_INPUT_HYBRID,
   true,                         /* offscreen_trigger_reload */
   false,                        /* mouse_edge_offscreen_reload */
   STAR_WARS_INPUT_HYBRID,
   true,                         /* star_wars_upright_x_inversion */
   true,                         /* quad_rendering */
   true,                         /* edge_antialiasing */
   0,                            /* crt_colors */
   1,                            /* supersampling */
   true,                         /* link_cable */
   false,                        /* network_board */
   1,                            /* network_cabinets */
   "auto"                        /* renderer */
};

static const char *add_text(const char *format, ...)
{
   char *text        = &text_pool[text_used];
   const size_t room = sizeof(text_pool) - text_used;
   va_list args;
   int length;

   va_start(args, format);
   length = vsnprintf(text, room, format, args);
   va_end(args);
   if (length < 0 || (size_t)length >= room)
      return "";
   text_used += (size_t)length + 1;
   return text;
}

/* A new definition without any values, NULL if there is no room */
static struct retro_core_option_v2_definition *add_definition(const char *game, int kind)
{
   option_owner_t *owner = &owners[definition_count];

   if (definition_count == MAX_DEFINITIONS)
      return NULL;
   owner->game  = game;
   owner->kind  = (short)kind;
   owner->shown = -1;
   return &definitions[definition_count++];
}

static struct retro_core_option_v2_definition *add_system_definition(const char *game, int kind,
      const char *key, const char *label, const char *info)
{
   struct retro_core_option_v2_definition *d = add_definition(game, kind);

   if (d)
   {
      d->key          = key;
      d->desc         = label;
      d->info         = info;
      d->category_key = "system";
   }
   return d;
}

static void set_value(struct retro_core_option_v2_definition *d, unsigned i, const char *value, const char *label)
{
   d->values[i].value = value;
   d->values[i].label = label;
}

static void get_game(game_t *game, const nvram_game_t *from)
{
   memset(game, 0, sizeof(*game));
   strlcpy(game->name, from->name, sizeof(game->name));
   if (from->parent)
      strlcpy(game->parent, from->parent, sizeof(game->parent));
}

static void add_nvram_definitions(void)
{
   unsigned i, k, v;

   for (i = 0; i < nvram_game_count; i++)
   {
      game_t game;

      get_game(&game, &nvram_games[i]);
      for (k = 0; k < NVRAM_SETTINGS; k++)
      {
         const nvram_setting_info_t *info = nvram_setting_find(&game, (enum nvram_setting)k);
         const char *value                = nvram_games[i].defaults[k];
         struct retro_core_option_v2_definition *d;

         if (!info || !value)
            continue;
         d = add_system_definition(nvram_games[i].name, (int)k,
               add_text("supermodel_nvram_%s_%s", game.name, nvram_setting_suffix((enum nvram_setting)k)),
               info->label, info->description);
         if (!d)
            return;
         d->default_value = value;
         for (v = 0; v < info->count; v++)
            set_value(d, v, info->values[v].key, strcmp(info->values[v].key, value)
                  ? info->values[v].label : add_text("%s (Default)", info->values[v].label));
      }
   }
}

static void add_role_values(struct retro_core_option_v2_definition *d, const game_t *game, unsigned roles)
{
   const nvram_setting_info_t *mode     = nvram_setting_find(game, NVRAM_LINK_MODE);
   const nvram_setting_info_t *identity = nvram_setting_find(game, NVRAM_LINK_ID);
   const char *offline                  = nvram_setting_default(game, NVRAM_LINK_MODE);
   unsigned i;

   for (i = 0; i < mode->count; i++)
      if (offline && !strcmp(mode->values[i].key, offline))
         set_value(d, 1, "0", mode->values[i].label);
   for (i = 1; i <= roles; i++)
   {
      const char *label = i == 1 ? "Master" : "Slave";

      if (identity && i <= identity->count)
         label = add_text("%s (%s)", identity->values[i - 1].label, label);
      else if (!strcmp(game->name, "srally2"))
         label = add_text("Car %u (%s)", i, label);
      set_value(d, i + 1, numbers[i], label);
   }
   if (nvram_link_has_relay(game))
      set_value(d, roles + 2, "r",
              !strcmp(game->name, "daytona2") || !strcmp(game->name, "dayto2pe") ? "Live"
            : !strcmp(game->name, "srally2") ? "Relay" : "Satellite");
}

/* Of the Model 1, the Model 2 and the System 32 */
static void add_cabinet_values(struct retro_core_option_v2_definition *d, const char *family, unsigned roles)
{
   const char *relay = nvram_model2_relay(family);
   unsigned i;

   set_value(d, 0, "auto", "Automatic");
   set_value(d, 1, "-1", "Disabled");
   for (i = 1; i <= roles; i++)
      set_value(d, i + 1, numbers[i], nvram_model2_roles(family) ? add_text("Cabinet %u (%s)", i, i == 1 ? "Master" : "Slave")
            : add_text("Cabinet %u", i));
   if (relay)
      set_value(d, roles + 2, NVRAM_ROLE_RELAY, relay);
   d->default_value  = "auto";
}

/*
 * Linked Cabinets is how many cabinets there are in a RetroArch Netplay session, 1
 * without the network board. The role goes into the game's NVRAM, which saves a trip
 * through its test menu.
 */
static void add_link_definitions(void)
{
   static const char cabinets_label[] = "Linked Cabinets";
   static const char role_label[]     = "Auto Network Role Settings";
   static const char cabinets_info[]  =
      "Total number of cabinets in the RetroArch Netplay session, including a relay or satellite where the game has one. 1 Cabinet / Disabled disconnects the network board. The host waits for this exact number before starting the emulated link; every instance must use the same value and the host starts first. Two- and three-cabinet sessions have been tested. Consoles that run in one session of the frontend are linked by Link Cable instead, whatever is set here. Changing it resets the machine.";
   static const char role_info[]      =
      "Write this cabinet's link role and number into the game's NVRAM, whatever NVRAM Settings says, so no Service Menu visit is needed: the RetroArch host is the Master, clients are Slaves with their own number. In a session of linked consoles it goes by their order, and the last one becomes the relay if that is chosen. Disabled leaves the NVRAM alone. Changing it resets the machine.";
   static const char model2_info[]    =
      "Write this cabinet's link settings into the game's NVRAM, so no Service Menu visit is needed. Automatic makes the RetroArch host the master and gives every client its own number, or goes by the order in a session of linked consoles. All but Disabled take a cabinet that is not linked now off the link if it would wait for others. The machine is reset when the settings change, also once when a game has just set up a new NVRAM.";
   static const char namco_info[]     =
      "Write this cabinet's number into the game's EEPROM, so no visit to its Test menu is needed: cabinets with the same number do not see each other. Automatic goes by the order in the session, with the RetroArch host first. A cabinet that gets another number also gets the car with that number. The machine is reset when the number changes, also once when a game has just set up a new EEPROM.";
   static const char no_board[]       = "This game has no network board.";
   const char *labels[MAX_CABINETS + 1];
   struct retro_core_option_v2_definition *d;
   unsigned i, k;

   for (i = 1; i <= MAX_CABINETS; i++)
   {
      numbers[i] = add_text("%u", i);
      labels[i]  = add_text("%u Cabinets", i);
   }

   /* Games without a network board have a pair to be seen too */
   for (i = 0; i < 2; i++)
   {
      d = add_system_definition(NULL, i ? OPTION_LINK_ROLE : OPTION_LINK_CABINETS,
            i ? "supermodel_automatic_network_unsupported" : "supermodel_network_cabinets_unsupported",
            i ? role_label : cabinets_label, no_board);
      if (!d)
         return;
      set_value(d, 0, "-1", "Not Supported");
      d->default_value = "-1";
   }

   for (i = 0; i < ARRAY_SIZE(option_links); i++)
   {
      const char *name = option_links[i].name;
      unsigned roles, numbered;
      game_t game;

      d = add_system_definition(name, OPTION_LINK_CABINETS,
            add_text("supermodel_network_cabinets_%s", name), cabinets_label, cabinets_info);
      if (!d)
         return;
      set_value(d, 0, "-1", "1 Cabinet / Disabled");
      set_value(d, 1, "0",  "1 Cabinet / Disabled");
      set_value(d, 2, "1",  "1 Cabinet / Disabled");
      for (k = 2; k <= option_links[i].max_cabinets; k++)
         set_value(d, k + 1, numbers[k], labels[k]);
      d->default_value = "-1";

      memset(&game, 0, sizeof(game));
      strlcpy(game.name, name, sizeof(game.name));
      for (k = 0; k < nvram_game_count; k++)
         if (!strcmp(name, nvram_games[k].name))
            get_game(&game, &nvram_games[k]);
      roles        = nvram_link_roles(&game);
      numbered     = known_numbers(name);
      d = add_system_definition(name, OPTION_LINK_ROLE,
            add_text("supermodel_automatic_network_%s", name), role_label,
            roles ? role_info : nvram_model2_roles(name) ? model2_info : numbered ? namco_info : "No link role settings are known for this game.");
      if (!d)
         return;
      set_value(d, 0, "-1", roles ? "Disabled" : "Not Supported");
      d->default_value = roles ? "0" : "-1";
      if (roles)
         add_role_values(d, &game, roles);
      if (numbered)
         add_cabinet_values(d, name, numbered);
   }
}

static void build_definitions(void)
{
   unsigned i;

   for (i = 0; option_defs[i].key; i++)
   {
      const char *key   = option_defs[i].key;
      const char *game  = NULL;
      int kind          = -1;
      struct retro_core_option_v2_definition *d;

      if (     !strcmp(key, "supermodel_offscreen_reload_shortcut")
            || !strcmp(key, "supermodel_mouse_edge_offscreen_reload"))
         kind = OPTION_LOST_WORLD;
      else if (!strcmp(key, "supermodel_forest_course"))
         game = "srally2";
      else if (!strcmp(key, "supermodel_debug_menu"))
         game = "scudau";
      d = add_definition(game, game ? OPTION_OF_SET : kind);
      if (!d)
         return;
      *d = option_defs[i];
      if (!strcmp(key, "supermodel_initial_nvram_setup"))
         add_link_definitions();
      else if (!strcmp(key, "supermodel_nvram_settings"))
         add_nvram_definitions();
   }
}

/* Without categories */
static void register_v1(void)
{
   struct retro_core_option_definition *old = (struct retro_core_option_definition *)
      calloc(definition_count + 1, sizeof(*old));
   unsigned i;

   if (!old)
      return;
   for (i = 0; i < definition_count; i++)
   {
      old[i].key           = definitions[i].key;
      old[i].desc          = definitions[i].desc;
      old[i].info          = definitions[i].info;
      old[i].default_value = definitions[i].default_value;
      memcpy(old[i].values, definitions[i].values, sizeof(old[i].values));
   }
   free(legacy_options);
   legacy_options = old;
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS, old);
}

/* "label; default|value|value", the variables first and then their texts */
static void register_v0(void)
{
   struct retro_variable *variables;
   size_t size = (definition_count + 1) * sizeof(*variables);
   char *text, *end;
   unsigned i, v;

   for (i = 0; i < definition_count; i++)
   {
      size += strlen(definitions[i].desc) + strlen(definitions[i].default_value) + 3;
      for (v = 0; definitions[i].values[v].value; v++)
         size += strlen(definitions[i].values[v].value) + 1;
   }
   if (!(variables = (struct retro_variable *)calloc(1, size)))
      return;
   text = (char *)(variables + definition_count + 1);
   end  = (char *)variables + size;
   for (i = 0; i < definition_count; i++)
   {
      const struct retro_core_option_v2_definition *d = &definitions[i];

      variables[i].key   = d->key;
      variables[i].value = text;
      text += snprintf(text, (size_t)(end - text), "%s; %s", d->desc, d->default_value);
      for (v = 0; d->values[v].value; v++)
         if (strcmp(d->values[v].value, d->default_value))
            text += snprintf(text, (size_t)(end - text), "|%s", d->values[v].value);
      text++;
   }
   free(legacy_options);
   legacy_options = variables;
   environ_cb(RETRO_ENVIRONMENT_SET_VARIABLES, variables);
}

void options_register(void)
{
   unsigned version = 0;
   unsigned i;

   if (!definition_count)
      build_definitions();
   for (i = 0; i < definition_count; i++)
      owners[i].shown = -1;

   environ_cb(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version);
   if (version >= 2)
   {
      struct retro_core_options_v2 options;

      options.categories  = option_cats;
      options.definitions = definitions;
      environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &options);
   }
   else if (version == 1)
      register_v1();
   else
      register_v0();
}

void options_deinit(void)
{
   free(legacy_options);
   legacy_options = NULL;
}

/******************************************************************************
 What they are set to
******************************************************************************/

static const char *option_get(const char *key, const char *default_value)
{
   struct retro_variable var;

   var.key   = key;
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      return var.value;
   return default_value;
}

static bool option_is(const char *key, const char *default_value, const char *value)
{
   return !strcmp(option_get(key, default_value), value);
}

/* The number in it, or the default if that is too low or too high */
static int option_number(const char *key, const char *default_value, int lowest, int highest)
{
   const int value = atoi(option_get(key, default_value));
   return value < lowest || value > highest ? atoi(default_value) : value;
}

static int pedal_range(const char *key)
{
   const char *value = option_get(key, "100");
   return !strcmp(value, "75.3") ? 753 : atoi(value) * 10;
}

/* network_board and network_cabinets are not read from here, as they depend on the
 * game: options_cabinets() has them */
void options_read(void)
{
   struct CoreOptions *o = &g_options;
   const char *value;

   o->initial_nvram_setup    = option_is("supermodel_initial_nvram_setup", "enabled", "enabled");
   o->nvram_settings_enabled = option_is("supermodel_nvram_settings", "disabled", "enabled");
   o->link_cable             = !option_is("supermodel_link_cable", "enabled", "disabled");
   o->timing_overlay         = option_is("supermodel_timing_overlay", "disabled", "enabled");

   value = option_get("supermodel_resolution", "native");
   o->resolution_multiplier = !strcmp(value, "half") ? 0.5f
                            : !strcmp(value, "2x")   ? 2.0f
                            : !strcmp(value, "3x")   ? 3.0f
                            : !strcmp(value, "4x")   ? 4.0f
                            : !strcmp(value, "8x")   ? 8.0f : 1.0f;

   value = option_get("supermodel_aspect_ratio", "auto");
   o->aspect_ratio = !strcmp(value, "4_3")  ? ASPECT_RATIO_4_3
                   : !strcmp(value, "16_9") ? ASPECT_RATIO_16_9 : ASPECT_RATIO_AUTO;
   /* 4:3 goes before the hack: the 3D view is not widened for a 4:3 frame */
   value = option_get("supermodel_wide_screen", "disabled");
   o->widescreen      = strcmp(value, "disabled") && o->aspect_ratio != ASPECT_RATIO_4_3;
   o->wide_background = o->widescreen && !strcmp(value, "wide_background");

   strlcpy(o->renderer, option_get("supermodel_renderer", "auto"), sizeof(o->renderer));
   /* The Real3D has a bit to turn its filter off (Jupiter's mode word, bit 7).
    * None of the 11 games and versions tried sets it. */
   o->edge_antialiasing = option_is("supermodel_edge_antialiasing", "enabled", "enabled");
#ifdef HAVE_QUAD_RENDERING
   o->quad_rendering = option_is("supermodel_quad_rendering", "enabled", "enabled");
#endif
#ifdef HAVE_CRT_COLOURS
   o->crt_colors     = option_number("supermodel_crt_colors", "0", 0, 5);
#endif
#ifdef HAVE_SUPERSAMPLING
   o->supersampling  = option_number("supermodel_supersampling", "1", 1, 8);
#endif
   o->no_white_flash = option_is("supermodel_no_white_flash", "disabled", "enabled");
   o->forest_course  = option_is("supermodel_forest_course", "disabled", "enabled");
   o->debug_menu     = option_is("supermodel_debug_menu", "disabled", "enabled");
   o->upscale_mode   = option_number("supermodel_upscale_mode", "2", 0, 3);
   o->av_timing_mode = option_is("supermodel_av_timing", "60hz", "native")
      ? AV_TIMING_NATIVE : AV_TIMING_60_HZ;

   /* "enabled" and "disabled" are of earlier builds */
   value = option_get("supermodel_crosshairs", "auto");
   o->crosshairs = !strcmp(value, "auto")     ? CROSSHAIRS_AUTOMATIC
                 : !strcmp(value, "enabled")  ? 3
                 : !strcmp(value, "disabled") ? 0 : (unsigned)atoi(value) & 3;

   o->sound_enable      = option_is("supermodel_sound_enable", "enabled", "enabled");
   o->sound_volume      = atoi(option_get("supermodel_sound_volume", "100"));
   o->music_volume      = atoi(option_get("supermodel_music_volume", "100"));

   o->service_on_sticks = option_is("supermodel_service_buttons", "sticks", "sticks");
   value = option_get("supermodel_driving_layout", "triggers_hgate");
   o->driving_layout = !strcmp(value, "triggers")     ? DRIVING_LAYOUT_GATE
                     : !strcmp(value, "triggers_seq") ? DRIVING_LAYOUT_SEQUENTIAL
                     : !strcmp(value, "default")      ? DRIVING_LAYOUT_DEFAULT : DRIVING_LAYOUT_H_GATE;
   value = option_get("supermodel_gun_input", "hybrid");
   o->gun_input = !strcmp(value, "lightgun")     ? GUN_INPUT_LIGHTGUN
                : !strcmp(value, "mouse")        ? GUN_INPUT_MOUSE
                : !strcmp(value, "mouse_analog") ? GUN_INPUT_MOUSE_ANALOG
                : !strcmp(value, "analog")       ? GUN_INPUT_ANALOG_STICKS : GUN_INPUT_HYBRID;
   o->offscreen_trigger_reload    = option_is("supermodel_offscreen_reload_shortcut", "enabled", "enabled");
   o->mouse_edge_offscreen_reload = option_is("supermodel_mouse_edge_offscreen_reload", "disabled", "enabled");
   value = option_get("supermodel_star_wars_input", "hybrid");
   o->star_wars_input = !strcmp(value, "lightgun")     ? STAR_WARS_INPUT_LIGHTGUN
                      : !strcmp(value, "mouse_analog") ? STAR_WARS_INPUT_MOUSE_ANALOG
                      : !strcmp(value, "mouse")        ? STAR_WARS_INPUT_MOUSE
                      : !strcmp(value, "analog")       ? STAR_WARS_INPUT_ANALOG_STICKS : STAR_WARS_INPUT_HYBRID;
   o->star_wars_upright_x_inversion =
      option_is("supermodel_star_wars_upright_x_inversion", "enabled", "enabled");
   o->force_feedback        = option_is("supermodel_force_feedback", "enabled", "enabled");
   o->steering_progressive  = option_is("supermodel_steering_response", "linear", "progressive");
   o->steering_output_range = atoi(option_get("supermodel_steering_output_range", "100"));
   o->accelerator_output_range_per_mille = pedal_range("supermodel_accelerator_output_range");
   o->brake_output_range_per_mille       = pedal_range("supermodel_brake_output_range");

   o->frameskip = atoi(option_get("supermodel_frameskip", "0"));
   o->frameskip = MAX(0, MIN(3, o->frameskip));
   /* "auto" and anything else without a number is 0 */
   o->ppc_frequency = atoi(option_get("supermodel_ppc_frequency", "auto"));
   o->ppc_frequency = MAX(0, o->ppc_frequency);
   value = option_get("supermodel_emulation_threading", "multi_gpu");
   o->emulation_threading = !strcmp(value, "single") ? EMULATION_SINGLE_THREAD
                          : !strcmp(value, "multi")  ? EMULATION_MULTI_THREADED : EMULATION_MULTI_THREADED_GPU;
#ifdef PPC_JIT
   o->jit_enable = option_is("supermodel_jit_enable", "enabled", "enabled");
#endif
}

/******************************************************************************
 Those of the game
******************************************************************************/

void options_set_game(const game_t *game)
{
   loaded_game = game;
}

bool options_game_is(const char *name)
{
   return loaded_game && (!strcmp(loaded_game->name, name) || !strcmp(loaded_game->parent, name));
}

/* The one of the game for a setting or a kind, NULL if it has none */
static const struct retro_core_option_v2_definition *find_definition(int kind)
{
   unsigned i;

   if (loaded_game)
      for (i = 0; i < definition_count; i++)
         if (owners[i].kind == kind && is_for_game(owners[i].game))
            return &definitions[i];
   return NULL;
}

/* What it is set to, or its default if that is none of its values: the file with the
 * options can be of another build */
static const char *definition_value(const struct retro_core_option_v2_definition *d)
{
   const char *value = option_get(d->key, d->default_value);
   unsigned i;

   for (i = 0; d->values[i].value; i++)
      if (!strcmp(value, d->values[i].value))
         return d->values[i].value;
   return d->default_value;
}

const char *options_nvram_value(enum nvram_setting setting)
{
   const struct retro_core_option_v2_definition *d = find_definition((int)setting);
   return d ? definition_value(d) : NULL;
}

unsigned options_max_cabinets(void)
{
   unsigned i;

   if (loaded_game)
      for (i = 0; i < ARRAY_SIZE(option_links); i++)
         if (is_for_game(option_links[i].name))
            return option_links[i].max_cabinets;
   return 0;
}

unsigned options_cabinets(void)
{
   const struct retro_core_option_v2_definition *d;
   int cabinets;

   if (net_link_cabinets() >= 2)
      return g_options.link_cable ? net_link_cabinets() : 1;
   d        = find_definition(OPTION_LINK_CABINETS);
   cabinets = d ? atoi(definition_value(d)) : 1;
   return cabinets < 2 ? 1 : (unsigned)cabinets;
}

const char *options_cabinet_role(void)
{
   const struct retro_core_option_v2_definition *d = find_definition(OPTION_LINK_ROLE);
   const char *family = link_family();
   const char *role   = d ? definition_value(d) : "-1";
   const unsigned roles    = known_numbers(family);
   const unsigned cabinets = options_cabinets();
   unsigned number;

   if (!roles || !strcmp(role, "-1"))
      return NULL;
   if (cabinets < 2)
      return NVRAM_ROLE_ALONE;
   if (net_link_cabinets() >= 2)
   {
      /* The consoles of a session have the same options, so it goes by their order */
      number = net_link_index() + 1;
      if (!strcmp(role, NVRAM_ROLE_RELAY) && number > 1 && number == net_link_cabinets())
         return role;
   }
   else if (strcmp(role, "auto"))
      return role;
   else if (net_packet_active())
      number = net_packet_local_id() + 1u;
   else
      return NULL;            /* not known yet */
   return numbers[MIN(number, roles)];
}

const char *options_link_role(void)
{
   const struct retro_core_option_v2_definition *d = find_definition(OPTION_LINK_ROLE);
   const char *role = d ? definition_value(d) : "-1";
   unsigned index, roles;

   if (!strcmp(role, "-1") || !nvram_link_roles(loaded_game))
      return NULL;
   if (net_link_cabinets() < 2)
      return role;

   /* The consoles of a session have the same options, so it goes by their order. Games
    * without cabinet numbers only tell the master from the rest. */
   if (!g_options.link_cable)
      return "0";
   index = net_link_index();
   roles = nvram_link_roles(loaded_game);
   if (!strcmp(role, "r") && index && index == net_link_cabinets() - 1)
      return role;
   return numbers[MIN(index + 1, roles)];
}

void options_update_visibility(void)
{
   const bool nvram   = option_is("supermodel_nvram_settings", "disabled", "enabled");
   const bool managed = options_link_role() != NULL;
   const bool linked  = options_max_cabinets() != 0;
   const bool lost_world = options_game_is("lostwsga");
   unsigned i;

   for (i = 0; i < definition_count; i++)
   {
      option_owner_t *owner = &owners[i];
      const bool of_game    = is_for_game(owner->game);
      struct retro_core_option_display display;

      if (owner->kind < 0)
         continue;
      if (owner->kind == OPTION_LOST_WORLD)
         display.visible = lost_world;
      else if (owner->kind == OPTION_OF_SET)
         display.visible = loaded_game && !strcmp(loaded_game->name, owner->game);
      else if (owner->kind >= NVRAM_SETTINGS)
         display.visible = owner->game ? of_game : !linked;
      else
         /* The role has the last word on the settings for the link */
         display.visible = nvram && of_game
            && !(managed && (owner->kind == NVRAM_LINK_MODE || owner->kind == NVRAM_LINK_ID));
      if (owner->shown == (short)display.visible)
         continue;
      owner->shown       = (short)display.visible;
      visibility_changed = true;
      display.key        = definitions[i].key;
      environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
   }
}

bool options_visibility_changed(void)
{
   const bool changed = visibility_changed;

   visibility_changed = false;
   return changed;
}
