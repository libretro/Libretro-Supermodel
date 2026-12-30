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
 * Namco22.h
 *
 * The Namco System 22 and Super System 22: a 68020, two C71 (TMS320C25) DSPs of which the slave's
 * work is done by Namco22Polygons.c, a C74 (M37702) or M37710 for the sound with a C352, and a
 * C139 to link cabinets.
 *
 * How the hardware works is what MAME found out (Phil Stroffolino, hap, R. Belmont), with the
 * corrections of Supermodel's port of it. Portions Copyright (c) Phil Stroffolino, hap, R.
 * Belmont, used under the BSD 3-Clause License: see Docs/THIRD_PARTY_NOTICES.txt.
 *
 * The picture is made without a GPU, as the board does it, at 640 by 480.
 */

#ifndef INCLUDED_NAMCO22_H
#define INCLUDED_NAMCO22_H

#include <boolean.h>

#include "BlockFile.h"
#include "CPU/68K/68K.h"
#include "CPU/Bus.h"
#include "CPU/M37710/M37710.h"
#include "CPU/TMS32025/TMS32025.h"
#include "Game.h"
#include "GameLoader.h"
#include "Graphics/Render2D.h"
#include "Inputs/Inputs.h"
#include "Namco22Link.h"
#include "Namco22Polygons.h"
#include "Namco22Render.h"
#include "Namco22Video.h"
#include "OSD/Outputs.h"
#include "OSD/libretro/board_bands.h"
#include "Sound/C352.h"
#include "Types.h"
#include "Util/Config.h"
#include "Util/FrameTimings.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Frames of the C352 that there is room for: more than are made in two frames */
#define NAMCO22_SOUND_FRAMES 4096
/* and that can be left when a frame is over */
#define NAMCO22_SOUND_LEFT   64

/* A sensor for something that turns, whose pulses the MCU counts. Times are in 256ths of a
 * microsecond. */
typedef struct namco22_optical
{
   INT32 period;                    /* 0 for one that stands still */
   INT32 left;                      /* until the next pulse */
   UINT8 timer;                     /* A2 or A3, */
   UINT8 up;                        /* and whether it counts up */
   UINT8 unused[2];
} namco22_optical_t;

/* All that changes but for the memories and the chips */
typedef struct namco22_state
{
   UINT64 sound_frames;             /* made by the C352, since the MCU's time began */
   INT32 main_credit;               /* parts of cycles that are left, see CYCLES() */
   INT32 dsp_credit[2];
   INT32 mcu_credit;
   INT32 serial_left;               /* clocks until the DSPs have the next word from each other */
   UINT32 frame;                    /* counts up at the first line */
   UINT32 line;
   UINT32 random;
   UINT32 point_address, point_data;                /* of the master DSP's ports */
   UINT32 pdp_frame, pdp_table;
   UINT32 bank;                     /* of the program ROM */
   UINT32 direct_count;
   INT32 motor_frames;
   INT32 position_line;             /* of its interrupt, or -1 */
   INT32 optical_left;              /* until the sensors are looked at again */
   namco22_optical_t optical[2];
   UINT16 text_registers[8];
   UINT16 cz_registers[8];
   UINT16 cz_banks[NAMCO22_CZ_BANKS * NAMCO22_CZ_WORDS];
   UINT16 direct[NAMCO22_DIRECT_WORDS];             /* a polygon that the master DSP sends */
   UINT16 keycus;
   UINT16 dsp_bank, dsp_latch;
   UINT16 upload_address;
   UINT16 pdp_waits_at;
   UINT16 serial_next, serial;      /* from the slave to the master */
   UINT16 spot_address, spot_enable;
   UINT16 volumes[4];
   UINT16 credits[2];
   UINT8 system[0x20];              /* registers of the C383 */
   UINT8 irq_requests, irq_enabled; /* a bit for each line */
   UINT8 irq_levels;                /* a bit for each level */
   UINT8 irq_level;                 /* as the 68020 has it */
   UINT8 master_on, slave_on, dsp_irqs;
   UINT8 bio;                       /* the pin of the master */
   UINT8 upload;                    /* what the next word for the slave is */
   UINT8 pdp_ran, pdp_waits, refreshed;
   UINT8 coins;
   UINT8 test, test_pressed;        /* a switch that stays where it is put */
   UINT8 mcu_control, mcu_outputs;
   UINT8 chip_select;
   UINT8 volume_control;
   UINT8 motor, motor_next;         /* of the skis' steps */
   UINT8 wheel_relay;               /* of the wheel's motor. It is on. */
} namco22_state_t;

