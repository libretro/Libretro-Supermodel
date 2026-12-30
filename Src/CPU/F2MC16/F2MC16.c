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
 * F2MC16.c
 *
 * See F2MC16.h
 *
 * Most instructions have a byte whose lower five bits say where the operand is:
 *
 *    00-07  a register: RL, RW or R, as long as it is
 *    08-0B  @RW0 to @RW3, and 0C-0F the same with what it was before the length is added
 *    10-17  @RW0 to @RW7 and 8 bits, 18-1B @RW0 to @RW3 and 16
 *    1C-1D  @RW0 or @RW1 and RW7
 *    1E     PC and 16 bits, which is not here
 *    1F     16 bits
 *
 * As the registers are in memory too, all are addresses here.
 */

#include <stddef.h>
#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "F2MC16.h"
#include "OSD/Logger.h"

enum
{
   FLAG_C = 0x01,
   FLAG_V = 0x02,
   FLAG_Z = 0x04,
   FLAG_N = 0x08,
   FLAG_T = 0x10,                        /* a 1 was shifted out before the last bit */
   FLAG_S = 0x20,                        /* the system's stack */
   FLAG_I = 0x40
};

/* What an instruction does with its two operands, in the order of the opcodes. The one at 2 has another meaning where
 * the result doesn't go to A. */
enum
{
   DO_ADD = 0, DO_SUB, DO_ADDC, DO_CMP, DO_AND, DO_OR, DO_XOR
};

#define AL(cpu) ((cpu)->a & 0xFFFF)
#define AH(cpu) ((cpu)->a >> 16)

/******************************************************************************
 Memory
******************************************************************************/

static INLINE UINT8 load8(const f2mc16_t *cpu, UINT32 addr)
{
   const f2mc16_bus_t *bus = cpu->bus;

   addr &= 0xFFFFFF;
   if (addr >= bus->rom_start)
      return bus->rom[addr - bus->rom_start];
   if (addr - F2MC16_RAM_START < F2MC16_RAM_SIZE)
      return bus->ram[addr - F2MC16_RAM_START];
   return bus->read(bus->object, addr);
}

static INLINE void store8(const f2mc16_t *cpu, UINT32 addr, UINT32 data)
{
   const f2mc16_bus_t *bus = cpu->bus;

   addr &= 0xFFFFFF;
   if (addr - F2MC16_RAM_START < F2MC16_RAM_SIZE)
      bus->ram[addr - F2MC16_RAM_START] = (UINT8)data;
   else if (addr < bus->rom_start)
      bus->write(bus->object, addr, (UINT8)data);
}

/* @size: 1, 2 or 4 */
static UINT32 load(const f2mc16_t *cpu, UINT32 addr, unsigned size)
{
   UINT32 value = load8(cpu, addr);
   unsigned i;

   for (i = 1; i < size; i++)
      value    |= (UINT32)load8(cpu, addr + i) << (8 * i);
   return value;
}

static void store(const f2mc16_t *cpu, UINT32 addr, UINT32 data, unsigned size)
{
   unsigned i;

   for (i = 0; i < size; i++)
      store8(cpu, addr + i, data >> (8 * i));
}

UINT8 f2mc16_read(const f2mc16_t *cpu, UINT32 addr)
{
   return load8(cpu, addr);
}

void f2mc16_write(const f2mc16_t *cpu, UINT32 addr, UINT8 data)
{
   store8(cpu, addr, data);
}

static INLINE UINT32 fetch8(f2mc16_t *cpu)
{
   return load8(cpu, (UINT32)cpu->pcb << 16 | cpu->pc++);
}

static UINT32 fetch16(f2mc16_t *cpu)
{
   const UINT32 low = fetch8(cpu);
   return low | fetch8(cpu) << 8;
}

static UINT32 fetch(f2mc16_t *cpu, unsigned size)
{
   const UINT32 low = size == 1 ? fetch8(cpu) : fetch16(cpu);
   return size == 4 ? low | fetch16(cpu) << 16 : low;
}

/* Where registers are */
static INLINE UINT32 at_r(const f2mc16_t *cpu, unsigned reg)
{
   return 0x188 + ((cpu->ps >> 4) & 0x1F0) + (reg & 7);
}

static INLINE UINT32 at_rw(const f2mc16_t *cpu, unsigned reg)
{
   return 0x180 + ((cpu->ps >> 4) & 0x1F0) + 2 * (reg & 7);
}

static INLINE UINT32 get_rw(const f2mc16_t *cpu, unsigned reg)
{
   return load(cpu, at_rw(cpu, reg), 2);
}

/* @bank, or that of the prefix */
static INLINE UINT32 in_bank(const f2mc16_t *cpu, UINT8 bank, UINT32 addr)
{
   return (UINT32)(cpu->has_prefix ? cpu->prefix : bank) << 16 | (addr & 0xFFFF);
}

static INLINE UINT32 in_data_bank(const f2mc16_t *cpu, UINT32 addr)
{
   return in_bank(cpu, cpu->dtb, addr);
}

static INLINE UINT8 stack_bank(const f2mc16_t *cpu)
{
   return cpu->ps & FLAG_S ? cpu->ssb : cpu->usb;
}

/* What an RW points to is in a bank that goes by its number */
static UINT32 in_rw_bank(const f2mc16_t *cpu, unsigned reg, UINT32 addr)
{
   return in_bank(cpu, (reg & 3) == 3 ? stack_bank(cpu) : (reg & 3) == 2 ? cpu->adb : cpu->dtb, addr);
}

static UINT32 fetch_direct(f2mc16_t *cpu)
{
   const UINT32 low = fetch8(cpu);
   return in_data_bank(cpu, (UINT32)cpu->dpr << 8 | low);
}

static UINT32 fetch_rw_offset(f2mc16_t *cpu, unsigned reg)
{
   const UINT32 offset = (UINT32)(INT8)fetch8(cpu);
   return in_rw_bank(cpu, reg, get_rw(cpu, reg) + offset);
}

/* An RL has all of the address */
static UINT32 fetch_rl_offset(f2mc16_t *cpu, unsigned reg)
{
   const UINT32 offset = (UINT32)(INT8)fetch8(cpu);
   return load(cpu, at_rw(cpu, reg & 6), 4) + offset;
}

static INLINE UINT16 *stack_pointer(f2mc16_t *cpu)
{
   return cpu->ps & FLAG_S ? &cpu->ssp : &cpu->usp;
}

