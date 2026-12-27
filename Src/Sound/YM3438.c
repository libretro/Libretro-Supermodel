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
 * YM3438.c
 *
 * Yamaha YM3438: see YM3438.h.
 *
 * Registers, those of channels 3 to 5 from 100 on. Of the lower two bits of what is in
 * them, a channel has one of three values, and an operator bits 2 and 3 as well.
 *
 *    22       LFO: bit 3 enables it, bits 0-2 are its rate
 *    24-26    the timers' periods: 10 bits of A, high ones first, 8 of B
 *    27       bits 6-7: other frequencies for the operators of channel 2 (2: timer A
 *             presses its keys, too), bits 4-5 reset the timers, 2-3 have them seen in
 *             the status, 0-1 run them
 *    28       keys: an operator each in bits 4-7, the channel in 0-2
 *    2A-2C    the DAC
 *    30       detune, multiple
 *    40       total level
 *    50       key scaling, attack rate
 *    60       whether the LFO modulates the amplitude, decay rate
 *    70       sustain rate
 *    80       sustain level, release rate
 *    90       the envelope of an SSG: bit 3 enables it, 2 inverts, 1 alternates, 0 holds
 *    A0, A4   frequency. The upper half is written first. A8, AC: channel 2's operators
 *    B0       feedback, algorithm
 *    B4       left, right, how much the LFO modulates amplitude and phase
 */

#include <string.h>

#include <retro_inline.h>

#include "OSD/Logger.h"
#include "YM3438.h"

#define REG_LFO        0x22
#define REG_TIMER_A    0x24
#define REG_TIMER_B    0x26
#define REG_MODE       0x27
#define REG_KEYS       0x28
#define REG_DAC        0x2A
#define REG_DAC_ENABLE 0x2B
#define REG_DAC_LOW    0x2C
#define REG_LATCH      0xB8            /* there are none here: what is written to A4 and AC */

#define STATUS_BUSY    0x80
#define PREPARE_AFTER  4096            /* samples, to notice that a channel has faded */
#define SILENT         0x380           /* attenuation */
#define ATTENUATION    0x3FF

#define KEY_WRITTEN    1               /* key_sources */
#define KEY_TIMER      4

enum { ATTACK = 0, DECAY, SUSTAIN, RELEASE };

/* The registers of the operators, in the order that they are connected in */
static const UINT8 operator_offsets[YM3438_OPERATORS] = { 0, 8, 4, 12 };

