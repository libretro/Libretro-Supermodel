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
 * libretroSession.c
 *
 * A game that runs.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <compat/msvc.h>
#include <compat/strl.h>
#include <features/features_cpu.h>
#include <file/file_path.h>
#include <formats/rbmp.h>
#include <retro_miscellaneous.h>
#include <streams/file_stream.h>

#include "GameLoader.h"
#include "Graphics/New3D/New3D.h"
#include "Graphics/Render2D.h"
#include "Graphics/Render3D.h"
#include "Graphics/RHI/rhi.h"
#include "OSD/Audio.h"
#include "OSD/Logger.h"
#include "OSD/Outputs.h"
#include "OSD/Video.h"
#include "Util/Config.h"
#include "Version.h"

#include "BundledGamesXml.h"
#include "BundledSupermodelIni.h"
#include "CoreOptionsTypes.h"
#include "gl_api.h"
#include "libretro_cbs.h"
#include "libretroConfig.h"
#include "libretroCrosshair.h"
#include "libretroSession.h"
#include "libretroState.h"

#ifdef ANDROID
#include <android/log.h>
#endif

session_t session = { NULL, NULL, { 0 }, FRAME_RATE_60_HZ, 0, 0, 0, 0, 1, 0, 44100, 1, 0, 0, 0 };

static config_t    config;
static inputs_t    inputs;
static outputs_t   outputs;
static rom_set_t  *rom_set;         /* until the machine has the ROMs */

static render2d_t  render2d;
static render3d_t  render3d;
static super_aa_t  super_aa;
static bool        have_renderers;
static uint32_t   *board_picture;     /* drawn without the GPU for a renderer that can't */
static GLuint      render_target;   /* the frontend's framebuffer */
static bool        textures_lost;   /* new ones have to be given the game's textures */

static unsigned    crosshairs;      /* a bit for each player */
static unsigned    state_slot;
static bool        paused;

static char ini_path[PATH_MAX_LENGTH];
static char games_path[PATH_MAX_LENGTH];
static char music_path[PATH_MAX_LENGTH];
static char assets_directory[PATH_MAX_LENGTH];
static char saves_directory[PATH_MAX_LENGTH];

/* All that the emulator has to say goes to the frontend's log */
static void log_to_frontend(enum log_level level, const char *format, va_list args)
{
   char text[2048];

   vsnprintf(text, sizeof(text), format, args);
#ifdef ANDROID
   __android_log_write(level == LOG_LEVEL_ERROR ? ANDROID_LOG_ERROR
         : level == LOG_LEVEL_INFO ? ANDROID_LOG_INFO : ANDROID_LOG_DEBUG, "SupermodelCore", text);
#endif
   if (level == LOG_LEVEL_DEBUG)
      log_cb(RETRO_LOG_DEBUG, "%s", text);
   else
      log_cb(level == LOG_LEVEL_ERROR ? RETRO_LOG_ERROR : RETRO_LOG_INFO, "%s\n", text);
}

/******************************************************************************
 Files
******************************************************************************/

/*
 * A file of the system directory, or of Config in it, where the first builds of this
 * core had them. With neither it is written to the first from what is built in.
 */
static void find_file(char *path, const char *directory, const char *name, const void *data, unsigned size)
{
   char old[PATH_MAX_LENGTH];

   fill_pathname_join(path, directory, name, PATH_MAX_LENGTH);
   if (path_is_valid(path))
      return;
   fill_pathname_join(old, directory, "Config", sizeof(old));
   strlcat(old, "/", sizeof(old));
   strlcat(old, name, sizeof(old));
   if (path_is_valid(old))
      strlcpy(path, old, PATH_MAX_LENGTH);
   else if (data && filestream_write_file(path, data, size))
      InfoLog("[Supermodel] Extracted bundled asset: %s", path);
}

