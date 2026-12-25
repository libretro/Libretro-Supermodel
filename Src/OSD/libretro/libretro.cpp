#include <compat/msvc.h>
#include <math.h>
#include <features/features_cpu.h>
#include <streams/file_stream.h>
#include <file/file_path.h>
#include <string/stdstring.h>
#include <vector>
#include <algorithm>
#include <cstdlib>
#include <stdarg.h>
#include <stdio.h>
#include <ctype.h>
#include <limits>
#include <string>
#include <zlib.h>
#include <Inputs/Inputs.h>
#include "libretro_cbs.h"
#include "Game.h"
#include "BlockFile.h"
#include "InitialNvramTemplates.h"
#include "LibretroNvramSettings.h"
#include "LibretroWrapper.h"
#include "LibretroTiming.h"
#include "net_link.h"
#include "net_packet.h"
#include "Network/net_board.h"
#include "OSD/libretro/gl_api.h"
#include "../../Graphics/SuperAA.h"
#include "libretro_core_options.h"
#include "CLibretroInputSystem.h"
#include "CPU/PowerPC/ppc.h"
#include "libretroGui.h"
#include "../../Graphics/GLSLVersion.h"
#include "../../Graphics/RHI/rhi.h"

// --- Global Variables ---
retro_video_refresh_t video_cb = NULL;
retro_environment_t environ_cb = NULL;
retro_audio_sample_t audio_cb = NULL;
retro_audio_sample_batch_t audio_batch_cb = NULL;
retro_input_poll_t input_poll_cb = NULL;
retro_input_state_t input_state_cb = NULL;
retro_log_printf_t log_cb;

struct retro_hw_render_callback hw_render;
struct retro_rumble_interface rumble;
struct retro_vfs_interface *g_vfs_interface = nullptr;
static LibretroWrapper wrapper = LibretroWrapper();
// Star Wars Trilogy Upright cabinets wire the yoke's horizontal axis the
// opposite way to Deluxe. Set from the game's NVRAM on the first frame.
bool g_star_wars_invert_x = false;
// Ports whose device is not "None" (retro_set_controller_port_device).
bool g_joypad_enabled[2] = { true, true };
// Whether the drive board was started with force feedback for this content.
static bool g_ffb_drive_board_enabled = false;
// RetroArch clears its options-updated flag when it is read. The options display
// callback reads options while the menu is open, so it records the flag here for
// the next retro_run().
static bool g_core_options_update_pending = false;
void set_input_descriptors(bool service_on_sticks);

// On-screen notification through the message interface when the frontend has
// it (RetroArch 1.9+), otherwise the classic message.
static void notify_frontend(const char *text, unsigned frames = 180)
{
   if (!environ_cb) return;
   unsigned version = 0;
   if (environ_cb(RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION, &version) &&
       version >= 1)
   {
      struct retro_message_ext message = {
         text, frames * 1000 / 60, 1, RETRO_LOG_INFO,
         RETRO_MESSAGE_TARGET_OSD, RETRO_MESSAGE_TYPE_NOTIFICATION, -1
      };
      if (environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &message)) return;
   }
   struct retro_message message = { text, frames };
   environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

// Game-aware NVRAM settings: one hidden core option per supported ROM set and
// setting, generated from LibretroNvramSettings.h and shown only for the loaded
// game while "NVRAM Settings" is enabled.
static constexpr unsigned kNvramSettingCount =
   static_cast<unsigned>(LibretroNvramSettings::Setting::Count);
struct NvramCoreOptionSet
{
   const char *game_name = nullptr;
   size_t definition_indices[kNvramSettingCount];
};

static std::vector<struct retro_core_option_v2_definition>
   g_registered_option_definitions;
static std::vector<std::vector<char>> g_nvram_option_key_storage;
static std::vector<std::vector<char>> g_nvram_default_label_storage;
static std::vector<NvramCoreOptionSet> g_nvram_option_sets;
static std::string g_nvram_game;            // loaded ROM set, empty when none
static std::string g_visible_nvram_game;
static int g_visible_nvram_enabled = -1;

static void append_nvram_core_options(void)
{
   size_t game_count = 0;
   const auto *games = LibretroNvramSettings::GetSupportedGames(game_count);
   for (size_t game_index = 0; game_index < game_count; ++game_index)
   {
      Game game;
      game.name = games[game_index].name;
      if (games[game_index].parent)
         game.parent = games[game_index].parent;

      NvramCoreOptionSet option_set;
      option_set.game_name = games[game_index].name;
      std::fill_n(option_set.definition_indices, kNvramSettingCount,
                  std::numeric_limits<size_t>::max());

      for (unsigned i = 0; i < kNvramSettingCount; ++i)
      {
         const auto setting =
            static_cast<LibretroNvramSettings::Setting>(i);
         const auto *info = LibretroNvramSettings::GetSettingInfo(&game, setting);
         if (!info)
            continue;
         const char *default_value =
            LibretroNvramSettings::GetDefaultValue(&game, setting);
         if (!default_value)
            continue;

         g_nvram_option_key_storage.emplace_back(128, '\0');
         auto &key = g_nvram_option_key_storage.back();
         snprintf(key.data(), key.size(), "supermodel_nvram_%s_%s",
                  game.name.c_str(),
                  LibretroNvramSettings::OptionSuffix(setting));

         struct retro_core_option_v2_definition definition = {};
         definition.key = key.data();
         definition.desc = info->label;
         definition.info = info->description;
         definition.category_key = "system";
         const size_t capacity = sizeof(definition.values) /
                                 sizeof(definition.values[0]);
         const size_t value_count = std::min(info->valueCount, capacity - 1);
         for (size_t value = 0; value < value_count; ++value)
         {
            const char *label = info->values[value].label;
            if (strcmp(info->values[value].key, default_value) == 0)
            {
               const size_t label_size = strlen(label) + strlen(" (Default)") + 1;
               g_nvram_default_label_storage.emplace_back(label_size, '\0');
               auto &default_label = g_nvram_default_label_storage.back();
               snprintf(default_label.data(), default_label.size(),
                        "%s (Default)", label);
               label = default_label.data();
            }
            definition.values[value] = {
               info->values[value].key, label
            };
         }
         definition.default_value = default_value;
         option_set.definition_indices[i] =
            g_registered_option_definitions.size();
         g_registered_option_definitions.push_back(definition);
      }
      g_nvram_option_sets.push_back(option_set);
   }
}

// Linked Cabinets and Auto Network Role Settings: one pair of hidden options per
// game with a network board, shown for the loaded game. Linked Cabinets sets the
// total of the RetroArch Netplay session (1 = board disconnected). The role option
// writes the game's link mode and cabinet identity into NVRAM through the NVRAM
// settings tables, so a session needs no trip through the Service Menu.
struct LinkedCabinetOptionSpec
{
   const char *game_name;
   unsigned max_cabinets;
};

static constexpr LinkedCabinetOptionSpec kLinkedCabinetOptionSpecs[] = {
   { "daytona2", 17 }, { "dayto2pe", 17 },
   { "dirtdvls", 5 }, { "dirtdvlsu", 5 }, { "dirtdvlsau", 5 },
   { "dirtdvlsj", 5 }, { "dirtdvlsg", 5 },
   { "harley", 4 }, { "harleya", 4 },
   { "lemans24", 5 },
   { "scud", 8 }, { "scudau", 8 }, { "scudplus", 8 },
   { "scudplusa", 8 },
   { "skichamp", 4 },
   { "spikeout", 4 }, { "spikeofe", 4 },
   { "srally2", 5 },
   { "von2", 5 }, { "von254g", 5 }, { "von2a", 5 }, { "von2o", 5 },
};
static constexpr size_t kLinkedCabinetSpecCount =
   sizeof(kLinkedCabinetOptionSpecs) / sizeof(kLinkedCabinetOptionSpecs[0]);

struct LinkedCabinetOptionSet
{
   const char *game_name;
   unsigned max_cabinets;
   size_t definition_index;
   size_t automatic_definition_index = std::numeric_limits<size_t>::max();
};

static std::vector<LinkedCabinetOptionSet> g_linked_option_sets;
static std::vector<std::vector<char>> g_network_label_storage;
static std::string g_visible_network_game(1, '\1');   // never equal to a game name
static int g_visible_network_role_managed = -1;
static int g_visible_lost_world_options = -1;

static const char *network_string(const std::string &text)
{
   g_network_label_storage.emplace_back(text.begin(), text.end());
   g_network_label_storage.back().push_back('\0');
   return g_network_label_storage.back().data();
}

static void append_linked_cabinet_core_options(void)
{
   static constexpr const char *kInfo =
      "Total number of cabinets in the RetroArch Netplay session, including a relay or satellite where the game has one. 1 Cabinet / Disabled disconnects the network board. The host waits for this exact number before starting the emulated link; every instance must use the same value and the host starts first. Two- and three-cabinet sessions have been tested. Consoles that run in one session of the frontend are linked by Link Cable instead, whatever is set here. Changing it resets the machine.";
   static constexpr const char *kRoleInfo =
      "Write this cabinet's link role and number into the game's NVRAM, whatever NVRAM Settings says, so no Service Menu visit is needed: the RetroArch host is the Master, clients are Slaves with their own number. In a session of linked consoles it goes by their order, and the last one becomes the relay if that is chosen. Disabled leaves the NVRAM alone. Changing it resets the machine.";
   // One visible pair also exists for games without a network board.
   for (bool role : { false, true })
   {
      retro_core_option_v2_definition d = {};
      d.key = role ? "supermodel_automatic_network_unsupported"
                   : "supermodel_network_cabinets_unsupported";
      d.desc = role ? "Auto Network Role Settings" : "Linked Cabinets";
      d.info = "This game has no network board.";
      d.category_key = "system";
      d.values[0] = { "-1", "Not Supported" };
      d.default_value = "-1";
      g_registered_option_definitions.push_back(d);
   }
   for (const auto &spec : kLinkedCabinetOptionSpecs)
   {
      retro_core_option_v2_definition definition = {};
      definition.key = network_string(std::string("supermodel_network_cabinets_") + spec.game_name);
      definition.desc = "Linked Cabinets";
      definition.info = kInfo;
      definition.category_key = "system";
      definition.values[0] = { "-1", "1 Cabinet / Disabled" };
      definition.values[1] = { "0", "1 Cabinet / Disabled" };
      definition.values[2] = { "1", "1 Cabinet / Disabled" };
      for (unsigned i = 2; i <= spec.max_cabinets; ++i)
         definition.values[i + 1] = {
            network_string(std::to_string(i)),
            network_string(std::to_string(i) + " Cabinets") };
      definition.default_value = "-1";
      g_linked_option_sets.push_back({ spec.game_name, spec.max_cabinets,
                                       g_registered_option_definitions.size() });
      g_registered_option_definitions.push_back(definition);

      Game game;
      game.name = spec.game_name;
      size_t count = 0;
      const auto *games = LibretroNvramSettings::GetSupportedGames(count);
      for (size_t i = 0; i < count; ++i)
         if (game.name == games[i].name && games[i].parent)
            game.parent = games[i].parent;
      using namespace LibretroNvramSettings;
      const unsigned cabinets = AutomaticNetworkCabinets(&game);
      definition = {};
      definition.key = network_string(std::string("supermodel_automatic_network_") + spec.game_name);
      definition.desc = "Auto Network Role Settings";
      definition.info = cabinets ? kRoleInfo
         : "No link role settings are known for this game.";
      definition.category_key = "system";
      definition.values[0] = { "-1", cabinets ? "Disabled" : "Not Supported" };
      definition.default_value = cabinets ? "0" : "-1";
      if (cabinets)
      {
         const auto *mode = GetSettingInfo(&game, Setting::LinkMode);
         const auto *identity = GetSettingInfo(&game, Setting::LinkId);
         const char *offline = GetDefaultValue(&game, Setting::LinkMode);
         for (size_t v = 0; mode && v < mode->valueCount; ++v)
            if (strcmp(mode->values[v].key, offline) == 0)
               definition.values[1] = { "0", mode->values[v].label };
         for (unsigned i = 1; i <= cabinets; ++i)
         {
            std::string label = i == 1 ? "Master" : "Slave";
            if (identity && i - 1 < identity->valueCount)
               label = std::string(identity->values[i - 1].label) + " (" + label + ")";
            else if (game.name == "srally2")
               label = "Car " + std::to_string(i) + " (" + label + ")";
            definition.values[i + 1] = { network_string(std::to_string(i)), network_string(label) };
         }
         if (AutomaticNetworkRelay(&game))
         {
            const char *label = game.name == "daytona2" || game.name == "dayto2pe"
               ? "Live" : game.name == "srally2" ? "Relay" : "Satellite";
            definition.values[cabinets + 2] = { "r", label };
         }
      }
      g_linked_option_sets.back().automatic_definition_index =
         g_registered_option_definitions.size();
      g_registered_option_definitions.push_back(definition);
   }
}