static void push(f2mc16_t *cpu, UINT32 data)
{
   UINT16 *sp = stack_pointer(cpu);

   *sp        = (UINT16)(*sp - 2);
   store(cpu, (UINT32)stack_bank(cpu) << 16 | *sp, data, 2);
}

static UINT32 pull(f2mc16_t *cpu)
{
   UINT16 *sp        = stack_pointer(cpu);
   const UINT32 data = load(cpu, (UINT32)stack_bank(cpu) << 16 | *sp, 2);

   *sp               = (UINT16)(*sp + 2);
   return data;
}

/******************************************************************************
 Sums
******************************************************************************/

static INLINE UINT32 mask_of(unsigned size)
{
   return 0xFFFFFFFF >> (32 - 8 * size);
}

static INLINE UINT32 top_of(unsigned size)
{
   return 0x80000000 >> (32 - 8 * size);
}

static INLINE void set_flag(f2mc16_t *cpu, unsigned flag, bool on)
{
   cpu->ps = (UINT16)(on ? cpu->ps | flag : cpu->ps & ~flag);
}

static void set_nz(f2mc16_t *cpu, UINT32 value, unsigned size)
{
   set_flag(cpu, FLAG_N, (value & top_of(size)) != 0);
   set_flag(cpu, FLAG_Z, !(value & mask_of(size)));
}

static UINT32 add(f2mc16_t *cpu, UINT32 left, UINT32 right, unsigned carry, unsigned size)
{
   const UINT32 top = top_of(size);
   const UINT32 sum = (left + right + carry) & mask_of(size);

   set_flag(cpu, FLAG_C, (((left & right) | ((left | right) & ~sum)) & top) != 0);
   set_flag(cpu, FLAG_V, ((left ^ sum) & (right ^ sum) & top) != 0);
   set_nz(cpu, sum, size);
   return sum;
}

static UINT32 subtract(f2mc16_t *cpu, UINT32 left, UINT32 right, unsigned carry, unsigned size)
{
   const UINT32 top        = top_of(size);
   const UINT32 difference = (left - right - carry) & mask_of(size);

   set_flag(cpu, FLAG_C, (((~left & right) | ((~left | right) & difference)) & top) != 0);
   set_flag(cpu, FLAG_V, ((left ^ right) & (left ^ difference) & top) != 0);
   set_nz(cpu, difference, size);
   return difference;
}

static UINT32 logic(f2mc16_t *cpu, UINT32 value, unsigned size)
{
   set_nz(cpu, value, size);
   set_flag(cpu, FLAG_V, false);
   return value;
}

/* The carry stays */
static UINT32 increment(f2mc16_t *cpu, UINT32 value, bool down, unsigned size)
{
   value = (down ? value - 1 : value + 1) & mask_of(size);
   set_nz(cpu, value, size);
   set_flag(cpu, FLAG_V, value == (down ? top_of(size) - 1 : top_of(size)));
   return value;
}

static UINT32 calculate(f2mc16_t *cpu, unsigned operation, UINT32 left, UINT32 right, unsigned size)
{
   switch (operation)
   {
      case DO_ADD:  return add(cpu, left, right, 0, size);
      case DO_SUB:  return subtract(cpu, left, right, 0, size);
      case DO_ADDC: return add(cpu, left, right, cpu->ps & FLAG_C, size);
      case DO_CMP:
         subtract(cpu, left, right, 0, size);
         return left;
      case DO_AND:  return logic(cpu, left & right, size);
      case DO_OR:   return logic(cpu, left | right, size);
      default:      return logic(cpu, left ^ right, size);
   }
}

/* Of a byte, through the carry */
static UINT32 rotate(f2mc16_t *cpu, UINT32 value, bool right)
{
   const UINT32 carry   = cpu->ps & FLAG_C;
   const UINT32 rotated = right ? value >> 1 | carry << 7 : (value << 1 | carry) & 0xFF;

   set_flag(cpu, FLAG_C, (value & (right ? 1 : 0x80)) != 0);
   set_nz(cpu, rotated, 1);
   return rotated;
}

static UINT32 shift_left(f2mc16_t *cpu, UINT32 value, unsigned times, unsigned size)
{
   while (times--)
   {
      set_flag(cpu, FLAG_C, (value & top_of(size)) != 0);
      value <<= 1;
   }
   set_nz(cpu, value, size);
   return value & mask_of(size);
}

static UINT32 shift_right(f2mc16_t *cpu, UINT32 value, unsigned times, bool is_signed, unsigned size)
{
   const UINT32 sign = is_signed ? value & top_of(size) : 0;

   while (times--)
   {
      if (cpu->ps & FLAG_C)
         cpu->ps |= FLAG_T;
      set_flag(cpu, FLAG_C, (value & 1) != 0);
      value       = value >> 1 | sign;
   }
   set_nz(cpu, value, size);
   return value;
}

/******************************************************************************
 A
******************************************************************************/

/* What AL was goes to AH */
static INLINE void load_a(f2mc16_t *cpu, UINT32 value)
{
   cpu->a = cpu->a << 16 | (value & 0xFFFF);
}

/* AH stays */
static INLINE void set_al(f2mc16_t *cpu, UINT32 value)
{
   cpu->a = (cpu->a & 0xFFFF0000) | (value & 0xFFFF);
}

/* With flags for as much as there was */
static void move_to_a(f2mc16_t *cpu, UINT32 value, unsigned size)
{
   if (size == 4)
      cpu->a = value;
   else
      load_a(cpu, value);
   set_nz(cpu, value, size);
}

/* A byte that becomes a word */
static void extend_to_a(f2mc16_t *cpu, UINT32 value)
{
   load_a(cpu, (UINT32)(INT8)value);
   set_nz(cpu, value, 1);
}

static void move_from_a(f2mc16_t *cpu, UINT32 addr, unsigned size)
{
   store(cpu, addr, cpu->a, size);
   set_nz(cpu, cpu->a, size);
}

/* With a byte the upper half of AL is cleared, but not by AND, OR and XOR */
static void calculate_to_a(f2mc16_t *cpu, unsigned operation, UINT32 value, unsigned size)
{
   const UINT32 result = calculate(cpu, operation, cpu->a & mask_of(size), value, size);

   if (operation == DO_CMP)
      return;
   if (size == 4)
      cpu->a           = result;
   else if (size == 1 && operation >= DO_AND)
      cpu->a           = (cpu->a & 0xFFFFFF00) | result;
   else
      set_al(cpu, result);
}

/******************************************************************************
 Jumps
******************************************************************************/

