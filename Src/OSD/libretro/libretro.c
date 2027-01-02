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
 * libretro.c
 *
 * The libretro core.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <compat/msvc.h>
#include <compat/strl.h>
#include <features/features_cpu.h>
#include <file/file_path.h>
#include <retro_miscellaneous.h>
#include <streams/file_stream.h>

#include "CPU/MIPS3/R4650.h"
#include "CPU/PowerPC/ppc.h"
#include "CPU/TMS32025/TMS32025.h"
#include "Graphics/RHI/rhi.h"
#include "Network/net_board.h"

#include "CoreOptionsTypes.h"
#include "gl_api.h"
#include "libretro_cbs.h"
#include "libretroInput.h"
#include "libretroNvram.h"
#include "libretroOptions.h"
#include "libretroOverlay.h"
#include "libretroSession.h"
#include "libretroState.h"
#include "libretroUI.h"
#include "net_link.h"
#include "net_packet.h"

#if !defined(ANDROID) && !defined(CORE_GLES)
#include <glsym/rglgen.h>
#endif

/* Frames that the timings are averaged over. It has no factor in common with a cycle
 * of the frame skip (1 to 4), as every frame of those takes a different time. */
#define TIMING_FRAMES 61

retro_video_refresh_t      video_cb;
retro_environment_t        environ_cb;
retro_audio_sample_t       audio_cb;
retro_audio_sample_batch_t audio_batch_cb;
retro_input_poll_t         input_poll_cb;
retro_input_state_t        input_state_cb;
retro_log_printf_t         log_cb;

struct retro_hw_render_callback hw_render;

bool g_joypad_enabled[INPUT_NUM_JOYS] = { true, true, true, true, true, true };

static char save_directory[PATH_MAX_LENGTH];
static char system_directory[PATH_MAX_LENGTH];

/* What the frontend was told of the picture */
static unsigned output_width;
static unsigned output_height;
static float    output_aspect;

static bool     context_ready;
static uint32_t *picture;          /* for a machine that draws without a GPU, and a frontend that lends nothing */
static bool     first_frame;
static bool     drive_board_forces;    /* it was started with force feedback */
static unsigned linked_cabinets;       /* when the machine was last reset */
static size_t   serialize_size;        /* 0 until it is known */

/* The frontend says only once that options have changed. While its menu is open that is
 * not to a frame, so it is kept for the next one. */
static bool     options_changed;

/* The driving inputs as they are before the ranges are applied. Those of keys go on
 * from where they were. */
static bool     raw_valid;
static uint16_t raw_steering[2];
static uint16_t raw_accelerator[2];
static uint16_t raw_brake[2];

/******************************************************************************
 Helpers
******************************************************************************/

static void fallback_log(enum retro_log_level level, const char *format, ...)
{
   va_list args;

   (void)level;
   va_start(args, format);
   vfprintf(stderr, format, args);
   va_end(args);
}

static void show_message(const char *text, unsigned frames)
{
   struct retro_message message;
   unsigned version = 0;

   if (environ_cb(RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION, &version) && version >= 1)
   {
      struct retro_message_ext extended;

      extended.msg      = text;
      extended.duration = frames * 1000 / 60;
      extended.priority = 1;
      extended.level    = RETRO_LOG_INFO;
      extended.target   = RETRO_MESSAGE_TARGET_OSD;
      extended.type     = RETRO_MESSAGE_TYPE_NOTIFICATION;
      extended.progress = -1;
      if (environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &extended))
         return;
   }
   message.msg    = text;
   message.frames = frames;
   environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

/* A build that makes a profile writes it when the program ends, which a frontend can do
 * without that. So it is written wherever the core is known to come by. */
#if defined(__GNUC__)
#if defined(__APPLE__)
extern void __gcov_dump(void) __attribute__((weak_import));
#else
extern void __gcov_dump(void) __attribute__((weak));
#endif

static void write_profile(void)
{
   if (!__gcov_dump)
      return;
   __gcov_dump();
   log_cb(RETRO_LOG_INFO, "[PGO] profile flushed\n");
}
#else
#define write_profile() ((void)0)
#endif

/******************************************************************************
 The picture
******************************************************************************/

/* Some machines draw without a GPU: there is no context then, and none of what needs one */
static bool has_renderers(void)
{
   unsigned width, height;
   return !session.machine || !machine_picture_size(session.machine, &width, &height);
}

static unsigned scaled(unsigned size)
{
   return MAX(1, (unsigned)((float)size * g_options.resolution_multiplier + 0.5f));
}

/* To the nearest: 683 for the Model 3's 384 */
static unsigned wide_width(unsigned height)
{
   return MAX(1, (height * 16 + 4) / 9);
}

/* The 4:3 area of the game, and the frame that it is in the middle of. In widescreen
 * that is a real 16:9 one, not 4:3 for the frontend to stretch. */
static void get_size(unsigned *view_width, unsigned *view_height, unsigned *width, unsigned *height)
{
   if (session.machine && machine_picture_size(session.machine, view_width, view_height))
   {
      *width    = *view_width;
      *height   = *view_height;
      return;
   }
   if (!session.machine)
   {
      *view_width  = 496;
      *view_height = 384;
   }
   *view_width  = scaled(*view_width);
   *view_height = scaled(*view_height);
   *height      = *view_height;
   *width       = g_options.widescreen ? wide_width(*height) : *view_width;
}

