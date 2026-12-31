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
 * Namco21.h
 *
 * The Namco System 21 with the C67: two 68000s, a master and four slave DSPs for the 3D, a C68 for the controls, and
 * a 6809 for the sound with a C140 and a YM2151. Driver's Eyes has one DSP in place of those five, and three such
 * boards, of which this is the one for the screen in the middle.
 *
 * And its first board, that of the three Winning Runs: also with one DSP, but a third 68000 that draws a bitmap in the
 * place of the sprites, and a C65 for the controls.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, David Haywood, R. Belmont and others), with
 * the corrections of Supermodel's port of it. Portions Copyright (c) the authors of those parts of MAME, used under
 * the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 */

#ifndef INCLUDED_NAMCO21_H
#define INCLUDED_NAMCO21_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/68K/68K.h"
#include "CPU/Bus.h"
#include "CPU/HD63705/HD63705.h"
#include "CPU/M6809/M6809.h"
#include "CPU/M740/M740.h"
#include "CPU/TMS32025/TMS32025.h"
#include "Game.h"
#include "GameLoader.h"
#include "Graphics/Render2D.h"
#include "Inputs/Inputs.h"
#include "Namco21Render.h"
#include "Namco21Video.h"
#include "Namco22/Namco22Link.h"
#include "OSD/Outputs.h"
#include "Sound/C140.h"
#include "Sound/Resampler.h"
#include "Sound/YM2151.h"

#include "Types.h"
#include "Util/Config.h"
#include "Util/FrameTimings.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Samples that there is room for: more than are made in two frames */
#define NAMCO21_SOUND_FRAMES 2048
#define NAMCO21_C140_FRAMES  1024
/* and that can be left when a frame is over */
#define NAMCO21_SOUND_LEFT   64
/* What a state has below their 16 bits. Older ones have none. */
#define NAMCO21_PARTS_BLOCK  "Namco System 21 C140 Parts"

#define NAMCO21_MAINS        3           /* 68000s, with that of the graphics */

#define NAMCO21_QUEUE_WORDS  0xC000      /* from the master to the slaves */
#define NAMCO21_OUTPUT_WORDS 0x1000      /* of a slave, at most for a model */

/* The registers of a C148, of which each 68000 has one: the levels of its interrupts */
typedef struct namco21_levels
{
   UINT8 cpu, ex, position, serial, blanking;
   UINT8 bus;
} namco21_levels_t;

/* All that changes but for the memories and the chips */
typedef struct namco21_state
{
   UINT64 sound_time;                    /* cycles of the 6809 since power on, while it is held as well */
   UINT64 c140_frames, ym_frames;        /* samples made since then */
   INT32 main_credit[NAMCO21_MAINS];                 /* parts of cycles that are left, see run_slice() */
   INT32 dsp_credit[2];
   INT32 c68_credit;
   INT32 sound_credit;
   UINT32 queue_start, queued;           /* words for the slaves, */
   UINT32 announced;                     /* and those that they know about */
   UINT32 output_count;
   UINT32 direct_count;
   UINT32 point_ram_address;
   UINT32 point_address;                 /* of the point ROM */
   UINT32 point;                         /* that was read from it */
   UINT16 queue[NAMCO21_QUEUE_WORDS];
   UINT16 output[NAMCO21_OUTPUT_WORDS];  /* a count, a colour or number of a quad, and corners */
   UINT16 direct[256];                   /* a quad that the master makes itself */
   UINT16 list_address;                  /* where the transfer to the slaves goes on, 0 if it is over, bit 15 for
                                          * a list of models */
   UINT16 finish_port, direct_port;
   UINT16 point_ram_control;
   UINT16 video_enable;
   UINT16 sprite_position[4];
   UINT8 depth_cue[2][0x400];
   namco21_levels_t levels[NAMCO21_MAINS];
   UINT8 lines[NAMCO21_MAINS];           /* of a 68000's interrupts that are requested, by level */
   UINT8 passing[NAMCO21_MAINS];         /* those of them that end when they are acknowledged */
   UINT8 irq_level[NAMCO21_MAINS];
   UINT8 second_runs;                    /* the slave 68000 and that of the graphics, */
   UINT8 dsps_run;                       /* the DSPs, */
   UINT8 c68_runs;
   UINT8 sound_runs;                     /* and the 6809 are not held in reset */
   UINT8 point_waits;                    /* the upper bits of it were not read */
   UINT8 finished;                       /* the master is with its list, */
   UINT8 slaves_busy;                    /* and there was something for the slaves */
   UINT8 needs_start;
   UINT8 bank;                           /* of the sound program */
   UINT8 half;                           /* of the buttons that the C68 sees */
   UINT8 test, test_pressed;             /* a switch that stays where it is put */
   /* Of Driver's Eyes and Winning Run */
   UINT8 gear;                           /* 0 for neutral */
   UINT32 polygon_words, polygon_size;
   UINT32 port_address;                  /* of the point ROM */
   UINT16 polygon[256 * 3 + 1];
   UINT16 control[8];                    /* of the RAM that the DSP shares */
   UINT16 busy, complete;
   UINT16 volumes[2][4];                 /* two MB87077, for the C140 and the YM2151 */
   UINT8 volume_control[2];
   /* Of Winning Run */
   UINT16 bitmap_colour;                 /* bits 8 to 11 of its pens */
   UINT16 bitmap_place[8];               /* 0 its column at the left, 1 its line at the top */
   UINT8 bitmap_mask;                    /* the last one */
   UINT8 bitmap_on;                      /* the picture is */
   UINT8 position;                       /* the line of the interrupt, of 240 */
   UINT8 analog_control, analog_data;    /* of the C65's converter, */
   UINT8 analog_done;                    /* 2 for a value, 1 if that was seen */
   UINT8 registers[0x40];                /* and others that it has */
   UINT32 frame;
} namco21_state_t;

