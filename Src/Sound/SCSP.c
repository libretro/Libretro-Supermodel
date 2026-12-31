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
 * SCSP.c
 *
 * The Sega Custom Sound Processor, YMF292.
 *
 * How the chip behaves is from what Mednafen's author has found out with a Saturn, which has
 * the same one, and is checked against that SCSP bit by bit. All of it is in integers, as in
 * the chip:
 *
 * - Every 512 clocks it makes a sample. The timers count, the DSP runs its 128 steps on what
 *   the slots sent it a sample ago, and then come the slots, from 0 to 31.
 * - An envelope is an attenuation of 10 bits, 6 of them for each halving. An attack takes a
 *   part of what is left each time, so that it is an exponential one; the others add steps
 *   of the same size.
 * - A slot's output is written to the sound stack four slots later. Slots that modulate the
 *   pitch of others do it by way of that.
 * - The DSP's reads and writes of RAM take their time: a step starts one, the next does it,
 *   and what was read is there for the one after that.
 *
 * It is run in blocks of samples during which nobody writes to a register. Slots do not have
 * to do with each other in a block unless one modulates another or uses the noise, which they
 * share. So each does the block by itself, and within that the samples for which neither its
 * envelope, its LFO nor its loop do anything are a plain loop.
 */

#include <string.h>

#include <features/features_cpu.h>
#include <retro_inline.h>

#include "SCSP.h"
#include "OSD/Logger.h"

#define RAM_MASK        (SCSP_RAM_SIZE / 2 - 1)    /* in words */
#define SILENT          0x3FF
#define NO_ACCESS       0x3C0       /* attenuated by this much a slot stops reading */

#define SIGN(bits, value)  ((INT32)((UINT32)(value) << (32 - (bits))) >> (32 - (bits)))
#define MIN(a, b)       ((a) < (b) ? (a) : (b))
#define MAX(a, b)       ((a) > (b) ? (a) : (b))

/* Interrupts */
#define IRQ_MIDI_IN     0x008
#define IRQ_DMA         0x010
#define IRQ_CPU         0x020
#define IRQ_TIMER       0x040       /* and the next two bits */
#define IRQ_MIDI_OUT    0x200
#define IRQ_SAMPLE      0x400

/* Of dsp.plan */
#define PLAN_UNKNOWN    0
#define PLAN_NONE       1           /* there is none for this program */
#define PLAN_READY      2
/* So many samples make a plan worth it. It takes values of the last one to be the program's. */
#define STEADY          256

/* DMA */
#define DMA_EXECUTE     0x1000
#define DMA_TO_RAM      0x2000
#define DMA_ZERO        0x4000

/*
 * Interrupts
 */

/* The level is that of the pending source with the highest one */
static void update_irq(scsp_t *chip)
{
   unsigned pending = chip->sound_pending & chip->sound_enable;
   unsigned level   = 0;
   int bit;

   /* the ones past bit 7 have its level */
   if (pending & ~0xFFu)
      pending = (pending & 0xFF) | 0x80;
   for (bit = 2; bit >= 0; bit--)
   {
      if (!(pending & chip->levels[bit]))
         continue;
      pending &= chip->levels[bit];
      level   |= 1u << bit;
   }
   chip->irq = (int)level;
}

static void raise(scsp_t *chip, UINT16 which)
{
   chip->sound_pending |= which;
   chip->main_pending  |= which;
}

int scsp_until_irq(const scsp_t *chip, int count)
{
   const unsigned waiting = chip->sound_enable & ~chip->sound_pending;
   int i;

   if (waiting & IRQ_SAMPLE)
      return 1;
   for (i = 0; i < 3; i++)
   {
      const unsigned control = chip->timers[i].control;
      UINT32 ticks, samples;

      if (!(waiting & (IRQ_TIMER << i)))
         continue;
      /* To the next tick, which may be now, and the ticks after that */
      ticks   = chip->timers[i].reload >= 0 ? 1 + (UINT32)(0xFF - chip->timers[i].reload)
         : (UINT32)(((0xFF - chip->timers[i].count - 1) & 0xFF) + 1);
      if (chip->timers[i].reload == 0xFF)
         ticks = 1;
      samples = ((0u - chip->samples) & ((1u << control) - 1)) + ((ticks - 1) << control) + 1;
      if (samples < (UINT32)count)
         count = (int)samples;
   }
   return count;
}

/*
 * Registers
 */

/* A level of 3 bits, of which each step is 6 dB, and the panning, of 3 dB for each */
static void set_volume(INT16 *volume, unsigned level, unsigned pan)
{
   const unsigned base = level ? 0x80u << level : 0;
   unsigned panned     = base >> ((pan & 15) >> 1);

   if (pan & 1)
      panned -= panned >> 2;
   if ((pan & 15) == 15)
      panned = 0;
   volume[(pan >> 4) & 1]       = (INT16)panned;
   volume[((pan >> 4) & 1) ^ 1] = (INT16)base;
}

/* Which entry of the stack a slot's output of sample @sample is in */
#define STACK_PLACE(sample, slot)  ((((sample) & 1) << 5) | (slot))

/* The slot stops or starts to write to the stack: what is there of it stays there. The last
 * four outputs of a sample are only written during the next one. */
static void change_inhibit(scsp_t *chip, int slot, UINT8 inhibit)
{
   const unsigned count = slot >= 28 ? 3 : 4;
   unsigned i;

   for (i = 0; i < count; i++)
   {
      const UINT32 sample = chip->samples - 4 + i;
      INT16 *written      = &chip->history[sample & 3][slot];
      INT16 *kept         = &chip->stack[STACK_PLACE(sample, slot)];

      if (inhibit)
         *kept = *written;
      else
         *written = *kept;
   }
   chip->slots[slot].stack_inhibit = inhibit;
}

/* What it depends on: KRS and the octave */
static void set_key_scale(scsp_slot_t *slot)
{
   const int krs = (slot->regs[5] >> 10) & 15;
   int scale     = krs + slot->octave - 8;

   slot->key_scale = (UINT8)(krs == 15 ? 0 : MAX(0, MIN(15, scale)));
}

/* A wave as short as a power of two goes round in itself when it is modulated */
static void set_wave_mask(scsp_slot_t *slot)
{
   unsigned length = slot->loop_end & 0x780;

   slot->wave_mask = 0xFFFFFFFF;
   if ((slot->regs[8] & 0x8000) && length)
      slot->wave_mask = (length & (0u - length)) - 1;
}

#define LFO_PERIOD(slot)   ((((8 - ((slot)->lfo_rate & 3)) << 7) >> ((slot)->lfo_rate >> 2)) - 4)

static void skip_lfo(scsp_slot_t *slot, unsigned count)
{
   const unsigned period = LFO_PERIOD(slot);

   if (count < slot->lfo_count)
      slot->lfo_count = (UINT16)(slot->lfo_count - count);
   else
   {
      count          -= slot->lfo_count;
      slot->lfo       = (UINT8)(slot->lfo + 1 + count / period);
      slot->lfo_count = (UINT16)(period - count % period);
   }
   if (slot->lfo_reset)
      slot->lfo = 0;
}

/* The DSP is not as the plan takes it to be */
static void forget_plan(scsp_t *chip)
{
   chip->dsp.plan   = PLAN_UNKNOWN;
   chip->dsp.steady = 0;
}

static void wake_slot(scsp_t *chip, int number)
{
   if (!(chip->asleep >> number & 1))
      return;
   chip->asleep &= ~((UINT32)1 << number);
   skip_lfo(&chip->slots[number], chip->samples - chip->asleep_since[number]);
}

static void wake_slots(scsp_t *chip)
{
   int i;
   for (i = 0; i < SCSP_SLOTS && chip->asleep; i++)
      wake_slot(chip, i);
}

static void write_slot(scsp_t *chip, int number, unsigned reg, UINT16 data, UINT16 mask)
{
   static const UINT16 inverts[4] = { 0x0000, 0x7FFF, 0x8000, 0xFFFF };
   scsp_slot_t *slot = &chip->slots[number];
   UINT16 value      = (UINT16)((slot->regs[reg] & ~mask) | (data & mask));

   wake_slot(chip, number);
   switch (reg)
   {
      case 0:
         if (value & 0x1000)
            chip->key_execute = 1;
         value           &= 0x0FFF;
         slot->key        = (value >> 11) & 1;
         slot->invert     = inverts[(value >> 9) & 3];
         slot->source     = (value >> 7) & 3;
         slot->loop_mode  = (value >> 5) & 3;
         slot->is_8bit    = (value >> 4) & 1;
         slot->start      = (slot->start & 0xFFFF) | (UINT32)(value & 15) << 16;
         break;
      case 1:
         slot->start      = (slot->start & 0xF0000) | value;
         break;
      case 2:
         slot->loop_start = value;
         break;
      case 3:
         slot->loop_end   = value;
         set_wave_mask(slot);
         break;
      case 4:
         slot->rates[SCSP_ATTACK] = value & 31;
         slot->attack_hold        = (value >> 5) & 1;
         slot->rates[SCSP_DECAY1] = (value >> 6) & 31;
         slot->rates[SCSP_DECAY2] = (value >> 11) & 31;
         break;
      case 5:
         slot->rates[SCSP_RELEASE] = value & 31;
         slot->decay_level         = (value >> 5) & 31;
         slot->loop_link           = (value >> 14) & 1;
         slot->bypass              = (value >> 15) & 1;
         break;
      case 6:
         value            &= 0x0FFF;
         slot->total_level = (value & 0xFF) << 2;
         slot->direct      = (value >> 8) & 1;
         if (((value >> 9) & 1) != slot->stack_inhibit)
            change_inhibit(chip, number, (value >> 9) & 1);
         break;
      case 7:
         slot->mod_y      = value & 63;
         slot->mod_x      = (value >> 6) & 63;
         slot->mod_level  = (value >> 12) & 15;
         break;
      case 8:
         slot->frequency  = value & 0x7FF;
         slot->octave     = ((value >> 11) & 15) ^ 8;
         break;
      case 9:
         slot->alfo_level = value & 7;
         slot->alfo_wave  = (value >> 3) & 3;
         slot->plfo_level = (value >> 5) & 7;
         slot->plfo_wave  = (value >> 8) & 3;
         slot->lfo_rate   = (value >> 10) & 31;
         slot->lfo_reset  = (value >> 15) & 1;
         break;
      case 10:
         value            &= 0x00FF;
         slot->input_level = value & 7;
         slot->input       = (value >> 3) & 15;
         break;
      case 11:
         set_volume(slot->volume, (value >> 13) & 7, (value >> 8) & 31);
         set_volume(slot->effect_volume, (value >> 5) & 7, value & 31);
         break;
      default:
         value = 0;
         break;
   }
   slot->regs[reg] = value;
   if (reg == 5 || reg == 8)
      set_key_scale(slot);
   if (reg == 8)
      set_wave_mask(slot);
}

static void run_dma(scsp_t *chip, UINT16 control)
{
   UINT32 ram      = chip->dma_ram;
   UINT32 reg      = chip->dma_reg;
   unsigned length = chip->dma_length;

   for (; length; length--)
   {
      if (control & DMA_TO_RAM)
      {
         const UINT16 data = scsp_read(chip, reg << 1, 0xFFFF);
         chip->ram[ram & RAM_MASK] = control & DMA_ZERO ? 0 : data;
      }
      else
         scsp_write(chip, reg << 1, control & DMA_ZERO ? 0 : chip->ram[ram & RAM_MASK], 0xFFFF);
      reg = (reg + 1) & 0x7FF;
      ram++;
   }
   raise(chip, IRQ_DMA);
}

#define MERGE(old, bits)   (UINT16)(((old) & ~mask) | (data & mask & (bits)))

static void write_common(scsp_t *chip, unsigned reg, UINT16 data, UINT16 mask)
{
   UINT16 value;

   switch (reg)
   {
      case 0x00:     /* MVOL, DAC18B, MEM4MB */
      {
         unsigned volume;

         value       = MERGE(chip->mvol | chip->dac18 << 8 | chip->mem4 << 9, 0xFFFF);
         chip->mvol  = value & 15;
         chip->dac18 = (value >> 8) & 1;
         chip->mem4  = (value >> 9) & 1;
         volume      = 2u << (chip->mvol >> 1);
         if (!(chip->mvol & 1))
            volume  -= volume >> 2;
         chip->volume = (UINT16)(chip->mvol ? volume : 0);
         break;
      }
      case 0x01:     /* RBP, RBL */
         value             = MERGE(chip->ring_base | chip->ring_length << 7, 0xFFFF);
         chip->ring_base   = value & 0x7F;
         chip->ring_length = (value >> 7) & 3;
         break;
      case 0x04:     /* MSLC */
         chip->monitor_slot = (UINT8)(MERGE(chip->monitor_slot << 11, 0xFFFF) >> 11);
         break;
      case 0x09:     /* DMEA */
         value         = MERGE(chip->dma_ram << 1, 0xFFFF);
         chip->dma_ram = (chip->dma_ram & 0x78000) | value >> 1;
         break;
      case 0x0A:     /* DMEA, DRGA */
         value         = MERGE(((chip->dma_ram >> 3) & 0xF000) | chip->dma_reg << 1, 0xFFFF);
         chip->dma_ram = (chip->dma_ram & 0x7FFF) | (UINT32)(value & 0xF000) << 3;
         chip->dma_reg = (value >> 1) & 0x7FF;
         break;
      case 0x0B:     /* DTLG and what to do */
         value             = MERGE(chip->dma_length << 1 | chip->dma_control << 8, 0xFFFF);
         chip->dma_length  = (value >> 1) & 0x7FF;
         chip->dma_control = (UINT8)((value & (DMA_TO_RAM | DMA_ZERO)) >> 8);
         if (value & DMA_EXECUTE)
            run_dma(chip, value);
         break;
      case 0x0C:     /* timers */
      case 0x0D:
      case 0x0E:
         reg -= 0x0C;
         if (mask & 0xFF00)
            chip->timers[reg].control = (data >> 8) & 7;
         if (mask & 0x00FF)
            chip->timers[reg].reload  = data & 0xFF;
         break;
      case 0x0F:     /* SCIEB */
         chip->sound_enable   = MERGE(chip->sound_enable, 0x7FF);
         break;
      case 0x10:     /* SCIPD: only this bit can be written */
         chip->sound_pending |= data & mask & IRQ_CPU;
         break;
      case 0x11:     /* SCIRE */
         chip->sound_pending &= ~(data & mask);
         break;
      case 0x12:     /* SCILV */
      case 0x13:
      case 0x14:
         chip->levels[reg - 0x12] = (UINT8)MERGE(chip->levels[reg - 0x12], 0xFF);
         break;
      case 0x15:     /* MCIEB */
         chip->main_enable    = MERGE(chip->main_enable, 0x7FF);
         break;
      case 0x16:     /* MCIPD */
         chip->main_pending  |= data & mask & IRQ_CPU;
         break;
      case 0x17:     /* MCIRE */
         chip->main_pending  &= ~(data & mask);
         break;
      default:
         break;
   }
   update_irq(chip);
}

static UINT16 read_common(scsp_t *chip, unsigned reg, UINT16 mask)
{
   UINT16 value = 0;

   switch (reg)
   {
      case 0x02:     /* MIBUF. There is no output, so that is always empty. */
         value = (UINT16)(chip->midi[chip->midi_read] | 0x0800 | (chip->midi_overflow ? 0x0400 : 0)
               | (chip->midi_count == 4 ? 0x0200 : 0) | (chip->midi_count ? 0 : 0x0100));
         if ((mask & 0xFF) && chip->midi_count)
         {
            chip->midi_read     = (chip->midi_read + 1) & 3;
            chip->midi_overflow = 0;
            if (!--chip->midi_count)
            {
               chip->sound_pending &= ~IRQ_MIDI_IN;
               chip->main_pending  &= ~IRQ_MIDI_IN;
               update_irq(chip);
            }
         }
         break;
      case 0x04:
         value = chip->monitor;
         break;
      case 0x0B:
         value = (UINT16)(chip->dma_control << 8);
         break;
      case 0x0F:
         value = chip->sound_enable;
         break;
      case 0x10:
         value = chip->sound_pending;
         break;
      case 0x16:
         value = chip->main_pending;
         break;
      default:       /* the others can not be read */
         break;
   }
   return value;
}

