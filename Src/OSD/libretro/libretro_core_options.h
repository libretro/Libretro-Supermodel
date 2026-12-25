#include "libretro.h"
#include "libretro_cbs.h"
#include <cstdlib>
#include <cstring>
#include <OSD/Audio.h>
#include "CoreOptionsTypes.h"   // renderer capability flags used by option_defs
#include "../../Graphics/RHI/rhi.h"
#include <compat/strl.h>

// --- Core Options ---
static struct retro_core_option_v2_category option_cats[] = {
   {
      "system",
      "System",
      "Configure machine initialization and persistence."
   },
   {
      "video",
      "Video",
      "Configure graphics and rendering options."
   },
   {
      "audio",
      "Audio",
      "Configure audio settings."
   },
   {
      "input",
      "Input",
      "Configure input and control settings."
   },
   {
      "cpu",
      "CPU",
      "Configure CPU performance and emulation settings."
   },
   { NULL, NULL, NULL },
};

static struct retro_core_option_v2_definition option_defs[] = {
   // System
   {
      "supermodel_initial_nvram_setup",
      "Automatic Initial NVRAM Setup",
      NULL,
      "When no frontend .srm or valid standalone .nv exists, initialize supported games with Single, Stand Alone, or No Link and set Star Wars Trilogy Arcade to the Upright cabinet. Other EEPROM fields keep the factory values for that ROM set. Existing saves are never modified. Delete the game's .srm to regenerate this initial setup. Restart content to apply.",
      NULL,
      "system",
      {
         { "enabled",  NULL },
         { "disabled", NULL },
         { NULL, NULL },
      },
      "enabled"
   },
   {
      "supermodel_nvram_settings",
      "NVRAM Settings",
      NULL,
      "Let RetroArch manage the supported NVRAM settings for each game. When enabled, every displayed value is applied at startup and overrides later Service Menu changes. When disabled, the core does not modify these fields. Settings saved for other games are never reused. Restart content to apply.",
      NULL,
      "system",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "disabled"
   },
   // Video
   {
      "supermodel_resolution",
      "Internal Resolution",
      NULL,
      "Render at higher internal resolution for improved image quality. Lower values reduce GPU load. 'Half' (248x192) recommended for low-end systems.",
      NULL,
      "video",
      {
         { "half",   "Half (248x192) - Low-End Mobile" },
         { "native", "Native (496x384) - Recommended" },
         { "2x",     "2x (992x768)" },
         { "3x",     "3x (1488x1152)" },
         { "4x",     "4x (1984x1536)" },
         { NULL, NULL },
      },
      "native"
   },
   {
      "supermodel_timing_overlay",
      "Frame Timing Overlay",
      NULL,
      "Show the per-frame timing overlay (PPC/Render/GPU/Total) and log timing averages. Costs an extra draw pass every frame, so leave it off unless you are profiling.",
      NULL,
      "video",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "disabled"
   },
   {
      "supermodel_upscale_mode",
      "2D Layer Upscaling Filter",
      NULL,
      "Select the native Supermodel filter used to upscale internal 2D tile layers before they are composited with 3D. At native resolution Supermodel always uses Nearest. Takes effect after restarting content.",
      NULL,
      "video",
      {
         { "0", "Nearest" },
         { "1", "Biquintic" },
         { "2", "Bilinear (Default)" },
         { "3", "Bicubic" },
         { NULL, NULL },
      },
      "2"
   },
   {
      "supermodel_renderer",
      "Renderer (Restart)",
      NULL,
      "Which graphics API the core draws with. 'Auto' follows the frontend's video driver, so the core gets the renderer written for it; any other choice needs the frontend to run, or to be allowed to switch to, the driver of the same name. If the frontend refuses the context the core falls back to one it does offer, and says so in the log. Takes effect after restarting content.",
      NULL,
      "video",
      {
         { "auto",   "Auto" },
#ifdef CORE_GLES
         { "opengl", "OpenGL ES" },
#else
         { "opengl", "OpenGL" },
#endif
#ifdef HAVE_ARB2
         { "arb2",   "OpenGL (ARB2)" },
#endif
#ifdef HAVE_VULKAN
         { "vulkan", "Vulkan" },
#endif
#ifdef HAVE_D3D9
         { "d3d9",   "Direct3D 9" },
#endif
#ifdef HAVE_D3D11
         { "d3d11",  "Direct3D 11" },
#endif
#ifdef HAVE_D3D12
         { "d3d12",  "Direct3D 12" },
#endif
#ifdef HAVE_DEKO3D
         { "deko3d", "deko3d" },
#endif
         { NULL, NULL },
      },
      "auto"
   },
#ifdef HAVE_ARB2
   {
      "supermodel_arb2_tier",
      "ARB2 Program Tier (Restart)",
      NULL,
      "Which assembly programs the OpenGL (ARB2) renderer draws with. 'Auto' takes the highest tier the driver offers. 'ARB Assembly' runs with every vendor's driver; where the driver can, what has changed of a draw's parameters goes out in one call and vertices are written straight into a mapped ring. 'NVIDIA GPU Program 4' (GeForce 8 and later) sends a draw's parameters as one parameter buffer update. 'NVIDIA GPU Program 5' (GeForce 400 and later) draws polygons that share their state in multi-draw-indirect batches and lets the GPU read their parameters itself. All draw the same picture. A tier the driver lacks falls back to the next one down, and the log says so. No other renderer uses this. Takes effect after restarting content.",
      NULL,
      "video",
      {
         { "auto", "Auto" },
         { "arb",  "ARB Assembly" },
         { "nv4",  "NVIDIA GPU Program 4" },
         { "nv5",  "NVIDIA GPU Program 5" },
         { NULL, NULL },
      },
      "auto"
   },
#endif
#if defined(HAVE_LEGACY3D) && !defined(USE_LEGACY3D)
   {
      "supermodel_renderer_3d",
      "3D Renderer",
      NULL,
      "Select Supermodel's 3D engine. New3D is the current, accurate renderer. Legacy3D is the older one and draws with OpenGL only: with Renderer on 'Auto' it asks for OpenGL, with any other API it is not used. It uses an OpenGL compatibility context and may be faster on old or integrated GPUs, but it is experimental and may fail to start on some drivers. Takes effect after restarting content.",
      NULL,
      "video",
      {
         { "new3d",    "New3D (Default)" },
         { "legacy3d", "Legacy3D (Experimental)" },
         { NULL, NULL },
      },
      "new3d"
   },
#endif
#ifdef HAVE_LEGACY3D
   {
      "supermodel_legacy_multi_texture",
      "Legacy3D Multi-Texture",
      NULL,
      "Legacy3D only. Decode textures into eight texture maps instead of one large texture, for GPUs or drivers that cannot handle the single large texture. Takes effect after restarting content.",
      NULL,
      "video",
      {
         { "disabled", "Single Texture (Default)" },
         { "enabled",  "Eight Texture Maps" },
         { NULL, NULL },
      },
      "disabled"
   },
#endif
#ifdef HAVE_QUAD_RENDERING
   {
      "supermodel_quad_rendering",
      "Quad Rendering",
      NULL,
      "New3D only. Render the Model 3's quadrilaterals as quads instead of splitting them into two triangles. The Direct3D 9 and OpenGL (ARB2) renderers cannot and draw triangles. Requires restarting the content.",
      NULL,
      "video",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "disabled"
   },
#endif
#ifdef HAVE_CRT_COLOURS
   {
      "supermodel_crt_colors",
      "CRT Colour",
      NULL,
      "Apply Supermodel's colour and gamma adaptation for the original arcade monitors. This is separate from a frontend CRT shader. Ignored by Legacy3D. Takes effect after restarting content.",
      NULL,
      "video",
      {
         { "0", "None (Default)" },
         { "1", "ARI/D93 (Japan)" },
         { "2", "PVM-20M2U/D93" },
         { "3", "BT.601 525/D93" },
         { "4", "BT.601 525/D65 (USA)" },
         { "5", "BT.601 625/D65 (Europe/Australia)" },
         { NULL, NULL },
      },
      "0"
   },
#endif
#ifdef HAVE_SUPERSAMPLING
   {
      "supermodel_supersampling",
      "Supersampling",
      NULL,
      "Anti-alias the picture with Supermodel's native supersampling: each output pixel is rendered from several internal samples. The scale applies on top of Internal Resolution: 2x uses 4 samples per pixel, 3x uses 9, and 8x uses 64. Higher values need much more GPU time and memory. Takes effect after restarting content.",
      NULL,
      "video",
      {
         { "1", "1x (Disabled, Default)" },
         { "2", "2x (4 Samples)" },
         { "3", "3x (9 Samples)" },
         { "4", "4x (16 Samples)" },
         { "5", "5x (25 Samples)" },
         { "6", "6x (36 Samples)" },
         { "7", "7x (49 Samples)" },
         { "8", "8x (64 Samples)" },
         { NULL, NULL },
      },
      "1"
   },
#endif
   {
      "supermodel_aspect_ratio",
      "Aspect Ratio",
      NULL,
      "Auto follows the Widescreen Hack: 16:9 while it is on, 4:3 otherwise. 4:3 keeps the original image and ignores the Widescreen Hack. 16:9 with the Widescreen Hack off stretches the 4:3 image to fill a wide screen. Applies while the game runs.",
      NULL,
      "video",
      {
         { "auto", "Auto" },
         { "4_3",  "4:3" },
         { "16_9", "16:9" },
         { NULL, NULL },
      },
      "auto"
   },
   {
      "supermodel_wide_screen",
      "Widescreen Hack",
      NULL,
      "Enable widescreen rendering for supported games. May cause graphical glitches. 'Widescreen + Wide Background' also stretches the lower 2D background layer to fill the sides; HUD and upper overlays keep their original aspect ratio.",
      NULL,
      "video",
      {
         { "disabled",        "Disabled" },
         { "enabled",         "Widescreen" },
         { "wide_background", "Widescreen + Wide Background" },
         { NULL, NULL },
      },
      "disabled"
   },
   {
      "supermodel_no_white_flash",
      "Disable White Flash",
      NULL,
      "Suppress the white screen some games show while they disable 3D rendering, for example between scenes. Equivalent to standalone Supermodel's NoWhiteFlash setting. Requires restarting the content.",
      NULL,
      "video",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "disabled"
   },
   {
      "supermodel_av_timing",
      "Model 3 Timing Mode",
      NULL,
      "60 Hz, the default of standalone Supermodel, runs smoothly with correct audio pitch on ordinary 60 Hz and 120 Hz displays; the game runs about 4% faster than the arcade. Native reports the real Model 3 refresh rate (57.524160 Hz) for displays that can follow it (VRR/FreeSync/G-Sync); on a fixed 60 Hz display RetroArch then speeds up and re-pitches the audio, or the picture judders. Native needs a multi-threaded Emulation Threading mode, otherwise 60 Hz is used. Requires restarting the content.",
      NULL,
      "video",
      {
         { "60hz",   "60 Hz (Default)" },
         { "native", "57.524160 Hz (Native Model 3)" },
         { NULL, NULL },
      },
      "60hz"
   },
   {
      "supermodel_crosshairs",
      "Show Crosshairs",
      NULL,
      "Select which native Supermodel crosshair is displayed in light gun games. Automatic shows player 1's in The Lost World, whose gun needs an aim marker, and none in L.A. Machineguns and The Ocean Hunter, which draw their own.",
      NULL,
      "video",
      {
         { "auto", "Automatic" },
         { "0", "Disabled" },
         { "1", "Player 1 Only" },
         { "2", "Player 2 Only" },
         { "3", "Players 1 & 2" },
         { NULL, NULL },
      },
      "auto"
   },
   // Input
   {
      "supermodel_service_buttons",
      "Service / Test Button Mapping",
      NULL,
      "Choose which buttons trigger Service and Test (coin door) functions.",
      NULL,
      "input",
      {
         { "sticks",    "L3/R3 (Stick Click)" },
         { "shoulders", "L/R + L2/R2 (Shoulders)" },
         { NULL, NULL },
      },
      "sticks"
   },
   {
      "supermodel_driving_layout",
      "Driving Controls Layout",
      NULL,
      "Pad layout for driving games. L/R shift down/up and L2/R2 are analog brake/accelerator in every layout; in 4-speed games Y selects neutral and the D-Pad changes the view. The default layout also uses the right stick as an H-pattern gearbox (the diagonals up-left/down-left/up-right/down-right select gears 1-4); the others use it as a 4-gear gate (up/down/left/right select gears 1-4), as a sequential lever, or not at all. Changes apply immediately.",
      NULL,
      "input",
      {
         { "triggers_hgate", "Standard + H-pattern gearbox on right stick (Default)" },
         { "default",      "Standard (L/R shift, triggers as pedals)" },
         { "triggers",     "Standard + 4-gear gate on right stick" },
         { "triggers_seq", "Standard + sequential on right stick" },
         { NULL, NULL },
      },
      "triggers_hgate"
   },
   {
      "supermodel_gun_input",
      "Gun Input Mode",
      NULL,
      "Input source for the analog-gun games (The Lost World, Ocean Hunter, L.A. Machineguns). Hybrid accepts RetroArch Lightgun, Mouse and the left Analog Stick through one cursor per player, with the last moved source taking priority. Mouse + Analog Stick is the same without Lightgun, so the mouse moves the cursor relatively instead of following the system pointer. The other modes accept only the selected source. Changes take effect immediately.",
      NULL,
      "input",
      {
         { "hybrid",   "Hybrid (Lightgun / Mouse / Analog)" },
         { "lightgun", "Lightgun" },
         { "mouse_analog", "Mouse + Analog Stick" },
         { "mouse",    "Mouse" },
         { "analog",   "Analog Stick Cursor" },
         { NULL, NULL },
      },
      "hybrid"
   },
   {
      "supermodel_offscreen_reload_shortcut",
      "The Lost World: Off-Screen Reload Shortcut",
      NULL,
      "The Lost World reloads by shooting off-screen, which a real light gun does by itself. With the shortcut, the Lightgun Reload input, the right mouse button and the pad's A button (or L when the shoulders are not Test/Service) also fire an off-screen shot without aiming away. Changes take effect immediately.",
      NULL,
      "input",
      {
         { "enabled",  NULL },
         { "disabled", NULL },
         { NULL, NULL },
      },
      "enabled"
   },
   {
      "supermodel_mouse_edge_offscreen_reload",
      "The Lost World: Mouse Edge Reload",
      NULL,
      "A mouse shot within 5% of the screen edge counts as an off-screen reload. Changes take effect immediately.",
      NULL,
      "input",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "disabled"
   },
   {
      "supermodel_star_wars_input",
      "Star Wars Trilogy Input Mode",
      NULL,
      "Input source for the arcade yoke in Star Wars Trilogy Arcade. Hybrid accepts RetroArch Lightgun, Mouse and the left Analog Stick, with the last moved source taking priority, so the stick always returns to a stable centre. Mouse + Analog Stick is the same without Lightgun, so the mouse moves the yoke relatively instead of following the system pointer. The other modes accept only the selected source. Changes take effect immediately.",
      NULL,
      "input",
      {
         { "hybrid",       "Hybrid (Lightgun / Mouse / Analog)" },
         { "lightgun",     "Lightgun" },
         { "mouse_analog", "Mouse + Analog Stick" },
         { "mouse",        "Mouse" },
         { "analog",       "Analog Stick" },
         { NULL, NULL },
      },
      "hybrid"
   },
   {
      "supermodel_star_wars_upright_x_inversion",
      "Star Wars Trilogy Upright X-Axis Inversion",
      NULL,
      "Invert the horizontal analog input when Star Wars Trilogy Arcade's NVRAM cabinet type is Upright, matching that cabinet's axis orientation. Disable it when the frontend or the input device already applies the inversion. Changes take effect immediately.",
      NULL,
      "input",
      {
         { "enabled",  NULL },
         { "disabled", NULL },
         { NULL, NULL },
      },
      "enabled"
   },
   {
      "supermodel_force_feedback",
      "Force Feedback",
      NULL,
      "Enable force feedback for racing games (requires compatible hardware).",
      NULL,
      "input",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "enabled"
   },
   {
      "supermodel_steering_response",
      "Driving Steering Response",
      NULL,
      "Applied only to driving games. Select the steering response curve; Progressive reduces sensitivity around the center while retaining the full output range.",
      NULL,
      "input",
      {
         { "linear",      "Linear" },
         { "progressive", "Progressive (Fine Center)" },
         { NULL, NULL },
      },
      "linear"
   },
   {
      "supermodel_steering_output_range",
      "Driving Steering Output Range",
      NULL,
      "Applied only to driving games. Scale steering around its center. Values below 100% reduce the emulated wheel range; values above 100% reach full lock with less physical stick travel.",
      NULL,
      "input",
      {
         { "50",   "50%" },
         { "60",   "60%" },
         { "63",   "63% (30-80-D0)" },
         { "70",   "70%" },
         { "80",   "80%" },
         { "90",   "90%" },
         { "100",  "100%" },
         { "110",  "110%" },
         { "120",  "120%" },
         { "130",  "130%" },
         { "140",  "140%" },
         { "150",  "150%" },
         { NULL, NULL },
      },
      "100"
   },
   {
      "supermodel_accelerator_output_range",
      "Driving Accelerator Output Range",
      NULL,
      "Applied only to driving games. Scale the accelerator from its zero rest position. Values below 100% reduce the maximum emulated pedal output; values above 100% reach full output with less physical trigger travel.",
      NULL,
      "input",
      {
         { "50",   "50%" },
         { "60",   "60%" },
         { "70",   "70%" },
         { "75.3", "75.3% (00-C0)" },
         { "80",   "80%" },
         { "90",   "90%" },
         { "100",  "100%" },
         { "110",  "110%" },
         { "120",  "120%" },
         { "130",  "130%" },
         { "140",  "140%" },
         { "150",  "150%" },
         { NULL, NULL },
      },
      "100"
   },
   {
      "supermodel_brake_output_range",
      "Driving Brake Output Range",
      NULL,
      "Applied only to driving games. Scale the brake from its zero rest position. Values below 100% reduce the maximum emulated pedal output; values above 100% reach full output with less physical trigger travel.",
      NULL,
      "input",
      {
         { "50",   "50%" },
         { "60",   "60%" },
         { "70",   "70%" },
         { "75.3", "75.3% (00-C0)" },
         { "80",   "80%" },
         { "90",   "90%" },
         { "100",  "100%" },
         { "110",  "110%" },
         { "120",  "120%" },
         { "130",  "130%" },
         { "140",  "140%" },
         { "150",  "150%" },
         { NULL, NULL },
      },
      "100"
   },
   // Audio
   {
      "supermodel_sound_enable",
      "Sound Enable",
      NULL,
      "Enable or disable sound emulation. Disabling sound can significantly improve performance on slow hardware. Takes effect after restarting content.",
      NULL,
      "audio",
      {
         { "enabled",  NULL },
         { "disabled", NULL },
         { NULL, NULL },
      },
      "enabled"
   },
   {
      "supermodel_sound_volume",
      "Sound Volume",
      NULL,
      "Adjust overall sound volume.",
      NULL,
      "audio",
      {
         { "0",   "0%" },
         { "10",  "10%" },
         { "20",  "20%" },
         { "30",  "30%" },
         { "40",  "40%" },
         { "50",  "50%" },
         { "60",  "60%" },
         { "70",  "70%" },
         { "80",  "80%" },
         { "90",  "90%" },
         { "100", "100%" },
         { "110", "110%" },
         { "120", "120%" },
         { "130", "130%" },
         { "140", "140%" },
         { "150", "150%" },
         { "160", "160%" },
         { "170", "170%" },
         { "180", "180%" },
         { "190", "190%" },
         { "200", "200%" },
         { NULL, NULL },
      },
      "100"
   },
   {
      "supermodel_music_volume",
      "Music Volume",
      NULL,
      "Adjust DSB music volume (affects games with separate music board e.g. Sega Rally 2, Virtua Fighter 3).",
      NULL,
      "audio",
      {
         { "0",   "0%" },
         { "10",  "10%" },
         { "20",  "20%" },
         { "30",  "30%" },
         { "40",  "40%" },
         { "50",  "50%" },
         { "60",  "60%" },
         { "70",  "70%" },
         { "80",  "80%" },
         { "90",  "90%" },
         { "100", "100%" },
         { "110", "110%" },
         { "120", "120%" },
         { "130", "130%" },
         { "140", "140%" },
         { "150", "150%" },
         { "160", "160%" },
         { "170", "170%" },
         { "180", "180%" },
         { "190", "190%" },
         { "200", "200%" },
         { NULL, NULL },
      },
      "100"
   },
   {
      "supermodel_scsp_dsp",
      "SCSP DSP Engine",
      NULL,
      "Select the Sega Custom Sound Processor DSP implementation. The modern MAME-derived engine is recommended; use Legacy ElSemi for games with audio compatibility issues such as Fighting Vipers 2. Takes effect after restarting content.",
      NULL,
      "audio",
      {
         { "new",    "New (MAME, Default)" },
         { "legacy", "Legacy (ElSemi)" },
         { NULL, NULL },
      },
      "new"
   },
   // CPU
   {
      "supermodel_frameskip",
      "Frame Skip",
      NULL,
      "Skip rendering every N frames to reduce GPU load on slow hardware. 'Disabled' turns frame skipping off. Higher values improve speed at the cost of visual smoothness.",
      NULL,
      "cpu",
      {
         { "0", "Disabled" },
         { "1", "Skip 1 (render every 2nd frame)" },
         { "2", "Skip 2 (render every 3rd frame)" },
         { "3", "Skip 3 (render every 4th frame)" },
         { NULL, NULL },
      },
      "0"
   },
   {
      "supermodel_ppc_frequency",
      "PowerPC CPU Frequency",
      NULL,
      "Adjust PowerPC CPU frequency to trade cycle accuracy for performance on low-end hardware. 'Auto' follows the game's stepping (66/100/166 MHz): a Stepping 2.x game such as Daytona 2 runs at 166 MHz, which is over twice the CPU work of 70 MHz. Underclocking is the single biggest performance lever on weak hardware, at the cost of cycle accuracy.",
      NULL,
      "cpu",
      {
         { "auto", "Auto (Default)" },
         { "25",   "25 MHz" },
         { "33",   "33 MHz (Half Speed - Aggressive)" },
         { "50",   "50 MHz (0.75x Speed)" },
         { "66",   "66 MHz (Step 1.0 Default)" },
         { "70",   "70 MHz (Fast - Underclocked)" },
         { "100",  "100 MHz (Step 1.5 Default)" },
         { "133",  "133 MHz (2.0x Base)" },
         { "166",  "166 MHz (Step 2.x Default)" },
         { "200",  "200 MHz (Max)" },
         { NULL, NULL },
      },
      "auto"
   },
   {
      "supermodel_emulation_threading",
      "Emulation Threading",
      NULL,
      "Select how Supermodel distributes emulation work across host CPU threads. Multi-threaded runs the sound and drive boards on worker threads; Multi-threaded + GPU also overlaps PowerPC emulation with graphics processing. This is independent of RetroArch's Threaded Video setting. Restart content to apply.",
      NULL,
      "cpu",
      {
         { "single",    "Single Thread" },
         { "multi",     "Multi-threaded" },
         { "multi_gpu", "Multi-threaded + GPU (Default)" },
         { NULL, NULL },
      },
      "multi_gpu"
   },
   {
      "supermodel_link_cable",
      "Link Cable",
      NULL,
      "Connect the network boards of the cabinets that run together in one session of the frontend. Each console is one cabinet and the first is the Master. Linked Cabinets does not count then: it is for netplay between machines. Off runs every cabinet on its own. Changing it resets the machine.",
      NULL,
      "system",
      {
         { "enabled",  "Enabled" },
         { "disabled", "Disabled" },
         { NULL, NULL },
      },
      "enabled"
   },
#ifdef HAVE_PPC_JIT
   {
      "supermodel_jit_enable",
      "JIT Recompiler (ARM64)",
      NULL,
      "Enable the ARM64 JIT recompiler for the PowerPC CPU. Disable to use the interpreter, the reference for correctness and debugging.",
      NULL,
      "cpu",
      {
         { "enabled",  "Enabled" },
         { "disabled", "Disabled (Interpreter)" },
         { NULL, NULL },
      },
      "enabled"
   },
#endif
   { NULL, NULL, NULL, NULL, NULL, NULL, {{NULL, NULL}}, NULL },
};

