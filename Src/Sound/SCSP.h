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
 * SCSP.h
 *
 * The Sega Custom Sound Processor (YMF292): 32 slots that play samples from its RAM, an
 * effect DSP, three timers, a MIDI port and the interrupts of the 68K that programs it.
 * This is one chip and nothing else. When it runs, and for how many samples, is up to the
 * sound board, which has two of them.
 */

#ifndef INCLUDED_SCSP_H
#define INCLUDED_SCSP_H

#include <boolean.h>
#include <retro_inline.h>

#include "BlockFile.h"
#include "Sound/SCSPKernels.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCSP_RAM_SIZE   0x100000
#define SCSP_SLOTS      32
#define SCSP_MAX_BLOCK  64       /* samples that are rendered in one go */

/* The phases of an envelope */
enum { SCSP_ATTACK = 0, SCSP_DECAY1, SCSP_DECAY2, SCSP_RELEASE };

typedef struct scsp_slot
{
   UINT16 regs[16];

   /* what the registers say */
   UINT32 start;                 /* in bytes */
   UINT16 loop_start, loop_end;  /* in samples */
   UINT16 invert;                /* the bits of a sample that are turned around (SBCTL) */
   UINT8  key;
   UINT8  source;                /* 0 RAM, 1 noise, 2 nothing */
   UINT8  loop_mode;             /* 0 none, 1 forward, 2 backward, 3 both in turn */
   UINT8  is_8bit;
   UINT8  rates[4];              /* of the phases */
   UINT8  decay_level;
   UINT8  key_scale;             /* what the pitch adds to the rates */
   UINT8  attack_hold;           /* no attenuation while in the attack */
   UINT8  loop_link;             /* the attack ends at the loop's start */
   UINT8  bypass;                /* no envelope */
   UINT8  direct;                /* no envelope, level or LFO */
   UINT8  stack_inhibit;
   UINT8  mod_level, mod_x, mod_y;
   UINT8  octave;                /* with the sign bit turned around */
   UINT16 frequency;
   UINT8  alfo_level, alfo_wave, plfo_level, plfo_wave;
   UINT8  lfo_rate, lfo_reset;
   UINT8  input, input_level;    /* of the DSP */
   UINT16 total_level;           /* in steps of the envelope */
   UINT32 wave_mask;
   INT16  volume[2];             /* 1.14, left and right */
   INT16  effect_volume[2];

   /* where it is */
   UINT32 phase;                 /* 14 bits after the point */
   UINT16 address;               /* in samples from the start */
   UINT8  in_loop;
   UINT8  backward;
   UINT8  playing;
   UINT8  state;
   UINT16 level;                 /* attenuation, 0 to 3FFh */
   UINT8  lfo;
   UINT16 lfo_count;
} scsp_slot_t;

typedef struct scsp_step
{
   UINT8  ira, iwa, ewa, masa, cra, twa, tra, ysel;
   UINT32 flags;
} scsp_step_t;

/* What a program comes down to, see translate_program() */
typedef struct scsp_op
{
   UINT8 code, a, b, y;
} scsp_op_t;

/* A part of a program that does the same to many samples, see make_plan(). What it reads and
 * writes are numbers of the arena. */
typedef struct scsp_part
{
   UINT8 code, mode;
   UINT8 first, count;           /* of the terms */
   UINT16 to, from, other;
   UINT8 a, b;
} scsp_part_t;

#define SCSP_PLAN_PARTS   256
#define SCSP_PLAN_TERMS   192
#define SCSP_PLAN_ARENA   0x4000

/* What the chip does with a page of its RAM, see SCSP_PAGE_USES() */
#define SCSP_PAGE_PLAYS   1      /* a slot may read it, */
#define SCSP_PAGE_EFFECTS 2      /* the DSP may read or write it, */
#define SCSP_PAGE_WRITES  4      /* and it may write it */