static void build_core_option_definitions(void)
{
   if (!g_registered_option_definitions.empty())
      return;

   size_t game_count = 0;
   const auto *games = LibretroNvramSettings::GetSupportedGames(game_count);
   size_t nvram_option_count = 0;
   for (size_t game_index = 0; game_index < game_count; ++game_index)
   {
      Game game;
      game.name = games[game_index].name;
      if (games[game_index].parent)
         game.parent = games[game_index].parent;
      for (unsigned i = 0; i < kNvramSettingCount; ++i)
      {
         if (LibretroNvramSettings::GetSettingInfo(&game,
               static_cast<LibretroNvramSettings::Setting>(i)))
            ++nvram_option_count;
      }
   }

   size_t base_option_count = 0;
   for (const auto &definition : option_defs)
      if (definition.key)
         ++base_option_count;
   g_registered_option_definitions.reserve(
      base_option_count + nvram_option_count + 2 * kLinkedCabinetSpecCount + 3);
   g_linked_option_sets.reserve(kLinkedCabinetSpecCount);
   g_nvram_option_key_storage.reserve(nvram_option_count);
   g_nvram_default_label_storage.reserve(nvram_option_count);
   g_nvram_option_sets.reserve(game_count);

   for (const auto &definition : option_defs)
   {
      if (!definition.key)
         break;
      g_registered_option_definitions.push_back(definition);
      if (strcmp(definition.key, "supermodel_initial_nvram_setup") == 0)
         append_linked_cabinet_core_options();
      if (strcmp(definition.key, "supermodel_nvram_settings") == 0)
         append_nvram_core_options();
   }
   g_registered_option_definitions.push_back({});
}

static const NvramCoreOptionSet *active_nvram_option_set(void)
{
   if (g_nvram_game.empty())
      return nullptr;
   for (const auto &option_set : g_nvram_option_sets)
      if (g_nvram_game == option_set.game_name)
         return &option_set;
   return nullptr;
}

static const char *active_nvram_option_key(
      LibretroNvramSettings::Setting setting)
{
   const auto *option_set = active_nvram_option_set();
   if (!option_set)
      return nullptr;
   const size_t index =
      option_set->definition_indices[static_cast<unsigned>(setting)];
   return index == std::numeric_limits<size_t>::max()
      ? nullptr : g_registered_option_definitions[index].key;
}

static void register_core_options(void)
{
   build_core_option_definitions();
   unsigned version = 0;
   environ_cb(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version);
   if (version >= 2)
   {
      struct retro_core_options_v2 options_v2 = {
         option_cats, g_registered_option_definitions.data()
      };
      environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &options_v2);
   }
   else if (version == 1)
   {
      // Older frontends: the same options without categories.
      static std::vector<retro_core_option_definition> definitions;
      definitions.clear();
      for (const auto &source : g_registered_option_definitions)
      {
         retro_core_option_definition target = {};
         target.key = source.key;
         target.desc = source.desc;
         target.info = source.info;
         std::copy(std::begin(source.values), std::end(source.values),
                   std::begin(target.values));
         target.default_value = source.default_value;
         definitions.push_back(target);
      }
      environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS, definitions.data());
   }
   else
   {
      // Oldest frontends: "label; default|value|value" strings.
      static std::vector<std::string> strings;
      static std::vector<retro_variable> variables;
      strings.clear();
      variables.clear();
      strings.reserve(g_registered_option_definitions.size());
      for (const auto &source : g_registered_option_definitions)
      {
         if (!source.key) break;
         std::string text = std::string(source.desc) + "; " + source.default_value;
         for (const auto &value : source.values)
         {
            if (!value.value) break;
            if (strcmp(value.value, source.default_value) != 0)
               text += std::string("|") + value.value;
         }
         strings.push_back(std::move(text));
         variables.push_back({ source.key, strings.back().c_str() });
      }
      variables.push_back({ nullptr, nullptr });
      environ_cb(RETRO_ENVIRONMENT_SET_VARIABLES, variables.data());
   }
}

static const LinkedCabinetOptionSet *active_linked_cabinet_option_set(void)
{
   if (g_nvram_game.empty())
      return nullptr;
   for (const auto &option_set : g_linked_option_sets)
      if (g_nvram_game == option_set.game_name)
         return &option_set;
   return nullptr;
}

// The saved value of a generated network option, or its default when the saved
// value is not one of its choices (an .opt file from another build).
static std::string configured_network_value(size_t index)
{
   const auto &definition = g_registered_option_definitions[index];
   const std::string value = option_get(definition.key, definition.default_value);
   for (const auto &choice : definition.values)
   {
      if (!choice.value) break;
      if (value == choice.value) return value;
   }
   return definition.default_value;
}

/* What this console is linked as. A machine's board joins the cabinets that are
 * there when it is reset; cabinets that come later have it reset again. */
static unsigned g_link_cabinets = 0;

static bool link_in_session(void)
{
   return net_link_cabinets() >= 2;
}

static unsigned configured_network_cabinets(void)
{
   if (link_in_session())
      return g_options.link_cable ? net_link_cabinets() : 1;
   const auto *set = active_linked_cabinet_option_set();
   if (!set) return 1;
   const std::string value = configured_network_value(set->definition_index);
   const int cabinets = atoi(value.c_str());
   return cabinets < 2 ? 1u : static_cast<unsigned>(cabinets);
}

// "-1" when the role is not managed, otherwise the preset for ApplyAutomaticNetwork.
static std::string configured_network_role(void)
{
   const auto *set = active_linked_cabinet_option_set();
   std::string role = set ? configured_network_value(set->automatic_definition_index) : "-1";

   /* The consoles of a session have the same options, so it goes by their
    * order. Games without cabinet numbers only tell the master from the rest. */
   if (link_in_session() && role != "-1")
   {
      const Game &game        = wrapper.getGame();
      const unsigned index    = net_link_index();
      const unsigned roles    = LibretroNvramSettings::AutomaticNetworkCabinets(&game);

      if (!g_options.link_cable)
         return "0";
      if (role == "r" && index && index == net_link_cabinets() - 1)
         return role;
      role = std::to_string(index < roles ? index + 1 : roles);
   }
   return role;
}

// The network board is connected exactly when the session has more than one
// cabinet. The role is a separate, NVRAM-side choice.
static void configure_network_topology(void)
{
   g_link_cabinets = net_link_cabinets();
   g_options.network_cabinets = configured_network_cabinets();
   g_options.network_board = g_options.network_cabinets >= 2;
   wrapper.SetNetworkBoard(g_options.network_board);
   wrapper.SetNetworkCabinets(g_options.network_cabinets);
}

static bool lost_world_loaded(void)
{
   if (wrapper.getEmulator() == nullptr) return false;
   const Game &game = wrapper.getGame();
   return game.name == "lostwsga" || game.parent == "lostwsga";
}

/* The bus takes any console that can be linked, whatever its options say */
static void open_link(void)
{
   const Game &game   = wrapper.getGame();
   const auto *set    = active_linked_cabinet_option_set();
   const char *family = net_board_family_name(game.name.c_str(), game.parent.c_str());

   if (family && set && game.netboard_present && game.stepping != "1.0")
      net_link_open(environ_cb, family, wrapper.GetFrameRateMicroHz(), set->max_cabinets);
}

// Shows the loaded game's generated options (NVRAM settings, Linked Cabinets, the
// network role) and The Lost World's reload options; hides everything else.
static void update_core_option_visibility(void)
{
   struct retro_core_option_display display = { nullptr, false };

   const auto *linked_set = active_linked_cabinet_option_set();
   const std::string linked_game = linked_set ? linked_set->game_name : "";
   const bool managed = configured_network_role() != "-1";
   const bool network_changed = g_visible_network_game != linked_game ||
      g_visible_network_role_managed != static_cast<int>(managed);
   if (network_changed)
   {
      for (const auto &option_set : g_linked_option_sets)
         for (size_t index : { option_set.definition_index,
                               option_set.automatic_definition_index })
         {
            display.key = g_registered_option_definitions[index].key;
            display.visible = linked_game == option_set.game_name;
            environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
         }
      for (const char *key : { "supermodel_network_cabinets_unsupported",
                               "supermodel_automatic_network_unsupported" })
      {
         display = { key, linked_game.empty() };
         environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
      }
      g_visible_network_game = linked_game;
      g_visible_network_role_managed = managed;
   }

   const bool lost_world = lost_world_loaded();
   if (g_visible_lost_world_options != static_cast<int>(lost_world))
   {
      for (const char *key : { "supermodel_offscreen_reload_shortcut",
                               "supermodel_mouse_edge_offscreen_reload" })
      {
         display = { key, lost_world };
         environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
      }
      g_visible_lost_world_options = lost_world;
   }

   const bool enabled =
      strcmp(option_get("supermodel_nvram_settings", "disabled"),
             "enabled") == 0;
   const auto *active_set = active_nvram_option_set();
   const std::string active_game = active_set ? active_set->game_name : "";
   if (g_visible_nvram_enabled == static_cast<int>(enabled) &&
       g_visible_nvram_game == active_game && !network_changed)
      return;

   for (const auto &option_set : g_nvram_option_sets)
   {
      const bool game_visible =
         enabled && option_set.game_name == active_game;
      for (unsigned i = 0; i < kNvramSettingCount; ++i)
      {
         const size_t index = option_set.definition_indices[i];
         if (index == std::numeric_limits<size_t>::max())
            continue;
         // The managed link fields are written by the role option.
         const bool link_field =
            i == static_cast<unsigned>(LibretroNvramSettings::Setting::LinkMode) ||
            i == static_cast<unsigned>(LibretroNvramSettings::Setting::LinkId);
         display.key = g_registered_option_definitions[index].key;
         display.visible = game_visible && !(managed && link_field);
         environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
      }
   }

   g_visible_nvram_enabled = enabled;
   g_visible_nvram_game = active_game;
}

// Called by RetroArch while its menu is open. Reading the options here would
// clear the frontend's updated flag before retro_run() sees it, so keep it.
static bool update_display_cb(void)
{
   bool updated = false;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
      g_core_options_update_pending = true;
   update_core_option_visibility();
   return true;
}