/* @cycles: when it isn't taken */
static void branch(f2mc16_t *cpu, bool taken, int cycles)
{
   const UINT32 offset = (UINT32)(INT8)fetch8(cpu);

   cpu->cycles        += cycles;
   if (!taken)
      return;
   cpu->pc             = (UINT16)(cpu->pc + offset);
   cpu->cycles++;
}

static bool is_true(const f2mc16_t *cpu, unsigned condition)
{
   const bool z = (cpu->ps & FLAG_Z) != 0;
   const bool c = (cpu->ps & FLAG_C) != 0;
   const bool n = (cpu->ps & FLAG_N) != 0;
   const bool v = (cpu->ps & FLAG_V) != 0;
   bool is_so;

   switch (condition >> 1 & 7)
   {
      case 0:  is_so = z;                       break;
      case 1:  is_so = c;                       break;
      case 2:  is_so = n;                       break;
      case 3:  is_so = v;                       break;
      case 4:  is_so = (cpu->ps & FLAG_T) != 0; break;
      case 5:  is_so = n != v;                  break;
      case 6:  is_so = n != v || z;             break;
      default: is_so = c || z;                  break;
   }
   return is_so != ((condition & 1) != 0);
}

/* What an interrupt leaves on the system's stack */
static void enter(f2mc16_t *cpu)
{
   const UINT16 ps = cpu->ps;

   cpu->ps        |= FLAG_S;
   push(cpu, AH(cpu));
   push(cpu, AL(cpu));
   push(cpu, (UINT32)cpu->dpr << 8 | cpu->adb);
   push(cpu, (UINT32)cpu->dtb << 8 | cpu->pcb);
   push(cpu, cpu->pc);
   push(cpu, ps);
}

static void enter_vector(f2mc16_t *cpu, unsigned vector)
{
   const UINT32 addr = 0xFFFFFC - vector * 4;

   enter(cpu);
   cpu->pc           = (UINT16)load(cpu, addr, 2);
   cpu->pcb          = load8(cpu, addr + 2);
}

static void leave(f2mc16_t *cpu)
{
   UINT16 ps;
   UINT32 word;

   cpu->ps |= FLAG_S;
   ps       = (UINT16)pull(cpu);
   cpu->pc  = (UINT16)pull(cpu);
   word     = pull(cpu);
   cpu->pcb = (UINT8)word;
   cpu->dtb = (UINT8)(word >> 8);
   word     = pull(cpu);
   cpu->adb = (UINT8)word;
   cpu->dpr = (UINT8)(word >> 8);
   word     = pull(cpu);
   cpu->a   = word | pull(cpu) << 16;
   cpu->ps  = ps;
}

/******************************************************************************
 Instructions with an operand anywhere. They return false if there is none.
******************************************************************************/

#define NOWHERE 0xFFFFFFFF

/* Where it is, for an instruction of @in_register or @in_memory cycles, of which 0 is for one that is not there. To
 * get to memory takes more. */
static UINT32 find_operand(f2mc16_t *cpu, unsigned code, unsigned size, int in_register, int in_memory)
{
   static const UINT8 cycles[8] = { 0, 0, 2, 4, 2, 2, 2, 4 };
   const unsigned mode          = code & 0x1F;
   UINT32 addr;

   if (mode == 0x1E || !(mode < 8 ? in_register : in_memory))
      return NOWHERE;
   if (mode < 8)
   {
      cpu->cycles += in_register;
      return size == 1 ? at_r(cpu, mode) : at_rw(cpu, size == 4 ? mode & 6 : mode);
   }
   cpu->cycles    += in_memory + (mode == 0x1F ? 1 : cycles[mode >> 2]);
   if (mode == 0x1F)
      return in_data_bank(cpu, fetch16(cpu));
   if (mode >= 0x1C)
      return in_rw_bank(cpu, mode & 1, get_rw(cpu, mode & 1) + get_rw(cpu, 7));
   if (mode >= 0x18)
   {
      const UINT32 offset = fetch16(cpu);
      return in_rw_bank(cpu, mode & 3, get_rw(cpu, mode & 3) + offset);
   }
   if (mode >= 0x10)
      return fetch_rw_offset(cpu, mode & 7);
   addr            = get_rw(cpu, mode & 3);
   if (mode >= 0x0C)
      store(cpu, at_rw(cpu, mode & 3), addr + size, 2);
   return in_rw_bank(cpu, mode & 3, addr);
}

/* 70: with all of A */
static bool run_long(f2mc16_t *cpu, unsigned code)
{
   const unsigned operation = code >> 5;
   UINT32 addr, value;

   switch (operation)
   {
      case 2:                             /* CWBNE and CBNE, with a constant */
         addr               = find_operand(cpu, code, 2, 7, 0);
         break;
      case 7:
         addr               = find_operand(cpu, code, 1, 12, 6);
         break;
      default:
         addr               = find_operand(cpu, code, 4, 6, 7);
         break;
   }
   if (addr == NOWHERE)
      return false;
   if (operation == 2 || operation == 7)
   {
      const unsigned size   = operation == 2 ? 2 : 1;

      value                 = load(cpu, addr, size);
      subtract(cpu, value, fetch(cpu, size), 0, size);
      branch(cpu, !(cpu->ps & FLAG_Z), 0);
   }
   else
      calculate_to_a(cpu, operation, load(cpu, addr, 4), 4);
   return true;
}

/* 71 */
static bool run_moves(f2mc16_t *cpu, unsigned code)
{
   static const UINT8 in_register[8] = { 0, 0, 7, 7, 4, 4, 2, 0 };
   static const UINT8 in_memory[8]   = { 0, 11, 9, 9, 5, 5, 4, 1 };
   const unsigned operation          = code >> 5;
   const unsigned size               = operation == 6 ? 1 : operation == 7 ? 2 : 4;
   const UINT32 addr = find_operand(cpu, code, size, in_register[operation], in_memory[operation]);
   UINT32 value;

   if (addr == NOWHERE)
      return false;
   switch (operation)
   {
      case 1:                             /* CALLP */
         value          = load(cpu, addr, 4);
         push(cpu, cpu->pcb);
         push(cpu, cpu->pc);
         cpu->pc        = (UINT16)value;
         cpu->pcb       = (UINT8)(value >> 16);
         break;
      case 2:                             /* INCL and DECL */
      case 3:
         cpu->modifies  = true;
         store(cpu, addr, increment(cpu, load(cpu, addr, 4), operation == 3, 4), 4);
         break;
      case 4:                             /* MOVL */
         move_to_a(cpu, load(cpu, addr, 4), 4);
         break;
      case 5:
         move_from_a(cpu, addr, 4);
         break;
      case 6:                             /* MOV of a constant */
         value          = fetch8(cpu);
         store8(cpu, addr, value);
         set_nz(cpu, value, 1);
         break;
      default:                            /* MOVEA */
         load_a(cpu, addr);
         break;
   }
   return true;
}