struct namco21;

typedef struct namco21_main
{
   struct namco21 *board;
   int index;                            /* 0 the master, 1 the slave, 2 that of the graphics */
   bus_t bus;
   M68KCtx context;
} namco21_main_t;

/* What there are in half a line, in @part: cycles of the 68000s, of a DSP, of the 6809 and of what reads the controls */
typedef struct namco21_cycles
{
   INT32 part, main, dsp, sound, controls;
} namco21_cycles_t;

typedef struct namco21
{
   const config_t *config;
   inputs_t *inputs;
   outputs_t *outputs;

   /* The memories, all in one allocation: 16-bit words of the host but where it says otherwise */
   UINT8 *memory;
   /* The ones that are part of the state come first */
   UINT16 *ram[NAMCO21_MAINS];           /* 64 KB, 256 KB and 128 KB */
   UINT16 *shared_ram;                   /* 64 KB */
   UINT16 *dsp_ram;                      /* 32K words */
   UINT16 *palette_ram, *palette_more;   /* 64 KB each */
   UINT16 *sprite_ram;                   /* 128 KB */
   UINT16 *link_ram;                     /* 16 KB, but for Driver's Eyes */
   UINT16 *dsp_program[2];               /* 16K and 4K words */
   UINT8 *point_ram;                     /* 128 KB */
   UINT8 *dual_ram;                      /* 2 KB that all but the DSPs have */
   UINT8 *sound_ram;                     /* 8 KB */
   UINT16 *model_ram, *exchange_ram;     /* 32K and 4K words, for the DSP of Driver's Eyes and Winning Run */
   UINT16 *more_ram;                     /* 64 KB of the master, */
   UINT16 *graphics_ram;                 /* 64 KB that the third 68000 has too, */
   UINT8 *bitmap;                        /* and NAMCO21_BITMAP_SIZE bytes, all of Winning Run */
   UINT8 *nvram;                         /* 8 KB, */
   UINT8 *default_nvram;                 /* and how it comes with the game */
   UINT16 *program[NAMCO21_MAINS];       /* 1 MB, and 512 KB each */
   UINT16 *data, *more_data;             /* 1 MB each. The second is for the graphics of Winning Run. */
   UINT32 *points;                       /* 1M words of 24 bits, or 2M of 16 with one DSP */
   UINT16 *sample_rom;                   /* 4 MB */
   UINT16 *c67_program;                  /* 4K words */
   UINT8 *c68_program;                   /* 32 KB, for a C65 the ROM next to it, */
   UINT8 *c65_program;                   /* and this in it, 8 KB */
   UINT8 *sprite_texels;                 /* 4 MB */
   UINT8 *sound_program;                 /* in banks of 16 KB */
   UINT32 sound_banks;
   UINT32 point_mask;

   namco21_main_t main[NAMCO21_MAINS];
   tms32025_t dsp[2];                    /* the master, and one that does the work of four slaves in a quarter of
                                          * the time */
   tms32025_bus_t dsp_bus[2];
   m740_t c68;
   m740_bus_t c68_bus;
   hd63705_t c65;
   hd63705_bus_t c65_bus;
   m6809_t sound;
   m6809_bus_t sound_bus;
   c140_t c140;
   ym2151_t ym;
   namco22_link_t link;
   namco21_state_t state;
   namco21_video_t *video;
   game_t game;

   int kind;                             /* which game it is, for controls and protection */
   int mains;                            /* 68000s that there are */
   const namco21_cycles_t *cycles;
   bool has_dsps, has_c68;               /* the programs that MAME has as devices of their own are there */
   unsigned line;                        /* where the picture is, */
   unsigned lines_drawn;                 /* and of the bitmap */
   bool is_seen;                         /* this frame */
   int running;                          /* the 68000 that runs, -1 for none */
   int slave_reset;                      /* asked for by the master while it runs: 1 to be held, 0 let go, else -1 */
   bool dsp_runs;                        /* the slave does, or the only one, */
   bool dsp_reset;                       /* and it is to be reset */
   bool sound_cpu_runs;
   UINT8 buttons, more_buttons, coins, dips, gearbox;
   UINT8 analog[8];

   INT32 c140_samples[NAMCO21_C140_FRAMES * 2];
   unsigned c140_count;                  /* that are there */
   resampler_t resampler;                /* brings them to the rate of the YM2151 */
   INT32 (*filter)[RESAMPLER_TAPS];
   INT64 gains[2][2][2];                 /* of the C140 and the YM2151, for each output from left and right */
   INT32 mixed[NAMCO21_SOUND_FRAMES * 2];
   unsigned mixed_count;

   UINT32 *picture;                      /* where frames go to */
   size_t pitch;
   bool uses_gpu;                        /* they are not to go there, but are drawn */
   namco21_scene_t scene;
   void *render;                         /* with this, or NULL, */
   super_aa_t *super_aa;                 /* and this */
   frame_timings_t timings;
} namco21_t;