// GPU timer queries (double-buffered: write slot N, read slot N-1)
#if defined(CORE_GLES)
static GLuint s_gpuQuery[2]  = {0, 0};
#endif
static int    s_gpuSlot      = 0;
static float  s_gpuMs        = 0.0f;
static bool   s_gpuQueryOK   = false;

// Path buffers
char retro_save_directory[4096];
char retro_base_directory[4096];

CoreOptions g_options = {
   /* initial_nvram_setup */ true,
   /* nvram_settings_enabled */ false,
   /* resolution_multiplier */ 1,
   /* aspect_ratio         */ AspectRatioMode::Auto,
   /* widescreen           */ false,
   /* wide_background      */ false,
   /* upscale_mode         */ 2,
   /* no_white_flash       */ false,
   /* av_timing_mode       */ AVTimingMode::Default60Hz,
   /* crosshairs           */ CROSSHAIRS_AUTOMATIC,
   /* force_feedback       */ true,
   /* steering_progressive */ false,
   /* steering_output_range */ 100,
   /* accelerator_output_range_per_mille */ 1000,
   /* brake_output_range_per_mille */ 1000,
   /* sound_volume         */ 100,
   /* music_volume         */ 100,
   /* legacy_sound_dsp     */ false,
   /* service_on_sticks    */ true,
   /* ppc_frequency        */ 0,
   /* frameskip            */ 0,
   /* emulation_threading  */ EmulationThreading::MultiThreadedGPU,
   /* sound_enable         */ true,
   /* jit_enable           */
#ifdef __aarch64__
                              true,
#else
                              false,
#endif
   /* timing_overlay      */ false,
   /* driving_layout      */ DrivingLayout::TriggersHGate,
   /* gun_input           */ GunInput::Hybrid,
   /* offscreen_trigger_reload */ true,
   /* mouse_edge_offscreen_reload */ false,
   /* star_wars_input     */ StarWarsInput::Hybrid,
   /* star_wars_upright_x_inversion */ true,
   /* renderer_3d         */ Renderer3D::New3D,
   /* legacy_multi_texture */ false,
   /* quad_rendering      */ false,
   /* crt_colors          */ 0,
   /* supersampling       */ 1,
   /* link_cable          */ true,
   /* network_board       */ false,
   /* network_cabinets    */ 1,
   /* renderer            */ "auto",
};

// Optimization: Cache last known resolution to avoid redundant updates
static unsigned scaled_native_dimension(unsigned value)
{
   const float multiplier = g_options.resolution_multiplier > 0.0f
      ? g_options.resolution_multiplier : 1.0f;
   return std::max(1u, static_cast<unsigned>(value * multiplier + 0.5f));
}

static unsigned widescreen_width(unsigned height)
{
   // Nearest integer to height * 16 / 9: native 384-line output becomes 683x384.
   return std::max(1u, (height * 16u + 4u) / 9u);
}

// view: the 4:3 Model 3 screen; output: the frame handed to the frontend. In widescreen
// the output is a real 16:9 frame with the 4:3 view centred in it, as in standalone
// Supermodel, instead of a 4:3 frame the frontend stretches to 16:9.
static void get_video_dimensions(unsigned &view_width, unsigned &view_height,
                                 unsigned &output_width, unsigned &output_height)
{
   view_width = scaled_native_dimension(496);
   view_height = scaled_native_dimension(384);
   output_height = view_height;
   output_width = g_options.widescreen ? widescreen_width(output_height) : view_width;
}

// Large enough for the current multiplier in either aspect, so toggling widescreen
// needs only SET_GEOMETRY. A multiplier change still sends SET_SYSTEM_AV_INFO.
static void get_maximum_video_dimensions(unsigned &max_width, unsigned &max_height)
{
   max_height = scaled_native_dimension(384);
   max_width = std::max(scaled_native_dimension(496), widescreen_width(max_height));
}

// The aspect ratio reported to the frontend: 16:9 for a wide frame (Widescreen
// Hack) or when the 4:3 frame is to be stretched (Aspect Ratio 16:9).
static float effective_aspect_ratio(void)
{
   return g_options.aspect_ratio == AspectRatioMode::SixteenNine || g_options.widescreen
      ? (16.0f / 9.0f) : (4.0f / 3.0f);
}

// The Show Crosshairs mask for the loaded game. Automatic: player 1's in The Lost
// World, whose gun needs an aim marker; none in L.A. Machineguns and The Ocean
// Hunter, which draw their own.
static unsigned effective_crosshair_mask(void)
{
   if (g_options.crosshairs != CROSSHAIRS_AUTOMATIC)
      return g_options.crosshairs & 3u;
   if (wrapper.getEmulator() == nullptr)
      return 0u;
   const Game &game = wrapper.getGame();
   return game.name == "lostwsga" || game.parent == "lostwsga" ? 1u : 0u;
}

static unsigned last_width = 0;
static unsigned last_height = 0;
static float last_aspect_ratio = 0.0f;
#define NVRAM_BUFFER_SIZE (0x20000 + 2048) 
static uint8_t g_nvram_buffer[NVRAM_BUFFER_SIZE];
static constexpr int32_t NVRAM_FILE_VERSION = 0;
static constexpr const char* NVRAM_HEADER_BLOCK = "Supermodel NVRAM State";
static constexpr int32_t SAVE_STATE_FILE_VERSION = 6;
static constexpr const char* SAVE_STATE_HEADER_BLOCK = "Supermodel Save State";
static constexpr uint32_t SAVE_STATE_INTEGRITY_VERSION = 1;
static constexpr const char* SAVE_STATE_INTEGRITY_BLOCK = "Libretro Save State Integrity";
// Optimization: Cache save state size
static size_t g_cached_serialize_size = 0;
static bool g_first_run = true;
static bool g_nvram_initialized = false;
static int g_skip_counter = 0;
static bool g_context_ready = false;

// Rolling frontend-side timings. CModel3's FrameTimings stop before the shader
// chain, frontend presentation and VSync wait.
static LibretroFrontendTimings s_frontendTimings;
static uint64_t s_previousFrameStart = 0;
static bool  s_havePreviousFrameStart = false;
static uint64_t s_accFrameInterval = 0;
static unsigned s_frameIntervals = 0;

// The CPU's performance counter, only read while the timing overlay is on.
// Everything is shown relative to the time from one frame to the next, so
// its rate does not matter.
static uint64_t timing_now(bool enabled)
{
   return enabled ? (uint64_t)cpu_features_get_perf_counter() : 0;
}

// --- Driving analog output ranges ---
// The emulated game reads the scaled values, but Supermodel's digital
// (keyboard/D-pad) sources are incremental: each poll moves the previous
// value. Keep the unscaled values and restore them before every poll so the
// scaling never compounds from frame to frame.
static bool   s_driving_raw_valid = false;
static UINT16 s_raw_steering = 0, s_raw_accelerator = 0, s_raw_brake = 0;

static bool is_driving_game(const Game &game)
{
   return (game.inputs & Game::INPUT_VEHICLE) != 0;
}

static int scale_driving_pedal(UINT16 value, int output_range_per_mille)
{
   const int input = std::clamp(static_cast<int>(value), 0, 0xff);
   const int output_range = std::clamp(output_range_per_mille, 500, 1500);
   return std::clamp((input * output_range + 500) / 1000, 0, 0xff);
}

static void restore_driving_raw_inputs(const Game &game)
{
   if (!s_driving_raw_valid || !is_driving_game(game) || !wrapper.Inputs)
      return;
   if (wrapper.Inputs->steering)    wrapper.Inputs->steering->value = s_raw_steering;
   if (wrapper.Inputs->accelerator) wrapper.Inputs->accelerator->value = s_raw_accelerator;
   if (wrapper.Inputs->brake)       wrapper.Inputs->brake->value = s_raw_brake;
}

static void apply_driving_analog_ranges(const Game &game)
{
   if (!is_driving_game(game) || !wrapper.Inputs)
      return;

   if (wrapper.Inputs->steering)    s_raw_steering = wrapper.Inputs->steering->value;
   if (wrapper.Inputs->accelerator) s_raw_accelerator = wrapper.Inputs->accelerator->value;
   if (wrapper.Inputs->brake)       s_raw_brake = wrapper.Inputs->brake->value;
   s_driving_raw_valid = true;

   if (wrapper.Inputs->steering)
   {
      int target = std::clamp(static_cast<int>(wrapper.Inputs->steering->value), 0, 0xff);

      if (g_options.steering_progressive)
      {
         const int offset = target - 0x80;
         const int magnitude = std::abs(offset);
         const int side_range = offset < 0 ? 0x80 : 0x7f;
         const int curved = (magnitude * magnitude + side_range / 2) / side_range;
         target = 0x80 + (offset < 0 ? -curved : curved);
      }

      // Below 100% this limits the emulated wheel range. Above 100% it acts as
      // saturation: full lock is reached before the physical stick's end stop.
      const int output_range = std::clamp(g_options.steering_output_range, 50, 150);
      target = std::clamp(0x80 + ((target - 0x80) * output_range) / 100, 0, 0xff);

      wrapper.Inputs->steering->value = static_cast<UINT16>(target);
   }

   if (wrapper.Inputs->accelerator)
      wrapper.Inputs->accelerator->value = static_cast<UINT16>(
         scale_driving_pedal(wrapper.Inputs->accelerator->value,
                             g_options.accelerator_output_range_per_mille));
   if (wrapper.Inputs->brake)
      wrapper.Inputs->brake->value = static_cast<UINT16>(
         scale_driving_pedal(wrapper.Inputs->brake->value,
                             g_options.brake_output_range_per_mille));
}

static void serialize_nvram(void)
{
   if (wrapper.getEmulator() == nullptr)
      return;

   memset(g_nvram_buffer, 0, sizeof(g_nvram_buffer));
   blockfile_t file;
   blockfile_open_write(&file, g_nvram_buffer, NVRAM_BUFFER_SIZE);
   blockfile_new_block(&file, NVRAM_HEADER_BLOCK, "Supermodel Version " SUPERMODEL_VERSION);
   blockfile_write(&file, &NVRAM_FILE_VERSION, sizeof(NVRAM_FILE_VERSION));
   blockfile_write_string(&file, wrapper.getGame().name.c_str());
   wrapper.getEmulator()->SaveNVRAM(&file);
   blockfile_finish(&file);
}

static bool unserialize_nvram(const char* source, bool allow_legacy_layout)
{
   blockfile_t file;
   blockfile_open_read(&file, g_nvram_buffer, NVRAM_BUFFER_SIZE);

   // Current .srm files preserve the standalone .nv container. Accept the
   // older Libretro-only layout too, which began directly with the 93C46
   // block, so existing users do not lose their machine settings.
   if (blockfile_find_block(&file, NVRAM_HEADER_BLOCK))
   {
      int32_t fileVersion = -1;
      if (!blockfile_read(&file, &fileVersion, sizeof(fileVersion)) ||
          fileVersion != NVRAM_FILE_VERSION)
      {
         log_cb(RETRO_LOG_ERROR, "[Supermodel] Incompatible NVRAM format in %s\n", source);
         return false;
      }
      log_cb(RETRO_LOG_INFO, "[Supermodel] Standalone-compatible NVRAM container found in %s\n", source);
   }
   else if (allow_legacy_layout && blockfile_find_block(&file, "93C46"))
   {
      log_cb(RETRO_LOG_INFO, "[Supermodel] Legacy Libretro NVRAM container found in %s\n", source);
   }
   else
   {
      log_cb(RETRO_LOG_ERROR, "[Supermodel] Invalid NVRAM container in %s\n", source);
      return false;
   }

   wrapper.getEmulator()->LoadNVRAM(&file);
   return true;
}

enum class NvramPatchResult
{
   NotApplicable,
   Unchanged,
   Changed,
   Error,
};