/* 72 for a byte and 73 for a word */
static bool run_one(f2mc16_t *cpu, unsigned code, unsigned size)
{
   static const UINT8 in_register[2][8] = { { 3, 3, 3, 3, 2, 2, 2, 0 }, { 0, 0, 3, 3, 2, 2, 2, 4 } };
   static const UINT8 in_memory[2][8]   = { { 5, 5, 5, 5, 3, 3, 3, 0 }, { 0, 0, 5, 5, 3, 3, 4, 5 } };
   const unsigned operation             = code >> 5;
   const UINT32 addr = find_operand(cpu, code, size, in_register[size - 1][operation], in_memory[size - 1][operation]);
   UINT32 value;

   if (addr == NOWHERE)
      return false;
   switch (operation)
   {
      case 0:                             /* ROLC and RORC */
      case 1:
         cpu->modifies  = true;
         store8(cpu, addr, rotate(cpu, load8(cpu, addr), operation == 1));
         break;
      case 2:                             /* INC and DEC */
      case 3:
         cpu->modifies  = true;
         store(cpu, addr, increment(cpu, load(cpu, addr, size), operation == 3, size), size);
         break;
      case 4:                             /* MOV */
         move_to_a(cpu, load(cpu, addr, size), size);
         break;
      case 5:
         move_from_a(cpu, addr, size);
         break;
      case 6:                             /* MOVX, and MOVW of a constant */
         if (size == 1)
            extend_to_a(cpu, load8(cpu, addr));
         else
            store(cpu, addr, fetch16(cpu), 2);
         break;
      default:                            /* XCHW */
         value          = load(cpu, addr, 2);
         store(cpu, addr, AL(cpu), 2);
         set_al(cpu, value);
         break;
   }
   return true;
}

/* 74 and 76: A with the operand */
static bool run_to_a(f2mc16_t *cpu, unsigned code, unsigned size)
{
   const unsigned operation = code >> 5;
   const int less           = operation == DO_CMP;
   UINT32 addr;

   if (operation == 7)                    /* DBNZ and DWBNZ */
   {
      addr                  = find_operand(cpu, code, size, 6, 7);
      if (addr == NOWHERE)
         return false;
      cpu->modifies         = true;
      store(cpu, addr, increment(cpu, load(cpu, addr, size), true, size), size);
      branch(cpu, !(cpu->ps & FLAG_Z), 0);
      return true;
   }
   addr                     = find_operand(cpu, code, size, 3 - less, 4 - less);
   if (addr == NOWHERE)
      return false;
   calculate_to_a(cpu, operation, load(cpu, addr, size), size);
   return true;
}

/* 75 and 77: the operand with A */
static bool run_to_operand(f2mc16_t *cpu, unsigned code, unsigned size)
{
   const unsigned operation = code >> 5;
   const UINT32 addr        = find_operand(cpu, code, size, 3, operation == 2 ? 4 : 5);
   UINT32 value;

   if (addr == NOWHERE)
      return false;
   cpu->modifies            = operation != 2;
   value                    = load(cpu, addr, size);
   switch (operation)
   {
      case 2:                             /* SUBC goes to A */
         set_al(cpu, subtract(cpu, cpu->a & mask_of(size), value, cpu->ps & FLAG_C, size));
         return true;
      case 3:                             /* NEG */
         value              = subtract(cpu, 0, value, 0, size);
         break;
      case 7:                             /* NOT */
         value              = logic(cpu, value ^ mask_of(size), size);
         break;
      default:
         value              = calculate(cpu, operation, value, cpu->a & mask_of(size), size);
         break;
   }
   store(cpu, addr, value, size);
   return true;
}

/* 78: MULU, MULUW and DIVUW */
static bool run_product(f2mc16_t *cpu, unsigned code)
{
   const unsigned operation = code >> 5;
   const unsigned size      = operation ? 2 : 1;
   UINT32 addr, value, quotient;

   if (operation >= 2 && operation != 5)
      return false;
   addr                     = find_operand(cpu, code, size, 4, operation < 2 ? 5 : 0);
   if (addr == NOWHERE)
      return false;
   value                    = load(cpu, addr, size);
   if (operation < 2)
   {
      if (value)
         cpu->cycles       += operation ? 8 : 4;
      if (operation)
         cpu->a             = value * AL(cpu);
      else
         set_al(cpu, value * (cpu->a & 0xFF));
      return true;
   }
   set_flag(cpu, FLAG_V, !value);
   set_flag(cpu, FLAG_C, !value);
   if (!value)
      return true;
   quotient                 = cpu->a / value;
   if (quotient > 0xFFFF)                 /* it stays as it was */
   {
      set_flag(cpu, FLAG_V, true);
      cpu->cycles          += 3;
      return true;
   }
   store(cpu, addr, cpu->a % value, 2);
   set_al(cpu, quotient);
   cpu->cycles             += 18;
   return true;
}

/* 79 to 7F: the upper three bits are a register */
static bool run_registers(f2mc16_t *cpu, unsigned opcode, unsigned code)
{
   const unsigned size  = opcode == 0x7A || opcode == 0x7C ? 1 : 2;
   const UINT32 reg     = size == 1 ? at_r(cpu, code >> 5) : at_rw(cpu, code >> 5);
   UINT32 addr, value;

   switch (opcode)
   {
      case 0x79:                          /* MOVEA */
         addr           = find_operand(cpu, code, 2, 0, 1);
         if (addr == NOWHERE)
            return false;
         store(cpu, reg, addr, 2);
         return true;
      case 0x7A:                          /* MOV */
      case 0x7B:
         addr           = find_operand(cpu, code, size, 3, 4);
         if (addr == NOWHERE)
            return false;
         value          = load(cpu, addr, size);
         store(cpu, reg, value, size);
         break;
      case 0x7C:
      case 0x7D:
         value          = load(cpu, reg, size);
         addr           = find_operand(cpu, code, size, 4, 5);
         if (addr == NOWHERE)
            return false;
         store(cpu, addr, value, size);
         break;
      default:                            /* XCHW */
         addr           = find_operand(cpu, code, 2, 7, 9);
         if (addr == NOWHERE)
            return false;
         value          = load(cpu, addr, 2);
         store(cpu, addr, load(cpu, reg, 2), 2);
         store(cpu, reg, value, 2);
         return true;
   }
   set_nz(cpu, value, size);
   return true;
}

