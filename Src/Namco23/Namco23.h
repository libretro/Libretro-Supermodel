/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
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
 * Namco23.h
 *
 * The Namco System 23, Super System 23 and its Evolution 2, and the System 22.5 before them: an R4650, an H8/3002
 * for the sound with a C352 and for the controls, whose board is on a serial line, and a C435 for the 3D. The link
 * for cabinets is there, but no other one is at its end.
 *
 * How the hardware works is what MAME found out (Ville Linde, Olivier Galibert, R. Belmont and others), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Ville Linde, Olivier Galibert, R. Belmont, used
 * under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO23_H
#define INCLUDED_NAMCO23_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/H8/H83002.h"
#include "CPU/MIPS3/R4650.h"
#include "Game.h"
#include "GameLoader.h"
#include "Graphics/Render2D.h"
#include "Inputs/Inputs.h"
#include "Model3/RTC72421.h"
#include "Namco22/Namco22Link.h"
#include "Namco23AMC.h"
#include "Namco23Camera.h"
#include "Namco23Geometry.h"
#include "Namco23IO.h"
#include "Namco23Picture.h"
#include "Namco23Render.h"
#include "Namco23Wheel.h"
#include "OSD/Outputs.h"
#include "Sound/C352.h"
#include "Types.h"
#include "Util/Config.h"
#include "Util/FrameTimings.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Frames of the C352 that there is room for: more than are made in two frames */
#define NAMCO23_SOUND_FRAMES 4096
/* and that can be left when a frame is over */
#define NAMCO23_SOUND_LEFT   64

/* All that changes but for the memories and the chips */
typedef struct namco23_state
{
   UINT64 sub_time;                      /* cycles of the sub CPU since power on, while it is held as well */
   UINT64 sound_frames;                  /* made by the C352 since then */
   INT32 main_credit;                    /* parts of cycles that are left, see run_line() */
   INT32 sub_credit;
   INT32 io_credit;
   INT32 line_from;                      /* that the C361 interrupts at, from the start of the blanking in twos */
   UINT32 line;
   UINT32 causes;                        /* of interrupts */
   UINT32 point_address;                 /* of the C417's port */
   UINT32 c412_address, c421_address;
   UINT32 list_address, list_size;       /* that the C435 is to read, */
   UINT32 list_position, list_end;       /* and where it is. 0 for the end if it isn't reading. */
   UINT32 turned;                        /* 256ths of a step of the bike's pedal */
   INT32 rest_frames;                    /* in which some controls stay in the middle */
   INT32 raft_lines;                     /* since the base of the seat last moved */
   UINT16 raft[4];                       /* how high its corners are */
   UINT16 mixer[0x400];                  /* of the C404 */
   UINT16 scroll_x, scroll_y;
   UINT16 scrolls[NAMCO23_HEIGHT];       /* x of each line */
   UINT16 c417_address;
   UINT16 c412_status, c412_control, c412_flags;
   UINT16 reel;
   UINT16 cz_registers[8];               /* the fog of a System 22.5 */
   UINT16 cz_banks[4 * 0x100];
   UINT16 sprite_attributes[NAMCO23_MAX_SPRITES * 4];
   UINT16 sprite_attribute;              /* that comes next */
   UINT8 blanking;                       /* the interrupt for it is not acknowledged */
   UINT8 line_armed;
   UINT8 list_waits;                     /* for the CPU to acknowledge the C435's interrupt */
   UINT8 c417_test;
   UINT8 sub_runs;
   UINT8 port8, port_a, port_b;          /* of the sub CPU */
   UINT8 clock_on, settings_on;          /* the chips at its second serial port */
   UINT8 clock_bit;
   UINT8 clock[7];
   UINT8 test, test_pressed;             /* a switch that stays where it is put */
   UINT8 unused[4];
} namco23_state_t;