void session_set_paths(const char *system_directory, const char *save_directory)
{
   SetLogSink(log_to_frontend);
   path_mkdir(system_directory);
   find_file(ini_path,   system_directory, "Supermodel.ini", bundled_supermodel_ini, bundled_supermodel_ini_len);
   find_file(games_path, system_directory, "Games.xml", bundled_games_xml, bundled_games_xml_len);
   find_file(music_path, system_directory, "Music.xml", NULL, 0);
   fill_pathname_join(assets_directory, system_directory, "Assets", sizeof(assets_directory));
   strlcpy(saves_directory, save_directory, sizeof(saves_directory));
   InfoLog("[Supermodel] Games.xml: %s", games_path);
   InfoLog("[Supermodel] Supermodel.ini: %s", ini_path);
}

/* Looks for the game in the text of a Games.xml, which is freed */
static bool find_game(char *xml, size_t size, const char *name, const char *path)
{
   rom_set = rom_set_open(&session.game, xml, size, name, path);
   return rom_set != NULL;
}

static bool open_game(const char *path)
{
   char *xml    = NULL;
   int64_t size = 0;

   if (filestream_read_file(games_path, (void **)&xml, &size) && size > 0)
   {
      InfoLog("Loaded Games.xml (%s)", games_path);
      if (find_game(xml, (size_t)size, games_path, path))
         return true;
      /* The file can be of an older build, which had fewer games */
   }
   else
      free(xml);

   /* A copy, as reading it changes it */
   InfoLog("Using bundled Games.xml");
   if (!(xml = (char *)malloc((size_t)bundled_games_xml_len + 1)))
      return false;
   memcpy(xml, bundled_games_xml, bundled_games_xml_len);
   xml[bundled_games_xml_len] = '\0';
   return find_game(xml, bundled_games_xml_len, "Games.xml", path);
}

/* The defaults, what Supermodel.ini has for all games and for this one, and then the
 * core options */
static void load_config(void)
{
   void *ini    = NULL;
   int64_t size = 0;

   config_free(&config);
   config_set_defaults(&config);
   if (filestream_exists(ini_path) && filestream_read_file(ini_path, &ini, &size) && ini)
   {
      InfoLog("Using configuration file: %s", ini_path);
      config_set_ini(&config, (const char *)ini, "Global", ini_path);
      config_set_ini(&config, (const char *)ini, session.game.name, NULL);
   }
   free(ini);

   config_apply_layouts(&config, session.game.inputs);
   config_set_int(&config,  "UpscaleMode",      g_options.upscale_mode);
   config_set_bool(&config, "QuadRendering",    g_options.quad_rendering);
   config_set_bool(&config, "EdgeAntiAliasing", g_options.edge_antialiasing);
   config_set_int(&config,  "Supersampling",    g_options.supersampling);
   config_set_bool(&config, "NoWhiteFlash",     g_options.no_white_flash);
   config_set_bool(&config, "EmulateSound",     g_options.sound_enable);
   config_set_bool(&config, "ForceFeedback",    g_options.force_feedback);   /* for the drive board */
   config_set_int(&config,  "CRTcolors",        g_options.crt_colors);
   config_set_bool(&config, "MultiThreaded",    g_options.emulation_threading != EMULATION_SINGLE_THREAD);
   config_set_bool(&config, "GPUMultiThreaded", g_options.emulation_threading == EMULATION_MULTI_THREADED_GPU);
   InfoLog("Libretro emulation threading: MultiThreaded=%d, GPUMultiThreaded=%d",
         g_options.emulation_threading != EMULATION_SINGLE_THREAD,
         g_options.emulation_threading == EMULATION_MULTI_THREADED_GPU);
}

/* That of the machine, or what displays have */
static void set_frame_rate(void)
{
   float frames;

   session.frame_rate = g_options.av_timing_mode == AV_TIMING_NATIVE
      ? machine_frame_rate(session.machine) : FRAME_RATE_60_HZ;
   frames             = (float)(session.frame_rate / 1000000.0);
   config_set_float(&config, "RefreshRate", frames);
   config_set_float(&config, "SoundFreq",   frames);
   InfoLog("Libretro timing: %.6f Hz video", session.frame_rate / 1000000.0);
}