/* The logarithm of a quarter of a sine */
static const UINT16 sines[256] =
{
   0x859, 0x6C3, 0x607, 0x58B, 0x52E, 0x4E4, 0x4A6, 0x471, 0x443, 0x41A, 0x3F5, 0x3D3, 0x3B5, 0x398, 0x37E, 0x365,
   0x34E, 0x339, 0x324, 0x311, 0x2FF, 0x2ED, 0x2DC, 0x2CD, 0x2BD, 0x2AF, 0x2A0, 0x293, 0x286, 0x279, 0x26D, 0x261,
   0x256, 0x24B, 0x240, 0x236, 0x22C, 0x222, 0x218, 0x20F, 0x206, 0x1FD, 0x1F5, 0x1EC, 0x1E4, 0x1DC, 0x1D4, 0x1CD,
   0x1C5, 0x1BE, 0x1B7, 0x1B0, 0x1A9, 0x1A2, 0x19B, 0x195, 0x18F, 0x188, 0x182, 0x17C, 0x177, 0x171, 0x16B, 0x166,
   0x160, 0x15B, 0x155, 0x150, 0x14B, 0x146, 0x141, 0x13C, 0x137, 0x133, 0x12E, 0x129, 0x125, 0x121, 0x11C, 0x118,
   0x114, 0x10F, 0x10B, 0x107, 0x103, 0x0FF, 0x0FB, 0x0F8, 0x0F4, 0x0F0, 0x0EC, 0x0E9, 0x0E5, 0x0E2, 0x0DE, 0x0DB,
   0x0D7, 0x0D4, 0x0D1, 0x0CD, 0x0CA, 0x0C7, 0x0C4, 0x0C1, 0x0BE, 0x0BB, 0x0B8, 0x0B5, 0x0B2, 0x0AF, 0x0AC, 0x0A9,
   0x0A7, 0x0A4, 0x0A1, 0x09F, 0x09C, 0x099, 0x097, 0x094, 0x092, 0x08F, 0x08D, 0x08A, 0x088, 0x086, 0x083, 0x081,
   0x07F, 0x07D, 0x07A, 0x078, 0x076, 0x074, 0x072, 0x070, 0x06E, 0x06C, 0x06A, 0x068, 0x066, 0x064, 0x062, 0x060,
   0x05E, 0x05C, 0x05B, 0x059, 0x057, 0x055, 0x053, 0x052, 0x050, 0x04E, 0x04D, 0x04B, 0x04A, 0x048, 0x046, 0x045,
   0x043, 0x042, 0x040, 0x03F, 0x03E, 0x03C, 0x03B, 0x039, 0x038, 0x037, 0x035, 0x034, 0x033, 0x031, 0x030, 0x02F,
   0x02E, 0x02D, 0x02B, 0x02A, 0x029, 0x028, 0x027, 0x026, 0x025, 0x024, 0x023, 0x022, 0x021, 0x020, 0x01F, 0x01E,
   0x01D, 0x01C, 0x01B, 0x01A, 0x019, 0x018, 0x017, 0x017, 0x016, 0x015, 0x014, 0x014, 0x013, 0x012, 0x011, 0x011,
   0x010, 0x00F, 0x00F, 0x00E, 0x00D, 0x00D, 0x00C, 0x00C, 0x00B, 0x00A, 0x00A, 0x009, 0x009, 0x008, 0x008, 0x007,
   0x007, 0x007, 0x006, 0x006, 0x005, 0x005, 0x005, 0x004, 0x004, 0x004, 0x003, 0x003, 0x003, 0x002, 0x002, 0x002,
   0x002, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000
};

/* 2 to the power of a fraction, without the first bit */
static const UINT16 powers[256] =
{
   0x3FA, 0x3F5, 0x3EF, 0x3EA, 0x3E4, 0x3DF, 0x3DA, 0x3D4, 0x3CF, 0x3C9, 0x3C4, 0x3BF, 0x3B9, 0x3B4, 0x3AE, 0x3A9,
   0x3A4, 0x39F, 0x399, 0x394, 0x38F, 0x38A, 0x384, 0x37F, 0x37A, 0x375, 0x370, 0x36A, 0x365, 0x360, 0x35B, 0x356,
   0x351, 0x34C, 0x347, 0x342, 0x33D, 0x338, 0x333, 0x32E, 0x329, 0x324, 0x31F, 0x31A, 0x315, 0x310, 0x30B, 0x306,
   0x302, 0x2FD, 0x2F8, 0x2F3, 0x2EE, 0x2E9, 0x2E5, 0x2E0, 0x2DB, 0x2D6, 0x2D2, 0x2CD, 0x2C8, 0x2C4, 0x2BF, 0x2BA,
   0x2B5, 0x2B1, 0x2AC, 0x2A8, 0x2A3, 0x29E, 0x29A, 0x295, 0x291, 0x28C, 0x288, 0x283, 0x27F, 0x27A, 0x276, 0x271,
   0x26D, 0x268, 0x264, 0x25F, 0x25B, 0x257, 0x252, 0x24E, 0x249, 0x245, 0x241, 0x23C, 0x238, 0x234, 0x230, 0x22B,
   0x227, 0x223, 0x21E, 0x21A, 0x216, 0x212, 0x20E, 0x209, 0x205, 0x201, 0x1FD, 0x1F9, 0x1F5, 0x1F0, 0x1EC, 0x1E8,
   0x1E4, 0x1E0, 0x1DC, 0x1D8, 0x1D4, 0x1D0, 0x1CC, 0x1C8, 0x1C4, 0x1C0, 0x1BC, 0x1B8, 0x1B4, 0x1B0, 0x1AC, 0x1A8,
   0x1A4, 0x1A0, 0x19C, 0x199, 0x195, 0x191, 0x18D, 0x189, 0x185, 0x181, 0x17E, 0x17A, 0x176, 0x172, 0x16F, 0x16B,
   0x167, 0x163, 0x160, 0x15C, 0x158, 0x154, 0x151, 0x14D, 0x149, 0x146, 0x142, 0x13E, 0x13B, 0x137, 0x134, 0x130,
   0x12C, 0x129, 0x125, 0x122, 0x11E, 0x11B, 0x117, 0x114, 0x110, 0x10C, 0x109, 0x106, 0x102, 0x0FF, 0x0FB, 0x0F8,
   0x0F4, 0x0F1, 0x0ED, 0x0EA, 0x0E7, 0x0E3, 0x0E0, 0x0DC, 0x0D9, 0x0D6, 0x0D2, 0x0CF, 0x0CC, 0x0C8, 0x0C5, 0x0C2,
   0x0BE, 0x0BB, 0x0B8, 0x0B5, 0x0B1, 0x0AE, 0x0AB, 0x0A8, 0x0A4, 0x0A1, 0x09E, 0x09B, 0x098, 0x094, 0x091, 0x08E,
   0x08B, 0x088, 0x085, 0x082, 0x07E, 0x07B, 0x078, 0x075, 0x072, 0x06F, 0x06C, 0x069, 0x066, 0x063, 0x060, 0x05D,
   0x05A, 0x057, 0x054, 0x051, 0x04E, 0x04B, 0x048, 0x045, 0x042, 0x03F, 0x03C, 0x039, 0x036, 0x033, 0x030, 0x02D,
   0x02A, 0x028, 0x025, 0x022, 0x01F, 0x01C, 0x019, 0x016, 0x014, 0x011, 0x00E, 0x00B, 0x008, 0x006, 0x003, 0x000
};