typedef struct scsp
{
   UINT16 *ram;                  /* 1 MB of 68K words in host order */
   UINT8  page_uses[256];        /* of 4 KB, */
   UINT8  pages_known;           /* unless a register has changed since */
   /* The words of a page that a slot may read within SCSP_MAX_BLOCK samples from @near_at on */
   UINT32 near_at[256];
   UINT16 near_first[256], near_end[256];
   UINT8  near_known[256];
   scsp_slot_t slots[SCSP_SLOTS];

   UINT32 samples;               /* since the reset */
   /* Slots with nothing to play, a bit each, of which only the LFO goes on. It is behind
    * since then. */
   UINT32 asleep;
   UINT32 asleep_since[SCSP_SLOTS];
   UINT32 noise;                 /* 17 bits */
   UINT32 noise_behind;          /* steps that it has not made, as nothing needed it */
   UINT8  key_execute;
   UINT16 volume;                /* 1.8 */
   UINT8  mvol, dac18, mem4;
   UINT8  monitor_slot;
   UINT16 monitor;
   UINT8  ring_base, ring_length;

   /* What slots modulate each other with: their output of the last four samples, and what
    * is left of slots that do not write it any more */
   INT16  history[4][SCSP_SLOTS];
   INT16  stack[2 * SCSP_SLOTS];

   struct
   {
      UINT8 control;
      UINT8 count;
      INT16 reload;              /* -1 for none */
   } timers[3];
   UINT16 sound_enable, sound_pending;
   UINT16 main_enable, main_pending;
   UINT8  levels[3];
   int    irq;                   /* level for the 68K, 0 to 7 */

   UINT8  midi[4];               /* input FIFO */
   UINT8  midi_read, midi_count, midi_overflow;

   UINT32 dma_ram;               /* in words */
   UINT16 dma_reg, dma_length;
   UINT8  dma_control;

   struct
   {
      UINT16 program[128 * 4];
      INT32  temp[128];          /* 24 bits */
      INT32  mems[32];
      INT32  mixs[16];           /* 20 bits */
      UINT16 coef[64];           /* 13 bits */
      UINT16 madrs[32];
      INT16  efreg[16];
      INT16  exts[2];

      INT32  inputs, shifted, y, read_value;
      UINT16 frc, adrs, dec, write_value;
      UINT32 address;
      UINT8  read_pending, write_pending;

      /* the steps that do anything */
      scsp_step_t steps[128];
      int    num_steps;
      scsp_op_t ops[128 * 8 + 1];
      INT16  factors[64 + 5];    /* the coefficients, and by YSEL what stays the same */
      UINT8  translated;

      /* the program for many samples at once, once it has been the same for a while */
      UINT8  plan;               /* PLAN_* */
      UINT32 steady;             /* samples since what it depends on was changed */
      int    num_parts;
      int    loop_first, loop_end;   /* the parts that are done for @loop_step samples in turn */
      int    loop_step;
      scsp_part_t parts[SCSP_PLAN_PARTS];
      struct { UINT16 x; UINT8 y; } terms[SCSP_PLAN_TERMS];
      struct { UINT16 to; UINT8 from; } fills[128];
      int    num_fills;
      struct { UINT16 at; UINT8 address, back; } temps[128];
      int    num_temps;
      INT32  arena[SCSP_PLAN_ARENA + 8];
      UINT8  changed;
      UINT8  writes_ram, writes_table;    /* the latter anywhere in 64K words */
   } dsp;

   /* What the slots have made that the DSP has not run for yet. scsp_flush() makes the
    * output of it. */
   struct
   {
      INT16 *out;
      int count;
      UINT16 used;               /* rows of @inputs, of which the others are 0 */
      INT32 left[SCSP_MAX_BLOCK], right[SCSP_MAX_BLOCK];
      INT32 inputs[16][SCSP_MAX_BLOCK];
   } queue;
   /* The output of each slot in a block, and the last four samples before */
   INT16 made[SCSP_SLOTS][4 + SCSP_MAX_BLOCK + SCSP_VECTOR];
   const scsp_kernels_t *kernels;
} scsp_t;

/* @ram: SCSP_RAM_SIZE bytes, which stay the caller's */
void   scsp_init(scsp_t *chip, UINT16 *ram);

/* Accesses to the registers, from the 68K or by DMA. The chip has to have been run up to the
 * sample they are at. */
UINT16 scsp_read(scsp_t *chip, UINT32 addr, UINT16 mask);
void   scsp_write(scsp_t *chip, UINT32 addr, UINT16 data, UINT16 mask);

/* A byte at the MIDI port. False, and nothing done, if there is no room for it. */
bool   scsp_midi_in(scsp_t *chip, UINT8 data);

/* How many samples it takes until a timer or the sample clock may change @irq, at most @count */
int    scsp_until_irq(const scsp_t *chip, int count);

/* What register 408 will show of slot @number after @count samples, 1 or more. The chip stays where it
 * is. False if all of it has to be run for that. */
bool   scsp_look_ahead(scsp_t *chip, unsigned number, int count, UINT16 *monitor);

/* What may be done with the RAM at @addr as the registers are. Before the 68K writes where something
 * is read, or reads where something is written, the chip has to have been run up to the sample it is
 * at. If that is the DSP, scsp_flush() too. */
#define SCSP_PAGE_USES(chip, addr) \
   ((chip)->pages_known ? (unsigned)(chip)->page_uses[((addr) >> 12) & 0xFF] : scsp_find_pages(chip, addr))
unsigned scsp_find_pages(scsp_t *chip, UINT32 addr);
void   scsp_find_near(scsp_t *chip, UINT32 addr);
/* Whether a slot might read @addr in the next SCSP_MAX_BLOCK samples. If not, there is no hurry. That is
 * after SCSP_PAGE_USES(). */
static INLINE bool scsp_plays_soon(scsp_t *chip, UINT32 addr)
{
   const UINT32 page = (addr >> 12) & 0xFF;
   const UINT32 word = (addr >> 1) & 0x7FF;

   if (!chip->near_known[page] || chip->near_at[page] != chip->samples)
      scsp_find_near(chip, addr);
   return word >= chip->near_first[page] && word < chip->near_end[page];
}

/* Runs the chip for @count samples: stereo, 16 bits, @count frames to @out. They are all there
 * after scsp_flush(), until when @out has to stay. */
void   scsp_run(scsp_t *chip, INT16 *out, int count);
void   scsp_flush(scsp_t *chip);

void   scsp_save_state(scsp_t *chip, blockfile_t *file, const char *name);
bool   scsp_load_state(scsp_t *chip, blockfile_t *file, const char *name);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_SCSP_H */