bool scsp_midi_in(scsp_t *chip, UINT8 data)
{
   if (chip->midi_count == 4)
      return false;
   chip->midi[(chip->midi_read + chip->midi_count++) & 3] = data;
   raise(chip, IRQ_MIDI_IN);
   update_irq(chip);
   return true;
}

/* An entry of the stack is of one of the last three samples */
static INT16 *stack_entry(scsp_t *chip, unsigned place)
{
   const int slot = place & 31;

   if (chip->slots[slot].stack_inhibit)
      return &chip->stack[place];
   /* The last four outputs are not there yet */
   {
      UINT32 sample = chip->samples - 1;
      if (slot >= 28)
         sample--;
      if ((sample ^ (place >> 5)) & 1)
         sample--;
      return &chip->history[sample & 3][slot];
   }
}

/* A number of 24 or 20 bits in two words, the high one first and with the rest of it */
static UINT16 read_long(INT32 value, UINT32 addr, unsigned low_bits, unsigned high_mask)
{
   return (UINT16)(addr & 2 ? value >> low_bits : value & (INT32)high_mask);
}

static INT32 write_long(INT32 value, UINT32 addr, unsigned low_bits, unsigned high_mask, UINT16 data, UINT16 mask)
{
   if (addr & 2)
      return (INT32)(((UINT32)value & ~((UINT32)mask << low_bits)) | (UINT32)(data & mask) << low_bits);
   mask &= high_mask;
   return (INT32)(((UINT32)value & ~(UINT32)mask) | (data & mask));
}

UINT16 scsp_read(scsp_t *chip, UINT32 addr, UINT16 mask)
{
   addr &= 0xFFE;
   if (addr < 0x400)
      return chip->slots[addr >> 5].regs[(addr >> 1) & 15];
   if (addr < 0x430)
      return read_common(chip, (addr >> 1) & 31, mask);
   if (addr < 0x600)
      return 0;
   if (addr < 0x680)
      return (UINT16)*stack_entry(chip, (addr >> 1) & 63);
   if (addr < 0x700)
      return 0;
   scsp_flush(chip);
   if (addr < 0x780)
      return (UINT16)(chip->dsp.coef[(addr >> 1) & 63] << 3);
   if (addr < 0x7C0)
      return chip->dsp.madrs[(addr >> 1) & 31];
   if (addr < 0x800)
      return 0;
   if (addr < 0xC00)
      return chip->dsp.program[(addr >> 1) & 511];
   if (addr < 0xE00)
      return read_long(chip->dsp.temp[(addr >> 2) & 127], addr, 8, 0xFF);
   if (addr < 0xE80)
      return read_long(chip->dsp.mems[(addr >> 2) & 31], addr, 8, 0xFF);
   if (addr < 0xEC0)
      return read_long(chip->dsp.mixs[(addr >> 2) & 15], addr, 4, 0x0F);
   if (addr < 0xEE0)
      return (UINT16)chip->dsp.efreg[(addr >> 1) & 15];
   if (addr < 0xEE4)
      return (UINT16)chip->dsp.exts[(addr >> 1) & 1];
   return 0;
}

void scsp_write(scsp_t *chip, UINT32 addr, UINT16 data, UINT16 mask)
{
   UINT16 *word;
   INT32 *number;

   addr &= 0xFFE;
   if (addr < 0x404 || (addr >= 0x800 && addr < 0xC00))
      chip->pages_known = 0;
   if (addr < 0x400)
   {
      /* How loud the effects are */
      if ((addr & 0x1E) == 0x16 && addr < 18 * 0x20 && ((chip->slots[addr >> 5].regs[11] ^ data) & mask & 0xFF))
         scsp_flush(chip);
      write_slot(chip, (int)(addr >> 5), (addr >> 1) & 15, data, mask);
      return;
   }
   if (addr < 0x430)
   {
      /* The volume, the ring buffer and DMA */
      if (addr < 0x404 || (addr >= 0x412 && addr < 0x418))
         scsp_flush(chip);
      if (addr >= 0x402 && addr < 0x404)
         forget_plan(chip);
      write_common(chip, (addr >> 1) & 31, data, mask);
      return;
   }
   if (addr < 0x600)
      return;
   if (addr < 0x680)
   {
      INT16 *entry = stack_entry(chip, (addr >> 1) & 63);
      wake_slot(chip, (addr >> 1) & 31);
      *entry       = (INT16)MERGE((UINT16)*entry, 0xFFFF);
      return;
   }
   if (addr < 0x700)
      return;
   scsp_flush(chip);
   if ((addr >= 0x780 && addr < 0x7C0) || (addr >= 0x800 && addr < 0xE80))
      forget_plan(chip);
   if (addr < 0x780)
   {
      word  = &chip->dsp.coef[(addr >> 1) & 63];
      *word = MERGE(*word << 3, 0xFFFF) >> 3;
      chip->dsp.factors[(addr >> 1) & 63] = (INT16)SIGN(13, *word);
      return;
   }
   if (addr < 0x7C0)
   {
      word  = &chip->dsp.madrs[(addr >> 1) & 31];
      *word = MERGE(*word, 0xFFFF);
      return;
   }
   if (addr < 0x800)
      return;
   if (addr < 0xC00)
   {
      word              = &chip->dsp.program[(addr >> 1) & 511];
      *word             = MERGE(*word, 0xFFFF);
      chip->dsp.changed = 1;
      return;
   }
   if (addr < 0xE00)
   {
      number  = &chip->dsp.temp[(addr >> 2) & 127];
      *number = SIGN(24, write_long(*number, addr, 8, 0xFF, data, mask));
   }
   else if (addr < 0xE80)
   {
      number  = &chip->dsp.mems[(addr >> 2) & 31];
      *number = SIGN(24, write_long(*number, addr, 8, 0xFF, data, mask));
   }
   else if (addr < 0xEC0)
   {
      number  = &chip->dsp.mixs[(addr >> 2) & 15];
      *number = SIGN(20, write_long(*number, addr, 4, 0x0F, data, mask));
   }
   else if (addr < 0xEE0)
   {
      INT16 *effect = &chip->dsp.efreg[(addr >> 1) & 15];
      *effect       = (INT16)MERGE((UINT16)*effect, 0xFFFF);
   }
}

/*
 * The DSP
 */

/* Bits of a step, in the two words in the middle and the last one */
enum
{
   DSP_NXADR = 0x0001,     /* the address after that one */
   DSP_ADREB = 0x0002,     /* and ADRS_REG */
   DSP_NOFL  = 0x0004,     /* RAM has integers, not floating point numbers */
   DSP_BSEL  = 0x0008,     /* adds the last sum, not TEMP */
   DSP_ZERO  = 0x0010,     /* adds nothing */
   DSP_NEGB  = 0x0020,     /* subtracts it */
   DSP_YRL   = 0x0040,
   DSP_SHFT0 = 0x0080,
   DSP_SHFT1 = 0x0100,
   DSP_FRCL  = 0x0200,
   DSP_ADRL  = 0x0400,
   DSP_EWT   = 0x0800,
   DSP_MRT   = 0x1000,
   DSP_MWT   = 0x2000,
   DSP_TABLE = 0x4000,     /* not in the ring buffer */
   DSP_IWT   = 0x8000,
   DSP_XSEL  = 0x10000,    /* multiplies the input, not TEMP */
   DSP_TWT   = 0x20000,
   DSP_INPUT = 0x40000     /* has an input of its own: the others keep the last one */
};

#define DSP_USES_SUM    (DSP_EWT | DSP_TWT | DSP_FRCL | DSP_ADRL | DSP_MWT | DSP_BSEL)
#define DSP_HAS_EFFECT  (DSP_FRCL | DSP_YRL | DSP_ADRL | DSP_TWT | DSP_IWT | DSP_EWT | DSP_MRT | DSP_MWT)

static void decode_step(const UINT16 *word, scsp_step_t *step)
{
   UINT32 flags = 0;

   step->tra  = (word[0] >> 8) & 127;
   step->twa  = word[0] & 127;
   step->ysel = (word[1] >> 13) & 3;
   step->ira  = (word[1] >> 6) & 63;
   step->iwa  = word[1] & 31;
   step->ewa  = (word[2] >> 8) & 15;
   step->cra  = (word[3] >> 9) & 63;
   step->masa = (word[3] >> 2) & 31;
   if (word[0] & 0x0080) flags |= DSP_TWT;
   if (word[1] & 0x8000) flags |= DSP_XSEL;
   if (word[1] & 0x0020) flags |= DSP_IWT;
   if (word[2] & 0x8000) flags |= DSP_TABLE;
   if (word[2] & 0x4000) flags |= DSP_MWT;
   if (word[2] & 0x2000) flags |= DSP_MRT;
   if (word[2] & 0x1000) flags |= DSP_EWT;
   if (word[2] & 0x0080) flags |= DSP_ADRL;
   if (word[2] & 0x0040) flags |= DSP_FRCL;
   if (word[2] & 0x0020) flags |= DSP_SHFT1;
   if (word[2] & 0x0010) flags |= DSP_SHFT0;
   if (word[2] & 0x0008) flags |= DSP_YRL;
   if (word[2] & 0x0004) flags |= DSP_NEGB;
   if (word[2] & 0x0002) flags |= DSP_ZERO;
   if (word[2] & 0x0001) flags |= DSP_BSEL;
   if (word[3] & 0x0100) flags |= DSP_NOFL;
   if (word[3] & 0x0002) flags |= DSP_ADREB;
   if (word[3] & 0x0001) flags |= DSP_NXADR;
   if (step->ira < 0x32)
      flags |= DSP_INPUT;
   step->flags = flags;
}

/*
 * Programs are mostly sums of products with coefficients, and moves between RAM and
 * registers. These are translated to simple operations: a step has to do one of several
 * things in each of its parts, of which most are the same every time or make something that
 * is not used. Programs that change what they multiply with or address (FRCL, YRL, ADRL)
 * and other rare ones are left to run_steps().
 */
enum
{
   OP_END,
   OP_CLEAR,                                    /* sum = 0 */
   OP_LOAD,                                     /* sum = temp[a] */
   OP_MUL_TEMP, OP_MUL_MEMS, OP_MUL_MIXS, OP_MUL_EXTS,   /* sum = y * x[a] */
   OP_MAC_TEMP, OP_MAC_MEMS, OP_MAC_MIXS, OP_MAC_EXTS,   /* sum += y * x[a] */
   OP_MAT_TEMP, OP_MAT_MEMS, OP_MAT_MIXS, OP_MAT_EXTS,   /* sum = y * x[a] + temp[b] */
   OP_MACS_TEMP,                                /* sum = y * temp[a], and of the next @b operations */
   OP_STORE, OP_STORE_DOUBLE,                   /* temp[a] = sum, held within 24 bits */
   OP_SHIFT,                                    /* shifted = sum, by SHFT0 and SHFT1 */
   OP_TEMP = OP_SHIFT + 4,                      /* temp[a] = shifted */
   OP_EFFECT,                                   /* efreg[a] = shifted */
   OP_MEMS,                                     /* mems[a] = read_value */
   OP_READ_FLOAT, OP_READ_INT,                  /* read_value = ram[b] */
   OP_READ_FLOAT_MEMS, OP_READ_INT_MEMS,        /* mems[a] = read_value = ram[b] */
   OP_WRITE_FLOAT, OP_WRITE_INT,                /* ram[b] = shifted */
   OP_INPUT_MEMS, OP_INPUT_MIXS, OP_INPUT_EXTS  /* inputs = x[a] */
};

/* Of the RAM operations' y */
#define OP_NEXT_ADDRESS   1
#define OP_TABLE          2

static scsp_op_t *add_op(scsp_op_t *op, int code, int a, int b, int y)
{
   op->code = (UINT8)code;
   op->a    = (UINT8)a;
   op->b    = (UINT8)b;
   op->y    = (UINT8)y;
   return op + 1;
}

#define ADDS(flags)          (!((flags) & DSP_ZERO))
#define ADDS_SUM(flags)      (((flags) & (DSP_ZERO | DSP_BSEL)) == DSP_BSEL)
#define ADDS_TEMP(flags)     (!((flags) & (DSP_ZERO | DSP_BSEL)))
#define USES_SHIFTED(flags)  ((flags) & (DSP_EWT | DSP_TWT | DSP_MWT))

/* False if the program has something that there is no operation for */
static bool translate_program(scsp_t *chip, const scsp_step_t *all)
{
   scsp_op_t *op = chip->dsp.ops;
   bool used[128];
   int i;

   for (i = 0; i < 64; i++)
      chip->dsp.factors[i] = (INT16)SIGN(13, chip->dsp.coef[i]);
   /* These stay the same without FRCL and YRL */
   chip->dsp.factors[64] = (INT16)SIGN(13, chip->dsp.frc);
   chip->dsp.factors[65] = 0;
   chip->dsp.factors[66] = (INT16)SIGN(13, chip->dsp.y >> 11);
   chip->dsp.factors[67] = (INT16)((chip->dsp.y >> 4) & 0x0FFF);

   /* The last sum is there for the first step of the next sample */
   used[127] = true;
   for (i = 126; i >= 0; i--)
      used[i] = USES_SHIFTED(all[i + 1].flags) || (ADDS_SUM(all[i + 1].flags) && used[i + 1]);

   for (i = 0; i < 128; i++)
   {
      const scsp_step_t *step = &all[i];
      const UINT32 flags      = step->flags;
      const int y             = step->ysel == 1 ? step->cra : 64 + step->ysel;
      const bool multiplies   = y < 64 || chip->dsp.factors[y] != 0;
      const int input         = step->ira < 0x20 ? 1 : (step->ira < 0x30 ? 2 : 3);
      const int number        = input == 1 ? step->ira : (input == 2 ? step->ira & 15 : step->ira & 1);
      /* Whether TEMP is written before the step has read it */
      const bool collides     = used[i] && (flags & DSP_TWT) && step->twa == step->tra
            && (ADDS_TEMP(flags) || (multiplies && !(flags & DSP_XSEL)));

      if (     (flags & (DSP_FRCL | DSP_YRL | DSP_ADRL))
            || ((flags & (DSP_MRT | DSP_MWT)) && (flags & DSP_ADREB))
            || (flags & (DSP_MRT | DSP_MWT)) == (DSP_MRT | DSP_MWT)
            || (i == 127 && (flags & (DSP_MRT | DSP_MWT)))
            || (used[i] && ADDS(flags) && (flags & DSP_NEGB))
            || (used[i] && multiplies && (flags & (DSP_XSEL | DSP_INPUT)) == DSP_XSEL))
         return false;

      /* The last sum goes to where it is wanted */
      if (USES_SHIFTED(flags) == DSP_TWT && !collides && !(flags & DSP_SHFT1))
         op = add_op(op, flags & DSP_SHFT0 ? OP_STORE_DOUBLE : OP_STORE, step->twa, 0, 0);
      else if (USES_SHIFTED(flags))
      {
         op = add_op(op, OP_SHIFT + (int)((flags >> 7) & 3), 0, 0, 0);
         if (flags & DSP_EWT)
            op = add_op(op, OP_EFFECT, step->ewa, 0, 0);
         if ((flags & DSP_TWT) && !collides)
            op = add_op(op, OP_TEMP, step->twa, 0, 0);
      }

      if (used[i])
      {
         const int from = flags & DSP_XSEL ? input : 0;
         const int a    = flags & DSP_XSEL ? number : step->tra;

         if (!multiplies)
         {
            if (!ADDS(flags))
               op = add_op(op, OP_CLEAR, 0, 0, 0);
            else if (ADDS_TEMP(flags))
               op = add_op(op, OP_LOAD, step->tra, 0, 0);
         }
         else
            op = add_op(op, (!ADDS(flags) ? OP_MUL_TEMP : (ADDS_SUM(flags) ? OP_MAC_TEMP : OP_MAT_TEMP)) + from,
                  a, step->tra, y);
      }
      if (collides)
         op = add_op(op, OP_TEMP, step->twa, 0, 0);
      if (flags & DSP_INPUT)
      {
         int next = i + 1;
         while (next < 128 && !(all[next].flags & DSP_INPUT))
            next++;
         if (next == 128)     /* what is left of it after the program */
            op = add_op(op, OP_INPUT_MEMS + input - 1, number, 0, 0);
      }

      if (flags & DSP_IWT)
      {
         if (op > chip->dsp.ops && (op[-1].code == OP_READ_FLOAT || op[-1].code == OP_READ_INT))
         {
            op[-1].code += OP_READ_FLOAT_MEMS - OP_READ_FLOAT;
            op[-1].a     = step->iwa;
         }
         else
            op = add_op(op, OP_MEMS, step->iwa, 0, 0);
      }
      /* The RAM is read a step later, and what is written may as well be there already */
      if (i > 0 && (all[i - 1].flags & DSP_MRT))
         op = add_op(op, all[i - 1].flags & DSP_NOFL ? OP_READ_INT : OP_READ_FLOAT, 0, all[i - 1].masa,
               (all[i - 1].flags & DSP_NXADR ? OP_NEXT_ADDRESS : 0) | (all[i - 1].flags & DSP_TABLE ? OP_TABLE : 0));
      if (flags & DSP_MWT)
         op = add_op(op, flags & DSP_NOFL ? OP_WRITE_INT : OP_WRITE_FLOAT, 0, step->masa,
               (flags & DSP_NXADR ? OP_NEXT_ADDRESS : 0) | (flags & DSP_TABLE ? OP_TABLE : 0));
   }
   add_op(op, OP_END, 0, 0, 0);

   /* Filters: a first product, whose operation says how many follow */
   for (op = chip->dsp.ops; op->code != OP_END; op++)
   {
      int count = 0;
      while (op[1 + count].code == OP_MAC_TEMP)
         count++;
      if (op->code == OP_MUL_TEMP && count)
      {
         op->code = OP_MACS_TEMP;
         op->b    = (UINT8)count;
         op      += count;
      }
   }
   return true;
}