/* How much an envelope changes by its rate, in each of eight steps */
static const UINT32 increments[64] =
{
   0x00000000, 0x00000000, 0x10101010, 0x10101010,
   0x10101010, 0x10101010, 0x11101110, 0x11101110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x10101010, 0x10111010, 0x11101110, 0x11111110,
   0x11111111, 0x21112111, 0x21212121, 0x22212221,
   0x22222222, 0x42224222, 0x42424242, 0x44424442,
   0x44444444, 0x84448444, 0x84848484, 0x88848884,
   0x88888888, 0x88888888, 0x88888888, 0x88888888
};

/******************************************************************************
 What the registers say
******************************************************************************/

/* The channel's first register */
static INLINE unsigned channel_offset(unsigned channel)
{
   return channel < 3 ? channel : 0x100 + channel - 3;
}

static INLINE unsigned frequency_at(const UINT8 *regs, unsigned low, unsigned high)
{
   return ((regs[high] & 0x3Fu) << 8) | regs[low];
}

static INT32 detune_of(unsigned detune, unsigned key)
{
   static const UINT8 steps[32][4] =
   {
      { 0,  0,  1,  2 }, { 0,  0,  1,  2 }, { 0,  0,  1,  2 }, { 0,  0,  1,  2 },
      { 0,  1,  2,  2 }, { 0,  1,  2,  3 }, { 0,  1,  2,  3 }, { 0,  1,  2,  3 },
      { 0,  1,  2,  4 }, { 0,  1,  3,  4 }, { 0,  1,  3,  4 }, { 0,  1,  3,  5 },
      { 0,  2,  4,  5 }, { 0,  2,  4,  6 }, { 0,  2,  4,  6 }, { 0,  2,  5,  7 },
      { 0,  2,  5,  8 }, { 0,  3,  6,  8 }, { 0,  3,  6,  9 }, { 0,  3,  7, 10 },
      { 0,  4,  8, 11 }, { 0,  4,  8, 12 }, { 0,  4,  9, 13 }, { 0,  5, 10, 14 },
      { 0,  5, 11, 16 }, { 0,  6, 12, 17 }, { 0,  6, 13, 19 }, { 0,  7, 14, 20 },
      { 0,  8, 16, 22 }, { 0,  8, 16, 22 }, { 0,  8, 16, 22 }, { 0,  8, 16, 22 }
   };
   const INT32 step = steps[key][detune & 3];

   return (detune & 4) ? -step : step;
}

/* What the LFO adds to a frequency. By how much it does, and where the LFO is, that is
 * a sum of two shifts. */