/* There is room for widescreen, so that turning it on is only another geometry */
static void get_geometry(struct retro_game_geometry *geometry)
{
   unsigned view_width, view_height;

   get_size(&view_width, &view_height, &geometry->base_width, &geometry->base_height);
   geometry->max_width    = view_width;
   geometry->max_height   = view_height;
   if (has_renderers())
      geometry->max_width = MAX(view_width, wide_width(view_height));
   else
      machine_picture_limit(session.machine, &geometry->max_width, &geometry->max_height);
   geometry->aspect_ratio = g_options.aspect_ratio == ASPECT_RATIO_16_9 || (g_options.widescreen && has_renderers())
      ? 16.0f / 9.0f : 4.0f / 3.0f;
   if (session.machine)
      geometry->aspect_ratio *= (float)machine_screens(session.machine);
}

/* The guns of The Lost World, the Time Crisis games, Crisis Zone and Alien 3 can't do without one. L.A. Machineguns and
 * The Ocean Hunter have their own. */
static unsigned get_crosshairs(void)
{
   if (g_options.crosshairs != CROSSHAIRS_AUTOMATIC)
      return g_options.crosshairs & 3;
   return options_game_is("lostwsga") || options_game_is("timecris") || options_game_is("timecrs2") || options_game_is("timecrs2v2b")
      || options_game_is("crszone") || options_game_is("alien3") ? 1 : 0;
}

/******************************************************************************
 The context
******************************************************************************/

/* The time that the GPU takes. OpenGL ES has a query for it, whose result is there a
 * frame later. */
static float gpu_ms;

#if defined(CORE_GLES)
static GLuint   gpu_queries[2];
static unsigned gpu_query;

static void create_gpu_queries(void)
{
   if (glGenQueriesEXT && glBeginQueryEXT && glEndQueryEXT && glGetQueryObjectuivEXT && glGetQueryObjectui64vEXT)
      glGenQueriesEXT(2, gpu_queries);
}

static void free_gpu_queries(void)
{
   if (gpu_queries[0])
      glDeleteQueriesEXT(2, gpu_queries);
   gpu_queries[0] = 0;
   gpu_queries[1] = 0;
}

static void begin_gpu_query(void)
{
   const GLuint last = gpu_queries[gpu_query ^ 1];
   GLuint available  = 0;

   if (g_rhi || !last)
      return;
   glGetQueryObjectuivEXT(last, GL_QUERY_RESULT_AVAILABLE_EXT, &available);
   if (available)
   {
      GLuint64 elapsed = 0;

      glGetQueryObjectui64vEXT(last, GL_QUERY_RESULT_EXT, &elapsed);
      gpu_ms = (float)elapsed / 1000000.0f;
   }
   glBeginQueryEXT(GL_TIME_ELAPSED_EXT, gpu_queries[gpu_query]);
}

static void end_gpu_query(void)
{
   if (g_rhi || !gpu_queries[0])
      return;
   glEndQueryEXT(GL_TIME_ELAPSED_EXT);
   gpu_query ^= 1;
}
#else
#define create_gpu_queries() ((void)0)
#define free_gpu_queries()   ((void)0)
#define begin_gpu_query()    ((void)0)
#define end_gpu_query()      ((void)0)
#endif

gl_function_t gl_proc_address(const char *name)
{
   return (gl_function_t)hw_render.get_proc_address(name);
}

static void context_reset(void)
{
   context_ready = false;
   gpu_ms        = 0.0f;
   if (!session.machine)
      return;
   machine_wait(session.machine);

   if (g_rhi)
   {
      if (!g_rhi->reset(&hw_render, environ_cb, log_cb))
      {
         log_cb(RETRO_LOG_ERROR, "[Supermodel] %s: the context cannot be used.\n", g_rhi->label);
         show_message("The renderer could not start. Choose another one in the core options.", 600);
         return;
      }
   }
   else
   {
#if !defined(ANDROID) && !defined(CORE_GLES)
      static bool resolved = false;

      if (!resolved)
         rglgen_resolve_symbols(hw_render.get_proc_address);
      resolved = true;
#endif
      /* The width of a texture can be any */
      glPixelStorei(GL_PACK_ALIGNMENT, 1);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      glDisable(GL_DITHER);
      glEnable(GL_DEPTH_TEST);
      glDepthFunc(GL_LESS);
      create_gpu_queries();
   }

   /* The configuration has a size of its own, which may be more than the device can do
    * and is not the one that is drawn */
   get_size(&session.view_width, &session.view_height, &session.width, &session.height);
   if (!session_create_renderers())
   {
      log_cb(RETRO_LOG_ERROR, "[Supermodel] %s renderer initialization failed.\n", g_rhi ? g_rhi->label : "OpenGL");
      return;
   }
   ui_init();
   overlay_init();
   session_create_crosshairs();
   context_ready = true;

   /* This is the size that the frontend was given. Telling it again has some make a new
    * context. */
   output_width  = session.width;
   output_height = session.height;
}

static void context_destroy(void)
{
   context_ready = false;
   session_free_renderers();
   if (g_rhi)
      g_rhi->destroy();
   else
   {
      ui_free();
      free_gpu_queries();
   }
}