/* Leaves out the steps of which nothing is left after the next: the sum they make is not
 * used, nor the input that they select. An access to RAM takes place in the step after it, a
 * write after the reads. */
static void decode_program(scsp_t *chip)
{
   scsp_step_t all[128];
   unsigned pending = DSP_MRT | DSP_MWT;     /* what a program before may have left */
   int i, count = 0;

   for (i = 0; i < 128; i++)
      decode_step(&chip->dsp.program[i * 4], &all[i]);
   for (i = 0; i < 128; i++)
   {
      const UINT32 next = all[(i + 1) & 127].flags;

      if (     (all[i].flags & DSP_HAS_EFFECT)
            || (next & DSP_USES_SUM)
            || ((all[i].flags & DSP_INPUT) && !(next & DSP_INPUT))
            || pending || i == 127)     /* the next program may use that sum */
         chip->dsp.steps[count++] = all[i];
      pending  = pending & DSP_MRT ? pending & DSP_MWT : 0;
      pending |= all[i].flags & (DSP_MRT | DSP_MWT);
   }
   chip->dsp.num_steps    = count;
   chip->dsp.changed      = 0;
   chip->dsp.writes_ram   = chip->dsp.write_pending;
   chip->dsp.writes_table = chip->dsp.write_pending;
   for (i = 0; i < 128; i++)
   {
      if (all[i].flags & DSP_MWT)
      {
         chip->dsp.writes_ram    = 1;
         chip->dsp.writes_table |= (all[i].flags & DSP_TABLE) != 0;
      }
   }
   chip->dsp.translated = translate_program(chip, all);
   forget_plan(chip);
}

/* Its floating point numbers have a sign, 4 bits of exponent and 11 of mantissa */
static INLINE INT32 unpack(UINT16 value)
{
   const int exponent = (value >> 11) & 15;
   UINT32 number      = value & 0x7FF;

   if (exponent < 12)
      number |= 0x800;
   number <<= 19;
   if (value & 0x8000)
      number ^= 0xC0000000u;
   return (INT32)number >> (8 + MIN(exponent, 11));
}

static INLINE UINT16 pack(INT32 value)
{
   const UINT32 top = (UINT32)value << 8;
   UINT32 bits      = ((top ^ (UINT32)((INT32)top >> 31)) << 1) | 1u << 19;
   int exponent     = 0;

#if defined(__GNUC__) || defined(__clang__)
   exponent = __builtin_clz(bits);
#else
   for (; !(bits & 0x80000000u); bits <<= 1)
      exponent++;
#endif
   return (UINT16)((((INT32)top >> (19 - MIN(exponent, 11))) & 0x87FF) | exponent << 11);
}

/* The product with a 13 bit factor, and a sum held within 24 bits */
#define PRODUCT(y, x)   ((UINT32)(INT32)(((INT64)(y) * (x)) >> 12))
#define HOLD(value)     ((value) > 0x7FFFFF ? 0x7FFFFF : ((value) < -0x800000 ? -0x800000 : (value)))

static void run_ops(scsp_t *chip)
{
   const scsp_op_t *op    = chip->dsp.ops;
   const INT16 *factors   = chip->dsp.factors;
   const UINT32 ring_mask = (0x2000u << chip->ring_length) - 1;
   const UINT32 ring_base = (UINT32)chip->ring_base << 12;
   const UINT32 dec       = chip->dsp.dec;
   INT32 *temp            = chip->dsp.temp;
   INT32 *mems            = chip->dsp.mems;
   UINT32 sum             = (UINT32)chip->dsp.shifted;   /* its low 26 bits */
   INT32 read_value       = chip->dsp.read_value;
   INT32 shifted          = 0;

#define TEMP(n)     temp[((n) + dec) & 127]
#define MIXS(n)     (chip->dsp.mixs[n] * 16)
#define EXTS(n)     (chip->dsp.exts[n] * 256)
#define ADDRESS \
   (((((op->y & OP_TABLE ? 0 : dec) + chip->dsp.madrs[op->b] + (op->y & OP_NEXT_ADDRESS)) \
      & (op->y & OP_TABLE ? 0xFFFF : ring_mask)) + ring_base) & RAM_MASK)

   for (;; op++)
   {
      switch (op->code)
      {
         case OP_CLEAR:     sum = 0;                                       break;
         case OP_LOAD:      sum = (UINT32)TEMP(op->a);                     break;
         case OP_MUL_TEMP:  sum = PRODUCT(factors[op->y], TEMP(op->a));    break;
         case OP_MUL_MEMS:  sum = PRODUCT(factors[op->y], mems[op->a]);    break;
         case OP_MUL_MIXS:  sum = PRODUCT(factors[op->y], MIXS(op->a));    break;
         case OP_MUL_EXTS:  sum = PRODUCT(factors[op->y], EXTS(op->a));    break;
         case OP_MAC_TEMP:  sum += PRODUCT(factors[op->y], TEMP(op->a));   break;
         case OP_MAC_MEMS:  sum += PRODUCT(factors[op->y], mems[op->a]);   break;
         case OP_MAC_MIXS:  sum += PRODUCT(factors[op->y], MIXS(op->a));   break;
         case OP_MAC_EXTS:  sum += PRODUCT(factors[op->y], EXTS(op->a));   break;
         case OP_MAT_TEMP:  sum = PRODUCT(factors[op->y], TEMP(op->a)) + (UINT32)TEMP(op->b);   break;
         case OP_MAT_MEMS:  sum = PRODUCT(factors[op->y], mems[op->a]) + (UINT32)TEMP(op->b);   break;
         case OP_MAT_MIXS:  sum = PRODUCT(factors[op->y], MIXS(op->a)) + (UINT32)TEMP(op->b);   break;
         case OP_MAT_EXTS:  sum = PRODUCT(factors[op->y], EXTS(op->a)) + (UINT32)TEMP(op->b);   break;
         case OP_MACS_TEMP:
         {
            const scsp_op_t *last = op + op->b;
            sum = PRODUCT(factors[op->y], TEMP(op->a));
            do
            {
               op++;
               sum += PRODUCT(factors[op->y], TEMP(op->a));
            } while (op < last);
            break;
         }
         case OP_STORE:
            shifted      = SIGN(26, sum);
            TEMP(op->a)  = HOLD(shifted);
            break;
         case OP_STORE_DOUBLE:
            shifted      = SIGN(26, sum) * 2;
            TEMP(op->a)  = HOLD(shifted);
            break;
         case OP_SHIFT:
            shifted      = SIGN(26, sum);
            shifted      = HOLD(shifted);
            break;
         case OP_SHIFT + 1:
            shifted      = SIGN(26, sum) * 2;
            shifted      = HOLD(shifted);
            break;
         case OP_SHIFT + 2:     shifted = SIGN(24, sum << 1);                 break;
         case OP_SHIFT + 3:     shifted = SIGN(24, sum);                      break;
         case OP_TEMP:          TEMP(op->a) = shifted;                        break;
         case OP_EFFECT:        chip->dsp.efreg[op->a] = (INT16)(shifted >> 8);   break;
         case OP_MEMS:          mems[op->a] = read_value;                     break;
         case OP_READ_FLOAT:    read_value = unpack(chip->ram[ADDRESS]);      break;
         case OP_READ_INT:      read_value = (INT16)chip->ram[ADDRESS] * 256; break;
         case OP_READ_FLOAT_MEMS:
            read_value   = unpack(chip->ram[ADDRESS]);
            mems[op->a]  = read_value;
            break;
         case OP_READ_INT_MEMS:
            read_value   = (INT16)chip->ram[ADDRESS] * 256;
            mems[op->a]  = read_value;
            break;
         case OP_WRITE_FLOAT:   chip->ram[ADDRESS] = pack(shifted);           break;
         case OP_WRITE_INT:     chip->ram[ADDRESS] = (UINT16)(shifted >> 8);  break;
         case OP_INPUT_MEMS:    chip->dsp.inputs = mems[op->a];               break;
         case OP_INPUT_MIXS:    chip->dsp.inputs = MIXS(op->a);               break;
         case OP_INPUT_EXTS:    chip->dsp.inputs = EXTS(op->a);               break;
         default:
            chip->dsp.shifted    = SIGN(26, sum);
            chip->dsp.read_value = read_value;
            return;
      }
   }
#undef TEMP
#undef MIXS
#undef EXTS
#undef ADDRESS
}

/* Any program, a step after the other */
static void run_steps(scsp_t *chip)
{
   const scsp_step_t *step = chip->dsp.steps;
   const scsp_step_t *end  = step + chip->dsp.num_steps;
   const UINT32 ring_mask  = (0x2000u << chip->ring_length) - 1;
   const UINT32 ring_base  = (UINT32)chip->ring_base << 12;
   const UINT32 dec        = chip->dsp.dec;
   INT32 *temp             = chip->dsp.temp;
   INT32 inputs            = chip->dsp.inputs;
   INT32 sum               = chip->dsp.shifted;    /* 26 bits */
   INT32 y_reg             = chip->dsp.y;
   INT32 read_value        = chip->dsp.read_value;
   UINT32 frc              = chip->dsp.frc;
   UINT32 adrs             = chip->dsp.adrs;
   UINT32 address          = chip->dsp.address;
   UINT32 write_value      = chip->dsp.write_value;
   unsigned pending        = chip->dsp.read_pending | chip->dsp.write_pending << 2;

   for (; step < end; step++)
   {
      const UINT32 flags = step->flags;
      const INT32 delayed = temp[(step->tra + dec) & 127];
      INT32 shifted, y, add;

      if (flags & DSP_INPUT)
      {
         if (step->ira < 0x20)
            inputs = chip->dsp.mems[step->ira];
         else if (step->ira < 0x30)
            inputs = chip->dsp.mixs[step->ira & 15] * 16;
         else
            inputs = chip->dsp.exts[step->ira & 1] * 256;
      }
      switch (step->ysel)
      {
         case 0:  y = (INT32)frc;                   break;
         case 1:  y = chip->dsp.coef[step->cra];    break;
         case 2:  y = (y_reg >> 11) & 0x1FFF;       break;
         default: y = (y_reg >> 4) & 0x0FFF;        break;
      }
      if (flags & DSP_YRL)
         y_reg = inputs;

      /* The last sum, once or twice, held within 24 bits or cut off */
      shifted = sum;
      if (((flags >> 7) ^ (flags >> 8)) & 1)
         shifted *= 2;
      if (flags & DSP_SHFT1)
         shifted = SIGN(24, shifted);
      else if (shifted > 0x7FFFFF)
         shifted = 0x7FFFFF;
      else if (shifted < -0x800000)
         shifted = -0x800000;

      if (flags & DSP_FRCL)
         frc = (flags & (DSP_SHFT0 | DSP_SHFT1)) == (DSP_SHFT0 | DSP_SHFT1) ? (UINT32)shifted & 0xFFF
            : ((UINT32)shifted >> 11) & 0x1FFF;

      add = 0;
      if (!(flags & DSP_ZERO))
      {
         add = flags & DSP_BSEL ? sum : delayed;
         if (flags & DSP_NEGB)
            add = -add;
      }
      sum = SIGN(26, (INT32)(((INT64)SIGN(13, y) * (flags & DSP_XSEL ? inputs : delayed)) >> 12) + add);

      if (flags & DSP_EWT)
         chip->dsp.efreg[step->ewa] = (INT16)(shifted >> 8);
      if (flags & DSP_TWT)
         temp[(step->twa + dec) & 127] = shifted;
      if (flags & DSP_IWT)
         chip->dsp.mems[step->iwa] = read_value;

      if (pending)
      {
         if (pending & 3)
         {
            const UINT16 data = chip->ram[address];
            read_value = pending & 2 ? (INT16)data * 256 : unpack(data);
            pending   &= 4;
         }
         else
         {
            chip->ram[address] = (UINT16)write_value;
            pending            = 0;
         }
      }
      /* The address is latched with every step, but only matters if something is to happen */
      if ((flags & (DSP_MRT | DSP_MWT)) || pending)
      {
         UINT32 at = chip->dsp.madrs[step->masa] + (flags & DSP_NXADR);
         if (flags & DSP_ADREB)
            at += (UINT32)SIGN(12, adrs);
         if (!(flags & DSP_TABLE))
            at = (at + dec) & ring_mask;
         address = ((at & 0xFFFF) + ring_base) & RAM_MASK;
         if (flags & DSP_MRT)
            pending = (pending & 4) | (flags & DSP_NOFL ? 2 : 1);
         if (flags & DSP_MWT)
         {
            pending    |= 4;
            write_value = flags & DSP_NOFL ? (UINT32)(shifted >> 8) & 0xFFFF : pack(shifted);
         }
      }
      if (flags & DSP_ADRL)
         adrs = (UINT32)((flags & (DSP_SHFT0 | DSP_SHFT1)) == (DSP_SHFT0 | DSP_SHFT1) ? shifted >> 12
               : inputs >> 16) & 0xFFF;
   }

   chip->dsp.inputs        = inputs;
   chip->dsp.shifted       = sum;
   chip->dsp.y             = y_reg;
   chip->dsp.read_value    = read_value;
   chip->dsp.frc           = (UINT16)frc;
   chip->dsp.adrs          = (UINT16)adrs;
   chip->dsp.address       = address;
   chip->dsp.write_value   = (UINT16)write_value;
   chip->dsp.read_pending  = (UINT8)(pending & 3);
   chip->dsp.write_pending = (UINT8)(pending >> 2);
}

static void run_dsp(scsp_t *chip)
{
   /* An access may be left of another program */
   if (chip->dsp.translated && !(chip->dsp.read_pending | chip->dsp.write_pending))
      run_ops(chip);
   else
      run_steps(chip);
   chip->dsp.dec = (UINT16)((chip->dsp.dec ? chip->dsp.dec : 0x2000u << chip->ring_length) - 1);
}

/*
 * Slots
 */

#define STEP_NOISE(noise)  (((noise) >> 1) | ((((noise) >> 5) ^ (noise)) & 1) << 16)

/* As many steps of the noise at once as there are bits for */
static UINT32 skip_noise(UINT32 noise, unsigned steps)
{
   while (steps)
   {
      const unsigned n = MIN(steps, 12);
      noise  = (noise >> n) | (((noise >> 5) ^ noise) & ((1u << n) - 1)) << (17 - n);
      steps -= n;
   }
   return noise;
}