static INT32 vibrato(unsigned frequency, unsigned depth, INT32 lfo)
{
   static const UINT8 shifts[8][8] =
   {
      { 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77 },
      { 0x77, 0x77, 0x77, 0x77, 0x72, 0x72, 0x72, 0x72 },
      { 0x77, 0x77, 0x77, 0x72, 0x72, 0x72, 0x17, 0x17 },
      { 0x77, 0x77, 0x72, 0x72, 0x17, 0x17, 0x12, 0x12 },
      { 0x77, 0x77, 0x72, 0x17, 0x17, 0x17, 0x12, 0x07 },
      { 0x77, 0x77, 0x17, 0x12, 0x07, 0x07, 0x02, 0x01 },
      { 0x77, 0x77, 0x17, 0x12, 0x07, 0x07, 0x02, 0x01 },
      { 0x77, 0x77, 0x17, 0x12, 0x07, 0x07, 0x02, 0x01 }
   };
   const unsigned both = shifts[depth][lfo < 0 ? -lfo : lfo];
   INT32 value         = (INT32)((frequency >> (both & 15)) + (frequency >> (both >> 4)));

   if (depth > 5)
      value <<= depth - 5;
   value >>= 2;
   return lfo < 0 ? -value : value;
}

static UINT32 phase_step(const ym3438_setting_t *o, unsigned depth, INT32 lfo)
{
   UINT32 number = (o->frequency & 0x7FF) << 1;
   UINT32 step;

   if (depth)
      number     = (number + (UINT32)vibrato((o->frequency >> 4) & 0x7F, depth, lfo)) & 0xFFF;
   step          = (number << (o->frequency >> 11)) >> 2;
   step          = (step + (UINT32)o->detune) & 0x1FFFF;
   return (step * o->multiple) >> 1;
}

static UINT8 envelope_rate(unsigned rate, unsigned scaling)
{
   if (!rate)
      return 0;
   return (UINT8)(rate + scaling > 63 ? 63 : rate + scaling);
}

static void set_up(ym3438_t *chip, unsigned channel, unsigned index)
{
   const UINT8 *regs    = chip->state.regs;
   const unsigned c     = channel_offset(channel);
   const UINT8 *r       = &regs[c + operator_offsets[index]];
   ym3438_setting_t *o  = &chip->settings[channel][index];
   unsigned key, scaling;

   o->frequency         = frequency_at(regs, c + 0xA0, c + 0xA4);
   if (channel == 2 && (regs[REG_MODE] & 0xC0) && index != 3)
   {
      static const UINT8 others[3] = { 1, 2, 0 };

      o->frequency      = frequency_at(regs, 0xA8u + others[index], 0xACu + others[index]);
   }
   /* The upper bits of the frequency */
   key                  = ((o->frequency >> 10) & 15) << 1;
   key                 |= (0xFE80u >> ((o->frequency >> 7) & 15)) & 1;
   o->detune            = detune_of((r[0x30] >> 4) & 7, key);
   o->multiple          = (r[0x30] & 15) ? (r[0x30] & 15) * 2u : 1;
   o->modulated         = (regs[REG_LFO] & 8) && (regs[c + 0xB4] & 7);
   if (!o->modulated)
      o->step           = phase_step(o, regs[c + 0xB4] & 7, 0);
   o->total_level       = (r[0x40] & 0x7Fu) << 3;
   o->sustain           = r[0x80] >> 4;
   o->sustain           = (o->sustain | ((o->sustain + 1) & 0x10)) << 5;
   scaling              = key >> ((r[0x50] >> 6) ^ 3);
   o->rates[ATTACK]     = envelope_rate((r[0x50] & 31) * 2u, scaling);
   o->rates[DECAY]      = envelope_rate((r[0x60] & 31) * 2u, scaling);
   o->rates[SUSTAIN]    = envelope_rate((r[0x70] & 31) * 2u, scaling);
   o->rates[RELEASE]    = envelope_rate((r[0x80] & 15) * 4u + 2, scaling);
}

/******************************************************************************
 Operators
******************************************************************************/

static void start_attack(ym3438_operator_t *op, const ym3438_setting_t *o)
{
   op->envelope       = ATTACK;
   if (o->rates[ATTACK] >= 62)
      op->attenuation = 0;
}