/* Asks the frontend for the context that a renderer draws with, OpenGL's for NULL */
static bool request_context(const rhi_backend_t *rhi)
{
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
      /* Without a core profile macOS only has OpenGL 2.1 */
      hw_render.context_type  = RETRO_HW_CONTEXT_OPENGL_CORE;
      hw_render.version_major = 4;
      hw_render.version_minor = 1;
#endif
   }
   if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render))
   {
      log_cb(RETRO_LOG_WARN, "[Supermodel] The frontend offers no %s context.\n", rhi ? rhi->label : "OpenGL");
      return false;
   }
   g_rhi = rhi;
   log_cb(RETRO_LOG_INFO, "[Supermodel] Renderer: %s, context version %u.%u%s\n",
         rhi ? rhi->label : "OpenGL", hw_render.version_major, hw_render.version_minor,
         g_options.quad_rendering ? ", Quad Rendering" : "");
   return true;
}

/* The renderer of the option, then that of the frontend's own driver, then OpenGL */
static bool select_renderer(void)
{
   const bool automatic = !strcmp(g_options.renderer, "auto");
   const rhi_backend_t *tried[3];
   unsigned count = 0;
   unsigned i, k;

   tried[count++] = rhi_select(g_options.renderer, environ_cb, log_cb);
   if (!automatic)
      tried[count++] = rhi_select("auto", environ_cb, log_cb);
   tried[count++] = NULL;

   for (i = 0; i < count; i++)
   {
      for (k = 0; k < i && tried[k] != tried[i]; k++);
      if (k < i || !request_context(tried[i]))
         continue;
      if (i > 0)
         log_cb(RETRO_LOG_WARN, "[Supermodel] Fell back to the %s renderer.\n", g_rhi ? g_rhi->label : "OpenGL");
      return true;
   }
#ifdef HAVE_ARB2
   /* There can be an OpenGL without a core profile */
   if (request_context(&rhi_backend_arb2))
      return true;
#endif
   return false;
}

/******************************************************************************
 Linked cabinets
******************************************************************************/

/* The network board is there when there is a cabinet to link with. The machine looks at
 * this when it is reset. */
static void set_up_network(void)
{
   linked_cabinets            = net_link_cabinets();
   g_options.network_cabinets = options_cabinets();
   g_options.network_board    = g_options.network_cabinets >= 2;
   session_set_network(g_options.network_cabinets);
}

/* Any console that can be linked is there for the others, whatever its options say */
static void open_link(void)
{
   const game_t *game  = &session.game;
   const unsigned most = options_max_cabinets();
   const bool model2   = model2_is_for(game);
   const bool namco    = namco23_is_for(game) || namco22_is_for(game) || namco21_is_for(game);
   const bool model1   = model1_is_for(game);
   const bool system32 = system32_is_for(game);
   const char *family  = namco  ? namco22_link_family(game->name, game->parent)
                       : model2 ? model2_comm_family(game->name, game->parent)
                       : model1 ? model1_comm_family(game->name, game->parent)
                       : system32 ? system32_comm_family(game->name, game->parent)
                       :          net_board_family_name(game->name, game->parent);
   char name[48];

   if (!family || !most || (!model1 && !model2 && !namco && !system32 && (!game->netboard_present || !strcmp(game->stepping, "1.0"))))
      return;
   snprintf(name, sizeof(name), "%s-net-%s", namco ? "namco" : model2 ? "model2" : model1 ? "model1" : system32 ? "system32" : "model3",
         family);
   net_link_open(environ_cb, name, session.frame_rate, most);
}

static void reset_machine(void)
{
   session_reset();
   nvram_changed();
}

/******************************************************************************
 Inputs
******************************************************************************/

static void set_input_descriptors(void)
{
   /* What the shoulder buttons and the sticks' are depends on an option */
   static const char *const button_labels[2][6] =
   {
      { "Test (Test Menu)", "Service", "Test 2", "Service 2", "L3", "R3" },
      { "Gear Shift Down", "Gear Shift Up", "Brake", "Accelerator", "Hold for Test with R3", "Service / with L3: Test" }
   };
   static struct retro_input_descriptor descriptors[] =
   {
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,      NULL },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,      NULL },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,     NULL },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,     NULL },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3,     NULL },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3,     NULL },

      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "D-Pad Left / View 3" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up / View 1 / View Change" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "D-Pad Right / View 4" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down / View 2" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "Punch / Handbrake / Rear Brake" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "Kick / Music Select" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "Guard / Neutral Gear" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "Escape" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "Start" },
      { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_X, "Steering / Move X" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_Y, "Move Y" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Right Stick X / Gear Gate" },
      { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Right Stick Y / Gear Shift" },

      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,   "P2 D-Pad Left" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,     "P2 D-Pad Up" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT,  "P2 D-Pad Right" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,   "P2 D-Pad Down" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,      "P2 Punch" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,      "P2 Kick" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,      "P2 Guard" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,      "P2 Escape" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START,  "P2 Start" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "P2 Coin" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3,     "P2 Hold for Test with R3" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3,     "P2 Service / with L3: Test" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,      "P2 Gear Shift Down" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,      "P2 Gear Shift Up" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,     "P2 Brake" },
      { 1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,     "P2 Accelerator" },
      { 1, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_X, "P2 Steering / Move X" },
      { 1, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,  RETRO_DEVICE_ID_ANALOG_Y, "P2 Move Y" },
      { 1, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "P2 Height" },
      { 0, 0, 0, 0, NULL }
   };
   /* Of each of players 3 to 6, where there are any */
   static const struct { unsigned id; const char *name; } more[10] =
   {
      { RETRO_DEVICE_ID_JOYPAD_LEFT,  "D-Pad Left" },  { RETRO_DEVICE_ID_JOYPAD_UP,     "D-Pad Up" },
      { RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right" }, { RETRO_DEVICE_ID_JOYPAD_DOWN,   "D-Pad Down" },
      { RETRO_DEVICE_ID_JOYPAD_B,     "Punch" },       { RETRO_DEVICE_ID_JOYPAD_A,      "Kick" },
      { RETRO_DEVICE_ID_JOYPAD_Y,     "Guard" },       { RETRO_DEVICE_ID_JOYPAD_X,      "Escape" },
      { RETRO_DEVICE_ID_JOYPAD_START, "Start" },       { RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin" }
   };
   static struct retro_input_descriptor all[ARRAY_SIZE(descriptors) + (INPUT_NUM_JOYS - 2) * ARRAY_SIZE(more)];
   static char names[(INPUT_NUM_JOYS - 2) * ARRAY_SIZE(more)][16];
   const unsigned players = session.game.inputs & GAME_INPUT_PLAYERS6 ? 6 : session.game.inputs & GAME_INPUT_PLAYERS4 ? 4 : 2;
   unsigned count         = ARRAY_SIZE(descriptors) - 1;
   unsigned port, i;

   for (i = 0; i < ARRAY_SIZE(button_labels[0]); i++)
      descriptors[i].description = button_labels[g_options.service_on_sticks][i];
   memcpy(all, descriptors, count * sizeof(*all));
   for (port = 2; port < players; port++)
      for (i = 0; i < ARRAY_SIZE(more); i++, count++)
      {
         char *name             = names[(port - 2) * ARRAY_SIZE(more) + i];

         snprintf(name, sizeof(names[0]), "P%u %s", port + 1, more[i].name);
         all[count].port        = port;
         all[count].device      = RETRO_DEVICE_JOYPAD;
         all[count].index       = 0;
         all[count].id          = more[i].id;
         all[count].description = name;
      }
   memset(&all[count], 0, sizeof(all[count]));
   environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, all);
}