/******************************************************************************
 The game
******************************************************************************/

/* Those that have an option for one game. A Games.xml of the user may be older. */
static void choose_patches(const char *game, const char *name, bool active)
{
   if (     !strcmp(session.game.name, game)
         && !rom_set_choose_patches(rom_set, name, active) && active)
      ErrorLog("There are no patches '%s' in %s.", name, games_path);
}

bool session_load(const char *path)
{
   InfoLog("Supermodel Version " SUPERMODEL_VERSION);
   if (session.machine)
   {
      ErrorLog("A Supermodel session is already active.");
      return false;
   }
   if (!open_game(path))
      return false;
   load_config();
   /* What Model 2 games do when a shot is fired is up to the game's program */
   rom_set_choose_patches(rom_set, "no_white_flash", g_options.no_white_flash);
   choose_patches("srally2", "forest_course", g_options.forest_course);
   choose_patches("scudau",  "debug_menu",    g_options.debug_menu);
   session.aa = config_get_int(&config, "Supersampling", 1);

   if (!(session.machine = machine_create(&config, &session.game)))
      return false;
   set_frame_rate();
   inputs_init(&inputs);
   inputs_load(&inputs, &config);
   session.inputs = &inputs;
   return true;
}

bool session_start(void)
{
   unsigned width, height;
   struct retro_rumble_interface rumble;

   paused                  = false;
   session.audio_remainder = 0;
   session.skip_counter    = 0;
   if (environ_cb(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE, &rumble))
      inputs.devices.set_rumble = rumble.set_rumble_state;
   memset(&outputs, 0, sizeof(outputs));
   if (!machine_start(session.machine, rom_set, &inputs, &outputs))
      return false;
   rom_set_close(rom_set);
   rom_set = NULL;
   load_custom_music(music_path, &session.game);
   machine_audio_rate(session.machine, session.frame_rate, &session.audio_rate, &session.audio_rate_part);
   InfoLog("Libretro audio: %.3f Hz", (double)session.audio_rate / session.audio_rate_part);

   session.view_width  = config_get_unsigned(&config, "XResolution", 0);
   session.view_height = config_get_unsigned(&config, "YResolution", 0);
   if (machine_picture_size(session.machine, &width, &height))
   {
      session.view_width  = width;
      session.view_height = height;
   }
   session.width       = session.view_width;
   session.height      = session.view_height;
   return true;
}

void session_load_first_state(void)
{
   const char *state = config_get(&config, "InitStateFile", "");

   if (*state)
      state_load_file(session.machine, state);
}

void session_end(void)
{
   if (session.machine)
   {
      machine_wait(session.machine);
      /* While the frontend still takes them */
      if (session.inputs)
         input_devices_stop_effects(&inputs.devices);
      CloseAudio();
      machine_free(session.machine);
      session.machine = NULL;
   }
   if (session.inputs)
      inputs_free(&inputs);
   session.inputs = NULL;
   session_free_renderers();
   textures_lost = false;
   rom_set_close(rom_set);
   rom_set = NULL;
   memset(&session.game, 0, sizeof(session.game));
}

void session_reset(void)
{
   if (!session.machine)
      return;
   machine_wait(session.machine);
   /* The motors do not stop by themselves */
   input_devices_stop_effects(&inputs.devices);
   machine_reset(session.machine);
   session.audio_remainder = 0;
   InfoLog("The machine has been reset.");
}

/******************************************************************************
 The renderers
******************************************************************************/

/*
 * With OpenGL the context has to be current. When it goes away this can't wait for the
 * next one: there the names of these objects are those of the frontend's.
 */