/******************************************************************************
 The other instructions of more than a byte
******************************************************************************/

/* 6C: a bit of a register of the chip, or of memory */
static bool run_bits(f2mc16_t *cpu, unsigned code)
{
   const unsigned operation = code >> 5;
   const unsigned mode      = code >> 3 & 3;
   const UINT32 bit         = 1 << (code & 7);
   UINT32 addr, value;

   if (mode == 2 || (operation >= 6 && mode))
      return false;
   addr                     = !mode ? fetch8(cpu) : mode == 1 ? fetch_direct(cpu) : in_data_bank(cpu, fetch16(cpu));
   cpu->modifies            = operation >= 1 && operation <= 3;
   value                    = load8(cpu, addr);
   switch (operation)
   {
      case 0:                             /* MOVB */
         value              = value & bit ? 0xFF : 0;
         set_al(cpu, value);
         set_nz(cpu, value, 1);
         cpu->cycles       += mode ? 5 : 4;
         break;
      case 1:
         store8(cpu, addr, cpu->a & 0xFF ? value | bit : value & ~bit);
         set_nz(cpu, cpu->a, 1);
         cpu->cycles       += mode ? 7 : 6;
         break;
      case 2:                             /* CLRB and SETB */
      case 3:
         store8(cpu, addr, operation == 3 ? value | bit : value & ~bit);
         cpu->cycles       += 7;
         break;
      case 4:                             /* BBC and BBS */
      case 5:
         set_flag(cpu, FLAG_Z, !(value & bit));
         branch(cpu, ((value & bit) != 0) == (operation == 5), mode ? 7 : 6);
         break;
      default:                            /* WBTS and WBTC wait by being run again */
         if (((value & bit) != 0) != (operation == 6))
            cpu->pc         = (UINT16)(cpu->pc - 3);
         cpu->cycles       += 4;
         break;
   }
   return true;
}

/* 6E: RW0 times from what AL points to, or AL itself, to what AH points to */
static bool run_strings(f2mc16_t *cpu, unsigned code)
{
   const unsigned size = code & 0x20 ? 2 : 1;
   const bool fills    = (code & 0xDC) == 0xC0;
   UINT32 times        = get_rw(cpu, 0);
   UINT32 banks[4];

   if (!fills && (code & 0xD0))
      return false;
   banks[0]            = (UINT32)cpu->pcb << 16;
   banks[1]            = (UINT32)cpu->dtb << 16;
   banks[2]            = (UINT32)cpu->adb << 16;
   banks[3]            = (UINT32)stack_bank(cpu) << 16;
   cpu->cycles        += fills ? 6 : times ? 4 : 5;
   /* RW0 is in memory all the time, where it could be written to */
   for (; times; times = get_rw(cpu, 0))
   {
      const UINT32 from  = AL(cpu);
      const UINT32 to    = AH(cpu);

      if (fills)
      {
         store(cpu, banks[code & 3] | to, from, size);
         set_nz(cpu, from, size);
      }
      else
         store(cpu, banks[code >> 2 & 3] | to, load(cpu, banks[code & 3] | from, size), size);
      cpu->a             = (to + size) << 16 | (fills ? from : (from + size) & 0xFFFF);
      store(cpu, at_rw(cpu, 0), times - 1, 2);
      cpu->cycles       += fills ? 6 : 8;
   }
   return true;
}

/* Shifts of A by R0 */
static void run_shift(f2mc16_t *cpu, unsigned size, bool right, bool is_signed)
{
   const unsigned times = load8(cpu, at_r(cpu, 0));

   cpu->cycles         += (times && size != 4 ? 5 : 6) + (int)times;
   if (times)
   {
      const UINT32 mask  = mask_of(size);
      const UINT32 value = right ? shift_right(cpu, cpu->a & mask, times, is_signed, size)
         : shift_left(cpu, cpu->a & mask, times, size);
      cpu->a             = (cpu->a & ~mask) | value;
   }
   else if (right)
   {
      set_flag(cpu, FLAG_C | FLAG_T, false);
      set_flag(cpu, FLAG_Z, true);
   }
   else if (size == 4)
      set_flag(cpu, FLAG_C, false);
}

/* 6F */
static bool run_more(f2mc16_t *cpu, unsigned code)
{
   UINT32 addr, value;
   unsigned size, i;

   cpu->cycles += code < 0x18 ? 1 : 0;
   switch (code)
   {
      /* The banks */
      case 0x00: load_a(cpu, cpu->dtb); cpu->cycles++; return true;
      case 0x01: load_a(cpu, cpu->adb); return true;
      case 0x02: load_a(cpu, cpu->ssb); return true;
      case 0x03: load_a(cpu, cpu->usb); return true;
      case 0x04: load_a(cpu, cpu->dpr); cpu->cycles++; return true;
      case 0x06: load_a(cpu, cpu->pcb); return true;
      case 0x10: cpu->dtb = (UINT8)cpu->a; return true;
      case 0x11: cpu->adb = (UINT8)cpu->a; return true;
      case 0x12: cpu->ssb = (UINT8)cpu->a; return true;
      case 0x13: cpu->usb = (UINT8)cpu->a; return true;
      case 0x14: cpu->dpr = (UINT8)cpu->a; return true;
      case 0x07:                          /* ROLC and RORC */
      case 0x17:
         cpu->a           = (cpu->a & 0xFFFFFF00) | rotate(cpu, cpu->a & 0xFF, code == 0x17);
         cpu->cycles++;
         return true;
      case 0x05:                          /* MOV, MOVW and MOVX of what AL points to */
      case 0x0D:
      case 0x16:
         size             = code == 0x0D ? 2 : 1;
         value            = load(cpu, in_data_bank(cpu, AL(cpu)), size);
         set_al(cpu, code == 0x16 ? (UINT32)(INT8)value : value);
         set_nz(cpu, value, size);
         cpu->cycles     += 2;
         return true;
      case 0x15:                          /* and of AH to there */
         store8(cpu, in_data_bank(cpu, AL(cpu)), AH(cpu));
         cpu->cycles     += 2;
         return true;
      case 0x2D:                          /* NRML: until the highest bit is 1 */
         set_flag(cpu, FLAG_Z, !cpu->a);
         for (i = 0; cpu->a && !(cpu->a & 0x80000000); i++)
            cpu->a      <<= 1;
         store8(cpu, at_r(cpu, 0), i);
         cpu->cycles     += cpu->a ? 6 + (int)i : 4;
         return true;
      case 0x0C:
      case 0x1C:
      case 0x2C:
      case 0x0E:
      case 0x0F:
      case 0x1E:
      case 0x1F:
      case 0x2E:
      case 0x2F:
         size             = code < 0x10 ? 2 : code < 0x20 ? 4 : 1;
         cpu->cycles      = 0;
         run_shift(cpu, size, (code & 2) != 0, !(code & 1));
         return true;
   }
   /* @RL and 8 bits: MOVX, MOV from A and to it */
   if (code < 0x20 || code >= 0x50 || (code & 1) || (code >= 0x28 && code < 0x30))
      return false;
   size         = code & 8 ? 2 : 1;
   addr         = fetch_rl_offset(cpu, code);
   if (code < 0x28)
      extend_to_a(cpu, load8(cpu, addr));
   else if (code < 0x40)
      move_from_a(cpu, addr, size);
   else
      move_to_a(cpu, load(cpu, addr, size), size);
   cpu->cycles += 10;
   return true;
}