static uint16_t scale_pedal(uint16_t value, int range)
{
   const int input = MIN(value, 0xff);

   range = MAX(500, MIN(1500, range));
   return (uint16_t)MIN(0xff, (input * range + 500) / 1000);
}

/* Below 100% the wheel does not turn as far, above it does so before the end of the
 * stick. Progressive is finer in the middle. */
static uint16_t scale_steering(uint16_t value)
{
   const int range = MAX(50, MIN(150, g_options.steering_output_range));
   int offset      = MIN(value, 0xff) - 0x80;

   if (g_options.steering_progressive)
   {
      const int most = offset < 0 ? 0x80 : 0x7f;
      const int half = offset < 0 ? -(most / 2) : most / 2;

      offset = (offset * abs(offset) + half) / most;
   }
   offset = 0x80 + offset * range / 100;
   return (uint16_t)MAX(0, MIN(0xff, offset));
}

static void poll_inputs(void)
{
   const bool driving = (session.game.inputs & GAME_INPUT_VEHICLE) != 0;
   inputs_t *inputs   = session.inputs;
   input_t *wheels[2][3];
   int i;

   wheels[0][0]       = &inputs->steering;
   wheels[0][1]       = &inputs->accelerator;
   wheels[0][2]       = &inputs->brake;
   wheels[1][0]       = &inputs->steering2;
   wheels[1][1]       = &inputs->accelerator2;
   wheels[1][2]       = &inputs->brake2;
   if (driving && raw_valid)
      for (i = 0; i < 2; i++)
      {
         wheels[i][0]->value = raw_steering[i];
         wheels[i][1]->value = raw_accelerator[i];
         wheels[i][2]->value = raw_brake[i];
      }
   inputs_poll(inputs, session.game.inputs, (session.width - session.view_width) / 2,
         (session.height - session.view_height) / 2, session.view_width, session.view_height);
   if (!driving)
      return;
   raw_valid = true;
   for (i = 0; i < 2; i++)
   {
      raw_steering[i]     = wheels[i][0]->value;
      raw_accelerator[i]  = wheels[i][1]->value;
      raw_brake[i]        = wheels[i][2]->value;
      wheels[i][0]->value = scale_steering(raw_steering[i]);
      wheels[i][1]->value = scale_pedal(raw_accelerator[i], g_options.accelerator_output_range_per_mille);
      wheels[i][2]->value = scale_pedal(raw_brake[i], g_options.brake_output_range_per_mille);
   }
}

/******************************************************************************
 Options
******************************************************************************/

/* Called while the menu is open */
static bool update_display(void)
{
   bool updated = false;

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
      options_changed = true;
   options_update_visibility();
   return options_visibility_changed();
}