static NvramPatchResult apply_nvram_selection(
      const LibretroNvramSettings::Selection &selection, const char *source)
{
   if (!selection.HasAny() || wrapper.getEmulator() == nullptr)
      return NvramPatchResult::NotApplicable;
   const Game &game = wrapper.getGame();

   // Use Supermodel's public NVRAM block interface so backup RAM and all
   // EEPROM device state remain intact. The patcher changes only controlled
   // fields and regenerates the game-specific checksum when required.
   serialize_nvram();
   blockfile_t reader;
   blockfile_open_read(&reader, g_nvram_buffer, NVRAM_BUFFER_SIZE);
   uint16_t words[64];
   if (!blockfile_find_block(&reader, "93C46") ||
       !blockfile_read(&reader, words, sizeof(words)))
   {
      log_cb(RETRO_LOG_ERROR,
             "[Supermodel] Unable to read EEPROM for %s\n", source);
      return NvramPatchResult::Error;
   }
   std::vector<uint8_t> backup_ram(0x20000);
   if (!blockfile_find_block(&reader, "Backup RAM") ||
       !blockfile_read(&reader, backup_ram.data(), backup_ram.size()))
   {
      log_cb(RETRO_LOG_ERROR,
             "[Supermodel] Unable to read Backup RAM for %s\n", source);
      return NvramPatchResult::Error;
   }

   const LibretroNvramSettings::ApplyResult result =
      LibretroNvramSettings::Apply(game, words, backup_ram.data(),
                                   backup_ram.size(), selection);
   if (result == LibretroNvramSettings::ApplyResult::Unsupported)
      return NvramPatchResult::NotApplicable;
   if (result == LibretroNvramSettings::ApplyResult::InvalidLayout)
   {
      log_cb(RETRO_LOG_WARN,
             "[Supermodel] %s skipped: unexpected NVRAM layout for %s\n",
             source, game.name.c_str());
      return NvramPatchResult::Error;
   }
   if (result == LibretroNvramSettings::ApplyResult::Unchanged)
      return NvramPatchResult::Unchanged;

   blockfile_t writer;
   blockfile_open_write(&writer, g_nvram_buffer, NVRAM_BUFFER_SIZE);
   if (!blockfile_find_block(&writer, "93C46"))
      return NvramPatchResult::Error;
   blockfile_write(&writer, words, sizeof(words));
   if (!blockfile_find_block(&writer, "Backup RAM"))
      return NvramPatchResult::Error;
   blockfile_write(&writer, backup_ram.data(), backup_ram.size());
   if (writer.error || !unserialize_nvram(source, false))
   {
      log_cb(RETRO_LOG_ERROR,
             "[Supermodel] Unable to apply %s for %s\n",
             source, game.name.c_str());
      return NvramPatchResult::Error;
   }
   return NvramPatchResult::Changed;
}

// First-boot settings for a seeded EEPROM: the single-cabinet link mode and the
// Star Wars Trilogy Upright cabinet.
static NvramPatchResult apply_initial_nvram_settings(void)
{
   if (wrapper.getEmulator() == nullptr)
      return NvramPatchResult::NotApplicable;
   const Game &game = wrapper.getGame();

   LibretroNvramSettings::Selection selection;
   const auto country = LibretroNvramSettings::Setting::Country;
   if (LibretroNvramSettings::GetSettingInfo(&game, country))
      selection.values[static_cast<unsigned>(country)] =
         LibretroNvramSettings::GetDefaultValue(&game, country);

   const auto link_mode = LibretroNvramSettings::Setting::LinkMode;
   if (LibretroNvramSettings::GetSettingInfo(&game, link_mode))
      selection.values[static_cast<unsigned>(link_mode)] =
         LibretroNvramSettings::GetDefaultValue(&game, link_mode);

   const std::string &name = game.name;
   if (name == "lamachin" || name == "lostwsga" ||
       name == "oceanhun" || name == "oceanhuna" ||
       name == "swtrilgy" || name == "swtrilgya")
      selection.normalizeAnalogInputs = true;

   if (name == "swtrilgy" || name == "swtrilgya")
   {
      const auto cabinet = LibretroNvramSettings::Setting::Cabinet;
      selection.values[static_cast<unsigned>(cabinet)] = "upright";
   }

   if (!selection.HasAny())
      return NvramPatchResult::NotApplicable;

   const NvramPatchResult result = apply_nvram_selection(
      selection, "automatic initial NVRAM setup");
   if (result == NvramPatchResult::Changed ||
       result == NvramPatchResult::Unchanged)
   {
      log_cb(RETRO_LOG_INFO,
             "[Supermodel] Applied automatic initial NVRAM setup for %s\n",
             game.name.c_str());
   }
   return result;
}

static void initialize_new_nvram(void)
{
   // Export the pristine emulator state immediately so RetroArch always has a
   // valid save-RAM container, even when this game has no automatic settings.
   serialize_nvram();

   if (!g_options.initial_nvram_setup)
      return;

   const Game &game = wrapper.getGame();
   const auto *initial = LibretroInitialNvram::Find(game.name);
   if (!initial)
      return;

   // A blank EEPROM has no game-owned structure for the field-level patcher
   // to validate. Seed only the 64 EEPROM words from this exact ROM set's
   // template; retain the emulator's empty Backup RAM and controller state,
   // then apply the requested fields through the normal patch engine.
   blockfile_t writer;
   blockfile_open_write(&writer, g_nvram_buffer, NVRAM_BUFFER_SIZE);
   if (!blockfile_find_block(&writer, "93C46"))
   {
      log_cb(RETRO_LOG_WARN,
             "[Supermodel] Unable to seed initial EEPROM for %s\n",
             game.name.c_str());
      return;
   }
   blockfile_write(&writer, initial->eeprom.data(), sizeof(uint16_t) * initial->eeprom.size());
   if (writer.error ||
       !unserialize_nvram("automatic initial NVRAM seed", false))
   {
      log_cb(RETRO_LOG_WARN,
             "[Supermodel] Unable to load initial EEPROM seed for %s\n",
             game.name.c_str());
      return;
   }

   const NvramPatchResult result = apply_initial_nvram_settings();
   if (result == NvramPatchResult::Error)
      log_cb(RETRO_LOG_WARN,
             "[Supermodel] Automatic initial NVRAM setup failed for %s\n",
             game.name.c_str());
}

// Writes the values of the visible NVRAM Settings options, and the link role
// chosen with Auto Network Role Settings, into the loaded game's NVRAM.
// Returns true when something changed.
static bool apply_configured_nvram_settings(void)
{
   if (wrapper.getEmulator() == nullptr)
      return false;
   const Game &game = wrapper.getGame();

   LibretroNvramSettings::Selection selection;
   if (g_options.nvram_settings_enabled)
   {
      for (unsigned i = 0; i < kNvramSettingCount; ++i)
      {
         const auto setting = static_cast<LibretroNvramSettings::Setting>(i);
         const char *key = active_nvram_option_key(setting);
         const char *default_value =
            LibretroNvramSettings::GetDefaultValue(&game, setting);
         const char *selected = key && default_value
            ? option_get(key, default_value) : nullptr;
         selection.values[i] = LibretroNvramSettings::IsValueSupported(
               &game, setting, selected)
            ? selected : default_value;
      }
   }
   // The role option owns the link fields while it is not Disabled, with or
   // without NVRAM Settings.
   const std::string preset = configured_network_role();
   LibretroNvramSettings::Selection requested;
   if (LibretroNvramSettings::ApplyAutomaticNetwork(&game, preset.c_str(), requested))
   {
      for (auto setting : { LibretroNvramSettings::Setting::LinkMode,
                            LibretroNvramSettings::Setting::LinkId })
         if (requested.Get(setting))
            selection.values[static_cast<unsigned>(setting)] = requested.Get(setting);
   }
   if (!selection.HasAny())
      return false;

   const NvramPatchResult result = apply_nvram_selection(
      selection, "game-aware NVRAM settings");
   if (result == NvramPatchResult::Changed)
      log_cb(RETRO_LOG_INFO,
             "[Supermodel] Applied configured NVRAM settings for %s\n",
             game.name.c_str());
   return result == NvramPatchResult::Changed;
}

static void update_star_wars_cabinet_orientation(void)
{
   g_star_wars_invert_x = false;
   const Game &game = wrapper.getGame();
   if (wrapper.getEmulator() == nullptr ||
       (game.name != "swtrilgy" && game.parent != "swtrilgy"))
      return;

   // The cabinet type is stored in the 93C46 EEPROM: Genibus header
   // "M3 SEGA SWTA", word 12 bit 0x400 set for Deluxe, clear for Upright.
   serialize_nvram();
   blockfile_t reader;
   blockfile_open_read(&reader, g_nvram_buffer, NVRAM_BUFFER_SIZE);
   uint16_t words[64];
   if (!blockfile_find_block(&reader, "93C46") ||
       !blockfile_read(&reader, words, sizeof(words)) ||
       words[0] != 0x4d33 || words[1] != 0x5345 || words[2] != 0x4741 ||
       words[3] != 0x5357 || words[4] != 0x5441)
   {
      log_cb(RETRO_LOG_WARN,
             "[Supermodel] Unable to read Star Wars cabinet type\n");
      return;
   }

   g_star_wars_invert_x = (words[12] & 0x0400) == 0;
   log_cb(RETRO_LOG_INFO,
          "[Supermodel] Star Wars cabinet: %s; analog X %s\n",
          g_star_wars_invert_x ? "Upright" : "Deluxe",
          g_star_wars_invert_x && g_options.star_wars_upright_x_inversion
             ? "inverted" : "normal");
}

static bool file_readable(const char* path)
{
   RFILE* file = filestream_open(path, RETRO_VFS_FILE_ACCESS_READ, 0);
   if (!file)
      return false;
   filestream_close(file);
   return true;
}

// A standalone <game>.nv is imported from the frontend save directory. Earlier
// builds of this core looked in <save>/supermodel/Saves, which is still read.
static bool native_nvram_exists(char* path, size_t path_size)
{
   char filename[1024];
   snprintf(filename, sizeof(filename), "%s.nv", wrapper.getGame().name.c_str());
   fill_pathname_join(path, retro_save_directory, filename, path_size);
   if (file_readable(path))
      return true;

   char legacy_dir[4096];
   fill_pathname_join(legacy_dir, retro_save_directory, "supermodel/Saves", sizeof(legacy_dir));
   char legacy_path[4096];
   fill_pathname_join(legacy_path, legacy_dir, filename, sizeof(legacy_path));
   if (file_readable(legacy_path))
   {
      strlcpy(path, legacy_path, path_size);
      return true;
   }

   // Report the preferred location when nothing was found.
   fill_pathname_join(path, retro_save_directory, filename, path_size);
   return false;
}

static bool import_native_nvram(const char* path)
{
   RFILE* file = filestream_open(path, RETRO_VFS_FILE_ACCESS_READ, 0);
   if (!file)
      return false;

   const int64_t size = filestream_get_size(file);
   if (size <= 0 || size > static_cast<int64_t>(sizeof(g_nvram_buffer)))
   {
      log_cb(RETRO_LOG_ERROR,
             "[Supermodel] Native NVRAM has invalid size (%lld bytes): %s\n",
             static_cast<long long>(size), path);
      filestream_close(file);
      return false;
   }

   memset(g_nvram_buffer, 0, sizeof(g_nvram_buffer));
   const int64_t bytes_read = filestream_read(file, g_nvram_buffer, size);
   filestream_close(file);
   if (bytes_read != size)
   {
      memset(g_nvram_buffer, 0, sizeof(g_nvram_buffer));
      log_cb(RETRO_LOG_ERROR, "[Supermodel] Unable to read native NVRAM: %s\n", path);
      return false;
   }

   return true;
}