/******************************************************************************
 Instructions
******************************************************************************/

/* PUSHW and POPW of RWs, a bit each */
static void run_push(f2mc16_t *cpu, unsigned list)
{
   int last = 0;
   int i;

   if (!list)
   {
      cpu->cycles += 8;
      return;
   }
   cpu->cycles    += 29;
   for (i = 0; i < 8; i++)
      if (list >> i & 1)
      {
         push(cpu, get_rw(cpu, i));
         cpu->cycles += 3;
         last         = i;
      }
   cpu->cycles    -= 3 * last;
}

static void run_pull(f2mc16_t *cpu, unsigned list)
{
   int last = 0;
   int i;

   cpu->cycles    += 7;
   for (i = 7; i >= 0; i--)
      if (list >> i & 1)
      {
         store(cpu, at_rw(cpu, i), pull(cpu), 2);
         cpu->cycles += 3;
         last         = i;
      }
   cpu->cycles    += 2 * last;
}

/* All up to 6F */
static bool run_low(f2mc16_t *cpu, unsigned opcode)
{
   const unsigned size = opcode & 8 ? 2 : 1;
   UINT32 value, addr;

   switch (opcode)
   {
      case 0x00:                          /* NOP */
         cpu->cycles += 1;
         return true;
      case 0x01:                          /* INT9 */
         enter_vector(cpu, 9);
         set_flag(cpu, FLAG_I, false);
         cpu->cycles += 20;
         return true;
      case 0x03:                          /* NEG */
         set_al(cpu, (UINT32)(INT8)subtract(cpu, 0, cpu->a & 0xFF, 0, 1));
         cpu->cycles += 2;
         return true;
      case 0x0B:
         set_al(cpu, subtract(cpu, 0, AL(cpu), 0, 2));
         cpu->cycles += 2;
         return true;
      case 0x08:                          /* LINK and UNLINK */
         value        = fetch8(cpu);
         push(cpu, get_rw(cpu, 3));
         store(cpu, at_rw(cpu, 3), *stack_pointer(cpu), 2);
         *stack_pointer(cpu) = (UINT16)(*stack_pointer(cpu) - value);
         cpu->cycles += 6;
         return true;
      case 0x09:
         *stack_pointer(cpu) = (UINT16)get_rw(cpu, 3);
         store(cpu, at_rw(cpu, 3), pull(cpu), 2);
         cpu->cycles += 5;
         return true;
      case 0x0A:                          /* MOV to the bank of registers and to the level */
         cpu->ps      = (UINT16)((cpu->ps & 0xE0FF) | (fetch8(cpu) & 0x1F) << 8);
         cpu->cycles += 2;
         return true;
      case 0x1A:
         cpu->ps      = (UINT16)((cpu->ps & 0x1FFF) | (fetch8(cpu) & 7) << 13);
         cpu->cycles += 2;
         return true;
      case 0x0C:                          /* LSLW, ASRW and LSRW */
         set_al(cpu, shift_left(cpu, AL(cpu), 1, 2));
         cpu->cycles += 2;
         return true;
      case 0x0E:
      case 0x0F:
         set_al(cpu, shift_right(cpu, AL(cpu), 1, opcode == 0x0E, 2));
         cpu->cycles += 2;
         return true;
      case 0x14:                          /* EXT, ZEXT and SWAP */
         set_al(cpu, (UINT32)(INT8)cpu->a);
         set_nz(cpu, cpu->a, 1);
         cpu->cycles += 1;
         return true;
      case 0x15:
         cpu->a      &= 0xFFFF00FF;
         set_nz(cpu, cpu->a, 2);
         cpu->cycles += 1;
         return true;
      case 0x16:
         set_al(cpu, (cpu->a >> 8 & 0xFF) | (cpu->a & 0xFF) << 8);
         cpu->cycles += 3;
         return true;
      case 0x1C:                          /* EXTW, ZEXTW and SWAPW */
         cpu->a       = (UINT32)(INT16)cpu->a;
         set_nz(cpu, cpu->a, 4);
         cpu->cycles += 2;
         return true;
      case 0x1D:
         cpu->a       = AL(cpu);
         set_nz(cpu, cpu->a, 4);
         cpu->cycles += 1;
         return true;
      case 0x1E:
         cpu->a       = cpu->a << 16 | cpu->a >> 16;
         cpu->cycles += 2;
         return true;
      case 0x17:                          /* ADDSP */
      case 0x1F:
         value        = opcode == 0x17 ? (UINT32)(INT8)fetch8(cpu) : fetch16(cpu);
         *stack_pointer(cpu) = (UINT16)(*stack_pointer(cpu) + value);
         cpu->cycles += 3;
         return true;
      case 0x18:                          /* all of A with a constant */
      case 0x19:
      case 0x1B:
         calculate_to_a(cpu, opcode & 3, fetch(cpu, 4), 4);
         cpu->cycles += opcode == 0x1B ? 3 : 4;
         return true;
      case 0x23:                          /* AH with AL */
      case 0x2B:
         subtract(cpu, AH(cpu), AL(cpu), 0, 2);
         cpu->cycles += 1;
         return true;
      case 0x28:
      case 0x29:
      case 0x2C:
      case 0x2D:
      case 0x2E:
         set_al(cpu, calculate(cpu, opcode & 7, AH(cpu), AL(cpu), 2));
         cpu->cycles += 2;
         return true;
      case 0x24:                          /* AND and OR for the flags */
         cpu->ps      = (UINT16)(cpu->ps & (fetch8(cpu) | 0xFF80));
         cpu->cycles += 3;
         return true;
      case 0x25:
         cpu->ps      = (UINT16)(cpu->ps | (fetch8(cpu) & 0x7F));
         cpu->cycles += 3;
         return true;
      case 0x2A:                          /* CBNE and CWBNE */
      case 0x3A:
      {
         const unsigned length = opcode == 0x3A ? 2 : 1;
         value        = fetch(cpu, length);
         subtract(cpu, cpu->a & mask_of(length), value, 0, length);
         branch(cpu, !(cpu->ps & FLAG_Z), 4);
         return true;
      }
      case 0x2F:                          /* MULUW */
         cpu->cycles += AH(cpu) ? 11 : 3;
         cpu->a       = AH(cpu) * AL(cpu);
         return true;
      case 0x30: case 0x31: case 0x33: case 0x34: case 0x35: case 0x36: /* A with a constant */
      case 0x38: case 0x39: case 0x3B: case 0x3C: case 0x3D: case 0x3E:
         calculate_to_a(cpu, opcode & 7, fetch(cpu, size), size);
         cpu->cycles += 2;
         return true;
      case 0x37:                          /* NOT */
      case 0x3F:
         cpu->a      ^= mask_of(size);
         logic(cpu, cpu->a, size);
         cpu->cycles += 2;
         return true;
      case 0x40:                          /* MOV with 8 bits of an address, */
      case 0x48:
         move_to_a(cpu, load(cpu, fetch_direct(cpu), size), size);
         cpu->cycles += 3;
         return true;
      case 0x41:
      case 0x49:
         move_from_a(cpu, fetch_direct(cpu), size);
         cpu->cycles += 3;
         return true;
      case 0x44:
         addr         = fetch_direct(cpu);
         store8(cpu, addr, fetch8(cpu));
         cpu->cycles += 5;
         return true;
      case 0x50:                          /* of a register of the chip, */
      case 0x58:
         move_to_a(cpu, load(cpu, fetch8(cpu), size), size);
         cpu->cycles += 3;
         return true;
      case 0x51:
      case 0x59:
         move_from_a(cpu, fetch8(cpu), size);
         cpu->cycles += 3;
         return true;
      case 0x54:
      case 0x56:
         addr         = fetch8(cpu);
         value        = fetch(cpu, opcode == 0x56 ? 2 : 1);
         store(cpu, addr, value, opcode == 0x56 ? 2 : 1);
         cpu->cycles += 5;
         return true;
      case 0x52:                          /* with 16 bits, */
      case 0x5A:
         move_to_a(cpu, load(cpu, in_data_bank(cpu, fetch16(cpu)), size), size);
         cpu->cycles += 4;
         return true;
      case 0x57:
         extend_to_a(cpu, load8(cpu, in_data_bank(cpu, fetch16(cpu))));
         cpu->cycles += 4;
         return true;
      case 0x53:
      case 0x5B:
         move_from_a(cpu, in_data_bank(cpu, fetch16(cpu)), size);
         cpu->cycles += 4;
         return true;
      case 0x42:                          /* and of a constant */
      case 0x4A:
         move_to_a(cpu, fetch(cpu, size), size);
         cpu->cycles += 2;
         return true;
      case 0x43:
         extend_to_a(cpu, fetch8(cpu));
         cpu->cycles += 2;
         return true;
      case 0x4B:
         move_to_a(cpu, fetch(cpu, 4), 4);
         cpu->cycles += 3;
         return true;
      case 0x46:                          /* SP */
         load_a(cpu, *stack_pointer(cpu));
         cpu->cycles += 1;
         return true;
      case 0x47:
         *stack_pointer(cpu) = (UINT16)cpu->a;
         cpu->cycles += 1;
         return true;
      case 0x4C:                          /* PUSHW and POPW */
      case 0x4D:
      case 0x4E:
         push(cpu, opcode == 0x4C ? AL(cpu) : opcode == 0x4D ? AH(cpu) : cpu->ps);
         cpu->cycles += 4;
         return true;
      case 0x4F:
         run_push(cpu, fetch8(cpu));
         return true;
      case 0x5C:
         load_a(cpu, pull(cpu));
         cpu->cycles += 3;
         return true;
      case 0x5D:
         value        = pull(cpu);
         cpu->a       = value << 16 | AL(cpu);
         cpu->cycles += 3;
         return true;
      case 0x5E:
         cpu->ps      = (UINT16)pull(cpu);
         cpu->cycles += 4;
         return true;
      case 0x5F:
         run_pull(cpu, fetch8(cpu));
         return true;
      case 0x60:                          /* BRA, JMP and JMPP */
         branch(cpu, true, 3);
         return true;
      case 0x61:
         cpu->pc      = (UINT16)cpu->a;
         cpu->cycles += 2;
         return true;
      case 0x62:
         cpu->pc      = (UINT16)fetch16(cpu);
         cpu->cycles += 3;
         return true;
      case 0x63:
         value        = fetch16(cpu);
         cpu->pcb     = (UINT8)fetch8(cpu);
         cpu->pc      = (UINT16)value;
         cpu->cycles += 4;
         return true;
      case 0x64:                          /* CALL and CALLP */
         value        = fetch16(cpu);
         push(cpu, cpu->pc);
         cpu->pc      = (UINT16)value;
         cpu->cycles += 6;
         return true;
      case 0x65:
         value        = fetch16(cpu);
         addr         = fetch8(cpu);
         push(cpu, cpu->pcb);
         push(cpu, cpu->pc);
         cpu->pcb     = (UINT8)addr;
         cpu->pc      = (UINT16)value;
         cpu->cycles += 10;
         return true;
      case 0x66:                          /* RETP, RET and RETI */
         cpu->pc      = (UINT16)pull(cpu);
         cpu->pcb     = (UINT8)pull(cpu);
         cpu->cycles += 6;
         return true;
      case 0x67:
         cpu->pc      = (UINT16)pull(cpu);
         cpu->cycles += 4;
         return true;
      case 0x6B:
         leave(cpu);
         cpu->cycles += 17;
         return true;
      case 0x68:                          /* INT and INTP */
         enter_vector(cpu, fetch8(cpu));
         set_flag(cpu, FLAG_I, false);
         cpu->cycles += 20;
         return true;
      case 0x69:
      case 0x6A:
         value        = fetch16(cpu);
         addr         = opcode == 0x6A ? fetch8(cpu) : cpu->pcb;
         enter(cpu);
         cpu->pcb     = (UINT8)addr;
         cpu->pc      = (UINT16)value;
         set_flag(cpu, FLAG_I, false);
         cpu->cycles += opcode == 0x6A ? 17 : 16;
         return true;
      case 0x6C:
         return run_bits(cpu, fetch8(cpu));
      case 0x6E:
         return run_strings(cpu, fetch8(cpu));
      case 0x6F:
         return run_more(cpu, fetch8(cpu));
      default:
         return false;
   }
}