void session_free_renderers(void)
{
   if (!have_renderers)
      return;
   machine_wait(session.machine);
   render2d_free(&render2d);
   free(board_picture);
   board_picture = NULL;
   if (session.machine)
      machine_detach_renderers(session.machine);
   if (render3d.free)
      render3d.free(render3d.real3d.object);
   memset(&render3d, 0, sizeof(render3d));
   super_aa_free(&super_aa);
   have_renderers = false;
   textures_lost  = true;
}

static bool configure_rhi(int crt_colors, int upscale_mode)
{
   const unsigned aa = (unsigned)MAX(1, session.aa);
   const bool model2 = session.machine->model1 || session.machine->model2;   /* the same renderer */
   const unsigned namco = session.machine->namco23 ? RHI_NAMCO23_PAGES : session.machine->namco22 ? RHI_NAMCO22_PAGES
         : session.machine->namco21 ? RHI_NAMCO21_PAGES : 0;
   const bool quads  = !model2 && !namco && config_get_bool(&config, "QuadRendering", false);
   const bool edges  = !model2 && !namco && config_get_bool(&config, "EdgeAntiAliasing", false);
   /* At the resolution of the Model 3 there is nothing to filter */
   const bool native = session.view_width * aa == 496 && session.view_height * aa == 384;
   rhi_config_t rhi;

   rhi.main_size     = RHI_PACK(session.width * aa, session.height * aa);
   rhi.output_size   = RHI_PACK(session.width, session.height);
   rhi.supersampling = (int)aa;
   rhi.tile_filter   = native ? 0 : upscale_mode;
   rhi.resolve       = aa > 1 || crt_colors != 0;
   rhi.quads         = quads && (g_rhi->caps() & RHI_CAP_QUADS);
   rhi.edges         = edges && (g_rhi->caps() & RHI_CAP_EDGES);
   rhi.model2        = model2 && (g_rhi->caps() & RHI_CAP_MODEL2);
   rhi.namco22       = (g_rhi->caps() & RHI_CAP_NAMCO22) ? namco : 0;
   if (edges && !rhi.edges)
      InfoLog("%s: no edge anti-aliasing here.", g_rhi->label);
   if (quads && !rhi.quads)
      InfoLog("%s: no quad rendering here, quads are drawn as triangles.", g_rhi->label);
   if (!g_rhi->configure(&rhi))
   {
      ErrorLog("%s: unable to set up %ux%u.", g_rhi->label, session.width * aa, session.height * aa);
      return false;
   }
   return true;
}

/* The width and height that a render target can have */
static unsigned max_picture_size(void)
{
   GLint size = 0;

   if (g_rhi)
      return 16384;           /* configure() says no if it is less */
   glGetIntegerv(GL_MAX_TEXTURE_SIZE, &size);
   return size > 0 ? (unsigned)size : 4096;
}

static bool create_render3d(void)
{
   new3d_config_t new3d;

   if (session.machine->namco21 || session.machine->namco22 || session.machine->namco23)
   {
      const bool wide  = config_get_bool(&config, "WideScreen", false);
      const bool there = session.machine->namco23 ? namco23_render_create(&render3d, g_rhi, wide)
            : session.machine->namco22 ? namco22_render_create(&render3d, g_rhi, wide) : namco21_render_create(&render3d, g_rhi, wide);
      const int system = session.machine->namco23 ? 23 : session.machine->namco22 ? 22 : 21;

      if (!there && g_rhi && (board_picture = (uint32_t *)calloc(NAMCO22_WIDTH * NAMCO22_HEIGHT, sizeof(*board_picture))) != NULL)
      {
         InfoLog("The picture of the Namco System %d is drawn without the GPU here, at its own resolution.", system);
         return true;
      }
      if (!there)
         ErrorLog("%s: no renderer for the Namco System %d.", g_rhi ? g_rhi->label : "OpenGL", system);
      return there;
   }
   if (session.machine->model1 || session.machine->model2)
   {
      if (!model2_render_create(&render3d, g_rhi, config_get_bool(&config, "WideScreen", false),
               session.machine->model2 && config_get_bool(&config, "QuadRendering", false)))
         InfoLog("The 3D of the Model %d is drawn without the GPU here, at its own resolution.", session.machine->model1 ? 1 : 2);
      return true;
   }
   new3d.rhi            = g_rhi;
   new3d.quads          = config_get_bool(&config, "QuadRendering", false);
   new3d.edges          = config_get_bool(&config, "EdgeAntiAliasing", false);
   new3d.wide_screen    = config_get_bool(&config, "WideScreen", false);
   new3d.no_white_flash = config_get_bool(&config, "NoWhiteFlash", false);
   return new3d_create(&render3d, &new3d);
}