typedef struct namco22
{
   const config_t *config;
   inputs_t *inputs;
   outputs_t *outputs;

   /* The memories, all in one allocation. Bytes are in the order of the 68020, words in that
    * of the host. */
   UINT8 *memory;
   /* The ones that are part of the state come first */
   UINT8 *ram;                      /* 128 KB, or 256 KB */
   UINT32 *polygon_ram;             /* 32K words of 24 bits, with their sign */
   UINT32 *point_ram;               /* 128K words of 24 bits */
   UINT16 *shared_ram;              /* 32 KB, the MCU has it too */
   UINT16 *master_ram;              /* 32 KB: data 0-3FFF, then program and data 4000-7FFF */
   UINT16 *slave_ram;               /* 16 KB: program and data 8000-9FFF */
   UINT8 *palette_ram;              /* 96 KB */
   UINT8 *character_ram;            /* 128 KB */
   UINT8 *mixer_ram;                /* 32 KB */
   UINT8 *fog_ram;                  /* 32 KB, */
   UINT8 *sprite_ram;               /* or of a Super System 22 this: 32 KB, */
   UINT8 *sprite_attributes;        /* A00 bytes, */
   UINT8 *vics_ram;                 /* 64 KB that sprites are copied from, */
   UINT8 *vics_registers;           /* 80 bytes, */
   UINT16 *spot_ram;                /* and 4 KB */
   UINT8 *eeprom;                   /* 8 KB, */
   UINT8 *default_eeprom;           /* and how it comes with the game */
   UINT16 *program;                 /* 2, 4 or 8 MB */
   UINT8 *mcu_rom;                  /* 512 KB */
   UINT8 *texels;                   /* 16 MB */
   UINT16 *tiles;                   /* 2 MB, */
   UINT8 *tile_attributes;          /* 512 KB */
   INT32 *point_rom;                /* 8 MB */
   UINT8 *sample_rom;               /* 16 MB */
   UINT8 *sprite_texels;            /* 16 MB, */
   UINT8 *gamma;                    /* or 768 bytes */
   UINT16 *dsp_program;             /* 8 KB in the C71s, */
   UINT8 *mcu_program;              /* 16 KB in the C74 */

   M68KCtx main;
   bus_t bus;
   tms32025_t master, slave;
   tms32025_bus_t master_bus, slave_bus;
   m37710_t mcu;
   m37710_ports_t mcu_ports;
   bus_t mcu_bus;
   c352_t c352;
   namco22_link_t link;
   namco22_video_t video;
   namco22_polygons_t *polygons;
   board_bands_t bands;
   namco22_state_t state;
   game_t game;

   UINT32 program_mask;             /* bytes, less 1 */
   bool super;
   bool has_dsps, has_mcu;          /* their programs are there */
   bool main_runs;
   int controls;                    /* how they are wired */
   int key_offset;                  /* where the key chip has its number, or -1 */
   UINT16 key_number;
   int start_lamp;                  /* output of the MCU, or -1 */
   UINT16 buttons;                  /* as they are read: 0 for one that is pressed */
   UINT16 analog[4];
   UINT16 gun[2];
   INT32 turning[2];                /* pedal, or both axes of a ball */

   bool wheel_motor;                /* it is told by the I/O board */
   int force;                       /* of the wheel, 3F at most to the right, or less than 0 to the left */

   UINT32 gains[C352_OUTPUTS];      /* 10000 for 1 */
   INT32 own_speaker[2];            /* of the cabinet, at the outputs for the rear: 2 for one as loud as those in front */
   INT16 sound[NAMCO22_SOUND_FRAMES * C352_OUTPUTS];
   unsigned sound_count;            /* frames that are there */

   UINT32 *picture;                 /* where frames go to */
   size_t pitch;
   bool skips;                      /* this one is not to be seen */
   bool uses_gpu;                   /* the picture is not to go there, but is drawn */
   namco22_scene_t scene;
   void *render;                    /* with this of Namco22Render.h, which can be NULL, */
   super_aa_t *super_aa;            /* and what comes after that */
   frame_timings_t timings;
} namco22_t;

/* A machine without a game. The settings have to stay where they are. NULL if there
 * is no memory. */
namco22_t *namco22_create(const config_t *config);
/* At any stage, with NULL too */
void namco22_free(namco22_t *m);

/* Whether it can be a machine for the game */
bool namco22_is_for(const game_t *game);

/* Gives it the ROMs of a game. Once. Logs why if it fails. */
bool namco22_load(namco22_t *m, const game_t *game, rom_set_t *roms);

void namco22_reset(namco22_t *m);

/* Frames a second are 25600000 / (814 * 525), and samples for each of them 1424.5: at any
 * @frame_rate, in millionths of a hertz, the C352 is not resampled. The rate of the audio is
 * @rate / @part, in Hz. */
#define NAMCO22_FRAME_RATE 59904177
void namco22_audio_rate(unsigned frame_rate, unsigned *rate, unsigned *part);

/* Where the picture goes, NAMCO22_WIDTH by NAMCO22_HEIGHT pixels of 0xXXRRGGBB in rows that are
 * @pitch bytes apart, or NULL for none */
void namco22_set_picture(namco22_t *m, void *pixels, size_t pitch);
/* Or a GPU draws it: said once before the first frame, */
void namco22_use_gpu(namco22_t *m);
/* and with what. @render: of namco22_render_create(), NULL if there is none now. */
void namco22_attach_renderers(namco22_t *m, void *render, super_aa_t *super_aa);

/* Runs a frame. The audio is stereo. @skip: only for a GPU. */
void namco22_run_frame(namco22_t *m, bool skip, INT16 *audio, unsigned audio_frames);
/* The last one again, with a GPU */
void namco22_render_frame(namco22_t *m);

void namco22_save_state(namco22_t *m, blockfile_t *file);
void namco22_load_state(namco22_t *m, blockfile_t *file);
void namco22_save_nvram(namco22_t *m, blockfile_t *file);
void namco22_load_nvram(namco22_t *m, blockfile_t *file);
/* As it was when it was new */
void namco22_clear_nvram(namco22_t *m);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_NAMCO22_H */