// PGO: defined only in -fprofile-generate builds (weak, so a normal build links
// fine and these are no-ops). RetroArch can tear the core down without running
// libgcov's destructors, which would silently drop the whole profile — so flush
// it explicitly at the points we know are reached.
#if defined(__APPLE__)
extern "C" void __gcov_dump(void) __attribute__((weak_import));
#else
extern "C" void __gcov_dump(void) __attribute__((weak));
#endif

static void pgo_flush(void)
{
   if (__gcov_dump)
   {
      __gcov_dump();
      if (log_cb) log_cb(RETRO_LOG_INFO, "[PGO] profile flushed\n");
   }
}

// --- Logging Helper ---
static void fallback_log(enum retro_log_level level, const char *fmt, ...)
{
   (void)level;
   va_list va;
   va_start(va, fmt);
   vfprintf(stderr, fmt, va);
   va_end(va);
}

// --- Core Lifecycle ---

void retro_init(void)
{
   struct retro_log_callback log;
   if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
      log_cb = log.log;
   else
      log_cb = fallback_log;

   const char *dir = NULL;

   // 1. The core-specific system directory, [System]/supermodel, as other
   // Libretro cores use. Games.xml, Supermodel.ini and Music.xml live here;
   // the older [System]/supermodel/Config layout is still read as a fallback.
   if (environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir) && dir)
   {
      snprintf(retro_base_directory, sizeof(retro_base_directory), "%s/supermodel", dir);
   }
   else
   {
      snprintf(retro_base_directory, sizeof(retro_base_directory), "supermodel");
   }

   // 2. The frontend save directory. RetroArch may already return a core- or
   // content-specific path, so do not append another directory: the frontend
   // owns the .srm file, and a standalone .nv to import is placed here.
   if (environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &dir) && dir)
   {
      snprintf(retro_save_directory, sizeof(retro_save_directory), "%s", dir);
   }
   else
   {
      snprintf(retro_save_directory, sizeof(retro_save_directory), "%s", retro_base_directory);
   }

   log_cb(RETRO_LOG_INFO, "[Supermodel] System Path: %s\n", retro_base_directory);
   log_cb(RETRO_LOG_INFO, "[Supermodel] Frontend Save Path: %s\n", retro_save_directory);

   if (net_packet_register(environ_cb))
      log_cb(RETRO_LOG_INFO,
             "[Supermodel] Libretro netpacket interface available.\n");
   else
      log_cb(RETRO_LOG_WARN,
             "[Supermodel] Libretro netpacket interface unavailable; linked cabinets are disabled.\n");

   bool can_dupe = true;
   environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &can_dupe);

   // 3. Negotiate VFS — version 3 provides mkdir(), used to create the
   // core-specific system directory before extracting bundled assets.
   // This must happen before retro_load_game.
   struct retro_vfs_interface_info vfs_info = { 3, nullptr };
   if (environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs_info))
       g_vfs_interface = vfs_info.iface;
}

void retro_deinit(void)
{
    net_packet_deinit();
    ppc_shutdown();
    pgo_flush();
}

unsigned retro_api_version(void)
{
   return RETRO_API_VERSION;
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
   log_cb(RETRO_LOG_INFO, "Plugging device %u into port %u\n", device, port);
   if (port >= 2)
      return;
   // The core declares no device types, so the frontend offers RetroPad and
   // None. Earlier builds declared a RetroPad subclass; accept it as a RetroPad.
   if (device != RETRO_DEVICE_NONE &&
       (device & RETRO_DEVICE_MASK) != RETRO_DEVICE_JOYPAD)
      return;
   g_joypad_enabled[port] = device != RETRO_DEVICE_NONE;
}

void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name     = "Supermodel";
   info->library_version  = "v0.3a";   // must match display_version in supermodel_libretro.info
   info->need_fullpath    = true;
   // GameLoader currently opens MAME-style ZIP sets. Do not advertise CHD or
   // 7z until the content path can actually consume those formats.
   info->valid_extensions = "zip";
   info->block_extract    = true;
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
   unsigned view_width, view_height, output_width, output_height;
   get_video_dimensions(view_width, view_height, output_width, output_height);
   info->geometry.base_width   = output_width;
   info->geometry.base_height  = output_height;
   get_maximum_video_dimensions(info->geometry.max_width, info->geometry.max_height);
   info->geometry.aspect_ratio = effective_aspect_ratio();

   info->timing.fps         = wrapper.GetFramesPerSecond();
   info->timing.sample_rate = LibretroTiming::kAudioSampleRate;
}

// --- OpenGL Context Management ---

void context_reset(void)
{
    auto emu = wrapper.getEmulator();
    if (!emu) return;

    emu->PauseThreads();
    if (g_rhi && !g_rhi->reset(&hw_render, environ_cb, log_cb))
    {
        static const struct retro_message message = {
            "The renderer could not start. Choose another one in the core options.", 600
        };
        log_cb(RETRO_LOG_ERROR, "[Supermodel] %s: the context cannot be used.\n", g_rhi->label);
        environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&message);
        g_context_ready = false;
        emu->ResumeThreads();
        return;
    }
    g_context_ready = wrapper.InitGL();
    if (!g_context_ready)
        log_cb(RETRO_LOG_ERROR, "[Supermodel] %s renderer initialization failed.\n",
               g_rhi ? g_rhi->label : "OpenGL");
    else
    {
        // The initial renderer already uses the selected core-option
        // resolution. Seed the cache so the first retro_run() does not send a
        // redundant SET_GEOMETRY that makes some frontends recreate GL.
        last_width = wrapper.getTotalXRes();
        last_height = wrapper.getTotalYRes();
    }

    if (g_rhi)
    {
        s_gpuQueryOK = false;
        s_gpuMs      = 0.0f;
        if (g_context_ready)
            Libretro_InitOverlay("");
        emu->ResumeThreads();
        return;
    }

    // CRITICAL FIX: Force 1-byte alignment for textures.
    // This prevents the "split-screen" / ghosting on legacy drivers
    // when handling NPOT resolutions like 496x384.
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    Libretro_InitOverlay(Graphics::GLSLVersion::GetImGui().c_str());

    // GPU timer queries: EXT variant (GLES3 only), core variant TODO for desktop GL
    s_gpuQueryOK = false;
    s_gpuMs      = 0.0f;
    s_gpuSlot    = 0;
#if defined(CORE_GLES)
    if (glGenQueriesEXT && glBeginQueryEXT && glEndQueryEXT &&
        glGetQueryObjectuivEXT && glGetQueryObjectui64vEXT)
    {
        if (s_gpuQuery[0]) glDeleteQueriesEXT(2, s_gpuQuery);
        glGenQueriesEXT(2, s_gpuQuery);
        s_gpuQueryOK = (s_gpuQuery[0] != 0 && s_gpuQuery[1] != 0);
    }
#endif

    emu->ResumeThreads();
}

void context_destroy(void)
{
    g_context_ready = false;
    // The context is still current here: release the renderers' GL objects now, not
    // from context_reset, where their names may already belong to the frontend.
    wrapper.DestroyGLScreen();
    if (g_rhi)
    {
        Libretro_ShutdownOverlay();
        g_rhi->destroy();
        return;
    }
#if defined(CORE_GLES)
    if (s_gpuQuery[0] && glDeleteQueriesEXT) { glDeleteQueriesEXT(2, s_gpuQuery); s_gpuQuery[0] = s_gpuQuery[1] = 0; }
#endif
    Libretro_ShutdownOverlay();
}

// Asks the frontend for the context @rhi draws with, or for the OpenGL one.
static bool request_context(const rhi_backend_t *rhi)
{
   const bool legacy = !rhi && g_options.renderer_3d == Renderer3D::Legacy3D;

   hw_render.context_reset      = context_reset;
   hw_render.context_destroy    = context_destroy;
   hw_render.depth              = !rhi;
   hw_render.stencil            = !rhi;
   hw_render.bottom_left_origin = !rhi;
   hw_render.cache_context      = false;

   if (rhi)
      rhi->setup(&hw_render, environ_cb);
   else
   {
#if defined(ANDROID) || defined(CORE_GLES)
      hw_render.context_type  = RETRO_HW_CONTEXT_OPENGLES3;
      hw_render.version_major = 3;
      hw_render.version_minor = 0;
#else
      // Legacy3D uses fixed-function entry points that a core profile removes. New3D
      // needs a desktop OpenGL 4.1 core profile: RETRO_HW_CONTEXT_OPENGL is a legacy
      // compatibility context (2.1 on macOS), which cannot compile its shaders.
      hw_render.context_type  = legacy ? RETRO_HW_CONTEXT_OPENGL : RETRO_HW_CONTEXT_OPENGL_CORE;
      hw_render.version_major = legacy ? 0 : 4;
      hw_render.version_minor = legacy ? 0 : 1;
#endif
   }
   if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
   {
      log_cb(RETRO_LOG_WARN, "[Supermodel] The frontend offers no %s context.\n",
             rhi ? rhi->label : "OpenGL");
      return false;
   }
   g_rhi = rhi;
   if (rhi)
      g_options.renderer_3d = Renderer3D::New3D;
   log_cb(RETRO_LOG_INFO, "[Supermodel] Renderer: %s, 3D engine: %s, context version %u.%u%s\n",
          rhi ? rhi->label : "OpenGL", legacy ? "Legacy3D" : "New3D",
          hw_render.version_major, hw_render.version_minor,
          !legacy && g_options.quad_rendering ? ", Quad Rendering" : "");
   return true;
}

// The renderer chosen, then the one of the frontend's own driver, then OpenGL.
static bool select_renderer(void)
{
   const bool automatic = strcmp(g_options.renderer, "auto") == 0;
   const bool legacy = g_options.renderer_3d == Renderer3D::Legacy3D;
   const rhi_backend_t *tried[3];
   unsigned count = 0;

   tried[count++] = automatic && legacy ? NULL
      : rhi_select(g_options.renderer, environ_cb, log_cb);
   if (!automatic || legacy)
      tried[count++] = rhi_select("auto", environ_cb, log_cb);
   tried[count++] = NULL;

   for (unsigned i = 0; i < count; i++)
   {
      bool again = false;
      for (unsigned j = 0; j < i; j++)
         again = again || tried[j] == tried[i];
      if (again)
         continue;
      if (request_context(tried[i]))
      {
         if (i > 0)
            log_cb(RETRO_LOG_WARN, "[Supermodel] Fell back to the %s renderer.\n",
                   g_rhi ? g_rhi->label : "OpenGL");
         return true;
      }
   }
#ifdef HAVE_ARB2
   // A frontend that has OpenGL but no core profile
   if (request_context(&rhi_backend_arb2))
      return true;
#endif
   return false;
}