bool session_create_renderers(void)
{
   const int crt_colors   = config_get_int(&config, "CRTcolors", 0);
   const int upscale_mode = config_get_int(&config, "UpscaleMode", 0);
   const int wanted       = config_get_int(&config, "Supersampling", 1);
   unsigned aa, x, y;
   GLuint target;

   session_free_renderers();
   session.aa = wanted;
   while (session.aa > 1 && MAX(session.width, session.height) * (unsigned)session.aa > max_picture_size())
      session.aa--;
   /* or there is not the memory */
   while (g_rhi && !configure_rhi(crt_colors, upscale_mode))
      if (--session.aa < 1)
         return false;
   if (session.aa < wanted)
      InfoLog("Supersampling is %dx: the GPU cannot do %dx at %ux%u.", session.aa, wanted, session.width, session.height);
   aa = (unsigned)session.aa;
   x  = (session.width - session.view_width) / 2 * aa;
   y  = (session.height - session.view_height) / 2 * aa;

   super_aa_init(&super_aa, session.aa, crt_colors, g_rhi);
   super_aa_resize(&super_aa, (int)session.width, (int)session.height);
   render2d_init(&render2d, g_rhi);
   have_renderers = true;
   if (!create_render3d())
   {
      ErrorLog("No memory for the 3D renderer.");
      return false;
   }

   /* 0 without supersampling or CRT colours, see session_set_target() */
   target = super_aa_target(&super_aa);
   render2d_configure(&render2d, x, y, session.view_width * aa, session.view_height * aa,
         session.width * aa, session.height * aa, target, upscale_mode);
   if (render3d.configure && !render3d.configure(render3d.real3d.object, x, y, session.view_width * aa, session.view_height * aa,
         session.width * aa, session.height * aa, target))
      return false;
   machine_attach_renderers(session.machine, &render2d, &render3d, &super_aa);

   /* The game does not write its textures again just because these are new */
   if (textures_lost && render3d.real3d.upload_textures)
      render3d.real3d.upload_textures(render3d.real3d.object, 0, 0, 0, 2048, 2048);
   textures_lost = false;
   return true;
}

bool session_resize(unsigned view_width, unsigned view_height, unsigned width, unsigned height)
{
   view_width  = MIN(view_width, width);
   view_height = MIN(view_height, height);
   if (  have_renderers && view_width == session.view_width && view_height == session.view_height
      && width == session.width && height == session.height)
      return true;
   session.view_width  = view_width;
   session.view_height = view_height;
   session.width       = width;
   session.height      = height;
   return session_create_renderers();
}

void session_set_widescreen(bool enabled, bool wide_background)
{
   /* This one is looked at for every frame */
   config_set_bool(&config, "WideBackground", enabled && wide_background);
   if (config_get_bool(&config, "WideScreen", false) == enabled)
      return;
   config_set_bool(&config, "WideScreen", enabled);
   session_free_renderers();
}

void session_set_target(unsigned framebuffer)
{
   if (g_rhi)
      return;
   /* The renderers draw into the framebuffer, or that of the pass that does */
   if (super_aa_target(&super_aa))
      super_aa_set_output_target(&super_aa, framebuffer);
   else
   {
      render2d_set_render_target(&render2d, framebuffer);
      if (render3d.set_render_target)
         render3d.set_render_target(render3d.real3d.object, framebuffer);
   }
   render_target = framebuffer;
}