/* Those of 70 to 7F, whose next byte is @code */
static bool run_middle(f2mc16_t *cpu, unsigned opcode, unsigned code)
{
   switch (opcode)
   {
      case 0x70: return run_long(cpu, code);
      case 0x71: return run_moves(cpu, code);
      case 0x72: return run_one(cpu, code, 1);
      case 0x73: return run_one(cpu, code, 2);
      case 0x74: return run_to_a(cpu, code, 1);
      case 0x75: return run_to_operand(cpu, code, 1);
      case 0x76: return run_to_a(cpu, code, 2);
      case 0x77: return run_to_operand(cpu, code, 2);
      case 0x78: return run_product(cpu, code);
      case 0x7E: return false;
      default:   return run_registers(cpu, opcode, code);
   }
}

/* From 80 on the lower three bits are a register or a part of a constant */
static bool run_high(f2mc16_t *cpu, unsigned opcode)
{
   const unsigned size = opcode & 8 ? 2 : 1;
   const UINT32 reg    = size == 2 ? at_rw(cpu, opcode) : at_r(cpu, opcode);
   UINT32 value;

   switch (opcode >> 3 & 15)
   {
      case 0:                             /* MOV, */
      case 1:
         move_to_a(cpu, load(cpu, reg, size), size);
         cpu->cycles += 2;
         return true;
      case 2:
      case 3:
         move_from_a(cpu, reg, size);
         cpu->cycles += 2;
         return true;
      case 4:
      case 5:
         value        = fetch(cpu, size);
         store(cpu, reg, value, size);
         set_nz(cpu, value, size);
         cpu->cycles += 2;
         return true;
      case 6:
         extend_to_a(cpu, load8(cpu, reg));
         cpu->cycles += 2;
         return true;
      case 7:                             /* with @RW and 8 bits, */
         move_to_a(cpu, load(cpu, fetch_rw_offset(cpu, opcode), 2), 2);
         cpu->cycles += 5;
         return true;
      case 8:
         extend_to_a(cpu, load8(cpu, fetch_rw_offset(cpu, opcode)));
         cpu->cycles += 5;
         return true;
      case 9:
         move_from_a(cpu, fetch_rw_offset(cpu, opcode), 2);
         cpu->cycles += 5;
         return true;
      case 10:                            /* and of 4 bits */
      case 11:
         move_to_a(cpu, opcode & 15, 1);
         cpu->cycles += 1;
         return true;
      case 14:
      case 15:
         branch(cpu, is_true(cpu, opcode), 3);
         return true;
      default:
         return false;
   }
}