// --- Helper: Read Core Option ---
static const char* option_get(const char* key, const char* default_value)
{
   struct retro_variable var = { key, NULL };
   if (environ_cb && environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      return var.value;
   return default_value;
}

// Cache for parsed options
#include "CoreOptionsTypes.h"

// --- Update Core Options ---
void update_core_options(void)
{
   g_options.initial_nvram_setup =
      strcmp(option_get("supermodel_initial_nvram_setup", "enabled"),
             "enabled") == 0;

   g_options.nvram_settings_enabled =
      strcmp(option_get("supermodel_nvram_settings", "disabled"),
             "enabled") == 0;

   g_options.link_cable = strcmp(option_get("supermodel_link_cable", "enabled"), "disabled") != 0;
   // network_board and network_cabinets are derived from the per-game Linked
   // Cabinets option in libretro.cpp (configure_network_topology).

   const char* resolution = option_get("supermodel_resolution", "native");
   if (strcmp(resolution, "half") == 0)
      g_options.resolution_multiplier = 0.5f;
   else if (strcmp(resolution, "2x") == 0)
      g_options.resolution_multiplier = 2.0f;
   else if (strcmp(resolution, "3x") == 0)
      g_options.resolution_multiplier = 3.0f;
   else if (strcmp(resolution, "4x") == 0)
      g_options.resolution_multiplier = 4.0f;
   else
      g_options.resolution_multiplier = 1.0f;  // native

   g_options.timing_overlay = strcmp(option_get("supermodel_timing_overlay", "disabled"), "enabled") == 0;

   {
      const char *aspect = option_get("supermodel_aspect_ratio", "auto");
      g_options.aspect_ratio = strcmp(aspect, "4_3") == 0  ? AspectRatioMode::FourThree
                             : strcmp(aspect, "16_9") == 0 ? AspectRatioMode::SixteenNine
                                                           : AspectRatioMode::Auto;
      const char *widescreen = option_get("supermodel_wide_screen", "disabled");
      // 4:3 overrides the hack: the 3D view is not widened for a 4:3 frame.
      g_options.widescreen = strcmp(widescreen, "disabled") != 0 &&
                             g_options.aspect_ratio != AspectRatioMode::FourThree;
      g_options.wide_background = g_options.widescreen &&
                                  strcmp(widescreen, "wide_background") == 0;
   }
#if defined(USE_LEGACY3D)
   g_options.renderer_3d = Renderer3D::Legacy3D;
#elif defined(HAVE_LEGACY3D)
   g_options.renderer_3d =
      strcmp(option_get("supermodel_renderer_3d", "new3d"), "legacy3d") == 0
         ? Renderer3D::Legacy3D : Renderer3D::New3D;
#else
   g_options.renderer_3d = Renderer3D::New3D;
#endif
   // Legacy3D only draws with OpenGL. While content runs, g_rhi says that something else does.
   if (g_rhi)
      g_options.renderer_3d = Renderer3D::New3D;
   strlcpy(g_options.renderer, option_get("supermodel_renderer", "auto"), sizeof(g_options.renderer));
#ifdef HAVE_LEGACY3D
   g_options.legacy_multi_texture =
      strcmp(option_get("supermodel_legacy_multi_texture", "disabled"), "enabled") == 0;
#else
   g_options.legacy_multi_texture = false;
#endif
#ifdef HAVE_QUAD_RENDERING
   g_options.quad_rendering =
      strcmp(option_get("supermodel_quad_rendering", "disabled"), "enabled") == 0;
#else
   g_options.quad_rendering = false;
#endif
#ifdef HAVE_CRT_COLOURS
   g_options.crt_colors = atoi(option_get("supermodel_crt_colors", "0"));
   if (g_options.crt_colors < 0 || g_options.crt_colors > 5)
      g_options.crt_colors = 0;
#else
   g_options.crt_colors = 0;
#endif

#ifdef HAVE_SUPERSAMPLING
   g_options.supersampling = atoi(option_get("supermodel_supersampling", "1"));
   if (g_options.supersampling < 1 || g_options.supersampling > 8)
      g_options.supersampling = 1;
#else
   g_options.supersampling = 1;
#endif

   g_options.no_white_flash =
      strcmp(option_get("supermodel_no_white_flash", "disabled"), "enabled") == 0;
   g_options.av_timing_mode =
      strcmp(option_get("supermodel_av_timing", "60hz"), "native") == 0
         ? AVTimingMode::Native57524Hz : AVTimingMode::Default60Hz;

   g_options.upscale_mode = atoi(option_get("supermodel_upscale_mode", "2"));
   if (g_options.upscale_mode < 0 || g_options.upscale_mode > 3)
      g_options.upscale_mode = 2;
   {
      const char *crosshairs = option_get("supermodel_crosshairs", "auto");
      // Accept the values used by earlier builds so an existing .opt file
      // cannot leave the option in an undefined state.
      g_options.crosshairs = strcmp(crosshairs, "auto") == 0 ? CROSSHAIRS_AUTOMATIC
                           : strcmp(crosshairs, "enabled") == 0 ? 3u
                           : strcmp(crosshairs, "disabled") == 0 ? 0u
                           : static_cast<unsigned>(atoi(crosshairs)) & 3u;
   }

   g_options.sound_enable = strcmp(option_get("supermodel_sound_enable", "enabled"), "enabled") == 0;
   g_options.sound_volume = atoi(option_get("supermodel_sound_volume", "100"));
   g_options.music_volume = atoi(option_get("supermodel_music_volume", "100"));
   g_options.legacy_sound_dsp =
      strcmp(option_get("supermodel_scsp_dsp", "new"), "legacy") == 0;

   g_options.service_on_sticks = strcmp(option_get("supermodel_service_buttons", "sticks"), "sticks") == 0;
   {
      const char *layout = option_get("supermodel_driving_layout", "triggers_hgate");
      g_options.driving_layout = strcmp(layout, "triggers") == 0     ? DrivingLayout::TriggersGate
                               : strcmp(layout, "triggers_seq") == 0 ? DrivingLayout::TriggersSequential
                               : strcmp(layout, "default") == 0      ? DrivingLayout::Default
                               : DrivingLayout::TriggersHGate;
   }
   {
      const char *gun_input = option_get("supermodel_gun_input", "hybrid");
      g_options.gun_input = strcmp(gun_input, "lightgun") == 0 ? GunInput::Lightgun
                          : strcmp(gun_input, "mouse") == 0    ? GunInput::Mouse
                          : strcmp(gun_input, "mouse_analog") == 0 ? GunInput::MouseAnalog
                          : strcmp(gun_input, "analog") == 0   ? GunInput::AnalogSticks
                          : GunInput::Hybrid;
      g_options.offscreen_trigger_reload =
         strcmp(option_get("supermodel_offscreen_reload_shortcut", "enabled"), "enabled") == 0;
      g_options.mouse_edge_offscreen_reload =
         strcmp(option_get("supermodel_mouse_edge_offscreen_reload", "disabled"), "enabled") == 0;
      const char *star_wars_input = option_get("supermodel_star_wars_input", "hybrid");
      g_options.star_wars_input = strcmp(star_wars_input, "lightgun") == 0 ? StarWarsInput::Lightgun
                                : strcmp(star_wars_input, "mouse_analog") == 0 ? StarWarsInput::MouseAnalog
                                : strcmp(star_wars_input, "mouse") == 0  ? StarWarsInput::Mouse
                                : strcmp(star_wars_input, "analog") == 0 ? StarWarsInput::AnalogSticks
                                : StarWarsInput::Hybrid;
   }
   g_options.star_wars_upright_x_inversion =
      strcmp(option_get("supermodel_star_wars_upright_x_inversion", "enabled"),
             "enabled") == 0;
   g_options.force_feedback = strcmp(option_get("supermodel_force_feedback", "enabled"), "enabled") == 0;
   g_options.steering_progressive =
      strcmp(option_get("supermodel_steering_response", "linear"), "progressive") == 0;
   g_options.steering_output_range =
      atoi(option_get("supermodel_steering_output_range", "100"));
   {
      const char *accelerator_range = option_get("supermodel_accelerator_output_range", "100");
      const char *brake_range = option_get("supermodel_brake_output_range", "100");
      g_options.accelerator_output_range_per_mille =
         strcmp(accelerator_range, "75.3") == 0 ? 753 : atoi(accelerator_range) * 10;
      g_options.brake_output_range_per_mille =
         strcmp(brake_range, "75.3") == 0 ? 753 : atoi(brake_range) * 10;
   }

   // Parse frame skip option
   g_options.frameskip = atoi(option_get("supermodel_frameskip", "0"));
   if (g_options.frameskip < 0) g_options.frameskip = 0;
   if (g_options.frameskip > 3) g_options.frameskip = 3;

   // Parse PowerPC frequency option
   const char* ppc_freq = option_get("supermodel_ppc_frequency", "auto");
   if (strcmp(ppc_freq, "auto") == 0)
      g_options.ppc_frequency = 0;
   else
   {
      int mhz = atoi(ppc_freq);
      g_options.ppc_frequency = (mhz > 0) ? mhz : 0;
   }

   {
      const char *threading = option_get("supermodel_emulation_threading", "multi_gpu");
      g_options.emulation_threading =
         strcmp(threading, "single") == 0 ? EmulationThreading::SingleThread
         : strcmp(threading, "multi") == 0 ? EmulationThreading::MultiThreaded
         : EmulationThreading::MultiThreadedGPU;
   }

#ifdef HAVE_PPC_JIT
   g_options.jit_enable = strcmp(option_get("supermodel_jit_enable", "enabled"), "enabled") == 0;
#else
   g_options.jit_enable = false;
#endif

   // if (log_cb)
   // {
   //    log_cb(RETRO_LOG_INFO, "[Supermodel] Options updated: Resolution=%dx, Widescreen=%d\n",
   //           g_options.resolution_multiplier, g_options.widescreen);
   // }
}