void video_end_frame(void)
{
   const uint32_t guns = GAME_INPUT_GUN1 | GAME_INPUT_GUN2 | GAME_INPUT_ANALOG_GUN1 | GAME_INPUT_ANALOG_GUN2;
   rhi_rect_t view;

   if (!crosshairs || !(session.game.inputs & guns))
      return;
   /* The renderers leave the window's */
   if (!g_rhi)
      glBindFramebuffer(GL_FRAMEBUFFER, render_target);
   view.x      = (int)(session.width - session.view_width) / 2;
   view.width  = (int)session.view_width;
   view.height = (int)session.view_height;
   view.y      = (int)session.height - (int)(session.height - session.view_height) / 2 - view.height;
   crosshair_draw(&inputs, session.game.inputs, crosshairs, &view, session.height);
}

/******************************************************************************
 A frame
******************************************************************************/

#define BMP_HEADER_SIZE 54   /* of form_bmp_header() */

/* The first number that there is no file of */
static void take_screenshot(void)
{
   char path[PATH_MAX_LENGTH];
   char name[32];
   unsigned number    = 0;
   const size_t count = (size_t)session.width * session.height;
   uint8_t *file;
   uint8_t *pixel;
   size_t i;

   if (g_rhi || !have_renderers)
   {
      ErrorLog("%s: the frontend has to take the screenshot.", g_rhi ? g_rhi->label : "Software");
      return;
   }
   do
   {
      snprintf(name, sizeof(name), "Screenshot_%04u.bmp", number++);
      fill_pathname_join(path, saves_directory, name, sizeof(path));
   } while (path_is_valid(path));

   /* Both have the lowest row first */
   if (!(file = (uint8_t *)malloc(BMP_HEADER_SIZE + count * 4)))
      return;
   form_bmp_header(file, session.width, session.height, true);
   pixel = file + BMP_HEADER_SIZE;
   glBindFramebuffer(GL_FRAMEBUFFER, render_target);   /* the frame that was just drawn */
   glReadPixels(0, 0, (GLsizei)session.width, (GLsizei)session.height, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
   for (i = 0; i < count; i++, pixel += 4)
   {
      const uint8_t red = pixel[0];
      pixel[0]          = pixel[2];
      pixel[2]          = red;
   }
   if (filestream_write_file(path, file, (int64_t)(BMP_HEADER_SIZE + count * 4)))
      InfoLog("Screenshot created: %s", path);
   else
      ErrorLog("Unable to write '%s'.", path);
   free(file);
}

static void state_path(char *path)
{
   char name[sizeof(session.game.name) + 16];

   snprintf(name, sizeof(name), "%s.st%u", session.game.name, state_slot);
   fill_pathname_join(path, saves_directory, name, PATH_MAX_LENGTH);
}

static void add_volume(const char *key, int change)
{
   const int volume = config_get_int(&config, key, 0) + change;
   config_set_int(&config, key, MAX(0, MIN(200, volume)));
}

/* What the player can do besides playing, if Supermodel.ini has something for it */
static void handle_ui(void)
{
   char path[PATH_MAX_LENGTH];

   if (INPUT_PRESSED(inputs.ui_reset))
      session_reset();
   else if (INPUT_PRESSED(inputs.ui_pause))
   {
      paused = !paused;
      machine_wait(session.machine);
      outputs.values[OUTPUT_PAUSE] = paused;
   }
   else if (INPUT_PRESSED(inputs.ui_save_state))
   {
      state_path(path);
      state_save_file(session.machine, path);
   }
   else if (INPUT_PRESSED(inputs.ui_change_slot))
   {
      state_slot = (state_slot + 1) % 10;
      InfoLog("Save slot: %u", state_slot);
   }
   else if (INPUT_PRESSED(inputs.ui_load_state))
   {
      state_path(path);
      state_load_file(session.machine, path);
   }
   else if (INPUT_PRESSED(inputs.ui_music_vol_up) || INPUT_PRESSED(inputs.ui_music_vol_down))
   {
      if (*session.game.mpeg_board)
         add_volume("MusicVolume", INPUT_PRESSED(inputs.ui_music_vol_up) ? 10 : -10);
   }
   else if (INPUT_PRESSED(inputs.ui_sound_vol_up))
      add_volume("SoundVolume", 10);
   else if (INPUT_PRESSED(inputs.ui_sound_vol_down))
      add_volume("SoundVolume", -10);
   else if (INPUT_PRESSED(inputs.ui_select_crosshairs))
      crosshairs = (crosshairs + 1) & 3;
   else if (INPUT_PRESSED(inputs.ui_clear_nvram))
   {
      machine_wait(session.machine);
      machine_clear_nvram(session.machine);
      InfoLog("NVRAM cleared.");
   }
   else if (INPUT_PRESSED(inputs.ui_screenshot))
      take_screenshot();
}

/* 735 frames of audio at 60 Hz and 44.1 kHz. Natively it is 766 or 767, for exactly the
 * sample rate in the long run. */
static unsigned next_audio_frames(void)
{
   unsigned frames;

   session.audio_remainder += (uint64_t)session.audio_rate * 1000000;
   frames                   = (unsigned)(session.audio_remainder / ((uint64_t)session.frame_rate * session.audio_rate_part));
   session.audio_remainder %= (uint64_t)session.frame_rate * session.audio_rate_part;
   return MIN(frames, AUDIO_MAX_FRAMES);
}

bool session_is_paused(void)
{
   return paused;
}

/* The cross of a gun in a picture that no renderer has made */
static void draw_cross(uint32_t *pixels, size_t pitch, unsigned player)
{
   static const uint32_t lightgun[2] = { GAME_INPUT_GUN1, GAME_INPUT_GUN2 };
   static const uint32_t analog[2]   = { GAME_INPUT_ANALOG_GUN1, GAME_INPUT_ANALOG_GUN2 };
   const uint32_t rgb  = player ? 0x00FF00 : 0xFF0000;
   const int breadth   = (int)session.width / 640;
   const int length    = MAX(12 * (int)session.width / 640, 6);
   int x, y, i, k;

   if (!(crosshairs & (1u << player)))
      return;
   if (session.game.inputs & lightgun[player])
   {
      x                = ((int)inputs.gun_x[player].value - 150) * (int)session.width / (651 - 150);
      y                = ((int)inputs.gun_y[player].value - 80) * (int)session.height / (465 - 80);
   }
   else if (session.game.inputs & analog[player])
   {
      x                = (int)inputs.analog_gun_x[player].value * (int)session.width / 255;
      y                = (255 - (int)inputs.analog_gun_y[player].value) * (int)session.height / 255;
   }
   else
      return;
   for (i = -length; i <= length; i++)
      for (k = -breadth; k <= breadth; k++)
      {
         const bool rows = y + k >= 0 && y + k < (int)session.height;
         if (abs(i) * 3 <= length - 1)
            continue;
         if (rows && x + i >= 0 && x + i < (int)session.width)
            ((uint32_t *)((uint8_t *)pixels + (size_t)(y + k) * pitch))[x + i] = rgb;
         if (y + i >= 0 && y + i < (int)session.height && x + k >= 0 && x + k < (int)session.width)
            ((uint32_t *)((uint8_t *)pixels + (size_t)(y + i) * pitch))[x + k] = rgb;
      }
}

void session_run_picture(void *pixels, size_t pitch, bool is_slow)
{
   machine_set_picture(session.machine, pixels, pitch, is_slow);
   session_run(!pixels);
   machine_set_picture(session.machine, NULL, 0, false);
   if (!pixels)
      return;
   draw_cross((uint32_t *)pixels, pitch, 0);
   draw_cross((uint32_t *)pixels, pitch, 1);
}

/* The CPU's picture, over all of the game's area. While the game is paused it stays what it was. */
static void show_board_picture(void)
{
   static const uint16_t indices[6] = { 0, 1, 2, 2, 1, 3 };
   static const float black[4]      = { 0.0f, 0.0f, 0.0f, 1.0f };
   rhi_ui_vertex_t corners[4];
   rhi_ui_t ui;
   unsigned width, height, i;

   machine_picture_size(session.machine, &width, &height);
   if (!paused)
   {
      for (i = 0; i < width * height; i++)   /* red is the first byte of a texel */
      {
         const uint32_t c = board_picture[i];
         board_picture[i] = 0xFF000000u | (c & 0xFF00) | (c >> 16 & 0xFF) | (c & 0xFF) << 16;
      }
      g_rhi->ui_texture(RHI_UI_PICTURE, width, height, board_picture);
   }
   for (i = 0; i < 4; i++)
   {
      corners[i].x = corners[i].u = (float)(i & 1);
      corners[i].y = corners[i].v = (float)(i >> 1);
      memset(corners[i].colour, 0xFF, sizeof(corners[i].colour));
   }
   memset(&ui, 0, sizeof(ui));
   ui.vertices        = corners;
   ui.indices         = indices;
   ui.scale[0]        = 1.0f;
   ui.scale[1]        = 1.0f;
   ui.viewport.x      = (int)(session.width - session.view_width) / 2;
   ui.viewport.y      = (int)(session.height - session.view_height) / 2;
   ui.viewport.width  = (int)session.view_width;
   ui.viewport.height = (int)session.view_height;
   ui.scissor         = ui.viewport;
   ui.vertex_count    = 4;
   ui.index_count     = 6;
   ui.texture         = RHI_UI_PICTURE;
   g_rhi->main_clear(black);
   g_rhi->ui_draw(&ui);
   video_end_frame();
}

static uint64_t timing_now(void)
{
   return g_options.timing_overlay ? (uint64_t)cpu_features_get_perf_counter() : 0;
}

void session_run(bool skip_render)
{
   const uint64_t start  = timing_now();
   const unsigned frames = next_audio_frames();
   uint64_t audio;

   if (board_picture && !skip_render && !paused)
   {
      unsigned width, height;
      machine_picture_size(session.machine, &width, &height);
      machine_set_picture(session.machine, board_picture, width * sizeof(*board_picture), false);
   }
   /* The sound board writes the audio to where the frontend takes it from */
   if (paused)
   {
      if (!skip_render)
         machine_render_frame(session.machine);
      memset(audio_frames, 0, frames * 2 * sizeof(*audio_frames));
   }
   else
      machine_run_frame(session.machine, skip_render, audio_frames, frames);
   if (board_picture && !skip_render)
   {
      machine_set_picture(session.machine, NULL, 0, false);
      show_board_picture();
   }
   audio                = timing_now();
   session.engine_ticks = audio - start;
   PlayAudio(frames);
   session.audio_ticks  = timing_now() - audio;
   handle_ui();
}

/******************************************************************************
 Settings
******************************************************************************/

void session_set_crosshairs(unsigned players)
{
   crosshairs = players & 3;
}

void session_set_network(unsigned cabinets)
{
   config_set_bool(&config, "Network", cabinets >= 2);
   config_set_int(&config, "NetworkCabinets", (int)MAX(1, MIN(17, cabinets)));
}

void session_set_volumes(int sound, int music)
{
   config_set_int(&config, "SoundVolume", sound);
   config_set_int(&config, "MusicVolume", music);
}

void session_set_driving_layout(void)
{
   config_apply_driving_layout(&config);
   if (!session.inputs)
      return;
   machine_wait(session.machine);
   inputs_load(&inputs, &config);
}

void session_create_crosshairs(void)
{
   crosshair_init(config_get(&config, "CrosshairStyle", "vector"), assets_directory);
}