// --- Game Loading ---
bool retro_load_game(const struct retro_game_info *info)
{
   s_driving_raw_valid = false;
   if (!info || !info->path || !info->path[0])
   {
      log_cb(RETRO_LOG_ERROR, "[Supermodel] A full content path is required.\n");
      return false;
   }

   // Reset all per-content state before the frontend loads save RAM for the
   // new game. Without this, a second game can inherit NVRAM and cached sizes
   // from the previous session when the core stays loaded.
   memset(g_nvram_buffer, 0, sizeof(g_nvram_buffer));
   g_cached_serialize_size = 0;
   g_first_run = true;
   g_nvram_initialized = false;
   g_star_wars_invert_x = false;
   g_skip_counter = 0;
   last_width = 0;
   last_height = 0;
   last_aspect_ratio = 0.0f;
   g_context_ready = false;
   g_core_options_update_pending = false;
   g_rhi = NULL;

   // The selected renderer decides which OpenGL context to ask for, so the options
   // have to be read before SET_HW_RENDER.
   update_core_options();

   if (!select_renderer()) {
       log_cb(RETRO_LOG_ERROR, "[Supermodel] HW Render Context negotiation failed.\n");
       return false;
   }

   // 1. Attempt to get the Rumble Interface from the frontend
   if (environ_cb(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE, &rumble))
   {
      // Cast the base shared_ptr to the specific derived shared_ptr
      auto libretroInput = std::static_pointer_cast<CLibretroInputSystem>(wrapper.getInputSystem());
      
      if (libretroInput) {
         libretroInput->SetRumbleInterface(rumble);
         libretroInput->SetFFBEnabled(g_options.force_feedback);
      }
   }
   else
   {
        // Optional: Log that rumble is not supported by this frontend/controller
   }

   ppc_set_jit_enabled(g_options.jit_enable);
   wrapper.InitializePaths(retro_base_directory, retro_save_directory);
   wrapper.setHwRender(hw_render); 

   enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
   if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
      return false;

   log_cb(RETRO_LOG_INFO, "[Supermodel] Loading ROM: %s\n", info->path);
      
   g_ffb_drive_board_enabled = g_options.force_feedback;
   int emulation = wrapper.Emulate(info->path);
   if (emulation != 0) return false;
   g_nvram_game = wrapper.getGame().name;
   // Known only now that the game is loaded, before the machine is built.
   configure_network_topology();
   open_link();
   update_core_option_visibility();
   {
      auto libretro_input =
         std::static_pointer_cast<CLibretroInputSystem>(wrapper.getInputSystem());
      if (libretro_input)
      {
         using GunSecondaryInput = CLibretroInputSystem::GunSecondaryInput;
         libretro_input->SetGunSecondaryInput(
            lost_world_loaded() ? GunSecondaryInput::Reload
                                : GunSecondaryInput::AuxAOrReload);
      }
   }
   if (wrapper.NativeTimingUnavailable())
   {
      static const struct retro_message message = {
         "Native Model 3 timing needs a multi-threaded Emulation Threading mode; using 60 Hz.", 300
      };
      environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&message);
   }
   wrapper.SetWidescreen(g_options.widescreen, g_options.wide_background);
   wrapper.SetCrosshairs(effective_crosshair_mask());
   wrapper.SetServiceOnSticks(g_options.service_on_sticks);
   if (wrapper.SuperModelInit(wrapper.getGame()) != 0)
   {
      log_cb(RETRO_LOG_ERROR, "[Supermodel] Emulator initialization failed.\n");
      net_link_close();
      wrapper.ShutDownSupermodel();
      return false;
   }

   // Re-apply FFB state after full DriveBoard initialization
   auto libretroInput2 = std::static_pointer_cast<CLibretroInputSystem>(wrapper.getInputSystem());
   if (libretroInput2 && g_options.force_feedback) {
      libretroInput2->SetFFBEnabled(false);   // force a state transition
      libretroInput2->SetFFBEnabled(true);
   }

   return true;
}
void retro_unload_game(void)
{
   // Save NVRAM to buffer before shutdown (RetroArch will write it to .srm)
   if (g_nvram_initialized && wrapper.getEmulator() != nullptr)
   {
       log_cb(RETRO_LOG_INFO, "[Supermodel] Saving NVRAM to .srm file\n");
       
       serialize_nvram();
   }
   
   net_link_close();
   wrapper.ShutDownSupermodel();
   g_cached_serialize_size = 0;
   g_first_run = true;
   g_nvram_initialized = false;
   g_star_wars_invert_x = false;
   g_skip_counter = 0;
   last_width = 0;
   last_height = 0;
   last_aspect_ratio = 0.0f;
   g_context_ready = false;
   g_nvram_game.clear();
   update_core_option_visibility();
   pgo_flush();   // RetroArch may never call retro_deinit before exiting
}
static void run_frame(void)
{
   const bool timing = g_options.timing_overlay;
   const auto t_frame_start = timing_now(timing);
   if (timing && s_havePreviousFrameStart)
   {
      s_accFrameInterval += t_frame_start - s_previousFrameStart;
      ++s_frameIntervals;
   }
   s_previousFrameStart = t_frame_start;
   s_havePreviousFrameStart = timing;

   // SET_HW_RENDER has no synchronous error return for context_reset(). Avoid
   // entering the engine with unattached renderers if GL/FBO setup failed.
   if (!g_context_ready)
   {
      if (video_cb)
         video_cb(nullptr, 0, 0, 0);
      return;
   }

   // Check if options were changed (also while the menu was open)
   bool options_updated = false;
   environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &options_updated);
   if (options_updated || g_core_options_update_pending)
   {
      g_core_options_update_pending = false;
      float old_multiplier = g_options.resolution_multiplier;
      bool old_widescreen = g_options.widescreen;
      bool old_wide_background = g_options.wide_background;
      int old_upscale_mode = g_options.upscale_mode;
      bool old_legacy_sound_dsp = g_options.legacy_sound_dsp;
      bool old_service_on_sticks = g_options.service_on_sticks;
      bool old_sound_enable = g_options.sound_enable;
      EmulationThreading old_emulation_threading = g_options.emulation_threading;
      unsigned old_crosshairs = g_options.crosshairs;
      DrivingLayout old_driving_layout = g_options.driving_layout;
      Renderer3D old_renderer_3d = g_options.renderer_3d;
      char old_renderer[sizeof(g_options.renderer)];
      bool old_legacy_multi_texture = g_options.legacy_multi_texture;
      bool old_quad_rendering = g_options.quad_rendering;
      int old_crt_colors = g_options.crt_colors;
      int old_supersampling = g_options.supersampling;
      bool old_no_white_flash = g_options.no_white_flash;
      AVTimingMode old_av_timing_mode = g_options.av_timing_mode;
      bool old_star_wars_upright_x_inversion =
         g_options.star_wars_upright_x_inversion;
      bool old_force_feedback = g_options.force_feedback;
      bool old_link_cable = g_options.link_cable;
      bool old_network_board = g_options.network_board;
      unsigned old_network_cabinets = g_options.network_cabinets;

      strlcpy(old_renderer, g_options.renderer, sizeof(old_renderer));
      update_core_options();
      configure_network_topology();
      ppc_set_jit_enabled(g_options.jit_enable);
      update_core_option_visibility();

      // Linked Cabinets and the NVRAM settings take effect at the next machine
      // reset: do it now, as the standalone emulator would need a restart.
      const bool network_changed =
         g_options.network_board != old_network_board ||
         (link_in_session() && g_options.link_cable != old_link_cable) ||
         (g_options.network_board &&
          g_options.network_cabinets != old_network_cabinets);
      const bool nvram_changed =
         g_nvram_initialized && apply_configured_nvram_settings();
      if ((network_changed || nvram_changed) && !g_first_run)
      {
         wrapper.Reset();
         serialize_nvram();
         update_star_wars_cabinet_orientation();
         notify_frontend(network_changed
            ? "Network settings applied; the machine was reset."
            : "NVRAM settings applied; the machine was reset.");
      }

      if (g_options.widescreen != old_widescreen)
      {
         // The output width changes too: retro_run() below resizes the renderers and
         // sends the new geometry (frame size and aspect ratio) to the frontend.
         wrapper.SetWidescreen(g_options.widescreen, g_options.wide_background);
      }
      else if (g_options.wide_background != old_wide_background)
      {
         // Render2D reads WideBackground every frame: no reinit needed.
         wrapper.SetWidescreen(g_options.widescreen, g_options.wide_background);
      }

      if (g_options.upscale_mode != old_upscale_mode ||
          strcmp(g_options.renderer, old_renderer) != 0 ||
          g_options.renderer_3d != old_renderer_3d ||
          g_options.legacy_multi_texture != old_legacy_multi_texture ||
          g_options.quad_rendering != old_quad_rendering ||
          g_options.crt_colors != old_crt_colors ||
          g_options.supersampling != old_supersampling ||
          g_options.no_white_flash != old_no_white_flash ||
          g_options.legacy_sound_dsp != old_legacy_sound_dsp)
      {
         static const struct retro_message message = {
            "Renderer/audio engine changes will apply after restarting the content.", 180
         };
         environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&message);
      }

      if (g_options.star_wars_upright_x_inversion !=
          old_star_wars_upright_x_inversion && log_cb)
      {
         log_cb(RETRO_LOG_INFO,
                "[Supermodel] Star Wars Upright X-axis inversion %s.\n",
                g_options.star_wars_upright_x_inversion
                   ? "enabled" : "disabled");
      }

      if (g_options.av_timing_mode != old_av_timing_mode)
      {
         static const struct retro_message message = {
            "Model 3 Timing Mode will apply after restarting the content.", 180
         };
         environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&message);
      }

      if (g_options.resolution_multiplier != old_multiplier)
      {
         last_width  = 0;
         last_height = 0;

         struct retro_system_av_info av_info;
         retro_get_system_av_info(&av_info);
         environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av_info);
      }

      if (g_options.service_on_sticks != old_service_on_sticks)
      {
         wrapper.SetServiceOnSticks(g_options.service_on_sticks);
         set_input_descriptors(g_options.service_on_sticks);
      }

      if (g_options.crosshairs != old_crosshairs)
         wrapper.SetCrosshairs(effective_crosshair_mask());

      if (g_options.driving_layout != old_driving_layout)
         wrapper.ApplyDrivingLayout();

      if (g_options.sound_enable != old_sound_enable)
      {
         static const struct retro_message message = {
            "Sound Enable will apply after restarting the content.", 180
         };
         environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&message);
      }

      if (g_options.emulation_threading != old_emulation_threading)
      {
         static const struct retro_message message = {
            "Emulation Threading will apply after restarting the content.", 180
         };
         environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&message);
      }

      wrapper.SetSoundVolume(g_options.sound_volume);
      wrapper.SetMusicVolume(g_options.music_volume);


      auto libretroInput = std::static_pointer_cast<CLibretroInputSystem>(wrapper.getInputSystem());
      if (libretroInput) {
         libretroInput->SetFFBEnabled(g_options.force_feedback);
         
         // If we just disabled it, kill any active vibration immediately
         if (!g_options.force_feedback)
            libretroInput->StopAllRumble();
      }

      // Turning it off applies immediately; turning it on needs the drive
      // board restarted with ForceFeedback set.
      if (g_options.force_feedback && !old_force_feedback &&
          !g_ffb_drive_board_enabled)
      {
         static const struct retro_message message = {
            "Force Feedback will apply after restarting the content.", 180
         };
         environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, (void *)&message);
      }
   }

   // NVRAM Loading: Do this on first frame, AFTER RetroArch has loaded .srm
   if (g_first_run)
   {
      g_first_run = false;

      // Apply initial volume settings now that the emulator is fully initialized
      wrapper.SetSoundVolume(g_options.sound_volume);
      wrapper.SetMusicVolume(g_options.music_volume);
        
      log_cb(RETRO_LOG_INFO, "[Supermodel] First frame - checking NVRAM buffer...\n");
        
      // Check if buffer has valid block file data (first 16 bytes shouldn't all be zero)
      bool has_nvram = false;
      for (int i = 0; i < 16 && !has_nvram; i++)
         has_nvram = (g_nvram_buffer[i] != 0);
        
      char native_nvram_path[4096];
      const bool has_native_nvram = native_nvram_exists(
            native_nvram_path, sizeof(native_nvram_path));

      if (has_nvram)
      {
         log_cb(RETRO_LOG_INFO, "[Supermodel] Loading NVRAM from frontend .srm save RAM\n");
         if (has_native_nvram)
            log_cb(RETRO_LOG_WARN,
                   "[Supermodel] Both .srm save RAM and native .nv found; using .srm and ignoring %s\n",
                   native_nvram_path);

         g_nvram_initialized = unserialize_nvram("frontend .srm save RAM", true);
      }
      else if (has_native_nvram)
      {
         log_cb(RETRO_LOG_INFO,
                "[Supermodel] No frontend .srm data; importing native NVRAM from %s\n",
                native_nvram_path);
         g_nvram_initialized = import_native_nvram(native_nvram_path) &&
               unserialize_nvram("native .nv file", false);
         if (!g_nvram_initialized)
         {
            memset(g_nvram_buffer, 0, sizeof(g_nvram_buffer));
            log_cb(RETRO_LOG_WARN,
                   "[Supermodel] Native .nv is invalid; ignoring it and initializing new .srm save RAM\n");
            g_nvram_initialized = true;
            initialize_new_nvram();
         }
      }
      else
      {
         log_cb(RETRO_LOG_INFO, "[Supermodel] No NVRAM data found, using defaults\n");
         g_nvram_initialized = true;
         initialize_new_nvram();
      }

      apply_configured_nvram_settings();
      update_star_wars_cabinet_orientation();
   }

   /* Who is linked is known since this frame started */
   if (net_link_cabinets() > g_link_cabinets && !net_link_ready())
   {
      configure_network_topology();
      apply_configured_nvram_settings();
      wrapper.Reset();
      serialize_nvram();
      update_star_wars_cabinet_orientation();
   }
   if (net_link_failed())
      notify_frontend("The link between the cabinets has ended. Restart to link them again.");

    if (input_poll_cb) input_poll_cb();

   // Frame skip: determine whether to skip GPU rendering this frame
   // Uses modulo to create consistent (skip N, render 1) pattern
   // frameskip=1: S,R,S,R... (render 1 per 2 frames)
   // frameskip=2: S,S,R,S,S,R... (render 1 per 3 frames)
   // frameskip=3: S,S,S,R,S,S,S,R... (render 1 per 4 frames)
   bool skipRender = false;
   if (g_options.frameskip > 0)
   {
      g_skip_counter = (g_skip_counter + 1) % (g_options.frameskip + 1);
      skipRender = (g_skip_counter != 0);  // Render only when counter == 0
   }

   // target: the whole output frame; view: the 4:3 game area centred in it.
   unsigned view_w, view_h, target_w, target_h;
   get_video_dimensions(view_w, view_h, target_w, target_h);

   // Only update the screen size and geometry when something actually changed.
   const float target_aspect = effective_aspect_ratio();
   if (target_w != last_width || target_h != last_height ||
       target_aspect != last_aspect_ratio) {
      if (target_w != last_width || target_h != last_height)
         wrapper.UpdateScreenSize(view_w, view_h, target_w, target_h);

      struct retro_game_geometry geometry;
      geometry.base_width   = target_w;
      geometry.base_height  = target_h;
      get_maximum_video_dimensions(geometry.max_width, geometry.max_height);
      geometry.aspect_ratio = target_aspect;

      environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &geometry);

      last_width  = target_w;
      last_height = target_h;
      last_aspect_ratio = target_aspect;
   }

   const Game &game = wrapper.getGame();
   restore_driving_raw_inputs(game);
   // Absolute pointers (mouse, light gun) map onto the 4:3 game area.
   wrapper.Inputs->Poll(&game, wrapper.getXOffset(), wrapper.getYOffset(), view_w, view_h);
   apply_driving_analog_ranges(game);

   // The frame is rendered straight into the frontend's framebuffer. It is queried
   // every frame, as the frontend may cycle through several.
   const GLuint frame_fbo = g_rhi ? 0 : wrapper.getHwRender().get_current_framebuffer();
   wrapper.SetFrameTarget(frame_fbo);

   if (skipRender)
   {
      // Skipped frame: run emulation logic only, no GL work at all.
      // video_cb(NULL) tells RetroArch to reuse the last displayed frame.
      wrapper.Supermodel(game, true);
      video_cb(NULL, target_w, target_h, 0);
   }
   else if (g_rhi && !g_rhi->frame_begin())
   {
      // Nothing to draw into, the machine goes on
      wrapper.Supermodel(game, true);
      video_cb(NULL, target_w, target_h, 0);
   }
   else
   {
      if (!g_rhi)
      {
         // Full render: reset GL state, clear FBO, run emulation + rendering
         glBindFramebuffer(GL_FRAMEBUFFER, frame_fbo);

         glDisable(GL_SCISSOR_TEST);
         glDisable(GL_STENCIL_TEST);
         glEnable(GL_DEPTH_TEST);
         glDepthFunc(GL_LESS);
         glDepthMask(GL_TRUE);
         glDisable(GL_BLEND);
         glDisable(GL_CULL_FACE);
         glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

         glViewport(0, 0, target_w, target_h);
         // Render2D re-enables the scissor test after clearing its target. The box is
         // global GL state and must cover the supersampled render FBO, as standalone
         // scales its scissor by the supersampling factor. At base size a 2x source
         // would be clipped to its lower-left quarter before SuperAA resolves it.
         const unsigned render_scale =
            static_cast<unsigned>(std::max(1, wrapper.getAaValue()));
         glScissor(0, 0, target_w * render_scale, target_h * render_scale);

         glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
         glClearDepth(1.0);
         glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
      }

#if defined(CORE_GLES)
      // Collect previous frame's GPU time (non-blocking: result from 1 frame ago)
      if (timing && s_gpuQueryOK) {
          int readSlot = s_gpuSlot ^ 1;
          GLuint available = 0;
          glGetQueryObjectuivEXT(s_gpuQuery[readSlot], GL_QUERY_RESULT_AVAILABLE_EXT, &available);
          if (available) {
              GLuint64 elapsed = 0;
              glGetQueryObjectui64vEXT(s_gpuQuery[readSlot], GL_QUERY_RESULT_EXT, &elapsed);
              s_gpuMs = elapsed / 1000000.0f;
          }
          glBeginQueryEXT(GL_TIME_ELAPSED_EXT, s_gpuQuery[s_gpuSlot]);
      }
#endif

      wrapper.Supermodel(game, false);

#if defined(CORE_GLES)
      if (timing && s_gpuQueryOK) {
          glEndQueryEXT(GL_TIME_ELAPSED_EXT);
          s_gpuSlot ^= 1;
      }
#endif

      if (!g_rhi)
      {
         glViewport(0, 0, target_w, target_h);
         glBindFramebuffer(GL_FRAMEBUFFER, frame_fbo);
      }

      // The overlay is an ImGui NewFrame + Render + a draw call, so it only
      // runs when enabled.
      const FrameTimings t = timing ? wrapper.GetTimings() : FrameTimings();
      const auto t_overlay_start = timing_now(timing);
      if (g_options.timing_overlay)
      {
         Libretro_DrawTimingOverlay(t, s_frontendTimings,
                                    target_w, target_h,
                                    wrapper.GetFramesPerSecond(), s_gpuMs);
      }
      const auto t_overlay_end = timing_now(timing);

      if (g_rhi)
         g_rhi->frame_end();
      else
      {
         glDisable(GL_SCISSOR_TEST);
         glDisable(GL_STENCIL_TEST);
         glDisable(GL_DEPTH_TEST);
      }

      // The overlay above and video_cb below are invisible to
      // CModel3's own "Total" — and it is exactly what the standalone build does
      // not do. video_cb is where RetroArch runs its shader chain (a curved CRT
      // preset at display resolution is not free on V3D) and waits for vsync.
      const auto t_post = timing_now(timing);
      video_cb(RETRO_HW_FRAME_BUFFER_VALID, target_w, target_h, 0);
      const auto t_end = timing_now(timing);

      if (!timing)
         return;

      // Average over the period, never a single sample: with frameskip the render
      // runs on 1 frame in N, and any fixed sampling period that shares a factor
      // with N always lands on the same phase of the cycle and lies to you.
      // renderTicks is also stale on skipped frames (Model3 only writes it when it
      // actually renders), so it is averaged over rendered frames only.
      static uint64_t acc_run = 0, acc_emu = 0, acc_present = 0, max_run = 0;
      static uint64_t acc_engine = 0, acc_audio = 0, acc_overlay = 0;
      static uint64_t acc_ppc = 0, acc_render = 0;
      static unsigned rendered = 0, log_frames = 0;

      const uint64_t emu     = t_post - t_frame_start;
      const uint64_t present = t_end - t_post;

      acc_emu     += emu;
      acc_present += present;
      acc_run     += emu + present;
      acc_engine  += wrapper.GetLastEngineTicks();
      acc_audio   += wrapper.GetLastAudioSubmitTicks();
      acc_overlay += t_overlay_end - t_overlay_start;
      if (emu + present > max_run) max_run = emu + present;
      acc_ppc += t.ppcTicks;
      if (!skipRender) { acc_render += t.renderTicks; rendered++; }

      if (++log_frames >= 61) {   // 61: coprime with every frameskip cycle (1..4)
         LibretroFrontendTimings &ft = s_frontendTimings;
         const double interval = s_frameIntervals ? (double)s_accFrameInterval / s_frameIntervals : 0.0;
         const double scale = interval > 0.0 ? 100.0 / (interval * log_frames) : 0.0;
         ft.frameIntervalTicks = (uint64_t)interval;
         ft.engine        = (float)(acc_engine * scale);
         ft.audioSubmit   = (float)(acc_audio * scale);
         ft.overlay       = (float)(acc_overlay * scale);
         ft.core          = (float)(acc_emu * scale);
         ft.other         = std::max(0.0f, ft.core - ft.engine - ft.audioSubmit - ft.overlay);
         ft.present       = (float)(acc_present * scale);
         ft.retroRun      = (float)(acc_run * scale);
         ft.worstRetroRun = (float)(max_run * scale * log_frames);
         s_accFrameInterval = 0;
         s_frameIntervals = 0;
         log_cb(RETRO_LOG_INFO,
                   "[Timing] %% of a frame, avg over %u | PPC:%5.1f  Render:%5.1f (%u drawn)  "
                   "engine:%5.1f  audio:%5.1f  overlay:%5.1f  other:%5.1f  "
                   "core:%5.1f  present:%5.1f  retro_run:%5.1f  worst:%5.1f\n",
                   log_frames,
                   acc_ppc * scale,
                   rendered ? acc_render * scale * log_frames / rendered : 0.0, rendered,
                   ft.engine, ft.audioSubmit, ft.overlay, ft.other,
                   ft.core, ft.present, ft.retroRun, ft.worstRetroRun);
         log_frames = 0; rendered = 0;
         acc_run = acc_emu = acc_present = max_run = 0;
         acc_engine = acc_audio = acc_overlay = 0;
         acc_ppc = acc_render = 0;
      }
   }
}