static void key_changed(ym3438_operator_t *op, const ym3438_setting_t *o, unsigned ssg)
{
   op->key ^= 1;
   if (op->key)
   {
      if (op->envelope == ATTACK)
         return;
      op->inverted       = (ssg & 0x0C) == 0x0C;
      op->phase          = 0;
      start_attack(op, o);
   }
   else if (op->envelope != RELEASE)
   {
      op->envelope       = RELEASE;
      if (op->inverted)
         op->attenuation = (UINT16)((0x200 - op->attenuation) & ATTENUATION);
      op->inverted       = 0;
   }
}

/* The envelope of an SSG goes on or stops at the middle */
static void clock_ssg(ym3438_operator_t *op, const ym3438_setting_t *o, unsigned ssg)
{
   if (!(op->attenuation & 0x200))
      return;
   if (ssg & 1)
   {
      op->inverted       = (UINT8)(((ssg >> 2) ^ (ssg >> 1)) & 1);
      if (op->envelope != ATTACK)
         op->attenuation = op->inverted ? 0x200 : ATTENUATION;
   }
   else
   {
      op->inverted      ^= (ssg >> 1) & 1;
      if (op->envelope == DECAY || op->envelope == SUSTAIN)
         start_attack(op, o);
      if (!(ssg & 2))
         op->phase       = 0;
   }
   if (op->envelope == RELEASE)
      op->attenuation    = ATTENUATION;
}

static void clock_envelope(ym3438_operator_t *op, const ym3438_setting_t *o, UINT32 clock, bool ssg)
{
   unsigned rate, shift;
   UINT32 increment;

   if (op->envelope == ATTACK && !op->attenuation)
      op->envelope = DECAY;
   if (op->envelope == DECAY && op->attenuation >= o->sustain)
      op->envelope = SUSTAIN;

   rate            = o->rates[op->envelope];
   shift           = rate >> 2;
   clock         <<= shift;
   if (clock & 0x7FF)
      return;
   increment       = (increments[rate] >> (((clock >> (shift <= 11 ? 11 : shift)) & 7) * 4)) & 15;

   if (op->envelope == ATTACK)
   {
      if (rate < 62)
         op->attenuation = (UINT16)(op->attenuation + ((~(INT32)op->attenuation * (INT32)increment) >> 4));
      return;
   }
   if (!ssg)
      op->attenuation    = (UINT16)(op->attenuation + increment);
   else if (op->attenuation < 0x200)
      op->attenuation    = (UINT16)(op->attenuation + 4 * increment);
   if (op->attenuation > ATTENUATION)
      op->attenuation    = ATTENUATION;
}

/* 14 bits. @input is what modulates the phase. */
static INLINE INT32 output_of(const ym3438_operator_t *op, const ym3438_setting_t *o, INT32 input, UINT32 tremolo)
{
   const UINT32 phase = (op->phase >> 10) + (UINT32)input;
   UINT32 level       = op->attenuation;
   INT32 value;

   if (level > SILENT)
      return 0;
   if (op->inverted)
      level           = (0x200 - level) & ATTENUATION;
   level             += tremolo + o->total_level;
   if (level > ATTENUATION)
      level           = ATTENUATION;
   level              = (level << 2) + sines[((phase & 0x100) ? ~phase : phase) & 0xFF];
   value              = (INT32)(((powers[level & 0xFF] | 0x400u) << 2) >> (level >> 8));
   return (phase & 0x200) ? -value : value;
}

/******************************************************************************
 Channels
******************************************************************************/