typedef struct namco23
{
   const config_t *config;
   inputs_t *inputs;
   outputs_t *outputs;

   /* The memories, all in one allocation: 32-bit words of the host, whose high byte is the first, but where it
    * says otherwise */
   UINT8 *memory;
   /* The ones that are part of the state come first */
   UINT32 *ram;                          /* 16 MB */
   UINT32 *shared_ram;                   /* 64 KB, the sub CPU has it too */
   UINT32 *text_ram;                     /* 128 KB */
   UINT32 *palette_ram;                  /* 192 KB */
   UINT16 *c417_ram;                     /* 64K words */
   UINT16 *c412_ram;                     /* 2M words, 128K of the stencil and 512 of the fog */
   UINT16 *c421_ram;                     /* 512K and 32K words */
   UINT32 *nvram;                        /* 64 KB, */
   UINT32 *default_nvram;                /* and how it comes with the game */
   UINT32 *program;                      /* 4 or 8 MB */
   UINT32 *data;                         /* 32 MB */
   UINT32 *point_rom;                    /* 32 MB */
   UINT32 *tiles;                        /* see namco23_picture_memory_t */
   UINT8 *texels;                        /* 32 MB */
   UINT8 *sample_rom;                    /* 16 MB */
   UINT8 *sub_program;                   /* 512 KB */
   UINT8 *io_program;
   UINT8 *sprite_texels;                 /* 16 MB, of a System 22.5 */
   UINT8 *wheel_program;                 /* of the STR board of Race On! */
   UINT8 *amc_program;                   /* of the AMC board of Motocross Go! */

   r4650_t main;
   bus_t bus;
   h83002_t sub;
   bus_t sub_bus;
   h8_pins_t sub_pins;
   c352_t c352;
   namco23_io_t io;
   namco22_link_t link;
   rtc_t clock;
   namco23_camera_t camera;
   namco23_wheel_t wheel;
   namco23_amc_t amc;
   namco23_geometry_t *geometry;
   namco23_picture_t *picture;
   board_bands_t bands;
   namco23_state_t state;
   game_t game;

   bool super;                           /* a Super System 23, */
   bool evolution2;                      /* or that */
   bool gorgon;                          /* a System 22.5 */
   int controls;                         /* how they are wired */
   bool rests;                           /* they are left alone after a reset */
   UINT16 dips;
   UINT32 main_clock;                    /* in thousands */
   UINT32 tile_mask;
   int force;                            /* of the wheel, less than 0 to the left */

   INT16 sound[NAMCO23_SOUND_FRAMES * C352_OUTPUTS];
   unsigned sound_count;                 /* frames that are there */

   UINT32 *pixels;                       /* where frames go to */
   size_t pitch;
   bool uses_gpu;                        /* they are not to go there, but are drawn */
   bool skips;                           /* the frame that runs is not drawn at all */
   namco23_scene_t scene;
   void *render;                         /* with this of Namco23Render.h, which can be NULL, */
   super_aa_t *super_aa;                 /* and this */
   frame_timings_t timings;
} namco23_t;

/* A machine without a game. The settings have to stay where they are. NULL if there is no memory. */
namco23_t *namco23_create(const config_t *config);
/* At any stage, with NULL too */
void namco23_free(namco23_t *m);

/* Whether it can be a machine for the game */
bool namco23_is_for(const game_t *game);

/* Gives it the ROMs of a game. Once. Logs why if it fails. */
bool namco23_load(namco23_t *m, const game_t *game, rom_set_t *roms);

void namco23_reset(namco23_t *m);

/* Frames a second are 25600000 / (814 * 525). At that rate the C352 has 88200 samples a second, at any other
 * @frame_rate, in millionths of a hertz, as many for a frame: it is not resampled. The rate of the audio is
 * @rate / @part, in Hz. */
#define NAMCO23_FRAME_RATE 59904177
void namco23_audio_rate(unsigned frame_rate, unsigned *rate, unsigned *part);

/* Where the picture goes, NAMCO23_WIDTH by NAMCO23_HEIGHT pixels of 0xXXRRGGBB in rows that are @pitch bytes
 * apart, or NULL for none */
void namco23_set_picture(namco23_t *m, void *pixels, size_t pitch);

/* Or a GPU draws them. This is said once, after the ROMs came, */
void namco23_use_gpu(namco23_t *m);
/* and with what. @render: of namco23_render_create(), NULL if there is none now. */
void namco23_attach_renderers(namco23_t *m, void *render, super_aa_t *super_aa);

/* Runs a frame. @skip_render: the GPU does not draw it. The audio is stereo. */
void namco23_run_frame(namco23_t *m, bool skip_render, INT16 *audio, unsigned audio_frames);

/* Draws the last frame again, with the GPU */
void namco23_render_frame(namco23_t *m);

void namco23_save_state(namco23_t *m, blockfile_t *file);
void namco23_load_state(namco23_t *m, blockfile_t *file);
void namco23_save_nvram(namco23_t *m, blockfile_t *file);
void namco23_load_nvram(namco23_t *m, blockfile_t *file);
/* As it was when it was new */
void namco23_clear_nvram(namco23_t *m);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO23_H */