int f2mc16_step(f2mc16_t *cpu)
{
   UINT16 start;
   unsigned opcode;
   bool is_there, keeps;

   if (cpu->is_stopped)
      return 1;
   cpu->cycles   = 0;
   if (!cpu->holds_irqs && (cpu->ps & FLAG_I) && cpu->irq_level < cpu->ps >> 13)
   {
      const unsigned level = cpu->irq_level;
      const UINT8 vector   = cpu->bus->acknowledge(cpu->bus->object);

      if (vector)
      {
         enter_vector(cpu, vector);
         cpu->ps           = (UINT16)((cpu->ps & 0x1FFF) | level << 13);
      }
   }

   start         = cpu->pc;
   opcode        = fetch8(cpu);
   if (opcode >= 0x04 && opcode < 0x08)
   {
      cpu->prefix     = opcode == 4 ? cpu->pcb : opcode == 5 ? cpu->dtb : opcode == 6 ? cpu->adb : stack_bank(cpu);
      cpu->has_prefix = true;
      cpu->holds_irqs = true;
      return 1;
   }
   is_there      = opcode < 0x70 ? run_low(cpu, opcode)
      : opcode < 0x80 ? run_middle(cpu, opcode, fetch8(cpu)) : run_high(cpu, opcode);
   cpu->modifies = false;
   if (!is_there)
   {
      ErrorLog("F2MC-16: there is no instruction %02X %02X, at %02X%04X.", opcode,
            load8(cpu, (UINT32)cpu->pcb << 16 | ((start + 1) & 0xFFFF)), cpu->pcb, start);
      cpu->pc         = start;
      cpu->is_stopped = true;
      return 1;
   }
   /* Those that change the level or the flags leave a prefix for the next one, and let no interrupt in between */
   keeps              = opcode == 0x1A || opcode == 0x24 || opcode == 0x25 || opcode == 0x5E;
   cpu->holds_irqs    = keeps;
   cpu->has_prefix    = keeps && cpu->has_prefix;
   return cpu->cycles;
}

/******************************************************************************
 Reset and states
******************************************************************************/

void f2mc16_init(f2mc16_t *cpu, const f2mc16_bus_t *bus)
{
   memset(cpu, 0, sizeof(*cpu));
   cpu->bus       = bus;
   cpu->irq_level = 7;
}

void f2mc16_reset(f2mc16_t *cpu)
{
   cpu->a          = 0;
   cpu->usp        = 0;
   cpu->ssp        = 0;
   cpu->ps         = (UINT16)((cpu->ps & 0x1F) | FLAG_S);
   cpu->dtb        = 0;
   cpu->usb        = 0;
   cpu->ssb        = 0;
   cpu->adb        = 0;
   cpu->dpr        = 1;
   cpu->pc         = (UINT16)load(cpu, 0xFFFFDC, 2);
   cpu->pcb        = load8(cpu, 0xFFFFDE);
   cpu->has_prefix = false;
   cpu->holds_irqs = false;
   cpu->is_stopped = false;
   cpu->modifies   = false;
}

void f2mc16_save_state(const f2mc16_t *cpu, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, cpu, offsetof(f2mc16_t, bus));
}

void f2mc16_load_state(f2mc16_t *cpu, blockfile_t *file, const char *name)
{
   if (blockfile_find_block(file, name))
      blockfile_read(file, cpu, offsetof(f2mc16_t, bus));
}