/* 9 bits */
static INT32 output_of_channel(ym3438_t *chip, unsigned channel)
{
   /* What goes into operators 1, 2 and 3, by the algorithm, and which of the first three are
    * heard. The inputs: 0 nothing, 1 to 3 an operator, 5 the first two, 6 the first and the
    * third, 7 the second and the third. */
   static const UINT8 algorithms[8][4] =
   {
      { 1, 2, 3, 0 }, { 0, 5, 3, 0 }, { 0, 2, 6, 0 }, { 1, 0, 7, 0 },
      { 1, 0, 3, 2 }, { 1, 1, 1, 6 }, { 1, 0, 0, 6 }, { 0, 0, 0, 7 }
   };
   const UINT8 *r              = &chip->state.regs[channel_offset(channel)];
   const ym3438_operator_t *op = chip->state.operators[channel];
   const ym3438_setting_t *o   = chip->settings[channel];
   INT16 *feedback             = chip->state.feedback[channel];
   const UINT8 *algorithm      = algorithms[r[0xB0] & 7];
   const unsigned amount       = (r[0xB0] >> 3) & 7;
   const UINT32 lfo            = ((UINT32)chip->state.lfo_level << 1) >> ((1 << (((r[0xB4] >> 4) & 3) ^ 3)) - 1);
   INT32 inputs[8];
   INT32 value;
   unsigned i;

#define TREMOLO(i) ((r[0x60 + operator_offsets[i]] & 0x80) ? lfo : 0)
   inputs[0]   = 0;
   inputs[1]   = output_of(&op[0], &o[0], amount ? (feedback[0] + feedback[1]) >> (10 - amount) : 0, TREMOLO(0));
   feedback[2] = (INT16)inputs[1];
   if (!(r[0xB4] & 0xC0))
      return 0;
   inputs[2]   = output_of(&op[1], &o[1], inputs[algorithm[0]] >> 1, TREMOLO(1));
   inputs[5]   = inputs[1] + inputs[2];
   inputs[3]   = output_of(&op[2], &o[2], inputs[algorithm[1]] >> 1, TREMOLO(2));
   inputs[6]   = inputs[1] + inputs[3];
   inputs[7]   = inputs[2] + inputs[3];
   value       = output_of(&op[3], &o[3], inputs[algorithm[2]] >> 1, TREMOLO(3)) >> 5;
#undef TREMOLO
   for (i = 0; i < 3; i++)
   {
      if (algorithm[3] & (1 << i))
      {
         value += inputs[i + 1] >> 5;
         value  = value > 256 ? 256 : (value < -257 ? -257 : value);
      }
   }
   return value;
}

/* Keys are only seen here, and whether a channel can be heard */
static void prepare(ym3438_t *chip)
{
   ym3438_state_t *s = &chip->state;
   unsigned channel, i;

   s->active         = 0;
   for (channel = 0; channel < YM3438_CHANNELS; channel++)
   {
      for (i = 0; i < YM3438_OPERATORS; i++)
      {
         ym3438_operator_t *op = &s->operators[channel][i];

         set_up(chip, channel, i);
         if ((op->key_sources != 0) != op->key)
            key_changed(op, &chip->settings[channel][i], s->regs[channel_offset(channel) + operator_offsets[i] + 0x90]);
         op->key_sources      &= ~KEY_TIMER;
         if (op->envelope != RELEASE || op->attenuation < SILENT)
            s->active         |= 1 << channel;
      }
   }
   s->modified       = 0;
   s->since_prepared = 0;
}

/* Returns what modulates the phase, -7 to 7 */
static INT32 clock_lfo(ym3438_state_t *s)
{
   static const UINT8 periods[8] = { 109, 78, 72, 68, 63, 45, 9, 6 };
   unsigned within;
   INT32 value;

   if (!(s->regs[REG_LFO] & 8))
   {
      s->lfo_clock  = 0;
      s->lfo_level  = 0x3F;
      return 0;
   }
   within           = s->lfo_clock++ & 0xFF;
   if (within >= periods[s->regs[REG_LFO] & 7])
      s->lfo_clock += 0x101 - within;
   s->lfo_level     = (UINT8)((s->lfo_clock >> 8) & 0x3F);
   if (!(s->lfo_clock & 0x4000))
      s->lfo_level ^= 0x3F;
   value            = (INT32)((s->lfo_clock >> 10) & 7);
   if (s->lfo_clock & 0x2000)
      value        ^= 7;
   return (s->lfo_clock & 0x4000) ? -value : value;
}