void retro_run(void)
{
   net_link_begin_frame();
   run_frame();
   net_link_end_frame();
}

// --- Save States ---

static void write_save_state(blockfile_t *state,
                             bool includeHeader,
                             bool includeIntegrity)
{
    if (includeHeader)
    {
        blockfile_new_block(state, SAVE_STATE_HEADER_BLOCK,
                            "Supermodel Version " SUPERMODEL_VERSION);
        blockfile_write(state, &SAVE_STATE_FILE_VERSION, sizeof(SAVE_STATE_FILE_VERSION));
        blockfile_write_string(state, wrapper.getGame().name.c_str());
    }
    wrapper.getEmulator()->SaveState(state);
    if (includeIntegrity)
    {
        const uint32_t emptyChecksum = 0;
        blockfile_new_block(state, SAVE_STATE_INTEGRITY_BLOCK,
                            "Libretro state truncation and corruption detection");
        blockfile_write(state, &SAVE_STATE_INTEGRITY_VERSION,
                        sizeof(SAVE_STATE_INTEGRITY_VERSION));
        blockfile_write(state, &emptyChecksum, sizeof(emptyChecksum));
    }
}

size_t retro_serialize_size(void)
{
    if (g_cached_serialize_size > 0)
        return g_cached_serialize_size;
    
    if (wrapper.getEmulator() != nullptr)
    {
        blockfile_t counter;
        blockfile_measure(&counter);
        wrapper.PauseMachine();
        write_save_state(&counter, true, true);
        wrapper.ResumeMachine();
        g_cached_serialize_size = counter.error ? 0 : counter.offset;
    }
    return g_cached_serialize_size;
}