static void apply_options(void)
{
   const struct CoreOptions *o  = &g_options;
   const struct CoreOptions old = g_options;
   bool network, nvram;

   options_read();
   set_up_network();
   ppc_set_jit_enabled(o->jit_enable);
   r4650_set_jit_enabled(o->jit_enable);
   tms32025_set_jit_enabled(o->jit_enable);
   options_update_visibility();

   /* These two are for the machine to see when it starts */
   network = o->network_board != old.network_board
          || (net_link_cabinets() >= 2 && o->link_cable != old.link_cable)
          || (o->network_board && o->network_cabinets != old.network_cabinets);
   nvram   = nvram_apply_options(false);
   if ((network || nvram) && !first_frame)
   {
      reset_machine();
      show_message(network ? "Network settings applied; the machine was reset."
                           : "NVRAM settings applied; the machine was reset.", 180);
   }

   session_set_widescreen(o->widescreen, o->wide_background);
   if (o->widescreen != old.widescreen)
      output_width = 0;
   if (o->resolution_multiplier != old.resolution_multiplier)
   {
      struct retro_system_av_info info;

      output_width  = 0;
      output_height = 0;
      if (!has_renderers())
      {
         /* What the machine draws without the GPU can be larger too */
         uint32_t *larger;
         unsigned width, height;

         machine_set_scale(session.machine, (int)o->resolution_multiplier);
         machine_picture_limit(session.machine, &width, &height);
         larger     = (uint32_t *)realloc(picture, (size_t)width * height * sizeof(*picture));
         if (larger)
            picture = larger;
         else
            machine_set_scale(session.machine, 1);
      }
      retro_get_system_av_info(&info);
      environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);
   }
   if (o->service_on_sticks != old.service_on_sticks)
   {
      session.inputs->devices.service_on_sticks = o->service_on_sticks;
      set_input_descriptors();
   }
   if (o->crosshairs != old.crosshairs)
      session_set_crosshairs(get_crosshairs());
   if (o->driving_layout != old.driving_layout)
      session_set_driving_layout();
   session_set_volumes(o->sound_volume, o->music_volume);
   session.inputs->devices.effects_enabled = o->force_feedback;
   if (!o->force_feedback)
      input_devices_stop_effects(&session.inputs->devices);
   if (o->star_wars_upright_x_inversion != old.star_wars_upright_x_inversion)
      log_cb(RETRO_LOG_INFO, "[Supermodel] Star Wars Upright X-axis inversion %s.\n",
            o->star_wars_upright_x_inversion ? "enabled" : "disabled");

   /* And these are only looked at when content is loaded */
   if (  o->upscale_mode         != old.upscale_mode
      || o->quad_rendering       != old.quad_rendering
      || o->edge_antialiasing    != old.edge_antialiasing
      || o->crt_colors           != old.crt_colors
      || o->supersampling        != old.supersampling
      || o->no_white_flash       != old.no_white_flash
      || strcmp(o->renderer, old.renderer))
      show_message("Renderer/audio engine changes will apply after restarting the content.", 180);
   if (o->av_timing_mode != old.av_timing_mode)
      show_message("Model 3 Timing Mode will apply after restarting the content.", 180);
   if (o->forest_course != old.forest_course || o->debug_menu != old.debug_menu)
      show_message("Changes of the game's program will apply after restarting the content.", 180);
   if (o->sound_enable != old.sound_enable)
      show_message("Sound Enable will apply after restarting the content.", 180);
   if (o->emulation_threading != old.emulation_threading)
      show_message("Emulation Threading will apply after restarting the content.", 180);
   /* Off is off at once, but the drive board has to be started with it on */
   if (o->force_feedback && !old.force_feedback && !drive_board_forces)
      show_message("Force Feedback will apply after restarting the content.", 180);
}

/******************************************************************************
 Timings
******************************************************************************/

/* The sums over the last frames, in ticks. The rate of the counter does not matter: all
 * of this is shown relative to the time from one frame to the next. */
typedef struct timing_sums
{
   uint64_t interval;
   uint64_t core;
   uint64_t present;
   uint64_t worst;
   uint64_t engine;
   uint64_t audio;
   uint64_t overlay;
   uint64_t ppc;
   uint64_t render;
   unsigned intervals;
   unsigned frames;
} timing_sums_t;

static timing_sums_t  sums;
static core_timings_t averages;
static uint64_t       last_start;      /* of the frame before this one, 0 if there is none */

/* The counter is only read while the overlay is on */
static uint64_t timing_now(void)
{
   return g_options.timing_overlay ? (uint64_t)cpu_features_get_perf_counter() : 0;
}

static void begin_timing(uint64_t start)
{
   if (start && last_start)
   {
      sums.interval += start - last_start;
      sums.intervals++;
   }
   last_start = start;
}

/* @present is the frontend's part: its shaders, and waiting for the display */
static void add_timing(uint64_t core, uint64_t overlay, uint64_t present)
{
   const frame_timings_t *frame = machine_timings(session.machine);
   core_timings_t *a            = &averages;
   double interval, scale;

   sums.core    += core;
   sums.overlay += overlay;
   sums.present += present;
   sums.worst    = MAX(sums.worst, core + present);
   sums.engine  += session.engine_ticks;
   sums.audio   += session.audio_ticks;
   sums.ppc     += frame->ppc;
   sums.render  += frame->render;
   if (++sums.frames < TIMING_FRAMES)
      return;

   interval     = sums.intervals ? (double)sums.interval / sums.intervals : 0.0;
   scale        = interval > 0.0 ? 100.0 / (interval * sums.frames) : 0.0;
   a->interval  = (uint64_t)interval;
   a->engine    = (float)((double)sums.engine * scale);
   a->audio     = (float)((double)sums.audio * scale);
   a->overlay   = (float)((double)sums.overlay * scale);
   a->core      = (float)((double)sums.core * scale);
   a->other     = MAX(0.0f, a->core - a->engine - a->audio - a->overlay);
   a->present   = (float)((double)sums.present * scale);
   a->retro_run = (float)((double)(sums.core + sums.present) * scale);
   a->worst     = (float)((double)sums.worst * scale * sums.frames);
   log_cb(RETRO_LOG_INFO,
         "[Timing] %% of a frame, avg over %u | PPC:%5.1f  Render:%5.1f  "
         "engine:%5.1f  audio:%5.1f  overlay:%5.1f  other:%5.1f  "
         "core:%5.1f  present:%5.1f  retro_run:%5.1f  worst:%5.1f\n",
         sums.frames, (double)sums.ppc * scale, (double)sums.render * scale,
         a->engine, a->audio, a->overlay, a->other, a->core, a->present, a->retro_run, a->worst);
   memset(&sums, 0, sizeof(sums));
}