/* After this many steps it starts over */
#define NOISE_PERIOD  0x1FFFF

static void catch_up_noise(scsp_t *chip)
{
   chip->noise        = skip_noise(chip->noise, chip->noise_behind);
   chip->noise_behind = 0;
}

static INLINE void run_lfo(scsp_slot_t *slot)
{
   if (!--slot->lfo_count)
   {
      slot->lfo++;
      slot->lfo_count = (UINT16)LFO_PERIOD(slot);
   }
   if (slot->lfo_reset)
      slot->lfo = 0;
}

/* Attenuation by the LFO */
static INLINE unsigned get_alfo(const scsp_slot_t *slot, UINT32 noise)
{
   const unsigned lfo = slot->lfo;
   unsigned value;

   if (!slot->alfo_level)
      return 0;
   switch (slot->alfo_wave)
   {
      case 0:  value = lfo;                                     break;     /* saw */
      case 1:  value = lfo & 0x80 ? 0xFF : 0;                   break;     /* square */
      case 2:  value = (lfo ^ (lfo & 0x80 ? 0xFF : 0)) << 1;    break;     /* triangle */
      default: value = noise;                                   break;
   }
   return (value & 0xFE) >> (7 - slot->alfo_level);
}

/* What the LFO adds to the frequency */
static INLINE int get_plfo(const scsp_slot_t *slot, UINT32 noise)
{
   const unsigned lfo = slot->lfo;
   int value;

   if (!slot->plfo_level)
      return 0;
   switch (slot->plfo_wave)
   {
      case 0:  value = (int)lfo;                                break;
      case 1:  value = lfo & 0x80 ? 0x80 : 0x7E;                break;
      case 2:  value = (int)((lfo & 0x3F) ^ (lfo & 0x40 ? 0x3F : 0) ^ (lfo & 0x80 ? 0x7F : 0)) << 1; break;
      default: value = (int)noise;                              break;
   }
   value = SIGN(8, value & 0xFE) >> (7 - slot->plfo_level);
   return ((int)(0x40 ^ (slot->frequency >> 4)) * value) >> 6;
}

/* An envelope that is at its end */
#define IS_SILENT(slot) ((slot)->state == SCSP_RELEASE && (slot)->level == SILENT && !(slot)->bypass)

/* The envelope for sample number @sample. Gives for how many samples it stays as it is from
 * then on, including this one. */
static INLINE int run_envelope(scsp_slot_t *slot, UINT32 sample)
{
   const unsigned level = slot->level;
   const unsigned base  = slot->rates[slot->state];
   int stays            = SCSP_MAX_BLOCK;

   if (base && !(slot->state == SCSP_ATTACK && base + slot->key_scale >= 0x20))
   {
      const unsigned rate  = MIN(base + slot->key_scale, 0x1F);
      const unsigned wait  = rate < 0x18 ? (0x18 - rate) >> 1 : 0;
      const unsigned odd   = rate < 0x18 && (rate & 1);
      /* the lowest bit that is set, and all below it, but bit 0 the other way around */
      const UINT32 clock   = (sample ^ (sample - 1)) & (sample ^ 1);
      const UINT32 period  = MAX(1u << (wait + odd), 2u);

      if (((clock | clock >> odd) >> (wait + odd)) & 1)
      {
         const unsigned fast = MAX(0x18, MIN(0x1E, rate));
         const unsigned by   = ((0x20 - fast) >> 1) + (fast & 1 & (sample >> (wait + 1)));
         int next            = (int)level + ((slot->state == SCSP_ATTACK ? ~(int)level : 16) >> by);

         slot->level = (UINT16)MAX(0, MIN(SILENT, next));
      }
      stays = (int)MIN(period - (sample & (period - 1)), SCSP_MAX_BLOCK);
   }

   /* This is by the level there was before */
   if (slot->state == SCSP_DECAY1)
   {
      if ((level >> 5) == slot->decay_level)
      {
         slot->state = SCSP_DECAY2;
         stays       = 1;     /* the next one has a rate of its own */
      }
   }
   else if (slot->state == SCSP_ATTACK)
   {
      if (slot->loop_link ? slot->in_loop : level == 0)
      {
         slot->state = SCSP_DECAY1;
         stays       = 1;
      }
   }
   return stays;
}

static void key_slot(scsp_slot_t *slot)
{
   if ((slot->state == SCSP_RELEASE) != slot->key)
      return;
   if (!slot->key)
   {
      slot->state = SCSP_RELEASE;
      return;
   }
   slot->phase    = 0;
   slot->address  = 0;
   slot->in_loop  = 0;
   slot->backward = 0;
   slot->playing  = 1;
   slot->state    = SCSP_ATTACK;
   slot->level    = slot->rates[SCSP_ATTACK] + slot->key_scale >= 0x20 ? 0 : 0x280;
}

/* While it plays backward the address counts up all the same, to be turned around */
static INLINE void run_loop(scsp_slot_t *slot)
{
   if (!slot->in_loop)
   {
      if ((UINT16)(slot->address + 1) > slot->loop_start)
      {
         if (slot->loop_mode == 2)
         {
            slot->address  = (UINT16)(slot->address - (slot->loop_start + slot->loop_end));
            slot->backward = 1;
         }
         slot->in_loop = 1;
      }
   }
   else
   {
      const UINT16 at  = (UINT16)(1 + (slot->backward ? ~slot->address : slot->address));
      const UINT16 end = slot->backward && (slot->loop_mode & 2) ? slot->loop_start : slot->loop_end;

      if (slot->backward == (at > end))
         return;
      if (slot->loop_mode == 0)
         slot->playing = 0;
      if (slot->loop_mode == 3)
      {
         slot->backward ^= 1;
         slot->address   = (UINT16)(slot->backward ? slot->address - slot->loop_end * 2 : slot->address + slot->loop_start * 2);
      }
      else if (slot->backward && !(slot->loop_mode & 2))
         slot->address   = (UINT16)(slot->address + slot->loop_end - slot->loop_start);
      else
         slot->address   = (UINT16)(slot->address + slot->loop_start - slot->loop_end);
   }
}

/* Sample @at of a slot's wave, before any level */
static INLINE INT32 read_wave(const scsp_t *chip, const scsp_slot_t *slot, UINT32 at)
{
   UINT32 sample;

   at &= slot->wave_mask;
   if (slot->is_8bit)
   {
      const UINT32 addr = slot->start + at;
      const UINT16 word = chip->ram[(addr >> 1) & RAM_MASK];
      sample = addr & 1 ? (UINT32)word << 8 : word & 0xFF00;
   }
   else
      sample = chip->ram[((slot->start >> 1) + at) & RAM_MASK];
   return (INT16)(sample ^ slot->invert);
}

/* What is above the point of a slot's phase goes to its address */
static INLINE void advance(scsp_slot_t *slot, UINT32 by)
{
   slot->phase  += by;
   slot->address = (UINT16)(slot->address + (slot->phase >> 14));
   slot->phase  &= 0x3FFF;
}

#define FREQUENCY(slot, plfo)    ((((UINT32)(0x400 ^ (slot)->frequency) + (UINT32)(plfo)) << (slot)->octave) >> 4)
#define ENVELOPE(slot) \
   ((slot)->bypass || ((slot)->state == SCSP_ATTACK && (slot)->attack_hold) ? 0 : (slot)->level)

/* 6 bits of the attenuation are for less than a half */
static INLINE INT32 attenuate(INT32 sample, unsigned by)
{
   if (by > SILENT)
      by = SILENT;
   return (sample * (INT32)((by & 0x3F) ^ 0x7F)) >> ((by >> 6) + 7);
}

/* What a slot made, which goes to where @first samples of the queue are already */
static INLINE void mix_slot(scsp_t *chip, int number, const INT16 *samples, int count, int first)
{
   const scsp_slot_t *slot = &chip->slots[number];

   if (slot->volume[0])
      chip->kernels->mix(chip->queue.left + first, samples, slot->volume[0], count);
   if (slot->volume[1])
      chip->kernels->mix(chip->queue.right + first, samples, slot->volume[1], count);
   if (slot->input_level)
   {
      INT32 *row       = chip->queue.inputs[slot->input];
      const UINT16 bit = (UINT16)(1u << slot->input);

      if (!(chip->queue.used & bit))
         memset(row, 0, sizeof(chip->queue.inputs[0]));
      chip->queue.used |= bit;
      chip->kernels->send(row + first, samples, 7 - slot->input_level, count);
   }
}

/* A block of a slot that has nothing to do with the others. Samples go by one after the
 * other where something is about to happen, and else all up to there. Unless it @mixes them
 * nobody hears it. */
static void run_slot(scsp_t *chip, int number, int count, bool mixes)
{
   scsp_slot_t *slot = &chip->slots[number];
   INT16 *samples    = chip->made[number] + 4;
   UINT16 shown      = 0;     /* the last address that was played */
   int done          = 0;
   bool heard        = false;
   bool rests        = false;

   while (done < count)
   {
      const int start = done;
      int stays       = count - done;
      unsigned by;
      UINT32 step;

      slot->playing &= slot->level < NO_ACCESS || slot->bypass;
      if (!IS_SILENT(slot) || (done == 0 && chip->key_execute && slot->key))
      {
         const int same = run_envelope(slot, chip->samples + (UINT32)done);
         stays = MIN(stays, same);
         if (done == 0 && chip->key_execute)
         {
            key_slot(slot);
            stays = 1;
         }
      }
      else if (!slot->invert)
      {
         /* Nothing to hear until it is keyed on. Its loop comes to rest at once. */
         do
         {
            const UINT16 before = slot->address;
            const UINT8 was_in  = slot->in_loop;
            run_loop(slot);
            done++;
            if (before == slot->address && was_in == slot->in_loop)
            {
               done  = count;
               rests = true;
            }
         } while (done < count);
         memset(samples + start, 0, (size_t)(count - start) * sizeof(INT16));
         skip_lfo(slot, (unsigned)(count - start));
         break;
      }
      run_loop(slot);

      /* What may change with the next sample? */
      if (stays > 1)
      {
         const UINT16 end = slot->in_loop ? slot->loop_end : slot->loop_start;

         if (     slot->backward || slot->address >= end
               || (slot->state == SCSP_DECAY1 && (slot->level >> 5) == slot->decay_level)
               || (slot->state == SCSP_ATTACK && (slot->loop_link ? slot->in_loop : slot->level == 0))
               || (slot->playing && slot->level >= NO_ACCESS && !slot->bypass)
               || IS_SILENT(slot))
            stays = 1;
         else if (slot->plfo_level | slot->alfo_level)
         {
            if (slot->lfo_reset ? slot->lfo != 0 : slot->lfo_count == 1)
               stays = 1;
            else if (!slot->lfo_reset)
               stays = MIN(stays, slot->lfo_count - 1);
         }
      }

      step = slot->playing ? FREQUENCY(slot, get_plfo(slot, 0)) : 0;
      if (stays > 1 && step)
      {
         const UINT32 room = ((UINT32)((slot->in_loop ? slot->loop_end : slot->loop_start) - slot->address) << 14) - 1
            - slot->phase;
         /* The one after the last still has to be before the end */
         if ((UINT32)(stays - 1) * step > room)
            stays = (int)(room / step) + 1;
      }

      if (stays == 1)
      {
         INT32 sample = slot->source == 0 && slot->playing ? 0 : slot->invert ? (INT16)slot->invert : 0;

         if (slot->playing)
         {
            const UINT32 turn = slot->backward ? 0xFFFFFFFF : 0;
            const UINT32 at   = (UINT16)(slot->address ^ turn);
            shown = (UINT16)at;
            if (slot->source == 0)
            {
               const INT32 part = (INT32)(((slot->phase ^ turn) >> 8) & 0x3F);
               sample = (read_wave(chip, slot, at) * (0x40 - part) + read_wave(chip, slot, (at + 1) & 0xFFFF) * part) >> 6;
            }
            advance(slot, step);
         }
         else
            shown = 0;
         run_lfo(slot);
         if (!slot->direct)
            sample = attenuate(sample, ENVELOPE(slot) + slot->total_level + get_alfo(slot, 0));
         samples[done++] = (INT16)sample;
         heard          |= sample != 0;
         continue;
      }

      by = slot->direct ? 0 : ENVELOPE(slot) + slot->total_level + get_alfo(slot, 0);
      if (!slot->playing || slot->source != 0)
      {
         const INT32 sample = (slot->source == 0 && slot->playing) || !slot->invert ? 0 : (INT16)slot->invert;
         const INT16 level  = (INT16)(slot->direct ? sample : attenuate(sample, by));
         int i;
         for (i = 0; i < stays; i++)
            samples[done + i] = level;
         heard |= level != 0;
         shown  = slot->playing ? (UINT16)(slot->address + ((slot->phase + (UINT32)(stays - 1) * step) >> 14)) : 0;
      }
      else
      {
         const UINT32 from    = slot->address;
         const UINT32 mask    = slot->wave_mask;
         const UINT32 invert  = slot->invert;
         const UINT16 *ram    = chip->ram;
         const INT32 factor   = by > SILENT ? 0x40 : (INT32)((by & 0x3F) ^ 0x7F);
         const int shift      = by > SILENT ? 22 : (int)(by >> 6) + 7;
         INT16 *to            = samples + done;
         UINT32 phase         = slot->phase;
         /* All that a kernel may read, from the first word on */
         const UINT32 more    = (UINT32)((phase + (UINT32)(stays + SCSP_VECTOR) * step) >> 14) + 2;
         scsp_wave_t wave;
         int i;

         wave.is_8bit = slot->is_8bit != 0;
         wave.start   = ((wave.is_8bit ? slot->start : slot->start >> 1) + (from & mask));
         if ((from & mask) + more <= mask && (wave.start >> wave.is_8bit) + more < RAM_MASK)
         {
            wave.ram    = ram;
            wave.phase  = phase;
            wave.step   = step;
            wave.invert = invert;
            wave.factor = slot->direct ? 1 : factor;
            wave.shift  = slot->direct ? 0 : shift;
            chip->kernels->wave(to, &wave, stays);
            goto played;
         }
         if (slot->is_8bit)
         {
            for (i = 0; i < stays; i++, phase += step)
            {
               const UINT32 at    = from + (phase >> 14);
               const INT32 part   = (INT32)((phase >> 8) & 0x3F);
               const UINT32 addr0 = slot->start + (at & mask);
               const UINT32 addr1 = slot->start + ((at + 1) & mask);
               const INT32 a      = (INT16)(((UINT32)ram[(addr0 >> 1) & RAM_MASK] << ((addr0 & 1) * 8) & 0xFF00) ^ invert);
               const INT32 b      = (INT16)(((UINT32)ram[(addr1 >> 1) & RAM_MASK] << ((addr1 & 1) * 8) & 0xFF00) ^ invert);
               to[i] = (INT16)((a * (0x40 - part) + b * part) >> 6);
            }
         }
         else
         {
            const UINT32 base = slot->start >> 1;
            for (i = 0; i < stays; i++, phase += step)
            {
               const UINT32 at  = from + (phase >> 14);
               const INT32 part = (INT32)((phase >> 8) & 0x3F);
               const INT32 a    = (INT16)(ram[(base + (at & mask)) & RAM_MASK] ^ invert);
               const INT32 b    = (INT16)(ram[(base + ((at + 1) & mask)) & RAM_MASK] ^ invert);
               to[i] = (INT16)((a * (0x40 - part) + b * part) >> 6);
            }
         }
         if (!slot->direct)
         {
            for (i = 0; i < stays; i++)
               to[i] = (INT16)((to[i] * factor) >> shift);
         }
played:
         heard = true;
         shown = (UINT16)(from + ((slot->phase + (UINT32)(stays - 1) * step) >> 14));
      }
      advance(slot, (UINT32)stays * step);
      skip_lfo(slot, (unsigned)stays);
      done += stays;
   }

   if (heard && mixes)
      mix_slot(chip, number, samples, count, chip->queue.count);
   for (done = MAX(0, count - 4); done < count; done++)
      chip->history[(chip->samples + (UINT32)done) & 3][number] = samples[done];
   if (     rests && slot->source != 1
         && !(chip->history[0][number] | chip->history[1][number] | chip->history[2][number] | chip->history[3][number]))
   {
      chip->asleep              |= (UINT32)1 << number;
      chip->asleep_since[number] = chip->samples + (UINT32)count;
   }
   if (chip->monitor_slot == number)
      chip->monitor = (UINT16)((shown >> 12) << 7 | slot->state << 5 | ENVELOPE(slot) >> 5);
}