/* A machine without a game. The settings have to stay where they are. NULL if there is no memory. */
namco21_t *namco21_create(const config_t *config);
/* At any stage, with NULL too */
void namco21_free(namco21_t *m);

/* Whether it can be a machine for the game */
bool namco21_is_for(const game_t *game);

/* Gives it the ROMs of a game. Once. Logs why if it fails. */
bool namco21_load(namco21_t *m, const game_t *game, rom_set_t *roms);

void namco21_reset(namco21_t *m);

/* Frames a second are 38769220 / 2 / (616 * 525), or 60 of Winning Run, whose crystal has 38808000. In millionths of a
 * hertz. At that rate there are the YM2151's 3579545 / 64 samples a second, at any other @frame_rate as many for a
 * frame. The rate of the audio is @rate / @part, in Hz. */
unsigned namco21_frame_rate(const namco21_t *m);
void namco21_audio_rate(const namco21_t *m, unsigned frame_rate, unsigned *rate, unsigned *part);

/* Where the picture goes, NAMCO21_WIDTH by NAMCO21_HEIGHT pixels of 0xXXRRGGBB in rows that are @pitch bytes
 * apart, or NULL for none */
void namco21_set_picture(namco21_t *m, void *pixels, size_t pitch);

/* Before anything is attached: the picture is a GPU's, at any size, and does not go to where the one above does */
void namco21_use_gpu(namco21_t *m);
/* @render: that of namco21_render_create(), or NULL before it goes */
void namco21_attach_renderers(namco21_t *m, void *render, super_aa_t *super_aa);

/* Draws what there is once more */
void namco21_render_frame(namco21_t *m);

/* Runs a frame. @skip_render: the GPU does not draw it. The audio is stereo. */
void namco21_run_frame(namco21_t *m, bool skip_render, INT16 *audio, unsigned audio_frames);

void namco21_save_state(namco21_t *m, blockfile_t *file);
void namco21_load_state(namco21_t *m, blockfile_t *file);
void namco21_save_nvram(namco21_t *m, blockfile_t *file);
void namco21_load_nvram(namco21_t *m, blockfile_t *file);
/* As it was when it was new */
void namco21_clear_nvram(namco21_t *m);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO21_H */