/******************************************************************************
 A frame
******************************************************************************/

/* What OpenGL is left with by the frontend is anything */
static void begin_gl_frame(unsigned framebuffer)
{
   const GLsizei aa = (GLsizei)MAX(1, session.aa);

   glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
   glDisable(GL_SCISSOR_TEST);
   glDisable(GL_STENCIL_TEST);
   glEnable(GL_DEPTH_TEST);
   glDepthFunc(GL_LESS);
   glDepthMask(GL_TRUE);
   glDisable(GL_BLEND);
   glDisable(GL_CULL_FACE);
   glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
   glViewport(0, 0, (GLsizei)session.width, (GLsizei)session.height);
   /* The renderers turn this on, and theirs is the supersampled size */
   glScissor(0, 0, (GLsizei)session.width * aa, (GLsizei)session.height * aa);
   glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
   glClearDepth(1.0);
   glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

static void end_gl_frame(unsigned framebuffer)
{
   glViewport(0, 0, (GLsizei)session.width, (GLsizei)session.height);
   glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
}

static void draw_frame(uint64_t start)
{
   const unsigned framebuffer = g_rhi ? 0 : (unsigned)hw_render.get_current_framebuffer();
   uint64_t overlay, end;

   session_set_target(framebuffer);
   if (!g_rhi)
      begin_gl_frame(framebuffer);
   if (g_options.timing_overlay)
      begin_gpu_query();
   session_run(false);
   if (g_options.timing_overlay)
      end_gpu_query();
   if (!g_rhi)
      end_gl_frame(framebuffer);

   overlay = timing_now();
   if (g_options.timing_overlay)
      overlay_draw(machine_timings(session.machine), &averages, gpu_ms, session.width, session.height);
   overlay = timing_now() - overlay;

   if (g_rhi)
      g_rhi->frame_end();
   else
   {
      glDisable(GL_SCISSOR_TEST);
      glDisable(GL_STENCIL_TEST);
      glDisable(GL_DEPTH_TEST);
   }

   end = timing_now();
   video_cb(RETRO_HW_FRAME_BUFFER_VALID, session.width, session.height, 0);
   if (g_options.timing_overlay)
      add_timing(end - start, overlay, timing_now() - end);
}

/* A frame of a machine that draws without a GPU, to where the frontend wants it if it says so */
static void run_picture(bool skip, uint64_t start)
{
   struct retro_framebuffer lent;
   void *pixels = picture;
   size_t pitch = session.width * sizeof(*picture);
   bool is_slow = false;                 /* to read */
   uint64_t end;

   memset(&lent, 0, sizeof(lent));
   lent.width        = session.width;
   lent.height       = session.height;
   lent.access_flags = RETRO_MEMORY_ACCESS_WRITE;
   skip              = skip || session_is_paused();
   if (     !skip && environ_cb(RETRO_ENVIRONMENT_GET_CURRENT_SOFTWARE_FRAMEBUFFER, &lent)
         && lent.data && lent.format == RETRO_PIXEL_FORMAT_XRGB8888)
   {
      pixels  = lent.data;
      pitch   = lent.pitch;
      is_slow = !(lent.memory_flags & RETRO_MEMORY_TYPE_CACHED);
   }
   if (skip)
      pixels = NULL;
   session_run_picture(pixels, pitch, is_slow);
   end = timing_now();
   video_cb(pixels, session.width, session.height, pitch);
   if (g_options.timing_overlay)
      add_timing(end - start, 0, timing_now() - end);
}

/* Sends the size and the shape of the picture if they are others */
static bool update_geometry(void)
{
   struct retro_game_geometry geometry;
   unsigned view_width, view_height, width, height;

   get_size(&view_width, &view_height, &width, &height);
   get_geometry(&geometry);
   if (width != output_width || height != output_height)
   {
      if (!has_renderers())
      {
         session.view_width  = view_width;
         session.view_height = view_height;
         session.width       = width;
         session.height      = height;
      }
      else if (!session_resize(view_width, view_height, width, height))
         return false;
   }
   else if (geometry.aspect_ratio == output_aspect)
      return true;
   environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &geometry);
   output_width  = width;
   output_height = height;
   output_aspect = geometry.aspect_ratio;
   return true;
}

/* What the machine only gets once the frontend has its save RAM: before the first frame, or
 * a state that comes before that */
static void start_game(void)
{
   if (!first_frame)
      return;
   first_frame = false;
   session_set_volumes(g_options.sound_volume, g_options.music_volume);
   nvram_start(session.machine, save_directory);
   session_load_first_state();
}

/* Now and then, as the options are asked for it */
static bool linked_cabinets_wanted(void)
{
   static unsigned frames;

   return g_options.network_cabinets >= 2 && !(++frames & 31);
}