static void clock_operators(ym3438_t *chip, INT32 lfo)
{
   ym3438_state_t *s = &chip->state;
   unsigned channel, i;

   for (channel = 0; channel < YM3438_CHANNELS; channel++)
   {
      const UINT8 *r = &s->regs[channel_offset(channel)];

      s->feedback[channel][0] = s->feedback[channel][1];
      s->feedback[channel][1] = s->feedback[channel][2];
      for (i = 0; i < YM3438_OPERATORS; i++)
      {
         ym3438_operator_t *op     = &s->operators[channel][i];
         const ym3438_setting_t *o = &chip->settings[channel][i];
         const unsigned ssg        = r[operator_offsets[i] + 0x90];

         if (ssg & 8)
            clock_ssg(op, o, ssg);
         else
            op->inverted  = 0;
         if (!(s->envelope_clock & 3))
            clock_envelope(op, o, s->envelope_clock >> 2, (ssg & 8) != 0);
         op->phase       += o->modulated ? phase_step(o, r[0xB4] & 7, lfo) : o->step;
      }
   }
}

void ym3438_generate(ym3438_t *chip, INT32 *left, INT32 *right, unsigned count)
{
   ym3438_state_t *s = &chip->state;
   unsigned n, channel;

   for (n = 0; n < count; n++)
   {
      INT32 l = 0, r = 0;
      unsigned channels;

      s->clocks++;
      if (s->modified || s->since_prepared++ >= PREPARE_AFTER)
         prepare(chip);
      /* Three samples to a clock of the envelopes */
      if ((++s->envelope_clock & 3) == 3)
         s->envelope_clock++;
      clock_operators(chip, clock_lfo(s));

      channels = s->active;
      if (s->dac_enabled)
      {
         const INT32 dac = (s->dac & 0x1FF) - ((s->dac & 0x100) << 1);

         channels &= 0x1F;
         if (s->regs[0x1B6] & 0x80)
            l      = dac;
         if (s->regs[0x1B6] & 0x40)
            r      = dac;
      }
      for (channel = 0; channel < YM3438_CHANNELS; channel++)
      {
         if (channels & (1 << channel))
         {
            const INT32 value    = output_of_channel(chip, channel);
            const unsigned sides = s->regs[channel_offset(channel) + 0xB4];

            if (sides & 0x80)
               l  += value;
            if (sides & 0x40)
               r  += value;
         }
      }
      left[n]  = l * 128 / YM3438_CHANNELS;
      right[n] = r * 128 / YM3438_CHANNELS;
   }
}

/******************************************************************************
 Timers and registers
******************************************************************************/

static void set_timer(ym3438_t *chip, unsigned timer, bool running, UINT32 less, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   if (running && !s->timer_running[timer])
   {
      const UINT32 period = timer ? 16u * (256 - s->regs[REG_TIMER_B])
            : 1024u - ((s->regs[REG_TIMER_A] << 2) | (s->regs[REG_TIMER_A + 1] & 3));

      s->timer_end[timer] = now + (UINT64)((period - less) * YM3438_CLOCKS) * chip->clock_ticks;
   }
   else if (!running)
      s->timer_end[timer] = YM3438_NEVER;
   s->timer_running[timer] = running;
}

static void write_mode(ym3438_t *chip, UINT8 data, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   s->modified       = 1;
   s->regs[REG_MODE] = data;
   s->status        &= ~((data >> 4) & 3);
   /* What timer B counts goes on all the time */
   set_timer(chip, 1, (data & 2) != 0, s->clocks & 15, now);
   set_timer(chip, 0, (data & 1) != 0, 0, now);
}

UINT64 ym3438_next_timer(const ym3438_t *chip)
{
   const UINT64 *end = chip->state.timer_end;

   return end[0] < end[1] ? end[0] : end[1];
}

void ym3438_run_timers(ym3438_t *chip, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   for (;;)
   {
      const unsigned timer = s->timer_end[0] <= s->timer_end[1] ? 0 : 1;
      const UINT64 end     = s->timer_end[timer];
      const UINT8 mode     = s->regs[REG_MODE];
      unsigned i;

      if (end == YM3438_NEVER || end > now)
         return;
      if (mode & (4 << timer))
         s->status        |= 1 << timer;
      if (!timer && (mode & 0xC0) == 0x80)
      {
         for (i = 0; i < YM3438_OPERATORS; i++)
            s->operators[2][i].key_sources |= KEY_TIMER;
         s->modified       = 1;
      }
      s->timer_running[timer] = 0;
      set_timer(chip, timer, true, 0, end);
   }
}