static bool serialize_state(void* data, size_t size)
{
    if (!data || wrapper.getEmulator() == nullptr)
        return false;

    const size_t requiredSize = retro_serialize_size();
    if (requiredSize == 0 || size < requiredSize)
    {
        log_cb(RETRO_LOG_ERROR,
               "[Supermodel] Save State buffer is too small (%zu supplied, %zu required)\n",
               size, requiredSize);
        return false;
    }

    blockfile_t mem;
    blockfile_open_write(&mem, data, requiredSize);
    write_save_state(&mem, true, true);
    if (!blockfile_finish(&mem) || mem.offset != requiredSize)
    {
        log_cb(RETRO_LOG_ERROR, "[Supermodel] Failed to serialize complete Save State\n");
        return false;
    }

    blockfile_open_read(&mem, data, requiredSize);
    if (!blockfile_find_block(&mem, SAVE_STATE_INTEGRITY_BLOCK))
        return false;
    uint32_t integrityVersion = 0;
    if (!blockfile_read(&mem, &integrityVersion, sizeof(integrityVersion)) ||
        integrityVersion != SAVE_STATE_INTEGRITY_VERSION)
        return false;

    const size_t checksumOffset = mem.offset;
    if (checksumOffset > std::numeric_limits<uInt>::max())
        return false;
    uLong checksum = crc32(0L, Z_NULL, 0);
    checksum = crc32(checksum, static_cast<const Bytef*>(data),
                     static_cast<uInt>(checksumOffset));
    const uint32_t storedChecksum = static_cast<uint32_t>(checksum);
    std::memcpy(static_cast<uint8_t*>(data) + checksumOffset,
                &storedChecksum, sizeof(storedChecksum));
    return true;
}

bool retro_serialize(void* data, size_t size)
{
    wrapper.PauseMachine();
    const bool ok = serialize_state(data, size);
    wrapper.ResumeMachine();
    return ok;
}

static bool unserialize_state(const void* data, size_t size)
{
    if (!data || size == 0 || wrapper.getEmulator() == nullptr)
        return false;

    // Preflight the complete block layout before touching emulator state.
    // This prevents a truncated or structurally corrupt buffer from leaving
    // the running machine partially restored.
    blockfile_t layout;
    blockfile_t mem;
    blockfile_open_read(&mem, data, size);
    bool hasCurrentLayout    = false;
    bool hasStandaloneLayout = false;
    bool hasLegacyLayout     = false;
    for (unsigned i = 0; i < 3 && !hasCurrentLayout && !hasStandaloneLayout && !hasLegacyLayout; i++)
    {
        blockfile_measure(&layout);
        write_save_state(&layout, i < 2, i < 1);
        // States saved before these blocks were added are complete without them
        static const char *const optional[] = { "WheelBoardServo", NET_BOARD_STATE_BLOCK, NULL };
        const bool matches = blockfile_finish(&layout) &&
            blockfile_matches(&mem, &layout, optional);
        hasCurrentLayout    = matches && i == 0;
        hasStandaloneLayout = matches && i == 1;
        hasLegacyLayout     = matches && i == 2;
    }
    if (!hasCurrentLayout && !hasStandaloneLayout && !hasLegacyLayout)
    {
        log_cb(RETRO_LOG_ERROR,
               "[Supermodel] Save State has an invalid or incompatible block layout\n");
        return false;
    }

    if (hasCurrentLayout || hasStandaloneLayout)
    {
        if (!blockfile_find_block(&mem, SAVE_STATE_HEADER_BLOCK))
            return false;

        int32_t fileVersion = -1;
        const std::string& expectedGame = wrapper.getGame().name;
        std::vector<char> storedGame(expectedGame.size() + 1, '\0');
        if (!blockfile_read(&mem, &fileVersion, sizeof(fileVersion)) ||
            !blockfile_read(&mem, storedGame.data(), storedGame.size()) ||
            fileVersion != SAVE_STATE_FILE_VERSION ||
            storedGame.back() != '\0' ||
            expectedGame != storedGame.data())
        {
            log_cb(RETRO_LOG_ERROR,
                   "[Supermodel] Save State version or ROM set does not match the running content\n");
            return false;
        }

        if (hasCurrentLayout)
        {
            if (!blockfile_find_block(&mem, SAVE_STATE_INTEGRITY_BLOCK))
                return false;
            uint32_t integrityVersion = 0;
            uint32_t storedChecksum = 0;
            if (!blockfile_read(&mem, &integrityVersion, sizeof(integrityVersion)) ||
                integrityVersion != SAVE_STATE_INTEGRITY_VERSION)
                return false;
            const size_t checksumOffset = mem.offset;
            if (!blockfile_read(&mem, &storedChecksum, sizeof(storedChecksum)))
                return false;
            if (checksumOffset > std::numeric_limits<uInt>::max())
                return false;
            uLong checksum = crc32(0L, Z_NULL, 0);
            checksum = crc32(checksum, static_cast<const Bytef*>(data),
                             static_cast<uInt>(checksumOffset));
            const uint32_t calculatedChecksum =
                static_cast<uint32_t>(checksum);
            if (storedChecksum != calculatedChecksum)
            {
                log_cb(RETRO_LOG_ERROR,
                       "[Supermodel] Save State checksum mismatch; state is truncated or corrupt\n");
                return false;
            }
        }
        else
        {
            log_cb(RETRO_LOG_INFO,
                   "[Supermodel] Loading standalone-compatible Save State without Libretro checksum\n");
        }
    }
    else
    {
        log_cb(RETRO_LOG_WARN,
               "[Supermodel] Loading legacy Libretro Save State without version or ROM-set metadata\n");
    }

    wrapper.getEmulator()->LoadState(&mem);
    if (mem.error)
    {
        log_cb(RETRO_LOG_ERROR, "[Supermodel] Save State data ended unexpectedly while loading\n");
        return false;
    }
    // The state carries its own NVRAM, cabinet type included.
    update_star_wars_cabinet_orientation();
    return true;
}

bool retro_unserialize(const void* data, size_t size)
{
    wrapper.PauseMachine();
    const bool ok = unserialize_state(data, size);
    wrapper.ResumeMachine();
    return ok;
}

// --- Input Descriptors & Callbacks ---
void set_input_descriptors(bool service_on_sticks)
{
   struct retro_input_descriptor desc[] = {
      // Player 1 - D-Pad
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "D-Pad Left / View 3" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up / View 1 / View Change" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "D-Pad Right / View 4" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down / View 2" },

      // Player 1 - Face buttons
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "Punch / Handbrake / Rear Brake" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "Kick / Music Select" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Guard / Neutral Gear" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Escape" },

      // Player 1 - Start / Coin
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Start" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin" },

      // Player 1 - Shoulder buttons (role depends on mapping option)
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,
            service_on_sticks ? "Gear Shift Down" : "Test (Test Menu)" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,
            service_on_sticks ? "Gear Shift Up" : "Service" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,
            service_on_sticks ? "Brake" : "Test 2" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,
            service_on_sticks ? "Accelerator" : "Service 2" },

      // Player 1 - Stick clicks (role depends on mapping option)
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3,
            service_on_sticks ? "Test (Test Menu)" : "L3" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3,
            service_on_sticks ? "Service" : "R3" },

      // Player 1 - Analog
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_X, "Steering / Move X" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_Y, "Move Y" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Right Stick X / Gear Gate" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Right Stick Y / Gear Shift" },

      // Player 2 - D-Pad
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "P2 D-Pad Left" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "P2 D-Pad Up" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "P2 D-Pad Right" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "P2 D-Pad Down" },

      // Player 2 - Face buttons
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "P2 Punch" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "P2 Kick" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "P2 Guard" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "P2 Escape" },

      // Player 2 - Start / Coin
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "P2 Start" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "P2 Coin" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3,     "P2 Test" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3,     "P2 Service" },

      { 0, 0, 0, 0, NULL },
   };
   environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, desc);
}

void retro_set_environment(retro_environment_t cb)
{
   environ_cb = cb;

   // 1. VFS Interface
   struct retro_vfs_interface_info vfs_iface_info;
   vfs_iface_info.required_interface_version = 2;
   vfs_iface_info.iface                      = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs_iface_info))
      filestream_vfs_init(&vfs_iface_info);

   // 2. Core options, including the generated per-game NVRAM and network settings
   register_core_options();
   struct retro_core_options_update_display_callback display_callback = {
      update_display_cb
   };
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK,
              &display_callback);
   g_visible_nvram_enabled = -1;
   g_visible_nvram_game.clear();
   g_visible_network_game.assign(1, '\1');
   g_visible_network_role_managed = -1;
   g_visible_lost_world_options = -1;

   // 3. Variable Update Check
   bool dummy = false;
   environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &dummy);
   g_core_options_update_pending = false;
   
   // 4. Input Descriptors
   set_input_descriptors(g_options.service_on_sticks); 
}

void retro_set_audio_sample(retro_audio_sample_t cb)
{
   audio_cb = cb;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb)
{
   audio_batch_cb = cb;
}

void retro_set_input_poll(retro_input_poll_t cb)
{
   input_poll_cb = cb;
}

void retro_set_input_state(retro_input_state_t cb)
{
   input_state_cb = cb;
}

void retro_set_video_refresh(retro_video_refresh_t cb)
{
   video_cb = cb;
}

// --- Stubs (Unused) ---

void retro_reset(void)
{
   if (wrapper.getEmulator() == nullptr) return;
   // Restart applies the pending option changes too, then resets once.
   update_core_options();
   net_link_refresh();
   configure_network_topology();
   update_core_option_visibility();
   if (g_nvram_initialized) apply_configured_nvram_settings();
   wrapper.Reset();
   if (g_nvram_initialized)
   {
      serialize_nvram();
      update_star_wars_cabinet_orientation();
   }
   g_core_options_update_pending = false;
}
bool retro_load_game_special(unsigned, const struct retro_game_info *, size_t) { return false; }
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned, bool, const char *) {}
void* retro_get_memory_data(unsigned id)
{
    if (id == RETRO_MEMORY_SAVE_RAM)
    {
        // Before the first frame the frontend may be about to populate this
        // buffer from .srm. Only export emulator state after initial import.
        if (g_nvram_initialized && wrapper.getEmulator() != nullptr)
        {
            serialize_nvram();
        }
        return g_nvram_buffer;
    }
    return nullptr;
}

size_t retro_get_memory_size(unsigned id)
{
    return (id == RETRO_MEMORY_SAVE_RAM) ? NVRAM_BUFFER_SIZE : 0;
}
unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }
