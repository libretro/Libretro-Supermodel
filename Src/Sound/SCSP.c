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
 * the same one, and is checked against his SCSP bit by bit. All of it is in integers, as in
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
   if (addr < 0x400)
   {
      write_slot(chip, (int)(addr >> 5), (addr >> 1) & 15, data, mask);
      return;
   }
   if (addr < 0x430)
   {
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

/* The sound the slots make in a block */
typedef struct
{
   INT32 left[SCSP_MAX_BLOCK];
   INT32 right[SCSP_MAX_BLOCK];
   INT32 inputs[SCSP_MAX_BLOCK][16];      /* of the DSP */
   UINT16 used_inputs;                    /* of these, the ones a slot is sent to */
} mix_t;

static void clear_mix(mix_t *mix, int count)
{
   memset(mix->left, 0, (size_t)count * sizeof(INT32));
   memset(mix->right, 0, (size_t)count * sizeof(INT32));
   memset(mix->inputs, 0, (size_t)count * sizeof(mix->inputs[0]));
   mix->used_inputs = 0;
}

static INLINE void mix_slot(scsp_t *chip, int number, const INT16 *samples, int count, mix_t *mix, int first)
{
   const scsp_slot_t *slot = &chip->slots[number];
   const INT32 left        = slot->volume[0];
   const INT32 right       = slot->volume[1];
   INT32 *to;
   int i;

   if (left | right)
   {
      to = mix->left + first;
      for (i = 0; i < count; i++)
         to[i] += (samples[i] * left) >> 14;
      to = mix->right + first;
      for (i = 0; i < count; i++)
         to[i] += (samples[i] * right) >> 14;
   }
   if (slot->input_level)
   {
      const int input = slot->input;
      const int shift = 7 - slot->input_level;
      for (i = 0; i < count; i++)
         mix->inputs[first + i][input] += (samples[i] * 16) >> shift;
      mix->used_inputs |= (UINT16)(1u << input);
   }
}

/* A block of a slot that has nothing to do with the others. Samples go by one after the
 * other where something is about to happen, and else all up to there. */
static void run_slot(scsp_t *chip, int number, int count, mix_t *mix)
{
   scsp_slot_t *slot = &chip->slots[number];
   INT16 samples[SCSP_MAX_BLOCK];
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
         int i;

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
         heard = true;
         shown = (UINT16)(from + ((phase - step) >> 14));
      }
      advance(slot, (UINT32)stays * step);
      skip_lfo(slot, (unsigned)stays);
      done += stays;
   }

   if (heard)
      mix_slot(chip, number, samples, count, mix, 0);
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

/* What the stack has for slot @number of sample @sample at place @place */
static INLINE INT32 read_stack(const scsp_t *chip, UINT32 sample, int number, unsigned place)
{
   /* Output number @last is the newest one that is there */
   const UINT32 last = sample * SCSP_SLOTS + (UINT32)number - 5;
   const UINT32 from = last - ((last - (last + 5 + place)) & 63);
   const int slot    = from & 31;

   if (chip->slots[slot].stack_inhibit)
      return chip->stack[from & 63];
   return chip->history[(from >> 5) & 3][slot];
}

/* All slots, one sample after the other: for slots that modulate each other, and the noise */
static void run_slots_together(scsp_t *chip, int count, mix_t *mix)
{
   UINT32 noise = chip->noise;
   int done, i;

   for (done = 0; done < count; done++)
   {
      const UINT32 now   = chip->samples + (UINT32)done;
      const bool execute = done == 0 && chip->key_execute;

      for (i = 0; i < SCSP_SLOTS; i++)
      {
         scsp_slot_t *slot = &chip->slots[i];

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
         INT32 sample      = (INT16)((slot->source == 1 ? noise << 8 : 0) ^ slot->invert);
         INT16 output;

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
               modulation  = (UINT32)(read_stack(chip, now, i, slot->mod_x) + read_stack(chip, now, i, slot->mod_y));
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
         noise = STEP_NOISE(noise);
         if (!slot->direct)
            sample = attenuate(sample, ENVELOPE(slot) + slot->total_level + get_alfo(slot, noise));
         output = (INT16)sample;
         chip->history[now & 3][i] = output;
         if (output)
            mix_slot(chip, i, &output, 1, mix, done);
         if (chip->monitor_slot == i)
            chip->monitor = (UINT16)((shown >> 12) << 7 | slot->state << 5 | ENVELOPE(slot) >> 5);
      }
   }
   chip->noise = noise;
}

/* Whether a slot has to do with others during this block */
static bool is_alone(const scsp_t *chip, const scsp_slot_t *slot)
{
   if (IS_SILENT(slot) && !(chip->key_execute && slot->key))
      return slot->source != 1;
   return slot->mod_level <= 4 && slot->source != 1
      && !(slot->alfo_level && slot->alfo_wave == 3) && !(slot->plfo_level && slot->plfo_wave == 3);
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

/* The DSP's outputs go to where slots 0 to 15 say */
typedef struct
{
   int count;
   int from[16];
   INT32 volume[16][2];
} effects_t;

static void find_effects(const scsp_t *chip, effects_t *effects)
{
   int i, n = 0;

   for (i = 0; i < 16; i++)
   {
      if (!(chip->slots[i].effect_volume[0] | chip->slots[i].effect_volume[1]))
         continue;
      effects->from[n]      = i;
      effects->volume[n][0] = chip->slots[i].effect_volume[0];
      effects->volume[n][1] = chip->slots[i].effect_volume[1];
      n++;
   }
   effects->count = n;
}

static INLINE void run_effects(scsp_t *chip, const effects_t *effects, mix_t *mix, int sample)
{
   int i;

   run_dsp(chip);
   for (i = 0; i < effects->count; i++)
   {
      const INT32 effect  = chip->dsp.efreg[effects->from[i]];
      mix->left[sample]  += (effect * effects->volume[i][0]) >> 14;
      mix->right[sample] += (effect * effects->volume[i][1]) >> 14;
   }
}

static void run_block(scsp_t *chip, INT16 *out, int count)
{
   effects_t effects;
   mix_t mix;
   INT32 external[2];
   int i, n;
   bool alone = true;

   run_timers(chip, count);

   /* The DSP has what the slots made of the last sample. It is ahead of them in each. */
   clear_mix(&mix, count);
   find_effects(chip, &effects);
   run_effects(chip, &effects, &mix, 0);

   if (chip->key_execute)
      wake_slots(chip);
   else
      wake_slot(chip, chip->monitor_slot);
   for (i = 0; i < SCSP_SLOTS && alone; i++)
      alone = (chip->asleep >> i & 1) || is_alone(chip, &chip->slots[i]);
   if (alone)
   {
      for (i = 0; i < SCSP_SLOTS; i++)
         if (!(chip->asleep >> i & 1))
            run_slot(chip, i, count, &mix);
      chip->noise = skip_noise(chip->noise, (unsigned)count * SCSP_SLOTS);
   }
   else
   {
      wake_slots(chip);
      run_slots_together(chip, count, &mix);
   }
   chip->key_execute = 0;

   for (n = 1; n <= count; n++)
   {
      for (i = 0; i < 16; i++)
         chip->dsp.mixs[i] = SIGN(20, mix.inputs[n - 1][i]);
      if (n < count)
         run_effects(chip, &effects, &mix, n);
   }

   /* The external inputs go by the two slots after that */
   for (i = 0; i < 2; i++)
      external[i] = ((chip->dsp.exts[0] * chip->slots[16].effect_volume[i]) >> 14)
                  + ((chip->dsp.exts[1] * chip->slots[17].effect_volume[i]) >> 14);
   for (n = 0; n < count; n++)
   {
      const INT32 left  = ((mix.left[n] + external[0]) * chip->volume) >> 8;
      const INT32 right = ((mix.right[n] + external[1]) * chip->volume) >> 8;

      out[2 * n]     = (INT16)MAX(-32768, MIN(32767, left));
      out[2 * n + 1] = (INT16)MAX(-32768, MIN(32767, right));
   }
   chip->samples += (UINT32)count;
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
      const scsp_slot_t *slot = &chip->slots[i];
      const UINT32 start      = slot->start >> 1;
      const UINT32 around     = slot->mod_level > 4 ? 0x401 : 0;
      /* The most that a sample takes it further. It gets past the end of a loop that is shorter,
       * or that it plays the other way around, or if the end is behind it already. */
      const UINT32 step       = ((0x1000u << slot->octave) >> 18) + 1;
      const bool escapes      = slot->loop_mode >= 2 || slot->backward
            || slot->loop_end < slot->loop_start + step || slot->address >= slot->loop_end + (slot->in_loop ? step : 0);
      /* The last sample is between the end and the one before */
      const UINT32 last       = escapes ? 0x10000 : slot->loop_end;
      const UINT32 length     = ((slot->start + (slot->is_8bit ? last : last * 2)) >> 1) - start + 1 + 2 * around;

      if (slot->source != 0 || !(slot->playing || slot->key))
         continue;
      /* Both can go around the end of the RAM */
      if (     ((start - around - base) & RAM_MASK) < size
            || ((base - (start - around)) & RAM_MASK) < length)
         return true;
   }
   return false;
}

void scsp_run(scsp_t *chip, INT16 *out, int count)
{
   if (chip->dsp.changed)
      decode_program(chip);
   while (count > 0)
   {
      int block = MIN(count, SCSP_MAX_BLOCK);

      if (block > 1 && shares_ram(chip))
         block = 1;
      run_block(chip, out, block);
      out   += 2 * block;
      count -= block;
   }
}

void scsp_init(scsp_t *chip, UINT16 *ram)
{
   int i;

   memset(chip, 0, sizeof(*chip));
   chip->ram   = ram;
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
   wake_slots(chip);
   blockfile_new_block(file, name, "Src/Sound/SCSP.c");
   transfer_state(chip, file, write_state);
}

bool scsp_load_state(scsp_t *chip, blockfile_t *file, const char *name)
{
   int i, reg;

   if (!blockfile_find_block(file, name))
      return false;
   chip->asleep = 0;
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