/* What the stack has for slot @number of the sample number @done of the block, at @place */
static INLINE INT32 read_stack(const scsp_t *chip, int done, int number, unsigned place)
{
   /* Output number @last is the newest one that is there. The samples start with those before
    * the block, and are even when they are. */
   const UINT32 odd  = chip->samples & 1;
   const UINT32 last = (4 + odd + (UINT32)done) * SCSP_SLOTS + (UINT32)number - 5;
   const UINT32 from = last - ((last - (last + 5 + place)) & 63);
   const int slot    = from & 31;

   if (chip->slots[slot].stack_inhibit)
      return chip->stack[from & 63];
   return chip->made[slot][(from >> 5) - odd];
}

/* The slots of @group one after the other for each sample. Those that modulate them have been
 * run already, if they are not in it. With all of them there is the noise, too, which makes a
 * step for each. */
static void run_slots_together(scsp_t *chip, UINT32 group, int count)
{
   const bool with_noise = group == 0xFFFFFFFF;
   UINT32 noise          = 0;
   int done, i, k;

   if (with_noise)
   {
      catch_up_noise(chip);
      noise = chip->noise;
   }

   for (done = 0; done < count; done++)
   {
      const UINT32 now   = chip->samples + (UINT32)done;
      const bool execute = done == 0 && chip->key_execute;

      for (i = 0; i < SCSP_SLOTS; i++)
      {
         scsp_slot_t *slot = &chip->slots[i];

         if (!(group >> i & 1))
            continue;
         slot->playing &= slot->level < NO_ACCESS || slot->bypass;
         if (!IS_SILENT(slot) || (execute && slot->key))
         {
            run_envelope(slot, now);
            if (execute)
               key_slot(slot);
         }
         run_loop(slot);
      }
      for (i = 0; i < SCSP_SLOTS; i++)
      {
         scsp_slot_t *slot = &chip->slots[i];
         UINT32 shown      = 0;
         INT32 sample;

         if (!(group >> i & 1))
            continue;
         sample = (INT16)((slot->source == 1 ? noise << 8 : 0) ^ slot->invert);

         if (slot->playing)
         {
            const UINT32 turn       = slot->backward ? 0xFFFFFFFF : 0;
            const UINT32 at         = (UINT16)(slot->address ^ turn);
            const scsp_slot_t *next = &chip->slots[(i + 1) & 31];
            UINT32 part             = ((slot->phase ^ turn) >> 8) & 0x3F;
            UINT32 other            = ((next->phase >> 8) ^ (next->backward ? 0x3F : 0)) & 0x3F;
            UINT32 modulation       = 0;

            shown = at;
            if (slot->mod_level > 4)
            {
               modulation  = (UINT32)(read_stack(chip, done, i, slot->mod_x) + read_stack(chip, done, i, slot->mod_y));
               modulation  = ((modulation << 6) >> (16 - slot->mod_level)) & ~1u;
            }
            /* The second sample goes by where the next slot is */
            part  += modulation;
            other += modulation;
            if (slot->source == 0)
            {
               const INT32 a = read_wave(chip, slot, (UINT32)SIGN(11, part >> 6) + at);
               const INT32 b = read_wave(chip, slot, (UINT32)SIGN(11, other >> 6) + ((at + 1) & 0xFFFF));
               sample = (a * (INT32)(0x40 - (part & 0x3F)) + b * (INT32)(part & 0x3F)) >> 6;
            }
            advance(slot, FREQUENCY(slot, get_plfo(slot, noise)));
         }
         run_lfo(slot);
         if (with_noise)
            noise = STEP_NOISE(noise);
         if (!slot->direct)
            sample = attenuate(sample, ENVELOPE(slot) + slot->total_level + get_alfo(slot, noise));
         chip->made[i][4 + done] = (INT16)sample;
         if (chip->monitor_slot == i)
            chip->monitor = (UINT16)((shown >> 12) << 7 | slot->state << 5 | ENVELOPE(slot) >> 5);
      }
   }
   if (with_noise)
      chip->noise = noise;
   for (i = 0; i < SCSP_SLOTS; i++)
   {
      const INT16 *samples = chip->made[i] + 4;

      if (!(group >> i & 1))
         continue;
      mix_slot(chip, i, samples, count, chip->queue.count);
      for (k = MAX(0, count - 4); k < count; k++)
         chip->history[(chip->samples + (UINT32)k) & 3][i] = samples[k];
   }
}

/* Slots that have to be run together, for each sample. For noise these are all. One that is
 * modulated needs the phase of the next one as well. */
static UINT32 find_group(const scsp_t *chip)
{
   UINT32 group = 0;
   int i;

   for (i = 0; i < SCSP_SLOTS; i++)
   {
      const scsp_slot_t *slot = &chip->slots[i];

      if (chip->asleep >> i & 1)
         continue;
      if (slot->source == 1)
         return 0xFFFFFFFF;
      if (IS_SILENT(slot) && !(chip->key_execute && slot->key))
         continue;
      if ((slot->alfo_level && slot->alfo_wave == 3) || (slot->plfo_level && slot->plfo_wave == 3))
         return 0xFFFFFFFF;
      if (slot->mod_level > 4)
         group |= (UINT32)1 << i | (UINT32)1 << ((i + 1) & 31);
   }
   return group & ~chip->asleep;
}


/*
 * The chip
 */

static void run_timers(scsp_t *chip, int count)
{
   int i;

   for (i = 0; i < 3; i++)
   {
      const UINT32 mask = (1u << chip->timers[i].control) - 1;
      UINT32 next       = (0u - chip->samples) & mask;

      for (; next < (UINT32)count; next += mask + 1)
      {
         if (chip->timers[i].reload >= 0)
         {
            chip->timers[i].count  = (UINT8)chip->timers[i].reload;
            chip->timers[i].reload = -1;
         }
         else
            chip->timers[i].count++;
         if (chip->timers[i].count == 0xFF)
            raise(chip, (UINT16)(IRQ_TIMER << i));
      }
   }
   raise(chip, IRQ_SAMPLE);
   update_irq(chip);
}

/*
 * The plan of a program
 *
 * Most of what a program does in a sample does not depend on that sample's other results, or
 * only on earlier ones. So each part of it can be done for many samples at once, one part
 * after the other, instead of all parts for one sample after the other. A part makes a stream,
 * the values of something in each of the samples. What it reads of other streams may be some
 * samples back: of TEMP, which is written at an address that goes down with every sample, it
 * is known from the addresses which step has written it and how long ago. A filter that has
 * its last outputs as inputs is a part of its own, which goes from sample to sample. If the
 * program gets back what it wrote to the RAM a few samples before, the parts in between are
 * done for as many samples at a time.
 *
 * The sums are kept with 32 bits, of which the lower 26 are the same in any order.
 */

enum
{
   PART_SUM,            /* to = other (0 for none) + terms */
   PART_RECUR,          /* other += terms, to = other held, a sample after the other */
   PART_HOLD,           /* to = from held */
   PART_READ,           /* to = RAM at MADRS a + b */
   PART_WRITE,          /* RAM at MADRS a + b = from */
   PART_EFFECT,         /* EFREG a, heard */
   PART_INPUT,          /* to = MIXS a */
   PART_FIXED,          /* to = MEMS a, which only the 68K writes, or EXTS a - 32 */
   PART_KEEP_MEMS,      /* the last value goes to MEMS a */
   PART_KEEP_READ,      /* and to where the program finds it otherwise */
   PART_KEEP_SUM,
   PART_KEEP_INPUTS
};

/* The number of streams, one for each step that makes one and for the others */
#define STREAM_SUM(step)   (step)
#define STREAM_HELD(step)  (128 + (step))
#define STREAM_READ(step)  (256 + (step))
#define STREAM_INPUT(n)    (384 + (n))
#define STREAM_FIXED(n)    (400 + (n))
#define STREAMS            434
#define NO_STREAM          0xFFFF
#define LAST_SUM           0xFFFE   /* until it is known which one that is */

#define PLAN_NODES         320
#define PLAN_TERM_ONE      68       /* the factor 1 */

typedef struct
{
   UINT8 code, mode, a, b;
   UINT8 first, count;              /* terms */
   UINT8 back;                      /* how many samples @from is back */
   UINT8 done, in_loop;
   UINT16 to, from;
   UINT16 feedback;                 /* of a filter: the stream that it is held in */
} plan_node_t;

/* To make one. Only the thread of the sound does that. */
static struct
{
   scsp_step_t steps[128];
   bool used[128];
   UINT16 sum_at[128];              /* the stream that has the sum after a step */
   plan_node_t nodes[PLAN_NODES];
   UINT16 order[PLAN_NODES];
   int num_nodes;
   struct { UINT16 stream; UINT8 back, y; } terms[SCSP_PLAN_TERMS];
   int num_terms;
   UINT16 maker[STREAMS];           /* node, NO_STREAM for none yet */
   UINT8 back[STREAMS];             /* the farthest that something looks */
   UINT16 last[STREAMS];            /* the place in the order of the last one to do so */
   UINT16 at[STREAMS];              /* in the arena */
   bool stays[STREAMS];
   bool taken[STREAMS];             /* it is held, nothing can be added to it */
   struct { UINT16 stream; UINT8 back, from; } fills[128];   /* what is before the first sample */
   int num_fills;
   int loop_first, loop_end;        /* of the parts that are done for @loop_step samples in turn */
   int loop_step;
} planner;

#define FILL_READ_VALUE    32
#define FILL_SUM           33

static plan_node_t *add_node(int code, unsigned to)
{
   plan_node_t *node = &planner.nodes[planner.num_nodes];

   if (planner.num_nodes == PLAN_NODES)
      return NULL;
   memset(node, 0, sizeof(*node));
   node->code  = (UINT8)code;
   node->to    = (UINT16)to;
   node->from     = NO_STREAM;
   node->feedback = NO_STREAM;
   node->first = (UINT8)planner.num_terms;
   if (to != NO_STREAM)
      planner.maker[to] = (UINT16)planner.num_nodes;
   planner.num_nodes++;
   return node;
}

static bool add_fill(unsigned stream, int back, int from)
{
   if (planner.num_fills == (int)(sizeof(planner.fills) / sizeof(planner.fills[0])))
      return false;
   planner.fills[planner.num_fills].stream = (UINT16)stream;
   planner.fills[planner.num_fills].back   = (UINT8)back;
   planner.fills[planner.num_fills].from   = (UINT8)from;
   planner.num_fills++;
   return true;
}

static void look_back(unsigned stream, int back)
{
   if (back > planner.back[stream])
      planner.back[stream] = (UINT8)back;
}

/* Which stream has what a step reads of TEMP, and how far back */
static unsigned find_temp(int step, int address, int *back)
{
   unsigned found = NO_STREAM;
   int i;

   *back = 256;
   for (i = 0; i < 128; i++)
   {
      int ago;

      if (!(planner.steps[i].flags & DSP_TWT))
         continue;
      ago = (address - planner.steps[i].twa) & 127;
      if (ago == 0 && i >= step)
         ago = 128;
      if (ago <= *back)          /* the later step of two */
      {
         *back = ago;
         found = STREAM_HELD(i);
      }
   }
   if (found != NO_STREAM)
      look_back(found, *back);
   return found;
}

/* The same for MEMS, which get what was read from the RAM before */
static unsigned find_mems(int step, int number, int *back)
{
   int i, writer = -1, reader = -1, ago = 0, read_ago = 0;

   *back = 0;
   for (i = 0; i < 128; i++)
      if ((planner.steps[i].flags & DSP_IWT) && planner.steps[i].iwa == number && (writer < 0 || i < step || writer >= step))
         writer = i;
   if (writer < 0)
   {
      if (planner.maker[STREAM_FIXED(number)] == NO_STREAM)
      {
         plan_node_t *node = add_node(PART_FIXED, STREAM_FIXED(number));
         if (!node)
            return NO_STREAM;
         node->a = (UINT8)number;
      }
      return STREAM_FIXED(number);
   }
   ago = writer >= step;
   /* A read gives its value in the next step, after that has written to MEMS */
   for (i = 0; i < 128; i++)
      if ((planner.steps[i].flags & DSP_MRT) && (reader < 0 || i + 1 < writer || reader + 1 >= writer))
         reader = i;
   if (reader < 0)
      return NO_STREAM;
   read_ago = reader + 1 >= writer;
   *back    = ago + read_ago;
   look_back(STREAM_READ(reader), *back);
   if (ago && !add_fill(STREAM_READ(reader), *back, number))
      return NO_STREAM;
   if (read_ago && !add_fill(STREAM_READ(reader), 1, FILL_READ_VALUE))
      return NO_STREAM;
   return STREAM_READ(reader);
}

static unsigned find_input(int step, int address, int *back)
{
   *back = 0;
   if (address < 0x20)
      return find_mems(step, address, back);
   if (address < 0x30)
   {
      const unsigned stream = STREAM_INPUT(address & 15);
      if (planner.maker[stream] == NO_STREAM)
      {
         plan_node_t *node = add_node(PART_INPUT, stream);
         if (!node)
            return NO_STREAM;
         node->a = (UINT8)(address & 15);
      }
      return stream;
   }
   else
   {
      const unsigned stream = STREAM_FIXED(32 + (address & 1));
      if (planner.maker[stream] == NO_STREAM)
      {
         plan_node_t *node = add_node(PART_FIXED, stream);
         if (!node)
            return NO_STREAM;
         node->a = (UINT8)(32 + (address & 1));
      }
      return stream;
   }
}

static bool add_term(plan_node_t *node, unsigned stream, int back, int y)
{
   if (stream == NO_STREAM || planner.num_terms == SCSP_PLAN_TERMS)
      return false;
   planner.terms[planner.num_terms].stream = (UINT16)stream;
   planner.terms[planner.num_terms].back   = (UINT8)back;
   planner.terms[planner.num_terms].y      = (UINT8)y;
   planner.num_terms++;
   node->count++;
   return true;
}

/* The sums, the streams that they are held in and where those go. The terms of a sum have to
 * be next to each other, so it is made in one go. */