static void run_frame(void)
{
   const uint64_t start = timing_now();
   bool changed         = false;
   bool skip            = false;

   begin_timing(start);
   /* A context that can't be used is not something that a frontend can be told */
   if (!context_ready)
   {
      video_cb(NULL, 0, 0, 0);
      return;
   }

   environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &changed);
   if (changed || options_changed)
   {
      options_changed = false;
      apply_options();
   }
   start_game();

   /* Who is linked is known since this frame has started. A machine only looks when it
    * is reset. */
   if (net_link_cabinets() > linked_cabinets && !net_link_ready())
   {
      set_up_network();
      nvram_apply_options(true);
      reset_machine();
   }
   /* The role of a cabinet of the Model 1 or 2 or a Namco board may only be known, or the NVRAM only be
    * there, after some time */
   else if ((session.machine->model1 || session.machine->model2 || session.machine->system32 || session.machine->namco22) && linked_cabinets_wanted() && nvram_apply_options(false))
      reset_machine();
   else if (machine_has_moved(session.machine))
      reset_machine();
   if (net_link_failed())
      show_message("The link between the cabinets has ended. Restart to link them again.", 180);

   if (!update_geometry())
   {
      context_ready = false;
      video_cb(NULL, 0, 0, 0);
      return;
   }
   input_poll_cb();
   poll_inputs();

   if (g_options.frameskip > 0)
   {
      session.skip_counter = (session.skip_counter + 1) % ((unsigned)g_options.frameskip + 1);
      skip                 = session.skip_counter != 0;
   }
   if (!has_renderers())
   {
      run_picture(skip, start);
      return;
   }
   /* Without anything to draw into the machine goes on */
   if (skip || (g_rhi && !g_rhi->frame_begin()))
   {
      session_run(true);
      video_cb(NULL, session.width, session.height, 0);
   }
   else
      draw_frame(start);
}

void retro_run(void)
{
   net_link_begin_frame();
   run_frame();
   net_link_end_frame();
}

/******************************************************************************
 The content
******************************************************************************/

/* Nothing of one game may be left for the next */
static void reset_state(void)
{
   output_width    = 0;
   output_height   = 0;
   output_aspect   = 0.0f;
   context_ready   = false;
   free(picture);
   picture         = NULL;
   first_frame     = true;
   serialize_size  = 0;
   options_changed = false;
   raw_valid       = false;
   last_start      = 0;
   memset(&sums, 0, sizeof(sums));
   memset(&averages, 0, sizeof(averages));
}

/* What draws it without a GPU does so as the board would, and only at its own resolution */
static bool wants_gpu(void)
{
   return g_options.resolution_multiplier > 1.0f || g_options.supersampling > 1 || g_options.widescreen;
}

/* The context is one of the options, but for a machine that needs none */
static bool set_up_picture(void)
{
   unsigned width, height;

   if ((session.machine->namco21 || session.machine->namco22 || session.machine->namco23) && wants_gpu())
      machine_use_gpu(session.machine);
   machine_set_scale(session.machine, (int)g_options.resolution_multiplier);
   if (!machine_picture_size(session.machine, &width, &height))
   {
      if (select_renderer())
         return true;
      log_cb(RETRO_LOG_ERROR, "[Supermodel] HW Render Context negotiation failed.\n");
      return false;
   }
   log_cb(RETRO_LOG_INFO, "[Supermodel] The picture is drawn without a GPU, at %ux%u.\n", width, height);
   machine_picture_limit(session.machine, &width, &height);
   picture       = (uint32_t *)calloc((size_t)width * height, sizeof(*picture));
   context_ready = picture != NULL;
   return context_ready;
}

bool retro_load_game(const struct retro_game_info *info)
{
   enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
   input_devices_t *devices;

   if (!info || !info->path || !*info->path)
   {
      log_cb(RETRO_LOG_ERROR, "[Supermodel] A full content path is required.\n");
      return false;
   }
   reset_state();
   nvram_reset();
   g_rhi = NULL;

   options_read();
   if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format))
      return false;
   ppc_set_jit_enabled(g_options.jit_enable);
   r4650_set_jit_enabled(g_options.jit_enable);
   tms32025_set_jit_enabled(g_options.jit_enable);
   session_set_paths(system_directory, save_directory);

   log_cb(RETRO_LOG_INFO, "[Supermodel] Loading ROM: %s\n", info->path);
   drive_board_forces = g_options.force_feedback;
   if (!session_load(info->path) || !set_up_picture())
   {
      session_end();
      return false;
   }

   /* Now it is known what game it is, and there is no machine yet that has started */
   options_set_game(&session.game);
   set_up_network();
   open_link();
   options_update_visibility();
   set_input_descriptors();       /* there can be more players */
   devices                        = &session.inputs->devices;
   devices->gun_reloads_offscreen = options_game_is("lostwsga");
   devices->effects_enabled       = g_options.force_feedback;
   devices->service_on_sticks     = g_options.service_on_sticks;
   session_set_widescreen(g_options.widescreen, g_options.wide_background);
   session_set_crosshairs(get_crosshairs());
   if (session_start())
      return true;

   log_cb(RETRO_LOG_ERROR, "[Supermodel] Emulator initialization failed.\n");
   net_link_close();
   options_set_game(NULL);
   session_end();
   return false;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info *info, size_t count)
{
   (void)type;
   (void)info;
   (void)count;
   return false;
}

void retro_unload_game(void)
{
   nvram_stop();
   net_link_close();
   options_set_game(NULL);
   session_end();
   /* The Switch has one buffer for code, that the next game's CPU may want */
   ppc_shutdown();
   reset_state();
   options_update_visibility();
   write_profile();
}