static void write_keys(ym3438_state_t *s, UINT8 data)
{
   unsigned channel = data & 3;
   unsigned i;

   if (channel == 3)
      return;
   if (data & 4)
      channel      += 3;
   for (i = 0; i < YM3438_OPERATORS; i++)
   {
      UINT8 *sources = &s->operators[channel][i].key_sources;

      *sources       = (UINT8)((*sources & ~KEY_WRITTEN) | ((data >> (4 + i)) & 1));
   }
}

static void write_register(ym3438_t *chip, unsigned reg, UINT8 data, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   if (reg == REG_MODE)
   {
      write_mode(chip, data, now);
      return;
   }
   s->modified       = 1;
   if ((reg & 0xF0) == 0xA0)
   {
      const unsigned latch = REG_LATCH | ((reg >> 3) & 1);

      if ((reg & 3) == 3)
         return;
      if (reg & 4)
         s->regs[latch]    = data & 0x3F;
      else
      {
         s->regs[reg]      = data;
         s->regs[reg | 4]  = s->regs[latch];
      }
      return;
   }
   if ((reg & 0xF8) == REG_LATCH)
      return;
   s->regs[reg]      = data;
   if (reg == REG_KEYS)
      write_keys(s, data);
}

UINT8 ym3438_read(const ym3438_t *chip, unsigned port, UINT64 now)
{
   if (port & 3)
      return 0;
   return (UINT8)(chip->state.status | (now < chip->state.busy_end ? STATUS_BUSY : 0));
}

void ym3438_write(ym3438_t *chip, unsigned port, UINT8 data, UINT64 now)
{
   ym3438_state_t *s = &chip->state;

   if (!(port & 1))
   {
      s->address     = (UINT16)(((port & 2) << 7) | data);
      return;
   }
   if (((port & 2) != 0) != (s->address >> 8))
      return;
   switch (s->address)
   {
      case REG_DAC:
         s->dac         = (UINT16)((s->dac & 1) | ((data ^ 0x80) << 1));
         break;
      case REG_DAC_ENABLE:
         s->dac_enabled = data >> 7;
         break;
      case REG_DAC_LOW:
         s->dac         = (UINT16)((s->dac & ~1) | ((data >> 3) & 1));
         break;
      default:
         write_register(chip, s->address, data, now);
         break;
   }
   s->busy_end       = now + (UINT64)(32 * 6) * chip->clock_ticks;
}

/******************************************************************************
 The chip
******************************************************************************/

void ym3438_reset(ym3438_t *chip)
{
   ym3438_state_t *s = &chip->state;
   unsigned channel, i;

   memset(s, 0, sizeof(*s));
   s->timer_end[0]   = YM3438_NEVER;
   s->timer_end[1]   = YM3438_NEVER;
   s->modified       = 1;
   for (channel = 0; channel < YM3438_CHANNELS; channel++)
   {
      s->regs[channel_offset(channel) + 0xB4]   = 0xC0;
      for (i = 0; i < YM3438_OPERATORS; i++)
      {
         s->operators[channel][i].attenuation   = ATTENUATION;
         s->operators[channel][i].envelope      = RELEASE;
      }
   }
}

void ym3438_init(ym3438_t *chip, UINT32 clock_ticks)
{
   memset(chip, 0, sizeof(*chip));
   chip->clock_ticks = clock_ticks;
   ym3438_reset(chip);
}

void ym3438_save_state(const ym3438_t *chip, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, &chip->state, sizeof(chip->state));
}

void ym3438_load_state(ym3438_t *chip, blockfile_t *file, const char *name)
{
   unsigned channel, i;

   if (!blockfile_find_block(file, name) || !blockfile_read(file, &chip->state, sizeof(chip->state)))
   {
      ErrorLog("Unable to load YM3438 state. Save state file is corrupt.");
      return;
   }
   for (channel = 0; channel < YM3438_CHANNELS; channel++)
   {
      for (i = 0; i < YM3438_OPERATORS; i++)
      {
         chip->state.operators[channel][i].envelope &= 3;
         chip->state.operators[channel][i].key      &= 1;
         set_up(chip, channel, i);
      }
   }
   chip->state.address &= 0x1FF;
}