static bool add_nodes(scsp_t *chip)
{
   int i, k, back;

   for (i = 0; i < 128; i++)
   {
      const scsp_step_t *step = &planner.steps[i];
      const UINT32 flags      = step->flags;
      plan_node_t *node;
      unsigned from;

      if (USES_SHIFTED(flags))
      {
         from = i ? planner.sum_at[i - 1] : LAST_SUM;
         if (!(node = add_node(PART_HOLD, STREAM_HELD(i))))
            return false;
         node->mode = (UINT8)(flags >> 7 & 3);        /* SCSP_HOLD and so on */
         node->from = (UINT16)from;
         node->back = (UINT8)(i == 0);
         if (i)
            planner.taken[from] = true;
         if (flags & DSP_MWT)
         {
            if (!(node = add_node(PART_WRITE, NO_STREAM)))
               return false;
            node->mode = (flags & DSP_NOFL) != 0;
            node->a    = step->masa;
            node->b    = (UINT8)(flags & DSP_NXADR);
            node->from = STREAM_HELD(i);
         }
         if (flags & DSP_EWT)
         {
            for (k = i + 1; k < 128; k++)
               if ((planner.steps[k].flags & DSP_EWT) && planner.steps[k].ewa == step->ewa)
                  break;
            if (k == 128)
            {
               if (!(node = add_node(PART_EFFECT, NO_STREAM)))
                  return false;
               node->a    = step->ewa;
               node->from = STREAM_HELD(i);
            }
         }
      }
      if (flags & DSP_MRT)
      {
         if (!(node = add_node(PART_READ, STREAM_READ(i))))
            return false;
         node->mode = (flags & DSP_NOFL) != 0;
         node->a    = step->masa;
         node->b    = (UINT8)(flags & DSP_NXADR);
      }

      if (!planner.used[i])
         continue;
      if (ADDS_SUM(flags) && i > 0)
      {
         const int y = step->ysel == 1 ? step->cra : 64 + step->ysel;
         if (y >= 64 && !chip->dsp.factors[y])
         {
            planner.sum_at[i] = planner.sum_at[i - 1];
            continue;
         }
         if (!USES_SHIFTED(flags) && !planner.taken[planner.sum_at[i - 1]])
         {
            planner.sum_at[i] = planner.sum_at[i - 1];
            continue;               /* a term of it, see below */
         }
      }
      planner.sum_at[i] = STREAM_SUM(i);
   }

   /* The steps from one that starts a sum to the last one that adds to it. What they read may
    * need nodes, too, so the terms are found first. */
   for (i = 0; i < 128; i++)
   {
      const UINT32 flags = planner.steps[i].flags;
      const int first    = planner.num_terms;
      plan_node_t found;
      plan_node_t *node;

      if (!planner.used[i] || planner.sum_at[i] != STREAM_SUM(i))
         continue;
      memset(&found, 0, sizeof(found));
      found.from = NO_STREAM;
      if (ADDS_SUM(flags))
      {
         found.from = i ? planner.sum_at[i - 1] : planner.sum_at[127];
         found.back = (UINT8)(i == 0);
      }
      else if (ADDS_TEMP(flags))
      {
         found.from = (UINT16)find_temp(i, planner.steps[i].tra, &back);
         found.back = (UINT8)back;
         if (found.from == NO_STREAM)
            return false;
      }
      for (k = i; k < 128 && planner.used[k] && planner.sum_at[k] == STREAM_SUM(i); k++)
      {
         const scsp_step_t *step = &planner.steps[k];
         const int y             = step->ysel == 1 ? step->cra : 64 + step->ysel;
         unsigned stream;

         if (y >= 64 && !chip->dsp.factors[y])
            continue;
         stream = step->flags & DSP_XSEL ? find_input(k, step->ira, &back) : find_temp(k, step->tra, &back);
         if (!add_term(&found, stream, back, y))
            return false;
      }
      if (!(node = add_node(PART_SUM, STREAM_SUM(i))))
         return false;
      node->from  = found.from;
      node->back  = found.back;
      node->first = (UINT8)first;
      node->count = found.count;
   }

   /* The first step may have had the last sum of the sample before */
   for (i = 0; i < planner.num_nodes; i++)
   {
      plan_node_t *node = &planner.nodes[i];

      if (node->from == LAST_SUM)
         node->from = planner.sum_at[127];
      if (node->from == planner.sum_at[127] && node->back && !planner.back[node->from])
      {
         look_back(node->from, 1);
         if (!add_fill(node->from, 1, FILL_SUM))
            return false;
      }
   }
   return true;
}

/* The state that the program leaves */
static bool add_keepers(void)
{
   plan_node_t *node;
   int i, k, back, reader = -1;

   if (!(node = add_node(PART_KEEP_SUM, NO_STREAM)))
      return false;
   node->from = planner.sum_at[127];
   for (i = 0; i < 128; i++)
      if (planner.steps[i].flags & DSP_MRT)
         reader = i;
   if (reader >= 0)
   {
      if (!(node = add_node(PART_KEEP_READ, NO_STREAM)))
         return false;
      node->from = STREAM_READ(reader);
   }
   for (i = 0; i < 32; i++)
   {
      for (k = 0; k < 128; k++)
         if ((planner.steps[k].flags & DSP_IWT) && planner.steps[k].iwa == i)
            break;
      if (k == 128)
         continue;
      k = (int)find_mems(128, i, &back);
      if (k == NO_STREAM || !(node = add_node(PART_KEEP_MEMS, NO_STREAM)))
         return false;
      node->a    = (UINT8)i;
      node->from = (UINT16)k;
      node->back = (UINT8)back;
   }
   for (i = 127; i >= 0 && !(planner.steps[i].flags & DSP_INPUT); i--);
   if (i >= 0)
   {
      k = (int)find_input(i, planner.steps[i].ira, &back);
      if (k == NO_STREAM || !(node = add_node(PART_KEEP_INPUTS, NO_STREAM)))
         return false;
      node->from = (UINT16)k;
      node->back = (UINT8)back;
   }
   return true;
}

/* How many samples after @first the RAM access of @second gets to the same address. The
 * addresses go down: the higher one gets there later. */
static UINT32 later_by(const scsp_t *chip, const plan_node_t *first, const plan_node_t *second)
{
   const UINT32 mask = (0x2000u << chip->ring_length) - 1;
   return ((UINT32)chip->dsp.madrs[second->a] + second->b - chip->dsp.madrs[first->a] - first->b) & mask;
}

#define IS_ACCESS(node)    ((node)->code == PART_READ || (node)->code == PART_WRITE)

/* Whether @first has to be done before @second, in a block of @samples. Nodes are in the
 * order of the steps. */
static bool in_order(const scsp_t *chip, const plan_node_t *first, const plan_node_t *second, UINT32 samples)
{
   UINT32 later;

   if (!IS_ACCESS(first) || !IS_ACCESS(second) || (first->code == PART_READ && second->code == PART_READ))
      return false;
   later = later_by(chip, first, second);
   return later ? later < samples : first < second;
}

static bool is_done(unsigned stream)
{
   return planner.maker[stream] != NO_STREAM && planner.nodes[planner.maker[stream]].done;
}

/* The stream that a sum needs of itself, if it is one that is held of it at once */
static unsigned find_feedback(const plan_node_t *node)
{
   unsigned found = NO_STREAM;
   int i;

   for (i = -1; i < node->count; i++)
   {
      const unsigned stream = i < 0 ? node->from : planner.terms[node->first + i].stream;
      const plan_node_t *maker;

      if (stream == NO_STREAM || planner.maker[stream] == NO_STREAM)
         continue;
      maker = &planner.nodes[planner.maker[stream]];
      if (maker->code == PART_HOLD && maker->from == node->to && !maker->back)
      {
         if (found != NO_STREAM && found != stream)
            return NO_STREAM;
         found = stream;
      }
   }
   return found;
}

static bool can_run(const scsp_t *chip, const plan_node_t *node, unsigned feedback, UINT32 samples)
{
   int i;

   if (node->from != NO_STREAM && node->from != feedback && !is_done(node->from))
      return false;
   for (i = 0; i < node->count; i++)
      if (planner.terms[node->first + i].stream != feedback && !is_done(planner.terms[node->first + i].stream))
         return false;
   if (IS_ACCESS(node))
      for (i = 0; i < planner.num_nodes; i++)
         if (&planner.nodes[i] != node && !planner.nodes[i].done && in_order(chip, &planner.nodes[i], node, samples))
            return false;
   return true;
}

static void place_node(plan_node_t *node, int place)
{
   int k;

   node->done           = 1;
   planner.order[place] = (UINT16)(node - planner.nodes);
   if (node->from != NO_STREAM)
      planner.last[node->from] = (UINT16)place;
   for (k = 0; k < node->count; k++)
      planner.last[planner.terms[node->first + k].stream] = (UINT16)place;
}

/* Adds to the order the nodes that have what they need: all, or those of the loop only.
 * Filters come when there is nothing else, for more of them to be next to each other. */
static int sort_nodes(const scsp_t *chip, int sorted, bool in_loop, UINT32 samples)
{
   plan_node_t *filters[16];
   int i;

   for (;;)
   {
      const int before = sorted;
      int num_filters  = 0;

      for (i = 0; i < planner.num_nodes; i++)
      {
         plan_node_t *node = &planner.nodes[i];
         unsigned feedback = NO_STREAM;

         if (node->done || (in_loop && !node->in_loop))
            continue;
         if (node->code == PART_SUM)
            feedback = find_feedback(node);
         if (!can_run(chip, node, feedback, samples))
            continue;
         if (feedback == NO_STREAM)
            place_node(node, sorted++);
         else if (num_filters < 16)
         {
            node->feedback         = (UINT16)feedback;
            filters[num_filters++] = node;
         }
      }
      if (sorted != before)
         continue;
      if (!num_filters)
         return sorted;
      /* The sums without what they get back, and then the other halves */
      for (i = 0; i < num_filters; i++)
         place_node(filters[i], sorted++);
      for (i = 0; i < num_filters; i++)
      {
         plan_node_t *held = &planner.nodes[planner.maker[filters[i]->feedback]];

         held->code = PART_RECUR;
         place_node(held, sorted++);
      }
   }
}

static bool needs(const scsp_t *chip, const plan_node_t *node, const plan_node_t *other)
{
   int i;

   if (other->to != NO_STREAM && (node->code != PART_SUM || find_feedback(node) != other->to))
   {
      if (node->from == other->to)
         return true;
      for (i = 0; i < node->count; i++)
         if (planner.terms[node->first + i].stream == other->to)
            return true;
   }
   return in_order(chip, other, node, SCSP_MAX_BLOCK);
}

/* Of the nodes that are left, those that none of the others needs come after the loop */
static void find_loop(const scsp_t *chip)
{
   bool found;
   int i, k;

   for (i = 0; i < planner.num_nodes; i++)
      planner.nodes[i].in_loop = !planner.nodes[i].done;
   do
   {
      found = false;
      for (i = 0; i < planner.num_nodes; i++)
      {
         if (!planner.nodes[i].in_loop)
            continue;
         for (k = 0; k < planner.num_nodes; k++)
            if (k != i && planner.nodes[k].in_loop && needs(chip, &planner.nodes[k], &planner.nodes[i]))
               break;
         if (k == planner.num_nodes)
         {
            planner.nodes[i].in_loop = 0;
            found                    = true;
         }
      }
   } while (found);
}

/* An order in which each part has what it needs. There may be none, if a program goes round
 * in another way than through a filter or the RAM. */
static bool order_nodes(const scsp_t *chip)
{
   UINT32 step = SCSP_MAX_BLOCK;
   int sorted  = sort_nodes(chip, 0, false, SCSP_MAX_BLOCK);
   int i, k;

   if (sorted == planner.num_nodes)
      return true;
   find_loop(chip);
   for (i = 0; i < planner.num_nodes; i++)
      for (k = 0; k < planner.num_nodes; k++)
      {
         const plan_node_t *a = &planner.nodes[i];
         const plan_node_t *b = &planner.nodes[k];

         if (a->in_loop && b->in_loop && a != b && in_order(chip, a, b, SCSP_MAX_BLOCK) && later_by(chip, a, b))
            step = MIN(step, later_by(chip, a, b));
      }
   if (step < 2 || step == SCSP_MAX_BLOCK)
      return false;
   planner.loop_first = sorted;
   sorted             = sort_nodes(chip, sorted, true, step);
   planner.loop_end   = sorted;
   planner.loop_step  = (int)step;
   for (i = 0; i < planner.num_nodes; i++)
      if (planner.nodes[i].in_loop && !planner.nodes[i].done)
         return false;
   /* What is there in the loop is there in each turn of it */
   for (i = 0; i < planner.num_nodes; i++)
   {
      const plan_node_t *node = &planner.nodes[i];

      if (!node->in_loop)
         continue;
      if (node->to != NO_STREAM)
         planner.stays[node->to] = true;
      if (node->from != NO_STREAM)
         planner.stays[node->from] = true;
      for (k = 0; k < node->count; k++)
         planner.stays[planner.terms[node->first + k].stream] = true;
   }
   return sort_nodes(chip, sorted, false, SCSP_MAX_BLOCK) == planner.num_nodes;
}

/* A vector may go beyond the end */
#define PLAN_ROW  (SCSP_MAX_BLOCK + SCSP_VECTOR)

/* Places for the streams. Those that nothing looks at later have it again for others. */
static bool place_streams(void)
{
   UINT16 rows[64];
   int num_free = 0, i, k;
   UINT32 end   = 0;

   for (i = 0; i < planner.num_nodes; i++)
   {
      const plan_node_t *node = &planner.nodes[planner.order[i]];

      if (node->to != NO_STREAM)
      {
         planner.stays[node->to] |= planner.back[node->to] != 0;
         if (!planner.stays[node->to] && num_free)
            planner.at[node->to] = rows[--num_free];
         else
         {
            end                 += (planner.back[node->to] + SCSP_VECTOR - 1u) & ~(SCSP_VECTOR - 1u);
            planner.at[node->to] = (UINT16)end;
            end                 += PLAN_ROW;
            if (end > SCSP_PLAN_ARENA)
               return false;
         }
      }
      for (k = 0; k < STREAMS && num_free < 64; k++)
         if (planner.maker[k] != NO_STREAM && !planner.stays[k] && planner.at[k] != NO_STREAM && planner.last[k] == i)
         {
            rows[num_free++] = planner.at[k];
            planner.last[k]  = NO_STREAM;
         }
   }
   return true;
}

static void emit_terms(scsp_t *chip, scsp_part_t *part, const plan_node_t *node, unsigned feedback, bool of_it, int *num_terms)
{
   int i;

   part->first = (UINT8)*num_terms;
   if (of_it && node->from == feedback)
   {
      chip->dsp.terms[*num_terms].x     = (UINT16)(planner.at[feedback] - node->back);
      chip->dsp.terms[(*num_terms)++].y = PLAN_TERM_ONE;
   }
   for (i = 0; i < node->count; i++)
   {
      const unsigned stream = planner.terms[node->first + i].stream;
      if ((stream == feedback) != of_it)
         continue;
      chip->dsp.terms[*num_terms].x     = (UINT16)(planner.at[stream] - planner.terms[node->first + i].back);
      chip->dsp.terms[(*num_terms)++].y = planner.terms[node->first + i].y;
   }
   part->count = (UINT8)(*num_terms - part->first);
}

/* What the plan starts with and what is left of TEMP */
static void add_edges(scsp_t *chip)
{
   int i, k;

   chip->dsp.num_fills = planner.num_fills;
   for (i = 0; i < planner.num_fills; i++)
   {
      chip->dsp.fills[i].to   = (UINT16)(planner.at[planner.fills[i].stream] - planner.fills[i].back);
      chip->dsp.fills[i].from = planner.fills[i].from;
   }
   /* By the address: that is the order in which they get to one of TEMP */
   chip->dsp.num_temps = 0;
   for (k = 0; k < 128; k++)
      for (i = 0; i < 128; i++)
         if ((planner.steps[i].flags & DSP_TWT) && planner.steps[i].twa == k)
         {
            chip->dsp.temps[chip->dsp.num_temps].at      = planner.at[STREAM_HELD(i)];
            chip->dsp.temps[chip->dsp.num_temps].address = (UINT8)k;
            chip->dsp.temps[chip->dsp.num_temps++].back  = planner.back[STREAM_HELD(i)];
         }
}