void retro_reset(void)
{
   if (!session.machine)
      return;
   /* With what the options have now, but only one reset for all of it */
   options_read();
   net_link_refresh();
   set_up_network();
   options_update_visibility();
   nvram_apply_options(true);
   reset_machine();
   options_changed = false;
}

size_t retro_serialize_size(void)
{
   if (!serialize_size && session.machine)
      serialize_size = state_size(session.machine);
   return serialize_size;
}

/* If the frontend keeps a state to itself, and has this core load it again soon. Then there
 * is no need for a checksum. */
static bool is_state_kept(void)
{
   int context = RETRO_SAVESTATE_CONTEXT_NORMAL;

   return environ_cb(RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT, &context)
      && (context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE
         || context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_BINARY);
}

bool retro_serialize(void *data, size_t size)
{
   const size_t needed = retro_serialize_size();

   if (!data || !needed)
      return false;
   if (size < needed)
   {
      log_cb(RETRO_LOG_ERROR, "[Supermodel] Save State buffer is too small (%u supplied, %u required)\n",
            (unsigned)size, (unsigned)needed);
      return false;
   }
   start_game();
   return state_save(session.machine, data, needed, !is_state_kept());
}

bool retro_unserialize(const void *data, size_t size)
{
   if (!data || !size || !session.machine)
      return false;
   start_game();
   if (!state_load(session.machine, data, size))
      return false;
   nvram_changed();     /* it is in there too */
   return true;
}

void *retro_get_memory_data(unsigned id)
{
   return id == RETRO_MEMORY_SAVE_RAM ? nvram_memory() : NULL;
}

size_t retro_get_memory_size(unsigned id)
{
   return id == RETRO_MEMORY_SAVE_RAM ? NVRAM_FILE_SIZE : 0;
}

/******************************************************************************
 The core
******************************************************************************/

void retro_set_environment(retro_environment_t cb)
{
   struct retro_vfs_interface_info vfs;
   struct retro_core_options_update_display_callback display;
   bool updated = false;

   environ_cb = cb;

   vfs.required_interface_version = 2;
   vfs.iface                      = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs))
      filestream_vfs_init(&vfs);

   options_register();
   display.callback = update_display;
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK, &display);
   environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated);
   options_changed = false;
   set_input_descriptors();
}

void retro_init(void)
{
   struct retro_vfs_interface_info vfs;
   struct retro_log_callback log;
   uint64_t quirks       = RETRO_SERIALIZATION_QUIRK_ENDIAN_DEPENDENT;
   const char *directory = NULL;

   log_cb = environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log) ? log.log : fallback_log;

   /* Games.xml, Supermodel.ini and Music.xml are in a directory of its own */
   if (environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &directory) && directory)
      fill_pathname_join(system_directory, directory, "supermodel", sizeof(system_directory));
   else
      strlcpy(system_directory, "supermodel", sizeof(system_directory));
   /* The frontend can have one for each core, or even for each content */
   directory = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &directory) && directory)
      strlcpy(save_directory, directory, sizeof(save_directory));
   else
      strlcpy(save_directory, system_directory, sizeof(save_directory));
   log_cb(RETRO_LOG_INFO, "[Supermodel] System Path: %s\n", system_directory);
   log_cb(RETRO_LOG_INFO, "[Supermodel] Frontend Save Path: %s\n", save_directory);

   environ_cb(RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS, &quirks);
   if (net_packet_register(environ_cb))
      log_cb(RETRO_LOG_INFO, "[Supermodel] Libretro netpacket interface available.\n");
   else
      log_cb(RETRO_LOG_WARN, "[Supermodel] Libretro netpacket interface unavailable; linked cabinets are disabled.\n");

   /* The third version can make directories */
   vfs.required_interface_version = 3;
   vfs.iface                      = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs))
      path_vfs_init(&vfs);
}

void retro_deinit(void)
{
   net_packet_deinit();
   ppc_shutdown();
   options_deinit();
   write_profile();
}

unsigned retro_api_version(void)
{
   return RETRO_API_VERSION;
}

/* The version is that of supermodel_libretro.info */
void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name     = "Supermodel";
   info->library_version  = "v0.3a";
   info->valid_extensions = "zip";
   info->need_fullpath    = true;
   info->block_extract    = true;
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
   get_geometry(&info->geometry);
   info->timing.fps         = session.frame_rate / 1000000.0;
   info->timing.sample_rate = (double)session.audio_rate / session.audio_rate_part;
}

unsigned retro_get_region(void)
{
   return RETRO_REGION_NTSC;
}

/* There is no list of devices, so it is a RetroPad or nothing. Older builds had a
 * RetroPad of their own. */
void retro_set_controller_port_device(unsigned port, unsigned device)
{
   log_cb(RETRO_LOG_INFO, "Plugging device %u into port %u\n", device, port);
   if (port < INPUT_NUM_JOYS && (device == RETRO_DEVICE_NONE || (device & RETRO_DEVICE_MASK) == RETRO_DEVICE_JOYPAD))
      g_joypad_enabled[port] = device != RETRO_DEVICE_NONE;
}

void retro_set_video_refresh(retro_video_refresh_t cb)
{
   video_cb = cb;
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

void retro_cheat_reset(void)
{
}

void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
   (void)index;
   (void)enabled;
   (void)code;
}
