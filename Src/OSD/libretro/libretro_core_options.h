/*
 * libretro_core_options.h
 *
 * The core options that every game has. libretroOptions.c adds those that depend
 * on the game.
 */

#ifndef INCLUDED_LIBRETRO_CORE_OPTIONS_H
#define INCLUDED_LIBRETRO_CORE_OPTIONS_H

#include <stddef.h>

#include "libretro.h"

#include "CoreOptionsTypes.h"
#include "CPU/PowerPC/ppc_regs.h"   /* PPC_JIT */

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

static const struct retro_core_option_v2_definition option_defs[] = {
   /* System */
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
   {
      "supermodel_forest_course",
      "Sega Rally 2: Forest Course",
      NULL,
      "Adds the unused sixth course of the ROMs to the courses of the Practice mode. It has no picture of its own there and shows that of Mountain. This changes the game's program. Requires restarting the content.",
      NULL,
      "system",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "disabled"
   },
   {
      "supermodel_debug_menu",
      "Scud Race: Debug Menu",
      NULL,
      "The Test button opens a hidden menu with tests of the Model 3's graphics hardware in place of the usual one, which is not available meanwhile. Only for the Australian version. This changes the game's program. Requires restarting the content.",
      NULL,
      "system",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "disabled"
   },
   /* Video */
   {
      "supermodel_resolution",
      "Internal Resolution",
      NULL,
      "Render at higher internal resolution for improved image quality. Lower values reduce GPU load. 'Half' (248x192) recommended for low-end systems. The sizes are those of the Model 3. System 32 games are drawn at so many times their own 320x224 or 416x224.",
      NULL,
      "video",
      {
         { "half",   "Half (248x192) - Low-End Mobile" },
         { "native", "Native (496x384) - Recommended" },
         { "2x",     "2x (992x768)" },
         { "3x",     "3x (1488x1152)" },
         { "4x",     "4x (1984x1536)" },
         { "8x",     "8x (3968x3072)" },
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
#ifdef HAVE_METAL
         { "metal",  "Metal" },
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
      "Which assembly programs the OpenGL (ARB2) renderer draws with. 'Auto' takes the highest tier the driver offers. 'ARB Assembly' runs with every vendor's driver; where the driver can, what has changed of a draw's parameters goes out in one call and vertices are written straight into a mapped ring. 'NVIDIA GPU Program 4' (GeForce 8 and later) sends a draw's parameters as one parameter buffer update, leaves out what is hidden or not seen before it is shaded, and can smooth the edges of polygons. 'NVIDIA GPU Program 5' (GeForce 400 and later) does so too, draws polygons that share their state in multi-draw-indirect batches and lets the GPU read their parameters itself. A tier the driver lacks falls back to the next one down, and the log says so. No other renderer uses this. Takes effect after restarting content.",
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
   {
      "supermodel_edge_antialiasing",
      "Edge Anti-Aliasing",
      NULL,
      "Smooth the edges of polygons by how much of a pixel they cover, as the arcade hardware always did. Disable for sharper edges and a little more speed. Far cheaper than supersampling, which can be used with it. The OpenGL (ARB2) renderer's ARB Assembly tier and Direct3D 9 below shader model 3 cannot. Requires restarting the content.",
      NULL,
      "video",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "enabled"
   },
#ifdef HAVE_QUAD_RENDERING
   {
      "supermodel_quad_rendering",
      "Quad Rendering",
      NULL,
      "Draw four-sided polygons as such, as the hardware of the Model 3 did. Disabled, each is split into two triangles, which is faster but can bend its texture and shading along the diagonal. The Direct3D 9 and OpenGL (ARB2) renderers can do so with games of the Model 2, but not of the Model 3. Requires restarting the content.",
      NULL,
      "video",
      {
         { "disabled", NULL },
         { "enabled",  NULL },
         { NULL, NULL },
      },
      "enabled"
   },
#endif
#ifdef HAVE_CRT_COLOURS
   {
      "supermodel_crt_colors",
      "CRT Colour",
      NULL,
      "Apply Supermodel's colour and gamma adaptation for the original arcade monitors. This is separate from a frontend CRT shader. Takes effect after restarting content.",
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
      "Anti-alias the picture with Supermodel's native supersampling: each output pixel is rendered from several internal samples. The scale applies on top of Internal Resolution: 2x uses 4 samples per pixel, 3x uses 9, and 8x uses 64. Higher values need much more GPU time and memory; where the GPU cannot do as many with the Internal Resolution there are fewer. Takes effect after restarting content.",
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
      "Suppress the white screen some games show while they disable 3D rendering, for example between scenes, and the flash of each shot in The House of the Dead (first version) and Virtua Cop 2. Equivalent to standalone Supermodel's NoWhiteFlash setting and patch set. Requires restarting the content.",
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
      "60 Hz, the default of standalone Supermodel, runs smoothly with correct audio pitch on ordinary 60 Hz and 120 Hz displays; the game runs about 4% faster than the arcade. Native reports the real Model 3 refresh rate (57.524160 Hz) for displays that can follow it (VRR/FreeSync/G-Sync); on a fixed 60 Hz display RetroArch then speeds up and re-pitches the audio, or the picture judders. Requires restarting the content.",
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
      "Select which native Supermodel crosshair is displayed in light gun games. Automatic shows player 1's in The Lost World, Time Crisis, Time Crisis II, Crisis Zone and Alien 3: The Gun, whose guns need an aim marker, and none in L.A. Machineguns and The Ocean Hunter, which draw their own.",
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
   /* Input */
   {
      "supermodel_service_buttons",
      "Service / Test Button Mapping",
      NULL,
      "Choose which buttons trigger the Service and Test (coin door) functions. With the sticks, R3 is Service, and Test, which opens the service menu, is R3 while L3 is held, so that neither stick opens it by accident.",
      NULL,
      "input",
      {
         { "sticks",    "R3, Hold L3 + R3 (Stick Click)" },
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
   /* Audio */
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

   /* CPU */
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
      "Select how Supermodel distributes emulation work across host CPU threads. Multi-threaded runs the sound and drive boards on worker threads; Multi-threaded + GPU also overlaps PowerPC emulation with graphics processing. With both, the picture of a Namco System 22 or 23 is drawn by several threads. This is independent of RetroArch's Threaded Video setting. Restart content to apply.",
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
#ifdef PPC_JIT
   {
      "supermodel_jit_enable",
      "JIT Recompiler",
      NULL,
      "Run the PowerPC of the Model 3 and the R4650 of the Namco System 23 through a recompiler (ARM and x86, of 32 and 64 bits), and the DSPs of the Namco System 21 and 22 (64 bits only). Disable to use the interpreter, the reference for correctness and debugging.",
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

#endif  /* INCLUDED_LIBRETRO_CORE_OPTIONS_H */