static bool make_plan(scsp_t *chip)
{
   const UINT32 ring = (0x2000u << chip->ring_length) + ((UINT32)chip->ring_base << 12);
   scsp_part_t *part = chip->dsp.parts;
   int num_terms     = 0;
   int i;

   if (!chip->dsp.translated || ring > RAM_MASK + 1)
      return false;
   memset(&planner, 0, sizeof(planner));
   memset(planner.maker, 0xFF, sizeof(planner.maker));
   memset(planner.at, 0xFF, sizeof(planner.at));
   chip->dsp.factors[PLAN_TERM_ONE] = 0x1000;
   for (i = 0; i < 128; i++)
   {
      decode_step(&chip->dsp.program[i * 4], &planner.steps[i]);
      if ((planner.steps[i].flags & (DSP_MRT | DSP_MWT)) && (planner.steps[i].flags & DSP_TABLE))
         return false;
   }
   planner.used[127] = true;
   for (i = 126; i >= 0; i--)
      planner.used[i] = USES_SHIFTED(planner.steps[i + 1].flags)
            || (ADDS_SUM(planner.steps[i + 1].flags) && planner.used[i + 1]);
   if (!add_nodes(chip) || !add_keepers() || !order_nodes(chip))
      return false;
   for (i = 0; i < 128; i++)
      if (planner.steps[i].flags & DSP_TWT)
         planner.stays[STREAM_HELD(i)] = true;
   if (!place_streams() || planner.num_nodes > SCSP_PLAN_PARTS)
      return false;

   for (i = 0; i < planner.num_nodes; i++, part++)
   {
      const plan_node_t *node = &planner.nodes[planner.order[i]];

      part->code  = node->code;
      part->mode  = node->mode;
      part->a     = node->a;
      part->b     = node->b;
      part->count = 0;
      part->to    = node->to == NO_STREAM ? 0 : planner.at[node->to];
      part->from  = node->from == NO_STREAM ? NO_STREAM : (UINT16)(planner.at[node->from] - node->back);
      if (node->code == PART_SUM)
      {
         part->other = node->feedback != NO_STREAM && node->from == node->feedback ? NO_STREAM : part->from;
         emit_terms(chip, part, node, node->feedback, false, &num_terms);
      }
      else if (node->code == PART_RECUR)
      {
         const plan_node_t *sum = &planner.nodes[planner.maker[node->from]];
         int k;

         part->other = planner.at[sum->to];
         emit_terms(chip, part, sum, node->to, true, &num_terms);
         /* Nearly all of them have their last one or two outputs */
         part->a     = part->count <= 2;
         for (k = 0; k < part->count; k++)
         {
            const int back = part->to - chip->dsp.terms[part->first + k].x;
            /* Each product is rounded for itself: there can be one of each */
            if ((back != 1 && back != 2) || (k && chip->dsp.terms[part->first].x == chip->dsp.terms[part->first + 1].x))
               part->a = 0;
         }
         /* Of two that do not wait for each other */
         if (i > 0 && part[-1].code == PART_RECUR && !part[-1].b && part[-1].a && part->a && i != planner.loop_first
               && i != planner.loop_end)
            part[-1].b = 1;
      }
   }
   chip->dsp.num_parts  = planner.num_nodes;
   chip->dsp.loop_first = planner.loop_first;
   chip->dsp.loop_end   = planner.loop_end;
   chip->dsp.loop_step  = planner.loop_step;
   add_edges(chip);
   return true;
}

/* Where the largest vectors do not go from one line of the cache to another */
#define ARENA(chip)  ((INT32 *)(((size_t)(chip)->dsp.arena + 31) & ~(size_t)31))

/* From 26 bits to 24, see scsp_kernels_t */
static INLINE INT32 hold_sum(UINT32 sum, int mode)
{
   INT32 value;

   if (mode >= SCSP_WRAP_DOUBLE)
      return mode == SCSP_WRAP ? SIGN(24, sum) : SIGN(24, sum << 1);
   value = SIGN(26, sum) * (1 + mode);
   return HOLD(value);
}

/* A filter: what it has made is what it needs next */
static void run_recursion(UINT32 *sum, INT32 *held, int mode, const scsp_term_t *terms, int num_terms, int count)
{
   int i, k;

   for (i = 0; i < count; i++)
   {
      UINT32 total = sum[i];

      for (k = 0; k < num_terms; k++)
         total += PRODUCT(terms[k].y, terms[k].x[i]);
      sum[i]  = total;
      held[i] = hold_sum(total, mode);
   }
}

typedef struct
{
   UINT32 *sum;
   INT32 *held;
   INT32 y1, y2;     /* the factors of the last output and of that before */
   int mode;
} filter_t;

/* The same for one that has only these two */
static INLINE void run_filter(const filter_t *f, int count, int mode)
{
   const INT32 y1 = f->y1;
   const INT32 y2 = f->y2;
   INT32 last     = f->held[-1];
   INT32 before   = f->held[-2];
   int i;

   for (i = 0; i < count; i++)
   {
      const UINT32 total = f->sum[i] + PRODUCT(y2, before) + PRODUCT(y1, last);

      before     = last;
      last       = hold_sum(total, mode);
      f->sum[i]  = total;
      f->held[i] = last;
   }
}

/* and for two at once, which takes hardly longer: most of the time of one is spent waiting */
static INLINE void run_two_filters(const filter_t *f, const filter_t *g, int count, int mode)
{
   const INT32 fy1 = f->y1, fy2 = f->y2, gy1 = g->y1, gy2 = g->y2;
   UINT32 *fsum    = f->sum;
   UINT32 *gsum    = g->sum;
   INT32 *fheld    = f->held;
   INT32 *gheld    = g->held;
   INT32 flast     = fheld[-1], fbefore = fheld[-2];
   INT32 glast     = gheld[-1], gbefore = gheld[-2];
   int i;

   for (i = 0; i < count; i++)
   {
      const UINT32 ftotal = fsum[i] + PRODUCT(fy2, fbefore) + PRODUCT(fy1, flast);
      const UINT32 gtotal = gsum[i] + PRODUCT(gy2, gbefore) + PRODUCT(gy1, glast);

      fbefore  = flast;
      gbefore  = glast;
      flast    = hold_sum(ftotal, mode);
      glast    = hold_sum(gtotal, mode);
      fsum[i]  = ftotal;
      gsum[i]  = gtotal;
      fheld[i] = flast;
      gheld[i] = glast;
   }
}

static void get_filter(const scsp_t *chip, const scsp_part_t *part, INT32 *arena, filter_t *f)
{
   int i;

   f->sum  = (UINT32 *)arena + part->other;
   f->held = arena + part->to;
   f->y1   = 0;
   f->y2   = 0;
   f->mode = part->mode;
   for (i = part->first; i < part->first + part->count; i++)
      if (part->to - chip->dsp.terms[i].x == 1)
         f->y1 = chip->dsp.factors[chip->dsp.terms[i].y];
      else
         f->y2 = chip->dsp.factors[chip->dsp.terms[i].y];
}

/* Does the parts @first to @last for @count samples from number @origin on. Inputs, what does
 * not change and what is kept are only done for the whole block. */
static void run_parts(scsp_t *chip, int first, int last, int origin, int count)
{
   const scsp_kernels_t *kernels = chip->kernels;
   const scsp_part_t *part       = chip->dsp.parts + first;
   const scsp_part_t *end        = chip->dsp.parts + last;
   const UINT32 ring_mask        = (0x2000u << chip->ring_length) - 1;
   UINT16 *ring                  = chip->ram + ((UINT32)chip->ring_base << 12);
   const UINT32 dec              = (UINT32)chip->dsp.dec - (UINT32)origin;
   INT32 *arena                  = ARENA(chip) + origin;
   scsp_term_t terms[128];
   UINT16 raw[SCSP_MAX_BLOCK + SCSP_VECTOR];
   int i;

   for (; part < end; part++)
   {
      INT32 *to         = arena + part->to;
      const INT32 *from = part->from == NO_STREAM ? NULL : arena + part->from;

      switch (part->code)
      {
         case PART_RECUR:
            if (part->a)
            {
               filter_t f, g;

               get_filter(chip, part, arena, &f);
               if (part->b)
               {
                  part++;
                  get_filter(chip, part, arena, &g);
                  if (f.mode == g.mode)
                  {
                     if (f.mode == SCSP_HOLD)
                        run_two_filters(&f, &g, count, SCSP_HOLD);
                     else
                        run_two_filters(&f, &g, count, f.mode);
                     break;
                  }
                  run_filter(&g, count, g.mode);
               }
               if (f.mode == SCSP_HOLD)
                  run_filter(&f, count, SCSP_HOLD);
               else
                  run_filter(&f, count, f.mode);
               break;
            }
            /* fall through */
         case PART_SUM:
            for (i = 0; i < part->count; i++)
            {
               terms[i].x = arena + chip->dsp.terms[part->first + i].x;
               terms[i].y = chip->dsp.factors[chip->dsp.terms[part->first + i].y];
            }
            if (part->code == PART_SUM)
               kernels->sum((UINT32 *)to, part->other == NO_STREAM ? NULL : arena + part->other, terms, part->count, count);
            else
               run_recursion((UINT32 *)arena + part->other, to, part->mode, terms, part->count, count);
            break;
         case PART_HOLD:
            kernels->hold(to, (const UINT32 *)from, part->mode, count);
            break;
         case PART_READ:
         case PART_WRITE:
         {
            UINT32 at = (chip->dsp.madrs[part->a] + part->b + dec) & ring_mask;

            if (part->code == PART_READ)
            {
               for (i = 0; i < count; at = ring_mask)
               {
                  const int until = MIN(count, i + (int)at + 1);
                  for (; i < until; i++)
                     raw[i] = ring[at--];
               }
               if (!part->mode)
                  kernels->unpack(to, raw, count);
               else
                  for (i = 0; i < count; i++)
                     to[i] = (INT16)raw[i] * 256;
            }
            else
            {
               if (!part->mode)
                  kernels->pack(raw, from, count);
               else
                  for (i = 0; i < count; i++)
                     raw[i] = (UINT16)(from[i] >> 8);
               for (i = 0; i < count; at = ring_mask)
               {
                  const int until = MIN(count, i + (int)at + 1);
                  for (; i < until; i++)
                     ring[at--] = raw[i];
               }
            }
            break;
         }
         case PART_EFFECT:
         {
            INT32 volume[2];

            volume[0]                = chip->slots[part->a].effect_volume[0];
            volume[1]                = chip->slots[part->a].effect_volume[1];
            chip->dsp.efreg[part->a] = (INT16)(from[count - 1] >> 8);
            if (volume[0] | volume[1])
               kernels->effect(chip->queue.left, chip->queue.right, from, volume, count);
            break;
         }
         case PART_INPUT:
            to[0] = chip->dsp.mixs[part->a] * 16;
            if (chip->queue.used >> part->a & 1)
            {
               const INT32 *row = chip->queue.inputs[part->a];
               for (i = 1; i < count; i++)
                  to[i] = SIGN(20, row[i - 1]) * 16;
            }
            else
               memset(to + 1, 0, (SCSP_MAX_BLOCK - 1) * sizeof(*to));
            break;
         case PART_FIXED:
         {
            const INT32 value = part->a < 32 ? chip->dsp.mems[part->a] : chip->dsp.exts[part->a - 32] * 256;
            for (i = 0; i < count; i++)
               to[i] = value;
            break;
         }
         case PART_KEEP_MEMS:    chip->dsp.mems[part->a] = from[count - 1];           break;
         case PART_KEEP_READ:    chip->dsp.read_value    = from[count - 1];           break;
         case PART_KEEP_SUM:     chip->dsp.shifted       = SIGN(26, from[count - 1]); break;
         default:                chip->dsp.inputs        = from[count - 1];           break;
      }
   }
}

/* TEMP gets the values number @first to @last, at addresses that go down from @origin */
static void keep_temp(INT32 *temp, const INT32 *from, UINT32 origin, int first, int last)
{
   while (first < last)
   {
      const int at    = (int)((origin - (UINT32)first) & 127);
      const int until = MIN(last, first + at + 1);
      INT32 *to       = temp + at + first;
      int i;

      for (i = first; i < until; i++)
         to[-i] = from[i];
      first = until;
   }
}

/* Runs the DSP for the @count samples of the queue. Adds what does not change to @left and @right. */
static void run_plan(scsp_t *chip, int count, INT32 *left, INT32 *right)
{
   const UINT32 dec = chip->dsp.dec;
   INT32 *arena     = ARENA(chip);
   INT32 *temp      = chip->dsp.temp;
   unsigned heard   = 0;
   int i, k;

   for (i = 0; i < chip->dsp.num_fills; i++)
   {
      const int from = chip->dsp.fills[i].from;
      arena[chip->dsp.fills[i].to] = from == FILL_SUM ? chip->dsp.shifted
         : (from == FILL_READ_VALUE ? chip->dsp.read_value : chip->dsp.mems[from]);
   }
   for (i = 0; i < chip->dsp.num_temps; i++)
   {
      INT32 *to = arena + chip->dsp.temps[i].at;
      for (k = 1; k <= chip->dsp.temps[i].back; k++)
         to[-k] = temp[(chip->dsp.temps[i].address + (UINT32)k + dec) & 127];
   }

   run_parts(chip, 0, chip->dsp.loop_first, 0, count);
   if (chip->dsp.loop_first < chip->dsp.loop_end)
      for (i = 0; i < count; i += chip->dsp.loop_step)
         run_parts(chip, chip->dsp.loop_first, chip->dsp.loop_end, i, MIN(chip->dsp.loop_step, count - i));
   run_parts(chip, chip->dsp.loop_end, chip->dsp.num_parts, 0, count);

   /* An address of TEMP is written by the lower ones of the program later, those that went
    * around the end last */
   for (i = 0; i < chip->dsp.num_temps; i++)
      keep_temp(temp, arena + chip->dsp.temps[i].at, chip->dsp.temps[i].address + dec,
            0, MIN(count, chip->dsp.temps[i].address + 1));
   for (i = 0; i < chip->dsp.num_temps; i++)
      keep_temp(temp, arena + chip->dsp.temps[i].at, chip->dsp.temps[i].address + dec,
            chip->dsp.temps[i].address + 1, count);

   for (i = 0; i < chip->dsp.num_parts; i++)
      if (chip->dsp.parts[i].code == PART_EFFECT)
         heard |= 1u << chip->dsp.parts[i].a;
   for (i = 0; i < 16; i++)
      if (!(heard >> i & 1))
      {
         *left  += (chip->dsp.efreg[i] * chip->slots[i].effect_volume[0]) >> 14;
         *right += (chip->dsp.efreg[i] * chip->slots[i].effect_volume[1]) >> 14;
      }
   chip->dsp.dec = (UINT16)(dec >= (UINT32)count ? dec - (UINT32)count : dec + (0x2000u << chip->ring_length) - (UINT32)count);
}

/* The inputs of the DSP for the sample after number @sample of the queue */
static void set_inputs(scsp_t *chip, int sample)
{
   int i;

   for (i = 0; i < 16; i++)
      chip->dsp.mixs[i] = chip->queue.used >> i & 1 ? SIGN(20, chip->queue.inputs[i][sample]) : 0;
}

/* Runs the DSP for one sample. Its outputs go to where slots 0 to 15 say. */
static void run_effects(scsp_t *chip, int sample)
{
   int i;

   run_dsp(chip);
   for (i = 0; i < 16; i++)
   {
      const INT32 effect          = chip->dsp.efreg[i];
      chip->queue.left[sample]  += (effect * chip->slots[i].effect_volume[0]) >> 14;
      chip->queue.right[sample] += (effect * chip->slots[i].effect_volume[1]) >> 14;
   }
}

/* The output of what is in the queue, with something added to all of it */
static void finish(scsp_t *chip, INT32 left, INT32 right)
{
   INT32 added[2];
   int i;

   /* The external inputs go by the two slots after those of the effects */
   added[0] = left + ((chip->dsp.exts[0] * chip->slots[16].effect_volume[0]) >> 14)
                   + ((chip->dsp.exts[1] * chip->slots[17].effect_volume[0]) >> 14);
   added[1] = right + ((chip->dsp.exts[0] * chip->slots[16].effect_volume[1]) >> 14)
                    + ((chip->dsp.exts[1] * chip->slots[17].effect_volume[1]) >> 14);
   if (chip->volume != 0x100)
   {
      for (i = 0; i < chip->queue.count; i++)
      {
         chip->queue.left[i]  = ((chip->queue.left[i] + added[0]) * chip->volume) >> 8;
         chip->queue.right[i] = ((chip->queue.right[i] + added[1]) * chip->volume) >> 8;
      }
      added[0] = added[1] = 0;
   }
   chip->kernels->finish(chip->queue.out, chip->queue.left, chip->queue.right, added, chip->queue.count);
   chip->queue.count = 0;
}

void scsp_flush(scsp_t *chip)
{
   const int count = chip->queue.count;
   INT32 left      = 0;
   INT32 right     = 0;
   int i;

   if (!count)
      return;
   if (chip->dsp.steady >= STEADY && chip->dsp.plan == PLAN_UNKNOWN)
      chip->dsp.plan = make_plan(chip) ? PLAN_READY : PLAN_NONE;
   if (     chip->dsp.steady >= STEADY && chip->dsp.plan == PLAN_READY
         && !(chip->dsp.read_pending | chip->dsp.write_pending))
      run_plan(chip, count, &left, &right);
   else
   {
      for (i = 0; i < count; i++)
      {
         if (i)
            set_inputs(chip, i - 1);
         run_effects(chip, i);
      }
      if (chip->dsp.steady < STEADY)
         chip->dsp.steady += (UINT32)count;
   }
   set_inputs(chip, count - 1);
   finish(chip, left, right);
}

