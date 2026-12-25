#ifndef SUPERMODEL_CORE_OPTIONS_TYPES_H
#define SUPERMODEL_CORE_OPTIONS_TYPES_H

#include <boolean.h>
#include <retro_common_api.h>

/*
 * Pad layout for driving games. L/R always shift sequentially and L2/R2 are the pedals.
 * The optional layouts only decide whether the right stick also acts as a shifter.
 */
enum DrivingLayout {
   DRIVING_LAYOUT_DEFAULT,            /* right stick free */
   DRIVING_LAYOUT_GATE,       /* gears 1-4 on the right stick */
   DRIVING_LAYOUT_SEQUENTIAL, /* sequential shift on the right stick */
   DRIVING_LAYOUT_H_GATE       /* gears 1-4 on the right stick diagonals (H-pattern) */
};

/*
 * Renderer capabilities behind the 3D Renderer, CRT Colour and Supersampling options.
 * HAVE_LEGACY3D comes from the Makefile (Legacy3D sources in the build). The SuperAA
 * pass (CRT colour, supersampling) is only validated on desktop OpenGL.
 * New3D's native quad path is a geometry shader written for desktop OpenGL 4.1.
 */
#if !defined(ANDROID) && !defined(CORE_GLES) && !defined(HAVE_OPENGLES)
#define HAVE_CRT_COLOURS
#define HAVE_SUPERSAMPLING
#define HAVE_QUAD_RENDERING
#endif

enum Renderer3D {
   RENDERER_3D_NEW3D,
   RENDERER_3D_LEGACY3D
};

/*
 * Displayed aspect ratio. Auto follows the Widescreen Hack: 16:9 when it is on, 4:3
 * otherwise. 4:3 also disables the widescreen expansion; 16:9 with the hack off
 * stretches the 4:3 image.
 */
enum AspectRatioMode {
   ASPECT_RATIO_AUTO,
   ASPECT_RATIO_4_3,
   ASPECT_RATIO_16_9
};

/* Crosshairs value meaning "decide per game": The Lost World gets player 1's. */
#define CROSSHAIRS_AUTOMATIC 4u

/* Source of the per-player virtual gun cursors (Supermodel MOUSE5/MOUSE6). */
enum GunInput {
   GUN_INPUT_HYBRID,        /* RetroLightgun, RetroMouse or left stick; the last one moved wins */
   GUN_INPUT_LIGHTGUN,      /* RetroLightgun, absolute screen coordinates */
   GUN_INPUT_MOUSE_ANALOG,   /* RetroMouse or left stick (Hybrid without RetroLightgun) */
   GUN_INPUT_MOUSE,         /* RetroMouse, relative movement */
   GUN_INPUT_ANALOG_STICKS   /* RetroPad left stick moving a relative cursor */
};

/* Video cadence reported to the frontend (restart-dependent). */
enum AVTimingMode {
   AV_TIMING_60_HZ,      /* 60 Hz, as standalone Supermodel's default RefreshRate */
   AV_TIMING_NATIVE     /* the real Model 3 refresh rate (standalone -true-hz) */
};

/* Source of the Star Wars Trilogy yoke (Supermodel MOUSE7). */
enum StarWarsInput {
   STAR_WARS_INPUT_HYBRID,        /* light gun, mouse or absolute RetroPad stick, last moved wins */
   STAR_WARS_INPUT_LIGHTGUN,      /* RetroLightgun absolute coordinates (mouse as fallback) */
   STAR_WARS_INPUT_MOUSE_ANALOG,   /* mouse or absolute RetroPad stick (Hybrid without light gun) */
   STAR_WARS_INPUT_MOUSE,         /* RetroMouse relative movement */
   STAR_WARS_INPUT_ANALOG_STICKS   /* RetroPad left stick as an absolute arcade yoke */
};

/* Supermodel MultiThreaded / GPUMultiThreaded (read when the content starts). */
enum EmulationThreading {
   EMULATION_SINGLE_THREAD,
   EMULATION_MULTI_THREADED,      /* sound and drive boards on worker threads */
   EMULATION_MULTI_THREADED_GPU    /* also overlaps PowerPC emulation with rendering */
};

struct CoreOptions {
   bool initial_nvram_setup;
   bool nvram_settings_enabled;   /* per-game NVRAM Settings options are applied at start */
   float resolution_multiplier;
   enum AspectRatioMode aspect_ratio;
   bool widescreen;
   bool wide_background;     /* stretch the lower 2D layer too (needs widescreen) */
   int upscale_mode;         /* Supermodel UpscaleMode: 0=Nearest 1=Biquintic 2=Bilinear 3=Bicubic */
   bool no_white_flash;      /* Supermodel NoWhiteFlash: no white screen while 3D is disabled */
   enum AVTimingMode av_timing_mode;
   unsigned crosshairs;      /* Supermodel mask 0=off, 1=P1, 2=P2, 3=both, or CROSSHAIRS_AUTOMATIC */
   bool force_feedback;
   bool steering_progressive;             /* driving: quadratic fine-center steering curve */
   int steering_output_range;             /* driving: percent, 50..150 */
   int accelerator_output_range_per_mille;
   int brake_output_range_per_mille;
   int sound_volume;
   int music_volume;
   bool legacy_sound_dsp;    /* SCSP DSP: false = MAME (default), true = Legacy ElSemi */
   bool service_on_sticks;
   int ppc_frequency;
   int frameskip;
   enum EmulationThreading emulation_threading;
   bool sound_enable;
   bool jit_enable;
   bool timing_overlay;      /* draw the ImGui frame-timing overlay (costs a draw pass every frame) */
   enum DrivingLayout driving_layout;
   enum GunInput gun_input;
   bool offscreen_trigger_reload;     /* The Lost World: Reload/right button/A force an off-screen shot */
   bool mouse_edge_offscreen_reload;  /* The Lost World: a mouse shot at the screen edge reloads */
   enum StarWarsInput star_wars_input;
   bool star_wars_upright_x_inversion;
   enum Renderer3D renderer_3d;
   bool legacy_multi_texture; /* Supermodel MultiTexture (Legacy3D only) */
   bool quad_rendering;      /* Supermodel QuadRendering: New3D's geometry-shader quad path */
   int crt_colors;           /* Supermodel CRTcolors: 0 = none, 1-5 = monitor profiles */
   int supersampling;        /* Supermodel Supersampling: 1 = off, 2-8 = N x N samples */
   bool link_cable;          /* Connects the network board to the other cabinets of a session */
   bool network_board;       /* Supermodel Network: connect the Model 3 network board */
   unsigned network_cabinets; /* Supermodel NetworkCabinets: 1-17 linked cabinets (1 = none) */
   char renderer[16];        /* what to draw with: "auto", "opengl" or a rhi_backend_t's name */
};

RETRO_BEGIN_DECLS

extern struct CoreOptions g_options;

RETRO_END_DECLS

#endif