/* The slots, whose output is added to the queue */
static void run_slots(scsp_t *chip, INT16 *out, int count)
{
   UINT32 group;
   int i, k;

   run_timers(chip, count);
   if (chip->key_execute)
      wake_slots(chip);
   else
      wake_slot(chip, chip->monitor_slot);
   group = find_group(chip);
   if (group)
   {
      /* What modulates may be from before, or of a slot that sleeps */
      for (i = 0; i < SCSP_SLOTS; i++)
      {
         for (k = 0; k < 4; k++)
            chip->made[i][k] = chip->history[(chip->samples + (UINT32)k) & 3][i];
         if (chip->asleep >> i & 1)
            memset(chip->made[i] + 4, 0, (size_t)count * sizeof(chip->made[i][0]));
      }
   }
   if (group == 0xFFFFFFFF)
      wake_slots(chip);
   else
   {
      const UINT32 done = group | chip->asleep;
      for (i = 0; i < SCSP_SLOTS; i++)
         if (!(done >> i & 1))
            run_slot(chip, i, count, true);
      chip->noise_behind = (chip->noise_behind + (UINT32)count * SCSP_SLOTS) % NOISE_PERIOD;
   }
   if (group)
      run_slots_together(chip, group, count);
   chip->key_execute  = 0;
   chip->samples     += (UINT32)count;
   if (!chip->queue.count)
      chip->queue.out = out;
   chip->queue.count += count;
}

bool scsp_look_ahead(scsp_t *chip, unsigned number, int count, UINT16 *monitor)
{
   const scsp_slot_t *slot = &chip->slots[number];
   const UINT8 watched     = chip->monitor_slot;
   const UINT16 shown      = chip->monitor;
   scsp_slot_t before;
   INT16 history[4];
   int i;

   if (count > SCSP_MAX_BLOCK || chip->key_execute || slot->source == 1 || (find_group(chip) >> number & 1))
      return false;
   wake_slot(chip, (int)number);
   before             = *slot;
   for (i = 0; i < 4; i++)
      history[i]      = chip->history[i][number];
   chip->monitor_slot = (UINT8)number;
   run_slot(chip, (int)number, count, false);
   *monitor           = chip->monitor;

   chip->slots[number] = before;
   for (i = 0; i < 4; i++)
      chip->history[i][number] = history[i];
   chip->asleep      &= ~((UINT32)1 << number);
   chip->monitor_slot = watched;
   chip->monitor      = shown;
   return true;
}

static void clear_queue(scsp_t *chip)
{
   memset(chip->queue.left, 0, sizeof(chip->queue.left));
   memset(chip->queue.right, 0, sizeof(chip->queue.right));
   chip->queue.used = 0;
}

/* The words of RAM that a slot may read until its registers are changed: @length from @start on, which
 * can go around the end of it. False if there are none. */
static bool find_wave(const scsp_slot_t *slot, UINT32 *start, UINT32 *length)
{
   UINT32 around, step, last;
   bool escapes;

   if (slot->source != 0 || !(slot->playing || slot->key))
      return false;
   around     = slot->mod_level > 4 ? 0x401 : 0;
   /* The most that a sample takes it further. It gets past the end of a loop that is shorter,
    * or that it plays the other way around, or if the end is behind it already. */
   step       = ((0x1000u << slot->octave) >> 18) + 1;
   escapes    = slot->loop_mode >= 2 || slot->backward
         || slot->loop_end < slot->loop_start + step || slot->address >= slot->loop_end + (slot->in_loop ? step : 0);
   /* The last sample is between the end and the one before */
   last       = escapes ? 0x10000 : slot->loop_end;
   *start     = ((slot->start >> 1) - around) & RAM_MASK;
   *length    = ((slot->start + (slot->is_8bit ? last : last * 2)) >> 1) - (slot->start >> 1) + 1 + 2 * around;
   return true;
}

#define PAGE_WORDS 0x800

/* The same for the next SCSP_MAX_BLOCK samples only: all of it if it is not simple */
static bool find_next(const scsp_slot_t *slot, UINT32 *start, UINT32 *length)
{
   UINT32 reach;

   if (!slot->playing || !find_wave(slot, start, length))
      return false;
   /* The sample after that is read as well */
   reach      = SCSP_MAX_BLOCK * (((0x1000u << slot->octave) >> 18) + 1) + 1;
   if (     slot->mod_level > 4 || slot->backward || slot->loop_mode >= 2 || slot->wave_mask != 0xFFFFFFFF
         || slot->address + reach > 0xFFFF || slot->address + reach >= (slot->in_loop ? slot->loop_end : slot->loop_start))
      return true;
   *length    = reach + 1;
   *start     = slot->is_8bit ? (slot->start + slot->address) >> 1 : (slot->start >> 1) + slot->address;
   return true;
}

void scsp_find_near(scsp_t *chip, UINT32 addr)
{
   const UINT32 number = (addr >> 12) & 0xFF;
   const UINT32 page   = number * PAGE_WORDS;
   UINT32 first = PAGE_WORDS, end = 0;
   UINT32 start, length;
   int i;

   if (chip->key_execute)
   {
      first = 0;
      end   = PAGE_WORDS;
   }
   for (i = 0; i < SCSP_SLOTS && end - first != PAGE_WORDS; i++)
   {
      UINT32 from, before;

      if (!find_next(&chip->slots[i], &start, &length))
         continue;
      /* It begins within the page, or before it */
      from   = (start - page) & RAM_MASK;
      before = (page - start) & RAM_MASK;
      if (from < PAGE_WORDS)
      {
         first = MIN(first, from);
         end   = MAX(end, MIN(from + length, PAGE_WORDS));
      }
      if (before < length)
      {
         first = 0;
         end   = MAX(end, MIN(length - before, PAGE_WORDS));
      }
   }
   chip->near_first[number] = (UINT16)first;
   chip->near_end[number]   = (UINT16)end;
   chip->near_at[number]    = chip->samples;
   chip->near_known[number] = 1;
}

/* Whether the DSP writes to where a slot may be playing from. Then they have to take turns. */
static bool shares_ram(const scsp_t *chip)
{
   const UINT32 base = (UINT32)chip->ring_base << 12;
   const UINT32 size = chip->dsp.writes_table ? 0x10000 : 0x2000u << chip->ring_length;
   int i;

   if (!chip->dsp.writes_ram)
      return false;
   for (i = 0; i < SCSP_SLOTS; i++)
   {
      UINT32 start, length;

      /* Both can go around the end of the RAM */
      if (find_wave(&chip->slots[i], &start, &length) && (((start - base) & RAM_MASK) < size || ((base - start) & RAM_MASK) < length))
         return true;
   }
   return false;
}

static void add_pages(scsp_t *chip, UINT32 start, UINT32 length, unsigned uses)
{
   const UINT32 last = (start + length - 1) / PAGE_WORDS;
   UINT32 page;

   for (page = start / PAGE_WORDS; page <= last; page++)
      chip->page_uses[page & 0xFF] |= (UINT8)uses;
}

unsigned scsp_find_pages(scsp_t *chip, UINT32 addr)
{
   UINT32 reads = 0, writes = 0;
   UINT32 start, length;
   int i;

   if (chip->dsp.changed)
      decode_program(chip);
   memset(chip->page_uses, 0, sizeof(chip->page_uses));
   memset(chip->near_known, 0, sizeof(chip->near_known));
   for (i = 0; i < SCSP_SLOTS; i++)
      if (find_wave(&chip->slots[i], &start, &length))
         add_pages(chip, start, length, SCSP_PAGE_PLAYS);

   for (i = 0; i < chip->dsp.num_steps; i++)
   {
      const UINT32 flags = chip->dsp.steps[i].flags;

      length = flags & DSP_TABLE ? 0x10000 : 0x2000u << chip->ring_length;
      if (flags & DSP_MRT)
         reads  = MAX(reads, length);
      if (flags & DSP_MWT)
         writes = MAX(writes, length);
   }
   if (reads)
      add_pages(chip, (UINT32)chip->ring_base << 12, reads, SCSP_PAGE_EFFECTS);
   if (writes)
      add_pages(chip, (UINT32)chip->ring_base << 12, writes, SCSP_PAGE_EFFECTS | SCSP_PAGE_WRITES);
   /* What the last step has begun, before the registers were changed */
   if (chip->dsp.read_pending | chip->dsp.write_pending)
      add_pages(chip, chip->dsp.address, 1, SCSP_PAGE_EFFECTS | SCSP_PAGE_WRITES);
   chip->pages_known = 1;
   return chip->page_uses[(addr >> 12) & 0xFF];
}

void scsp_run(scsp_t *chip, INT16 *out, int count)
{
   if (chip->dsp.changed)
      decode_program(chip);
   while (count > 0)
   {
      int block;

      if (shares_ram(chip))
      {
         /* In turns, the DSP first: it has what the slots made of the sample before */
         scsp_flush(chip);
         clear_queue(chip);
         run_effects(chip, 0);
         block = 1;
         run_slots(chip, out, block);
         set_inputs(chip, 0);
         finish(chip, 0, 0);
         chip->dsp.steady += chip->dsp.steady < STEADY;
      }
      else
      {
         if (chip->queue.count == SCSP_MAX_BLOCK)
            scsp_flush(chip);
         if (!chip->queue.count)
            clear_queue(chip);
         block = MIN(count, SCSP_MAX_BLOCK - chip->queue.count);
         run_slots(chip, out, block);
      }
      out   += 2 * block;
      count -= block;
   }
}

void scsp_init(scsp_t *chip, UINT16 *ram)
{
   int i;

   memset(chip, 0, sizeof(*chip));
   chip->ram     = ram;
   chip->kernels = scsp_kernels(cpu_features_get());
   chip->noise = 1;
   for (i = 0; i < SCSP_SLOTS; i++)
   {
      scsp_slot_t *slot = &chip->slots[i];
      slot->level       = SILENT;
      slot->state       = SCSP_RELEASE;
      slot->lfo_count   = 1;
      slot->octave      = 8;
      set_key_scale(slot);
      set_wave_mask(slot);
   }
   for (i = 0; i < 3; i++)
      chip->timers[i].reload = -1;
   chip->dsp.changed = 1;
}

/*
 * Save states
 */

typedef void (*transfer_t)(blockfile_t *file, void *data, UINT32 size);

static void write_state(blockfile_t *file, void *data, UINT32 size) { blockfile_write(file, data, size); }
static void read_state(blockfile_t *file, void *data, UINT32 size)  { blockfile_read(file, data, size); }

#define TRANSFER(field)    transfer(file, &(field), sizeof(field))

static void transfer_state(scsp_t *chip, blockfile_t *file, transfer_t transfer)
{
   int i;

   for (i = 0; i < SCSP_SLOTS; i++)
   {
      scsp_slot_t *slot = &chip->slots[i];
      TRANSFER(slot->regs);
      TRANSFER(slot->phase);
      TRANSFER(slot->address);
      TRANSFER(slot->in_loop);
      TRANSFER(slot->backward);
      TRANSFER(slot->playing);
      TRANSFER(slot->state);
      TRANSFER(slot->level);
      TRANSFER(slot->lfo);
      TRANSFER(slot->lfo_count);
   }
   TRANSFER(chip->samples);
   TRANSFER(chip->noise);
   TRANSFER(chip->key_execute);
   TRANSFER(chip->mvol);
   TRANSFER(chip->dac18);
   TRANSFER(chip->mem4);
   TRANSFER(chip->monitor_slot);
   TRANSFER(chip->monitor);
   TRANSFER(chip->ring_base);
   TRANSFER(chip->ring_length);
   TRANSFER(chip->history);
   TRANSFER(chip->stack);
   for (i = 0; i < 3; i++)
   {
      TRANSFER(chip->timers[i].control);
      TRANSFER(chip->timers[i].count);
      TRANSFER(chip->timers[i].reload);
      TRANSFER(chip->levels[i]);
   }
   TRANSFER(chip->sound_enable);
   TRANSFER(chip->sound_pending);
   TRANSFER(chip->main_enable);
   TRANSFER(chip->main_pending);
   TRANSFER(chip->midi);
   TRANSFER(chip->midi_read);
   TRANSFER(chip->midi_count);
   TRANSFER(chip->midi_overflow);
   TRANSFER(chip->dma_ram);
   TRANSFER(chip->dma_reg);
   TRANSFER(chip->dma_length);
   TRANSFER(chip->dma_control);
   TRANSFER(chip->dsp.program);
   TRANSFER(chip->dsp.temp);
   TRANSFER(chip->dsp.mems);
   TRANSFER(chip->dsp.mixs);
   TRANSFER(chip->dsp.coef);
   TRANSFER(chip->dsp.madrs);
   TRANSFER(chip->dsp.efreg);
   TRANSFER(chip->dsp.exts);
   TRANSFER(chip->dsp.inputs);
   TRANSFER(chip->dsp.shifted);
   TRANSFER(chip->dsp.y);
   TRANSFER(chip->dsp.read_value);
   TRANSFER(chip->dsp.frc);
   TRANSFER(chip->dsp.adrs);
   TRANSFER(chip->dsp.dec);
   TRANSFER(chip->dsp.write_value);
   TRANSFER(chip->dsp.address);
   TRANSFER(chip->dsp.read_pending);
   TRANSFER(chip->dsp.write_pending);
}

void scsp_save_state(scsp_t *chip, blockfile_t *file, const char *name)
{
   scsp_flush(chip);
   wake_slots(chip);
   catch_up_noise(chip);
   blockfile_new_block(file, name, "Src/Sound/SCSP.c");
   transfer_state(chip, file, write_state);
}

bool scsp_load_state(scsp_t *chip, blockfile_t *file, const char *name)
{
   int i, reg;

   if (!blockfile_find_block(file, name))
      return false;
   chip->asleep      = 0;
   chip->pages_known = 0;
   chip->queue.count = 0;
   chip->noise_behind = 0;
   forget_plan(chip);
   transfer_state(chip, file, read_state);

   /* A state can come from anywhere: nothing that is an index is taken as it is */
   for (i = 0; i < SCSP_SLOTS; i++)
   {
      scsp_slot_t *slot = &chip->slots[i];
      const UINT8 execute = chip->key_execute;

      slot->state    &= 3;
      slot->level    &= SILENT;
      slot->phase    &= 0x3FFF;
      slot->in_loop   = slot->in_loop != 0;
      slot->backward  = slot->backward != 0;
      slot->playing   = slot->playing != 0;
      if (!slot->lfo_count)
         slot->lfo_count = 1;
      slot->stack_inhibit = (slot->regs[6] >> 9) & 1;
      for (reg = 0; reg < 16; reg++)
         write_slot(chip, i, (unsigned)reg, slot->regs[reg], 0xFFFF);
      chip->key_execute = execute;
   }
   chip->noise        &= 0x1FFFF;
   chip->monitor_slot &= 31;
   chip->midi_read    &= 3;
   chip->midi_count    = MIN(chip->midi_count, 4);
   chip->dma_ram      &= 0x7FFFF;
   chip->ring_length  &= 3;
   chip->ring_base    &= 0x7F;
   for (i = 0; i < 3; i++)
      chip->timers[i].control &= 7;
   for (i = 0; i < 128; i++)
      chip->dsp.temp[i] = SIGN(24, chip->dsp.temp[i]);
   for (i = 0; i < 32; i++)
      chip->dsp.mems[i] = SIGN(24, chip->dsp.mems[i]);
   for (i = 0; i < 16; i++)
      chip->dsp.mixs[i] = SIGN(20, chip->dsp.mixs[i]);
   chip->dsp.address       &= RAM_MASK;
   chip->dsp.read_pending  &= 3;
   chip->dsp.write_pending &= 1;
   chip->dsp.changed        = 1;
   write_common(chip, 0, (UINT16)(chip->mvol | chip->dac18 << 8 | chip->mem4 << 9), 0xFFFF);
   return true;
}
